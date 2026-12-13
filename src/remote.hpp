#pragma once

#include "common.hpp"
#include <string>
#include <vector>

namespace cnet {

struct RemoteEdge {
    std::string start_uri;
    std::string start_label;
    std::string start_lang;
    std::string end_uri;
    std::string end_label;
    std::string end_lang;
    std::string rel;
    float weight = 1.0f;
};

class RemoteClient {
public:
    RemoteClient(std::string base_url = "https://conceptnet.io", int delay_ms = 250);
    ~RemoteClient();

    RemoteClient(const RemoteClient&) = delete;
    RemoteClient& operator=(const RemoteClient&) = delete;

    // Query /c/<lang>/<term>?limit=... (or full URI)
    bool fetch_node(const std::string& node_uri, int limit, std::vector<RemoteEdge>& out_edges, std::string* err_out = nullptr);

    // Query /r/<rel>?limit=...
    bool fetch_rel(const std::string& rel_name, int limit, std::vector<RemoteEdge>& out_edges, std::string* err_out = nullptr);

private:
    bool fetch_url(const std::string& url, std::string& body, std::string* err_out);
    bool parse_edges_json(const std::string& body, std::vector<RemoteEdge>& out_edges, std::string* err_out);

    std::string base_url_;
    int delay_ms_;
    bool first_request_ = true;
    void* curl_handle_ = nullptr;
};

} // namespace cnet
