#pragma once

#include "diagnostics/PapyrusLog.hpp"

#include <filesystem>
#include <string>

namespace fo4mx::diagnostics {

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
};
LastSessionFiles defaultLastSessionFiles();

// The last game session in one page: whether it crashed, hung or closed, and the top findings of each log
// written in it, each with the Diagnostics button that reads that log in full. A log older than the session's
// start (f4se.log's time) belongs to an earlier session and is only mentioned.
std::string lastSessionSummary(const LastSessionFiles& files, const ScriptOwner& scriptOwner = {});

} // namespace fo4mx::diagnostics
