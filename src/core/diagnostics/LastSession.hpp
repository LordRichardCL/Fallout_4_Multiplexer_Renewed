#pragma once

#include "diagnostics/PapyrusLog.hpp"

#include <filesystem>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace fo4mx {
class VirtualFileSystem;
}

namespace fo4mx::diagnostics {

// F4SE plugin DLLs the load order installs (Data\F4SE\Plugins\*.dll), with the mod that provides each.
struct InstalledDll {
    std::string dll, mod;
};

// Where the logs of a game session are. Empty paths are left out; the defaults are Documents\My Games\Fallout4's.
// Every log is optional: Dump Diver, the Load Monitor and the Diagnostic Recorder are separate installs, and the
// summary says nothing about one that is not there.
struct LastSessionFiles {
    std::filesystem::path f4seLog;          // F4SE\f4se.log: rewritten at every game start
    std::filesystem::path papyrusLog;       // Logs\Script\Papyrus.0.log: rewritten at every game start
    std::filesystem::path crashFolder;      // F4SE: Buffout 4's Crash-*.log
    std::filesystem::path dumpDiverFolder;  // F4SE\DumpDiver (optional mod)
    std::filesystem::path loadMonitorLog;   // the newest MultiplexerLoadMonitor.log (optional)
    std::filesystem::path recorderFolder;   // the Diagnostic Recorder's session logs (optional)
    std::string gameVersion;                // for the F4SE plugin advice; "" unknown
    // Where each summary's key facts are kept, to compare with the session before; empty: not kept.
    std::filesystem::path historyFile;
    bool recordHistory = true; // false: compare with the history without adding this session (support bundles)
    // From a scanned load order (optional): the F4SE DLLs it installs, and the mod providing each active plugin.
    std::vector<InstalledDll> installedDlls;
    std::map<std::string, std::vector<std::string>> activePluginsByMod;
};
LastSessionFiles defaultLastSessionFiles();

// When the game that wrote this f4se.log started (Unix time): F4SE writes it in the log's first line
// ("F4SE runtime: initialize (version = 0.6.23 010A0A30 01DD8330851618EC, ..."), a Windows file time. -1: not there.
long long f4seStartTime(std::string_view f4seLogText);

// The last game session in one page: whether it crashed, hung or closed, and the top findings of each log
// written in it, each with the Diagnostics button that reads that log in full. A log older than the session's
// start (written in f4se.log) belongs to an earlier session and is only mentioned.
std::string lastSessionSummary(const LastSessionFiles& files, const ScriptOwner& scriptOwner = {});
// This app's history of sessions summarised: <app data>\Multiplexer Session History.tsv.
std::filesystem::path defaultSessionHistoryFile();

// A session's key facts, kept to compare the next session with.
struct SessionSnapshot {
    long long start = -1;                  // local seconds (see lastSessionSummary)
    bool crashed = false;
    size_t papyrusErrors = 0, papyrusMb = 0, hangs = 0, refusedSaves = 0;
    double mainMenuSeconds = -1;           // from the Load Monitor; -1 unknown
    bool papyrusRead = true;               // false: no Papyrus log of this session, so its numbers say nothing
    bool monitorRead = true;               // the same for the Load Monitor (hangs, refused saves)
    std::vector<std::string> failedPlugins; // DLLs F4SE did not load
    std::vector<std::string> unboundScripts; // scripts calling functions no loaded plugin provides
};
std::vector<SessionSnapshot> readSessionHistory(const std::filesystem::path& file);
// Adds `s` (replacing a snapshot of the same start) and keeps the newest 30.
void recordSession(const std::filesystem::path& file, const SessionSnapshot& s);
// What changed from `before` to `now`, one line each; empty when nothing did.
std::vector<std::string> compareSessions(const SessionSnapshot& before, const SessionSnapshot& now);

// (Data\F4SE\Plugins\*.dll, see InstalledDll)
std::vector<InstalledDll> installedF4seDlls(const VirtualFileSystem& vfs);
// The installed DLLs f4se.log does not mention at all: F4SE never saw them at the last start (not deployed then,
// installed since, or the game started without F4SE). Empty when the log lists no plugin.
std::vector<InstalledDll> dllsF4seDidNotSee(const std::vector<InstalledDll>& installed, std::string_view f4seLogText);
// Mods whose scripts call functions no loaded F4SE plugin provides while the mod installs no F4SE DLL: their
// DLL was removed (or never installed) and their plugin is still on. `activePluginsByMod`: the mod providing
// each active plugin -> its plugins.
struct ModWithoutDll {
    std::string mod;
    std::vector<std::string> plugins, scripts;
    size_t calls = 0;
};
std::vector<ModWithoutDll> modsMissingTheirDll(const std::vector<PapyrusUnboundNatives>& unbound,
                                               const std::vector<InstalledDll>& installed,
                                               const std::map<std::string, std::vector<std::string>>& activePluginsByMod);

} // namespace fo4mx::diagnostics
