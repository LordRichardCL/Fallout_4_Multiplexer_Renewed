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
    // Plugins by name (each list is cut to kNamesKept; the counts above and pluginsAdded/Updated/RemovedCount
    // say how many there were). Added, updated and removed: since the build exported before (the scan's change
    // report). Newly compiled and returned: against the build compared with.
    std::vector<std::string> pluginsAdded, pluginsUpdated, pluginsRemoved, newlyCompiledNames, returnedNames;
    size_t pluginsAddedCount = 0, pluginsUpdatedCount = 0, pluginsRemovedCount = 0;
};

namespace build_history {

inline constexpr const char* kFile = "Multiplexer Build History.jsonl";
inline constexpr size_t kKept = 500; // entries kept (oldest dropped)
inline constexpr size_t kNamesKept = 40; // plugin names kept per list and entry

std::vector<BuildHistoryEntry> read(const std::filesystem::path& file);
// Appends an entry (keeping the newest kKept).
void append(const std::filesystem::path& file, const BuildHistoryEntry& entry);
// The newest entry becomes exported, with its export's name.
void markExported(const std::filesystem::path& file, const std::string& exportName);
// One line per build, newest first, for the command line and the support bundle.
std::string format(const std::vector<BuildHistoryEntry>& entries, size_t limit = 50);
std::string formatTime(std::time_t t);
// The plugin names of one entry, one line per non-empty list ("Newly compiled (3): A.esp, B.esp, C.esp").
std::string formatPlugins(const BuildHistoryEntry& e, const char* indent = "");
// The newest entry made before t (0 when there is none), e.g. the build a crash happened with.
const BuildHistoryEntry* lastBefore(const std::vector<BuildHistoryEntry>& entries, std::time_t t);
// For a crash at `crashTime`: the build exported last before it (or compiled, when none was exported), with its
// date and the plugins it brought in or changed, the likeliest place to look when the game ran well before it.
// Empty without such a build.
std::string crashNote(const std::vector<BuildHistoryEntry>& entries, std::time_t crashTime);

} // namespace build_history

} // namespace fo4mx
