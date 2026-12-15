#include "analogy_cmd.hpp"
#include "graph_cmd.hpp"
#include "structure.hpp"
#include <tuple>
#include <set>

#include <algorithm>
#include <array>
#include <cmath>
#include <fstream>
#include <functional>
#include <iomanip>
#include <iostream>
#include <numeric>
#include <unistd.h>
#include <unordered_map>
#include <unordered_set>

namespace cnet {

namespace {

inline uint64_t pack_pair(uint32_t u, uint32_t v) {
    return (static_cast<uint64_t>(u) << 32) | static_cast<uint64_t>(v);
}

// Flat open-addressed hash set for uint64_t edge pairs (ultra fast, minimal memory)
class FlatPairSet {
public:
    explicit FlatPairSet(size_t expected = 1024) {
        size_t cap = 16;
        while (cap < expected * 2) cap <<= 1;
        table_.assign(cap, kEmpty);
    }

    void insert(uint64_t key) {
        if ((count_ + 1) * 10 >= table_.size() * 7) rehash();
        size_t mask = table_.size() - 1;
        size_t idx = hash64(key) & mask;
        while (table_[idx] != kEmpty) {
            if (table_[idx] == key) return;
            idx = (idx + 1) & mask;
        }
        table_[idx] = key;
        ++count_;
    }

    bool contains(uint64_t key) const {
        size_t mask = table_.size() - 1;
        size_t idx = hash64(key) & mask;
        while (table_[idx] != kEmpty) {
            if (table_[idx] == key) return true;
            idx = (idx + 1) & mask;
        }
        return false;
    }

    size_t size() const { return count_; }

private:
    static constexpr uint64_t kEmpty = UINT64_MAX;
    static inline size_t hash64(uint64_t x) {
        x ^= x >> 30;
        x *= 0xbf58476d1ce4e5b9ULL;
        x ^= x >> 27;
        x *= 0x94d049bb133111ebULL;
        x ^= x >> 31;
        return static_cast<size_t>(x);
    }

    void rehash() {
        std::vector<uint64_t> nt(table_.size() * 2, kEmpty);
        size_t mask = nt.size() - 1;
        for (uint64_t k : table_) {
            if (k == kEmpty) continue;
            size_t idx = hash64(k) & mask;
            while (nt[idx] != kEmpty) idx = (idx + 1) & mask;
            nt[idx] = k;
        }
        table_.swap(nt);
    }

    std::vector<uint64_t> table_;
    size_t count_ = 0;
};

struct RelStructProfile {
    uint16_t rel_id = 0;
    std::string name;
    uint64_t edges = 0;
    uint64_t sym_edges = 0;
    double sym_ratio = 0.0;
    double avg_weight = 0.0;
    double fan_out = 0.0;
    double fan_in = 0.0;
};

std::vector<RelStructProfile> compute_all_rel_profiles(const IndexDB& db,float min_weight) {
    uint64_t R = db.num_rels();
    std::vector<RelStructProfile> profs(R);
    for (uint16_t r = 0; r < R; ++r) {
        auto span = db.rel_edges(r);
        profs[r].rel_id = r;
        profs[r].name = std::string(db.rel_name(r));
        double wsum=0;

        // Compute unique src/dst & symmetry ratio
        std::unordered_set<uint32_t> srcs, dsts;
        srcs.reserve(std::min<size_t>(span.size(), 200000));
        dsts.reserve(std::min<size_t>(span.size(), 200000));
        uint64_t sym = 0;
        for (const auto& e : span) {
            if(!std::isfinite(e.weight)||e.weight<min_weight)continue;
            ++profs[r].edges;wsum+=e.weight;
            srcs.insert(e.src);
            dsts.insert(e.dst);
            // Check reverse edge (e.dst -> e.src) with same rel_id
            uint64_t bit = (r < kMaxMaskRels) ? (1ULL << r) : 0ULL;
            if (bit == 0 || (db.node_masks(e.dst).out_mask & bit)) {
                for (const auto& oe : db.out_edges(e.dst)) {
                    if (oe.rel_id == r && oe.target == e.src && std::isfinite(oe.weight) && oe.weight>=min_weight) {
                        ++sym;
                        break;
                    }
                }
            }
        }
        profs[r].sym_edges = sym;
        auto count=profs[r].edges;
        profs[r].avg_weight=count?wsum/count:0;
        profs[r].sym_ratio = count ? static_cast<double>(sym) / count : 0.0;
        profs[r].fan_out = srcs.empty() ? 0.0 : static_cast<double>(count) / srcs.size();
        profs[r].fan_in = dsts.empty() ? 0.0 : static_cast<double>(count) / dsts.size();
    }
    return profs;
}

double structural_cosine(const RelStructProfile& a, const RelStructProfile& b) {
    auto vec = [](const RelStructProfile& p) -> std::array<double, 4> {
        return {
            p.sym_ratio * 2.0,
            std::log1p(p.fan_out),
            std::log1p(p.fan_in),
            std::log1p(p.avg_weight)
        };
    };
    auto va = vec(a);
    auto vb = vec(b);
    double dot = 0.0, na = 0.0, nb = 0.0;
    for (size_t i = 0; i < 4; ++i) {
        dot += va[i] * vb[i];
        na += va[i] * va[i];
        nb += vb[i] * vb[i];
    }
    if (na <= 0.0 || nb <= 0.0) return 0.0;
    return dot / (std::sqrt(na) * std::sqrt(nb));
}

int run_relation_analogy(const IndexDB& db, const AnalogyOptions& opts, std::ostream& out, const ColorPalette& pal) {
    auto profs = compute_all_rel_profiles(db,opts.min_weight);

    // If no target and no custom relation, list structural profiles of all relations
    if (opts.target.empty() && opts.rules.custom_rels.empty()) {
        std::sort(profs.begin(), profs.end(), [](const RelStructProfile& a, const RelStructProfile& b) {
            return a.edges > b.edges;
        });
        if (opts.format == OutputFormat::Json) {
            out << "[\n";
            for (size_t i = 0; i < profs.size(); ++i) {
                const auto& p = profs[i];
                out << "  {\"relation\":\"" << json_escape(p.name)
                    << "\",\"edges\":" << p.edges
                    << ",\"symmetry\":" << std::fixed << std::setprecision(4) << p.sym_ratio
                    << ",\"fan_out\":" << p.fan_out
                    << ",\"fan_in\":" << p.fan_in
                    << ",\"avg_weight\":" << p.avg_weight << "}";
                if (i + 1 < profs.size()) out << ",";
                out << "\n";
            }
            out << "]\n";
        } else {
            out << std::left << std::setw(26) << "RELATION"
                << std::right << std::setw(11) << "EDGES"
                << std::setw(10) << "SYMMETRY"
                << std::setw(10) << "FAN_OUT"
                << std::setw(10) << "FAN_IN"
                << std::setw(10) << "AVG_W" << "\n";
            out << std::string(77, '-') << "\n";
            for (const auto& p : profs) {
                out << std::left << std::setw(26) << p.name
                    << std::right << std::setw(11) << p.edges
                    << std::setw(10) << std::fixed << std::setprecision(3) << p.sym_ratio
                    << std::setw(10) << std::fixed << std::setprecision(2) << p.fan_out
                    << std::setw(10) << std::fixed << std::setprecision(2) << p.fan_in
                    << std::setw(10) << std::fixed << std::setprecision(2) << p.avg_weight << "\n";
            }
        }
        return static_cast<int>(ExitCode::Ok);
    }

    // Build pair set for target relation (built-in or custom defined!)
    std::string target_name = opts.target;
    if (target_name.empty() && !opts.rules.custom_rels.empty()) {
        if(opts.rules.custom_rels.size()!=1){std::cerr<<"select a custom relation explicitly\n";return static_cast<int>(ExitCode::Usage);}
        target_name = opts.rules.custom_rels.begin()->second.name;
    }

    FlatPairSet target_pairs(65536);
    RelStructProfile target_prof;
    target_prof.name = target_name;
    std::optional<uint16_t> target_rid = db.find_rel(target_name);

    if (const auto* def = opts.rules.find_custom_rel(target_name)) {
        target_rid.reset(); // custom definition shadows builtin
        std::map<uint64_t,float> materialized;
        constexpr size_t pair_budget=400000, work_budget=5000000;
        size_t work=0;bool capped=false;
        auto eligible=[&](float w){return std::isfinite(w)&&w>=opts.min_weight;};
        for(const auto& chain:def->alternatives){
            if(chain.steps.empty()||chain.steps.size()>8){std::cerr<<"custom relation supports 1..8 steps\n";return static_cast<int>(ExitCode::Usage);}
            std::vector<uint16_t> ids;for(const auto& step:chain.steps){auto id=db.find_rel(step.rel_name);if(!id){std::cerr<<"unknown or non-builtin composition step: "<<step.rel_name<<"\n";return static_cast<int>(ExitCode::Usage);}ids.push_back(*id);}
            std::function<void(uint32_t,uint32_t,size_t,float)> walk=[&](uint32_t root,uint32_t node,size_t i,float weight){
                if(capped||was_interrupted())return;
                if(i==ids.size()){auto [it,inserted]=materialized.try_emplace(pack_pair(root,node),weight);if(!inserted)it->second=std::max(it->second,weight);if(materialized.size()>pair_budget)capped=true;return;}
                for(bool out:{true,false}){auto dir=chain.steps[i].dir;if((dir==Direction::Out&&!out)||(dir==Direction::In&&out))continue;for(const auto& e:out?db.out_edges(node):db.in_edges(node)){if(++work>work_budget){capped=true;return;}if(e.rel_id!=ids[i]||!eligible(e.weight))continue;walk(root,e.target,i+1,std::min(weight,e.weight));if(capped||was_interrupted())return;}}
            };
            for(const auto& e:db.rel_edges(ids[0])){if(++work>work_budget){capped=true;break;}if(!eligible(e.weight))continue;auto dir=chain.steps[0].dir;if(dir!=Direction::In)walk(e.src,e.dst,1,e.weight);if(dir!=Direction::Out)walk(e.dst,e.src,1,e.weight);if(capped||was_interrupted())break;}
            if(capped||was_interrupted())break;
        }
        if(was_interrupted())return static_cast<int>(ExitCode::Interrupted);
        if(capped){std::cerr<<"custom relation materialization exceeded explicit budget; no misleading partial statistics emitted\n";return static_cast<int>(ExitCode::Runtime);}
        std::unordered_set<uint32_t> srcs,dsts;double wsum=0;uint64_t sym=0;
        for(const auto& [key,w]:materialized){auto u=static_cast<uint32_t>(key>>32),v=static_cast<uint32_t>(key);target_pairs.insert(key);srcs.insert(u);dsts.insert(v);wsum+=w;if(materialized.count(pack_pair(v,u)))++sym;}
        target_prof.edges=materialized.size();target_prof.sym_edges=sym;
        if(target_prof.edges){target_prof.sym_ratio=double(sym)/target_prof.edges;target_prof.fan_out=double(target_prof.edges)/srcs.size();target_prof.fan_in=double(target_prof.edges)/dsts.size();target_prof.avg_weight=wsum/target_prof.edges;}
    } else if (target_rid) {
        target_prof = profs[*target_rid];
        target_name = target_prof.name;
        for (const auto& e : db.rel_edges(*target_rid)) {
            if(!std::isfinite(e.weight)||e.weight<opts.min_weight)continue;
            target_pairs.insert(pack_pair(e.src, e.dst));
        }
    } else {
        std::cerr << "cnet analogy: unknown relation '" << target_name << "'\n";
        return static_cast<int>(ExitCode::NoResult);
    }

    struct MatchRow {
        std::string name;
        uint64_t edges;
        uint64_t direct_overlap;
        uint64_t inverse_overlap;
        double jaccard_direct;
        double jaccard_inv;
        double struct_sim;
        double score;
        std::string kind;
    };

    std::vector<MatchRow> rows;
    for (const auto& p : profs) {
        if (target_rid && p.rel_id == *target_rid) continue;
        uint64_t dir_ov = 0;
        uint64_t inv_ov = 0;
        for (const auto& e : db.rel_edges(p.rel_id)) {
            if(!std::isfinite(e.weight)||e.weight<opts.min_weight)continue;
            if (target_pairs.contains(pack_pair(e.src, e.dst))) ++dir_ov;
            if (target_pairs.contains(pack_pair(e.dst, e.src))) ++inv_ov;
        }
        uint64_t u_dir = target_pairs.size() + p.edges - dir_ov;
        uint64_t u_inv = target_pairs.size() + p.edges - inv_ov;
        double j_dir = u_dir > 0 ? static_cast<double>(dir_ov) / u_dir : 0.0;
        double j_inv = u_inv > 0 ? static_cast<double>(inv_ov) / u_inv : 0.0;
        double oc_dir = std::min(target_pairs.size(), p.edges) > 0
            ? static_cast<double>(dir_ov) / std::min<uint64_t>(target_pairs.size(), p.edges) : 0.0;
        double oc_inv = std::min(target_pairs.size(), p.edges) > 0
            ? static_cast<double>(inv_ov) / std::min<uint64_t>(target_pairs.size(), p.edges) : 0.0;
        double ssim = structural_cosine(target_prof, p);

        double score = std::max(j_dir, j_inv) * 3.0 + std::max(oc_dir, oc_inv) * 1.5 + ssim * 0.5;
        std::string kind = "PROFILE_SIMILARITY";
        if (j_dir > 0.1 || oc_dir > 0.25) {
            kind = (oc_dir > 0.5 && p.edges < target_pairs.size()) ? "HIGH_DIRECT_OVERLAP" : "DIRECT_OVERLAP";
        } else if (j_inv > 0.05 || oc_inv > 0.15) {
            kind = "REVERSED_OVERLAP";
        }

        rows.push_back(MatchRow{p.name, p.edges, dir_ov, inv_ov, j_dir, j_inv, ssim, score, kind});
    }

    std::sort(rows.begin(), rows.end(), [](const MatchRow& a, const MatchRow& b) {
        return a.score != b.score ? a.score > b.score : a.name < b.name;
    });
    if (opts.limit > 0 && static_cast<int>(rows.size()) > opts.limit) {
        rows.resize(opts.limit);
    }

    if (opts.format == OutputFormat::Json) {
        out << "{\n  \"target\": \"" << json_escape(target_name) << "\",\n  \"target_edges\":"<<target_prof.edges<<",\"target_symmetry\":"<<target_prof.sym_ratio<<",\"target_avg_weight\":"<<target_prof.avg_weight<<",\n  \"matches\": [\n";
        for (size_t i = 0; i < rows.size(); ++i) {
            const auto& r = rows[i];
            out << "    {\"relation\":\"" << json_escape(r.name)
                << "\",\"kind\":\"" << r.kind
                << "\",\"score\":" << std::fixed << std::setprecision(4) << r.score
                << ",\"edges\":" << r.edges
                << ",\"direct_overlap\":" << r.direct_overlap
                << ",\"inverse_overlap\":" << r.inverse_overlap
                << ",\"jaccard_direct\":" << r.jaccard_direct
                << ",\"jaccard_inverse\":" << r.jaccard_inv
                << ",\"structural_sim\":" << r.struct_sim << "}";
            if (i + 1 < rows.size()) out << ",";
            out << "\n";
        }
        out << "  ]\n}\n";
    } else if (opts.format == OutputFormat::Tsv) {
        out << "relation\tkind\tscore\tedges\tdirect_overlap\tinverse_overlap\tstruct_sim\n";
        for (const auto& r : rows) {
            out << r.name << "\t" << r.kind << "\t" << std::fixed << std::setprecision(4) << r.score
                << "\t" << r.edges << "\t" << r.direct_overlap << "\t" << r.inverse_overlap
                << "\t" << r.struct_sim << "\n";
        }
    } else {
        out << pal.bold_cyan << "Relation overlap & profile similarity for: " << target_name << pal.reset
            << " (" << target_pairs.size() << " edges, sym=" << std::fixed << std::setprecision(2)
            << target_prof.sym_ratio << ", fan_out=" << target_prof.fan_out << ")\n\n";
        out << std::left << std::setw(24) << "RELATION"
            << std::setw(19) << "KIND"
            << std::right << std::setw(8) << "SCORE"
            << std::setw(10) << "DIRECT"
            << std::setw(10) << "INVERSE"
            << std::setw(10) << "STRUCT" << "\n";
        out << std::string(81, '-') << "\n";
        for (const auto& r : rows) {
            out << std::left << std::setw(24) << r.name
                << std::setw(19) << r.kind
                << std::right << std::setw(8) << std::fixed << std::setprecision(3) << r.score
                << std::setw(10) << r.direct_overlap
                << std::setw(10) << r.inverse_overlap
                << std::setw(10) << std::fixed << std::setprecision(3) << r.struct_sim << "\n";
        }
    }
    return static_cast<int>(ExitCode::Ok);
}

int run_pair_analogy(const IndexDB& db, const GlobalConfig& gcfg, const AnalogyOptions& opts, std::ostream& out, const ColorPalette& pal) {
    using namespace structure;
    using Pair = std::pair<uint32_t, uint32_t>;
    auto resolve = [&](const std::string& raw) -> std::optional<Pair> {
        auto sep = raw.find(':');
        if (sep == std::string::npos || sep == 0 || sep + 1 == raw.size() || raw.find(':', sep + 1) != std::string::npos) {
            std::cerr << "cnet analogy: expected A:B pair\n";
            return {};
        }
        auto one = [&](std::string_view x) -> std::optional<uint32_t> {
            auto uri = normalize_concept(x, gcfg.lang);
            auto ids = db.find_nodes_matching(uri, opts.include_senses);
            if (ids.size() == 1) return ids.front();
            std::cerr << "unresolved or ambiguous endpoint " << uri << "; choose exact URI from:";
            for (auto id : db.find_nodes_matching(uri, true)) std::cerr << " " << db.node_uri(id);
            std::cerr << "\n";
            return {};
        };
        auto a = one(std::string_view(raw).substr(0, sep));
        auto b = one(std::string_view(raw).substr(sep + 1));
        if (!a || !b || *a == *b) {
            if (a && b) std::cerr << "cnet analogy: pair endpoints must be distinct\n";
            return {};
        }
        return Pair{*a, *b};
    };

    if (opts.edge_cap < 1 || opts.edge_cap > 1024 || opts.candidate_budget < 1 || opts.candidate_budget > 1000000 || !std::isfinite(opts.min_weight)) {
        return static_cast<int>(ExitCode::Usage);
    }

    std::vector<uint16_t> allowed;
    if (!opts.rel_filter.empty()) {
        for (auto raw : split_sv(opts.rel_filter, ',')) {
            auto id = db.find_rel(trim(raw));
            if (!id) {
                std::cerr << "unknown relation filter: " << raw << "\n";
                return static_cast<int>(ExitCode::Usage);
            }
            allowed.push_back(*id);
        }
    }

    auto seed = resolve(opts.target);
    if (!seed) return static_cast<int>(ExitCode::NoResult);
    auto [a, b] = *seed;
    RelIdfMap rel_idf = build_rel_idf(db);

    auto profile = [&](Pair p, bool explain = false) {
        return extract(db, p.first, p.second, opts.min_weight, opts.edge_cap, allowed, explain);
    };
    auto q = profile(*seed, true);

    auto str = [&](std::string_view x) { out << '"' << json_escape(x) << '"'; };
    auto pair_json = [&](Pair p) { out << '['; str(db.node_uri(p.first)); out << ','; str(db.node_uri(p.second)); out << ']'; };
    auto emit_features = [&](const Features& f) {
        out << '[';
        bool first = true;
        for (const auto& [k, v] : f) {
            if (!first) out << ',';
            first = false;
            out << "{\"key\":"; str(k);
            out << ",\"count\":" << v.count << ",\"witnesses\":[";
            for (size_t i = 0; i < v.witnesses.size(); ++i) {
                if (i) out << ',';
                str(v.witnesses[i]);
            }
            out << "]}";
        }
        out << ']';
    };
    auto emit_profile = [&](const Profile& p) {
        out << "{\"truncated\":" << (p.truncated ? "true" : "false")
            << ",\"direct\":"; emit_features(p.direct);
        out << ",\"roles\":"; emit_features(p.roles);
        out << ",\"bridges\":"; emit_features(p.bridges);
        out << ",\"lexical\":"; emit_features(p.lexical);
        out << ",\"neighbor_shapes\":"; emit_features(p.shapes);
        out << '}';
    };
    auto emit_score = [&](const Comparison& c) {
        out << "\"score\":" << c.score
            << ",\"direct\":" << c.direct
            << ",\"roles\":" << c.roles
            << ",\"bridges\":" << c.bridges
            << ",\"lexical\":" << c.lexical
            << ",\"shapes\":" << c.shapes
            << ",\"rooted_incidence_isomorphic\":" << (c.exact_decidable ? (c.exact_star ? "true" : "false") : "null")
            << ",\"role_evidence\":" << (c.evidence ? "true" : "false");
    };

    out << std::fixed << std::setprecision(6);

    if (!opts.compare_pair.empty()) {
        auto target = resolve(opts.compare_pair);
        if (!target) return static_cast<int>(ExitCode::NoResult);
        auto p = profile(*target, true);
        auto c = compare(q, p, &rel_idf);
        if (opts.format == OutputFormat::Json) {
            out << "{\"method\":\"rooted_motif_baseline_v1\",\"pair\":"; pair_json(*seed);
            out << ",\"candidate\":"; pair_json(*target);
            out << ','; emit_score(c);
            out << ",\"query_profile\":"; emit_profile(q);
            out << ",\"candidate_profile\":"; emit_profile(p);
            out << ",\"correspondence\":[";
            if (c.exact_star) {
                bool first = true;
                auto mapping = [&](uint32_t x, uint32_t y) {
                    if (!first) out << ',';
                    first = false;
                    out << '['; str(db.node_uri(x)); out << ','; str(db.node_uri(y)); out << ']';
                };
                mapping(a, target->first);
                mapping(b, target->second);
                for (const auto& [k, ids] : q.groups) {
                    const auto& other = p.groups.at(k);
                    for (size_t i = 0; i < ids.size(); ++i) mapping(ids[i], other[i]);
                }
            }
            out << "]}\n";
        } else if (opts.format == OutputFormat::Tsv) {
            out << "pair_a\tpair_b\tcand_x\tcand_y\tscore\tdirect\troles\tbridges\tlexical\tshapes\texact_star\ttruncated\n";
            out << db.node_uri(a) << '\t' << db.node_uri(b) << '\t'
                << db.node_uri(target->first) << '\t' << db.node_uri(target->second) << '\t'
                << c.score << '\t' << c.direct << '\t' << c.roles << '\t' << c.bridges << '\t'
                << c.lexical << '\t' << c.shapes << '\t'
                << (c.exact_decidable ? (c.exact_star ? "true" : "false") : "null") << '\t'
                << ((q.truncated || p.truncated) ? 1 : 0) << '\n';
        } else {
            out << pal.bold_cyan << "Pair comparison: "
                << concept_label(db.node_uri(a)) << " : " << concept_label(db.node_uri(b))
                << "  vs  "
                << concept_label(db.node_uri(target->first)) << " : " << concept_label(db.node_uri(target->second))
                << pal.reset << "\n\n";
            out << std::fixed << std::setprecision(4)
                << "  score      : " << c.score << "\n"
                << "  direct     : " << c.direct << "\n"
                << "  roles      : " << c.roles << "\n"
                << "  bridges    : " << c.bridges << "\n"
                << "  shapes     : " << c.shapes << "\n"
                << "  lexical    : " << c.lexical << "\n"
                << "  exact_star : " << (c.exact_decidable ? (c.exact_star ? "true" : "false") : "unknown (truncated)") << "\n";
        }
        return static_cast<int>(ExitCode::Ok);
    }

    struct Anchor { uint16_t rid; bool out; };
    std::vector<Anchor> anchors;
    auto parse_anchor = [&](const std::string& k) -> std::optional<Anchor> {
        auto rid = db.find_rel(k.substr(1));
        if (!rid) return {};
        return Anchor{*rid, k[0] == '>'};
    };
    for (const auto& [k, v] : q.direct) {
        if (auto anc = parse_anchor(k)) anchors.push_back(*anc);
    }
    std::vector<std::pair<Anchor, Anchor>> bridges;
    for (const auto& [k, v] : q.bridges) {
        auto sep = k.find('|');
        auto l = parse_anchor(k.substr(0, sep));
        auto r = parse_anchor(k.substr(sep + 1));
        if (l && r) bridges.emplace_back(*l, *r);
    }
    if (anchors.empty() && bridges.empty()) {
        std::cerr << "no direct or shared-neighbor anchor for retrieval; use --compare to evaluate arbitrary pairs\n";
        return static_cast<int>(ExitCode::NoResult);
    }

    auto frequency = [&](Anchor x) { return db.rel_edges(x.rid).size(); };
    std::sort(anchors.begin(), anchors.end(), [&](auto x, auto y) {
        return std::tuple(frequency(x), x.rid, x.out) < std::tuple(frequency(y), y.rid, y.out);
    });
    std::sort(bridges.begin(), bridges.end(), [&](auto x, auto y) {
        auto key = [&](auto z) {
            return std::tuple(
                std::min(frequency(z.first), frequency(z.second)),
                std::max(frequency(z.first), frequency(z.second)),
                z.first.rid, z.second.rid, z.first.out, z.second.out
            );
        };
        return key(x) < key(y);
    });

    struct Row { Pair p; Comparison c; bool truncated; };
    std::vector<Row> rows;
    rows.reserve(std::min<size_t>(opts.candidate_budget, 16384));
    std::unordered_set<uint64_t> seen;
    std::unordered_map<uint32_t, size_t> per_x_count;
    bool budget_hit = false, work_hit = false;
    size_t scanned = 0;
    const size_t total_budget = static_cast<size_t>(opts.candidate_budget);
    const size_t work_budget = std::max<size_t>(1000000, total_budget * 100);
    const size_t max_per_x = std::max<size_t>(4, std::min<size_t>(12, total_budget / 100));
    const size_t max_per_hub = std::max<size_t>(8, std::min<size_t>(32, total_budget / 50));
    const size_t max_hub_scan = 256;
    std::string_view a_lang = concept_lang(db.node_uri(a));
    std::string_view b_lang = concept_lang(db.node_uri(b));
    std::string_view a_base = concept_base_uri(db.node_uri(a));
    std::string_view b_base = concept_base_uri(db.node_uri(b));

    auto stopped = [&]() { return budget_hit || work_hit || was_interrupted(); };
    auto work = [&]() {
        if (scanned >= work_budget) { work_hit = true; return false; }
        ++scanned;
        return !stopped();
    };
    auto eligible = [&](float weight) { return std::isfinite(weight) && weight >= opts.min_weight; };
    auto consider = [&](Pair p, bool enforce_x_cap) -> bool {
        if (p.first == p.second || p == *seed) return false;
        std::string_view u1 = db.node_uri(p.first);
        std::string_view u2 = db.node_uri(p.second);
        if (concept_lang(u1) != a_lang || concept_lang(u2) != b_lang) return false;
        // Cross-pair baseline: avoid lexical copies or reuse of either query endpoint.
        std::string_view b1 = concept_base_uri(u1);
        std::string_view b2 = concept_base_uri(u2);
        if (b1 == a_base || b1 == b_base || b2 == a_base || b2 == b_base) return false;
        if (enforce_x_cap && per_x_count[p.first] >= max_per_x) return false;
        if (!seen.insert(pack_pair(p.first, p.second)).second) return false;
        if (rows.size() >= total_budget) { budget_hit = true; return false; }
        ++per_x_count[p.first];
        auto candidate = profile(p);
        rows.push_back({p, compare(q, candidate, &rel_idf), candidate.truncated});
        if (rows.size() >= total_budget) budget_hit = true;
        return true;
    };

    // Split budget between direct anchors (prioritized when present) and bridge motifs
    size_t anchor_budget = anchors.empty() ? 0 : (bridges.empty() ? total_budget : (total_budget * 6) / 10);
    if (!anchors.empty()) {
        for (size_t ai = 0; ai < anchors.size() && !stopped(); ++ai) {
            size_t rem_anchors = anchors.size() - ai;
            size_t used_so_far = rows.size();
            if (used_so_far >= anchor_budget) break;
            size_t quota = std::max<size_t>(1, (anchor_budget - used_so_far + rem_anchors - 1) / rem_anchors);
            size_t added = 0;
            const auto& anchor = anchors[ai];
            for (const auto& e : db.rel_edges(anchor.rid)) {
                if (!work()) break;
                if (e.weight < opts.min_weight) break;
                if (!eligible(e.weight)) continue;
                Pair cand = anchor.out ? Pair{e.src, e.dst} : Pair{e.dst, e.src};
                if (consider(cand, true)) {
                    if (++added >= quota) break;
                }
                if (stopped()) break;
            }
        }
    }

    // Bridge retrieval: A--z--B with per-bridge, per-hub, and per-source diversity caps
    if (!bridges.empty() && !stopped()) {
        for (size_t bi = 0; bi < bridges.size() && !stopped(); ++bi) {
            if (rows.size() >= total_budget) { budget_hit = true; break; }
            size_t rem_bridges = bridges.size() - bi;
            size_t quota = std::max<size_t>(1, (total_budget - rows.size() + rem_bridges - 1) / rem_bridges);
            size_t added = 0;
            auto [left, right] = bridges[bi];
            bool swap = frequency(right) < frequency(left);
            Anchor first = swap ? right : left;
            Anchor second = swap ? left : right;
            std::unordered_map<uint32_t, size_t> per_hub_count;
            for (const auto& e : db.rel_edges(first.rid)) {
                if (!work()) break;
                if (e.weight < opts.min_weight) break;
                if (!eligible(e.weight)) continue;
                uint32_t x = first.out ? e.src : e.dst;
                uint32_t z = first.out ? e.dst : e.src;
                if (x == z) continue;
                size_t& hub_added = per_hub_count[z];
                if (hub_added >= max_per_hub) continue;
                size_t hub_scanned = 0;
                for (const auto& f : second.out ? db.in_edges(z) : db.out_edges(z)) {
                    if (!work()) break;
                    if (f.weight < opts.min_weight) break;
                    if (++hub_scanned > max_hub_scan) break;
                    if (f.rel_id != second.rid || !eligible(f.weight) || f.target == z) continue;
                    Pair cand = swap ? Pair{f.target, x} : Pair{x, f.target};
                    if (consider(cand, true)) {
                        ++hub_added;
                        if (++added >= quota || hub_added >= max_per_hub) break;
                    }
                    if (stopped()) break;
                }
                if (added >= quota || stopped()) break;
            }
        }
    }

    // If budget still remains after capped passes, top up from anchors (without x-cap)
    if (!anchors.empty() && !stopped() && rows.size() < total_budget) {
        for (const auto& anchor : anchors) {
            if (stopped()) break;
            for (const auto& e : db.rel_edges(anchor.rid)) {
                if (!work()) break;
                if (e.weight < opts.min_weight) break;
                if (!eligible(e.weight)) continue;
                consider(anchor.out ? Pair{e.src, e.dst} : Pair{e.dst, e.src}, false);
                if (stopped()) break;
            }
        }
    }

    if (was_interrupted()) return static_cast<int>(ExitCode::Interrupted);
    size_t evaluated = rows.size();
    std::sort(rows.begin(), rows.end(), [](const Row& x, const Row& y) {
        if (x.c.score != y.c.score) return x.c.score > y.c.score;
        if (x.c.lexical != y.c.lexical) return x.c.lexical > y.c.lexical;
        return x.p < y.p;
    });
    if (opts.limit > 0 && rows.size() > static_cast<size_t>(opts.limit)) rows.resize(opts.limit);

    if (opts.format == OutputFormat::Json) {
        out << "{\"method\":\"rooted_motif_baseline_v1\",\"retrieval\":\"direct_then_bridge_bounded\",\"pair\":"; pair_json(*seed);
        out << ",\"candidate_budget\":" << opts.candidate_budget
            << ",\"evaluated\":" << evaluated
            << ",\"scanned\":" << scanned
            << ",\"budget_hit\":" << (budget_hit ? "true" : "false")
            << ",\"work_budget\":" << work_budget
            << ",\"work_budget_hit\":" << (work_hit ? "true" : "false")
            << ",\"edge_cap\":" << opts.edge_cap
            << ",\"query_profile\":"; emit_profile(q);
        out << ",\"analogies\":[";
        for (size_t i = 0; i < rows.size(); ++i) {
            if (i) out << ',';
            const auto& r = rows[i];
            out << "{\"x\":"; str(db.node_uri(r.p.first));
            out << ",\"y\":"; str(db.node_uri(r.p.second));
            out << ','; emit_score(r.c);
            out << ",\"truncated\":" << (r.truncated ? "true" : "false") << '}';
        }
        out << "]}\n";
    } else if (opts.format == OutputFormat::Tsv) {
        if (!gcfg.quiet) {
            std::cerr << "[analogy] candidates=" << evaluated
                      << " budget_hit=" << budget_hit
                      << " work_budget_hit=" << work_hit
                      << " query_truncated=" << q.truncated << "\n";
        }
        out << "x\ty\tscore\tdirect\troles\tbridges\tlexical\tshapes\ttruncated\n";
        for (const auto& r : rows) {
            out << db.node_uri(r.p.first) << '\t' << db.node_uri(r.p.second) << '\t'
                << r.c.score << '\t' << r.c.direct << '\t' << r.c.roles << '\t'
                << r.c.bridges << '\t' << r.c.lexical << '\t' << r.c.shapes << '\t'
                << r.truncated << '\n';
        }
    } else {
        if (!gcfg.quiet) {
            std::cerr << "[analogy] rooted motif baseline; candidates=" << evaluated
                      << " budget_hit=" << budget_hit
                      << " work_budget_hit=" << work_hit
                      << " query_truncated=" << q.truncated << "\n";
        }
        out << pal.bold_cyan << "Analogous pairs to: "
            << concept_label(db.node_uri(a)) << " : " << concept_label(db.node_uri(b))
            << pal.reset << "\n\n";
        out << std::left << std::setw(38) << "PAIR"
            << std::right << std::setw(8) << "SCORE"
            << std::setw(8) << "DIRECT"
            << std::setw(8) << "ROLES"
            << std::setw(9) << "BRIDGES"
            << std::setw(8) << "SHAPES"
            << std::setw(7) << "TRUNC" << "\n";
        out << std::string(86, '-') << "\n";
        for (const auto& r : rows) {
            std::string pair_lbl = concept_label(db.node_uri(r.p.first)) + " : " + concept_label(db.node_uri(r.p.second));
            if (pair_lbl.size() > 36) pair_lbl = pair_lbl.substr(0, 35) + "~";
            out << std::left << std::setw(38) << pair_lbl
                << std::right << std::fixed << std::setprecision(3)
                << std::setw(8) << r.c.score
                << std::setw(8) << r.c.direct
                << std::setw(8) << r.c.roles
                << std::setw(9) << r.c.bridges
                << std::setw(8) << r.c.shapes
                << std::setw(7) << (r.truncated ? "yes" : "no") << "\n";
        }
    }
    return rows.empty() ? static_cast<int>(ExitCode::NoResult) : static_cast<int>(ExitCode::Ok);
}

int run_concept_analogy(const IndexDB& db, const GlobalConfig& gcfg, const AnalogyOptions& opts, std::ostream& out, const ColorPalette& pal) {
    std::string uri = normalize_concept(opts.target, gcfg.lang);
    auto seed_ids = db.find_nodes_matching(uri, opts.include_senses);
    if (seed_ids.empty()) {
        std::cerr << "cnet analogy: concept not found: " << uri << "\n";
        return static_cast<int>(ExitCode::NoResult);
    }

    std::unordered_set<uint16_t> allowed_rels;
    if (!opts.rel_filter.empty()) {
        for (auto sv : split_sv(opts.rel_filter, ',')) {
            if (auto rid = db.find_rel(trim(sv))) allowed_rels.insert(*rid); else {std::cerr<<"unknown relation filter: "<<sv<<"\n";return static_cast<int>(ExitCode::Usage);}
        }
    }

    struct Feature {
        uint16_t rel_id;
        bool outgoing;
        uint32_t neighbor;
        float weight;
    };
    std::vector<Feature> features;
    std::unordered_set<uint32_t> seed_set(seed_ids.begin(), seed_ids.end());

    for (uint32_t sid : seed_ids) {
        for (const auto& e : db.out_edges(sid)) {
            if (e.weight < opts.min_weight) break;
            if (!allowed_rels.empty() && !allowed_rels.count(e.rel_id)) continue;
            features.push_back(Feature{e.rel_id, true, e.target, e.weight});
        }
        for (const auto& e : db.in_edges(sid)) {
            if (e.weight < opts.min_weight) break;
            if (!allowed_rels.empty() && !allowed_rels.count(e.rel_id)) continue;
            features.push_back(Feature{e.rel_id, false, e.target, e.weight});
        }
    }
    std::sort(features.begin(), features.end(), [](const Feature& a, const Feature& b) {
        return a.weight > b.weight;
    });
    if (features.size() > 80) features.resize(80);

    // Inverted CSR lookup: accumulate structural similarity over candidates sharing relational features
    struct CandInfo {
        double score = 0.0;
        int shared_features = 0;
        std::vector<std::string> witnesses;
    };
    std::unordered_map<uint32_t, CandInfo> cands;
    cands.reserve(4096);

    for (const auto& f : features) {
        if (was_interrupted()) return static_cast<int>(ExitCode::Interrupted);
        auto span = f.outgoing ? db.in_edges(f.neighbor) : db.out_edges(f.neighbor);
        double idf = 1.0 / std::log2(2.0 + static_cast<double>(span.size()));
        size_t scanned = 0;
        for (const auto& e : span) {
            if (++scanned > 1500) break; // guard mega-hubs
            if (e.rel_id != f.rel_id || e.weight<opts.min_weight || !std::isfinite(e.weight)) continue;
            if (seed_set.count(e.target)) continue;
            if (concept_base_uri(db.node_uri(e.target)) == concept_base_uri(uri)) continue;

            auto& info = cands[e.target];
            info.score += static_cast<double>(std::min(f.weight, e.weight)) * idf;
            info.shared_features++;
            if (info.witnesses.size() < 4) {
                std::string w = std::string(db.rel_name(f.rel_id)) + ":" + concept_label(db.node_uri(f.neighbor), false);
                info.witnesses.push_back(std::move(w));
            }
        }
    }

    struct Ranked {
        uint32_t id;
        double score;
        int shared;
        std::vector<std::string> witnesses;
    };
    std::vector<Ranked> ranked;
    ranked.reserve(cands.size());
    for (auto& kv : cands) {
        ranked.push_back(Ranked{kv.first, kv.second.score, kv.second.shared_features, std::move(kv.second.witnesses)});
    }
    std::sort(ranked.begin(), ranked.end(), [](const Ranked& a, const Ranked& b) {
        return a.score != b.score ? a.score > b.score : a.id < b.id;
    });
    if (opts.limit > 0 && static_cast<int>(ranked.size()) > opts.limit) {
        ranked.resize(opts.limit);
    }

    if (opts.format == OutputFormat::Json) {
        out << "{\n  \"concept\": \"" << json_escape(uri) << "\",\n  \"analogies\": [\n";
        for (size_t i = 0; i < ranked.size(); ++i) {
            const auto& r = ranked[i];
            out << "    {\"uri\":\"" << json_escape(db.node_uri(r.id))
                << "\",\"label\":\"" << json_escape(concept_label(db.node_uri(r.id)))
                << "\",\"score\":" << std::fixed << std::setprecision(4) << r.score
                << ",\"shared_features\":" << r.shared << "}";
            if (i + 1 < ranked.size()) out << ",";
            out << "\n";
        }
        out << "  ]\n}\n";
    } else if (opts.format == OutputFormat::Tsv) {
        out << "uri\tlabel\tscore\tshared_features\twitnesses\n";
        for (const auto& r : ranked) {
            out << db.node_uri(r.id) << "\t" << concept_label(db.node_uri(r.id)) << "\t"
                << std::fixed << std::setprecision(4) << r.score << "\t" << r.shared << "\t";
            for (size_t j = 0; j < r.witnesses.size(); ++j) {
                if (j > 0) out << ", ";
                out << r.witnesses[j];
            }
            out << "\n";
        }
    } else {
        out << pal.bold_cyan << "Structurally analogous concepts to: " << concept_label(uri) << pal.reset << "\n\n";
        out << std::left << std::setw(28) << "CONCEPT"
            << std::right << std::setw(8) << "SCORE"
            << std::setw(8) << "SHARED"
            << "  " << std::left << "SHARED RELATIONAL WITNESSES" << "\n";
        out << std::string(80, '-') << "\n";
        for (const auto& r : ranked) {
            out << std::left << std::setw(28) << concept_label(db.node_uri(r.id))
                << std::right << std::setw(8) << std::fixed << std::setprecision(2) << r.score
                << std::setw(8) << r.shared << "  " << std::left;
            for (size_t j = 0; j < r.witnesses.size(); ++j) {
                if (j > 0) out << ", ";
                out << r.witnesses[j];
            }
            out << "\n";
        }
    }
    return ranked.empty() ? static_cast<int>(ExitCode::NoResult) : static_cast<int>(ExitCode::Ok);
}

// Exact labeled subgraph isomorphism (--pattern "X -IsA-> Y; X -CapableOf-> Z")
struct PatternEdge {
    int u;
    int v;
    uint16_t rel_id;
};

int run_subgraph_isomorphism(const IndexDB& db, const GlobalConfig& gcfg, const AnalogyOptions& opts, std::ostream& out, const ColorPalette& pal) {
    std::vector<std::string> var_names;
    std::unordered_map<std::string, int> var_id;
    std::vector<std::optional<uint32_t>> fixed_node;
    std::vector<PatternEdge> pedges;
    bool missing_literal=false;

    auto intern_var = [&](std::string_view raw) -> int {
        std::string s = trim(raw);
        auto it = var_id.find(s);
        if (it != var_id.end()) return it->second;
        int id = static_cast<int>(var_names.size());
        var_names.push_back(s);
        var_id[s] = id;
        // Quoted literal or /c/... URI or lowercase single word starting with '=' is anchored constant
        if (s.rfind("/c/", 0) == 0 || (s.size() >= 2 && s.front() == '\'' && s.back() == '\'')) {
            std::string lit = (s.front() == '\'') ? s.substr(1, s.size() - 2) : s;
            std::string norm = normalize_concept(lit, gcfg.lang);
            fixed_node.push_back(db.find_node(norm));
            if(!fixed_node.back()){missing_literal=true;std::cerr<<"unknown anchored node: "<<norm<<"\n";}
        } else {
            fixed_node.push_back(std::nullopt);
        }
        return id;
    };

    if (!opts.pattern.empty()) {
        for (auto clause_sv : split_sv(opts.pattern, ';')) {
            std::string c = trim(clause_sv);
            if (c.empty()) continue;
            size_t lb = c.find(" -");
            if(lb!=std::string::npos)++lb; else lb=c.find('-');
            size_t rb = c.find("->");
            if (lb == std::string::npos || rb == std::string::npos || rb <= lb) {
                std::cerr << "cnet analogy: invalid pattern clause (expected 'X -Rel-> Y'): " << c << "\n";
                return static_cast<int>(ExitCode::Usage);
            }
            std::string lhs = trim(std::string_view(c).substr(0, lb));
            std::string rel = trim(std::string_view(c).substr(lb + 1, rb - (lb + 1)));
            std::string rhs = trim(std::string_view(c).substr(rb + 2));
            if (lhs.empty() || rel.empty() || rhs.empty()) {
                std::cerr << "cnet analogy: incomplete pattern clause: " << c << "\n";
                return static_cast<int>(ExitCode::Usage);
            }
            auto rid = db.find_rel(rel);
            if (!rid) {
                std::cerr << "cnet analogy: unknown relation in pattern: " << rel << "\n";
                return static_cast<int>(ExitCode::Usage);
            }
            int u = intern_var(lhs);
            int v = intern_var(rhs);
            pedges.push_back(PatternEdge{u, v, *rid});
        }
    } else if (!opts.target.empty()) {
        // Auto-extract a small 3-edge motif from target concept's top edges
        std::string uri = normalize_concept(opts.target, gcfg.lang);
        auto nid = db.find_node(uri);
        if (!nid) {
            std::cerr << "cnet analogy: concept not found for subgraph motif: " << uri << "\n";
            return static_cast<int>(ExitCode::NoResult);
        }
        std::unordered_set<uint16_t> allow_r;
        if (!opts.rel_filter.empty()) {
            for (auto sv : split_sv(opts.rel_filter, ',')) {
                if (auto r = db.find_rel(trim(sv))) allow_r.insert(*r); else {std::cerr<<"unknown relation filter: "<<sv<<"\n";return static_cast<int>(ExitCode::Usage);}
            }
        }
        int root_v = intern_var("X0");
        int count = 0;
        std::map<uint32_t,int> neighbor_vars{{*nid,root_v}};
        for (const auto& e : db.out_edges(*nid)) {
            if(!std::isfinite(e.weight)||e.weight<opts.min_weight)continue;
            if (!allow_r.empty() && !allow_r.count(e.rel_id)) continue;
            auto [it,inserted]=neighbor_vars.try_emplace(e.target,-1);
            if(inserted)it->second=intern_var("X" + std::to_string(count + 1));
            int tv=it->second;
            pedges.push_back(PatternEdge{root_v, tv, e.rel_id});
            if (++count >= 3) break;
        }
    }

    if(missing_literal)return static_cast<int>(ExitCode::NoResult);
    if (pedges.empty()) {
        std::cerr << "cnet analogy: empty subgraph pattern\n";
        return static_cast<int>(ExitCode::Usage);
    }

    const int V = static_cast<int>(var_names.size());
    std::vector<uint64_t> req_out(V, 0), req_in(V, 0);
    std::vector<std::vector<std::pair<int, uint16_t>>> adj_out(V), adj_in(V);
    for (const auto& pe : pedges) {
        if (pe.rel_id < kMaxMaskRels) {
            req_out[pe.u] |= (1ULL << pe.rel_id);
            req_in[pe.v] |= (1ULL << pe.rel_id);
        }
        adj_out[pe.u].push_back({pe.v, pe.rel_id});
        adj_in[pe.v].push_back({pe.u, pe.rel_id});
    }

    // Choose starting edge with rarest relation (or anchored vertex)
    size_t seed_edge = 0;
    uint64_t best_cnt = UINT64_MAX;
    for (size_t i = 0; i < pedges.size(); ++i) {
        uint64_t cnt = db.rel_edges(pedges[i].rel_id).size();
        if (fixed_node[pedges[i].u] || fixed_node[pedges[i].v]) cnt = 0;
        if (cnt < best_cnt) {
            best_cnt = cnt;
            seed_edge = i;
        }
    }

    std::vector<uint32_t> cur_map(V, UINT32_MAX);
    std::vector<bool> assigned(V, false);
    std::unordered_set<uint32_t> used_nodes;
    std::vector<std::vector<uint32_t>> solutions;
    std::set<std::vector<uint32_t>> unique_solutions;
    size_t search_steps=0; bool search_capped=false;
    constexpr size_t search_budget=5000000;

    auto node_ok = [&](int var, uint32_t nid) -> bool {
        if (fixed_node[var] && *fixed_node[var] != nid) return false;
        if (used_nodes.count(nid)) return false;
        auto m = db.node_masks(nid);
        if ((m.out_mask & req_out[var]) != req_out[var]) return false;
        if ((m.in_mask & req_in[var]) != req_in[var]) return false;
        // Verify edges to already-assigned neighbors
        for (const auto& [nv, rid] : adj_out[var]) {
            if (assigned[nv] || nv==var) {
                bool found = false;
                for (const auto& e : db.out_edges(nid)) {
                    if (e.rel_id == rid && e.target == (nv==var?nid:cur_map[nv]) && std::isfinite(e.weight) && e.weight>=opts.min_weight) { found = true; break; }
                }
                if (!found) return false;
            }
        }
        for (const auto& [pv, rid] : adj_in[var]) {
            if (assigned[pv] || pv==var) {
                bool found = false;
                for (const auto& e : db.in_edges(nid)) {
                    if (e.rel_id == rid && e.target == (pv==var?nid:cur_map[pv]) && std::isfinite(e.weight) && e.weight>=opts.min_weight) { found = true; break; }
                }
                if (!found) return false;
            }
        }
        return true;
    };

    // Backtracking solver over remaining unassigned variables connected to assigned frontier
    std::function<void()> backtrack = [&]() {
        if (was_interrupted()||search_capped) return;
        if (opts.limit > 0 && static_cast<int>(solutions.size()) >= opts.limit) return;

        // Pick next unassigned variable connected to an assigned variable (most constrained)
        int next_var = -1;
        int anchor_var = -1;
        bool anchor_is_out = true;
        uint16_t anchor_rid = 0;

        for (int v = 0; v < V; ++v) {
            if (assigned[v]) continue;
            for (const auto& [pv, rid] : adj_in[v]) {
                if (assigned[pv]) {
                    next_var = v; anchor_var = pv; anchor_is_out = true; anchor_rid = rid; break;
                }
            }
            if (next_var != -1) break;
            for (const auto& [nv, rid] : adj_out[v]) {
                if (assigned[nv]) {
                    next_var = v; anchor_var = nv; anchor_is_out = false; anchor_rid = rid; break;
                }
            }
            if (next_var != -1) break;
        }

        if (next_var == -1) {
            // Check if all assigned
            bool all_done = true;
            for (int v = 0; v < V; ++v) if (!assigned[v]) { all_done = false; next_var = v; break; }
            if (all_done) {
                if(unique_solutions.insert(cur_map).second)solutions.push_back(cur_map);
                return;
            }
            // Start a disconnected component using a fixed node or a relation posting list.
            auto try_node=[&](uint32_t nid){if(++search_steps>search_budget){search_capped=true;return;}if(!node_ok(next_var,nid))return;assigned[next_var]=true;cur_map[next_var]=nid;used_nodes.insert(nid);backtrack();used_nodes.erase(nid);assigned[next_var]=false;};
            if(fixed_node[next_var])try_node(*fixed_node[next_var]);
            else if(!adj_out[next_var].empty()||!adj_in[next_var].empty()){
                bool outgoing=!adj_out[next_var].empty();auto rid=outgoing?adj_out[next_var][0].second:adj_in[next_var][0].second;
                std::unordered_set<uint32_t> visited;
                for(const auto& e:db.rel_edges(rid)){if(++search_steps>search_budget){search_capped=true;break;}if(e.weight<opts.min_weight||!std::isfinite(e.weight))continue;auto nid=outgoing?e.src:e.dst;if(visited.insert(nid).second)try_node(nid);if(search_capped||was_interrupted()||(opts.limit>0&&solutions.size()>=static_cast<size_t>(opts.limit)))break;}
            }return;
        }

        auto adj = anchor_is_out ? db.out_edges(cur_map[anchor_var]) : db.in_edges(cur_map[anchor_var]);
        std::unordered_set<uint32_t> visited;
        for (const auto& e : adj) {
            if(++search_steps>search_budget){search_capped=true;return;}
            if (e.rel_id != anchor_rid || e.weight < opts.min_weight) continue;
            if(!std::isfinite(e.weight)||!visited.insert(e.target).second)continue;
            if (!node_ok(next_var, e.target)) continue;
            assigned[next_var] = true;
            cur_map[next_var] = e.target;
            used_nodes.insert(e.target);
            backtrack();
            used_nodes.erase(e.target);
            assigned[next_var] = false;
            if (opts.limit > 0 && static_cast<int>(solutions.size()) >= opts.limit) return;
        }
    };

    const auto& se = pedges[seed_edge];
    for (const auto& e : db.rel_edges(se.rel_id)) {
        if (was_interrupted()) return static_cast<int>(ExitCode::Interrupted);
        if (e.weight < opts.min_weight) break;
        if(++search_steps>search_budget){search_capped=true;break;}
        if(!std::isfinite(e.weight)|| (se.u==se.v && e.src!=e.dst))continue;
        if (!node_ok(se.u, e.src)) continue;
        assigned[se.u] = true;
        cur_map[se.u] = e.src;
        used_nodes.insert(e.src);

        if(se.u==se.v){backtrack();}
        else if (node_ok(se.v, e.dst)) {
            assigned[se.v] = true;
            cur_map[se.v] = e.dst;
            used_nodes.insert(e.dst);
            backtrack();
            used_nodes.erase(e.dst);
            assigned[se.v] = false;
        }

        used_nodes.erase(e.src);
        assigned[se.u] = false;
        if(search_capped)break;
        if (opts.limit > 0 && static_cast<int>(solutions.size()) >= opts.limit) break;
    }

    if(was_interrupted())return static_cast<int>(ExitCode::Interrupted);
    if(search_capped)std::cerr<<"pattern search budget exhausted; results incomplete\n";
    if(opts.limit>0&&solutions.size()>=static_cast<size_t>(opts.limit))std::cerr<<"pattern result limit reached; completeness unknown\n";
    if (opts.format == OutputFormat::Json) {
        out << "{\n  \"method\":\"injective_non_induced\",\n  \"search_budget_hit\":"<<(search_capped?"true":"false")<<",\"limit_reached\":"<<((opts.limit>0&&solutions.size()>=static_cast<size_t>(opts.limit))?"true":"false")<<",\n  \"variables\": [";
        for (int i = 0; i < V; ++i) {
            if (i > 0) out << ", ";
            out << "\"" << json_escape(var_names[i]) << "\"";
        }
        out << "],\n  \"matches\": [\n";
        for (size_t s = 0; s < solutions.size(); ++s) {
            out << "    {";
            for (int i = 0; i < V; ++i) {
                if (i > 0) out << ", ";
                out << "\"" << json_escape(var_names[i]) << "\": \"" << json_escape(db.node_uri(solutions[s][i])) << "\"";
            }
            out << "}";
            if (s + 1 < solutions.size()) out << ",";
            out << "\n";
        }
        out << "  ]\n}\n";
    } else if (opts.format == OutputFormat::Tsv) {
        for (int i = 0; i < V; ++i) {
            if (i > 0) out << "\t";
            out << var_names[i];
        }
        out << "\n";
        for (const auto& sol : solutions) {
            for (int i = 0; i < V; ++i) {
                if (i > 0) out << "\t";
                out << db.node_uri(sol[i]);
            }
            out << "\n";
        }
    } else {
        out << pal.bold_cyan << "Injective non-induced pattern matches (" << solutions.size() << " found):" << pal.reset << "\n\n";
        for (int i = 0; i < V; ++i) {
            out << std::left << std::setw(24) << var_names[i];
        }
        out << "\n" << std::string(24 * V, '-') << "\n";
        for (const auto& sol : solutions) {
            for (int i = 0; i < V; ++i) {
                out << std::left << std::setw(24) << concept_label(db.node_uri(sol[i]));
            }
            out << "\n";
        }
    }

    if(search_capped)return static_cast<int>(ExitCode::Runtime);
    return solutions.empty() ? static_cast<int>(ExitCode::NoResult) : static_cast<int>(ExitCode::Ok);
}

} // namespace

int run_analogy_command(const GlobalConfig& gcfg, AnalogyOptions& opts, const IndexDB* db) {
    if (!db || !db->is_open()) {
        std::cerr << "cnet analogy: whole-graph isomorphism/analogy requires a local index (run 'cnet index')\n";
        return static_cast<int>(ExitCode::Runtime);
    }

    if(!std::isfinite(opts.min_weight)||opts.limit<0)return static_cast<int>(ExitCode::Usage);
    AnalogyMode mode = opts.mode;
    if (mode == AnalogyMode::Auto) {
        if (!opts.pattern.empty()) {
            mode = AnalogyMode::Subgraph;
        } else if (opts.target.empty()) {
            mode = AnalogyMode::Relations;
        } else if (opts.target.find(':') != std::string::npos) {
            mode = AnalogyMode::Pair;
        } else if (db->find_rel(opts.target) || opts.rules.find_custom_rel(opts.target)) {
            mode = AnalogyMode::Relations;
        } else {
            mode = AnalogyMode::Concept;
        }
    }

    std::ofstream ofs;
    std::ostream* out = &std::cout;
    bool out_tty = isatty(STDOUT_FILENO);
    if (!opts.output_path.empty() && opts.output_path != "-") {
        ofs.open(opts.output_path);
        if (!ofs) {
            std::cerr << "cnet analogy: cannot open output file '" << opts.output_path << "'\n";
            return static_cast<int>(ExitCode::Runtime);
        }
        out = &ofs;
        out_tty = false;
    }

    ColorPalette pal = ColorPalette::create(gcfg.color_mode, out_tty);
    int rc = 0;
    switch (mode) {
        case AnalogyMode::Relations:
            rc = run_relation_analogy(*db, opts, *out, pal);
            break;
        case AnalogyMode::Pair:
            rc = run_pair_analogy(*db, gcfg, opts, *out, pal);
            break;
        case AnalogyMode::Concept:
            rc = run_concept_analogy(*db, gcfg, opts, *out, pal);
            break;
        case AnalogyMode::Subgraph:
            rc = run_subgraph_isomorphism(*db, gcfg, opts, *out, pal);
            break;
        case AnalogyMode::Auto:
            break;
    }
    out->flush();
    if (!*out) return static_cast<int>(ExitCode::Ok);
    return rc;
}

} // namespace cnet
