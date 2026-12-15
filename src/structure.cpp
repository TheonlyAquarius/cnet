#include "structure.hpp"
#include "common.hpp"
#include <algorithm>
#include <cmath>
#include <set>
#include <tuple>

namespace cnet::structure {

namespace {

struct Leg {
    uint32_t neighbor;
    uint16_t rel;
    bool out;
};

std::string label(const IndexDB& db, const Leg& e) {
    return std::string(e.out ? ">" : "<") + std::string(db.rel_name(e.rel));
}

void add(Features& f, const std::string& k, const std::string& witness) {
    auto& x = f[k];
    ++x.count;
    if (!witness.empty() && x.witnesses.size() < 4) x.witnesses.push_back(witness);
}

std::string edge(const IndexDB& db, uint32_t u, const Leg& l) {
    return std::string(db.node_uri(u)) + " " + label(db, l) + " " + std::string(db.node_uri(l.neighbor));
}

bool allowed(uint16_t r, const std::vector<uint16_t>& rs) {
    return rs.empty() || std::find(rs.begin(), rs.end(), r) != rs.end();
}

std::vector<Leg> legs(
    const IndexDB& db,
    uint32_t u,
    uint32_t other,
    float min_weight,
    size_t cap,
    const std::vector<uint16_t>& rs,
    Profile& p
) {
    std::vector<Leg> result;
    std::set<std::tuple<uint32_t, uint16_t, bool>> seen;
    std::string_view u_lang = concept_lang(db.node_uri(u));
    for (bool out : {true, false}) {
        size_t kept = 0;
        for (const auto& e : out ? db.out_edges(u) : db.in_edges(u)) {
            if (!std::isfinite(e.weight)) continue;
            if (e.weight < min_weight) break; // CSR adjacency lists are sorted descending by weight
            if (!allowed(e.rel_id, rs)) continue;
            if (e.target == u || e.target == other) continue; // root-to-root is a separate channel
            if (concept_lang(db.node_uri(e.target)) != u_lang) continue;
            if (!seen.emplace(e.target, e.rel_id, out).second) continue;
            if (kept == cap) {
                p.truncated = true;
                break;
            }
            ++kept;
            result.push_back(Leg{e.target, e.rel_id, out});
        }
    }
    return result;
}

// Compute IDF weight for a feature key (direct ">Rel", role "A:>Rel", bridge ">R1|<R2", shape "A:>R1|B:<R2")
double key_weight(std::string_view key, const RelIdfMap* rel_idf) {
    if (!rel_idf || rel_idf->empty()) return 1.0;
    double sum = 0.0;
    int parts = 0;
    for (std::string_view part : split_sv(key, '|')) {
        if (part.size() >= 2 && (part[0] == 'A' || part[0] == 'B') && part[1] == ':') {
            part.remove_prefix(2);
        }
        if (!part.empty() && (part[0] == '>' || part[0] == '<')) {
            part.remove_prefix(1);
        }
        // Lexical keys append ":<uri>"; strip everything from ':' onward
        if (size_t colon = part.find(':'); colon != std::string_view::npos) {
            part = part.substr(0, colon);
        }
        auto it = rel_idf->find(std::string(part));
        sum += (it != rel_idf->end()) ? it->second : 1.0;
        ++parts;
    }
    return parts > 0 ? (sum / parts) : 1.0;
}

double jac(const Features& a, const Features& b, const RelIdfMap* rel_idf) {
    auto i = a.begin(), j = b.begin();
    double n = 0.0, d = 0.0;
    while (i != a.end() || j != b.end()) {
        if (j == b.end() || (i != a.end() && i->first < j->first)) {
            double w = key_weight(i->first, rel_idf);
            d += w * std::log1p(i->second.count);
            ++i;
        } else if (i == a.end() || j->first < i->first) {
            double w = key_weight(j->first, rel_idf);
            d += w * std::log1p(j->second.count);
            ++j;
        } else {
            double w = key_weight(i->first, rel_idf);
            double x = w * std::log1p(i->second.count);
            double y = w * std::log1p(j->second.count);
            n += std::min(x, y);
            d += std::max(x, y);
            ++i;
            ++j;
        }
    }
    return d > 0.0 ? (n / d) : 0.0; // absent evidence never earns credit
}

} // namespace

RelIdfMap build_rel_idf(const IndexDB& db) {
    RelIdfMap idf;
    double total = static_cast<double>(std::max<uint64_t>(1, db.num_edges()));
    for (uint16_t r = 0; r < db.num_rels(); ++r) {
        double cnt = static_cast<double>(std::max<uint64_t>(1, db.rel_edges(r).size()));
        idf[std::string(db.rel_name(r))] = std::log2(2.0 + total / cnt);
    }
    return idf;
}

Profile extract(
    const IndexDB& db,
    uint32_t a,
    uint32_t b,
    float min_weight,
    size_t cap,
    const std::vector<uint16_t>& rs,
    bool explain
) {
    Profile p;
    std::set<std::pair<uint16_t, bool>> direct;
    for (bool out : {true, false}) {
        for (const auto& e : out ? db.out_edges(a) : db.in_edges(a)) {
            if (!std::isfinite(e.weight)) continue;
            if (e.weight < min_weight) break;
            if (e.target == b && allowed(e.rel_id, rs) && direct.emplace(e.rel_id, out).second) {
                Leg l{b, e.rel_id, out};
                add(p.direct, label(db, l), explain ? edge(db, a, l) : "");
            }
        }
    }

    auto A = legs(db, a, b, min_weight, cap, rs, p);
    auto B = legs(db, b, a, min_weight, cap, rs, p);

    for (bool first : {true, false}) {
        for (const auto& l : first ? A : B) {
            auto u = first ? a : b;
            auto k = std::string(first ? "A:" : "B:") + label(db, l);
            auto w = explain ? edge(db, u, l) : "";
            add(p.roles, k, w);
            add(p.lexical, k + ":" + std::string(db.node_uri(l.neighbor)), w);
        }
    }

    // One signature per distinct neighbor, retaining all labelled incidences to both roots.
    std::map<uint32_t, std::vector<std::string>> incident;
    for (bool first : {true, false}) {
        for (const auto& l : first ? A : B) {
            incident[l.neighbor].push_back(std::string(first ? "A:" : "B:") + label(db, l));
        }
    }
    for (auto& [id, labels] : incident) {
        std::sort(labels.begin(), labels.end());
        std::string key;
        for (const auto& l : labels) {
            if (!key.empty()) key += '|';
            key += l;
        }
        add(p.shapes, key, explain ? std::string(db.node_uri(id)) : "");
        if (explain) p.groups[key].push_back(id);
    }

    std::multimap<uint32_t, Leg> by_neighbor;
    for (auto l : B) by_neighbor.emplace(l.neighbor, l);
    for (auto l : A) {
        auto [i, j] = by_neighbor.equal_range(l.neighbor);
        for (; i != j; ++i) {
            auto r = i->second;
            add(p.bridges, label(db, l) + "|" + label(db, r),
                explain ? (edge(db, a, l) + " ; " + edge(db, b, r)) : "");
        }
    }
    return p;
}

Comparison compare(const Profile& a, const Profile& b, const RelIdfMap* rel_idf) {
    Comparison c;
    c.direct = jac(a.direct, b.direct, rel_idf);
    c.roles = jac(a.roles, b.roles, rel_idf);
    c.bridges = jac(a.bridges, b.bridges, rel_idf);
    c.lexical = jac(a.lexical, b.lexical, nullptr);
    c.shapes = jac(a.shapes, b.shapes, rel_idf);
    c.evidence = !a.roles.empty() && !b.roles.empty();
    // Experimental fixed weights, not a calibrated probability; lexical overlap reported separately.
    c.score = 0.30 * c.direct + 0.20 * c.roles + 0.25 * c.bridges + 0.25 * c.shapes;

    auto same = [](const Features& x, const Features& y) {
        if (x.size() != y.size()) return false;
        auto j = y.begin();
        for (const auto& [k, v] : x) {
            if (k != j->first || v.count != j->second.count) return false;
            ++j;
        }
        return true;
    };
    c.exact_decidable = !a.truncated && !b.truncated;
    c.exact_star = c.exact_decidable && same(a.direct, b.direct) && same(a.shapes, b.shapes);
    return c;
}

} // namespace cnet::structure
