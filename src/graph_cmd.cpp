#include "graph_cmd.hpp"

#include <algorithm>
#include <cmath>
#include <deque>
#include <fstream>
#include <functional>
#include <iomanip>
#include <iostream>
#include <map>
#include <memory>
#include <sstream>
#include <unistd.h>
#include <unordered_map>
#include <unordered_set>

namespace cnet {

namespace {

struct CandidateEdge {
    std::string next_uri;
    std::string src_uri;
    std::string dst_uri;
    std::string rel;
    float weight = 1.0f;
    bool outgoing = true;
    bool derived = false;
};

bool lang_matches(std::string_view uri, std::string_view lang) {
    if (lang.empty() || lang == "all" || lang == "*") return true;
    return concept_lang(uri) == lang;
}

// Gather single-step edges for `node_uri` matching `rel_name` (or any rel if `rel_name` is empty)
void gather_single_step(
    const std::string& node_uri,
    std::string_view rel_filter,
    Direction dir,
    float min_weight,
    std::string_view lang,
    bool include_senses,
    const IndexDB* db,
    RemoteClient* remote,
    std::unordered_map<std::string, std::vector<RemoteEdge>>& remote_cache,
    const RuleSet& rules,
    int remote_limit,
    std::vector<CandidateEdge>& out
) {
    std::string rel_low = to_lower(normalize_relation_name(rel_filter));
    std::optional<uint16_t> db_rel_id;
    if (db && !rel_low.empty()) {
        db_rel_id = db->find_rel(rel_low);
    }

    auto accept_rel = [&](std::string_view rname) -> bool {
        if (rules.is_denied(rname)) return false;
        if (rel_low.empty()) return true;
        return to_lower(rname) == rel_low;
    };

    // 1. Custom literal edges
    std::string_view node_base = concept_base_uri(node_uri);
    for (const auto& ce : rules.custom_edges) {
        if (ce.weight < min_weight) continue;
        if (!accept_rel(ce.rel)) continue;
        bool match_src = (ce.src_uri == node_uri) || (include_senses && concept_base_uri(ce.src_uri) == node_base);
        bool match_dst = (ce.dst_uri == node_uri) || (include_senses && concept_base_uri(ce.dst_uri) == node_base);
        if (dir != Direction::In && match_src) {
            if (lang_matches(ce.dst_uri, lang)) {
                out.push_back(CandidateEdge{ce.dst_uri, ce.src_uri, ce.dst_uri, ce.rel, ce.weight, true, false});
            }
        }
        if (dir != Direction::Out && match_dst) {
            if (lang_matches(ce.src_uri, lang)) {
                out.push_back(CandidateEdge{ce.src_uri, ce.src_uri, ce.dst_uri, ce.rel, ce.weight, false, false});
            }
        }
    }

    // 2. Local IndexDB
    if (db && db->is_open()) {
        auto node_ids = db->find_nodes_matching(node_uri, include_senses);
        for (uint32_t nid : node_ids) {
            std::string_view cur_uri = db->node_uri(nid);
            if (dir != Direction::In) {
                for (const auto& e : db->out_edges(nid)) {
                    if (e.weight < min_weight) break; // sorted desc by weight!
                    if (db_rel_id && e.rel_id != *db_rel_id) continue;
                    std::string_view rname = db->rel_name(e.rel_id);
                    if (!db_rel_id && !accept_rel(rname)) continue;
                    std::string_view tgt = db->node_uri(e.target);
                    if (!lang_matches(tgt, lang)) continue;
                    out.push_back(CandidateEdge{
                        std::string(tgt), std::string(cur_uri), std::string(tgt),
                        std::string(rname), e.weight, true, false
                    });
                }
            }
            if (dir != Direction::Out) {
                for (const auto& e : db->in_edges(nid)) {
                    if (e.weight < min_weight) break;
                    if (db_rel_id && e.rel_id != *db_rel_id) continue;
                    std::string_view rname = db->rel_name(e.rel_id);
                    if (!db_rel_id && !accept_rel(rname)) continue;
                    std::string_view src = db->node_uri(e.target);
                    if (!lang_matches(src, lang)) continue;
                    out.push_back(CandidateEdge{
                        std::string(src), std::string(src), std::string(cur_uri),
                        std::string(rname), e.weight, false, false
                    });
                }
            }
        }
        return;
    }

    // 3. Remote API fallback
    if (remote) {
        auto it = remote_cache.find(node_uri);
        if (it == remote_cache.end()) {
            std::vector<RemoteEdge> fetched;
            std::string err;
            if (remote->fetch_node(node_uri, remote_limit, fetched, &err)) {
                it = remote_cache.emplace(node_uri, std::move(fetched)).first;
            } else {
                std::cerr << "[remote] warning: " << err << "\n";
                it = remote_cache.emplace(node_uri, std::vector<RemoteEdge>{}).first;
            }
        }
        for (const auto& re : it->second) {
            if (re.weight < min_weight) continue;
            if (!lang_matches(re.start_uri, lang) || !lang_matches(re.end_uri, lang)) continue;
            if (!accept_rel(re.rel)) continue;
            bool is_out = (re.start_uri == node_uri || concept_base_uri(re.start_uri) == node_base);
            bool is_in = (re.end_uri == node_uri || concept_base_uri(re.end_uri) == node_base);
            if (is_out && dir != Direction::In) {
                out.push_back(CandidateEdge{
                    re.end_uri, re.start_uri, re.end_uri, re.rel, re.weight, true, false
                });
            } else if (is_in && dir != Direction::Out) {
                out.push_back(CandidateEdge{
                    re.start_uri, re.start_uri, re.end_uri, re.rel, re.weight, false, false
                });
            }
        }
    }
}

void evaluate_chain(
    const std::string& start_uri,
    const RelChain& chain,
    const std::string& display_label,
    Direction global_dir,
    float min_weight,
    std::string_view lang,
    bool include_senses,
    int limit,
    const IndexDB* db,
    RemoteClient* remote,
    std::unordered_map<std::string, std::vector<RemoteEdge>>& remote_cache,
    const RuleSet& rules,
    std::vector<CandidateEdge>& out
) {
    if (chain.steps.empty()) return;

    if (chain.steps.size() == 1) {
        const auto& st = chain.steps[0];
        Direction eff_dir = (st.dir != Direction::Both) ? st.dir : global_dir;
        size_t before = out.size();
        gather_single_step(
            start_uri, st.rel_name, eff_dir, min_weight, lang, include_senses,
            db, remote, remote_cache, rules, std::max(limit * 8, 50), out
        );
        if (!display_label.empty() && to_lower(display_label) != to_lower(st.rel_name)) {
            for (size_t i = before; i < out.size(); ++i) {
                out[i].rel = display_label;
                out[i].derived = true;
            }
        }
        return;
    }

    // Multi-hop relational join: step_0 > step_1 > ... > step_{k-1}
    struct FrontierNode {
        std::string uri;
        float weight_prod;
    };
    std::vector<FrontierNode> frontier = {{start_uri, 1.0f}};
    const size_t beam = static_cast<size_t>(std::max(limit * 6, 48));

    for (size_t s = 0; s < chain.steps.size(); ++s) {
        const auto& st = chain.steps[s];
        Direction eff_dir = (st.dir != Direction::Both) ? st.dir : global_dir;
        std::unordered_map<std::string, float> next_map;

        for (const auto& fn : frontier) {
            std::vector<CandidateEdge> step_cands;
            gather_single_step(
                fn.uri, st.rel_name, eff_dir, min_weight, lang, include_senses,
                db, remote, remote_cache, rules, static_cast<int>(beam), step_cands
            );
            std::sort(step_cands.begin(), step_cands.end(), [](const CandidateEdge& a, const CandidateEdge& b) {
                return a.weight > b.weight;
            });
            size_t take = std::min(step_cands.size(), beam);
            for (size_t i = 0; i < take; ++i) {
                const auto& c = step_cands[i];
                if (c.next_uri == start_uri) continue;
                float combined = (s == 0) ? c.weight : std::min(fn.weight_prod, c.weight);
                auto it = next_map.find(c.next_uri);
                if (it == next_map.end() || combined > it->second) {
                    next_map[c.next_uri] = combined;
                }
            }
        }

        frontier.clear();
        frontier.reserve(next_map.size());
        for (auto& kv : next_map) {
            frontier.push_back(FrontierNode{kv.first, kv.second});
        }
        std::sort(frontier.begin(), frontier.end(), [](const FrontierNode& a, const FrontierNode& b) {
            return a.weight_prod > b.weight_prod;
        });
        if (s + 1 < chain.steps.size() && frontier.size() > beam) {
            frontier.resize(beam);
        }
    }

    std::string label = display_label;
    if (label.empty()) {
        for (size_t i = 0; i < chain.steps.size(); ++i) {
            if (i > 0) label.push_back('>');
            label.append(chain.steps[i].rel_name);
        }
    }

    for (const auto& fn : frontier) {
        out.push_back(CandidateEdge{
            fn.uri, start_uri, fn.uri, label, fn.weight_prod, true, true
        });
    }
}

void deduplicate_and_limit(std::vector<CandidateEdge>& cands, int limit, bool collapse_senses) {
    std::sort(cands.begin(), cands.end(), [](const CandidateEdge& a, const CandidateEdge& b) {
        if (a.weight != b.weight) return a.weight > b.weight;
        if (a.rel != b.rel) return a.rel < b.rel;
        return a.next_uri < b.next_uri;
    });

    std::vector<CandidateEdge> deduped;
    deduped.reserve(cands.size());
    std::unordered_set<std::string> seen;
    for (auto& c : cands) {
        std::string_view key_node = collapse_senses ? concept_base_uri(c.next_uri) : std::string_view(c.next_uri);
        std::string key;
        key.reserve(key_node.size() + c.rel.size() + 4);
        key.append(c.outgoing ? ">" : "<");
        key.append(c.rel);
        key.push_back('|');
        key.append(key_node);
        if (seen.insert(std::move(key)).second) {
            deduped.push_back(std::move(c));
            if (limit > 0 && static_cast<int>(deduped.size()) >= limit) break;
        }
    }
    cands.swap(deduped);
}

// Recursive tree printer for Tree output format
struct TreeChild {
    size_t edge_idx;
    std::vector<TreeChild> children;
};

void print_tree_node(
    const std::string& prefix,
    const std::vector<TreeChild>& children,
    const GraphResult& g,
    const GraphOptions& opts,
    const ColorPalette& pal,
    std::ostream& out
) {
    for (size_t i = 0; i < children.size(); ++i) {
        bool is_last = (i + 1 == children.size());
        const auto& ch = children[i];
        const auto& e = g.edges[ch.edge_idx];

        std::string branch = is_last ? "└── " : "├── ";
        std::string next_prefix = prefix + (is_last ? "    " : "│   ");

        std::string lbl = concept_label(e.to_uri, opts.include_pos_labels);
        out << prefix << branch;
        if (e.outgoing) {
            out << pal.yellow << "--[" << e.rel << "]-->" << pal.reset << " ";
        } else {
            out << pal.magenta << "<--[" << e.rel << "]--" << pal.reset << " ";
        }
        out << pal.bold_green << lbl << pal.reset;
        if (opts.show_weights) {
            std::ostringstream ws;
            ws << std::fixed << std::setprecision(2) << e.weight;
            out << " " << pal.dim << "[w=" << ws.str() << "]" << pal.reset;
        }
        if (e.cycle) {
            out << " " << pal.dim << "(already visited)" << pal.reset;
        }
        out << "\n";

        if (!ch.children.empty()) {
            print_tree_node(next_prefix, ch.children, g, opts, pal, out);
        }
    }
}

void render_tree(const GraphResult& g, const GraphOptions& opts, const ColorPalette& pal, std::ostream& out) {
    // Index outgoing tree children by (parent_uri, depth_of_edge) or edge order.
    // Since BFS visits each non-cycle node at most once as a parent, map non-cycle to_uri -> children.
    std::unordered_map<std::string, std::vector<size_t>> adj;
    for (size_t i = 0; i < g.edges.size(); ++i) {
        adj[g.edges[i].from_uri].push_back(i);
    }

    std::function<std::vector<TreeChild>(const std::string&, std::unordered_set<std::string>&)> build_subtree;
    build_subtree = [&](const std::string& uri, std::unordered_set<std::string>& expanded) -> std::vector<TreeChild> {
        std::vector<TreeChild> res;
        auto it = adj.find(uri);
        if (it == adj.end()) return res;
        for (size_t idx : it->second) {
            TreeChild tc;
            tc.edge_idx = idx;
            const auto& e = g.edges[idx];
            if (!e.cycle && expanded.insert(e.to_uri).second) {
                tc.children = build_subtree(e.to_uri, expanded);
            }
            res.push_back(std::move(tc));
        }
        return res;
    };

    std::unordered_set<std::string> expanded;
    for (size_t r = 0; r < g.roots.size(); ++r) {
        const std::string& root = g.roots[r];
        expanded.insert(root);
        out << pal.bold_cyan << root << pal.reset << "\n";
        auto children = build_subtree(root, expanded);
        print_tree_node("", children, g, opts, pal, out);
        if (r + 1 < g.roots.size()) out << "\n";
    }
}

void render_json(const GraphResult& g, std::ostream& out) {
    std::vector<std::string> nodes;
    std::unordered_set<std::string> seen;
    for (const auto& r : g.roots) {
        if (seen.insert(r).second) nodes.push_back(r);
    }
    for (const auto& e : g.edges) {
        if (seen.insert(e.from_uri).second) nodes.push_back(e.from_uri);
        if (seen.insert(e.to_uri).second) nodes.push_back(e.to_uri);
    }

    out << "{\n  \"roots\": [";
    for (size_t i = 0; i < g.roots.size(); ++i) {
        if (i > 0) out << ", ";
        out << "\"" << json_escape(g.roots[i]) << "\"";
    }
    out << "],\n  \"nodes\": [\n";
    for (size_t i = 0; i < nodes.size(); ++i) {
        out << "    {\"id\": \"" << json_escape(nodes[i]) << "\", \"label\": \""
            << json_escape(concept_label(nodes[i], true)) << "\"}";
        if (i + 1 < nodes.size()) out << ",";
        out << "\n";
    }
    out << "  ],\n  \"edges\": [\n";
    for (size_t i = 0; i < g.edges.size(); ++i) {
        const auto& e = g.edges[i];
        out << "    {\"source\": \"" << json_escape(e.src_uri)
            << "\", \"target\": \"" << json_escape(e.dst_uri)
            << "\", \"rel\": \"" << json_escape(e.rel)
            << "\", \"weight\": " << std::fixed << std::setprecision(4) << e.weight
            << ", \"depth\": " << e.depth
            << ", \"direction\": \"" << (e.outgoing ? "out" : "in") << "\""
            << ", \"cycle\": " << (e.cycle ? "true" : "false")
            << ", \"derived\": " << (e.derived ? "true" : "false")
            << "}";
        if (i + 1 < g.edges.size()) out << ",";
        out << "\n";
    }
    out << "  ]\n}\n";
}

void render_jsonl(const GraphResult& g, std::ostream& out) {
    for (const auto& e : g.edges) {
        out << "{\"source\":\"" << json_escape(e.src_uri)
            << "\",\"target\":\"" << json_escape(e.dst_uri)
            << "\",\"rel\":\"" << json_escape(e.rel)
            << "\",\"weight\":" << std::fixed << std::setprecision(4) << e.weight
            << ",\"depth\":" << e.depth
            << ",\"direction\":\"" << (e.outgoing ? "out" : "in") << "\""
            << ",\"cycle\":" << (e.cycle ? "true" : "false")
            << ",\"derived\":" << (e.derived ? "true" : "false")
            << "}\n";
    }
}

void render_dot(const GraphResult& g, std::ostream& out) {
    out << "digraph conceptnet {\n";
    out << "  rankdir=LR;\n";
    out << "  node [shape=box, style=rounded, fontname=\"sans-serif\"];\n";
    out << "  edge [fontname=\"sans-serif\", fontsize=10];\n";

    std::unordered_set<std::string> root_set(g.roots.begin(), g.roots.end());
    std::unordered_set<std::string> seen;
    auto emit_node = [&](const std::string& uri) {
        if (!seen.insert(uri).second) return;
        out << "  \"" << dot_escape(uri) << "\" [label=\"" << dot_escape(concept_label(uri, true)) << "\"";
        if (root_set.count(uri)) {
            out << ", style=\"rounded,filled\", fillcolor=\"#d0f0fd\"";
        }
        out << "];\n";
    };

    for (const auto& r : g.roots) emit_node(r);
    for (const auto& e : g.edges) {
        emit_node(e.src_uri);
        emit_node(e.dst_uri);
        out << "  \"" << dot_escape(e.src_uri) << "\" -> \"" << dot_escape(e.dst_uri)
            << "\" [label=\"" << dot_escape(e.rel) << "\"";
        if (e.derived) out << ", style=dashed";
        out << "];\n";
    }
    out << "}\n";
}

void render_mermaid(const GraphResult& g, std::ostream& out) {
    out << "flowchart LR\n";
    std::unordered_map<std::string, std::string> node_ids;
    auto id_for = [&](const std::string& uri) -> const std::string& {
        auto it = node_ids.find(uri);
        if (it != node_ids.end()) return it->second;
        std::string id = "n" + std::to_string(node_ids.size());
        return node_ids.emplace(uri, std::move(id)).first->second;
    };

    for (const auto& r : g.roots) {
        const auto& id = id_for(r);
        out << "  " << id << "[\"" << mermaid_escape(concept_label(r, true)) << "\"]\n";
    }
    for (const auto& e : g.edges) {
        const auto& sid = id_for(e.src_uri);
        const auto& did = id_for(e.dst_uri);
        std::string slbl = mermaid_escape(concept_label(e.src_uri, true));
        std::string dlbl = mermaid_escape(concept_label(e.dst_uri, true));
        std::string rlbl = mermaid_escape(e.rel);
        out << "  " << sid << "[\"" << slbl << "\"] "
            << (e.derived ? "-. " : "-- ") << rlbl << (e.derived ? " .-> " : " --> ")
            << did << "[\"" << dlbl << "\"]\n";
    }
}

void render_tsv(const GraphResult& g, std::ostream& out) {
    out << "source\trel\ttarget\tweight\tdepth\tdirection\tcycle\n";
    for (const auto& e : g.edges) {
        out << e.src_uri << "\t" << e.rel << "\t" << e.dst_uri << "\t"
            << std::fixed << std::setprecision(4) << e.weight << "\t"
            << e.depth << "\t" << (e.outgoing ? "out" : "in") << "\t"
            << (e.cycle ? "true" : "false") << "\n";
    }
}

} // namespace

void render_graph(const GraphResult& g, const GraphOptions& opts, const ColorPalette& pal, std::ostream& out) {
    switch (opts.format) {
        case OutputFormat::Tree:
        case OutputFormat::Table:
            render_tree(g, opts, pal, out);
            break;
        case OutputFormat::Json:
            render_json(g, out);
            break;
        case OutputFormat::Jsonl:
            render_jsonl(g, out);
            break;
        case OutputFormat::Dot:
            render_dot(g, out);
            break;
        case OutputFormat::Mermaid:
            render_mermaid(g, out);
            break;
        case OutputFormat::Tsv:
            render_tsv(g, out);
            break;
    }
}

int run_graph_command(const GlobalConfig& gcfg, GraphOptions& opts, const IndexDB* db) {
    // Collect seeds from operands or stdin
    std::vector<std::string> raw_seeds = opts.seeds;
    if (raw_seeds.empty() || (raw_seeds.size() == 1 && raw_seeds[0] == "-")) {
        if (raw_seeds.empty() && isatty(STDIN_FILENO)) {
            std::cerr << "cnet graph: missing <concept> operand (or pipe concepts via stdin)\n";
            return static_cast<int>(ExitCode::Usage);
        }
        raw_seeds.clear();
        std::string line;
        while (std::getline(std::cin, line)) {
            std::string t = trim(line);
            if (!t.empty() && t[0] != '#') raw_seeds.push_back(std::move(t));
        }
    }
    if (raw_seeds.empty()) {
        std::cerr << "cnet graph: no concept provided\n";
        return static_cast<int>(ExitCode::Usage);
    }

    // If user passed -D definitions without -r/--path, automatically select those custom relations
    if (opts.rules.allow_by_hop.empty() && !opts.rules.custom_rels.empty()) {
        for (const auto& kv : opts.rules.custom_rels) {
            opts.rules.allow_by_hop[0].push_back(kv.second.name);
        }
    }

    bool use_remote = false;
    std::unique_ptr<RemoteClient> remote;
    if (!opts.custom_only) {
        if (gcfg.force_remote) {
            use_remote = true;
        } else if (!db || !db->is_open()) {
            if (gcfg.force_local) {
                std::cerr << "cnet graph: local index not found (run 'cnet index' first)\n";
                return static_cast<int>(ExitCode::Runtime);
            }
            use_remote = true;
            if (!gcfg.quiet) {
                std::cerr << "[info] no local index found; falling back to https://conceptnet.io (run 'cnet index' for offline queries)\n";
            }
        }
        if (use_remote) {
            remote = std::make_unique<RemoteClient>("https://conceptnet.io", 250);
        }
    }

    struct QueueItem {
        std::string uri;
        int depth = 0;
        std::string parent_uri;
        std::string parent_rel;
        bool parent_outgoing = true;
    };

    GraphResult result;
    std::unordered_set<std::string> visited;
    std::deque<QueueItem> queue;

    for (const auto& s : raw_seeds) {
        std::string uri = normalize_concept(s, gcfg.lang);
        result.roots.push_back(uri);
        if (visited.insert(uri).second) {
            queue.push_back(QueueItem{uri, 0, {}, {}, true});
        }
    }

    std::unordered_map<std::string, std::vector<RemoteEdge>> remote_cache;
    const IndexDB* active_db = (opts.custom_only || use_remote) ? nullptr : db;

    while (!queue.empty()) {
        if (was_interrupted()) return static_cast<int>(ExitCode::Interrupted);

        QueueItem item = std::move(queue.front());
        queue.pop_front();
        const std::string& cur_uri = item.uri;
        int depth = item.depth;
        if (depth >= opts.depth) continue;

        int hop = depth + 1;
        std::vector<CandidateEdge> cands;
        const auto* allow = opts.rules.active_allow_for_hop(hop);

        if (!allow || allow->empty()) {
            gather_single_step(
                cur_uri, "", opts.dir, opts.min_weight, gcfg.lang, opts.include_senses,
                active_db, remote.get(), remote_cache, opts.rules,
                std::max(opts.limit * 4, 25), cands
            );
        } else {
            for (const std::string& expr : *allow) {
                if (const auto* def = opts.rules.find_custom_rel(expr)) {
                    for (const auto& chain : def->alternatives) {
                        evaluate_chain(
                            cur_uri, chain, def->name, opts.dir, opts.min_weight,
                            gcfg.lang, opts.include_senses, opts.limit,
                            active_db, remote.get(), remote_cache, opts.rules, cands
                        );
                    }
                } else {
                    std::vector<RelChain> chains;
                    std::string err;
                    if (parse_rel_expr(expr, chains, &err)) {
                        for (const auto& chain : chains) {
                            std::string disp = (chain.steps.size() == 1) ? chain.steps[0].rel_name : "";
                            evaluate_chain(
                                cur_uri, chain, disp, opts.dir, opts.min_weight,
                                gcfg.lang, opts.include_senses, opts.limit,
                                active_db, remote.get(), remote_cache, opts.rules, cands
                            );
                        }
                    }
                }
            }
        }

        // Suppress immediate inverse of the parent edge so hop-2+ slots aren't wasted echoing back
        if (depth > 0 && !item.parent_uri.empty()) {
            std::string_view pbase = opts.include_senses ? concept_base_uri(item.parent_uri) : std::string_view(item.parent_uri);
            cands.erase(std::remove_if(cands.begin(), cands.end(), [&](const CandidateEdge& c) {
                std::string_view nbase = opts.include_senses ? concept_base_uri(c.next_uri) : std::string_view(c.next_uri);
                return nbase == pbase && c.rel == item.parent_rel && c.outgoing != item.parent_outgoing;
            }), cands.end());
        }

        deduplicate_and_limit(cands, opts.limit, opts.include_senses);

        for (const auto& c : cands) {
            bool is_cycle = (visited.find(c.next_uri) != visited.end());
            result.edges.push_back(GraphEdgeOut{
                cur_uri,
                c.next_uri,
                c.src_uri,
                c.dst_uri,
                c.rel,
                c.weight,
                hop,
                c.outgoing,
                is_cycle,
                c.derived
            });
            if (!is_cycle) {
                visited.insert(c.next_uri);
                if (hop < opts.depth) {
                    queue.push_back(QueueItem{c.next_uri, hop, cur_uri, c.rel, c.outgoing});
                }
            }
        }
    }

    // Write output
    std::ofstream ofs;
    std::ostream* out = &std::cout;
    bool out_tty = isatty(STDOUT_FILENO);
    if (!opts.output_path.empty() && opts.output_path != "-") {
        ofs.open(opts.output_path);
        if (!ofs) {
            std::cerr << "cnet graph: cannot open output file '" << opts.output_path << "'\n";
            return static_cast<int>(ExitCode::Runtime);
        }
        out = &ofs;
        out_tty = false;
    }

    ColorPalette pal = ColorPalette::create(gcfg.color_mode, out_tty);
    render_graph(result, opts, pal, *out);
    out->flush();
    if (!*out) {
        return static_cast<int>(ExitCode::Ok); // clean exit on SIGPIPE/EPIPE
    }

    return result.edges.empty() ? static_cast<int>(ExitCode::NoResult) : static_cast<int>(ExitCode::Ok);
}

} // namespace cnet
