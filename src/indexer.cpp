#include "indexer.hpp"
#include "index_format.hpp"

#include <algorithm>
#include <charconv>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <iostream>
#include <numeric>
#include <simdjson.h>
#include <unistd.h>
#include <unordered_map>
#include <vector>
#include <zlib.h>

namespace fs = std::filesystem;

namespace cnet {

namespace {

inline uint64_t fnv1a(std::string_view s) {
    uint64_t h = 14695981039346656037ULL;
    for (unsigned char c : s) {
        h ^= c;
        h *= 1099511628211ULL;
    }
    return h;
}

class CompactStringPool {
public:
    CompactStringPool() {
        buckets_.assign(1 << 20, UINT32_MAX);
        arena_.reserve(32 << 20);
        offsets_.reserve(1 << 20);
        lengths_.reserve(1 << 20);
    }

    uint32_t intern(std::string_view s) {
        uint64_t h = fnv1a(s);
        if ((offsets_.size() + 1) * 10 >= buckets_.size() * 7) {
            rehash(buckets_.size() * 2);
        }
        size_t mask = buckets_.size() - 1;
        size_t idx = static_cast<size_t>(h) & mask;
        while (buckets_[idx] != UINT32_MAX) {
            uint32_t id = buckets_[idx];
            if (get(id) == s) return id;
            idx = (idx + 1) & mask;
        }
        uint32_t new_id = static_cast<uint32_t>(offsets_.size());
        offsets_.push_back(arena_.size());
        lengths_.push_back(static_cast<uint32_t>(s.size()));
        arena_.insert(arena_.end(), s.begin(), s.end());
        buckets_[idx] = new_id;
        return new_id;
    }

    std::string_view get(uint32_t id) const {
        return std::string_view(arena_.data() + offsets_[id], lengths_[id]);
    }

    size_t size() const { return offsets_.size(); }

private:
    void rehash(size_t new_cap) {
        std::vector<uint32_t> nb(new_cap, UINT32_MAX);
        size_t mask = new_cap - 1;
        for (uint32_t id = 0; id < offsets_.size(); ++id) {
            uint64_t h = fnv1a(get(id));
            size_t idx = static_cast<size_t>(h) & mask;
            while (nb[idx] != UINT32_MAX) {
                idx = (idx + 1) & mask;
            }
            nb[idx] = id;
        }
        buckets_.swap(nb);
    }

    std::vector<char> arena_;
    std::vector<uint64_t> offsets_;
    std::vector<uint32_t> lengths_;
    std::vector<uint32_t> buckets_;
};

struct RawEdge {
    uint32_t src;
    uint32_t dst;
    float weight;
    uint16_t rel_id;
};

float parse_weight_fast(std::string_view json_sv, simdjson::ondemand::parser& sj_parser, simdjson::padded_string& pad) {
    // ConceptNet dumps almost always end with "weight": 1.0}
    size_t pos = json_sv.rfind("\"weight\":");
    if (pos != std::string_view::npos) {
        size_t p = pos + 9;
        while (p < json_sv.size() && (json_sv[p] == ' ' || json_sv[p] == '\t')) ++p;
        double val = 1.0;
        auto res = std::from_chars(json_sv.data() + p, json_sv.data() + json_sv.size(), val);
        if (res.ec == std::errc{}) {
            return static_cast<float>(val);
        }
    }
    // Fallback to simdjson
    pad = simdjson::padded_string(json_sv);
    auto doc = sj_parser.iterate(pad);
    double val = 1.0;
    if (doc["weight"].get_double().get(val) == simdjson::SUCCESS) {
        return static_cast<float>(val);
    }
    return 1.0f;
}

bool read_line_gz(gzFile gz, std::string& line) {
    line.clear();
    char buf[65536];
    while (true) {
        char* ret = gzgets(gz, buf, sizeof(buf));
        if (!ret) {
            return !line.empty();
        }
        size_t len = std::strlen(buf);
        line.append(buf, len);
        if (len < sizeof(buf) - 1 || line.back() == '\n') {
            while (!line.empty() && (line.back() == '\n' || line.back() == '\r')) {
                line.pop_back();
            }
            return true;
        }
    }
}

} // namespace

int run_index_command(const IndexOptions& opts) {
    auto t0 = std::chrono::steady_clock::now();

    std::string input_path = discover_dump_path(opts.input_path);
    if (input_path.empty()) {
        std::cerr << "cnet index: no ConceptNet dump file found; pass <dump.csv.gz> or '-' for stdin\n";
        return static_cast<int>(ExitCode::Usage);
    }

    std::string output_path = opts.output_path;
    if (output_path.empty()) {
        if (input_path == "-") {
            output_path = "./cnet.idx";
        } else {
            fs::path p(input_path);
            output_path = (p.parent_path().empty() ? fs::path(".") : p.parent_path()) / "cnet.idx";
        }
    }

    bool all_langs = (to_lower(opts.langs) == "all" || opts.langs == "*");
    std::vector<std::string> lang_list;
    if (!all_langs) {
        for (auto sv : split_sv(opts.langs, ',')) {
            std::string t = to_lower(trim(sv));
            if (!t.empty()) lang_list.push_back(std::move(t));
        }
        if (lang_list.empty()) lang_list.push_back("en");
    }

    auto lang_allowed = [&](std::string_view uri) -> bool {
        if (all_langs) return true;
        std::string_view l = concept_lang(uri);
        if (l.empty()) return false;
        for (const auto& allowed : lang_list) {
            if (l == allowed) return true;
        }
        return false;
    };

    gzFile gz = nullptr;
    if (input_path == "-") {
        gz = gzdopen(STDIN_FILENO, "rb");
    } else {
        gz = gzopen(input_path.c_str(), "rb");
    }
    if (!gz) {
        std::cerr << "cnet index: failed to open input '" << input_path << "'\n";
        return static_cast<int>(ExitCode::Runtime);
    }
    gzbuffer(gz, 1 << 20);

    if (!opts.quiet) {
        std::cerr << "[index] reading " << input_path << " (langs=" << opts.langs << ")\n";
    }

    CompactStringPool pool;
    std::unordered_map<std::string, uint16_t> rel_to_id;
    std::vector<std::string> id_to_rel;
    std::vector<RawEdge> edges;
    edges.reserve(4000000);

    simdjson::ondemand::parser sj_parser;
    simdjson::padded_string sj_pad;

    std::string line;
    line.reserve(4096);
    uint64_t total_rows = 0;
    uint64_t kept_rows = 0;

    while (read_line_gz(gz, line)) {
        if (was_interrupted()) {
            gzclose(gz);
            return static_cast<int>(ExitCode::Interrupted);
        }
        ++total_rows;
        if (line.empty()) continue;

        // Parse 5 tab-separated columns: uri, rel, start, end, json
        size_t t1 = line.find('\t');
        if (t1 == std::string::npos) continue;
        size_t t2 = line.find('\t', t1 + 1);
        if (t2 == std::string::npos) continue;
        size_t t3 = line.find('\t', t2 + 1);
        if (t3 == std::string::npos) continue;
        size_t t4 = line.find('\t', t3 + 1);

        std::string_view raw_rel(line.data() + t1 + 1, t2 - (t1 + 1));
        std::string_view start_uri(line.data() + t2 + 1, t3 - (t2 + 1));
        std::string_view end_uri = (t4 == std::string::npos)
            ? std::string_view(line.data() + t3 + 1, line.size() - (t3 + 1))
            : std::string_view(line.data() + t3 + 1, t4 - (t3 + 1));

        if (!lang_allowed(start_uri) || !lang_allowed(end_uri)) continue;

        float weight = 1.0f;
        if (t4 != std::string::npos && t4 + 1 < line.size()) {
            std::string_view json_sv(line.data() + t4 + 1, line.size() - (t4 + 1));
            weight = parse_weight_fast(json_sv, sj_parser, sj_pad);
        }
        if (weight < opts.min_weight) continue;

        if (raw_rel.rfind("/r/", 0) == 0) raw_rel.remove_prefix(3);

        uint16_t rel_id = 0;
        auto it = rel_to_id.find(std::string(raw_rel));
        if (it == rel_to_id.end()) {
            if (id_to_rel.size() >= 65535) continue;
            rel_id = static_cast<uint16_t>(id_to_rel.size());
            std::string rname(raw_rel);
            rel_to_id.emplace(rname, rel_id);
            id_to_rel.push_back(std::move(rname));
        } else {
            rel_id = it->second;
        }

        uint32_t src_id = pool.intern(start_uri);
        uint32_t dst_id = pool.intern(end_uri);
        edges.push_back(RawEdge{src_id, dst_id, weight, rel_id});
        ++kept_rows;

        if (!opts.quiet && (total_rows % 5000000 == 0)) {
            std::cerr << "[index] scanned " << (total_rows / 1000000) << "M rows, kept "
                      << kept_rows << " edges, " << pool.size() << " nodes...\n";
        }
    }
    gzclose(gz);

    const uint64_t N = pool.size();
    const uint64_t R = id_to_rel.size();
    if (!opts.quiet) {
        std::cerr << "[index] scanned " << total_rows << " rows -> " << kept_rows
                  << " edges, " << N << " nodes, " << R << " relations; sorting...\n";
    }

    // Sort relations alphabetically for deterministic rel_id
    std::vector<uint16_t> rel_perm(R);
    std::iota(rel_perm.begin(), rel_perm.end(), 0);
    std::sort(rel_perm.begin(), rel_perm.end(), [&](uint16_t a, uint16_t b) {
        return id_to_rel[a] < id_to_rel[b];
    });
    std::vector<uint16_t> rel_inv(R);
    for (uint16_t i = 0; i < R; ++i) rel_inv[rel_perm[i]] = i;

    // Sort nodes lexicographically
    std::vector<uint32_t> node_perm(N);
    std::iota(node_perm.begin(), node_perm.end(), 0);
    std::sort(node_perm.begin(), node_perm.end(), [&](uint32_t a, uint32_t b) {
        return pool.get(a) < pool.get(b);
    });
    std::vector<uint32_t> node_inv(N);
    for (uint32_t i = 0; i < N; ++i) node_inv[node_perm[i]] = i;

    // Remap edges and deduplicate identical (src, rel_id, dst) keeping max weight
    for (auto& e : edges) {
        e.src = node_inv[e.src];
        e.dst = node_inv[e.dst];
        e.rel_id = rel_inv[e.rel_id];
    }

    std::sort(edges.begin(), edges.end(), [](const RawEdge& a, const RawEdge& b) {
        if (a.src != b.src) return a.src < b.src;
        if (a.rel_id != b.rel_id) return a.rel_id < b.rel_id;
        if (a.dst != b.dst) return a.dst < b.dst;
        return a.weight > b.weight;
    });

    size_t unique_count = 0;
    for (size_t i = 0; i < edges.size(); ++i) {
        if (unique_count == 0 ||
            edges[i].src != edges[unique_count - 1].src ||
            edges[i].rel_id != edges[unique_count - 1].rel_id ||
            edges[i].dst != edges[unique_count - 1].dst) {
            edges[unique_count++] = edges[i];
        } else if (edges[i].weight > edges[unique_count - 1].weight) {
            edges[unique_count - 1].weight = edges[i].weight;
        }
    }
    edges.resize(unique_count);
    const uint64_t M = edges.size();

    // Build sorted string arena
    std::vector<uint64_t> node_str_off(N + 1, 0);
    std::vector<char> sorted_strings;
    uint64_t total_str_bytes = 0;
    for (uint64_t i = 0; i < N; ++i) {
        total_str_bytes += pool.get(node_perm[i]).size();
    }
    sorted_strings.reserve(total_str_bytes);
    for (uint64_t i = 0; i < N; ++i) {
        node_str_off[i] = sorted_strings.size();
        auto sv = pool.get(node_perm[i]);
        sorted_strings.insert(sorted_strings.end(), sv.begin(), sv.end());
    }
    node_str_off[N] = sorted_strings.size();

    // Build RelEntry table and node masks
    std::vector<RelEntry> rel_table(R);
    std::memset(rel_table.data(), 0, rel_table.size() * sizeof(RelEntry));
    for (uint64_t r = 0; r < R; ++r) {
        const std::string& name = id_to_rel[rel_perm[r]];
        std::snprintf(rel_table[r].name, sizeof(rel_table[r].name), "%s", name.c_str());
    }

    std::vector<NodeMasks> node_masks(N, NodeMasks{0, 0});
    std::vector<uint64_t> out_offsets(N + 1, 0);
    std::vector<uint64_t> in_offsets(N + 1, 0);
    std::vector<uint64_t> rel_offsets(R + 1, 0);

    for (const auto& e : edges) {
        out_offsets[e.src + 1]++;
        in_offsets[e.dst + 1]++;
        rel_offsets[e.rel_id + 1]++;
        if (e.rel_id < kMaxMaskRels) {
            uint64_t bit = 1ULL << e.rel_id;
            node_masks[e.src].out_mask |= bit;
            node_masks[e.dst].in_mask |= bit;
        }
        auto& re = rel_table[e.rel_id];
        re.edge_count++;
        re.weight_sum += e.weight;
        if (e.weight > re.max_weight) re.max_weight = e.weight;
    }

    for (uint64_t i = 1; i <= N; ++i) {
        out_offsets[i] += out_offsets[i - 1];
        in_offsets[i] += in_offsets[i - 1];
    }
    for (uint64_t r = 1; r <= R; ++r) {
        rel_offsets[r] += rel_offsets[r - 1];
    }

    // Build CSR arrays
    std::vector<CsrEdge> out_edges(M);
    std::vector<uint64_t> cursor = out_offsets;
    for (const auto& e : edges) {
        out_edges[cursor[e.src]++] = CsrEdge{e.dst, e.weight, e.rel_id, 0};
    }
    for (uint64_t u = 0; u < N; ++u) {
        std::sort(out_edges.begin() + out_offsets[u], out_edges.begin() + out_offsets[u + 1],
                  [](const CsrEdge& a, const CsrEdge& b) {
                      if (a.weight != b.weight) return a.weight > b.weight;
                      if (a.rel_id != b.rel_id) return a.rel_id < b.rel_id;
                      return a.target < b.target;
                  });
    }

    std::vector<CsrEdge> in_edges(M);
    cursor = in_offsets;
    for (const auto& e : edges) {
        in_edges[cursor[e.dst]++] = CsrEdge{e.src, e.weight, e.rel_id, 0};
    }
    for (uint64_t v = 0; v < N; ++v) {
        std::sort(in_edges.begin() + in_offsets[v], in_edges.begin() + in_offsets[v + 1],
                  [](const CsrEdge& a, const CsrEdge& b) {
                      if (a.weight != b.weight) return a.weight > b.weight;
                      if (a.rel_id != b.rel_id) return a.rel_id < b.rel_id;
                      return a.target < b.target;
                  });
    }

    std::vector<RelCsrEdge> rel_edges(M);
    cursor = rel_offsets;
    for (const auto& e : edges) {
        rel_edges[cursor[e.rel_id]++] = RelCsrEdge{e.src, e.dst, e.weight};
    }
    for (uint64_t r = 0; r < R; ++r) {
        std::sort(rel_edges.begin() + rel_offsets[r], rel_edges.begin() + rel_offsets[r + 1],
                  [](const RelCsrEdge& a, const RelCsrEdge& b) {
                      if (a.weight != b.weight) return a.weight > b.weight;
                      if (a.src != b.src) return a.src < b.src;
                      return a.dst < b.dst;
                  });
    }

    // Free raw edges before writing
    {
        std::vector<RawEdge>().swap(edges);
        std::vector<uint64_t>().swap(cursor);
    }

    // Prepare header offsets
    std::string lang_spec = opts.langs;
    IndexHeader hdr{};
    std::memcpy(hdr.magic, kIndexMagic, sizeof(kIndexMagic));
    hdr.version = kIndexVersion;
    hdr.flags = 0;
    hdr.num_nodes = N;
    hdr.num_edges = M;
    hdr.num_rels = R;
    hdr.string_bytes = sorted_strings.size();
    hdr.lang_spec_bytes = lang_spec.size() + 1;

    uint64_t off = align8(sizeof(IndexHeader));
    hdr.off_lang_spec = off;
    off = align8(off + hdr.lang_spec_bytes);

    hdr.off_rel_table = off;
    off = align8(off + R * sizeof(RelEntry));

    hdr.off_node_str_off = off;
    off = align8(off + (N + 1) * sizeof(uint64_t));

    hdr.off_strings = off;
    off = align8(off + hdr.string_bytes);

    hdr.off_node_masks = off;
    off = align8(off + N * sizeof(NodeMasks));

    hdr.off_out_offsets = off;
    off = align8(off + (N + 1) * sizeof(uint64_t));

    hdr.off_out_edges = off;
    off = align8(off + M * sizeof(CsrEdge));

    hdr.off_in_offsets = off;
    off = align8(off + (N + 1) * sizeof(uint64_t));

    hdr.off_in_edges = off;
    off = align8(off + M * sizeof(CsrEdge));

    hdr.off_rel_offsets = off;
    off = align8(off + (R + 1) * sizeof(uint64_t));

    hdr.off_rel_edges = off;
    uint64_t total_file_size = align8(off + M * sizeof(RelCsrEdge));

    // Write atomically via temp file
    std::string tmp_path = output_path + ".tmp";
    if (fs::path(output_path).has_parent_path()) {
        std::error_code ec;
        fs::create_directories(fs::path(output_path).parent_path(), ec);
    }

    FILE* fp = std::fopen(tmp_path.c_str(), "wb");
    if (!fp) {
        std::cerr << "cnet index: cannot write '" << tmp_path << "'\n";
        return static_cast<int>(ExitCode::Runtime);
    }

    auto write_at = [&](uint64_t pos, const void* data, size_t bytes) -> bool {
        if (bytes == 0) return true;
        if (std::fseek(fp, static_cast<long>(pos), SEEK_SET) != 0) return false;
        return std::fwrite(data, 1, bytes, fp) == bytes;
    };

    bool ok = true;
    ok = ok && write_at(0, &hdr, sizeof(hdr));
    ok = ok && write_at(hdr.off_lang_spec, lang_spec.c_str(), hdr.lang_spec_bytes);
    ok = ok && write_at(hdr.off_rel_table, rel_table.data(), R * sizeof(RelEntry));
    ok = ok && write_at(hdr.off_node_str_off, node_str_off.data(), (N + 1) * sizeof(uint64_t));
    ok = ok && write_at(hdr.off_strings, sorted_strings.data(), sorted_strings.size());
    ok = ok && write_at(hdr.off_node_masks, node_masks.data(), N * sizeof(NodeMasks));
    ok = ok && write_at(hdr.off_out_offsets, out_offsets.data(), (N + 1) * sizeof(uint64_t));
    ok = ok && write_at(hdr.off_out_edges, out_edges.data(), M * sizeof(CsrEdge));
    ok = ok && write_at(hdr.off_in_offsets, in_offsets.data(), (N + 1) * sizeof(uint64_t));
    ok = ok && write_at(hdr.off_in_edges, in_edges.data(), M * sizeof(CsrEdge));
    ok = ok && write_at(hdr.off_rel_offsets, rel_offsets.data(), (R + 1) * sizeof(uint64_t));
    ok = ok && write_at(hdr.off_rel_edges, rel_edges.data(), M * sizeof(RelCsrEdge));

    // Ensure trailing alignment byte
    if (ok && total_file_size > hdr.off_rel_edges + M * sizeof(RelCsrEdge)) {
        char zeros[8] = {0};
        size_t pad = total_file_size - (hdr.off_rel_edges + M * sizeof(RelCsrEdge));
        ok = ok && write_at(hdr.off_rel_edges + M * sizeof(RelCsrEdge), zeros, pad);
    }

    if (std::fclose(fp) != 0 || !ok) {
        std::cerr << "cnet index: write error on '" << tmp_path << "'\n";
        std::remove(tmp_path.c_str());
        return static_cast<int>(ExitCode::Runtime);
    }

    std::error_code ec;
    fs::rename(tmp_path, output_path, ec);
    if (ec) {
        std::cerr << "cnet index: failed to rename temp index to '" << output_path << "': " << ec.message() << "\n";
        std::remove(tmp_path.c_str());
        return static_cast<int>(ExitCode::Runtime);
    }

    auto t1 = std::chrono::steady_clock::now();
    double secs = std::chrono::duration<double>(t1 - t0).count();
    if (!opts.quiet) {
        double mb = static_cast<double>(total_file_size) / (1024.0 * 1024.0);
        std::cerr << "[index] wrote " << output_path << " (" << mb << " MiB) in "
                  << secs << "s\n";
    }
    return static_cast<int>(ExitCode::Ok);
}

} // namespace cnet
