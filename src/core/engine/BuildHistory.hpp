#pragma once

#include <ctime>
#include <filesystem>
#include <string>
#include <vector>

namespace fo4mx {

// The builds made with this app, newest last: one line per compilation (JSON) in a file beside the results
// database, so a playthrough's history survives exports being deleted and the database being cleared. Each says
// when, what kind of build, whether it was exported or stopped (and on how many blocking errors), what it read
// and compiled, and how it compared with the build before it (records kept, new, moved, renumbered, removed).
struct BuildHistoryEntry {
    std::time_t time = 0;
    std::string kind;    // "Update Build" (cached work, FormIDs kept), "Full Rebuild", or "Compile"
    std::string outcome; // "exported", "stopped" (blocking errors) or "compiled" (not exported yet)
    std::string exportName; // the export's folder, once exported
    std::string appVersion;
    std::string pluginSources;
    size_t pluginsRead = 0, pluginsCompiled = 0, outputs = 0, records = 0, blockingErrors = 0;
    bool compared = false; // a previous build to compare with
    size_t kept = 0, added = 0, moved = 0, renumbered = 0, removed = 0, newlyCompiled = 0, returned = 0;
    double seconds = 0; // compiling, when known
};

namespace build_history {

inline constexpr const char* kFile = "Multiplexer Build History.jsonl";
inline constexpr size_t kKept = 500; // entries kept (oldest dropped)

std::vector<BuildHistoryEntry> read(const std::filesystem::path& file);
// Appends an entry (keeping the newest kKept).
void append(const std::filesystem::path& file, const BuildHistoryEntry& entry);
// The newest entry becomes exported, with its export's name.
void markExported(const std::filesystem::path& file, const std::string& exportName);
// One line per build, newest first, for the command line and the support bundle.
std::string format(const std::vector<BuildHistoryEntry>& entries, size_t limit = 50);
std::string formatTime(std::time_t t);

} // namespace build_history

} // namespace fo4mx
