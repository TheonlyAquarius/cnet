#include "common.hpp"

#include <algorithm>
#include <cctype>
#include <csignal>
#include <cstdlib>
#include <filesystem>
#include <sstream>

namespace fs = std::filesystem;

namespace cnet {

namespace {
volatile sig_atomic_t g_interrupted = 0;

void handle_sigint(int) {
    g_interrupted = 1;
}
} // namespace

void install_signal_handlers() {
    std::signal(SIGPIPE, SIG_IGN);
    struct sigaction sa{};
    sa.sa_handler = handle_sigint;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = 0;
    sigaction(SIGINT, &sa, nullptr);
}

bool was_interrupted() {
    return g_interrupted != 0;
}

ColorPalette ColorPalette::create(int color_mode, bool is_tty) {
    ColorPalette p;
    bool use_color = false;
    if (color_mode > 0) {
        use_color = true;
    } else if (color_mode == 0) {
        const char* no_color = std::getenv("NO_COLOR");
        if (no_color == nullptr || no_color[0] == '\0') {
            use_color = is_tty;
        }
    }
    if (!use_color) {
        return p;
    }
    p.enabled = true;
    p.reset = "\033[0m";
    p.bold = "\033[1m";
    p.dim = "\033[2m";
    p.cyan = "\033[36m";
    p.bold_cyan = "\033[1;36m";
    p.green = "\033[32m";
    p.bold_green = "\033[1;32m";
    p.yellow = "\033[33m";
    p.magenta = "\033[35m";
    p.red = "\033[31m";
    p.blue = "\033[34m";
    return p;
}

std::string trim(std::string_view s) {
    size_t b = 0;
    while (b < s.size() && std::isspace(static_cast<unsigned char>(s[b]))) ++b;
    size_t e = s.size();
    while (e > b && std::isspace(static_cast<unsigned char>(s[e - 1]))) --e;
    return std::string(s.substr(b, e - b));
}

std::string to_lower(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (unsigned char c : s) {
        out.push_back(static_cast<char>(std::tolower(c)));
    }
    return out;
}

std::vector<std::string_view> split_sv(std::string_view s, char delim) {
    std::vector<std::string_view> out;
    size_t start = 0;
    while (start <= s.size()) {
        size_t pos = s.find(delim, start);
        if (pos == std::string_view::npos) {
            out.push_back(s.substr(start));
            break;
        }
        out.push_back(s.substr(start, pos - start));
        start = pos + 1;
    }
    return out;
}

std::string normalize_concept(std::string_view input, std::string_view default_lang) {
    std::string s = trim(input);
    if (s.empty()) return s;
    if (s.rfind("/c/", 0) == 0) {
        // Strip trailing slash if present
        while (s.size() > 1 && s.back() == '/') s.pop_back();
        return s;
    }
    if (s.rfind("c/", 0) == 0) {
        s.insert(s.begin(), '/');
        while (s.size() > 1 && s.back() == '/') s.pop_back();
        return s;
    }
    // Convert spaces to underscores and lowercase ASCII characters
    std::string term;
    term.reserve(s.size());
    bool prev_underscore = false;
    for (unsigned char ch : s) {
        if (std::isspace(ch)) {
            if (!term.empty() && !prev_underscore) {
                term.push_back('_');
                prev_underscore = true;
            }
        } else {
            term.push_back(static_cast<char>(std::tolower(ch)));
            prev_underscore = (ch == '_');
        }
    }
    while (!term.empty() && term.back() == '_') term.pop_back();
    std::string out = "/c/";
    out.append(default_lang);
    out.push_back('/');
    out.append(term);
    return out;
}

std::string normalize_relation_name(std::string_view input) {
    std::string s = trim(input);
    if (s.rfind("/r/", 0) == 0) {
        s.erase(0, 3);
    } else if (s.rfind("r/", 0) == 0) {
        s.erase(0, 2);
    }
    while (!s.empty() && s.back() == '/') s.pop_back();
    return s;
}

std::string_view concept_lang(std::string_view uri) {
    if (uri.rfind("/c/", 0) != 0) return {};
    size_t rest = 3;
    size_t slash = uri.find('/', rest);
    if (slash == std::string_view::npos) return {};
    return uri.substr(rest, slash - rest);
}

std::string_view concept_base_uri(std::string_view uri) {
    if (uri.rfind("/c/", 0) != 0) return uri;
    size_t s1 = uri.find('/', 3);
    if (s1 == std::string_view::npos) return uri;
    size_t s2 = uri.find('/', s1 + 1);
    if (s2 == std::string_view::npos) return uri;
    return uri.substr(0, s2);
}

std::string concept_label(std::string_view uri, bool include_pos) {
    if (uri.rfind("/c/", 0) != 0) {
        return std::string(uri);
    }
    size_t s1 = uri.find('/', 3);
    if (s1 == std::string_view::npos) return std::string(uri);
    size_t s2 = uri.find('/', s1 + 1);
    std::string_view raw_term = (s2 == std::string_view::npos)
        ? uri.substr(s1 + 1)
        : uri.substr(s1 + 1, s2 - (s1 + 1));

    std::string out;
    out.reserve(raw_term.size() + 8);
    for (char ch : raw_term) {
        out.push_back(ch == '_' ? ' ' : ch);
    }
    if (include_pos && s2 != std::string_view::npos && s2 + 1 < uri.size()) {
        std::string_view rest = uri.substr(s2 + 1);
        out.append(" [");
        out.append(rest);
        out.push_back(']');
    }
    return out;
}

std::optional<OutputFormat> parse_format(std::string_view s) {
    std::string low = to_lower(trim(s));
    if (low == "tree") return OutputFormat::Tree;
    if (low == "json") return OutputFormat::Json;
    if (low == "jsonl" || low == "ndjson") return OutputFormat::Jsonl;
    if (low == "dot" || low == "graphviz") return OutputFormat::Dot;
    if (low == "mermaid" || low == "mmd") return OutputFormat::Mermaid;
    if (low == "tsv") return OutputFormat::Tsv;
    if (low == "table") return OutputFormat::Table;
    return std::nullopt;
}

std::string discover_db_path(const std::string& explicit_path) {
    if (!explicit_path.empty()) return explicit_path;
    if (const char* env_db = std::getenv("CNET_DB")) {
        std::error_code ec;
        if (env_db[0] != '\0' && fs::exists(env_db, ec) && fs::is_regular_file(env_db, ec)) {
            return env_db;
        }
    }
    std::vector<fs::path> candidates = {
        fs::path("./cnet.idx"),
    };
    if (const char* xdg = std::getenv("XDG_DATA_HOME")) {
        if (xdg[0] != '\0') {
            candidates.push_back(fs::path(xdg) / "cnet" / "cnet.idx");
        }
    }
    if (const char* home = std::getenv("HOME")) {
        if (home[0] != '\0') {
            candidates.push_back(fs::path(home) / ".local" / "share" / "cnet" / "cnet.idx");
        }
    }
    candidates.emplace_back("/usr/local/share/cnet/cnet.idx");
    candidates.emplace_back("/usr/share/cnet/cnet.idx");
    for (const auto& p : candidates) {
        std::error_code ec;
        if (fs::exists(p, ec) && fs::is_regular_file(p, ec)) {
            return p.string();
        }
    }
    return {};
}

std::string discover_dump_path(const std::string& explicit_path) {
    if (!explicit_path.empty()) return explicit_path;
    std::vector<fs::path> dirs = {fs::path(".")};
    if (const char* xdg = std::getenv("XDG_DATA_HOME")) {
        if (xdg[0] != '\0') {
            dirs.push_back(fs::path(xdg) / "cnet");
        }
    }
    if (const char* home = std::getenv("HOME")) {
        if (home[0] != '\0') {
            dirs.push_back(fs::path(home) / ".local" / "share" / "cnet");
        }
    }
    dirs.emplace_back("/usr/local/share/cnet");
    dirs.emplace_back("/usr/share/cnet");
    for (const auto& dir : dirs) {
        std::error_code ec;
        if (!fs::exists(dir, ec) || !fs::is_directory(dir, ec)) continue;
        for (const auto& entry : fs::directory_iterator(dir, ec)) {
            std::string name = entry.path().filename().string();
            if (name.rfind("conceptnet-assertions-", 0) == 0 &&
                (name.ends_with(".csv.gz") || name.ends_with(".csv"))) {
                return entry.path().string();
            }
        }
    }
    return {};
}

std::string json_escape(std::string_view s) {
    std::string out;
    out.reserve(s.size() + 4);
    for (unsigned char c : s) {
        switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\b': out += "\\b"; break;
            case '\f': out += "\\f"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (c < 0x20) {
                    char buf[8];
                    snprintf(buf, sizeof(buf), "\\u%04x", c);
                    out += buf;
                } else {
                    out.push_back(static_cast<char>(c));
                }
        }
    }
    return out;
}

std::string dot_escape(std::string_view s) {
    std::string out;
    out.reserve(s.size() + 4);
    for (char c : s) {
        if (c == '"' || c == '\\') out.push_back('\\');
        if (c == '\n') { out += "\\n"; continue; }
        out.push_back(c);
    }
    return out;
}

std::string mermaid_escape(std::string_view s) {
    std::string out;
    out.reserve(s.size() + 4);
    for (char c : s) {
        if (c == '"') { out += "#quot;"; continue; }
        if (c == '<') { out += "&lt;"; continue; }
        if (c == '>') { out += "&gt;"; continue; }
        if (c == '\n') { out += " "; continue; }
        out.push_back(c);
    }
    return out;
}

} // namespace cnet
