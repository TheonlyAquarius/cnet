#pragma once

#include "index_format.hpp"
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace cnet {

class IndexDB {
public:
    IndexDB() = default;
    ~IndexDB();

    IndexDB(const IndexDB&) = delete;
    IndexDB& operator=(const IndexDB&) = delete;

    bool open(const std::string& path, std::string* err_out = nullptr);
    void close();
    bool is_open() const { return base_ != nullptr; }
    const std::string& path() const { return path_; }

    uint64_t num_nodes() const { return hdr_ ? hdr_->num_nodes : 0; }
    uint64_t num_edges() const { return hdr_ ? hdr_->num_edges : 0; }
    uint64_t num_rels() const { return hdr_ ? hdr_->num_rels : 0; }
    std::string_view lang_spec() const;

    std::string_view node_uri(uint32_t id) const;
    std::optional<uint32_t> find_node(std::string_view uri) const;

    // Find exact node and optionally all sense sub-nodes (/c/en/dog/*)
    std::vector<uint32_t> find_nodes_matching(std::string_view uri, bool include_senses) const;

    // Search nodes containing substring (case-insensitive)
    std::vector<uint32_t> search_nodes(std::string_view substr, size_t limit = 50) const;

    std::optional<uint16_t> find_rel(std::string_view name) const;
    std::string_view rel_name(uint16_t rel_id) const;
    const RelEntry& rel_info(uint16_t rel_id) const;

    NodeMasks node_masks(uint32_t id) const;

    std::span<const CsrEdge> out_edges(uint32_t id) const;
    std::span<const CsrEdge> in_edges(uint32_t id) const;
    std::span<const RelCsrEdge> rel_edges(uint16_t rel_id) const;

private:
    std::string path_;
    int fd_ = -1;
    size_t file_size_ = 0;
    const uint8_t* base_ = nullptr;
    const IndexHeader* hdr_ = nullptr;

    const RelEntry* rel_table_ = nullptr;
    const uint64_t* node_str_off_ = nullptr;
    const char* strings_ = nullptr;
    const NodeMasks* node_masks_ = nullptr;
    const uint64_t* out_offsets_ = nullptr;
    const CsrEdge* out_edges_ = nullptr;
    const uint64_t* in_offsets_ = nullptr;
    const CsrEdge* in_edges_ = nullptr;
    const uint64_t* rel_offsets_ = nullptr;
    const RelCsrEdge* rel_edges_ = nullptr;
};

} // namespace cnet
