#include "remote.hpp"

#include <chrono>
#include <curl/curl.h>
#include <simdjson.h>
#include <thread>

namespace cnet {

namespace {
size_t write_cb(void* contents, size_t size, size_t nmemb, void* userp) {
    size_t total = size * nmemb;
    static_cast<std::string*>(userp)->append(static_cast<const char*>(contents), total);
    return total;
}
} // namespace

RemoteClient::RemoteClient(std::string base_url, int delay_ms)
    : base_url_(std::move(base_url)), delay_ms_(delay_ms) {
    curl_global_init(CURL_GLOBAL_DEFAULT);
    curl_handle_ = curl_easy_init();
}

RemoteClient::~RemoteClient() {
    if (curl_handle_) {
        curl_easy_cleanup(static_cast<CURL*>(curl_handle_));
        curl_handle_ = nullptr;
    }
    curl_global_cleanup();
}

bool RemoteClient::fetch_url(const std::string& url, std::string& body, std::string* err_out) {
    if (!curl_handle_) {
        if (err_out) *err_out = "curl init failed";
        return false;
    }
    if (!first_request_ && delay_ms_ > 0) {
        std::this_thread::sleep_for(std::chrono::milliseconds(delay_ms_));
    }
    first_request_ = false;

    body.clear();
    CURL* curl = static_cast<CURL*>(curl_handle_);
    curl_easy_reset(curl);
    curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, write_cb);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &body);
    curl_easy_setopt(curl, CURLOPT_USERAGENT, "cnet-cli/0.1");
    curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT, 15L);
    curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 8L);

    CURLcode res = curl_easy_perform(curl);
    if (res != CURLE_OK) {
        if (err_out) *err_out = curl_easy_strerror(res);
        return false;
    }
    long http_code = 0;
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &http_code);
    if (http_code < 200 || http_code >= 300) {
        if (err_out) *err_out = "HTTP " + std::to_string(http_code) + " for " + url;
        return false;
    }
    return true;
}

bool RemoteClient::parse_edges_json(const std::string& body, std::vector<RemoteEdge>& out_edges, std::string* err_out) {
    out_edges.clear();
    simdjson::ondemand::parser parser;
    simdjson::padded_string padded(body);
    simdjson::ondemand::document doc;
    if (auto err = parser.iterate(padded).get(doc); err != simdjson::SUCCESS) {
        if (err_out) *err_out = std::string("JSON parse error: ") + simdjson::error_message(err);
        return false;
    }

    simdjson::ondemand::array arr;
    if (doc["edges"].get_array().get(arr) != simdjson::SUCCESS) {
        return true; // no edges field -> empty
    }

    for (auto edge_val : arr) {
        simdjson::ondemand::object obj;
        if (edge_val.get_object().get(obj) != simdjson::SUCCESS) continue;

        RemoteEdge re;
        std::string_view sv;
        if (obj["start"]["@id"].get_string().get(sv) == simdjson::SUCCESS) re.start_uri = std::string(sv);
        if (obj["start"]["label"].get_string().get(sv) == simdjson::SUCCESS) re.start_label = std::string(sv);
        if (obj["start"]["language"].get_string().get(sv) == simdjson::SUCCESS) re.start_lang = std::string(sv);
        if (obj["end"]["@id"].get_string().get(sv) == simdjson::SUCCESS) re.end_uri = std::string(sv);
        if (obj["end"]["label"].get_string().get(sv) == simdjson::SUCCESS) re.end_label = std::string(sv);
        if (obj["end"]["language"].get_string().get(sv) == simdjson::SUCCESS) re.end_lang = std::string(sv);
        if (obj["rel"]["label"].get_string().get(sv) == simdjson::SUCCESS) re.rel = std::string(sv);

        double w = 1.0;
        if (obj["weight"].get_double().get(w) == simdjson::SUCCESS) {
            re.weight = static_cast<float>(w);
        }

        if (!re.start_uri.empty() && !re.end_uri.empty() && !re.rel.empty()) {
            out_edges.push_back(std::move(re));
        }
    }
    return true;
}

bool RemoteClient::fetch_node(const std::string& node_uri, int limit, std::vector<RemoteEdge>& out_edges, std::string* err_out) {
    std::string url = base_url_ + node_uri + "?limit=" + std::to_string(limit > 0 ? limit : 50);
    std::string body;
    if (!fetch_url(url, body, err_out)) return false;
    return parse_edges_json(body, out_edges, err_out);
}

bool RemoteClient::fetch_rel(const std::string& rel_name, int limit, std::vector<RemoteEdge>& out_edges, std::string* err_out) {
    std::string norm = normalize_relation_name(rel_name);
    std::string url = base_url_ + "/r/" + norm + "?limit=" + std::to_string(limit > 0 ? limit : 50);
    std::string body;
    if (!fetch_url(url, body, err_out)) return false;
    return parse_edges_json(body, out_edges, err_out);
}

} // namespace cnet
