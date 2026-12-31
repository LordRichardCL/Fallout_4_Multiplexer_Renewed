#include "diagnostics/LastSession.hpp"

#include "diagnostics/CrashLog.hpp"
#include "diagnostics/DumpDiver.hpp"
#include "diagnostics/LoadMonitorLog.hpp"
#include "diagnostics/RecorderLog.hpp"
#include "diagnostics/StartupCheck.hpp"
#include "engine/CompilationEngine.hpp"
#include "util/Platform.hpp"
#include "util/Text.hpp"
#include "vfs/VirtualFileSystem.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <fstream>
#include <iterator>

namespace fo4mx::diagnostics {

namespace fs = std::filesystem;

namespace {

// Times are compared as local wall-clock seconds on a running day count: Papyrus and the Load Monitor write
// local times, and file times are turned into the same scale.
long long localSecondsOf(long long y, long long mo, long long d, long long h, long long mi, long long s)
{
    const long long yy = y - (mo <= 2);
    const long long era = (yy >= 0 ? yy : yy - 399) / 400;
    const long long yoe = yy - era * 400;
    const long long doy = (153 * (mo + (mo > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    return (era * 146097 + yoe * 365 + yoe / 4 - yoe / 100 + doy) * 86400 + h * 3600 + mi * 60 + s;
}

long long localSeconds(std::time_t t)
{
    std::tm tm{};
#ifdef _WIN32
    if (localtime_s(&tm, &t) != 0)
        return -1;
#else
    if (!localtime_r(&t, &tm))
        return -1;
#endif
    return localSecondsOf(tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday, tm.tm_hour, tm.tm_min, tm.tm_sec);
}

// A file's last write time in local seconds; -1 when it is missing.
long long fileTime(const fs::path& f)
{
    std::error_code ec;
    if (f.empty() || !fs::is_regular_file(f, ec))
        return -1;
    const auto t = fs::last_write_time(f, ec);
    return ec ? -1 : localSeconds(std::time_t(toUnixTime(t)));
}

// "2026-12-21 22:11:09" in local seconds; -1 when it is not one.
long long parseStamp(const std::string& s)
{
    int y = 0, mo = 0, d = 0, h = 0, mi = 0, sec = 0;
    if (std::sscanf(s.c_str(), "%d-%d-%d %d:%d:%d", &y, &mo, &d, &h, &mi, &sec) != 6 || mo < 1 || d < 1)
        return -1;
    return localSecondsOf(y, mo, d, h, mi, sec);
}

std::string stampText(long long t)
{
    if (t < 0)
        return "unknown time";
    const long long days = t / 86400, rest = t % 86400;
    // Civil date from days counted from 0000-03-01 (Howard Hinnant's algorithm, without the 1970 shift).
    const long long era = (days >= 0 ? days : days - 146096) / 146097;
    const long long doe = days - era * 146097;
    const long long yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    const long long doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    const long long mp = (5 * doy + 2) / 153;
    const long long d = doy - (153 * mp + 2) / 5 + 1;
    const long long m = mp < 10 ? mp + 3 : mp - 9;
    const long long y = yoe + era * 400 + (m <= 2);
    char buf[96];
    std::snprintf(buf, sizeof buf, "%04lld-%02lld-%02lld %02lld:%02lld", y, m, d, rest / 3600, rest / 60 % 60);
    return buf;
}

std::string slurp(const fs::path& f)
{
    std::ifstream in(f, std::ios::binary);
    return in ? std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()) : std::string();
}

// The time of the first stamped line of a Papyrus log (the game's start); -1 when there is none.
long long papyrusStart(const fs::path& log)
{
    std::ifstream in(log, std::ios::binary);
    std::string line;
    for (int i = 0; i < 20 && std::getline(in, line); ++i)
        if (const long long t = papyrusLineTime(line); t >= 0)
            return t;
    return -1;
}

} // namespace

long long f4seStartTime(std::string_view text)
{
    constexpr std::string_view kLine = "runtime: initialize (version = ";
    const size_t at = text.substr(0, 4096).find(kLine);
    if (at == std::string_view::npos)
        return -1;
    const std::string rest(text.substr(at + kLine.size(), 80));
    char version[24], runtime[16], time[24];
    if (std::sscanf(rest.c_str(), "%23s %15s %23[0-9A-Fa-f]", version, runtime, time) != 3 || std::strlen(time) != 16)
        return -1;
    // 100 ns steps since 1601; Unix time starts 11,644,473,600 seconds later.
    const auto started = static_cast<long long>(std::strtoull(time, nullptr, 16) / 10000000ull) - 11644473600ll;
    return started > 0 ? started : -1;
}

std::filesystem::path defaultSessionHistoryFile()
{
    return platform::applicationDataDir() / "Multiplexer Session History.tsv";
}

std::vector<SessionSnapshot> readSessionHistory(const fs::path& file)
{
    std::vector<SessionSnapshot> out;
    std::ifstream in(file, std::ios::binary);
    for (std::string line; std::getline(in, line);) {
        if (!line.empty() && line.back() == '\r')
            line.pop_back();
        if (line.empty() || line[0] == '#')
            continue;
        const auto f = split(line, '\t');
        if (f.size() < 9)
            continue;
        SessionSnapshot s;
        try {
            s.start = std::stoll(f[0]);
            s.crashed = f[1] == "1";
            s.papyrusErrors = std::stoul(f[2]);
            s.papyrusMb = std::stoul(f[3]);
            s.mainMenuSeconds = std::stod(f[4]);
            s.hangs = std::stoul(f[5]);
            s.refusedSaves = std::stoul(f[6]);
        } catch (...) {
            continue;
        }
        for (auto& x : split(f[7], '|'))
            if (!x.empty())
                s.failedPlugins.push_back(x);
        for (auto& x : split(f[8], '|'))
            if (!x.empty())
                s.unboundScripts.push_back(x);
        if (f.size() >= 11) {
            s.papyrusRead = f[9] != "0";
            s.monitorRead = f[10] != "0";
        }
        out.push_back(std::move(s));
    }
    return out;
}

void recordSession(const fs::path& file, const SessionSnapshot& snap)
{
    if (file.empty() || snap.start < 0)
        return;
    auto all = readSessionHistory(file);
    std::erase_if(all, [&](const SessionSnapshot& s) { return s.start == snap.start; });
    all.push_back(snap);
    std::sort(all.begin(), all.end(), [](const auto& a, const auto& b) { return a.start < b.start; });
    if (all.size() > 30)
        all.erase(all.begin(), all.end() - 30);
    std::error_code ec;
    fs::create_directories(file.parent_path(), ec);
    std::ofstream out(file, std::ios::binary | std::ios::trunc);
    out << "# start\tcrashed\tpapyrus errors\tpapyrus MB\tmain menu s\thangs\trefused saves\tF4SE plugins not loaded\t"
           "scripts calling missing functions\tpapyrus log read\tload monitor log read\n";
    for (const auto& s : all) {
        char menu[32];
        std::snprintf(menu, sizeof menu, "%.1f", s.mainMenuSeconds);
        out << s.start << '\t' << (s.crashed ? 1 : 0) << '\t' << s.papyrusErrors << '\t' << s.papyrusMb << '\t' << menu
            << '\t' << s.hangs << '\t' << s.refusedSaves << '\t' << join(s.failedPlugins, "|") << '\t'
            << join(s.unboundScripts, "|") << '\t' << (s.papyrusRead ? 1 : 0) << '\t' << (s.monitorRead ? 1 : 0)
            << '\n';
    }
}

std::vector<std::string> compareSessions(const SessionSnapshot& a, const SessionSnapshot& b)
{
    std::vector<std::string> out;
    auto diff = [&](const std::vector<std::string>& before, const std::vector<std::string>& now,
                    const std::string& gone, const std::string& added) {
        std::vector<std::string> g, n;
        for (const auto& x : before)
            if (std::find(now.begin(), now.end(), x) == now.end())
                g.push_back(x);
        for (const auto& x : now)
            if (std::find(before.begin(), before.end(), x) == before.end())
                n.push_back(x);
        if (!g.empty())
            out.push_back(gone + join(g, ", ") + ".");
        if (!n.empty())
            out.push_back(added + join(n, ", ") + ".");
    };
    if (a.crashed != b.crashed)
        out.push_back(b.crashed ? std::string("This one crashed; the one before did not.")
                                : std::string("This one did not crash; the one before did."));
    diff(a.failedPlugins, b.failedPlugins, "F4SE now loads: ", "F4SE no longer loads: ");
    // A log that was not written in both sessions (Papyrus logging or the Load Monitor off) compares nothing.
    const bool papyrus = a.papyrusRead && b.papyrusRead, monitor = a.monitorRead && b.monitorRead;
    if (papyrus)
        diff(a.unboundScripts, b.unboundScripts, "No longer calling missing functions: ",
             "Now calling missing functions: ");
    if (papyrus && a.papyrusErrors != b.papyrusErrors && (a.papyrusErrors || b.papyrusErrors))
        out.push_back("Papyrus errors: " + std::to_string(a.papyrusErrors) + " -> " + std::to_string(b.papyrusErrors) +
                      " (log " + std::to_string(a.papyrusMb) + " -> " + std::to_string(b.papyrusMb) + " MB).");
    if (a.mainMenuSeconds >= 0 && b.mainMenuSeconds >= 0 && std::abs(a.mainMenuSeconds - b.mainMenuSeconds) >= 5) {
        char buf[96];
        std::snprintf(buf, sizeof buf, "Time to the main menu: %.0f s -> %.0f s.", a.mainMenuSeconds, b.mainMenuSeconds);
        out.push_back(buf);
    }
    if (monitor && a.hangs != b.hangs)
        out.push_back("Hangs: " + std::to_string(a.hangs) + " -> " + std::to_string(b.hangs) + ".");
    if (monitor && a.refusedSaves != b.refusedSaves)
        out.push_back("Refused save loads: " + std::to_string(a.refusedSaves) + " -> " + std::to_string(b.refusedSaves) +
                      ".");
    return out;
}

std::vector<InstalledDll> installedF4seDlls(const VirtualFileSystem& vfs)
{
    std::vector<InstalledDll> out;
    for (const auto& f : vfs.files()) {
        const std::string l = toLower(f.relativePath);
        constexpr std::string_view kDir = "f4se\\plugins\\";
        if (l.rfind(kDir, 0) != 0 || !iendsWith(l, ".dll") || l.find('\\', kDir.size()) != std::string::npos ||
            f.sources.empty())
            continue;
        out.push_back({f.relativePath.substr(kDir.size()), vfs.winnerName(f)});
    }
    std::sort(out.begin(), out.end(), [](const auto& a, const auto& b) { return toLower(a.dll) < toLower(b.dll); });
    return out;
}

std::vector<InstalledDll> dllsF4seDidNotSee(const std::vector<InstalledDll>& installed, std::string_view f4seLogText)
{
    const std::string log = toLower(std::string(f4seLogText));
    // Only a log that lists plugins can say one is missing (F4SE writes one at every start).
    if (log.find("loaded correctly") == std::string::npos)
        return {};
    std::vector<InstalledDll> out;
    for (const auto& d : installed)
        if (log.find(toLower(d.dll)) == std::string::npos)
            out.push_back(d);
    return out;
}

std::vector<ModWithoutDll> modsMissingTheirDll(const std::vector<PapyrusUnboundNatives>& unbound,
                                               const std::vector<InstalledDll>& installed,
                                               const std::map<std::string, std::vector<std::string>>& activePluginsByMod)
{
    std::vector<ModWithoutDll> out;
    for (const auto& u : unbound) {
        if (u.mod.empty())
            continue;
        const auto plugins = activePluginsByMod.find(u.mod);
        if (plugins == activePluginsByMod.end() || plugins->second.empty())
            continue;
        if (std::any_of(installed.begin(), installed.end(), [&](const InstalledDll& d) { return d.mod == u.mod; }))
            continue; // it has a DLL: f4se.log says whether it loaded
        auto it = std::find_if(out.begin(), out.end(), [&](const ModWithoutDll& m) { return m.mod == u.mod; });
        if (it == out.end()) {
            out.push_back({u.mod, plugins->second, {}, 0});
            it = out.end() - 1;
        }
        if (!u.script.empty())
            it->scripts.push_back(u.script);
        it->calls += u.calls;
    }
    return out;
}

LastSessionFiles defaultLastSessionFiles()
{
    LastSessionFiles f;
    const fs::path docs = platform::fallout4DocumentsDir();
    f.f4seLog = defaultF4seLog();
    f.papyrusLog = defaultPapyrusLog();
    f.crashFolder = docs / "F4SE";
    f.dumpDiverFolder = defaultDumpDiverFolder();
    f.recorderFolder = defaultRecorderFolder();
    f.historyFile = defaultSessionHistoryFile();
    return f;
}

std::string lastSessionSummary(const LastSessionFiles& files, const ScriptOwner& scriptOwner)
{
    // When the session started: f4se.log's first line (it is rewritten at every start), else the Papyrus log's
    // first line, else the Load Monitor's "Started:" line.
    const long long f4seTime = fileTime(files.f4seLog);
    const std::string f4seText = f4seTime >= 0 ? slurp(files.f4seLog) : std::string();
    const long long f4seUnix = f4seStartTime(f4seText);
    const long long f4seStart = f4seUnix >= 0 ? localSeconds(static_cast<std::time_t>(f4seUnix)) : -1;
    const long long papyrusTime = fileTime(files.papyrusLog);
    LoadMonitorReading lm;
    const long long lmTime = fileTime(files.loadMonitorLog);
    if (lmTime >= 0)
        lm = readLoadMonitorFile(files.loadMonitorLog);
    const long long papyrusBegan = papyrusTime >= 0 ? papyrusStart(files.papyrusLog) : -1;
    long long start = f4seStart;
    bool startKnown = true;
    // The Papyrus log begins minutes after the game at most; one begun much later is of a game started since
    // without F4SE.
    if (papyrusBegan > start + 3600 && start >= 0)
        start = papyrusBegan;
    // f4se.log says nothing: the Papyrus log's start, unless that log was not written any more by then (logging
    // turned off since, so it is an earlier session's).
    if (start < 0 && (f4seTime < 0 || papyrusTime >= f4seTime - 1800))
        start = papyrusBegan;
    if (start < 0 && lmTime >= 0)
        start = parseStamp(lm.started);
    if (start < 0 && f4seTime >= 0) {
        start = f4seTime - 6 * 3600; // no start written: logs up to six hours before f4se.log's last write
        startKnown = false;
    }
    // A log of this session is written after its start (a minute's slack for clocks and file systems).
    auto inSession = [&](long long t) { return t >= 0 && (start < 0 || t >= start - 60); };

    std::string head, findings, earlier, next;
    std::vector<std::string> readWith;
    auto finding = [&](const std::string& text) { findings += "- " + text + "\n"; };

    if (start >= 0 && !startKnown)
        head = "The last game session was around " + stampText(f4seTime) + " (f4se.log's time; no log says when it "
               "started).\n";
    else if (start >= 0)
        head = "The last game session started " + stampText(start) + ".\n";
    else
        head = "No log says when the last game session started (f4se.log and Papyrus.0.log were not found).\n";

    // ---- How it ended ------------------------------------------------------------------------------
    const fs::path crash = files.crashFolder.empty() ? fs::path() : newestCrashLog(files.crashFolder);
    const long long crashTime = fileTime(crash);
    const bool crashed = inSession(crashTime);
    const fs::path dd = files.dumpDiverFolder.empty() ? fs::path() : dumpDiverReportNear(files.dumpDiverFolder, 0);
    const long long ddTime = fileTime(dd);
    const bool ddInSession = inSession(ddTime);
    const bool lmInSession = inSession(lmTime);
    std::string ending;
    SessionSnapshot snap;
    snap.start = start;
    snap.papyrusRead = snap.monitorRead = false; // until this session's logs are read
    snap.crashed = crashed;
    std::string crashModule;
    if (crashed) {
        const auto report = translateCrashLog(slurp(crash), {}, {}, {});
        crashModule = report.crashModule;
        ending = "It crashed at " + stampText(crashTime) + " (" + pathToUtf8(crash.filename()) + ")";
        if (!report.crashModule.empty())
            ending += ", in " + report.crashModule +
                      (report.crashFunction.empty() ? "" : " (the game's " + report.crashFunction + ")");
        ending += ".";
        if (report.loadingSave)
            ending += " A save was loading" + (report.saveName.empty() ? std::string() : " (" + report.saveName + ")") + ".";
        readWith.push_back("Read Crash Log: the crash log with the mods behind the records it names");
    } else if (lmInSession) {
        ending = loadMonitorEnding(lm);
    } else if (ddInSession) {
        ending = "Dump Diver captured the game at " + stampText(ddTime) + ".";
    } else if (start >= 0) {
        ending = "No crash log was written in it.";
    }
    if (!ending.empty())
        head += ending + "\n";
    else if (crashTime >= 0)
        earlier += "- The newest crash log, " + pathToUtf8(crash.filename()) + " (" + stampText(crashTime) +
                   "), is from an earlier session.\n";

    // Dump Diver (an optional mod): only when it wrote a report in this session.
    if (ddInSession) {
        const auto r = readDumpDiverFile(dd);
        if (r.recognised) {
            if (!r.verdictTitle.empty())
                finding("Dump Diver: " + r.verdictTitle + (r.verdictSummary.empty() ? "" : ": " + r.verdictSummary));
            for (const auto& c : r.deviceCreators)
                finding("Dump Diver: " + c.module + (c.mod.empty() ? "" : " (" + c.mod + ")") + " called " + c.call +
                        " on thread " + std::to_string(c.thread) +
                        (c.fromF4seMessage ? ", from an F4SE message listener" : "") +
                        ". A mod creating its own Direct3D device can crash the game's renderer.");
            if (!crashed) // with a crash log, Read Crash Log reads Dump Diver's report of the same crash too
                readWith.push_back("Read Crash Log: Dump Diver's report (" + pathToUtf8(dd.filename()) + ")");
        }
    }

    // No Dump Diver: a crash in Windows or the graphics driver, where a crash logger names no mod, suggests it.
    if (crashed && !ddInSession)
        if (const auto hint = dumpDiverHint(crashModule, files.dumpDiverFolder.empty() ||
                                                            dumpDiverInstalled(files.dumpDiverFolder));
            !hint.empty())
            finding(trim(hint));

    // ---- The Load Monitor (optional) ----------------------------------------------------------------
    if (lmInSession) {
        snap.monitorRead = true;
        snap.hangs = lm.hangs.size();
        snap.refusedSaves = lm.failedLoads.size();
        snap.mainMenuSeconds = mainMenuAt(lm);
        if (crashed)
            finding("Load Monitor: " + loadMonitorEnding(lm));
        for (const auto& h : lm.hangs)
            finding("Load Monitor: the game stopped responding for " + std::to_string(h.ms / 1000) + " s" +
                    (h.stage.empty() ? "" : " during \"" + h.stage + "\"") +
                    (h.verdict.empty() ? "" : ": " + h.verdict));
        for (const auto& f : lm.failedLoads)
            finding("Load Monitor: the game refused to load the save " + (f.save.empty() ? "?" : f.save) +
                    (f.loadedAfter ? " (it loaded on a later try)" : "") +
                    ". Check a Save… (or Check Refused Save in the reading) says what it needs.");
        if (!lm.warnings.empty())
            finding("Load Monitor: " + lm.warnings.back());
        readWith.push_back("Read Load Monitor Log: the stages, silences and memory");
    } else if (lmTime >= 0) {
        earlier += "- The Load Monitor's newest log (" + stampText(lmTime) + ") is from an earlier session.\n";
    }

    // ---- F4SE plugins -----------------------------------------------------------------------------
    if (f4seTime >= 0) {
        std::vector<std::string> failed;
        for (const auto& p : f4sePluginProblems(f4seText, files.gameVersion))
            if (!p.notPlugin) {
                failed.push_back(p.dll + " (" + p.cause + ")");
                snap.failedPlugins.push_back(p.dll);
            }
        std::vector<std::string> unseen;
        for (const auto& d : dllsF4seDidNotSee(files.installedDlls, f4seText))
            unseen.push_back(d.dll + " (" + d.mod + ")");
        if (!unseen.empty())
            finding("F4SE did not see " + join(unseen, ", ") + " at the last start: not deployed then, installed "
                    "since, or the game was started without F4SE.");
        if (!failed.empty())
            finding("F4SE did not load " + std::to_string(failed.size()) + " plugin" + (failed.size() == 1 ? "" : "s") +
                    ": " + join(failed, "; ") + ".");
    }

    // ---- Papyrus ----------------------------------------------------------------------------------
    if (papyrusTime >= 0 && !inSession(papyrusTime)) {
        earlier += "- Papyrus.0.log (" + stampText(papyrusTime) + ") is from an earlier session: Papyrus logging was "
                   "off in this one (fine for normal play).\n";
    } else if (papyrusTime >= 0) {
        std::error_code ec;
        snap.papyrusRead = true;
        const uint64_t size = fs::file_size(files.papyrusLog, ec);
        const auto r = translatePapyrusLog(readLogPart(files.papyrusLog, true, 8ull << 20), {}, {}, {}, scriptOwner);
        snap.papyrusErrors = r.errors;
        snap.papyrusMb = ec ? 0 : size_t(size >> 20);
        for (const auto& u : r.unbound)
            if (!u.script.empty())
                snap.unboundScripts.push_back(u.script);
        for (const auto& m : modsMissingTheirDll(r.unbound, files.installedDlls, files.activePluginsByMod))
            finding("Mod without its DLL: " + m.mod + " installs no F4SE plugin, but its plugin" +
                    (m.plugins.size() == 1 ? " " : "s ") + join(m.plugins, ", ") + (m.plugins.size() == 1 ? " is" : " are") +
                    " on and its scripts (" + join(m.scripts, ", ") + ") called functions its DLL would provide " +
                    std::to_string(m.calls) + " times. Reinstall the DLL, or turn the plugin off too.");
        for (size_t i = 0; i < r.unbound.size() && i < 3; ++i) {
            const auto& u = r.unbound[i];
            finding("Papyrus: " + (u.script.empty() ? std::string("a script") : u.script) +
                    (u.mod.empty() ? "" : " (" + u.mod + ")") + " called functions no loaded F4SE plugin provides " +
                    std::to_string(u.calls) + " times: its mod's DLL is missing, did not load, or is for another "
                    "game version.");
        }
        for (const auto& n : r.noisy)
            if (std::none_of(r.unbound.begin(), r.unbound.end(), [&](const auto& u) { return u.script == n.script; }))
                finding("Papyrus: " + n.script + (n.mod.empty() ? "" : " (" + n.mod + ")") + " wrote " +
                        std::to_string(n.lines) + " error lines.");
        if (!ec && size >= (25ull << 20))
            finding("Papyrus: the log is " + std::to_string(size >> 20) + " MB; a log this large usually means a "
                    "script erroring all the time.");
        if (r.recognised)
            readWith.push_back("Read Papyrus Log: " + std::to_string(r.errors) + " errors, the mods behind the "
                               "records they name; Check Startup: the start-up quests");
    }

    // ---- The Diagnostic Recorder (optional) ------------------------------------------------------------
    if (!files.recorderFolder.empty()) {
        const fs::path rec = newestSession(files.recorderFolder);
        const long long recTime = fileTime(rec);
        if (inSession(recTime)) {
            size_t shown = 0;
            for (const auto& f : analyse(loadRecorderLog(rec)))
                if (f.severity != FindingSeverity::Info && shown++ < 4)
                    finding("Diagnostic Recorder: " + f.title + (f.cause.empty() ? "" : ": " + f.cause));
            readWith.push_back("Open Newest Log (Diagnostic Recorder): how the session went, message by message");
        } else if (recTime >= 0) {
            earlier += "- The Diagnostic Recorder's newest log (" + stampText(recTime) + ") is from an earlier "
                       "session.\n";
        }
    }

    std::string out = "Last session\n\n" + head + "\n";
    if (!findings.empty())
        out += "What its logs point at:\n" + findings;
    else if (start >= 0)
        out += "Nothing in its logs points at a problem.\n";
    if (!readWith.empty()) {
        out += "\nRead in full (Diagnostics):\n";
        for (const auto& r : readWith)
            out += "- " + r + "\n";
    }
    if (!earlier.empty())
        out += "\nLeft out:\n" + earlier;
    // Against the session summarised before this one.
    if (!files.historyFile.empty() && start >= 0) {
        const auto history = readSessionHistory(files.historyFile);
        const SessionSnapshot* before = nullptr;
        for (const auto& h : history)
            if (h.start < start - 60)
                before = &h;
        if (before) {
            const auto changes = compareSessions(*before, snap);
            out += "\nSince the session before (" + stampText(before->start) + "):\n";
            if (changes.empty())
                out += "- Nothing this summary tracks changed.\n";
            for (const auto& c : changes)
                out += "- " + c + "\n";
        }
        if (files.recordHistory)
            recordSession(files.historyFile, snap);
    }
    return out;
}

} // namespace fo4mx::diagnostics
