// Offline analogy test harness (no libcurl/simdjson/zlib dependency).
#include "analogy_cmd.hpp"

#include <charconv>
#include <iostream>
#include <string>
#include <string_view>

using namespace cnet;

namespace {

void print_usage(std::ostream& os) {
    os << "Usage: cnet-local-test <index.idx> <target> [options]\n"
       << "  (Use '' as <target> when running --pattern mode)\n\n"
       << "Options:\n"
       << "  --compare <X:Y>          Compare two exact pairs\n"
       << "  --candidate-budget <N>   Max pair candidates (1..1000000)\n"
       << "  --edge-cap <N>           Per-direction neighborhood cap (1..1024)\n"
       << "  --exact                  Exact URI lookup (default)\n"
       << "  --include-senses         Allow sense expansion\n"
       << "  --rel <rels>             Comma-separated relation filter\n"
       << "  --pattern <spec>         Injective labeled subgraph pattern\n"
       << "  --define <name=expr>     Define custom composed relation\n"
       << "  --limit <N>              Max results\n"
       << "  --min-weight <F>         Minimum edge weight\n";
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

} // namespace

int main(int argc, char** argv) {
    if (argc == 2 && (std::string_view(argv[1]) == "-h" || std::string_view(argv[1]) == "--help")) {
        print_usage(std::cout);
        return 0;
    }
    if (argc < 3) {
        print_usage(std::cerr);
        return 2;
    }

    IndexDB db;
    std::string err;
    if (!db.open(argv[1], &err)) {
        std::cerr << "cnet-local-test: " << err << "\n";
        return 1;
    }

    GlobalConfig g;
    AnalogyOptions o;
    o.format = OutputFormat::Json;
    o.target = argv[2];

    for (int i = 3; i < argc; ++i) {
        std::string_view raw = argv[i];
        std::string_view flag = raw;
        std::optional<std::string_view> inline_val;
        if (raw.size() > 2 && raw[0] == '-' && raw[1] == '-') {
            if (size_t eq = raw.find('='); eq != std::string_view::npos) {
                flag = raw.substr(0, eq);
                inline_val = raw.substr(eq + 1);
            }
        }
        auto next_val = [&](std::string_view& out) -> bool {
            if (inline_val) { out = *inline_val; return true; }
            if (i + 1 >= argc) {
                std::cerr << "cnet-local-test: option '" << flag << "' requires an argument\n";
                return false;
            }
            out = argv[++i];
            return true;
        };

        std::string_view val;
        if (flag == "--compare") {
            if (!next_val(val)) return 2;
            o.compare_pair = std::string(val);
            o.mode = AnalogyMode::Pair;
        } else if (flag == "--candidate-budget") {
            if (!next_val(val) || !parse_int(val, o.candidate_budget)) {
                std::cerr << "cnet-local-test: invalid --candidate-budget\n";
                return 2;
            }
        } else if (flag == "--edge-cap") {
            if (!next_val(val) || !parse_int(val, o.edge_cap)) {
                std::cerr << "cnet-local-test: invalid --edge-cap\n";
                return 2;
            }
        } else if (flag == "--include-senses") {
            o.include_senses = true;
        } else if (flag == "--exact") {
            o.include_senses = false;
        } else if (flag == "--rel") {
            if (!next_val(val)) return 2;
            o.rel_filter = std::string(val);
        } else if (flag == "--pattern") {
            if (!next_val(val)) return 2;
            o.pattern = std::string(val);
            o.mode = AnalogyMode::Subgraph;
        } else if (flag == "--limit") {
            if (!next_val(val) || !parse_int(val, o.limit)) {
                std::cerr << "cnet-local-test: invalid --limit\n";
                return 2;
            }
        } else if (flag == "--min-weight") {
            if (!next_val(val) || !parse_float(val, o.min_weight)) {
                std::cerr << "cnet-local-test: invalid --min-weight\n";
                return 2;
            }
        } else if (flag == "--define") {
            if (!next_val(val)) return 2;
            if (!o.rules.parse_define(val, &err)) {
                std::cerr << "cnet-local-test: " << err << "\n";
                return 2;
            }
        } else {
            std::cerr << "cnet-local-test: unknown option '" << raw << "'\n";
            return 2;
        }
    }
    return run_analogy_command(g, o, &db);
}
