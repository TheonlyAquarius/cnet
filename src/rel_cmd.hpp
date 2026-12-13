#pragma once

#include "common.hpp"
#include "db.hpp"
#include "rules.hpp"

#include <string>
#include <vector>

namespace cnet {

struct RelOptions {
    std::vector<std::string> rels;
    bool list_all = false;
    std::string match_substr;
    int limit = 25;
    int depth = 1; // 1 = direct edges of the relation; >1 = expand graph from matched nodes
    float min_weight = 0.0f;
    bool show_weights = false;
    OutputFormat format = OutputFormat::Tree;
    std::string output_path;
    RuleSet rules;
};

int run_rel_command(const GlobalConfig& gcfg, RelOptions& opts, const IndexDB* db);

} // namespace cnet
