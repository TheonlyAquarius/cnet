#pragma once

#include "common.hpp"
#include <string>

namespace cnet {

struct IndexOptions {
    std::string input_path;
    std::string output_path;
    std::string langs = "en"; // comma-separated, or "all"
    float min_weight = 0.0f;
    bool quiet = false;
};

int run_index_command(const IndexOptions& opts);

} // namespace cnet
