#pragma once

#include "../../loadmonitor/MonitorCore.hpp"

#include <cstdint>
#include <ctime>
#include <filesystem>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace fo4mx {
struct FormMapping;
struct BuildHistoryEntry;
struct ResolvedInstall;
class AssetIndex;
class Ba2Archive;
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
    std::string started;      // 0.9.3: "2026-12-21 22:11:09", the date the session started
    std::string fileWritten;  // when the log file was last written (set by loadMonitorReadingOf), "" unknown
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
        long long notedMs = 0;  // how long it had lasted at that first note (so it began at `at` less this)
        bool ended = false;     // activity seen again
        std::string stage, lastObserved, lastPlugin, lastArchive;
        std::string verdict;    // the plain reading of the thread samples
        std::string gameCode;   // 1.10.163: the game's functions on that thread's call stack (GameFunctions.hpp)
        std::string memory;     // what committed memory did
        std::string reads;      // 0.9.8: what was read by any route meanwhile
        // When the last thing opened was a loose precombined mesh or previs file: the cell it belongs to.
        std::string cellPlugin, cell;
        bool cellPrevis = false;
        // 0.9: where in the last archive read the game was ("Last archive position").
        std::string archive;
        std::uint64_t archiveOffset = 0;
        bool hasArchiveOffset = false;
        bool quickOnly = false; // 0.9.6: only the quick checks of its first seconds saw it (the log ends there)
    };
    std::vector<Silence> silences;
    // The loose precombined meshes and previs files the game opened (the monitor logs each one's first open),
    // by the cell they belong to, in the order first seen.
    struct CellFiles {
        std::string plugin, cell;
        size_t meshes = 0;
        bool previs = false;
    };
    std::vector<CellFiles> cellFiles;
    size_t lastCellFile = 0; // the one whose file was opened last
    // 0.9: file access. Paths under Data as the game asked for them: not found, and loose files opened.
    std::vector<std::string> notFound, looseFiles;
    std::string openTimes, readSpeed, namedSoFar; // the last lines of each
    double averageOpenMs = -1, slowestOpenMs = -1;
    struct DriveSpeed {
        char drive = 'C';
        double mbPerSecond = 0, mbRead = 0, secondsInReads = 0;
    };
    std::vector<DriveSpeed> drives;
    // Video memory: the largest use seen, its budget, and when.
    double vramPeakGb = 0, vramBudgetGb = 0, vramPeakAt = 0;
    std::string vramPeakStage;
    // 0.9: loading bursts during play.
    struct PlayLoad {
        double at = 0;      // when it ended
        long long ms = 0;
        double mb = 0;
        std::string top;    // "A.ba2 300.0 MB, B.esp 2.0 MB"
    };
    std::vector<PlayLoad> playLoads;
    // For the timeline: what was read in each summary (MB, the files listed) and the committed memory.
    struct Point {
        double at = 0;
        double readMb = -1, commitGb = -1;
    };
    std::vector<Point> points;
    struct Hang {
        double at = 0;
        long long ms = 0;
        long long notedMs = 0; // as for a silence
        bool ended = false;
        std::string stage, lastObserved, verdict, gameCode;
    };
    std::vector<Hang> hangs;
    // Save loads the game refused (F4SE PostLoadGame reporting failure), and whether the same save then loaded.
    struct FailedLoad {
        double at = 0;
        std::string save;
        double seconds = -1;     // from asking to load it to the refusal
        bool messageBox = false; // a message box opened right after (the game's "missing content" question)
        bool loadedAfter = false;
        double loadedAt = 0;
    };
    std::vector<FailedLoad> failedLoads;
    std::vector<std::string> loadTimes;      // "Load time: ..." lines
    // 0.9.6: the saves in the order they were loaded, with the monitor's notes on loads that never finished; and
    // the F4SE mods in use with their versions.
    std::vector<std::string> saveNotes;
    std::vector<loadmon::F4seMod> f4seMods;
    // 0.9.7, Detail=1: what the saves and the plugins need that is not loaded, and the parts of archives read
    // while each save loaded (`load`: 0 for the first save load of the log).
    std::vector<std::string> saveNeeds, pluginNeeds;
    std::vector<std::string> modData;    // 0.9.8, Detail=1: what the F4SE mods stored beside each save loaded
    bool compact = false;                // 0.10.0: files opened are counted, only the last ones are named
    std::string looseFolders, notListed; // ... "Textures\\Shared 44, ...", "1433 .ba2, ..."
    std::string hiddenReads;             // the game's reads were not seen, and why (also told from older logs)
    std::vector<std::string> saveLoads; // the save of each load, as the monitor names it
    struct ArchiveRead {
        double at = 0;
        size_t load = 0;
        std::string archive;
        std::vector<loadmon::ArchiveRange> ranges;
    };
    std::vector<ArchiveRead> archiveReads;
    std::vector<std::string> warnings;       // memory warnings
    std::vector<std::string> notes;          // other editions, imports not observed, ...
    std::string lastGrowth, lastStagesMemory; // the last memory reports
    std::string atDataReady, atMainMenu;
    size_t heartbeats = 0;
    double lastHeartbeatAt = -1, lastLineAt = 0;
    bool unloaded = false;    // "Monitor unloading": the game closed normally
    bool mainMenu = false, saveLoaded = false;
    // Where the loading time went, by plugin: the 5 s read windows in which it was the plugin read most, and
    // the silences that followed it (it was the last plugin seen). Largest first.
    struct PluginTime {
        std::string name;
        long long readMs = 0, quietMs = 0;
        size_t windows = 0, silences = 0;
        long long total() const { return readMs + quietMs; }
    };
    std::vector<PluginTime> pluginTimes;
};

// A precombined mesh (meshes\precombined\<plugin>\<cell>_<mesh>_OC.nif) or previs file (vis\<plugin>\<cell>.uvd)
// path: the plugin and the cell's FormID (8 hex digits, as in the name). False for any other path.
struct WorldFileCell {
    std::string plugin, cell;
    bool previs = false;
};
bool worldFileCell(std::string_view path, WorldFileCell& out);

// What the log's file names mean in the scanned load order (the app's asset index): the file inside an
// archive at a silence's archive position, the files not found that no mod provides, and the loose files
// that override an archive's copy, by mod.
struct LoadMonitorAssets {
    // Parallel to the silences: "Textures\\X.dds (in SomeMod - Textures.ba2, from SomeMod)", or empty. The game reads
    // 64 KB at a time: when several files are in that block, "one of A, B, C (in ...)".
    std::vector<std::string> silenceFiles;
    // 0.9.7: the files in the parts of archives read while saves loaded, in the order first read. `sure`: a block
    // was read that holds no other file; otherwise a neighbour may be what the game wanted.
    struct FileRead {
        double at = 0;
        size_t load = 0;
        std::string path, archive, mod;
        bool sure = false;
    };
    std::vector<FileRead> filesRead;
    std::set<std::string> unknownArchives; // read, but not in the scanned load order
    struct Missing {
        std::string folder; // "Meshes\\SomeMod"
        size_t count = 0;
        std::vector<std::string> examples;
    };
    std::vector<Missing> missing; // most first
    size_t missingTotal = 0, notFoundProvided = 0;
    struct Override {
        std::string mod;
        size_t files = 0;
        std::vector<std::pair<std::string, size_t>> archives; // the archives whose copies lose, most first
        std::vector<std::string> examples;
    };
    std::vector<Override> overrides; // most first
    size_t overrideTotal = 0, looseOnly = 0;
};
LoadMonitorAssets resolveLoadMonitorAssets(const LoadMonitorReading& r, const AssetIndex& assets);
// The entry of a BA2 whose data holds this byte (-1 when none does).
long long ba2EntryAt(const Ba2Archive& archive, std::uint64_t offset);
// The entries with data in this part of a BA2, in the order they are stored.
std::vector<size_t> ba2EntriesIn(const Ba2Archive& archive, std::uint64_t from, std::uint64_t size);
// The files read while saves loaded as a table to open in a spreadsheet (tab-separated, with a header line).
std::string loadMonitorFilesTable(const LoadMonitorReading& r, const LoadMonitorAssets& assets);

// A log's text (any version since 0.1) read line by line.
LoadMonitorReading readLoadMonitorLog(std::string_view text);
// How the session ended, in one sentence; and as a kind.
enum class LoadMonitorEnd { ClosedNormally, StayedOff, Hung, Crashed };
LoadMonitorEnd loadMonitorEndKind(const LoadMonitorReading& r);
// The time to the main menu (seconds since the monitor loaded), or -1.
double mainMenuAt(const LoadMonitorReading& r);
// Two sessions side by side (A the earlier one): the stages' times and the change, the time to the main menu,
// the silences (new ones in B), the slowest plugins, memory warnings and load times.
std::string compareLoadMonitorReadings(const LoadMonitorReading& a, const std::string& nameA,
                                       const LoadMonitorReading& b, const std::string& nameB,
                                       const OutputSources* sources = nullptr);
std::string compareLoadMonitorLogs(const std::filesystem::path& a, const std::filesystem::path& b,
                                   const OutputSources* sources = nullptr);
LoadMonitorReading readLoadMonitorFile(const std::filesystem::path& log);
// How long nothing had been seen when the log ends (0: it did not end in a silence).
long long quietAtEnd(const LoadMonitorReading& r);
std::string loadMonitorEnding(const LoadMonitorReading& r);
// The reading in plain words; output plugins it names are followed by the plugins their records come from.
std::string formatLoadMonitorReading(const LoadMonitorReading& r, const OutputSources* sources = nullptr,
                                     const LoadMonitorAssets* assets = nullptr);

// A session on a time line (seconds since the monitor loaded): the stages, silences, hangs and loading
// during play as spans, what was read in each 5 s summary and the committed memory as series. The app draws
// it (Diagnostics), the HTML report as SVG.
struct LoadMonitorTimeline {
    double end = 0;
    struct Span {
        double from = 0, to = 0;
        std::string label;
    };
    std::vector<Span> stages, silences, hangs, playLoads;
    std::vector<std::pair<double, double>> reads;  // (at, MB read in the summary before it)
    std::vector<std::pair<double, double>> commit; // (at, GB committed)
    double maxReadMb = 0, maxCommitGb = 0;
    bool empty() const { return end <= 0; }
};
LoadMonitorTimeline loadMonitorTimeline(const LoadMonitorReading& r);
// Tick marks for a time axis of `end` seconds: about `count` round steps (10 s, 30 s, 1 min, 5 min, ...).
std::vector<double> timelineTicks(double end, int count = 8);
std::string timelineTickLabel(double seconds);
// The time line as an SVG picture `width` pixels wide (its height is fixed).
std::string loadMonitorTimelineSvg(const LoadMonitorTimeline& t, int width = 960);
// A one-file HTML page: the title, the time line and the reading, for sharing (a forum post, Discord).
std::string loadMonitorHtmlReport(const std::string& title, const LoadMonitorTimeline& t, const std::string& reading);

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
                                          const OutputSources* sources = nullptr, const AssetIndex* assets = nullptr);
// The reading of a log file: its name, the reading, and the load times beside it.
std::string loadMonitorReadingOf(const std::filesystem::path& log, const OutputSources* sources = nullptr,
                                 const std::filesystem::path& loadTimes = {}, const AssetIndex* assets = nullptr);
// The output sources of a build folder (its Multiplexer_FormMap.tsv, in Data or the folder itself); empty
// without one.
OutputSources outputSourcesOf(const std::filesystem::path& buildFolder);

// Fallout4Prefs.ini's display mode: 1 exclusive full screen (the overlay is then drawn in the game's picture),
// 0 windowed or borderless, -1 unknown (no file).
int exclusiveFullScreen(const std::filesystem::path& prefsIni);

// The load times recorded while each build was the one in the game: from its export to the next build's
// export. `exportTimes` ascending (Unix seconds); one result per build, in the same order.
struct BuildLoadTimes {
    size_t startups = 0, saves = 0, plays = 0;
    long long startupMs = 0, saveMs = 0, playMs = 0; // medians (plays: loading during play, Load Monitor 0.9)
};
std::vector<BuildLoadTimes> loadTimesPerBuild(const std::vector<std::time_t>& exportTimes,
                                              const std::vector<loadmon::LoadTime>& times);
// When the latest exported build with load times starts up or loads saves clearly slower than the exported
// build before it (by `ratio` and at least `minMs`): one sentence naming the plugins it added, updated,
// compiled for the first time or returned; empty otherwise.
std::string slowerBuildNote(const std::vector<BuildHistoryEntry>& entries, const std::vector<loadmon::LoadTime>& times,
                            double ratio = 1.25, long long minMs = 10000);
// The names file the overlay reads (Documents\My Games\Fallout4\F4SE\MultiplexerLoadMonitor Names.tsv): each
// output plugin of a build with the plugins most of its records come from.
std::string loadMonitorNamesText(const OutputSources& sources, const std::string& build);
std::filesystem::path loadMonitorNamesFile();
bool writeLoadMonitorNames(const OutputSources& sources, const std::string& build, const std::filesystem::path& file);

// "2026-12-19 14:10:05" (local time) to Unix seconds; 0 when not a time.
std::time_t loadTimeWhen(const std::string& when);

// Why to install it, for the places that say it is missing. It is a mod of its own: the app never installs,
// packages or downloads it. Starts in lower case ("... : the Multiplexer Load Monitor, ...").
std::string loadMonitorSuggestion();

} // namespace fo4mx::diagnostics
