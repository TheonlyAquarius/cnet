#include "rules.hpp"

#include <charconv>
#include <fstream>
#include <iostream>
#include <sstream>

namespace cnet {

namespace {

bool parse_step(std::string_view raw, RelStep& step, std::string* err_out) {
    std::string s = trim(raw);
    if (s.empty()) {
        if (err_out) *err_out = "empty relation step";
        return false;
    }
    step.dir = Direction::Both;
    if (s.rfind("out:", 0) == 0 || s.rfind("->", 0) == 0) {
        step.dir = Direction::Out;
        s.erase(0, s[0] == 'o' ? 4 : 2);
    } else if (s.rfind("in:", 0) == 0 || s.rfind("<-", 0) == 0) {
        step.dir = Direction::In;
        s.erase(0, s[0] == 'i' ? 3 : 2);
    } else if (s.rfind("sym:", 0) == 0 || s.rfind("both:", 0) == 0) {
        step.dir = Direction::Both;
        s.erase(0, s[0] == 's' ? 4 : 5);
    }
    s = normalize_relation_name(s);
    if (s.empty()) {
        if (err_out) *err_out = "missing relation name in step";
        return false;
    }
    step.rel_name = std::move(s);
    return true;
}

} // namespace

bool parse_rel_expr(std::string_view expr, std::vector<RelChain>& out_chains, std::string* err_out) {
    out_chains.clear();
    for (auto alt_sv : split_sv(expr, '|')) {
        std::string alt = trim(alt_sv);
        if (alt.empty()) continue;
        RelChain chain;
        // Split on '>' unless preceded by '-' (so '->Rel' direction prefix stays intact)
        size_t start = 0;
        for (size_t i = 0; i <= alt.size(); ++i) {
            bool is_sep = (i == alt.size()) || (alt[i] == '>' && !(i > 0 && alt[i - 1] == '-'));
            if (!is_sep) continue;
            RelStep st;
            if (!parse_step(std::string_view(alt).substr(start, i - start), st, err_out)) return false;
            chain.steps.push_back(std::move(st));
            start = i + 1;
        }
        if (!chain.steps.empty()) {
            out_chains.push_back(std::move(chain));
        }
    }
    if (out_chains.empty()) {
        if (err_out) *err_out = "empty relation expression";
        return false;
    }
    return true;
}

bool RuleSet::parse_define(std::string_view spec, std::string* err_out) {
    size_t eq = spec.find('=');
    if (eq == std::string_view::npos) {
        if (err_out) *err_out = "invalid --define syntax (expected NAME=EXPR): " + std::string(spec);
        return false;
    }
    std::string name = trim(spec.substr(0, eq));
    std::string_view expr = spec.substr(eq + 1);
    if (name.empty()) {
        if (err_out) *err_out = "empty relationship name in --define";
        return false;
    }
    CustomRelationDef def;
    def.name = name;
    if (!parse_rel_expr(expr, def.alternatives, err_out)) {
        return false;
    }
    custom_rels[to_lower(name)] = std::move(def);
    return true;
}

bool RuleSet::parse_rel_spec(std::string_view spec, std::string* err_out) {
    for (auto item_sv : split_sv(spec, ',')) {
        std::string item = trim(item_sv);
        if (item.empty()) continue;

        if (item[0] == '!' || item[0] == '^') {
            std::string neg = normalize_relation_name(item.substr(1));
            if (neg.empty()) {
                if (err_out) *err_out = "empty negated relation: " + item;
                return false;
            }
            deny_rels.push_back(to_lower(neg));
            continue;
        }

        // Check for per-hop prefix like "1:IsA" or "2:CapableOf|UsedFor"
        // Be careful not to split "out:IsA" or "in:IsA"
        size_t colon = item.find(':');
        if (colon != std::string::npos) {
            std::string_view prefix = std::string_view(item).substr(0, colon);
            bool all_digits = !prefix.empty();
            for (char c : prefix) {
                if (c < '0' || c > '9') { all_digits = false; break; }
            }
            if (all_digits) {
                int hop = 0;
                auto rc = std::from_chars(prefix.data(), prefix.data() + prefix.size(), hop);
                if (rc.ec != std::errc{} || hop <= 0) {
                    if (err_out) *err_out = "invalid hop number in relation spec: " + item;
                    return false;
                }
                std::string rhs = trim(std::string_view(item).substr(colon + 1));
                for (auto sub : split_sv(rhs, '|')) {
                    std::string t = trim(sub);
                    if (!t.empty()) allow_by_hop[hop].push_back(std::move(t));
                }
                continue;
            }
        }

        for (auto sub : split_sv(item, '|')) {
            std::string t = trim(sub);
            if (!t.empty()) allow_by_hop[0].push_back(std::move(t));
        }
    }
    return true;
}

bool RuleSet::parse_path_spec(std::string_view spec, int* out_depth, std::string* err_out) {
    // Format: "IsA -> CapableOf -> UsedFor" or "IsA,CapableOf > UsedFor"
    std::string s(spec);
    // Normalize "->" to '>' only when outside "out:"/"in:"
    std::vector<std::string> hops;
    size_t pos = 0;
    while (pos <= s.size()) {
        size_t arrow = s.find("->", pos);
        if (arrow == std::string::npos) {
            std::string h = trim(std::string_view(s).substr(pos));
            if (!h.empty()) hops.push_back(std::move(h));
            break;
        }
        std::string h = trim(std::string_view(s).substr(pos, arrow - pos));
        if (!h.empty()) hops.push_back(std::move(h));
        pos = arrow + 2;
    }
    if (hops.empty()) {
        if (err_out) *err_out = "empty --path specification";
        return false;
    }
    for (size_t i = 0; i < hops.size(); ++i) {
        int hop = static_cast<int>(i) + 1;
        for (auto sub : split_sv(hops[i], '|')) {
            std::string t = trim(sub);
            if (!t.empty()) allow_by_hop[hop].push_back(std::move(t));
        }
    }
    if (out_depth) *out_depth = static_cast<int>(hops.size());
    return true;
}

bool RuleSet::parse_edge_line(std::string_view line, std::string_view default_lang, std::string* err_out) {
    std::string s = trim(line);
    if (s.empty() || s[0] == '#') return true;

    // Form 1: TSV: src\trel\tdst[\tweight]
    if (s.find('\t') != std::string::npos) {
        auto cols = split_sv(s, '\t');
        if (cols.size() < 3) {
            if (err_out) *err_out = "invalid TSV edge (need src\\trel\\tdst): " + s;
            return false;
        }
        CustomEdge ce;
        ce.src_uri = normalize_concept(cols[0], default_lang);
        ce.rel = normalize_relation_name(cols[1]);
        ce.dst_uri = normalize_concept(cols[2], default_lang);
        if (cols.size() >= 4 && !trim(cols[3]).empty()) {
            std::string w_s = trim(cols[3]);
            double w = 1.0;
            auto rc = std::from_chars(w_s.data(), w_s.data() + w_s.size(), w);
            if (rc.ec == std::errc{}) ce.weight = static_cast<float>(w);
        }
        if (ce.src_uri.empty() || ce.rel.empty() || ce.dst_uri.empty()) {
            if (err_out) *err_out = "incomplete edge: " + s;
            return false;
        }
        custom_edges.push_back(std::move(ce));
        return true;
    }

    // Form 2: "src -[rel]-> dst [weight]" or "src -> dst [weight]"
    size_t lb = s.find("-[");
    size_t rb = (lb != std::string::npos) ? s.find("]->", lb + 2) : std::string::npos;
    if (lb != std::string::npos && rb != std::string::npos) {
        std::string lhs = trim(std::string_view(s).substr(0, lb));
        std::string rel = normalize_relation_name(std::string_view(s).substr(lb + 2, rb - (lb + 2)));
        std::string rhs = trim(std::string_view(s).substr(rb + 3));
        float weight = 1.0f;
        // Optional trailing weight if last token is numeric
        size_t sp = rhs.rfind(' ');
        if (sp != std::string::npos) {
            std::string_view tail = std::string_view(rhs).substr(sp + 1);
            double w = 0.0;
            auto rc = std::from_chars(tail.data(), tail.data() + tail.size(), w);
            if (rc.ec == std::errc{} && rc.ptr == tail.data() + tail.size()) {
                weight = static_cast<float>(w);
                rhs = trim(std::string_view(rhs).substr(0, sp));
            }
        }
        if (lhs.empty() || rel.empty() || rhs.empty()) {
            if (err_out) *err_out = "invalid edge syntax: " + s;
            return false;
        }
        custom_edges.push_back(CustomEdge{
            normalize_concept(lhs, default_lang),
            rel,
            normalize_concept(rhs, default_lang),
            weight
        });
        return true;
    }

    size_t arrow = s.find("->");
    if (arrow != std::string::npos) {
        std::string lhs = trim(std::string_view(s).substr(0, arrow));
        std::string rhs = trim(std::string_view(s).substr(arrow + 2));
        if (lhs.empty() || rhs.empty()) {
            if (err_out) *err_out = "invalid edge syntax: " + s;
            return false;
        }
        custom_edges.push_back(CustomEdge{
            normalize_concept(lhs, default_lang),
            "CustomRel",
            normalize_concept(rhs, default_lang),
            1.0f
        });
        return true;
    }

    if (err_out) *err_out = "unrecognized edge line: " + s;
    return false;
}

bool RuleSet::load_rules_file(const std::string& path, std::string_view default_lang, std::string* err_out) {
    std::istream* in = &std::cin;
    std::ifstream ifs;
    if (path != "-") {
        ifs.open(path);
        if (!ifs) {
            if (err_out) *err_out = "cannot open rules file: " + path;
            return false;
        }
        in = &ifs;
    }

    std::string line;
    size_t lineno = 0;
    while (std::getline(*in, line)) {
        ++lineno;
        std::string t = trim(line);
        if (t.empty() || t[0] == '#') continue;
        if (t.rfind("define ", 0) == 0 || t.rfind("rel ", 0) == 0) {
            size_t sp = t.find(' ');
            if (!parse_define(std::string_view(t).substr(sp + 1), err_out)) {
                if (err_out) *err_out = path + ":" + std::to_string(lineno) + ": " + *err_out;
                return false;
            }
        } else if (t.rfind("edge ", 0) == 0) {
            if (!parse_edge_line(std::string_view(t).substr(5), default_lang, err_out)) {
                if (err_out) *err_out = path + ":" + std::to_string(lineno) + ": " + *err_out;
                return false;
            }
        } else if (t.find('=') != std::string::npos && t.find("->") == std::string::npos && t.find('\t') == std::string::npos) {
            if (!parse_define(t, err_out)) {
                if (err_out) *err_out = path + ":" + std::to_string(lineno) + ": " + *err_out;
                return false;
            }
        } else {
            if (!parse_edge_line(t, default_lang, err_out)) {
                if (err_out) *err_out = path + ":" + std::to_string(lineno) + ": " + *err_out;
                return false;
            }
        }
    }
    return true;
}

bool RuleSet::load_edges_file(const std::string& path, std::string_view default_lang, std::string* err_out) {
    std::istream* in = &std::cin;
    std::ifstream ifs;
    if (path != "-") {
        ifs.open(path);
        if (!ifs) {
            if (err_out) *err_out = "cannot open edges file: " + path;
            return false;
        }
        in = &ifs;
    }

    std::string line;
    size_t lineno = 0;
    while (std::getline(*in, line)) {
        ++lineno;
        if (!parse_edge_line(line, default_lang, err_out)) {
            if (err_out) *err_out = path + ":" + std::to_string(lineno) + ": " + *err_out;
            return false;
        }
    }
    return true;
}

const std::vector<std::string>* RuleSet::active_allow_for_hop(int hop) const {
    auto it = allow_by_hop.find(hop);
    if (it != allow_by_hop.end()) return &it->second;
    auto it0 = allow_by_hop.find(0);
    if (it0 != allow_by_hop.end()) return &it0->second;
    return nullptr;
}

bool RuleSet::is_denied(std::string_view rel_name) const {
    std::string low = to_lower(normalize_relation_name(rel_name));
    for (const auto& d : deny_rels) {
        if (d == low) return true;
    }
    return false;
}

const CustomRelationDef* RuleSet::find_custom_rel(std::string_view name) const {
    auto it = custom_rels.find(to_lower(trim(name)));
    if (it == custom_rels.end()) return nullptr;
    return &it->second;
}

} // namespace cnet
