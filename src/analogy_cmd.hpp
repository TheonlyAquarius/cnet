#pragma once

#include "common.hpp"
#include "db.hpp"
#include "rules.hpp"

#include <string>
#include <vector>

namespace cnet {

enum class AnalogyMode {
    Auto,       // Infer from operand (Relation name, Pair "A:B", or Concept)
    Relations,  // Relation-level isomorphism/analogy across entire graph
    Pair,       // Relational pair analogy: A:B -> X:Y
    Concept,    // Structural ego-profile analogy: A -> X
    Subgraph,   // Exact labeled subgraph isomorphism (--pattern or --subgraph)
};

struct AnalogyOptions {
    AnalogyMode mode = AnalogyMode::Auto;
    std::string target;
    std::string pattern;      // For Subgraph mode: "X -IsA-> Y; X -CapableOf-> Z"
    std::string rel_filter;   // Optional comma-separated relation filter
    int limit = 15;
    float min_weight = 0.0f;
    bool include_senses = false; // exact URI by default
    std::string compare_pair; // direct diagnostic comparison, no retrieval gate
    int candidate_budget = 10000;
    int edge_cap = 96;
    OutputFormat format = OutputFormat::Table;
    std::string output_path;
    RuleSet rules;
};

int run_analogy_command(const GlobalConfig& gcfg, AnalogyOptions& opts, const IndexDB* db);

} // namespace cnet
