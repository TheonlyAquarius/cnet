#pragma once

#include "common.hpp"
#include "db.hpp"
#include "remote.hpp"
#include "rules.hpp"

#include <ostream>
#include <string>
#include <vector>

namespace cnet {

struct GraphEdgeOut {
    std::string from_uri;
    std::string to_uri;
    std::string src_uri; // true ConceptNet direction start
    std::string dst_uri; // true ConceptNet direction end
    std::string rel;
    float weight = 1.0f;
    int depth = 1;       // hop distance from root (1-indexed)
    bool outgoing = true; // from_uri -> to_uri matches src_uri -> dst_uri
    bool cycle = false;  // to_uri was already visited
    bool derived = false; // synthesized from multi-hop custom relation
};

struct GraphResult {
    std::vector<std::string> roots;
    std::vector<GraphEdgeOut> edges;
};

struct GraphOptions {
    std::vector<std::string> seeds; // empty or "-" -> read from stdin
    int depth = 2;
    int limit = 5;
    Direction dir = Direction::Both;
    float min_weight = 0.0f;
    bool include_senses = true; // default true for base terms, false if --exact
    bool include_pos_labels = true;
    bool show_weights = false;
    bool custom_only = false;
    OutputFormat format = OutputFormat::Tree;
    std::string output_path;
    RuleSet rules;
};

void render_graph(const GraphResult& g, const GraphOptions& opts, const ColorPalette& pal, std::ostream& out);

int run_graph_command(const GlobalConfig& gcfg, GraphOptions& opts, const IndexDB* db);

} // namespace cnet
