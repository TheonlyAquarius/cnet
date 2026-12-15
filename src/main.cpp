#include "analogy_cmd.hpp"
#include "common.hpp"
#include "db.hpp"
#include "graph_cmd.hpp"
#include "indexer.hpp"
#include "rel_cmd.hpp"
#include "rules.hpp"

#include <algorithm>
#include <charconv>
#include <cstdlib>
#include <iomanip>
#include <iostream>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace cnet {

namespace {

void print_top_help(std::ostream& os) {
    os << "cnet " << kVersion << " - ConceptNet knowledge graph explorer, custom relation builder, and analogy engine\n\n"
       << "USAGE:\n"
       << "  cnet [global-options] <command> [options] [operands]\n"
       << "  cnet [graph-options] <concept...>          (shorthand for 'cnet graph')\n\n"
       << "COMMANDS:\n"
       << "  graph       Build and render a dynamic graph from seed concept(s) or stdin\n"
       << "  rel         List relations or build a graph starting from relationship(s)\n"
       << "  analogy     Detect isomorphic / analogous relations, pairs, concepts, or subgraphs\n"
       << "  index       Compile ConceptNet .csv.gz dump into a fast memory-mapped index\n"
       << "  info        Inspect index metadata or concept statistics\n"
       << "  help        Show help for a command\n\n"
       << "GLOBAL OPTIONS:\n"
       << "  --db <path>       Path to cnet.idx (default: auto-discover or $CNET_DB)\n"
       << "  --lang <code>     Language filter (default: en; use 'all' for any)\n"
       << "  --remote          Force querying https://conceptnet.io instead of local index\n"
       << "  --local           Require local index (no remote fallback)\n"
       << "  --color/--no-color Force or disable ANSI colors\n"
       << "  -q, --quiet       Suppress informational messages on stderr\n"
       << "  -h, --help        Show this help (use 'cnet <cmd> --help' for command options)\n"
       << "  -V, --version     Print version\n\n"
       << "EXAMPLES:\n"
       << "  cnet index                                 # Build local index from dump in cwd\n"
       << "  cnet dog                                   # Quick terminal tree for 'dog'\n"
       << "  cnet dog -d 2 -l 4 -r IsA,CapableOf        # Filter relations & depth\n"
       << "  cnet dog --path \"IsA -> CapableOf\"         # Per-hop relationship rules\n"
       << "  cnet dog -D \"siblings=out:IsA>in:IsA\"      # Define & graph custom 2-hop relation\n"
       << "  cnet dog -f dot -o dog.dot                 # Export Graphviz DOT file\n"
       << "  cnet rel CapableOf -l 15 --match animal    # Graph starting from a relation\n"
       << "  cnet analogy IsA                           # Find isomorphic/converse relations\n"
       << "  cnet analogy dog:kennel                    # Find analogous pairs (e.g. bird:nest)\n"
       << "  cnet analogy --pattern \"X -IsA-> Y; X -CapableOf-> Z; Y -CapableOf-> Z\"\n";
}

void print_graph_help(std::ostream& os) {
    os << "USAGE:\n"
       << "  cnet graph [options] <concept... | ->\n"
       << "  cnet [options] <concept...>\n\n"
       << "TRAVERSAL OPTIONS:\n"
       << "  -d, --depth <N>         Maximum traversal depth (default: 2)\n"
       << "  -l, --limit <N>         Max edges per node per hop; 0 = unlimited (default: 5)\n"
       << "  -r, --rel <spec>        Allow/deny relations (repeatable, comma-separated)\n"
       << "                          Supports per-hop ('1:IsA,2:CapableOf'), negation ('!RelatedTo'),\n"
       << "                          directional ('out:IsA', 'in:UsedFor'), chains ('IsA>CapableOf')\n"
       << "  -p, --path <spec>       Hop-by-hop path rule (e.g. 'IsA -> CapableOf -> UsedFor')\n"
       << "  -D, --define <name=expr> Define custom/composite relation (e.g. 'traits=HasProperty|CapableOf',\n"
       << "                          'siblings=out:IsA>in:IsA'). Active automatically if -r is omitted\n"
       << "      --rules <file|->    Load 'define' and custom 'edge' rules from file or stdin\n"
       << "      --edges <file|->    Overlay custom edges ('A -[Rel]-> B [w]' or TSV) onto the graph\n"
       << "      --custom-only       Traverse only user-defined --edges without ConceptNet DB/API\n"
       << "      --dir <both|out|in> Traversal direction filter (default: both)\n"
       << "  -w, --min-weight <F>    Minimum edge weight (default: 0.0)\n"
       << "      --exact             Match exact URI only (do not include POS/sense sub-nodes)\n"
       << "      --no-pos            Omit [n]/[v] POS tags in rendered labels\n\n"
       << "OUTPUT OPTIONS:\n"
       << "  -f, --format <fmt>      tree (default), json, jsonl, dot, mermaid, tsv\n"
       << "  -W, --weights           Show edge weights in terminal tree output\n"
       << "  -o, --output <path>     Write output to file instead of stdout\n";
}

void print_rel_help(std::ostream& os) {
    os << "USAGE:\n"
       << "  cnet rel [options] [relation...]\n\n"
       << "OPTIONS:\n"
       << "      --list              List all relations in the local index with counts & weights\n"
       << "  -D, --define <name=expr> Define a custom relation and explore its matches\n"
       << "  -m, --match <substr>    Filter edges whose start or end concept contains <substr>\n"
       << "  -l, --limit <N>         Maximum edges to show (default: 25)\n"
       << "  -w, --min-weight <F>    Minimum edge weight\n"
       << "  -W, --weights           Show weights in tree output\n"
       << "  -f, --format <fmt>      tree (default), json, jsonl, dot, mermaid, tsv, table\n"
       << "  -o, --output <path>     Write output to file\n";
}

void print_analogy_help(std::ostream& os) {
    os << "USAGE:\n"
       << "  cnet analogy [options] [target]\n"
       << "  cnet isomorph [options] [target]\n\n"
       << "MODES (auto-detected from target, or forced via flags):\n"
       << "  cnet analogy                      Profile all relations in ConceptNet\n"
       << "  cnet analogy <Relation>           Compare relation overlap and profiles\n"
       << "  cnet analogy <A>:<B>              Rank candidate pairs by sparse rooted motifs\n"
       << "  cnet analogy <Concept>            Find structurally analogous concepts via shared roles\n"
       << "  cnet analogy --pattern \"...\"      Injective non-induced labeled pattern matching\n\n"
       << "OPTIONS:\n"
       << "      --relations         Force relation profile/overlap mode\n"
       << "      --pair              Force pair analogy mode (A:B)\n"
       << "      --concept           Force concept structural analogy mode\n"
       << "      --subgraph          Force labeled pattern mode\n"
       << "  -P, --pattern <spec>    Semicolon-separated pattern, e.g. 'X -IsA-> Y; X -CapableOf-> Z'\n"
       << "                          Quote literals with single quotes to anchor: \"'dog' -IsA-> Y\"\n"
       << "  -D, --define <name=expr> Compare a bounded custom relation with indexed relations\n"
       << "  -r, --rel <rels>        Restrict concept/subgraph matching to specific relations\n"
       << "  -l, --limit <N>         Maximum results (default: 15)\n"
       << "  -w, --min-weight <F>    Minimum edge weight\n"
       << "      --exact             Use exact URI (default)\n"
       << "      --include-senses    Explicitly allow sense expansion (ambiguous pair inputs rejected)\n"
       << "      --compare <X:Y>     Compare two exact pairs, with feature evidence\n"
       << "      --candidate-budget <N>  Maximum pair candidates (default 10000)\n"
       << "      --edge-cap <N>      Per-direction neighborhood cap (default 96)\n"
       << "  -f, --format <fmt>      table (default), json, tsv\n"
       << "  -o, --output <path>     Write output to file\n";
}

void print_index_help(std::ostream& os) {
    os << "USAGE:\n"
       << "  cnet index [options] [conceptnet-assertions.csv.gz | -]\n\n"
       << "OPTIONS:\n"
       << "  -o, --output <path>     Output index path (default: <dump_dir>/cnet.idx)\n"
       << "      --lang <codes|all>  Comma-separated language codes to keep (default: en)\n"
       << "  -w, --min-weight <F>    Drop assertions below weight (default: 0.0)\n";
}

void print_info_help(std::ostream& os) {
    os << "USAGE:\n"
       << "  cnet info [concept]\n\n"
       << "Shows local index statistics, or if <concept> is given, shows its node URIs,\n"
       << "in/out degree, and relation breakdown.\n";
}

bool parse_int(std::string_view s, int& out) {
    int v = 0;
    auto rc = std::from_chars(s.data(), s.data() + s.size(), v);
    if (rc.ec != std::errc{} || rc.ptr != s.data() + s.size()) return false;
    out = v;
    return true;
}

bool parse_float(std::string_view s, float& out) {
    double v = 0.0;
    auto rc = std::from_chars(s.data(), s.data() + s.size(), v);
    if (rc.ec != std::errc{} || rc.ptr != s.data() + s.size()) return false;
    out = static_cast<float>(v);
    return true;
}

struct SplitOpt {
    std::string_view flag;
    std::optional<std::string_view> inline_val;
};

SplitOpt split_long_opt(std::string_view arg) {
    if (arg.size() > 2 && arg[0] == '-' && arg[1] == '-') {
        if (size_t eq = arg.find('='); eq != std::string_view::npos) {
            return {arg.substr(0, eq), arg.substr(eq + 1)};
        }
    }
    return {arg, std::nullopt};
}

bool consume_global_opt(int& i, int argc, char** argv, GlobalConfig& gcfg) {
    auto [flag, inline_val] = split_long_opt(argv[i]);
    auto need_val = [&]() -> const char* {
        if (inline_val) return inline_val->data();
        if (i + 1 >= argc) {
            std::cerr << "cnet: option '" << flag << "' requires an argument\n";
            std::exit(static_cast<int>(ExitCode::Usage));
        }
        return argv[++i];
    };
    auto need_val_str = [&]() -> std::string {
        if (inline_val) return std::string(*inline_val);
        return std::string(need_val());
    };
    auto reject_val = [&]() {
        if (inline_val) {
            std::cerr << "cnet: option '" << flag << "' does not take an argument\n";
            std::exit(static_cast<int>(ExitCode::Usage));
        }
    };
    if (flag == "--db") { gcfg.db_path = need_val_str(); return true; }
    if (flag == "--lang") { gcfg.lang = to_lower(need_val_str()); return true; }
    if (flag == "--remote") { reject_val(); gcfg.force_remote = true; gcfg.force_local = false; return true; }
    if (flag == "--local") { reject_val(); gcfg.force_local = true; gcfg.force_remote = false; return true; }
    if (flag == "--no-color") { reject_val(); gcfg.color_mode = -1; return true; }
    if (flag == "--color") { reject_val(); gcfg.color_mode = 1; return true; }
    if (flag == "-q" || flag == "--quiet") { reject_val(); gcfg.quiet = true; return true; }
    return false;
}

int run_info_command(const GlobalConfig& gcfg, const std::vector<std::string>& args, const IndexDB* db) {
    if (!db || !db->is_open()) {
        std::cerr << "cnet info: no local index found (run 'cnet index')\n";
        return static_cast<int>(ExitCode::Runtime);
    }
    if (args.empty()) {
        std::cout << "Index path : " << db->path() << "\n"
                  << "Languages  : " << db->lang_spec() << "\n"
                  << "Nodes      : " << db->num_nodes() << "\n"
                  << "Edges      : " << db->num_edges() << "\n"
                  << "Relations  : " << db->num_rels() << "\n";
        return static_cast<int>(ExitCode::Ok);
    }

    std::string uri = normalize_concept(args[0], gcfg.lang);
    auto ids = db->find_nodes_matching(uri, true);
    if (ids.empty()) {
        std::cerr << "cnet info: concept not found: " << uri << "\n";
        return static_cast<int>(ExitCode::NoResult);
    }
    for (uint32_t id : ids) {
        auto oe = db->out_edges(id);
        auto ie = db->in_edges(id);
        std::cout << db->node_uri(id) << "  (out=" << oe.size() << ", in=" << ie.size() << ")\n";
        std::vector<uint64_t> out_by_r(db->num_rels(), 0), in_by_r(db->num_rels(), 0);
        for (const auto& e : oe) out_by_r[e.rel_id]++;
        for (const auto& e : ie) in_by_r[e.rel_id]++;
        for (uint16_t r = 0; r < db->num_rels(); ++r) {
            if (out_by_r[r] || in_by_r[r]) {
                std::cout << "  " << std::left << std::setw(24) << db->rel_name(r)
                          << " out=" << std::setw(5) << out_by_r[r]
                          << " in=" << in_by_r[r] << "\n";
            }
        }
    }
    return static_cast<int>(ExitCode::Ok);
}

bool is_known_subcommand(std::string_view s) {
    return s == "graph" || s == "rel" || s == "analogy" || s == "isomorph" ||
           s == "index" || s == "info" || s == "help";
}

} // namespace

} // namespace cnet

int main(int argc, char** argv) {
    using namespace cnet;
    install_signal_handlers();

    if (argc <= 1) {
        print_top_help(std::cout);
        return static_cast<int>(ExitCode::Ok);
    }

    GlobalConfig gcfg;
    std::vector<std::string> rest;

    // Extract leading global options & first non-option token to decide subcommand
    std::string cmd;
    bool after_dashdash = false;
    int idx = 1;
    for (; idx < argc; ++idx) {
        std::string_view arg = argv[idx];
        if (after_dashdash) {
            rest.emplace_back(arg);
            continue;
        }
        if (arg == "--") {
            after_dashdash = true;
            rest.emplace_back(arg);
            continue;
        }
        if (arg == "-h" || arg == "--help") {
            if (cmd.empty()) {
                print_top_help(std::cout);
                return static_cast<int>(ExitCode::Ok);
            }
            rest.emplace_back(arg);
            continue;
        }
        if (arg == "-V" || arg == "--version") {
            std::cout << "cnet " << kVersion << "\n";
            return static_cast<int>(ExitCode::Ok);
        }
        if (consume_global_opt(idx, argc, argv, gcfg)) continue;
        if (cmd.empty() && !arg.empty() && arg[0] != '-') {
            if (is_known_subcommand(arg)) {
                cmd = std::string(arg);
                continue;
            } else {
                // Shorthand: `cnet dog ...` -> `cnet graph dog ...`
                cmd = "graph";
                rest.emplace_back(arg);
                continue;
            }
        }
        rest.emplace_back(arg);
    }

    if (cmd.empty()) {
        cmd = "graph";
    }

    if (cmd == "help") {
        if (rest.empty()) print_top_help(std::cout);
        else if (rest[0] == "graph") print_graph_help(std::cout);
        else if (rest[0] == "rel") print_rel_help(std::cout);
        else if (rest[0] == "analogy" || rest[0] == "isomorph") print_analogy_help(std::cout);
        else if (rest[0] == "index") print_index_help(std::cout);
        else if (rest[0] == "info") print_info_help(std::cout);
        else {
            std::cerr << "cnet help: unknown command '" << rest[0] << "'\n";
            return static_cast<int>(ExitCode::Usage);
        }
        return static_cast<int>(ExitCode::Ok);
    }

    // Re-pack remaining args for uniform per-command parsing
    std::vector<char*> sub_argv;
    sub_argv.push_back(argv[0]);
    for (auto& s : rest) sub_argv.push_back(s.data());
    int sub_argc = static_cast<int>(sub_argv.size());

    auto need_val = [&](int& i, std::string_view flag, std::optional<std::string_view> inline_val) -> std::string {
        if (inline_val) return std::string(*inline_val);
        if (i + 1 >= sub_argc) {
            std::cerr << "cnet " << cmd << ": option '" << flag << "' requires an argument\n";
            std::exit(static_cast<int>(ExitCode::Usage));
        }
        return std::string(sub_argv[++i]);
    };
    auto reject_val = [&](std::string_view flag, std::optional<std::string_view> inline_val) {
        if (inline_val) {
            std::cerr << "cnet " << cmd << ": option '" << flag << "' does not take an argument\n";
            std::exit(static_cast<int>(ExitCode::Usage));
        }
    };

    if (cmd == "index") {
        IndexOptions iopts;
        iopts.langs = gcfg.lang;
        iopts.quiet = gcfg.quiet;
        for (int i = 1; i < sub_argc; ++i) {
            std::string_view raw = sub_argv[i];
            if (raw == "--") {
                if (i + 1 < sub_argc) iopts.input_path = std::string(sub_argv[i + 1]);
                break;
            }
            auto [a, val] = split_long_opt(raw);
            if (a == "-h" || a == "--help") { reject_val(a, val); print_index_help(std::cout); return 0; }
            if (a == "-o" || a == "--output") { iopts.output_path = need_val(i, a, val); continue; }
            if (a == "--lang") { iopts.langs = need_val(i, a, val); continue; }
            if (a == "-w" || a == "--min-weight") {
                if (!parse_float(need_val(i, a, val), iopts.min_weight)) {
                    std::cerr << "cnet index: invalid --min-weight\n";
                    return static_cast<int>(ExitCode::Usage);
                }
                continue;
            }
            if (!raw.empty() && raw[0] == '-' && raw != "-") {
                std::cerr << "cnet index: unknown option '" << raw << "'\n";
                return static_cast<int>(ExitCode::Usage);
            }
            iopts.input_path = std::string(raw);
        }
        return run_index_command(iopts);
    }

    // Open local IndexDB unless --remote is forced
    std::unique_ptr<IndexDB> db;
    if (!gcfg.force_remote) {
        std::string resolved_db = discover_db_path(gcfg.db_path);
        if (!resolved_db.empty()) {
            db = std::make_unique<IndexDB>();
            std::string err;
            if (!db->open(resolved_db, &err)) {
                if (gcfg.force_local || !gcfg.db_path.empty()) {
                    std::cerr << "cnet: " << err << "\n";
                    return static_cast<int>(ExitCode::Runtime);
                }
                db.reset();
            }
        } else if (!gcfg.db_path.empty()) {
            std::cerr << "cnet: index file not found: " << gcfg.db_path << "\n";
            return static_cast<int>(ExitCode::Runtime);
        }
    }

    if (cmd == "info") {
        std::vector<std::string> args;
        for (int i = 1; i < sub_argc; ++i) {
            std::string_view raw = sub_argv[i];
            if (raw == "--") {
                for (int j = i + 1; j < sub_argc; ++j) args.emplace_back(sub_argv[j]);
                break;
            }
            auto [a, val] = split_long_opt(raw);
            if (a == "-h" || a == "--help") { reject_val(a, val); print_info_help(std::cout); return 0; }
            if (!raw.empty() && raw[0] == '-') {
                std::cerr << "cnet info: unknown option '" << raw << "'\n";
                return static_cast<int>(ExitCode::Usage);
            }
            args.emplace_back(raw);
        }
        int rc = run_info_command(gcfg, args, db.get());
        if (!std::cout) return static_cast<int>(ExitCode::Ok);
        return rc;
    }

    if (cmd == "graph") {
        GraphOptions gopts;
        bool depth_explicit = false;
        for (int i = 1; i < sub_argc; ++i) {
            std::string_view raw = sub_argv[i];
            if (raw == "--") {
                for (int j = i + 1; j < sub_argc; ++j) gopts.seeds.emplace_back(sub_argv[j]);
                break;
            }
            auto [a, val] = split_long_opt(raw);
            if (a == "-h" || a == "--help") { reject_val(a, val); print_graph_help(std::cout); return 0; }
            if (a == "-d" || a == "--depth") {
                if (!parse_int(need_val(i, a, val), gopts.depth) || gopts.depth < 0) {
                    std::cerr << "cnet graph: invalid --depth\n";
                    return static_cast<int>(ExitCode::Usage);
                }
                depth_explicit = true;
                continue;
            }
            if (a == "-l" || a == "--limit") {
                if (!parse_int(need_val(i, a, val), gopts.limit) || gopts.limit < 0) {
                    std::cerr << "cnet graph: invalid --limit\n";
                    return static_cast<int>(ExitCode::Usage);
                }
                continue;
            }
            if (a == "-w" || a == "--min-weight") {
                if (!parse_float(need_val(i, a, val), gopts.min_weight)) {
                    std::cerr << "cnet graph: invalid --min-weight\n";
                    return static_cast<int>(ExitCode::Usage);
                }
                continue;
            }
            if (a == "-r" || a == "--rel") {
                std::string err;
                if (!gopts.rules.parse_rel_spec(need_val(i, a, val), &err)) {
                    std::cerr << "cnet graph: " << err << "\n";
                    return static_cast<int>(ExitCode::Usage);
                }
                continue;
            }
            if (a == "-p" || a == "--path") {
                std::string err;
                int pdepth = gopts.depth;
                if (!gopts.rules.parse_path_spec(need_val(i, a, val), &pdepth, &err)) {
                    std::cerr << "cnet graph: " << err << "\n";
                    return static_cast<int>(ExitCode::Usage);
                }
                if (!depth_explicit) gopts.depth = pdepth;
                continue;
            }
            if (a == "-D" || a == "--define") {
                std::string err;
                if (!gopts.rules.parse_define(need_val(i, a, val), &err)) {
                    std::cerr << "cnet graph: " << err << "\n";
                    return static_cast<int>(ExitCode::Usage);
                }
                continue;
            }
            if (a == "--rules") {
                std::string err;
                if (!gopts.rules.load_rules_file(need_val(i, a, val), gcfg.lang, &err)) {
                    std::cerr << "cnet graph: " << err << "\n";
                    return static_cast<int>(ExitCode::Runtime);
                }
                continue;
            }
            if (a == "--edges") {
                std::string err;
                if (!gopts.rules.load_edges_file(need_val(i, a, val), gcfg.lang, &err)) {
                    std::cerr << "cnet graph: " << err << "\n";
                    return static_cast<int>(ExitCode::Runtime);
                }
                continue;
            }
            if (a == "--custom-only") { reject_val(a, val); gopts.custom_only = true; continue; }
            if (a == "--dir") {
                std::string d = to_lower(need_val(i, a, val));
                if (d == "both") gopts.dir = Direction::Both;
                else if (d == "out") gopts.dir = Direction::Out;
                else if (d == "in") gopts.dir = Direction::In;
                else {
                    std::cerr << "cnet graph: --dir must be both, out, or in\n";
                    return static_cast<int>(ExitCode::Usage);
                }
                continue;
            }
            if (a == "--exact") { reject_val(a, val); gopts.include_senses = false; continue; }
            if (a == "--no-pos") { reject_val(a, val); gopts.include_pos_labels = false; continue; }
            if (a == "-W" || a == "--weights") { reject_val(a, val); gopts.show_weights = true; continue; }
            if (a == "-f" || a == "--format") {
                auto fmt = parse_format(need_val(i, a, val));
                if (!fmt) {
                    std::cerr << "cnet graph: invalid --format (use tree, json, jsonl, dot, mermaid, tsv)\n";
                    return static_cast<int>(ExitCode::Usage);
                }
                gopts.format = *fmt;
                continue;
            }
            if (a == "-o" || a == "--output") { gopts.output_path = need_val(i, a, val); continue; }
            if (!raw.empty() && raw[0] == '-' && raw != "-") {
                std::cerr << "cnet graph: unknown option '" << raw << "'\n";
                return static_cast<int>(ExitCode::Usage);
            }
            gopts.seeds.emplace_back(raw);
        }
        return run_graph_command(gcfg, gopts, db.get());
    }

    if (cmd == "rel") {
        RelOptions ropts;
        for (int i = 1; i < sub_argc; ++i) {
            std::string_view raw = sub_argv[i];
            if (raw == "--") {
                for (int j = i + 1; j < sub_argc; ++j) ropts.rels.emplace_back(sub_argv[j]);
                break;
            }
            auto [a, val] = split_long_opt(raw);
            if (a == "-h" || a == "--help") { reject_val(a, val); print_rel_help(std::cout); return 0; }
            if (a == "--list") { reject_val(a, val); ropts.list_all = true; continue; }
            if (a == "-D" || a == "--define") {
                std::string err;
                if (!ropts.rules.parse_define(need_val(i, a, val), &err)) {
                    std::cerr << "cnet rel: " << err << "\n";
                    return static_cast<int>(ExitCode::Usage);
                }
                continue;
            }
            if (a == "-m" || a == "--match") { ropts.match_substr = need_val(i, a, val); continue; }
            if (a == "-l" || a == "--limit") {
                if (!parse_int(need_val(i, a, val), ropts.limit) || ropts.limit < 0) {
                    std::cerr << "cnet rel: invalid --limit\n";
                    return static_cast<int>(ExitCode::Usage);
                }
                continue;
            }
            if (a == "-w" || a == "--min-weight") {
                if (!parse_float(need_val(i, a, val), ropts.min_weight)) {
                    std::cerr << "cnet rel: invalid --min-weight\n";
                    return static_cast<int>(ExitCode::Usage);
                }
                continue;
            }
            if (a == "-W" || a == "--weights") { reject_val(a, val); ropts.show_weights = true; continue; }
            if (a == "-f" || a == "--format") {
                auto fmt = parse_format(need_val(i, a, val));
                if (!fmt) {
                    std::cerr << "cnet rel: invalid --format\n";
                    return static_cast<int>(ExitCode::Usage);
                }
                ropts.format = *fmt;
                continue;
            }
            if (a == "-o" || a == "--output") { ropts.output_path = need_val(i, a, val); continue; }
            if (!raw.empty() && raw[0] == '-') {
                std::cerr << "cnet rel: unknown option '" << raw << "'\n";
                return static_cast<int>(ExitCode::Usage);
            }
            ropts.rels.emplace_back(raw);
        }
        return run_rel_command(gcfg, ropts, db.get());
    }

    if (cmd == "analogy" || cmd == "isomorph") {
        AnalogyOptions aopts;
        for (int i = 1; i < sub_argc; ++i) {
            std::string_view raw = sub_argv[i];
            if (raw == "--") {
                if (i + 1 < sub_argc) aopts.target = std::string(sub_argv[i + 1]);
                break;
            }
            auto [a, val] = split_long_opt(raw);
            if (a == "-h" || a == "--help") { reject_val(a, val); print_analogy_help(std::cout); return 0; }
            if (a == "--relations") { reject_val(a, val); aopts.mode = AnalogyMode::Relations; continue; }
            if (a == "--pair") { reject_val(a, val); aopts.mode = AnalogyMode::Pair; continue; }
            if (a == "--concept") { reject_val(a, val); aopts.mode = AnalogyMode::Concept; continue; }
            if (a == "--subgraph") { reject_val(a, val); aopts.mode = AnalogyMode::Subgraph; continue; }
            if (a == "-P" || a == "--pattern") { aopts.pattern = need_val(i, a, val); aopts.mode = AnalogyMode::Subgraph; continue; }
            if (a == "-D" || a == "--define") {
                std::string err;
                if (!aopts.rules.parse_define(need_val(i, a, val), &err)) {
                    std::cerr << "cnet analogy: " << err << "\n";
                    return static_cast<int>(ExitCode::Usage);
                }
                continue;
            }
            if (a == "-r" || a == "--rel") { aopts.rel_filter = need_val(i, a, val); continue; }
            if (a == "-l" || a == "--limit") {
                if (!parse_int(need_val(i, a, val), aopts.limit) || aopts.limit < 0) {
                    std::cerr << "cnet analogy: invalid --limit\n";
                    return static_cast<int>(ExitCode::Usage);
                }
                continue;
            }
            if (a == "-w" || a == "--min-weight") {
                if (!parse_float(need_val(i, a, val), aopts.min_weight)) {
                    std::cerr << "cnet analogy: invalid --min-weight\n";
                    return static_cast<int>(ExitCode::Usage);
                }
                continue;
            }
            if (a == "--exact") { reject_val(a, val); aopts.include_senses = false; continue; }
            if (a == "--include-senses") { reject_val(a, val); aopts.include_senses = true; continue; }
            if (a == "--compare") { aopts.compare_pair = need_val(i, a, val); aopts.mode = AnalogyMode::Pair; continue; }
            if (a == "--candidate-budget" || a == "--edge-cap") {
                int max_v = (a == "--edge-cap") ? 1024 : 1000000;
                int& n = (a == "--candidate-budget") ? aopts.candidate_budget : aopts.edge_cap;
                if (!parse_int(need_val(i, a, val), n) || n < 1 || n > max_v) {
                    std::cerr << "cnet analogy: invalid " << a << " (expected 1.." << max_v << ")\n";
                    return static_cast<int>(ExitCode::Usage);
                }
                continue;
            }
            if (a == "-f" || a == "--format") {
                auto fmt = parse_format(need_val(i, a, val));
                if (!fmt) {
                    std::cerr << "cnet analogy: invalid --format\n";
                    return static_cast<int>(ExitCode::Usage);
                }
                aopts.format = *fmt;
                continue;
            }
            if (a == "-o" || a == "--output") { aopts.output_path = need_val(i, a, val); continue; }
            if (!raw.empty() && raw[0] == '-') {
                std::cerr << "cnet analogy: unknown option '" << raw << "'\n";
                return static_cast<int>(ExitCode::Usage);
            }
            aopts.target = std::string(raw);
        }
        return run_analogy_command(gcfg, aopts, db.get());
    }

    return static_cast<int>(ExitCode::Usage);
}
