#pragma once

#include "common.hpp"
#include "db.hpp"

#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace cnet {

struct RelStep {
    std::string rel_name; // normalized relation name (built-in or custom edge label)
    Direction dir = Direction::Both;
};

// A sequence of steps forming a path chain: e.g. out:IsA > out:CapableOf
struct RelChain {
    std::vector<RelStep> steps;
};

// A user-defined relationship: union of chains
struct CustomRelationDef {
    std::string name;
    std::vector<RelChain> alternatives;
};

struct CustomEdge {
    std::string src_uri;
    std::string rel;
    std::string dst_uri;
    float weight = 1.0f;
};

struct RuleSet {
    // User-defined composite/aliased relations: lowercase name -> def
    std::unordered_map<std::string, CustomRelationDef> custom_rels;

    // Custom literal edges overlaid onto the graph
    std::vector<CustomEdge> custom_edges;

    // Active relation selectors per hop (1-indexed depth; key 0 = default for all hops)
    // Each entry can be a built-in relation name, custom relation name, or chain expression
    std::unordered_map<int, std::vector<std::string>> allow_by_hop;
    std::vector<std::string> deny_rels;

    bool parse_define(std::string_view spec, std::string* err_out = nullptr);
    bool parse_rel_spec(std::string_view spec, std::string* err_out = nullptr);
    bool parse_path_spec(std::string_view spec, int* out_depth = nullptr, std::string* err_out = nullptr);
    bool parse_edge_line(std::string_view line, std::string_view default_lang, std::string* err_out = nullptr);
    bool load_rules_file(const std::string& path, std::string_view default_lang, std::string* err_out = nullptr);
    bool load_edges_file(const std::string& path, std::string_view default_lang, std::string* err_out = nullptr);

    // Check if a hop (1-indexed) has explicit allow list or default allow list
    const std::vector<std::string>* active_allow_for_hop(int hop) const;
    bool is_denied(std::string_view rel_name) const;
    const CustomRelationDef* find_custom_rel(std::string_view name) const;
};

// Parse a single chain/union expression like "out:IsA>out:CapableOf | HasProperty"
bool parse_rel_expr(std::string_view expr, std::vector<RelChain>& out_chains, std::string* err_out = nullptr);

} // namespace cnet
