#pragma once
#include "db.hpp"
#include <cstddef>
#include <map>
#include <string>
#include <unordered_map>
#include <vector>

namespace cnet::structure {

// Sparse, role-labelled motifs; node identities only in the separate lexical channel.
struct Feature {
    unsigned count = 0;
    std::vector<std::string> witnesses;
};
using Features = std::map<std::string, Feature>;
using RelIdfMap = std::unordered_map<std::string, double>;

struct Profile {
    Features direct, roles, bridges, lexical, shapes;
    std::map<std::string, std::vector<uint32_t>> groups;
    bool truncated = false;
};

struct Comparison {
    double direct = 0, roles = 0, bridges = 0, lexical = 0, shapes = 0, score = 0;
    bool evidence = false, exact_star = false, exact_decidable = false;
};

RelIdfMap build_rel_idf(const IndexDB& db);

Profile extract(
    const IndexDB& db,
    uint32_t a,
    uint32_t b,
    float min_weight = 0,
    size_t edge_cap = 96,
    const std::vector<uint16_t>& relations = {},
    bool explain = false
);

Comparison compare(const Profile& a, const Profile& b, const RelIdfMap* rel_idf = nullptr);

} // namespace cnet::structure
