#pragma once

#include <cstdint>
#include <cstring>

namespace cnet {

inline constexpr char kIndexMagic[8] = {'C', 'N', 'E', 'T', 'I', 'D', 'X', '1'};
inline constexpr uint32_t kIndexVersion = 1;
inline constexpr uint32_t kMaxMaskRels = 64;

struct alignas(8) IndexHeader {
    char magic[8];
    uint32_t version;
    uint32_t flags;
    uint64_t num_nodes;
    uint64_t num_edges;
    uint64_t num_rels;
    uint64_t string_bytes;
    uint64_t lang_spec_bytes;

    uint64_t off_lang_spec;
    uint64_t off_rel_table;
    uint64_t off_node_str_off;
    uint64_t off_strings;
    uint64_t off_node_masks;
    uint64_t off_out_offsets;
    uint64_t off_out_edges;
    uint64_t off_in_offsets;
    uint64_t off_in_edges;
    uint64_t off_rel_offsets;
    uint64_t off_rel_edges;
};

struct RelEntry {
    char name[64];
    uint64_t edge_count;
    double weight_sum;
    float max_weight;
    uint32_t flags;
};

struct NodeMasks {
    uint64_t out_mask;
    uint64_t in_mask;
};

struct CsrEdge {
    uint32_t target;
    float weight;
    uint16_t rel_id;
    uint16_t flags;
};

struct RelCsrEdge {
    uint32_t src;
    uint32_t dst;
    float weight;
};

inline uint64_t align8(uint64_t v) {
    return (v + 7ULL) & ~7ULL;
}

} // namespace cnet
