// Fallout 4 Multiplexer Load Monitor (MultiplexerLoadMonitor.dll): an F4SE plugin that only watches.
// It shows and logs which part of the start-up or a load the game is in, and which file it is working
// on, so a long load or a hang can be narrowed down. It changes nothing: no load order, record, archive,
// file, engine limit or save is touched, and every observed call is passed on unchanged.
//
// What it observes, and how (see docs/LOAD_MONITOR.md for the full table):
//   - F4SE's own messages (PostLoad, GameDataReady, InputLoaded, GameLoaded, NewGame, PreLoadGame,
//     PostLoadGame, ...), through F4SE's messaging interface.
//   - The F4SE Papyrus registration callback: F4SE calls it once the game's script virtual machine has
//     been created and is registering native functions.
//   - The F4SE Scaleform callback: F4SE calls it for every menu movie the game creates.
//   - The game's file opens (CreateFileW, CreateFileA), reads (ReadFile) and closes (CloseHandle), by
//     wrapping Fallout4.exe's own kernel32 imports: each wrapper calls the function it replaced with the
//     same arguments and returns its result and error code. No game address, structure or hook in game
//     code is used, so it does not depend on the game version.
//
// The log is MultiplexerLoadMonitor.log in Documents\My Games\Fallout4\F4SE (beside the DLL when that
// cannot be written). The overlay is a small
// click-through window in the corner of the game window, drawn by its own thread so it keeps counting
// when the game stops responding. It needs windowed or borderless mode: in exclusive full screen Windows
// shows only the game's own picture, so no other window can appear over it (the log has everything).
//
// Since 0.8 there is one edition (before: standard, ExclusiveFS, Memory and Memory ExclusiveFS):
//   - Memory readings (MemoryMonitor.inl, Memory=1, the default): the game's and the system's memory, read
//     from Windows about once a second and put against the file being read, the stage and any silence.
//     Nothing is hooked for them.
//   - In exclusive full screen, where no window can appear over the game, the overlay is drawn into the
//     game's own picture (InGameOverlay.inl): the swap chain's Present is wrapped and the box copied onto
//     the back buffer before each frame is shown. That hook into the game's rendering is made only when
//     Fallout4Prefs.ini asks for exclusive full screen (DrawInGame=auto, the default), or with DrawInGame=1.
// An older edition left installed beside it (their DLLs have other names) runs instead: this one stays off
// and its log says which to remove.
// Each start moves the log before to "MultiplexerLoadMonitor Logs" (the newest KeepLogs are kept), and each
// load's time goes to "MultiplexerLoadMonitor Load Times.tsv" beside the log.
//
// LAST OBSERVED OPERATION != CONFIRMED CAUSE OF HANG. The monitor sees file activity and F4SE events
// only; most of the game's work (building forms, cells, scripts) happens in memory where nothing here
// can see it.

#include "../recorder/F4SEPluginAbi.hpp"
#include "MonitorCore.hpp"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <shlobj.h>
#include <tlhelp32.h>
#if FO4MX_LOADMON_IN_GAME
#include <d3d11.h>
#include <dxgi.h>
#endif
#if FO4MX_LOADMON_MEMORY
#include <dxgi1_4.h>
#include <psapi.h>
#endif

#include <atomic>
#include <cstdio>
#include <cstring>
#include <iterator>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

namespace {

using namespace fo4mx::loadmon;
using Msg = f4se_abi::F4SEMessagingInterface;

constexpr std::uint32_t kVersion = f4se_abi::packVersion(0, 10, 0); // kMonitorVersionText in MonitorCore.hpp
constexpr const char* kVersionText = kMonitorVersionText;
#define FO4MX_LOADMON_NAME "MultiplexerLoadMonitor"
// The editions of 0.7 and earlier. Left installed beside this one, the highest of them runs (they do not
// know this one, which has the old standard edition's name) and this one stays off: two would observe and
// draw everything twice.
constexpr const wchar_t* kOldEditions[] = {L"MultiplexerLoadMonitorExclusiveFS.dll", L"MultiplexerLoadMonitorMemory.dll",
                                           L"MultiplexerLoadMonitorMemoryExclusiveFS.dll"};
constexpr const char* kName = FO4MX_LOADMON_NAME;
constexpr const wchar_t* kStem = L"" FO4MX_LOADMON_NAME; // the DLL's, ini's and log's name

// Settings, from MultiplexerLoadMonitor.ini beside the DLL ([Monitor] section); all optional.
struct Config {
    int overlay = -1;          // -1 auto (not over exclusive full screen), 0 off, 1 on
    bool looseFiles = false;   // also track loose files under Data (many thousands: off by default)
    bool trackReads = true;    // observe reads from tracked files
    bool menus = true;         // register the Scaleform callback to see menu movies being created
    long long quietMs = 15000; // no observed activity for this long while loading: a log note
    long long summaryMs = 5000;
    long long heartbeatMs = 60000; // after a load: a "still running" line this often (0: off)
    bool threads = true;       // sample the game's threads during a silence
    int fontSize = 14;         // overlay text height in pixels (10 to 48); the overlay scales with it
    HotKey toggleKey;          // shows or hides the overlay (default F10; "none": no key)
    std::string toggleKeyText = "F10";
    Corner position = Corner::TopLeft; // where in the game window
    std::string positionText = "TopLeft";
    int margin = 12;                    // pixels from the window's edges
    bool memory = true;                 // read the game's and the system's memory (Memory=0: off)
    int drawInGame = -1;                // -1 auto (in exclusive full screen), 0 never, 1 always
    int keepLogs = 5;                   // earlier sessions' logs kept (0: the log is replaced, as before 0.8)
    bool loadTimes = true;              // write each load's time to the load times file
    bool report = true;                 // write the short report beside the log
    bool compact = true;                // files opened are counted, not listed, and the last ones kept
    bool detail = true;                 // what the save and the plugins need, and the files read from archives
} g_cfg;
// Whether the overlay is drawn into the game's picture (Present wrapped): DrawInGame, and for auto whether
// Fallout4Prefs.ini asks for exclusive full screen. Set once at load.
bool g_drawInGame = false;
std::wstring g_logDir; // where the log went (the DLL's folder, or My Games\Fallout4\F4SE)
long long g_processAgeMs = 0; // how long the game process had run when the monitor loaded
std::atomic<long long> g_saveStart{-1};
std::atomic<bool> g_loadingSave{false};
std::atomic<bool> g_startupTimed{false};
long long g_lastStartupMs = 0, g_lastSaveMs = 0; // from the load times file, at load
std::mutex g_verdictLock;
std::string g_verdict;              // what the last thread samples say, in plain words
std::atomic<long long> g_verdictAt{-1};
std::string g_saveName; // the save being loaded (under g_verdictLock)

HMODULE g_module = nullptr;
HANDLE g_log = INVALID_HANDLE_VALUE;
std::mutex g_logLock;
LARGE_INTEGER g_freq{}, g_start{};
std::wstring g_dataDirW;
std::string g_dataDir; // lower case, trailing separator
std::wstring g_myGames;

State g_state;
FileTable g_files;
std::atomic<TrackedFile*> g_lastRead{nullptr};
std::atomic<long long> g_lastReadAt{-1};
#if FO4MX_LOADMON_MEMORY
// The last plugin or archive read, and when: memory growth is put against it (loose files such as music,
// which the game reads now and then for minutes, are left out).
std::atomic<TrackedFile*> g_lastBulk{nullptr};
std::atomic<long long> g_lastBulkAt{-1};
#endif
std::atomic<long long> g_lastRefresh{0};
std::atomic<bool> g_loading{true};   // inside start-up or a load: quiet notes and read summaries are on
std::atomic<bool> g_dataReady{false};
std::atomic<bool> g_stop{false};
std::atomic<unsigned> g_menus{0};
std::atomic<unsigned> g_failedOpens{0};
std::atomic<unsigned> g_looseOpens{0};
// File access (0.9): open times and reading speed per drive; files not found under Data and loose files
// opened, each named once (up to 5,000 of each); the last archive read; loading bursts during play.
AccessStats g_access;
NameOnce g_notFound(5000), g_looseNames(5000);
std::atomic<TrackedFile*> g_lastArchive{nullptr};
std::atomic<long long> g_saveFileAt{0};           // the save file being loaded: when it was opened, and what had
std::atomic<std::uint64_t> g_saveFileBytes{0};    // been read of it before (it can be loaded again)
std::atomic<bool> g_inPlay{false}; // a save has loaded (or a new game has settled) and nothing is loading
std::atomic<long long> g_newGameAt{-1}; // when New Game was chosen, while its world loads (-1: not)
long long elapsedUs(const LARGE_INTEGER& from)
{
    LARGE_INTEGER t;
    QueryPerformanceCounter(&t);
    return g_freq.QuadPart ? (t.QuadPart - from.QuadPart) * 1000000 / g_freq.QuadPart : 0;
}
std::atomic<bool> g_sawArchive{false}, g_sawPlugin{false};
std::string g_editionNote; // set once at load, before the overlay starts: another edition installed too
f4se_abi::PluginHandle g_handle = f4se_abi::kPluginHandleInvalid;
DWORD g_mainThread = 0;   // the thread F4SE loads plugins on: the game's main thread
DWORD g_dataThread = 0;   // the thread that sent GameDataReady (the game's data loader)
DWORD g_watchThread = 0;
std::atomic<DWORD> g_loadThread{0}; // the thread loading a save, while it loads (0: none)
SameDllCounter g_sameDll;            // used by the watchdog thread only
// The session as the short report tells it, the order its saves were loaded in, and the loads of earlier sessions
// that never finished. Written by the message handler and the watchdog; the watchdog writes the file.
std::mutex g_reportLock;
ReportData g_report;
SaveOrder g_saveOrder;
SaveHistory g_saveHistory;
std::string g_saveOrderText;          // how the save being loaded comes in the session
std::atomic<bool> g_reportDue{false};
std::atomic<bool> g_pluginsLoaded{false}; // F4SE has loaded every plugin: they can be listed
// Detail=1 (its own thread, which runs only then): the archive reads of the load, and the save to check.
ArchiveReads g_archiveReads;
std::string g_detailSave;             // under g_reportLock; emptied when taken

// Compact=1: what is counted in place of a line each.
Tally g_looseFolders, g_notListed;
std::atomic<int> g_notFoundListed{0};

using CreateFileW_t = HANDLE(WINAPI*)(LPCWSTR, DWORD, DWORD, LPSECURITY_ATTRIBUTES, DWORD, DWORD, HANDLE);
using CreateFileA_t = HANDLE(WINAPI*)(LPCSTR, DWORD, DWORD, LPSECURITY_ATTRIBUTES, DWORD, DWORD, HANDLE);
using ReadFile_t = BOOL(WINAPI*)(HANDLE, LPVOID, DWORD, LPDWORD, LPOVERLAPPED);
using CloseHandle_t = BOOL(WINAPI*)(HANDLE);
CreateFileW_t g_prevOpenW = nullptr;
CreateFileA_t g_prevOpenA = nullptr;
ReadFile_t g_prevRead = nullptr;
CloseHandle_t g_prevClose = nullptr;
struct Wrapped {
    void** slot;
    void* ours;
    void* previous;
};
std::vector<Wrapped> g_wrapped; // put back if the DLL is ever unloaded before the process ends

// Milliseconds since F4SEPlugin_Load, in integers: the game changes the floating-point settings of some
// of its threads.
long long now()
{
    if (!g_freq.QuadPart)
        return 0;
    LARGE_INTEGER t;
    QueryPerformanceCounter(&t);
    const long long ticks = t.QuadPart - g_start.QuadPart;
    return ticks / g_freq.QuadPart * 1000 + ticks % g_freq.QuadPart * 1000 / g_freq.QuadPart;
}

std::string utf8(const std::wstring& w)
{
    if (w.empty())
        return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    std::string s(static_cast<size_t>(n > 0 ? n : 0), '\0');
    if (n > 0)
        WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), s.data(), n, nullptr, nullptr);
    return s;
}

std::wstring wide(const std::string& s)
{
    if (s.empty())
        return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    std::wstring w(static_cast<size_t>(n > 0 ? n : 0), L'\0');
    if (n > 0)
        MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), w.data(), n);
    return w;
}

// One line: wall clock, then time since load. Lines are not flushed one by one (that would slow the
// game's loading); Windows keeps what was written even if the game hangs or is ended.
// In a compact log a line stays, or is one of the last files opened, or takes the place of the one before.
enum class LogAs { Keep, File, Status };
CompactLog g_compactLog; // under g_logLock

void write(const std::string& text, bool flush, LogAs as)
{
    std::lock_guard<std::mutex> lock(g_logLock);
    if (g_log == INVALID_HANDLE_VALUE)
        return;
    SYSTEMTIME t;
    GetLocalTime(&t);
    const long long ms = now();
    char stamp[48];
    std::snprintf(stamp, sizeof(stamp), "[%02u:%02u:%02u.%03u +%4lld.%03llds] ", t.wHour, t.wMinute, t.wSecond,
                  t.wMilliseconds, ms / 1000, ms % 1000);
    const std::string line = stamp + text + "\r\n";
    DWORD written = 0;
    if (!g_cfg.compact) {
        WriteFile(g_log, line.data(), static_cast<DWORD>(line.size()), &written, nullptr);
    } else {
        const CompactLog::Write w = as == LogAs::File     ? g_compactLog.file(line)
                                    : as == LogAs::Status ? g_compactLog.status(line)
                                                          : g_compactLog.keep(line);
        LARGE_INTEGER at{};
        at.QuadPart = static_cast<LONGLONG>(w.at);
        if (SetFilePointerEx(g_log, at, nullptr, FILE_BEGIN))
            WriteFile(g_log, w.bytes.data(), static_cast<DWORD>(w.bytes.size()), &written, nullptr);
        if (w.cut)
            SetEndOfFile(g_log);
    }
    if (flush)
        FlushFileBuffers(g_log);
}

void log(const std::string& text, bool flush = false)
{
    write(text, flush, LogAs::Keep);
}

// Before a note about a silence, a freeze or a refused save: a compact log keeps what was opened and read last.
void keepLastFiles()
{
    if (!g_cfg.compact)
        return;
    {
        std::lock_guard<std::mutex> lock(g_logLock);
        g_compactLog.settle();
    }
    if (g_cfg.detail)
        for (const auto& l : g_archiveReads.lines())
            log(l);
}

#if FO4MX_LOADMON_MEMORY
void memoryAtStage(const std::string& stageName);
void memoryReport();
#endif

void milestone(const std::string& stageName, const std::string& what)
{
    const long long t = now();
    g_lastRead.store(nullptr);
    g_state.stage(stageName, t);
    g_state.current(what, t);
    g_state.completed(what, t);
    log("Stage: " + stageName + " | " + what, true);
#if FO4MX_LOADMON_MEMORY
    memoryAtStage(stageName);
#endif
}

std::wstring moduleDir()
{
    wchar_t path[MAX_PATH * 2];
    const DWORD n = GetModuleFileNameW(g_module, path, MAX_PATH * 2);
    std::wstring p(path, n);
    return p.substr(0, p.find_last_of(L"\\/") + 1);
}

std::wstring knownFolder(REFKNOWNFOLDERID id)
{
    PWSTR p = nullptr;
    std::wstring out;
    if (SUCCEEDED(SHGetKnownFolderPath(id, 0, nullptr, &p)) && p) {
        out = p;
        if (!out.empty() && out.back() != L'\\')
            out += L'\\';
    }
    CoTaskMemFree(p);
    return out;
}

void readConfig()
{
    const std::wstring file = moduleDir() + kStem + L".ini";
    wchar_t buf[32] = {};
    const auto on = [&file](const wchar_t* name, bool otherwise) {
        wchar_t text[32] = {};
        GetPrivateProfileStringW(L"Monitor", name, L"", text, 32, file.c_str());
        return settingOn(utf8(text), otherwise);
    };
    GetPrivateProfileStringW(L"Monitor", L"Overlay", L"auto", buf, 32, file.c_str());
    const std::string o = lowerAscii(utf8(buf));
    g_cfg.overlay = (o == "0" || o == "off") ? 0 : (o == "1" || o == "on") ? 1 : -1;
    g_cfg.looseFiles = on(L"LooseFiles", false);
    g_cfg.trackReads = on(L"TrackReads", true);
    g_cfg.menus = on(L"MenuMovies", true);
    g_cfg.quietMs = 1000LL * std::max(5, static_cast<int>(GetPrivateProfileIntW(L"Monitor", L"QuietSeconds", 15, file.c_str())));
    g_cfg.threads = on(L"ThreadSamples", true);
    {
        wchar_t key[64] = {};
        GetPrivateProfileStringW(L"Monitor", L"ToggleKey", L"F10", key, 64, file.c_str());
        g_cfg.toggleKeyText = utf8(key);
        g_cfg.toggleKey = parseHotKey(g_cfg.toggleKeyText);
    }
    {
        wchar_t where[64] = {};
        GetPrivateProfileStringW(L"Monitor", L"Position", L"TopLeft", where, 64, file.c_str());
        g_cfg.positionText = utf8(where);
        g_cfg.position = parseCorner(g_cfg.positionText);
        g_cfg.margin = std::clamp(static_cast<int>(GetPrivateProfileIntW(L"Monitor", L"Margin", 12, file.c_str())), 0, 400);
    }
    g_cfg.fontSize = std::clamp(static_cast<int>(GetPrivateProfileIntW(L"Monitor", L"FontSize", 14, file.c_str())), 10, 48);
    g_cfg.summaryMs = 1000LL * std::max(1, static_cast<int>(GetPrivateProfileIntW(L"Monitor", L"SummarySeconds", 5, file.c_str())));
    {
        const int beat = static_cast<int>(GetPrivateProfileIntW(L"Monitor", L"HeartbeatSeconds", 60, file.c_str()));
        g_cfg.heartbeatMs = beat <= 0 ? 0 : 1000LL * std::clamp(beat, 10, 3600);
    }
    g_cfg.memory = on(L"Memory", true);
    {
        wchar_t d[32] = {};
        GetPrivateProfileStringW(L"Monitor", L"DrawInGame", L"auto", d, 32, file.c_str());
        const std::string v = lowerAscii(utf8(d));
        g_cfg.drawInGame = (v == "0" || v == "off") ? 0 : (v == "1" || v == "on") ? 1 : -1;
    }
    g_cfg.keepLogs = std::clamp(static_cast<int>(GetPrivateProfileIntW(L"Monitor", L"KeepLogs", 5, file.c_str())), 0, 50);
    g_cfg.loadTimes = on(L"LoadTimes", true);
    g_cfg.report = on(L"Report", true);
    g_cfg.detail = on(L"Detail", true);
    g_cfg.compact = on(L"Compact", true);
}

// ---- the log before, and the load times ------------------------------------------------------------

std::string localStamp(const SYSTEMTIME& t)
{
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%04u-%02u-%02u %02u:%02u:%02u", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute,
                  t.wSecond);
    return buf;
}

// The log of the session before moves to the kept logs' folder under the time it was last written; the
// oldest kept beyond KeepLogs go. Before the new log is created.
void keepPreviousLog(const std::wstring& dir)
{
    if (g_cfg.keepLogs <= 0)
        return;
    const std::wstring log = dir + kStem + L".log";
    WIN32_FILE_ATTRIBUTE_DATA a{};
    if (!GetFileAttributesExW(log.c_str(), GetFileExInfoStandard, &a) || (!a.nFileSizeHigh && !a.nFileSizeLow))
        return;
    FILETIME local{};
    SYSTEMTIME t{};
    if (!FileTimeToLocalFileTime(&a.ftLastWriteTime, &local) || !FileTimeToSystemTime(&local, &t))
        return;
    const std::wstring folder = dir + wide(kKeptLogsFolder) + L"\\";
    CreateDirectoryW(folder.c_str(), nullptr);
    const std::wstring kept = folder + wide(keptLogName(t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond));
    if (!MoveFileExW(log.c_str(), kept.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_COPY_ALLOWED))
        return;
    std::vector<std::string> names;
    WIN32_FIND_DATAW fd{};
    const HANDLE find = FindFirstFileW((folder + L"*.log").c_str(), &fd);
    if (find != INVALID_HANDLE_VALUE) {
        do
            names.push_back(utf8(fd.cFileName));
        while (FindNextFileW(find, &fd));
        FindClose(find);
    }
    for (const auto& n : keptLogsToRemove(names, static_cast<size_t>(g_cfg.keepLogs)))
        DeleteFileW((folder + wide(n)).c_str());
}

std::string wide_to_utf8_name(const std::wstring& path)
{
    return fileName(utf8(path));
}

std::wstring loadTimesFile()
{
    return g_logDir.empty() ? std::wstring() : g_logDir + wide(kLoadTimesFile);
}

// At load: the last start-up and save load times, for the overlay; a file grown past 256 KB keeps its
// newest 1,000 lines.
// The mods behind the build's output plugins (written by the app with each export), shown in the overlay.
SourceNames g_names;

void readSourceNames()
{
    for (const std::wstring& dir : {g_myGames.empty() ? std::wstring() : g_myGames + L"F4SE\\", moduleDir()}) {
        if (dir.empty())
            continue;
        const HANDLE h = CreateFileW((dir + wide(kNamesFile)).c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                                     OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (h == INVALID_HANDLE_VALUE)
            continue;
        LARGE_INTEGER size{};
        std::string text;
        if (GetFileSizeEx(h, &size) && size.QuadPart > 0 && size.QuadPart < (4 << 20)) {
            text.resize(static_cast<size_t>(size.QuadPart));
            DWORD got = 0;
            if (!ReadFile(h, text.data(), static_cast<DWORD>(text.size()), &got, nullptr))
                got = 0;
            text.resize(got);
        }
        CloseHandle(h);
        g_names = parseSourceNames(text);
        if (!g_names.empty()) {
            log("Mods behind " + std::to_string(g_names.size()) + " output plugins read from " + utf8(dir) +
                kNamesFile + " (the overlay names them beside the file being read).");
            return;
        }
    }
}

void readLoadTimes()
{
    const std::wstring file = loadTimesFile();
    if (file.empty())
        return;
    const HANDLE h = CreateFileW(file.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
                                 FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE)
        return;
    LARGE_INTEGER size{};
    std::string text;
    if (GetFileSizeEx(h, &size) && size.QuadPart > 0 && size.QuadPart < (16 << 20)) {
        text.resize(static_cast<size_t>(size.QuadPart));
        DWORD got = 0;
        if (!ReadFile(h, text.data(), static_cast<DWORD>(text.size()), &got, nullptr))
            got = 0;
        text.resize(got);
    }
    CloseHandle(h);
    std::vector<std::string> lines;
    size_t start = 0;
    for (size_t i = 0; i <= text.size(); ++i)
        if (i == text.size() || text[i] == '\n') {
            if (i > start)
                lines.push_back(text.substr(start, i - start));
            start = i + 1;
        }
    for (const auto& l : lines) {
        LoadTime t;
        if (!parseLoadTime(l, t))
            continue;
        g_saveHistory.add(t);
        if (t.kind == "start-up")
            g_lastStartupMs = t.ms;
        else if (t.kind == "save")
            g_lastSaveMs = t.ms;
    }
    g_saveHistory.endOfFile();
    g_report.lastSession = g_saveHistory.lastSessionLine();
    if (text.size() > 256 * 1024 && lines.size() > 1000) {
        std::string keep;
        for (size_t i = lines.size() - 1000; i < lines.size(); ++i) {
            keep += lines[i];
            if (keep.back() != '\r')
                keep += '\r';
            keep += '\n';
        }
        const HANDLE w = CreateFileW(file.c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_ALWAYS,
                                     FILE_ATTRIBUTE_NORMAL, nullptr);
        if (w != INVALID_HANDLE_VALUE) {
            DWORD written = 0;
            WriteFile(w, keep.data(), static_cast<DWORD>(keep.size()), &written, nullptr);
            CloseHandle(w);
        }
    }
}

std::uint64_t peakCommitNow();

void writeLoadTime(const char* kind, long long ms, const std::string& detail, const std::string& order = {});

void recordLoadTime(const char* kind, long long ms, const std::string& detail, long long last,
                    const std::string& order = {})
{
    log(std::string("Load time: ") + kind + " " + duration(ms) +
            (std::string(kind) == "start-up" ? " (from the game starting to the main menu)" : "") +
            (detail.empty() ? std::string() : " (" + detail + ")") +
            (last > 0 ? "; last time " + duration(last) : std::string()),
        true);
    writeLoadTime(kind, ms, detail, order);
}

// One line in the load times file (LoadTimes=0: none).
void writeLoadTime(const char* kind, long long ms, const std::string& detail, const std::string& order)
{
    if (!g_cfg.loadTimes)
        return;
    const std::wstring file = loadTimesFile();
    if (file.empty())
        return;
    SYSTEMTIME now{};
    GetLocalTime(&now);
    LoadTime t;
    t.when = localStamp(now);
    t.kind = kind;
    t.ms = ms;
    t.detail = detail;
    t.peakCommit = peakCommitNow();
    t.version = kVersionText;
    t.order = order;
    const std::string line = loadTimeLine(t) + "\r\n";
    const HANDLE h = CreateFileW(file.c_str(), FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                                 OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE)
        return;
    DWORD written = 0;
    WriteFile(h, line.data(), static_cast<DWORD>(line.size()), &written, nullptr);
    CloseHandle(h);
}

// ---- the saves of the session, and the short report -------------------------------------------------

std::string clockNow()
{
    SYSTEMTIME t{};
    GetLocalTime(&t);
    char buf[16];
    std::snprintf(buf, sizeof(buf), "%02u:%02u:%02u", t.wHour, t.wMinute, t.wSecond);
    return buf;
}

// A save begins to load: how it comes in the session, and whether it never finished the last time. The load is
// noted in the load times file at once, so a load that never ends is known next time.
void saveStarts(const std::string& save)
{
    std::string order, note;
    {
        std::lock_guard<std::mutex> lock(g_reportLock);
        order = g_saveOrderText = g_saveOrder.start(save);
        note = g_saveHistory.noteAtStart(save);
        g_report.saves.push_back({clockNow(), shortSaveName(save), order, {}, now()});
        if (g_report.saves.size() > 12)
            g_report.saves.erase(g_report.saves.begin());
        g_report.notes.clear();
        if (!note.empty())
            g_report.notes.push_back(note);
        g_report.quiet = ReportQuiet{};
        g_report.saveNeeds.clear();
        g_report.modData.clear();
        if (g_cfg.detail)
            g_detailSave = save;
    }
    g_archiveReads.forgetLast();
    log("Save order: " + shortSaveName(save) + ", " + order);
    if (!note.empty())
        log("Save history: " + note, true);
    writeLoadTime("save started", 0, save, order);
    g_reportDue.store(true);
}

// It loaded, or the game refused it. Returns how it came in the session.
std::string saveEnds(const std::string& save, long long ms, bool loaded)
{
    std::string order, note;
    {
        std::lock_guard<std::mutex> lock(g_reportLock);
        order = g_saveOrderText;
        if (loaded)
            note = g_saveHistory.noteWhenLoaded(save, order);
        LoadTime t;
        t.kind = loaded ? "save" : "save failed";
        t.detail = save;
        g_saveHistory.add(t);
        g_saveOrder.finished(save, loaded);
        if (!g_report.saves.empty())
            g_report.saves.back().result = (loaded ? "loaded in " : "refused by the game after ") + duration(ms);
        if (!note.empty())
            g_report.notes.assign(1, note);
    }
    if (!note.empty())
        log("Save history: " + note, true);
    g_reportDue.store(true);
    return order;
}

// The last session's report is kept under another name: a player who starts the game again before looking for the
// report still finds the one about the load that went wrong.
void keepLastReport()
{
    if (!g_cfg.report || g_logDir.empty())
        return;
    MoveFileExW((g_logDir + wide(kReportFile)).c_str(), (g_logDir + wide(kLastReportFile)).c_str(),
                MOVEFILE_REPLACE_EXISTING);
}

void writeReport(const std::string& text)
{
    if (g_logDir.empty())
        return;
    std::string out;
    out.reserve(text.size() + text.size() / 16);
    for (const char c : text)
        out += c == '\n' ? std::string("\r\n") : std::string(1, c);
    const HANDLE h = CreateFileW((g_logDir + wide(kReportFile)).c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr,
                                 CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE)
        return;
    DWORD written = 0;
    WriteFile(h, out.data(), static_cast<DWORD>(out.size()), &written, nullptr);
    CloseHandle(h);
}

// ---- observed file activity -------------------------------------------------------------------------

void afterOpen(const std::wstring& name, HANDLE h, DWORD disposition, DWORD error, long long us)
{
    if (h == INVALID_HANDLE_VALUE) {
        g_failedOpens.fetch_add(1, std::memory_order_relaxed);
        // A file the game asked for under Data that is not there (the app checks whether any mod provides it).
        if (disposition == OPEN_EXISTING && (error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND)) {
            const std::string rel = dataRelative(utf8(name), g_dataDir);
            if (!rel.empty() && g_notFound.first(rel)) {
                if (!g_cfg.compact || (missingMatters(rel) && g_notFoundListed.fetch_add(1) < 300))
                    log("Not found: " + rel);
                else
                    g_notListed.add(extensionOf(rel));
            }
        }
        return;
    }
    std::string path = utf8(name);
    const FileKind kind = classify(path, g_dataDir);
    if (kind == FileKind::Other)
        return;
    if (kind == FileKind::Save) {
        // Only the save being loaded: the load menu opens them all, and saving writes one. Named without the
        // character's name.
        if (disposition != OPEN_EXISTING || !g_loadingSave.load())
            return;
        const size_t name0 = path.find_last_of("\\/") + 1;
        path = path.substr(0, name0) + shortSaveName(std::string_view(path).substr(name0, path.size() - name0 - 4));
    } else {
        g_access.opened(static_cast<std::uint64_t>(std::max(0LL, us)), path);
    }
    if (kind == FileKind::Loose) {
        g_looseOpens.fetch_add(1, std::memory_order_relaxed);
        if (!g_cfg.looseFiles && !isPrecombineOrPrevis(path, g_dataDir)) {
            // Named once, so the app can say which loose files override an archive's copy.
            const std::string rel = dataRelative(path, g_dataDir);
            if (!rel.empty() && g_looseNames.first(rel)) {
                if (g_cfg.compact)
                    g_looseFolders.add(topFolder(rel));
                write("Loose file: " + rel, false, LogAs::File);
            }
            return;
        }
    }
    LARGE_INTEGER size{};
    if (!GetFileSizeEx(h, &size))
        size.QuadPart = 0;
    TrackedFile* f = g_files.opened(reinterpret_cast<std::uintptr_t>(h), path, kind,
                                    static_cast<std::uint64_t>(size.QuadPart));
    const bool first = f->opens.load(std::memory_order_relaxed) == 1;
    const long long t = now();
    g_lastRead.store(nullptr);
    g_state.current(std::string("Opened ") + kindName(kind) + " " + f->name, t);
    if (kind == FileKind::Plugin)
        g_state.plugin(f->name);
    else if (kind == FileKind::Archive)
        g_state.archive(f->name);

    // Stages from the first file of a kind, before the game data is ready.
    if (!g_dataReady.load()) {
        if (kind == FileKind::Archive && !g_sawArchive.exchange(true))
            milestone("Opening archives (BA2)", "First archive opened: " + f->name);
        else if (kind == FileKind::Plugin && !g_sawPlugin.exchange(true))
            milestone("Opening plugin files", "First plugin file opened: " + f->name);
    }
    if (kind == FileKind::Save) {
        g_saveFileAt.store(t);
        g_saveFileBytes.store(f->bytes.load());
        log("Save file opened: " + f->name + " (" + megabytes(static_cast<std::uint64_t>(size.QuadPart)) + ")");
    } else if (first) {
        if (g_cfg.compact && kind == FileKind::Loose)
            g_looseFolders.add(topFolder(dataRelative(path, g_dataDir)));
        // The game's message box after a refused save tells the app what it asked.
        const bool stays = kind == FileKind::Loose && lowerAscii(f->name) == "messageboxmenu.swf";
        write(std::string("Opened ") + kindName(kind) + " " + path + " (" +
                  megabytes(static_cast<std::uint64_t>(size.QuadPart)) + ", thread " + std::to_string(GetCurrentThreadId()) + ")",
              false, stays ? LogAs::Keep : LogAs::File);
    }
}

HANDLE WINAPI onOpenW(LPCWSTR name, DWORD a, DWORD s, LPSECURITY_ATTRIBUTES sa, DWORD d, DWORD f, HANDLE t)
{
    LARGE_INTEGER started;
    QueryPerformanceCounter(&started);
    const HANDLE h = g_prevOpenW(name, a, s, sa, d, f, t);
    const DWORD err = GetLastError();
    try {
        if (name && !g_stop.load(std::memory_order_relaxed))
            afterOpen(name, h, d, err, elapsedUs(started));
    } catch (...) {
    }
    SetLastError(err);
    return h;
}

HANDLE WINAPI onOpenA(LPCSTR name, DWORD a, DWORD s, LPSECURITY_ATTRIBUTES sa, DWORD d, DWORD f, HANDLE t)
{
    LARGE_INTEGER started;
    QueryPerformanceCounter(&started);
    const HANDLE h = g_prevOpenA(name, a, s, sa, d, f, t);
    const DWORD err = GetLastError();
    const long long us = elapsedUs(started);
    try {
        if (name && !g_stop.load(std::memory_order_relaxed)) {
            const int n = MultiByteToWideChar(CP_ACP, 0, name, -1, nullptr, 0);
            if (n > 1) {
                std::wstring w(static_cast<size_t>(n - 1), L'\0');
                MultiByteToWideChar(CP_ACP, 0, name, -1, w.data(), n);
                afterOpen(w, h, d, err, us);
            }
        }
    } catch (...) {
    }
    SetLastError(err);
    return h;
}

BOOL WINAPI onRead(HANDLE h, LPVOID buffer, DWORD wanted, LPDWORD got, LPOVERLAPPED ov)
{
    LARGE_INTEGER started;
    QueryPerformanceCounter(&started);
    const BOOL r = g_prevRead(h, buffer, wanted, got, ov);
    const DWORD err = GetLastError();
    try {
        if (TrackedFile* f = g_files.find(reinterpret_cast<std::uintptr_t>(h))) {
            // Bytes actually read for a plain read; the amount asked for when the read is asynchronous.
            const std::uint64_t n = (!ov && got && r) ? *got : wanted;
            if (!ov && r) // a plain read: its time is the drive's (or the file cache's)
                g_access.read(f->drive, n, static_cast<std::uint64_t>(std::max(0LL, elapsedUs(started))));
            if (f->kind == FileKind::Archive) {
                std::uint64_t at = ~0ull;
                if (ov) {
                    at = (static_cast<std::uint64_t>(ov->OffsetHigh) << 32) | ov->Offset;
                } else if (r) {
                    LARGE_INTEGER zero{}, pos{};
                    if (SetFilePointerEx(h, zero, &pos, FILE_CURRENT) && static_cast<std::uint64_t>(pos.QuadPart) >= n)
                        at = static_cast<std::uint64_t>(pos.QuadPart) - n;
                }
                if (at != ~0ull) {
                    f->lastOffset.store(at, std::memory_order_relaxed);
                    if (g_cfg.detail && !f->streamed && g_loadingSave.load(std::memory_order_relaxed))
                        g_archiveReads.add(f, at, n);
                }
                g_lastArchive.store(f, std::memory_order_relaxed);
            }
            f->bytes.fetch_add(n, std::memory_order_relaxed);
            f->reads.fetch_add(1, std::memory_order_relaxed);
            // Streamed sound (the main menu's music) plays on while the engine is silent: counted, but
            // not activity, and not what the overlay names as being read.
            if (f->streamed) {
                SetLastError(err);
                return r;
            }
            const long long t = now();
            g_lastReadAt.store(t, std::memory_order_relaxed);
#if FO4MX_LOADMON_MEMORY
            if (f->kind == FileKind::Plugin || f->kind == FileKind::Archive) {
                g_lastBulk.store(f, std::memory_order_relaxed);
                g_lastBulkAt.store(t, std::memory_order_relaxed);
            }
#endif
            if (g_lastRead.exchange(f) != f) {
                g_state.current(readingText(*f), t);
                g_lastRefresh.store(t, std::memory_order_relaxed);
                if (f->kind == FileKind::Plugin)
                    g_state.plugin(f->name);
                else if (f->kind == FileKind::Archive)
                    g_state.archive(f->name);
            } else if (t - g_lastRefresh.load(std::memory_order_relaxed) >= 500) {
                g_lastRefresh.store(t, std::memory_order_relaxed);
                g_state.refresh(readingText(*f), t);
            }
        }
    } catch (...) {
    }
    SetLastError(err);
    return r;
}

BOOL WINAPI onClose(HANDLE h)
{
    try {
        const TrackedFile* f = g_files.closed(reinterpret_cast<std::uintptr_t>(h));
        if (f && f->kind == FileKind::Save)
            log("Save file closed: " + f->name + ", " + megabytes(f->bytes.load() - g_saveFileBytes.load()) + " of it read in " +
                duration(now() - g_saveFileAt.load()));
    } catch (...) {
    }
    return g_prevClose(h); // its own error code stands
}

void** importSlot(const char* dll, const char* function)
{
    auto* base = reinterpret_cast<std::uint8_t*>(GetModuleHandleW(nullptr));
    auto* dos = reinterpret_cast<IMAGE_DOS_HEADER*>(base);
    if (dos->e_magic != IMAGE_DOS_SIGNATURE)
        return nullptr;
    auto* nt = reinterpret_cast<IMAGE_NT_HEADERS*>(base + dos->e_lfanew);
    const auto& dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (!dir.VirtualAddress)
        return nullptr;
    for (auto* imp = reinterpret_cast<IMAGE_IMPORT_DESCRIPTOR*>(base + dir.VirtualAddress); imp->Name; ++imp) {
        if (_stricmp(reinterpret_cast<const char*>(base + imp->Name), dll) != 0)
            continue;
        auto* names = reinterpret_cast<IMAGE_THUNK_DATA*>(base + (imp->OriginalFirstThunk ? imp->OriginalFirstThunk : imp->FirstThunk));
        auto* slots = reinterpret_cast<IMAGE_THUNK_DATA*>(base + imp->FirstThunk);
        for (; names->u1.AddressOfData; ++names, ++slots) {
            if (IMAGE_SNAP_BY_ORDINAL(names->u1.Ordinal))
                continue;
            auto* byName = reinterpret_cast<IMAGE_IMPORT_BY_NAME*>(base + names->u1.AddressOfData);
            if (std::strcmp(reinterpret_cast<const char*>(byName->Name), function) == 0)
                return reinterpret_cast<void**>(&slots->u1.Function);
        }
    }
    return nullptr;
}

template <class F>
bool wrapImport(const char* function, F wrapper, F& previous, const char* dll = "kernel32.dll")
{
    void** slot = importSlot(dll, function);
    if (!slot)
        return false;
    DWORD old = 0;
    if (!VirtualProtect(slot, sizeof(void*), PAGE_READWRITE, &old))
        return false;
    previous = reinterpret_cast<F>(*slot);
    *slot = reinterpret_cast<void*>(wrapper);
    VirtualProtect(slot, sizeof(void*), old, &old);
    g_wrapped.push_back({slot, reinterpret_cast<void*>(wrapper), reinterpret_cast<void*>(previous)});
    return true;
}

// ---- F4SE events ------------------------------------------------------------------------------------

std::string counts()
{
    const auto t = g_files.totals();
    const auto k = [](FileKind f) { return static_cast<size_t>(f); };
    std::string s = std::to_string(t.files[k(FileKind::Archive)]) + " archives and " +
                    std::to_string(t.files[k(FileKind::Plugin)]) + " plugin files opened";
    if (g_cfg.trackReads)
        s += "; reads seen: plugins " + std::to_string(t.reads[k(FileKind::Plugin)]) + " (" +
             megabytes(t.bytes[k(FileKind::Plugin)]) + "), archives " + std::to_string(t.reads[k(FileKind::Archive)]) +
             " (" + megabytes(t.bytes[k(FileKind::Archive)]) + ")";
    return s;
}

// Archives and plugins were opened, and not one read of them was seen: another mod reads in the game's place. Told
// once, with the DLL that now stands where the game's ReadFile was, when it is there.
void noteHiddenReads()
{
    static std::atomic<bool> told{false};
    const auto t = g_files.totals();
    const auto a = static_cast<size_t>(FileKind::Archive), p = static_cast<size_t>(FileKind::Plugin);
    if (!g_cfg.trackReads || !t.files[a] || !t.files[p] || t.reads[a] || t.reads[p] || told.exchange(true))
        return;
    std::string by;
    for (const auto& w : g_wrapped)
        if (w.ours == reinterpret_cast<void*>(&onRead) && *w.slot != w.ours) {
            HMODULE m = nullptr;
            wchar_t path[MAX_PATH];
            if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                                   reinterpret_cast<LPCWSTR>(*w.slot), &m) && m)
                by = fileName(utf8(std::wstring(path, GetModuleFileNameW(m, path, MAX_PATH))));
        }
    const std::string text = hiddenReadsText(by);
    log("File reads: " + text, true);
    std::lock_guard<std::mutex> lock(g_reportLock);
    g_report.hiddenReads = text;
}

// File opens and reading speed so far, and how many files were not found or loose (at game data ready, the
// main menu and each loaded save).
void logAccess()
{
    std::vector<std::string> lines;
    accessLines(g_access, lines);
    for (const auto& l : lines)
        log(l);
    log("Files named so far: " + std::to_string(g_notFound.distinct()) + " not found under Data" +
        (g_notFound.full() ? " (only the first 5000 are listed)" : "") + ", " + std::to_string(g_looseNames.distinct()) +
        " loose files" + (g_looseNames.full() ? " (only the first 5000 are listed)" : ""));
    if (g_cfg.compact) {
        if (const auto s = g_looseFolders.changes(15); !s.empty())
            log("Loose files by folder: " + s);
        if (const auto s = g_notListed.changes(8); !s.empty())
            log("Not found and not listed: " + s);
    }
}

// A new game's world has loaded: from here on the session is play (heartbeat, loading during play), not
// loading. Once per New Game, from whichever sees it first.
void newGameSettled(const char* why)
{
    if (g_newGameAt.exchange(-1) < 0)
        return;
    g_loading.store(false);
    g_inPlay.store(true);
    logAccess();
    milestone("In a new game", std::string("taken as loaded: ") + why + " (F4SE sends no message for this)");
}

void onMessage(Msg::Message* msg)
{
    try {
        if (!msg)
            return;
        const std::string thread = " (thread " + std::to_string(GetCurrentThreadId()) + ")";
        switch (msg->type) {
        case Msg::kPostLoad:
            milestone("F4SE plugins loaded", "F4SE message PostLoad" + thread);
            break;
        case Msg::kPostPostLoad:
            g_pluginsLoaded.store(true);
            g_state.completed("F4SE message PostPostLoad", now());
            log("F4SE message PostPostLoad" + thread);
            break;
        case Msg::kGameDataReady:
            g_dataThread = GetCurrentThreadId();
            if (msg->data) {
                g_dataReady.store(true);
                milestone("Game data ready", "F4SE message GameDataReady: the game has loaded its plugins" + thread);
                log("At game data ready: " + counts() + "; loose files opened: " + std::to_string(g_looseOpens.load()) +
                        "; opens that failed (file not found and the like): " + std::to_string(g_failedOpens.load()),
                    true);
                logAccess();
                noteHiddenReads();
#if FO4MX_LOADMON_MEMORY
                memoryReport();
#endif
            } else {
                milestone("Loading game data", "F4SE message GameDataReady (sent before the plugins load)" + thread);
            }
            break;
        case Msg::kInputLoaded:
            milestone("Main menu initialising", "F4SE message InputLoaded: input loaded, main menu next" + thread);
            break;
        case Msg::kGameLoaded:
            g_newGameAt.store(-1);
            g_loadThread.store(0);
            g_loading.store(false);
            milestone("Main menu reached", "F4SE message GameLoaded" + thread);
            log("At main menu: " + counts(), true);
            logAccess();
            if (!g_startupTimed.exchange(true)) {
                const long long ms = g_processAgeMs + now();
                recordLoadTime("start-up", ms, {}, g_lastStartupMs);
                std::lock_guard<std::mutex> lock(g_reportLock);
                g_report.startup = duration(ms) + " to the main menu";
            }
            g_reportDue.store(true);
#if FO4MX_LOADMON_MEMORY
            memoryReport();
#endif
            break;
        case Msg::kNewGame:
            g_loadThread.store(0);
            g_loading.store(true);
            g_inPlay.store(false);
            g_loadingSave.store(false);
            milestone("New game: the engine is loading the world",
                      "F4SE message NewGame (F4SE sends no message when the world has loaded)" + thread);
            g_newGameAt.store(now());
            {
                std::lock_guard<std::mutex> lock(g_reportLock);
                g_saveOrder.newGame();
                g_report.quiet = ReportQuiet{};
            }
            g_reportDue.store(true);
            break;
        case Msg::kPreLoadGame: {
            g_newGameAt.store(-1);
            g_loadThread.store(GetCurrentThreadId()); // F4SE sends this from the game's load function
            g_loading.store(true);
            g_inPlay.store(false);
            std::string save;
            if (msg->data && msg->dataLen)
                save.assign(static_cast<const char*>(msg->data),
                            strnlen(static_cast<const char*>(msg->data), msg->dataLen));
            milestone("Loading a save", "F4SE message PreLoadGame: " + fileName(save) + thread);
            {
                std::lock_guard<std::mutex> lock(g_verdictLock);
                g_saveName = fileName(save);
            }
            g_saveStart.store(now());
            saveStarts(fileName(save));
            g_loadingSave.store(true);
            break;
        }
        case Msg::kPostLoadGame:
            g_loadThread.store(0);
            g_loading.store(false);
            if (g_loadingSave.exchange(false)) {
                std::string name;
                {
                    std::lock_guard<std::mutex> lock(g_verdictLock);
                    name = g_saveName;
                }
                const long long ms = now() - g_saveStart.load();
                const std::string order = saveEnds(name, ms, msg->data != nullptr);
                recordLoadTime(msg->data ? "save" : "save failed", ms, name, g_lastSaveMs, order);
                if (msg->data)
                    g_lastSaveMs = ms;
            }
            g_inPlay.store(msg->data != nullptr);
            if (!msg->data)
                keepLastFiles();
            logAccess();
            milestone(msg->data ? "Save loaded" : "Save load failed",
                      std::string("F4SE message PostLoadGame: ") + (msg->data ? "loaded" : "the game reports failure") +
                          thread);
#if FO4MX_LOADMON_MEMORY
            memoryReport();
#endif
            break;
        case Msg::kPreSaveGame:
            log("F4SE message PreSaveGame" + thread);
            newGameSettled("the game is saving"); // a new game that saves is being played
            break;
        case Msg::kPostSaveGame:
            log("F4SE message PostSaveGame" + thread);
            break;
        default:
            break;
        }
    } catch (...) {
    }
}

bool onPapyrus(void*)
{
    try {
        milestone("Papyrus virtual machine created",
                  "F4SE Papyrus callback: native functions are being registered (thread " +
                      std::to_string(GetCurrentThreadId()) + ")");
    } catch (...) {
    }
    return true;
}

bool onMenu(void*, void*)
{
    try {
        const unsigned n = g_menus.fetch_add(1) + 1;
        const std::string what = "Menu movie #" + std::to_string(n) + " created (F4SE Scaleform callback)";
        g_state.completed(what, now());
        if (n == 1)
            log("First menu movie created: the game's interface is running", true);
        else if (g_cfg.compact)
            ; // the count is in the summary
        else if (n <= 50)
            log(what);
        else if (n == 51)
            log("More menu movies are created; the count is in the summary at exit");
    } catch (...) {
    }
    return true;
}

// ---- thread samples during a silence ----------------------------------------------------------------
// When nothing has been observed for a while, which threads use CPU, and where the main thread (and the
// busiest others) are in the code, as module+offset like a crash log: spinning inside Fallout4.exe,
// waiting in Windows, or inside a mod's DLL. A thread is suspended only for the moment its registers are
// read (nothing is allocated and no lock is taken while it is suspended); its stack is walked after it
// runs again, guarded against bad memory. This reads; it changes nothing.

std::string where(DWORD64 address)
{
    HMODULE m = nullptr;
    char buf[320];
    if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           reinterpret_cast<LPCWSTR>(address), &m) &&
        m) {
        wchar_t path[MAX_PATH];
        const DWORD n = GetModuleFileNameW(m, path, MAX_PATH);
        std::snprintf(buf, sizeof(buf), "%s+0x%llX", fileName(utf8(std::wstring(path, n))).c_str(),
                      static_cast<unsigned long long>(address - reinterpret_cast<DWORD64>(m)));
    } else {
        std::snprintf(buf, sizeof(buf), "0x%llX (no module)", static_cast<unsigned long long>(address));
    }
    return buf;
}

bool capture(DWORD tid, CONTEXT& ctx)
{
    HANDLE h = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_QUERY_INFORMATION, FALSE, tid);
    if (!h)
        return false;
    bool ok = false;
    if (SuspendThread(h) != static_cast<DWORD>(-1)) {
        ctx.ContextFlags = CONTEXT_FULL;
        ok = GetThreadContext(h, &ctx) != 0;
        ResumeThread(h);
    }
    CloseHandle(h);
    return ok;
}

#ifdef _MSC_VER
// Return addresses from a captured context, outermost last. Only reads the stack above the captured
// stack pointer (never the guard page below it) and stops at anything implausible.
int walkStack(CONTEXT* ctx, DWORD64* frames, int max)
{
    int n = 0;
    const DWORD64 low = ctx->Rsp, high = ctx->Rsp + 8 * 1024 * 1024;
    __try {
        while (n < max && ctx->Rip) {
            frames[n++] = ctx->Rip;
            DWORD64 image = 0;
            PRUNTIME_FUNCTION fn = RtlLookupFunctionEntry(ctx->Rip, &image, nullptr);
            const DWORD64 sp = ctx->Rsp;
            if (!fn) {
                if (sp < low || sp + 8 > high)
                    break;
                ctx->Rip = *reinterpret_cast<DWORD64*>(sp);
                ctx->Rsp = sp + 8;
            } else {
                PVOID handler = nullptr;
                DWORD64 establisher = 0;
                RtlVirtualUnwind(UNW_FLAG_NHANDLER, image, ctx->Rip, fn, ctx, &handler, &establisher, nullptr);
            }
            if (ctx->Rsp <= sp || ctx->Rsp < low || ctx->Rsp >= high)
                break;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
    return n;
}
#endif

std::string stackTextOnce(DWORD tid)
{
    alignas(16) CONTEXT ctx{};
    if (!capture(tid, ctx))
        return "could not be read";
#ifdef _MSC_VER
    DWORD64 frames[kStackFrames];
    const int n = walkStack(&ctx, frames, kStackFrames);
    std::string s;
    for (int i = 0; i < n; ++i)
        s += (i ? " <- " : "") + where(frames[i]);
    return s.empty() ? where(ctx.Rip) : s;
#else
    return where(ctx.Rip);
#endif
}

// Read again when it ended early (six tries, 7 ms apart: a little off any even rhythm of the thread).
std::string stackText(DWORD tid)
{
    return readStackWithRetries([tid] { return stackTextOnce(tid); }, [] { Sleep(7); }, 6);
}

// CPU time (100 ns units) of every thread of the game.
std::unordered_map<DWORD, unsigned long long> threadTimes()
{
    std::unordered_map<DWORD, unsigned long long> out;
    const DWORD pid = GetCurrentProcessId();
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
    if (snap == INVALID_HANDLE_VALUE)
        return out;
    THREADENTRY32 te{};
    te.dwSize = sizeof(te);
    for (BOOL more = Thread32First(snap, &te); more; more = Thread32Next(snap, &te)) {
        if (te.th32OwnerProcessID != pid)
            continue;
        if (HANDLE h = OpenThread(THREAD_QUERY_LIMITED_INFORMATION, FALSE, te.th32ThreadID)) {
            FILETIME c, e, k, u;
            if (GetThreadTimes(h, &c, &e, &k, &u))
                out[te.th32ThreadID] =
                    ((static_cast<unsigned long long>(k.dwHighDateTime) << 32) | k.dwLowDateTime) +
                    ((static_cast<unsigned long long>(u.dwHighDateTime) << 32) | u.dwLowDateTime);
            CloseHandle(h);
        }
    }
    CloseHandle(snap);
    return out;
}

// `episode` tells one silence or hang from the next (the time it began).
void sampleThreads(long long episode)
{
    struct Usage {
        DWORD tid;
        unsigned long long delta;
    };
    const auto before = threadTimes();
    const long long t0 = now();
    Sleep(1000);
    const auto after = threadTimes();
    const long long span = std::max(1LL, now() - t0);
    std::vector<Usage> usage;
    for (const auto& [tid, total] : after) {
        const auto it = before.find(tid);
        usage.push_back({tid, it == before.end() ? 0 : total - std::min(total, it->second)});
    }
    std::sort(usage.begin(), usage.end(), [](const Usage& a, const Usage& b) { return a.delta > b.delta; });
    const DWORD loadThread = g_loadThread.load();
    const auto label = [loadThread](DWORD tid) {
        std::string s = "thread " + std::to_string(tid);
        if (tid == g_mainThread)
            s += tid == loadThread ? " (main, loading the save)" : " (main)";
        else if (tid == loadThread)
            s += " (loading the save)";
        else if (tid == g_dataThread)
            s += " (data loader)";
        return s;
    };
    const auto percent = [span](unsigned long long delta) {
        // 100 ns units over span ms: percent of one core.
        return static_cast<long long>(delta / 100ULL / static_cast<unsigned long long>(span));
    };
    {
        std::string line = "Threads using CPU, measured over " + duration(span) + " (" + std::to_string(usage.size()) +
                           " threads; 100% = one core):";
        int shown = 0;
        for (const auto& u : usage) {
            if (shown == 6 || percent(u.delta) < 1)
                break;
            line += (shown++ ? ", " : " ") + label(u.tid) + " " + std::to_string(percent(u.delta)) + "%";
        }
        if (!shown)
            line += " none (every thread is waiting)";
        const auto main = std::find_if(usage.begin(), usage.end(), [](const Usage& u) { return u.tid == g_mainThread; });
        if (main != usage.end())
            line += "; main thread " + std::to_string(percent(main->delta)) + "%";
        log(line);
    }
    // Where the main thread, the thread loading the save and the busiest others are (three in all).
    std::vector<DWORD> look{g_mainThread};
    if (loadThread && loadThread != g_mainThread)
        look.push_back(loadThread);
    for (const auto& u : usage)
        if (look.size() < 3 && u.tid != g_mainThread && u.tid != loadThread && u.tid != g_watchThread &&
            u.tid != GetCurrentThreadId() && percent(u.delta) >= 5)
            look.push_back(u.tid);
    // The game's threads (not the monitor's own) for the plain reading.
    std::vector<ThreadUse> threads;
    for (const auto& u : usage)
        if (u.tid != g_watchThread && u.tid != GetCurrentThreadId())
            threads.push_back({u.tid, static_cast<int>(percent(u.delta)), u.tid == g_mainThread, u.tid == loadThread, {}});
    for (const DWORD tid : look)
        if (tid && tid != GetCurrentThreadId()) {
            const std::string stack = stackText(tid);
            for (auto& x : threads)
                if (x.tid == tid)
                    x.stack = stack;
            log("  " + label(tid) + " is at: " + stack);
        }
    ThreadReading reading = judgeThreads(threads);
    g_sameDll.add(reading, episode, now());
    const std::string verdict = silenceVerdict(reading);
    log("Reading: " + verdict + " (a guess from where the threads are, not a confirmed cause)");
    {
        std::lock_guard<std::mutex> lock(g_verdictLock);
        g_verdict = verdict;
    }
    {
        std::lock_guard<std::mutex> lock(g_reportLock);
        g_report.quiet.look(reading);
    }
    g_verdictAt.store(now());
    FlushFileBuffers(g_log);
}

#if FO4MX_LOADMON_MEMORY
#include "MemoryMonitor.inl"
#endif

// The game's peak committed memory so far (0 when memory is not read), for the load times file.
std::uint64_t peakCommitNow()
{
#if FO4MX_LOADMON_MEMORY
    MemorySample m;
    if (g_cfg.memory && g_mem.last(m))
        return m.peakCommit;
#endif
    return 0;
}

// ---- the F4SE mods in use, and writing the report ---------------------------------------------------

// A loaded DLL's version: from its version resource (already in memory: no file is opened), else the one it gives
// F4SE.
std::string moduleVersion(HMODULE m)
{
    std::string v;
    if (const HRSRC r = FindResourceW(m, MAKEINTRESOURCEW(1), MAKEINTRESOURCEW(16))) // VS_VERSION_INFO, RT_VERSION
        if (const HGLOBAL g = LoadResource(m, r))
            if (const void* data = LockResource(g))
                v = fixedFileVersion({static_cast<const char*>(data), SizeofResource(m, r)});
    if (v.empty())
        if (const auto* data = reinterpret_cast<const f4se_abi::F4SEPluginVersionData*>(
                reinterpret_cast<const void*>(GetProcAddress(m, "F4SEPlugin_Version"))))
            v = packedPluginVersion(data->pluginVersion);
    return v;
}

// Once, after F4SE has loaded every plugin, from the watchdog thread.
void listF4seMods()
{
    HANDLE snap = INVALID_HANDLE_VALUE;
    for (int tries = 0; tries < 5 && snap == INVALID_HANDLE_VALUE; ++tries) {
        snap = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE, GetCurrentProcessId());
        if (snap == INVALID_HANDLE_VALUE && GetLastError() != ERROR_BAD_LENGTH) // a DLL was loading: try again
            break;
    }
    if (snap == INVALID_HANDLE_VALUE) {
        log("F4SE mods loaded: could not be listed");
        return;
    }
    std::vector<F4seMod> mods;
    MODULEENTRY32W me{};
    me.dwSize = sizeof(me);
    for (BOOL more = Module32FirstW(snap, &me); more; more = Module32NextW(snap, &me)) {
        HMODULE m = nullptr; // held while it is looked at, in case it is unloaded meanwhile
        if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS, reinterpret_cast<LPCWSTR>(me.modBaseAddr), &m) || !m)
            continue;
        std::vector<wchar_t> path(2048);
        const DWORD n = GetModuleFileNameW(m, path.data(), static_cast<DWORD>(path.size()));
        const std::string name = utf8(std::wstring(path.data(), n));
        if (f4sePluginPath(name))
            mods.push_back({fileName(name), moduleVersion(m)});
        FreeLibrary(m);
    }
    CloseHandle(snap);
    std::sort(mods.begin(), mods.end(),
              [](const F4seMod& a, const F4seMod& b) { return lowerAscii(a.dll) < lowerAscii(b.dll); });
    log("F4SE mods loaded: " + std::to_string(mods.size()) + " (the DLLs from F4SE\\Plugins, with their versions)");
    for (const auto& m : mods)
        log(f4seModLine(m));
    std::lock_guard<std::mutex> lock(g_reportLock);
    g_report.mods = std::move(mods);
    g_report.modsKnown = true;
}

// ---- Detail=1: what the save and the plugins need --------------------------------------------------

// Bytes of a file, read by this DLL itself (the game's own reads are observed, not these).
std::string fileBytes(HANDLE h, std::uint64_t at, size_t size)
{
    LARGE_INTEGER pos{};
    pos.QuadPart = static_cast<LONGLONG>(at);
    std::string out;
    if (!SetFilePointerEx(h, pos, nullptr, FILE_BEGIN))
        return out;
    out.resize(size);
    DWORD got = 0;
    if (!ReadFile(h, out.data(), static_cast<DWORD>(size), &got, nullptr))
        got = 0;
    out.resize(got);
    return out;
}

struct OpenFile {
    HANDLE h;
    explicit OpenFile(const std::wstring& path)
        : h(CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                        OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr))
    {
    }
    ~OpenFile()
    {
        if (h != INVALID_HANDLE_VALUE)
            CloseHandle(h);
    }
    OpenFile(const OpenFile&) = delete;
    OpenFile& operator=(const OpenFile&) = delete;
    explicit operator bool() const { return h != INVALID_HANDLE_VALUE; }
};

// Plugin names are written in UTF-8 or in the system's own code page.
std::string anyTextUtf8(const std::string& s)
{
    if (s.empty() || MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s.data(), static_cast<int>(s.size()), nullptr, 0) > 0)
        return s;
    const int n = MultiByteToWideChar(CP_ACP, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    std::wstring w(static_cast<size_t>(n > 0 ? n : 0), L'\0');
    if (n > 0)
        MultiByteToWideChar(CP_ACP, 0, s.data(), static_cast<int>(s.size()), w.data(), n);
    return utf8(w);
}

bool inData(const std::string& name)
{
    return GetFileAttributesW((g_dataDirW + wide(name)).c_str()) != INVALID_FILE_ATTRIBUTES;
}

ActivePlugins g_active; // the detail thread's

// The masters of every plugin that is switched on, before the game reads them: a missing one can stop the game
// before the main menu.
void checkPluginNeeds()
{
    const auto text = [](const std::wstring& path) {
        const OpenFile f(path);
        return f ? anyTextUtf8(fileBytes(f.h, 0, size_t{4} << 20)) : std::string();
    };
    std::wstring game = g_dataDirW;
    while (!game.empty() && (game.back() == L'\\' || game.back() == L'/'))
        game.pop_back();
    game = game.substr(0, game.find_last_of(L"\\/") + 1);
    g_active = activePlugins(text(knownFolder(FOLDERID_LocalAppData) + L"Fallout4\\Plugins.txt"), text(game + L"Fallout4.ccc"));
    if (!g_active.known) {
        log("Detail: Plugins.txt could not be read or switches no plugin on, so only plugins missing from Data are told");
        return;
    }
    if (g_cfg.compact) // a full log lists the files themselves
        for (const auto& l : nameLines("Plugins switched on", g_active.names))
            log(l);
    size_t checked = 0, problems = 0;
    std::vector<std::string> needs;
    const auto problem = [&](const std::string& line) {
        if (++problems <= 200)
            log(line);
    };
    for (const auto& name : g_active.names) {
        if (g_stop.load())
            return;
        const OpenFile f(g_dataDirW + wide(name));
        if (!f) {
            if (!inData(name)) {
                problem("Plugin needs: " + name + " is switched on, but not in Data");
                needs.push_back(name + " is switched on, but not in Data");
            }
            continue;
        }
        std::vector<std::string> masters;
        std::uint64_t more = 0;
        if (!pluginMasters(fileBytes(f.h, 0, 4096), masters, more))
            continue;
        if (more)
            pluginMasters(fileBytes(f.h, 0, static_cast<size_t>(std::min<std::uint64_t>(more, 8u << 20))), masters, more);
        for (auto& m : masters)
            m = anyTextUtf8(m);
        ++checked;
        if (const auto missing = notLoaded(masters, g_active, inData); !missing.empty()) {
            const auto line = pluginNeedsLine(name, missing);
            problem(line);
            needs.push_back(line.substr(std::string_view("Plugin needs: ").size()));
        }
    }
    log("Detail: checked what " + std::to_string(checked) + " plugins need: " +
            (problems ? std::to_string(problems) + (problems == 1 ? " problem" : " problems") + (problems > 200 ? " (the first 200 are listed)" : "")
                      : std::string("everything is loaded")),
        true);
    std::lock_guard<std::mutex> lock(g_reportLock);
    g_report.pluginNeeds = std::move(needs);
    g_reportDue.store(true);
}

// The folder the game keeps its saves in (sLocalSavePath: Mod Organizer 2 changes it for a profile's own saves).
std::wstring savesFolder()
{
    wchar_t folder[MAX_PATH] = {};
    for (const wchar_t* ini : {L"Fallout4Custom.ini", L"Fallout4.ini"}) {
        GetPrivateProfileStringW(L"General", L"sLocalSavePath", L"", folder, MAX_PATH, (g_myGames + ini).c_str());
        if (folder[0])
            break;
    }
    std::wstring f = folder[0] ? folder : L"Saves";
    if (f.back() != L'\\' && f.back() != L'/')
        f += L'\\';
    return g_myGames + f;
}

// What the F4SE mods stored beside it, before F4SE hands it to them.
void checkModData(const std::string& save)
{
    std::string stem = save;
    if (stem.size() > 4 && lowerAscii(stem).substr(stem.size() - 4) == ".fos")
        stem.resize(stem.size() - 4);
    const std::string name = shortSaveName(stem);
    const OpenFile f(savesFolder() + wide(stem) + L".f4se");
    if (!f) {
        log("Detail: no F4SE mod stored anything beside " + name + " (there is no .f4se file)");
        return;
    }
    LARGE_INTEGER size{};
    CoSave c;
    if (!GetFileSizeEx(f.h, &size) ||
        !readCoSave([&](std::uint64_t at, size_t n) { return fileBytes(f.h, at, n); }, static_cast<std::uint64_t>(size.QuadPart), c)) {
        log("Detail: what the F4SE mods stored beside " + name + " could not be read (" +
            megabytes(static_cast<std::uint64_t>(size.QuadPart)) + ")");
        return;
    }
    const auto line = coSaveLine(name, c);
    log(line, true);
    std::lock_guard<std::mutex> lock(g_reportLock);
    g_report.modData = line.substr(std::string_view("Mod data in the save: ").size());
    g_reportDue.store(true);
}

void checkSaveNeeds(const std::string& save)
{
    std::wstring file = wide(save);
    if (lowerAscii(save).rfind(".fos") != save.size() - std::min<size_t>(save.size(), 4))
        file += L".fos";
    const std::string name = shortSaveName(save);
    std::vector<std::string> plugins;
    const OpenFile f(savesFolder() + file);
    if (!f || !savePlugins([&](std::uint64_t at, size_t n) { return fileBytes(f.h, at, n); }, plugins)) {
        log("Detail: the plugin list of " + name + " could not be read");
        return;
    }
    for (auto& p : plugins)
        p = anyTextUtf8(p);
    const auto missing = notLoaded(plugins, g_active, inData);
    const auto line = saveNeedsLine(name, plugins.size(), missing);
    log(line, true);
    if (missing.empty())
        return;
    std::lock_guard<std::mutex> lock(g_reportLock);
    g_report.saveNeeds = line.substr(std::string_view("Save needs: ").size());
    g_reportDue.store(true);
}

// Runs only with Detail=1, below the game's own threads.
DWORD WINAPI detailThread(void*)
{
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
    bool pluginsChecked = false;
    while (!g_stop.load()) {
        Sleep(400);
        try {
            if (!pluginsChecked) {
                if (!g_pluginsLoaded.load())
                    continue;
                pluginsChecked = true;
                checkPluginNeeds();
            }
            std::string save;
            {
                std::lock_guard<std::mutex> lock(g_reportLock);
                save.swap(g_detailSave);
            }
            if (!save.empty()) {
                checkModData(save);
                checkSaveNeeds(save);
            }
            if (!g_cfg.compact) // else only the last ones, with a note (keepLastFiles)
                for (const auto& l : g_archiveReads.lines())
                    log(l);
        } catch (...) {
        }
    }
    return 0;
}

// The report as of now, when something in it changed.
void reportTick(long long t, const Snapshot& s)
{
    if (!g_cfg.report || !g_reportDue.exchange(false))
        return;
    std::string text;
    {
        std::lock_guard<std::mutex> lock(g_reportLock);
        g_report.now = t;
        g_report.stage = s.stage;
        const auto totals = g_files.totals();
        const auto archives = totals.files[static_cast<size_t>(FileKind::Archive)];
        const auto plugins = totals.files[static_cast<size_t>(FileKind::Plugin)];
        g_report.opened = archives || plugins ? std::to_string(plugins) + " plugins and " + std::to_string(archives) +
                                                    " archives opened"
                                              : std::string();
#if FO4MX_LOADMON_MEMORY
        g_report.memory = memoryOverlayText();
#endif
        text = reportText(g_report);
    }
    writeReport(text);
}

// ---- watchdog: quiet notes, read summaries and the heartbeat ----------------------------------------

HWND heartbeatWindow(); // the game's main window (with the overlay)

// After a load (not while loading, where the quiet notes cover it): whether the game window answers
// Windows, a note when it stops for long enough and when it answers again, and the heartbeat.
struct Heartbeat {
    long long nextBeat = -1;  // -1: not running (loading, or off)
    long long beatKept = -600000;
    long long hungSince = -1; // when the window was first seen hung (Windows marks it after 5 s)
    bool hungNoted = false;
    long long nextHungSample = 0;
    HWND window = nullptr;
    long long lookedAt = -100000;

    // The freeze in the short report.
    static void report(const Snapshot& s, long long ms, bool ended)
    {
        std::lock_guard<std::mutex> lock(g_reportLock);
        auto& q = g_report.quiet;
        if (!q.window || q.ended)
            q = ReportQuiet{};
        q.window = true;
        q.ms = ms;
        q.ended = ended;
        q.stage = s.stage;
        q.lastSeen = s.current.empty() ? std::string("(nothing yet)") : s.current;
        g_reportDue.store(true);
    }

    void tick(long long t, const Snapshot& s)
    {
        if (g_loading.load() || !g_dataReady.load()) {
            nextBeat = -1;
            hungSince = -1;
            hungNoted = false;
            return;
        }
        if (window && !IsWindow(window))
            window = nullptr;
        if (!window && t - lookedAt >= 10000) {
            lookedAt = t;
            window = heartbeatWindow();
        }
        const bool hung = window && IsHungAppWindow(window);
        if (hung && hungSince < 0)
            hungSince = t - 5000;
        const long long hungMs = hungSince >= 0 ? t - hungSince : 0;
        if (!hung && hungSince >= 0) {
            if (hungNoted) {
                log(respondingAgainLine(hungMs), true);
                report(s, hungMs, true);
            }
            hungSince = -1;
            hungNoted = false;
        }
        if (hung && hungMs >= 10000 && !hungNoted) {
            hungNoted = true;
            keepLastFiles();
            log(notRespondingLine(s, t, hungMs), true);
            report(s, hungMs, false);
            if (g_cfg.threads)
                sampleThreads(hungSince);
            nextHungSample = t + 30000;
        } else if (hungNoted && t >= nextHungSample) {
            // Still hung: where the threads are now, at a gap that grows to every 10 minutes.
            log(notRespondingLine(s, t, hungMs), true);
            report(s, hungMs, false);
            if (g_cfg.threads)
                sampleThreads(hungSince);
            nextHungSample = t + std::min<long long>(600000, std::max<long long>(30000, hungMs / 2));
        }
        if (!g_cfg.heartbeatMs)
            return;
        if (nextBeat < 0)
            nextBeat = t + g_cfg.heartbeatMs;
        if (t >= nextBeat) {
            nextBeat = t + g_cfg.heartbeatMs;
            std::string line = heartbeatLine(s, t, !window ? -1 : hung ? 0 : 1, hungMs);
#if FO4MX_LOADMON_MEMORY
            if (const std::string m = memoryOverlayText(); !m.empty())
                line += ". " + m;
#endif
            // A compact log keeps one every 10 minutes, and always the last one.
            const bool stays = hung || t - beatKept >= 600000;
            if (stays)
                beatKept = t;
            write(line, true, stays ? LogAs::Keep : LogAs::Status);
        }
    }
};

DWORD WINAPI watchdog(LPVOID)
{
    long long reportedFor = -1; // the activity time the current quiet note is about
    long long nextNote = 0;
    long long lastSummary = 0;
    long long quickFor = -1; // the silence the quick checks are about (its last activity), and how many were made
    size_t quickDone = 0;
    bool enoughLogged = false;
    bool modsListed = false;
    long long readsFor = -1; // the last activity, and what the process had read by then (seen within a second)
    std::uint64_t readsThen = 0;
    const auto processReads = [] {
        IO_COUNTERS io{};
        return GetProcessIoCounters(GetCurrentProcess(), &io) ? static_cast<std::uint64_t>(io.ReadTransferCount) : 0;
    };
    Heartbeat heartbeat;
    PlayLoadDetector playDetector;
    bool playWatching = false;
    // Calm for two summaries at least: one of them alone can fall between two bursts of reading.
    NewGameWatch newGame(20000, std::max<long long>(10000, 2 * g_cfg.summaryMs));
    while (!g_stop.load()) {
        Sleep(1000);
        try {
            const long long t = now();
            Snapshot s = g_state.snapshot();
            s.lastActivity = std::max(s.lastActivity, g_lastReadAt.load(std::memory_order_relaxed));
#if FO4MX_LOADMON_MEMORY
            if (g_cfg.memory)
                memoryTick(t, s);
#endif
            heartbeat.tick(t, s);
            if (!modsListed && g_pluginsLoaded.load()) {
                modsListed = true;
                listF4seMods();
                g_reportDue.store(true);
            }
            reportTick(t, s);
            if (s.lastActivity < 0)
                continue;
            if (readsFor != s.lastActivity) {
                readsFor = s.lastActivity;
                readsThen = processReads();
            }
            // A silence that a note or a quick check was about is over.
            if (const long long about = reportedFor >= 0 ? reportedFor : quickDone ? quickFor : -1;
                about >= 0 && s.lastActivity > about) {
                log("Activity observed again after " + duration(s.lastActivity - about) + ": " + s.current, true);
                {
                    std::lock_guard<std::mutex> lock(g_reportLock);
                    if (g_report.quiet.ms > 0) {
                        g_report.quiet.ms = s.lastActivity - about;
                        g_report.quiet.ended = true;
                    }
                }
                g_reportDue.store(true);
                reportedFor = -1;
                quickDone = 0;
            }
            const auto quietNow = [&](long long ms) {
                std::lock_guard<std::mutex> lock(g_reportLock);
                if (g_report.quiet.ended || g_report.quiet.window)
                    g_report.quiet = ReportQuiet{};
                g_report.quiet.ms = ms;
                g_report.quiet.stage = s.stage;
                g_report.quiet.lastSeen = s.current.empty() ? std::string("(nothing yet)") : s.current;
            };
            // While a save loads: quick looks at the threads before the first note.
            if (g_cfg.threads && g_loadingSave.load() && t - s.lastActivity < g_cfg.quietMs) {
                if (quickFor != s.lastActivity) {
                    quickFor = s.lastActivity;
                    quickDone = 0;
                }
                if (quickDone < std::size(kQuickChecksMs) && t - s.lastActivity >= kQuickChecksMs[quickDone]) {
                    ++quickDone;
                    keepLastFiles();
                    log(quickCheckLine(s, t));
                    quietNow(t - s.lastActivity);
                    sampleThreads(s.lastActivity);
                    g_reportDue.store(true);
                }
            }
            if (g_loadingSave.load() && t - s.lastActivity >= kEnoughSilenceMs) {
                if (!enoughLogged) {
                    log("The log has enough about this silence: the game can be closed", true);
                    quietNow(t - s.lastActivity);
                    g_reportDue.store(true);
                }
                enoughLogged = true;
            } else {
                enoughLogged = false;
            }
            if (g_loading.load() && t - s.lastActivity >= g_cfg.quietMs) {
                if (reportedFor != s.lastActivity) {
                    reportedFor = s.lastActivity;
                    nextNote = s.lastActivity + g_cfg.quietMs;
                }
                if (t >= nextNote) {
                    keepLastFiles();
                    log(quietLine(s, t), true);
                    quietNow(t - s.lastActivity);
                    g_reportDue.store(true);
                    if (const TrackedFile* a = g_lastArchive.load(std::memory_order_relaxed)) {
                        const std::uint64_t at = a->lastOffset.load(std::memory_order_relaxed);
                        if (at != ~0ull)
                            log(archivePositionLine(a->name, at), true);
                    }
                    if (const std::uint64_t reads = processReads(); reads && reads >= readsThen) {
                        const std::string line = silenceReadsLine(reads - readsThen, t - s.lastActivity);
                        log(line, true);
                        std::lock_guard<std::mutex> lock(g_reportLock);
                        g_report.quiet.reads = line;
                    }
#if FO4MX_LOADMON_MEMORY
                    // Since the silence began: the sample at its last observed activity.
                    if (const long long before = g_mem.commitAt(s.lastActivity); before >= 0) {
                        const std::string memory =
                            memoryDuringSilence(g_commitNow.load() - before, memorySwings(g_mem.commitsSince(s.lastActivity)));
                        log(memory + ". " + memoryOverlayText(), true);
                        std::lock_guard<std::mutex> lock(g_reportLock);
                        g_report.quiet.memory = memory;
                    }
#endif
                    if (g_cfg.threads)
                        sampleThreads(s.lastActivity);
                    // 15 s, then every 30 s, growing to every 10 minutes for a long silence.
                    const long long gap = std::min<long long>(600000, std::max<long long>(30000, (t - s.lastActivity) / 2));
                    nextNote = t + gap;
                }
            }
            // During play: bursts of reading from plugins and archives (doors, fast travel, new areas).
            if (g_cfg.trackReads && g_inPlay.load() && !g_loading.load()) {
                if (!playWatching) {
                    playWatching = true;
                    playDetector.reset();
                    g_files.takeInterval(); // what the load itself read
                    lastSummary = t;
                } else if (t - lastSummary >= g_cfg.summaryMs) {
                    std::vector<std::pair<std::string, std::uint64_t>> reads;
                    for (const auto& [file, bytes] : g_files.takeInterval())
                        if (file->kind == FileKind::Plugin || file->kind == FileKind::Archive)
                            reads.emplace_back(file->name, bytes);
                    PlayLoadDetector::Burst b;
                    if (playDetector.window(t, t - lastSummary, reads, b) && b.ms >= 4000) {
                        log(playLoadLine(b), true);
                        writeLoadTime("in play", b.ms, b.top.empty() ? std::string() : b.top.front().first);
                    }
                    lastSummary = t;
                }
            } else {
                playWatching = false;
            }
            // A new game: loaded once its reading has calmed down and the window answers.
            if (const long long since = g_newGameAt.load(); since >= 0) {
                newGame.start(since);
                if (!g_cfg.trackReads)
                    newGame.window(t, t - s.lastActivity < 2000 ? ~0ull : 0);
                if (newGame.settled(t)) {
                    const HWND w = heartbeatWindow();
                    if (w && !IsHungAppWindow(w)) {
                        newGameSettled("the game has stopped reading much and its window answers");
                        reportedFor = -1;
                    }
                }
            }
            if (g_cfg.trackReads && g_loading.load() && t - lastSummary >= g_cfg.summaryMs) {
                const auto interval = g_files.takeInterval();
                std::uint64_t loaded = 0;
                for (const auto& [file, bytes] : interval)
                    if (file->kind == FileKind::Plugin || file->kind == FileKind::Archive)
                        loaded += bytes;
                newGame.window(t, loaded);
                const std::string line = intervalLine(interval, (t - lastSummary + 500) / 1000);
                lastSummary = t;
                if (!line.empty())
                    log(line);
#if FO4MX_LOADMON_MEMORY
                logMemoryNow(true);
#endif
            }
        } catch (...) {
        }
    }
    return 0;
}

// ---- overlay ----------------------------------------------------------------------------------------

HWND g_overlay = nullptr;
HFONT g_font = nullptr;
std::vector<std::wstring> g_lines;
// Layout, from the font (FontSize): line height, padding, bar height; the width grows to fit the text
// (never shrinking, so the box does not jump about) up to the game window's width.
int g_lineH = 18, g_pad = 7, g_barH = 18, g_width = 0;
BarState g_bar;
std::wstring g_barLabel;
// The toggle key's choice: -1 automatic (shown while loading), 0 hidden, 1 shown. Kept until pressed again.
int g_userShow = -1;

struct FindGame {
    DWORD pid;
    HWND best = nullptr;
    long long area = 0;
};

BOOL CALLBACK findGameWindow(HWND w, LPARAM p)
{
    auto* f = reinterpret_cast<FindGame*>(p);
    DWORD pid = 0;
    GetWindowThreadProcessId(w, &pid);
    if (pid != f->pid || w == g_overlay || !IsWindowVisible(w) || IsIconic(w))
        return TRUE;
    RECT r;
    if (!GetClientRect(w, &r))
        return TRUE;
    const long long area = static_cast<long long>(r.right) * r.bottom;
    if (r.right >= 640 && r.bottom >= 360 && area > f->area) {
        f->area = area;
        f->best = w;
    }
    return TRUE;
}

// The game's main window for the heartbeat: its largest visible window, minimised or not.
BOOL CALLBACK findAnyGameWindow(HWND w, LPARAM p)
{
    auto* f = reinterpret_cast<FindGame*>(p);
    DWORD pid = 0;
    GetWindowThreadProcessId(w, &pid);
    if (pid != f->pid || w == g_overlay || !IsWindowVisible(w))
        return TRUE;
    RECT r;
    if (!GetWindowRect(w, &r))
        return TRUE;
    const long long area = static_cast<long long>(r.right - r.left) * (r.bottom - r.top);
    if (area > f->area) {
        f->area = area;
        f->best = w;
    }
    return TRUE;
}

HWND heartbeatWindow()
{
    FindGame f{GetCurrentProcessId()};
    EnumWindows(findAnyGameWindow, reinterpret_cast<LPARAM>(&f));
    return f.best;
}

// Whether Fallout4Prefs.ini asks for exclusive full screen, where a window on top of the game can make
// it leave full screen: the overlay stays off there unless Overlay=1.
bool exclusiveFullScreen()
{
    if (g_myGames.empty())
        return false;
    const std::wstring prefs = g_myGames + L"Fallout4Prefs.ini";
    const int full = GetPrivateProfileIntW(L"Display", L"bFull Screen", 0, prefs.c_str());
    const int borderless = GetPrivateProfileIntW(L"Display", L"bBorderless", 0, prefs.c_str());
    return full != 0 && borderless == 0;
}

// The overlay's picture, in a device context of the box's size: the window's, or (in exclusive full screen) a
// bitmap that is copied into the game's picture.
void paintOverlay(HDC dc, const RECT& r)
{
    {
        HBRUSH bg = CreateSolidBrush(RGB(16, 16, 16));
        FillRect(dc, &r, bg);
        DeleteObject(bg);
        HGDIOBJ old = SelectObject(dc, g_font);
        SetBkMode(dc, TRANSPARENT);
        int y = g_pad;
        for (size_t i = 0; i < g_lines.size(); ++i) {
            SetTextColor(dc, i == 0 ? RGB(255, 200, 80) : i + 1 == g_lines.size() ? RGB(170, 170, 170) : RGB(235, 235, 235));
            RECT line{g_pad, y, r.right - g_pad, y + g_lineH};
            DrawTextW(dc, g_lines[i].c_str(), static_cast<int>(g_lines[i].size()), &line,
                      DT_LEFT | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX | DT_END_ELLIPSIS);
            y += g_lineH;
        }
        // The bar: how much of the file being read has been read (empty, with a note, when none is).
        y += g_pad / 2;
        RECT bar{g_pad, y, r.right - g_pad, y + g_barH};
        HBRUSH track = CreateSolidBrush(RGB(42, 42, 42));
        FillRect(dc, &bar, track);
        DeleteObject(track);
        if (g_bar.measurable) {
            RECT fill = bar;
            fill.right = bar.left + static_cast<LONG>((bar.right - bar.left) * g_bar.fraction);
            HBRUSH amber = CreateSolidBrush(RGB(176, 128, 32));
            FillRect(dc, &fill, amber);
            DeleteObject(amber);
        }
        HBRUSH edge = CreateSolidBrush(RGB(96, 96, 96));
        FrameRect(dc, &bar, edge);
        DeleteObject(edge);
        SetTextColor(dc, g_bar.measurable ? RGB(255, 255, 255) : RGB(150, 150, 150));
        RECT label = bar;
        label.left += g_pad / 2;
        label.right -= g_pad / 2;
        DrawTextW(dc, g_barLabel.c_str(), static_cast<int>(g_barLabel.size()), &label,
                  DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
        SelectObject(dc, old);
    }
}

#if FO4MX_LOADMON_IN_GAME
#include "InGameOverlay.inl"
#endif

LRESULT CALLBACK overlayProc(HWND w, UINT m, WPARAM wp, LPARAM lp)
{
    if (m == WM_PAINT) {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(w, &ps);
        RECT r;
        GetClientRect(w, &r);
        paintOverlay(dc, r);
        EndPaint(w, &ps);
        return 0;
    }
    if (m == WM_NCHITTEST)
        return HTTRANSPARENT;
    if (m == WM_MOUSEACTIVATE)
        return MA_NOACTIVATE;
    return DefWindowProcW(w, m, wp, lp);
}

DWORD WINAPI overlayThread(LPVOID)
{
    try {
        WNDCLASSW wc{};
        wc.lpfnWndProc = overlayProc;
        wc.hInstance = g_module;
        const std::wstring cls = std::wstring(kStem) + L"Overlay";
        wc.lpszClassName = cls.c_str();
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        if (!RegisterClassW(&wc))
            return 0;
        g_font = CreateFontW(-g_cfg.fontSize, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                             CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
        {
            HDC screen = GetDC(nullptr);
            HGDIOBJ old = SelectObject(screen, g_font);
            TEXTMETRICW tm{};
            if (GetTextMetricsW(screen, &tm))
                g_lineH = tm.tmHeight + tm.tmExternalLeading + 2;
            else
                g_lineH = g_cfg.fontSize + 4;
            SelectObject(screen, old);
            ReleaseDC(nullptr, screen);
            g_pad = std::max(6, g_cfg.fontSize / 2);
            g_barH = g_lineH + 2;
            g_width = g_cfg.fontSize * 26; // the narrowest box (364 pixels at the default 14)
        }
        g_overlay = CreateWindowExW(WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOPMOST | WS_EX_TOOLWINDOW |
                                        WS_EX_NOACTIVATE,
                                    wc.lpszClassName, L"Multiplexer Load Monitor", WS_POPUP, 0, 0, 520, 122, nullptr,
                                    nullptr, g_module, nullptr);
        if (!g_overlay)
            return 0;
        SetLayeredWindowAttributes(g_overlay, 0, 215, LWA_ALPHA);
        SetTimer(g_overlay, 1, 250, nullptr);
        if (g_cfg.toggleKey.vk)
            SetTimer(g_overlay, 2, 40, nullptr); // the toggle key, read (never caught: the game gets it too)
        bool keyWasDown = false;
        bool shown = false, announced = false;
#if FO4MX_LOADMON_IN_GAME
        long long announcedAt = -1;
        bool triedOwnSwapChain = false;
#endif
        long long idleSince = -1;
        MSG msg;
        while (!g_stop.load() && GetMessageW(&msg, nullptr, 0, 0) > 0) {
            if (msg.message != WM_TIMER || msg.hwnd != g_overlay) {
                TranslateMessage(&msg);
                DispatchMessageW(&msg);
                continue;
            }
            if (msg.wParam == 2) {
                // Only while the game is in front; the modifiers named must be held.
                DWORD fgPid = 0;
                if (const HWND fgw = GetForegroundWindow())
                    GetWindowThreadProcessId(fgw, &fgPid);
                const auto down = [](int vk) { return (GetAsyncKeyState(vk) & 0x8000) != 0; };
                const auto& k = g_cfg.toggleKey;
                const bool isDown = fgPid == GetCurrentProcessId() && down(k.vk) && (!k.ctrl || down(VK_CONTROL)) &&
                                    (!k.shift || down(VK_SHIFT)) && (!k.alt || down(VK_MENU));
                const bool pressed = isDown && !keyWasDown;
                keyWasDown = isDown;
                if (!pressed)
                    continue;
                g_userShow = shown ? 0 : 1;
                log(std::string("Toggle key ") + g_cfg.toggleKeyText + ": overlay " + (g_userShow ? "shown" : "hidden") +
                    " until the key is pressed again" +
                    (!g_drawInGame && g_userShow && exclusiveFullScreen()
                         ? " (not visible: exclusive full screen shows no window over the game)"
                         : ""));
                // Falls through to show or hide it at once.
            }
            FindGame f{GetCurrentProcessId()};
            EnumWindows(findGameWindow, reinterpret_cast<LPARAM>(&f));
            const HWND fg = GetForegroundWindow();
            const long long t = now();
            // Hidden 10 s after a load has finished (main menu, save loaded); shown while loading.
            if (g_loading.load())
                idleSince = -1;
            else if (idleSince < 0)
                idleSince = t;
            // Shown while the game is in front. When the game stops responding, Windows puts a "ghost" window
            // of its own in front: the overlay stays while the game window is hung.
            DWORD fgPid = 0;
            if (fg)
                GetWindowThreadProcessId(fg, &fgPid);
            const bool front = fgPid == GetCurrentProcessId() || (shown && f.best && IsHungAppWindow(f.best));
            const bool automatic = idleSince < 0 || t - idleSince < 10000;
            const bool want = f.best && front && (g_userShow == 1 || (g_userShow < 0 && automatic));
            if (want) {
                if (!announced) {
                    announced = true;
                    log("Game window found: the overlay is shown (rendering has started)", true);
#if FO4MX_LOADMON_IN_GAME
                    announcedAt = t;
#endif
                }
#if FO4MX_LOADMON_IN_GAME
                // The game's swap chain was not seen being made (no import to wrap, or made before the
                // monitor loaded): Present is found with a swap chain of our own, 3 s after the window.
                if (g_drawInGame && !triedOwnSwapChain && !g_presentHooked.load() && t - announcedAt >= 3000) {
                    triedOwnSwapChain = true;
                    wrapPresentFromOwnSwapChain();
                }
#endif
                Snapshot s = g_state.snapshot();
                s.lastActivity = std::max(s.lastActivity, g_lastReadAt.load(std::memory_order_relaxed));
                g_lines.clear();
#if FO4MX_LOADMON_MEMORY
                const std::string memoryText = memoryOverlayText();
#else
                const std::string memoryText;
#endif
                // How long this load has run (and the last one), and during a silence what the threads say.
                std::vector<std::string> extra;
                if (g_loading.load()) {
                    if (g_loadingSave.load())
                        extra.push_back(progressLine(true, t - g_saveStart.load(), g_lastSaveMs));
                    else if (!g_startupTimed.load())
                        extra.push_back(progressLine(false, g_processAgeMs + t, g_lastStartupMs));
                }
                if (g_loadingSave.load() && s.lastActivity >= 0 && t - s.lastActivity >= g_cfg.quietMs)
                    extra.push_back(waitLine(t - s.lastActivity));
                if (s.lastActivity >= 0 && t - s.lastActivity >= g_cfg.quietMs && g_verdictAt.load() > s.lastActivity) {
                    std::lock_guard<std::mutex> lock(g_verdictLock);
                    extra.push_back("Threads: " + g_verdict);
                }
                if (std::string mods = sourceNamesLine(g_names, s.current); !mods.empty())
                    extra.insert(extra.begin(), std::move(mods));
                for (const auto& l : overlayLines(s, t, memoryText, g_editionNote, extra))
                    g_lines.push_back(wide(l));
                if (const TrackedFile* rf = g_lastRead.load())
                    g_bar = fileBar(rf->name, rf->bytes.load(std::memory_order_relaxed),
                                    rf->size.load(std::memory_order_relaxed));
                else
                    g_bar = fileBar({}, 0, 0);
                g_barLabel = wide(g_bar.label);
                // Fit the text: as wide as the longest line (or the bar's label), never narrower than
                // before, never wider than the game window.
                RECT client{};
                GetClientRect(f.best, &client);
                {
                    HDC dc = GetDC(g_overlay);
                    HGDIOBJ old = SelectObject(dc, g_font);
                    auto widthOf = [&](const std::wstring& text) {
                        SIZE sz{};
                        GetTextExtentPoint32W(dc, text.c_str(), static_cast<int>(text.size()), &sz);
                        return static_cast<int>(sz.cx);
                    };
                    int needed = widthOf(g_barLabel) + 2 * g_pad;
                    for (const auto& l : g_lines)
                        needed = std::max(needed, widthOf(l));
                    SelectObject(dc, old);
                    ReleaseDC(g_overlay, dc);
                    g_width = std::max(g_width, needed + 2 * g_pad);
                }
                const int maxWidth = std::max(200, static_cast<int>(client.right) - 24);
                const int width = std::min(g_width, maxWidth);
                const int height = g_pad + g_lineH * static_cast<int>(g_lines.size()) + g_pad / 2 + g_barH + g_pad;
                POINT corner{0, 0};
                ClientToScreen(f.best, &corner);
                const auto [dx, dy] = placeBox(g_cfg.position, static_cast<int>(client.right),
                                               static_cast<int>(client.bottom), width, height, g_cfg.margin);
#if FO4MX_LOADMON_IN_GAME
                if (g_drawInGame) {
                    publishFrame(width, height);
                    g_frameVisible.store(true);
                }
                // In exclusive full screen the box is drawn in the game's picture; a window over the game
                // would only risk making it leave full screen.
                if (g_inGameActive.load())
                    ShowWindow(g_overlay, SW_HIDE);
                else
#endif
                {
                    SetWindowPos(g_overlay, HWND_TOPMOST, corner.x + dx, corner.y + dy, width, height,
                                 SWP_NOACTIVATE | SWP_SHOWWINDOW);
                    InvalidateRect(g_overlay, nullptr, FALSE);
                }
                shown = true;
            } else if (shown) {
                ShowWindow(g_overlay, SW_HIDE);
#if FO4MX_LOADMON_IN_GAME
                g_frameVisible.store(false);
#endif
                shown = false;
            }
        }
    } catch (...) {
    }
    return 0;
}

} // namespace

BOOL WINAPI DllMain(HINSTANCE module, DWORD reason, LPVOID reserved)
{
    if (reason == DLL_PROCESS_ATTACH) {
        g_module = module;
        DisableThreadLibraryCalls(module);
    } else if (reason == DLL_PROCESS_DETACH) {
        g_stop.store(true);
        // Unloaded without the process ending: give the game its own imports back first.
        if (!reserved)
            for (const auto& w : g_wrapped) {
                DWORD old = 0;
                if (*w.slot == w.ours && VirtualProtect(w.slot, sizeof(void*), PAGE_READWRITE, &old)) {
                    *w.slot = w.previous;
                    VirtualProtect(w.slot, sizeof(void*), old, &old);
                }
            }
        // The other threads may have been ended holding a lock: write the last line without one.
        if (g_log != INVALID_HANDLE_VALUE) {
            SYSTEMTIME t;
            GetLocalTime(&t);
            const long long ms = g_freq.QuadPart ? now() : 0;
            char line[160];
            const int len = std::snprintf(line, sizeof(line),
                                          "[%02u:%02u:%02u.%03u +%4lld.%03llds] Monitor unloading: the game is closing "
                                          "normally (not a crash)\r\n",
                                          t.wHour, t.wMinute, t.wSecond, t.wMilliseconds, ms / 1000, ms % 1000);
            DWORD written = 0;
            if (len > 0)
                WriteFile(g_log, line, static_cast<DWORD>(std::min<int>(len, sizeof(line) - 1)), &written, nullptr);
            FlushFileBuffers(g_log);
            CloseHandle(g_log);
            g_log = INVALID_HANDLE_VALUE;
        }
    }
    return TRUE;
}

extern "C" {

__declspec(dllexport) f4se_abi::F4SEPluginVersionData F4SEPlugin_Version = {
    f4se_abi::F4SEPluginVersionData::kVersion,
    kVersion,
    FO4MX_LOADMON_NAME,
    "Fallout 4 Multiplexer Renewed",
    f4se_abi::F4SEPluginVersionData::kAddressIndependenceSignatures,
    f4se_abi::F4SEPluginVersionData::kStructureIndependenceNoStructs,
    {0},
    0,
    0,
    0,
    {0},
};

__declspec(dllexport) bool F4SEPlugin_Query(const f4se_abi::F4SEInterface* f4se, f4se_abi::PluginInfo* info)
{
    if (info) {
        info->infoVersion = 1;
        info->name = kName;
        info->version = kVersion;
    }
    return f4se && !f4se->isEditor;
}

__declspec(dllexport) bool F4SEPlugin_Load(const f4se_abi::F4SEInterface* f4se)
{
    try {
        if (!f4se || f4se->isEditor)
            return false;
        // An edition of 0.7 or earlier installed too: it runs (it does not know this one) and this one stays
        // off, saying so in its log. F4SE loads every plugin's DLL before it starts any.
        std::string oldEditions;
        for (const wchar_t* old : kOldEditions)
            if (GetModuleHandleW(old))
                oldEditions += (oldEditions.empty() ? "" : ", ") + utf8(old);
        QueryPerformanceFrequency(&g_freq);
        QueryPerformanceCounter(&g_start);
        readConfig();

        wchar_t exe[MAX_PATH * 2];
        const DWORD n = GetModuleFileNameW(nullptr, exe, MAX_PATH * 2);
        const std::wstring exePath(exe, n);
        g_dataDirW = exePath.substr(0, exePath.find_last_of(L"\\/") + 1) + L"Data\\";
        g_dataDir = lowerAscii(utf8(g_dataDirW));
        g_files.setDataDir(g_dataDir);
        g_mainThread = GetCurrentThreadId();
        std::wstring saveFolder = L"Fallout4";
        if (f4se->f4seVersion >= f4se_abi::packVersion(0, 7, 1) && f4se->GetSaveFolderName)
            if (const char* folder = f4se->GetSaveFolderName(); folder && *folder)
                saveFolder.assign(folder, folder + std::strlen(folder));
        if (const std::wstring docs = knownFolder(FOLDERID_Documents); !docs.empty())
            g_myGames = docs + L"My Games\\" + saveFolder + L"\\";

        // The log of the session before is kept (KeepLogs), then the new one is created: where the game
        // keeps its F4SE logs (Documents\My Games\Fallout4\F4SE, beside the other Multiplexer logs), or
        // beside the DLL when that folder cannot be written to. Never in Data first: Vortex and Mod
        // Organizer 2 would see files they did not deploy there.
        for (const std::wstring& dir : {g_myGames.empty() ? std::wstring() : g_myGames + L"F4SE\\", moduleDir()}) {
            if (dir.empty())
                continue;
            CreateDirectoryW(dir.c_str(), nullptr);
            if (oldEditions.empty())
                keepPreviousLog(dir);
            g_log = CreateFileW((dir + kStem + L".log").c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr,
                                CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
            if (g_log != INVALID_HANDLE_VALUE) {
                g_logDir = dir;
                break;
            }
        }
        // Up to 0.9.0 the log went beside the DLL: its load times come along, so the "last time" readings
        // carry on (the older logs there stay where they are; the app reads both folders).
        if (!g_logDir.empty() && g_logDir != moduleDir()) {
            const std::wstring now = g_logDir + wide(kLoadTimesFile);
            const std::wstring before = moduleDir() + wide(kLoadTimesFile);
            if (GetFileAttributesW(now.c_str()) == INVALID_FILE_ATTRIBUTES &&
                GetFileAttributesW(before.c_str()) != INVALID_FILE_ATTRIBUTES)
                MoveFileExW(before.c_str(), now.c_str(), MOVEFILE_COPY_ALLOWED);
        }
        if (!oldEditions.empty()) {
            log(std::string("Fallout 4 Multiplexer Load Monitor ") + kVersionText +
                    ": staying off, because an older edition is installed too and runs instead: " + oldEditions +
                    ". Since 0.8 there is one edition (memory readings included, drawn in the game in exclusive full "
                    "screen): remove " + oldEditions +
                    " from Data\\F4SE\\Plugins (in Mod Organizer 2 or Vortex: from the mod that installed it). The "
                    "app's Diagnostics > Load Monitor finds and removes them.",
                true);
            return false;
        }
        // How long the game had run before this: the start-up's time counts from the process starting.
        {
            FILETIME created{}, exited{}, kernel{}, user{}, nowFt{};
            if (GetProcessTimes(GetCurrentProcess(), &created, &exited, &kernel, &user)) {
                GetSystemTimeAsFileTime(&nowFt);
                const auto q = [](const FILETIME& f) {
                    return (static_cast<unsigned long long>(f.dwHighDateTime) << 32) | f.dwLowDateTime;
                };
                if (q(nowFt) > q(created))
                    g_processAgeMs = static_cast<long long>((q(nowFt) - q(created)) / 10000ULL);
            }
        }
        readLoadTimes();
        keepLastReport();
        char v[160];
        std::snprintf(v, sizeof(v), "F4SE %u.%u.%u, Fallout 4 %u.%u.%u", f4se->f4seVersion >> 24,
                      (f4se->f4seVersion >> 16) & 0xFF, (f4se->f4seVersion >> 4) & 0xFFF, f4se->runtimeVersion >> 24,
                      (f4se->runtimeVersion >> 16) & 0xFF, (f4se->runtimeVersion >> 4) & 0xFFF);
        log(std::string("Fallout 4 Multiplexer Load Monitor ") + kVersionText + " loaded (" + v + ", thread " +
                std::to_string(GetCurrentThreadId()) + "). Observation only: nothing is changed.",
            true);
        {
            // The date: the lines carry only the time of day, and a log from another day looks the same.
            SYSTEMTIME st{};
            GetLocalTime(&st);
            char when[64];
            std::snprintf(when, sizeof(when), "Started: %04u-%02u-%02u %02u:%02u:%02u (local time)", st.wYear, st.wMonth,
                          st.wDay, st.wHour, st.wMinute, st.wSecond);
            log(when);
            g_report.started = std::string(when).substr(9, 19);
            g_report.version = kVersionText;
            g_report.detail = g_cfg.detail;
            g_report.game = v;
        }
        if (!g_report.lastSession.empty())
            log("Save history: " + g_report.lastSession);
        log(std::string("Note: ") + kNotACause + ". Times after the clock are seconds since this line.");
        readSourceNames();
        log(std::string("Settings: overlay ") + (g_cfg.overlay < 0 ? "auto" : g_cfg.overlay ? "on" : "off") +
            ", loose files " + (g_cfg.looseFiles ? "tracked" : "counted only") + ", reads " +
            (g_cfg.trackReads ? "observed" : "not observed") + ", menu movies " + (g_cfg.menus ? "counted" : "not counted") +
            ", quiet note after " + std::to_string(g_cfg.quietMs / 1000) + " s, heartbeat " +
            (g_cfg.heartbeatMs ? "every " + std::to_string(g_cfg.heartbeatMs / 1000) + " s" : std::string("off")) +
            ", thread samples " +
            (g_cfg.threads ? "on" : "off") + ", font size " + std::to_string(g_cfg.fontSize) + ", position " + g_cfg.positionText +
            " (margin " + std::to_string(g_cfg.margin) + ")" + ", memory readings " + (g_cfg.memory ? "on" : "off") +
            ", draw in the game " + (g_cfg.drawInGame < 0 ? "auto" : g_cfg.drawInGame ? "always" : "never") +
            ", logs kept " + std::to_string(g_cfg.keepLogs) + ", load times " + (g_cfg.loadTimes ? "on" : "off") +
            ", short report " + (g_cfg.report ? "on" : "off") + ", detail " + (g_cfg.detail ? "on" : "off") + ", compact log " + (g_cfg.compact ? "on" : "off") + ", toggle key " +
            (g_cfg.toggleKey.vk ? g_cfg.toggleKeyText : std::string("none") +
                 (g_cfg.toggleKeyText.empty() || lowerAscii(g_cfg.toggleKeyText) == "none"
                      ? std::string()
                      : " (\"" + g_cfg.toggleKeyText + "\" not understood)")));
        if (g_cfg.compact)
            log("Note: this is a compact log: files opened are counted, and only the last ones are named. If you are asked "
                "for a log of everything, set Compact=0 in MultiplexerLoadMonitor.ini (beside the DLL) and start the game again.");
        g_state.stage("F4SE loading plugins", now());
        g_state.completed("F4SEPlugin_Load", now());

        const bool w = wrapImport("CreateFileW", &onOpenW, g_prevOpenW);
        const bool a = wrapImport("CreateFileA", &onOpenA, g_prevOpenA);
        bool r = false, c = false;
        if (g_cfg.trackReads) {
            // Reads are attributed by handle, so they need the closes too (Windows reuses handle values).
            c = wrapImport("CloseHandle", &onClose, g_prevClose);
            r = c && wrapImport("ReadFile", &onRead, g_prevRead);
        }
        log(std::string("Observing the game's imports: CreateFileW ") + (w ? "yes" : "NO") + ", CreateFileA " +
            (a ? "yes" : "NO") + ", ReadFile " + (r ? "yes" : "NO") + ", CloseHandle " + (c ? "yes" : "NO"));

        g_handle = f4se->GetPluginHandle ? f4se->GetPluginHandle() : f4se_abi::kPluginHandleInvalid;
        bool messages = false, papyrus = false, menus = false;
        if (f4se->QueryInterface) {
            if (auto* m = static_cast<Msg*>(f4se->QueryInterface(f4se_abi::kInterfaceMessaging)); m && m->RegisterListener)
                messages = m->RegisterListener(g_handle, "F4SE", onMessage);
            if (auto* p = static_cast<f4se_abi::F4SEPapyrusInterface*>(f4se->QueryInterface(f4se_abi::kInterfacePapyrus));
                p && p->Register)
                papyrus = p->Register(onPapyrus);
            if (g_cfg.menus)
                if (auto* s = static_cast<f4se_abi::F4SEScaleformInterface*>(
                        f4se->QueryInterface(f4se_abi::kInterfaceScaleform));
                    s && s->Register)
                    menus = s->Register(kName, onMenu);
        }
        log(std::string("F4SE interfaces: messages ") + (messages ? "yes" : "NO") + ", Papyrus callback " +
            (papyrus ? "yes" : "NO") + ", Scaleform callback " + (menus ? "yes" : g_cfg.menus ? "NO" : "off"));

        if (HANDLE t = CreateThread(nullptr, 0, watchdog, nullptr, 0, &g_watchThread))
            CloseHandle(t);
        if (g_cfg.compact)
            g_archiveReads.onlyLast(200);
        if (g_cfg.detail)
            if (HANDLE t = CreateThread(nullptr, 0, detailThread, nullptr, 0, nullptr))
                CloseHandle(t);
        const bool fullScreen = exclusiveFullScreen();
        g_drawInGame = g_cfg.overlay != 0 && (g_cfg.drawInGame == 1 || (g_cfg.drawInGame < 0 && fullScreen));
        if (g_lastStartupMs || g_lastSaveMs)
            log("Last load times (" + wide_to_utf8_name(loadTimesFile()) + "): start-up " +
                (g_lastStartupMs ? duration(g_lastStartupMs) : std::string("not recorded")) + ", save " +
                (g_lastSaveMs ? duration(g_lastSaveMs) : std::string("not recorded")));
#if FO4MX_LOADMON_MEMORY
        log(g_cfg.memory ? "Memory: the game's and the system's memory are read about once a second (from Windows: "
                           "nothing more is hooked); changes are put against the file being read, the stage and any "
                           "silence"
                         : "Memory: not read (Memory=0)");
#endif
#if FO4MX_LOADMON_IN_GAME
        if (g_drawInGame) {
            const bool d3d = wrapImport("D3D11CreateDeviceAndSwapChain", &onCreateDevice, g_prevCreateDevice, "d3d11.dll");
            log(std::string("In-game overlay (exclusive full screen): ") +
                (d3d ? "waiting for the game's swap chain (D3D11CreateDeviceAndSwapChain is observed)"
                     : "the game's D3D11CreateDeviceAndSwapChain import was not found: Present is looked for once the "
                       "game window exists"));
        }
        else if (g_cfg.overlay != 0)
            log(std::string("In-game overlay: not drawn in the game's picture (") +
                (g_cfg.drawInGame == 0 ? "DrawInGame=0" : "the game is not set to exclusive full screen") +
                "): the game's rendering is not hooked; the overlay is its own window");
#endif
        if (g_cfg.overlay == 1 || (g_cfg.overlay < 0 && (!fullScreen || g_drawInGame))) {
            if (HANDLE t = CreateThread(nullptr, 0, overlayThread, nullptr, 0, nullptr))
                CloseHandle(t);
            log("Overlay: waiting for the game window");
        } else {
            log(g_cfg.overlay == 0 ? "Overlay: off (Overlay=0)"
                                   : "Overlay: off, the game is set to exclusive full screen (Fallout4Prefs.ini), where "
                                     "Windows shows no other window over the game. Use borderless windowed to see it");
        }
        if (!g_drawInGame && g_cfg.overlay == 1 && fullScreen)
            log("Overlay=1 with exclusive full screen (Fallout4Prefs.ini): Windows shows no other window over the game "
                "there, so the overlay appears only for a moment at start-up while the screen mode changes. Use "
                "borderless windowed to see it while loading");
        log("Ready", true);
        return true;
    } catch (...) {
        return true;
    }
}

} // extern "C"
