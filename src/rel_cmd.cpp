#include "rel_cmd.hpp"
#include "graph_cmd.hpp"
#include "remote.hpp"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <functional>
#include <iomanip>
#include <iostream>
#include <memory>
#include <unistd.h>
#include <unordered_set>

namespace cnet {

namespace {

int print_all_relations(const IndexDB& db, OutputFormat fmt, const std::string& output_path) {
    std::ofstream ofs;
    std::ostream* out = &std::cout;
    if (!output_path.empty() && output_path != "-") {
        ofs.open(output_path);
        if (!ofs) {
            std::cerr << "cnet rel: cannot open output file '" << output_path << "'\n";
            return static_cast<int>(ExitCode::Runtime);
        }
        out = &ofs;
    }

    struct Row {
        std::string name;
        uint64_t count;
        double avg_weight;
        float max_weight;
    };
    std::vector<Row> rows;
    rows.reserve(db.num_rels());
    for (uint16_t r = 0; r < db.num_rels(); ++r) {
        const auto& info = db.rel_info(r);
        double avg = info.edge_count > 0 ? (info.weight_sum / static_cast<double>(info.edge_count)) : 0.0;
        rows.push_back(Row{info.name, info.edge_count, avg, info.max_weight});
    }
    std::sort(rows.begin(), rows.end(), [](const Row& a, const Row& b) {
        return a.count > b.count;
    });

    if (fmt == OutputFormat::Json) {
        *out << "[\n";
        for (size_t i = 0; i < rows.size(); ++i) {
            *out << "  {\"relation\": \"" << json_escape(rows[i].name)
                 << "\", \"edges\": " << rows[i].count
                 << ", \"avg_weight\": " << std::fixed << std::setprecision(3) << rows[i].avg_weight
                 << ", \"max_weight\": " << std::fixed << std::setprecision(3) << rows[i].max_weight
                 << "}";
            if (i + 1 < rows.size()) *out << ",";
            *out << "\n";
        }
        *out << "]\n";
    } else if (fmt == OutputFormat::Jsonl) {
        for (const auto& r : rows) {
            *out << "{\"relation\":\"" << json_escape(r.name)
                 << "\",\"edges\":" << r.count
                 << ",\"avg_weight\":" << std::fixed << std::setprecision(3) << r.avg_weight
                 << ",\"max_weight\":" << std::fixed << std::setprecision(3) << r.max_weight
                 << "}\n";
        }
    } else if (fmt == OutputFormat::Tsv) {
        *out << "relation\tedges\tavg_weight\tmax_weight\n";
        for (const auto& r : rows) {
            *out << r.name << "\t" << r.count << "\t"
                 << std::fixed << std::setprecision(3) << r.avg_weight << "\t"
                 << std::fixed << std::setprecision(3) << r.max_weight << "\n";
        }
    } else {
        *out << std::left << std::setw(28) << "RELATION"
             << std::right << std::setw(12) << "EDGES"
             << std::setw(12) << "AVG_W"
             << std::setw(12) << "MAX_W" << "\n";
        *out << std::string(64, '-') << "\n";
        for (const auto& r : rows) {
            *out << std::left << std::setw(28) << r.name
                 << std::right << std::setw(12) << r.count
                 << std::setw(12) << std::fixed << std::setprecision(2) << r.avg_weight
                 << std::setw(12) << std::fixed << std::setprecision(2) << r.max_weight << "\n";
        }
    }
    out->flush();
    return static_cast<int>(ExitCode::Ok);
}

} // namespace

int run_rel_command(const GlobalConfig& gcfg, RelOptions& opts, const IndexDB* db) {
    if (opts.list_all || (opts.rels.empty() && opts.rules.custom_rels.empty())) {
        if (!db || !db->is_open()) {
            std::cerr << "cnet rel: listing relations requires a local index (run 'cnet index')\n";
            return static_cast<int>(ExitCode::Runtime);
        }
        return print_all_relations(*db, opts.format, opts.output_path);
    }

    std::vector<std::string> targets = opts.rels;
    if (targets.empty()) {
        for (const auto& kv : opts.rules.custom_rels) {
            targets.push_back(kv.second.name);
        }
    }

    bool use_remote = gcfg.force_remote || (!db || !db->is_open());
    if (use_remote && gcfg.force_local) {
        std::cerr << "cnet rel: local index not found (run 'cnet index')\n";
        return static_cast<int>(ExitCode::Runtime);
    }

    std::string needle = to_lower(opts.match_substr);
    auto matches_filter = [&](std::string_view s, std::string_view d) -> bool {
        if (needle.empty()) return true;
        return to_lower(s).find(needle) != std::string::npos ||
               to_lower(d).find(needle) != std::string::npos;
    };

    GraphResult result;
    std::unique_ptr<RemoteClient> remote;
    if (use_remote) {
        if (!gcfg.quiet) {
            std::cerr << "[info] no local index found; querying https://conceptnet.io\n";
        }
        remote = std::make_unique<RemoteClient>("https://conceptnet.io", 250);
    }

    bool had_unknown_rel = false;
    for (const auto& t : targets) {
        if (was_interrupted()) return static_cast<int>(ExitCode::Interrupted);

        // If custom defined relation (1..8 hops), materialize up to opts.limit edges
        if (const auto* def = opts.rules.find_custom_rel(t)) {
            if (!db || !db->is_open()) {
                std::cerr << "cnet rel: custom relation exploration requires a local index\n";
                return static_cast<int>(ExitCode::Runtime);
            }
            std::string root = "/r/" + def->name;
            result.roots.push_back(root);
            int collected = 0;
            size_t work = 0;
            constexpr size_t work_budget = 2000000;
            std::unordered_set<std::string> seen_src;
            std::unordered_set<uint64_t> seen_pair;
            auto eligible = [&](float w) { return std::isfinite(w) && w >= opts.min_weight; };

            for (const auto& chain : def->alternatives) {
                if (chain.steps.empty() || chain.steps.size() > 8) {
                    std::cerr << "cnet rel: custom relation supports 1..8 steps\n";
                    return static_cast<int>(ExitCode::Usage);
                }
                std::vector<uint16_t> rids;
                bool missing_step = false;
                for (const auto& st : chain.steps) {
                    auto id = db->find_rel(st.rel_name);
                    if (!id) {
                        std::cerr << "cnet rel: unknown relation in definition '" << st.rel_name << "'\n";
                        missing_step = true;
                        break;
                    }
                    rids.push_back(*id);
                }
                if (missing_step) return static_cast<int>(ExitCode::Usage);

                auto emit_pair = [&](uint32_t first, uint32_t last, float cw) {
                    if (first == last) return;
                    uint64_t pk = (static_cast<uint64_t>(first) << 32) | static_cast<uint64_t>(last);
                    if (!seen_pair.insert(pk).second) return;
                    std::string_view f_sv = db->node_uri(first);
                    std::string_view t_sv = db->node_uri(last);
                    if (!matches_filter(f_sv, t_sv)) return;
                    std::string f_str(f_sv);
                    std::string t_str(t_sv);
                    if (seen_src.insert(f_str).second) {
                        result.edges.push_back(GraphEdgeOut{root, f_str, root, f_str, def->name, cw, 1, true, false, true});
                    }
                    result.edges.push_back(GraphEdgeOut{f_str, t_str, f_str, t_str, def->name, cw, 2, true, false, true});
                    ++collected;
                };

                std::function<void(uint32_t, uint32_t, size_t, float)> walk = [&](uint32_t first, uint32_t cur, size_t step_idx, float w) {
                    if (was_interrupted() || work >= work_budget) return;
                    if (opts.limit > 0 && collected >= opts.limit) return;
                    if (step_idx == rids.size()) {
                        emit_pair(first, cur, w);
                        return;
                    }
                    Direction d = chain.steps[step_idx].dir;
                    for (bool out : {true, false}) {
                        if ((d == Direction::Out && !out) || (d == Direction::In && out)) continue;
                        for (const auto& e : out ? db->out_edges(cur) : db->in_edges(cur)) {
                            if (++work >= work_budget) return;
                            if (e.weight < opts.min_weight) break;
                            if (e.rel_id != rids[step_idx] || !eligible(e.weight)) continue;
                            walk(first, e.target, step_idx + 1, std::min(w, e.weight));
                            if (was_interrupted() || work >= work_budget || (opts.limit > 0 && collected >= opts.limit)) return;
                        }
                    }
                };

                Direction d0 = chain.steps[0].dir;
                for (const auto& e : db->rel_edges(rids[0])) {
                    if (++work >= work_budget || was_interrupted()) break;
                    if (e.weight < opts.min_weight) break;
                    if (!eligible(e.weight)) continue;
                    if (d0 != Direction::In) walk(e.src, e.dst, 1, e.weight);
                    if (d0 != Direction::Out && !(opts.limit > 0 && collected >= opts.limit)) walk(e.dst, e.src, 1, e.weight);
                    if (opts.limit > 0 && collected >= opts.limit) break;
                }
                if (opts.limit > 0 && collected >= opts.limit) break;
            }
            continue;
        }

        std::string rname = normalize_relation_name(t);
        std::string root = "/r/" + rname;

        if (!use_remote) {
            auto rid = db->find_rel(rname);
            if (!rid) {
                std::cerr << "cnet rel: unknown relation '" << rname << "' (run 'cnet rel --list')\n";
                had_unknown_rel = true;
                continue;
            }
            rname = std::string(db->rel_name(*rid));
            root = "/r/" + rname;
            result.roots.push_back(root);
            int count = 0;
            std::unordered_set<std::string> seen_src;
            for (const auto& e : db->rel_edges(*rid)) {
                if (e.weight < opts.min_weight) break;
                std::string_view s_uri = db->node_uri(e.src);
                std::string_view d_uri = db->node_uri(e.dst);
                if (!matches_filter(s_uri, d_uri)) continue;

                std::string s_str(s_uri);
                std::string d_str(d_uri);
                if (seen_src.insert(s_str).second) {
                    result.edges.push_back(GraphEdgeOut{root, s_str, root, s_str, rname, e.weight, 1, true, false, false});
                }
                result.edges.push_back(GraphEdgeOut{s_str, d_str, s_str, d_str, rname, e.weight, 2, true, false, false});
                if (opts.limit > 0 && ++count >= opts.limit) break;
            }
        } else if (remote) {
            result.roots.push_back(root);
            std::vector<RemoteEdge> fetched;
            std::string err;
            if (!remote->fetch_rel(rname, opts.limit * 2, fetched, &err)) {
                std::cerr << "cnet rel: " << err << "\n";
                return static_cast<int>(ExitCode::Runtime);
            }
            std::unordered_set<std::string> seen_src;
            int count = 0;
            for (const auto& re : fetched) {
                if (re.weight < opts.min_weight) continue;
                if (!matches_filter(re.start_uri, re.end_uri)) continue;
                if (seen_src.insert(re.start_uri).second) {
                    result.edges.push_back(GraphEdgeOut{root, re.start_uri, root, re.start_uri, re.rel, re.weight, 1, true, false, false});
                }
                result.edges.push_back(GraphEdgeOut{re.start_uri, re.end_uri, re.start_uri, re.end_uri, re.rel, re.weight, 2, true, false, false});
                if (opts.limit > 0 && ++count >= opts.limit) break;
            }
        }
    }

    if (result.roots.empty() && had_unknown_rel) {
        return static_cast<int>(ExitCode::NoResult);
    }

    std::ofstream ofs;
    std::ostream* out = &std::cout;
    bool out_tty = isatty(STDOUT_FILENO);
    if (!opts.output_path.empty() && opts.output_path != "-") {
        ofs.open(opts.output_path);
        if (!ofs) {
            std::cerr << "cnet rel: cannot open output file '" << opts.output_path << "'\n";
            return static_cast<int>(ExitCode::Runtime);
        }
        out = &ofs;
        out_tty = false;
    }

    GraphOptions gopts;
    gopts.format = opts.format;
    gopts.show_weights = opts.show_weights;
    gopts.include_pos_labels = true;
    ColorPalette pal = ColorPalette::create(gcfg.color_mode, out_tty);
    render_graph(result, gopts, pal, *out);
    out->flush();
    if (!*out) return static_cast<int>(ExitCode::Ok);
    return result.edges.empty() ? static_cast<int>(ExitCode::NoResult) : static_cast<int>(ExitCode::Ok);
}

} // namespace cnet
