#pragma once

#include "../../loadmonitor/MonitorCore.hpp"

#include <ctime>
#include <filesystem>
#include <map>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace fo4mx {
struct FormMapping;
struct ResolvedInstall;
class VirtualFileSystem;
}

namespace fo4mx::diagnostics {

// The Load Monitor (MultiplexerLoadMonitor.dll, an F4SE plugin that only watches the game's start-up and
// loads) as the app sees it: where its logs and load times are, a reading of a log in plain words, and the
// package that installs it with a mod manager.

constexpr const char* kLoadMonitorDll = "MultiplexerLoadMonitor.dll";
constexpr const char* kLoadMonitorIni = "MultiplexerLoadMonitor.ini";
constexpr const char* kLoadMonitorLog = "MultiplexerLoadMonitor.log";
// The editions of 0.7 and earlier: left installed beside the 0.8 one, one of them runs instead of it.
const std::vector<std::string>& oldLoadMonitorEditions();

// The monitor DLLs the scanned mod space installs into Data\F4SE\Plugins (this one and the 0.7 editions),
// each with the file that provides it and the mod (or the game's Data folder) it comes from.
struct InstalledLoadMonitor {
    std::string dll;
    std::filesystem::path file;
    std::string source;
    bool old = false;    // a 0.7 edition
    bool winner = true;  // the copy the game gets (another mod's copy of the same DLL wins otherwise)
};
std::vector<InstalledLoadMonitor> installedLoadMonitors(const VirtualFileSystem& vfs);
// Where its logs can be: the game's Data\F4SE\Plugins, Mod Organizer 2's overwrite (where the game's writes
// to Data go), the folders the DLLs are in, and Documents\My Games\Fallout4\F4SE.
std::vector<std::filesystem::path> loadMonitorFolders(const ResolvedInstall* install,
                                                      const std::vector<InstalledLoadMonitor>& installed);

// Output plugin (lower case) -> the plugins its records come from, most first (from a build's FormID map).
using OutputSources = std::map<std::string, std::vector<std::pair<std::string, size_t>>>;
OutputSources outputSources(const std::vector<FormMapping>& formMap);

// The monitor's files in the folders it writes to (beside the DLL, or Documents\My Games\Fallout4\F4SE):
// the newest log, the earlier sessions' logs it kept (newest first), and the load times file.
struct LoadMonitorFiles {
    std::filesystem::path log;
    std::vector<std::filesystem::path> keptLogs;
    std::filesystem::path loadTimes;
    std::vector<std::filesystem::path> oldEditionLogs; // logs of 0.7 editions (MultiplexerLoadMonitorMemory.log, ...)
};
LoadMonitorFiles findLoadMonitorFiles(const std::vector<std::filesystem::path>& folders);

struct LoadMonitorReading {
    std::string version;      // "0.8.0"
    std::string game;         // "F4SE 0.6.23, Fallout 4 1.10.163"
    bool stayedOff = false;   // an older edition ran instead (its own line says which)
    std::string stayedOffLine;
    struct Stage {
        std::string name;
        double at = 0; // seconds since the monitor loaded
        std::string what;
    };
    std::vector<Stage> stages;
    struct Silence {
        double at = 0;          // when the first note about it was written
        long long ms = 0;       // how long it lasted (or had lasted at its last note)
        bool ended = false;     // activity seen again
        std::string stage, lastObserved, lastPlugin, lastArchive;
        std::string verdict;    // the plain reading of the thread samples
        std::string memory;     // what committed memory did
    };
    std::vector<Silence> silences;
    struct Hang {
        double at = 0;
        long long ms = 0;
        bool ended = false;
        std::string stage, lastObserved, verdict;
    };
    std::vector<Hang> hangs;
    std::vector<std::string> loadTimes;      // "Load time: ..." lines
    std::vector<std::string> warnings;       // memory warnings
    std::vector<std::string> notes;          // other editions, imports not observed, ...
    std::string lastGrowth, lastStagesMemory; // the last memory reports
    std::string atDataReady, atMainMenu;
    size_t heartbeats = 0;
    double lastHeartbeatAt = -1, lastLineAt = 0;
    bool unloaded = false;    // "Monitor unloading": the game closed normally
    bool mainMenu = false, saveLoaded = false;
};

// A log's text (any version since 0.1) read line by line.
LoadMonitorReading readLoadMonitorLog(std::string_view text);
// How the session ended, in one sentence.
std::string loadMonitorEnding(const LoadMonitorReading& r);
// The reading in plain words; output plugins it names are followed by the plugins their records come from.
std::string formatLoadMonitorReading(const LoadMonitorReading& r, const OutputSources* sources = nullptr);

std::vector<loadmon::LoadTime> readLoadTimes(const std::filesystem::path& file);
// "19 Dec 14:10  start-up 3 min 10 s" lines, newest first.
std::string formatLoadTimes(const std::vector<loadmon::LoadTime>& times, size_t limit = 30);
// "12.3 s", "4 min 05 s", "1 h 02 min" back to milliseconds (-1 when not a duration).
long long parseDuration(std::string_view text);

// For the support bundle: the newest log and the two before it, the load times, the 0.7 editions' logs, and
// the reading of the newest log with the load times ("load monitor.txt").
struct LoadMonitorForBundle {
    std::vector<std::pair<std::filesystem::path, std::string>> files; // file, path in the bundle
    std::string reading;
};
LoadMonitorForBundle loadMonitorForBundle(const std::vector<std::filesystem::path>& folders,
                                          const OutputSources* sources = nullptr);
// The reading of a log file: its name, the reading, and the load times beside it.
std::string loadMonitorReadingOf(const std::filesystem::path& log, const OutputSources* sources = nullptr,
                                 const std::filesystem::path& loadTimes = {});
// The output sources of a build folder (its Multiplexer_FormMap.tsv, in Data or the folder itself); empty
// without one.
OutputSources outputSourcesOf(const std::filesystem::path& buildFolder);

// Fallout4Prefs.ini's display mode: 1 exclusive full screen (the overlay is then drawn in the game's picture),
// 0 windowed or borderless, -1 unknown (no file).
int exclusiveFullScreen(const std::filesystem::path& prefsIni);

// The load times recorded while each build was the one in the game: from its export to the next build's
// export. `exportTimes` ascending (Unix seconds); one result per build, in the same order.
struct BuildLoadTimes {
    size_t startups = 0, saves = 0;
    long long startupMs = 0, saveMs = 0; // medians
};
std::vector<BuildLoadTimes> loadTimesPerBuild(const std::vector<std::time_t>& exportTimes,
                                              const std::vector<loadmon::LoadTime>& times);
// "2026-12-19 14:10:05" (local time) to Unix seconds; 0 when not a time.
std::time_t loadTimeWhen(const std::string& when);

// The monitor, ready to install with a mod manager: <root>\Load Monitor\Data\F4SE\Plugins\ (the DLL and
// its ini), a zip of Data\ and an instructions file.
struct LoadMonitorPackage {
    bool written = false;
    std::filesystem::path folder, zip, instructions;
    std::string problem;
};
constexpr const char* kLoadMonitorFolderName = "Load Monitor";
constexpr const char* kLoadMonitorZipName = "Multiplexer Load Monitor.zip";
LoadMonitorPackage writeLoadMonitorPackage(const std::filesystem::path& dll, const std::filesystem::path& ini,
                                           const std::filesystem::path& root);
void removeLoadMonitorPackage(const std::filesystem::path& root);
std::string loadMonitorInstructions();

} // namespace fo4mx::diagnostics
