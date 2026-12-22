#pragma once

#include <filesystem>
#include <map>
#include <string>
#include <vector>

namespace fo4mx {
struct BuildHistoryEntry;
}

namespace fo4mx::diagnostics {

// Finding the plugin behind a crash that repeats, by halves: each test session switches off half of the
// plugins still suspected. If the game still crashes, the culprit is in the half left on; if not, in the half
// switched off. About log2(n) sessions find one plugin among n (5 for 30). The last one left is only named once
// a session ran without a crash: when every session crashed, one more switches it off too, and a crash then
// means that none of the suspects is behind it. It only says what to switch off; the load order is changed by
// the user, in the mod manager.
struct CrashBisect {
    std::vector<std::string> candidates; // still suspected
    std::vector<std::string> off;        // to switch off for the next session (a half of the candidates)
    std::vector<std::string> history;    // one line per session recorded
    int round = 0;
    bool cleared = false;  // a session with plugins switched off ran without the crash
    bool ruledOut = false; // it crashed with each suspect switched off: none of them is behind it
    bool active() const { return !candidates.empty(); }
    bool found() const { return candidates.size() == 1 && cleared && !ruledOut; }
    bool finished() const { return found() || ruledOut; } // no more sessions to play
};

// plugin (lowercase) -> the plugins that list it as a master: they go off with it (a plugin cannot load without
// its masters).
using PluginDependents = std::map<std::string, std::vector<std::string>>;

// Starts with `suspects` (duplicates and empty names dropped, order kept). A suspect that needs one switched off
// goes off with it, so `off` holds those too: a session then says something about every plugin it switched off.
CrashBisect startCrashBisect(const std::vector<std::string>& suspects, const PluginDependents& dependents = {});
// The session's result with `off` switched off: whether the game still crashed.
void recordCrashBisect(CrashBisect& b, bool crashed, const PluginDependents& dependents = {});
// Every plugin to switch off for the next session: `off` and, through any depth, the plugins that need them.
std::vector<std::string> crashBisectSwitchOff(const CrashBisect& b, const PluginDependents& dependents = {});
// What to do next, in plain words.
std::string formatCrashBisect(const CrashBisect& b, const PluginDependents& dependents = {});

// The plugins the build before a crash brought in or changed (added, updated, newly compiled, returned), from
// the build history: the usual suspects.
std::vector<std::string> crashBisectSuspects(const BuildHistoryEntry& build);

// Kept between sessions in a small text file.
std::filesystem::path defaultCrashBisectFile(); // <app data>\Multiplexer Crash Bisect.txt
CrashBisect readCrashBisect(const std::filesystem::path& file);
void writeCrashBisect(const std::filesystem::path& file, const CrashBisect& b); // an empty one removes the file

} // namespace fo4mx::diagnostics
