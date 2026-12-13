#include "db.hpp"
#include "common.hpp"

#include <cstring>
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

namespace cnet {

IndexDB::~IndexDB() {
    close();
}

void IndexDB::close() {
    if (base_ != nullptr) {
        munmap(const_cast<uint8_t*>(base_), file_size_);
        base_ = nullptr;
    }
    if (fd_ >= 0) {
        ::close(fd_);
        fd_ = -1;
    }
    file_size_ = 0;
    hdr_ = nullptr;
    path_.clear();
}

bool IndexDB::open(const std::string& path, std::string* err_out) {
    close();
    int fd = ::open(path.c_str(), O_RDONLY);
    if (fd < 0) {
        if (err_out) *err_out = "cannot open index file: " + path;
        return false;
    }
    struct stat st{};
    if (fstat(fd, &st) != 0 || st.st_size < static_cast<off_t>(sizeof(IndexHeader))) {
        ::close(fd);
        if (err_out) *err_out = "invalid or empty index file: " + path;
        return false;
    }

    size_t sz = static_cast<size_t>(st.st_size);
    void* mapped = mmap(nullptr, sz, PROT_READ, MAP_PRIVATE, fd, 0);
    if (mapped == MAP_FAILED) {
        ::close(fd);
        if (err_out) *err_out = "mmap failed on index file: " + path;
        return false;
    }

    const uint8_t* bytes = static_cast<const uint8_t*>(mapped);
    const auto* hdr = reinterpret_cast<const IndexHeader*>(bytes);
    if (std::memcmp(hdr->magic, kIndexMagic, sizeof(kIndexMagic)) != 0 || hdr->version != kIndexVersion) {
        munmap(mapped, sz);
        ::close(fd);
        if (err_out) *err_out = "unsupported index header/version in: " + path;
        return false;
    }

    // Validate offsets fit in file
    auto check_range = [&](uint64_t off, uint64_t len) -> bool {
        return off <= sz && len <= sz - off;
    };
    bool valid = true;
    valid = valid && check_range(hdr->off_lang_spec, hdr->lang_spec_bytes);
    valid = valid && check_range(hdr->off_rel_table, hdr->num_rels * sizeof(RelEntry));
    valid = valid && check_range(hdr->off_node_str_off, (hdr->num_nodes + 1) * sizeof(uint64_t));
    valid = valid && check_range(hdr->off_strings, hdr->string_bytes);
    valid = valid && check_range(hdr->off_node_masks, hdr->num_nodes * sizeof(NodeMasks));
    valid = valid && check_range(hdr->off_out_offsets, (hdr->num_nodes + 1) * sizeof(uint64_t));
    valid = valid && check_range(hdr->off_out_edges, hdr->num_edges * sizeof(CsrEdge));
    valid = valid && check_range(hdr->off_in_offsets, (hdr->num_nodes + 1) * sizeof(uint64_t));
    valid = valid && check_range(hdr->off_in_edges, hdr->num_edges * sizeof(CsrEdge));
    valid = valid && check_range(hdr->off_rel_offsets, (hdr->num_rels + 1) * sizeof(uint64_t));
    valid = valid && check_range(hdr->off_rel_edges, hdr->num_edges * sizeof(RelCsrEdge));

    if (!valid) {
        munmap(mapped, sz);
        ::close(fd);
        if (err_out) *err_out = "corrupt index offsets in: " + path;
        return false;
    }

    path_ = path;
    fd_ = fd;
    file_size_ = sz;
    base_ = bytes;
    hdr_ = hdr;

    rel_table_ = reinterpret_cast<const RelEntry*>(bytes + hdr->off_rel_table);
    node_str_off_ = reinterpret_cast<const uint64_t*>(bytes + hdr->off_node_str_off);
    strings_ = reinterpret_cast<const char*>(bytes + hdr->off_strings);
    node_masks_ = reinterpret_cast<const NodeMasks*>(bytes + hdr->off_node_masks);
    out_offsets_ = reinterpret_cast<const uint64_t*>(bytes + hdr->off_out_offsets);
    out_edges_ = reinterpret_cast<const CsrEdge*>(bytes + hdr->off_out_edges);
    in_offsets_ = reinterpret_cast<const uint64_t*>(bytes + hdr->off_in_offsets);
    in_edges_ = reinterpret_cast<const CsrEdge*>(bytes + hdr->off_in_edges);
    rel_offsets_ = reinterpret_cast<const uint64_t*>(bytes + hdr->off_rel_offsets);
    rel_edges_ = reinterpret_cast<const RelCsrEdge*>(bytes + hdr->off_rel_edges);
    return true;
}

std::string_view IndexDB::lang_spec() const {
    if (!hdr_ || hdr_->lang_spec_bytes == 0) return {};
    const char* p = reinterpret_cast<const char*>(base_ + hdr_->off_lang_spec);
    return std::string_view(p);
}

std::string_view IndexDB::node_uri(uint32_t id) const {
    uint64_t b = node_str_off_[id];
    uint64_t e = node_str_off_[id + 1];
    return std::string_view(strings_ + b, static_cast<size_t>(e - b));
}

std::optional<uint32_t> IndexDB::find_node(std::string_view uri) const {
    if (!hdr_ || hdr_->num_nodes == 0) return std::nullopt;
    uint64_t lo = 0;
    uint64_t hi = hdr_->num_nodes;
    while (lo < hi) {
        uint64_t mid = lo + (hi - lo) / 2;
        std::string_view cur = node_uri(static_cast<uint32_t>(mid));
        if (cur < uri) {
            lo = mid + 1;
        } else {
            hi = mid;
        }
    }
    if (lo < hdr_->num_nodes && node_uri(static_cast<uint32_t>(lo)) == uri) {
        return static_cast<uint32_t>(lo);
    }
    return std::nullopt;
}

std::vector<uint32_t> IndexDB::find_nodes_matching(std::string_view uri, bool include_senses) const {
    std::vector<uint32_t> res;
    if (!hdr_ || hdr_->num_nodes == 0) return res;

    if (auto exact = find_node(uri)) {
        res.push_back(*exact);
    }
    if (!include_senses) return res;

    // Check if uri already has POS/sense (more than 3 slashes: /c/en/dog/n)
    std::string_view base = concept_base_uri(uri);
    if (base != uri) return res;

    std::string prefix(uri);
    prefix.push_back('/');

    uint64_t lo = 0;
    uint64_t hi = hdr_->num_nodes;
    while (lo < hi) {
        uint64_t mid = lo + (hi - lo) / 2;
        if (node_uri(static_cast<uint32_t>(mid)) < prefix) {
            lo = mid + 1;
        } else {
            hi = mid;
        }
    }
    for (uint64_t i = lo; i < hdr_->num_nodes; ++i) {
        std::string_view u = node_uri(static_cast<uint32_t>(i));
        if (u.rfind(prefix, 0) != 0) break;
        res.push_back(static_cast<uint32_t>(i));
    }
    return res;
}

std::vector<uint32_t> IndexDB::search_nodes(std::string_view substr, size_t limit) const {
    std::vector<uint32_t> res;
    if (!hdr_) return res;
    std::string needle = to_lower(substr);
    for (uint64_t i = 0; i < hdr_->num_nodes; ++i) {
        std::string_view u = node_uri(static_cast<uint32_t>(i));
        if (to_lower(u).find(needle) != std::string::npos) {
            res.push_back(static_cast<uint32_t>(i));
            if (res.size() >= limit) break;
        }
    }
    return res;
}

std::optional<uint16_t> IndexDB::find_rel(std::string_view name) const {
    if (!hdr_) return std::nullopt;
    std::string norm = normalize_relation_name(name);
    std::string low = to_lower(norm);
    for (uint64_t i = 0; i < hdr_->num_rels; ++i) {
        if (to_lower(rel_table_[i].name) == low) {
            return static_cast<uint16_t>(i);
        }
    }
    return std::nullopt;
}

std::string_view IndexDB::rel_name(uint16_t rel_id) const {
    return std::string_view(rel_table_[rel_id].name);
}

const RelEntry& IndexDB::rel_info(uint16_t rel_id) const {
    return rel_table_[rel_id];
}

NodeMasks IndexDB::node_masks(uint32_t id) const {
    return node_masks_[id];
}

std::span<const CsrEdge> IndexDB::out_edges(uint32_t id) const {
    uint64_t b = out_offsets_[id];
    uint64_t e = out_offsets_[id + 1];
    return std::span<const CsrEdge>(out_edges_ + b, static_cast<size_t>(e - b));
}

std::span<const CsrEdge> IndexDB::in_edges(uint32_t id) const {
    uint64_t b = in_offsets_[id];
    uint64_t e = in_offsets_[id + 1];
    return std::span<const CsrEdge>(in_edges_ + b, static_cast<size_t>(e - b));
}

std::span<const RelCsrEdge> IndexDB::rel_edges(uint16_t rel_id) const {
    uint64_t b = rel_offsets_[rel_id];
    uint64_t e = rel_offsets_[rel_id + 1];
    return std::span<const RelCsrEdge>(rel_edges_ + b, static_cast<size_t>(e - b));
}

} // namespace cnet
