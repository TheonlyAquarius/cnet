#pragma once

#include <cstdint>
#include <filesystem>
#include <iostream>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace cnet {

inline constexpr const char* kVersion = "0.2.0-dev";

enum class ExitCode : int {
    Ok = 0,
    NoResult = 1,
    Usage = 2,
    Runtime = 3,
    Interrupted = 130,
};

enum class Direction {
    Both,
    Out,
    In,
};

enum class OutputFormat {
    Tree,
    Json,
    Jsonl,
    Dot,
    Mermaid,
    Tsv,
    Table,
};

struct GlobalConfig {
    std::string db_path;
    std::string lang = "en";
    bool force_remote = false;
    bool force_local = false;
    bool quiet = false;
    int color_mode = 0; // 0 = auto, 1 = always, -1 = never
};

struct ColorPalette {
    bool enabled = false;
    const char* reset = "";
    const char* bold = "";
    const char* dim = "";
    const char* cyan = "";
    const char* bold_cyan = "";
    const char* green = "";
    const char* bold_green = "";
    const char* yellow = "";
    const char* magenta = "";
    const char* red = "";
    const char* blue = "";

    static ColorPalette create(int color_mode, bool is_tty);
};

// Normalize a user concept string (e.g. "dog", "hot dog", "/c/en/dog") -> "/c/en/hot_dog"
std::string normalize_concept(std::string_view input, std::string_view default_lang = "en");

// Normalize a relation name (e.g. "isa", "IsA", "/r/IsA", "dbpedia/genre") -> "IsA" / "dbpedia/genre"
std::string normalize_relation_name(std::string_view input);

// Extract readable label from a ConceptNet node URI ("/c/en/hot_dog/n" -> "hot dog [n]" or "hot dog")
std::string concept_label(std::string_view uri, bool include_pos = true);

// Extract base concept URI without sense/POS suffix ("/c/en/dog/n/wn/animal" -> "/c/en/dog")
std::string_view concept_base_uri(std::string_view uri);

// Extract language from ConceptNet URI ("/c/en/dog" -> "en", else "")
std::string_view concept_lang(std::string_view uri);

// Split string by delimiter
std::vector<std::string_view> split_sv(std::string_view s, char delim);
std::string trim(std::string_view s);
std::string to_lower(std::string_view s);

// Parse OutputFormat string
std::optional<OutputFormat> parse_format(std::string_view s);

// Discover default local index path or dump path
std::string discover_db_path(const std::string& explicit_path);
std::string discover_dump_path(const std::string& explicit_path);

// Escape JSON / DOT / Mermaid strings
std::string json_escape(std::string_view s);
std::string dot_escape(std::string_view s);
std::string mermaid_escape(std::string_view s);

// Setup SIGPIPE / SIGINT handling
void install_signal_handlers();
bool was_interrupted();

} // namespace cnet
