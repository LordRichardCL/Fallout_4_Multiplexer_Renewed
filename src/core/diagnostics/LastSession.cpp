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
#include <cstdio>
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

LastSessionFiles defaultLastSessionFiles()
{
    LastSessionFiles f;
    const fs::path docs = platform::fallout4DocumentsDir();
    f.f4seLog = defaultF4seLog();
    f.papyrusLog = defaultPapyrusLog();
    f.crashFolder = docs / "F4SE";
    f.dumpDiverFolder = defaultDumpDiverFolder();
    f.recorderFolder = defaultRecorderFolder();
    return f;
}

std::string lastSessionSummary(const LastSessionFiles& files, const ScriptOwner& scriptOwner)
{
    // When the session started: the Papyrus log's first line, else the Load Monitor's "Started:" line, else
    // f4se.log's time (rewritten at every start, its last write is during the session).
    const long long f4seTime = fileTime(files.f4seLog);
    const long long papyrusTime = fileTime(files.papyrusLog);
    LoadMonitorReading lm;
    const long long lmTime = fileTime(files.loadMonitorLog);
    if (lmTime >= 0)
        lm = readLoadMonitorFile(files.loadMonitorLog);
    long long start = papyrusTime >= 0 ? papyrusStart(files.papyrusLog) : -1;
    if (start < 0 && lmTime >= 0)
        start = parseStamp(lm.started);
    if (start < 0 && f4seTime >= 0)
        start = f4seTime - 6 * 3600; // no start written: logs up to six hours before f4se.log's last write
    // A log of this session is written after its start (a minute's slack for clocks and file systems).
    auto inSession = [&](long long t) { return t >= 0 && (start < 0 || t >= start - 60); };

    std::string head, findings, earlier, next;
    std::vector<std::string> readWith;
    auto finding = [&](const std::string& text) { findings += "- " + text + "\n"; };

    if (start >= 0)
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
    if (crashed) {
        const auto report = translateCrashLog(slurp(crash), {}, {}, {});
        ending = "It crashed at " + stampText(crashTime) + " (" + pathToUtf8(crash.filename()) + ")";
        if (!report.crashModule.empty())
            ending += ", in " + report.crashModule;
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

    // ---- The Load Monitor (optional) ----------------------------------------------------------------
    if (lmInSession) {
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
        for (const auto& p : f4sePluginProblems(slurp(files.f4seLog), files.gameVersion))
            if (!p.notPlugin)
                failed.push_back(p.dll + " (" + p.cause + ")");
        if (!failed.empty())
            finding("F4SE did not load " + std::to_string(failed.size()) + " plugin" + (failed.size() == 1 ? "" : "s") +
                    ": " + join(failed, "; ") + ".");
    }

    // ---- Papyrus ----------------------------------------------------------------------------------
    if (papyrusTime >= 0) {
        std::error_code ec;
        const uint64_t size = fs::file_size(files.papyrusLog, ec);
        const auto r = translatePapyrusLog(readLogPart(files.papyrusLog, true, 8ull << 20), {}, {}, {}, scriptOwner);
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
    out += findings.empty() ? "Nothing in its logs points at a problem.\n" : "What its logs point at:\n" + findings;
    if (!readWith.empty()) {
        out += "\nRead in full (Diagnostics):\n";
        for (const auto& r : readWith)
            out += "- " + r + "\n";
    }
    if (!earlier.empty())
        out += "\nLeft out:\n" + earlier;
    return out;
}

} // namespace fo4mx::diagnostics
