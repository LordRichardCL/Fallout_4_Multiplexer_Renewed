#include "diagnostics/LoadMonitorLog.hpp"

#include "engine/BuildHistory.hpp"
#include "engine/CompilationEngine.hpp"
#include "util/Platform.hpp"
#include "vfs/GameInstall.hpp"
#include "vfs/VirtualFileSystem.hpp"
#include "util/Text.hpp"
#include "util/Zip.hpp"
#include "util/FileTransaction.hpp"

#include <algorithm>
#include <cctype>
#include <map>
#include <cstdio>
#include <ctime>
#include <fstream>
#include <sstream>

namespace fo4mx::diagnostics {

namespace fs = std::filesystem;

const std::vector<std::string>& oldLoadMonitorEditions()
{
    static const std::vector<std::string> kOld = {"MultiplexerLoadMonitorExclusiveFS.dll",
                                                  "MultiplexerLoadMonitorMemory.dll",
                                                  "MultiplexerLoadMonitorMemoryExclusiveFS.dll"};
    return kOld;
}

std::vector<InstalledLoadMonitor> installedLoadMonitors(const VirtualFileSystem& vfs)
{
    std::vector<InstalledLoadMonitor> out;
    std::vector<std::string> names{kLoadMonitorDll};
    for (const auto& o : oldLoadMonitorEditions())
        names.push_back(o);
    for (const auto& name : names) {
        const auto* f = vfs.find("f4se\\plugins\\" + toLower(name));
        if (!f)
            continue;
        for (size_t i = 0; i < f->sources.size(); ++i) {
            InstalledLoadMonitor m;
            m.dll = name;
            m.file = vfs.physicalPath(*f, i);
            m.source = vfs.roots()[f->sources[i]].name;
            m.old = name != kLoadMonitorDll;
            m.winner = i + 1 == f->sources.size();
            out.push_back(std::move(m));
        }
    }
    return out;
}

std::vector<fs::path> loadMonitorFolders(const ResolvedInstall* install, const std::vector<InstalledLoadMonitor>& installed)
{
    std::vector<fs::path> out;
    auto add = [&](const fs::path& p) {
        if (!p.empty() && std::find(out.begin(), out.end(), p) == out.end())
            out.push_back(p);
    };
    if (install) {
        add(install->dataPath / "F4SE" / "Plugins");
        if (!install->overwritePath.empty())
            add(install->overwritePath / "F4SE" / "Plugins");
    }
    for (const auto& m : installed)
        if (!m.old)
            add(m.file.parent_path());
    if (const auto docs = platform::fallout4DocumentsDir(); !docs.empty())
        add(docs / "F4SE");
    return out;
}

OutputSources outputSources(const std::vector<FormMapping>& formMap)
{
    std::map<std::string, std::map<std::string, size_t>> counts;
    for (const auto& m : formMap)
        if (!m.outputPlugin.empty())
            ++counts[toLower(m.outputPlugin)][m.sourcePlugin];
    OutputSources out;
    for (auto& [output, bySource] : counts) {
        auto& v = out[output];
        v.assign(bySource.begin(), bySource.end());
        std::stable_sort(v.begin(), v.end(), [](const auto& a, const auto& b) { return a.second > b.second; });
    }
    return out;
}

LoadMonitorFiles findLoadMonitorFiles(const std::vector<fs::path>& folders)
{
    LoadMonitorFiles out;
    std::error_code ec;
    fs::file_time_type newest{};
    for (const auto& dir : folders) {
        if (dir.empty() || !fs::is_directory(dir, ec))
            continue;
        const auto log = dir / kLoadMonitorLog;
        if (fs::is_regular_file(log, ec)) {
            const auto t = fs::last_write_time(log, ec);
            if (out.log.empty() || t > newest) {
                out.log = log;
                newest = t;
                if (fs::is_regular_file(dir / loadmon::kLoadTimesFile, ec))
                    out.loadTimes = dir / loadmon::kLoadTimesFile;
            }
        }
        if (out.loadTimes.empty() && fs::is_regular_file(dir / loadmon::kLoadTimesFile, ec))
            out.loadTimes = dir / loadmon::kLoadTimesFile;
        for (const auto& old : oldLoadMonitorEditions()) {
            auto l = dir / (old.substr(0, old.size() - 4) + ".log");
            if (fs::is_regular_file(l, ec))
                out.oldEditionLogs.push_back(l);
        }
        const auto kept = dir / loadmon::kKeptLogsFolder;
        for (auto it = fs::directory_iterator(kept, ec); !ec && it != fs::directory_iterator(); it.increment(ec)) {
            const auto name = it->path().filename().string();
            if (it->is_regular_file(ec) && name.rfind("MultiplexerLoadMonitor ", 0) == 0 && iendsWith(name, ".log"))
                out.keptLogs.push_back(it->path());
        }
    }
    // Their names hold the time, so they sort newest first by name.
    std::sort(out.keptLogs.begin(), out.keptLogs.end(),
              [](const fs::path& a, const fs::path& b) { return a.filename().string() > b.filename().string(); });
    return out;
}

long long parseDuration(std::string_view t)
{
    auto num = [&](size_t& i) {
        long long v = 0;
        bool any = false;
        while (i < t.size() && t[i] >= '0' && t[i] <= '9') {
            v = v * 10 + (t[i] - '0');
            ++i;
            any = true;
        }
        return any ? v : -1;
    };
    size_t i = 0;
    const long long a = num(i);
    if (a < 0)
        return -1;
    if (t.substr(i, 1) == ".") { // "12.3 s"
        ++i;
        const long long tenth = num(i);
        return t.substr(i, 2) == " s" ? a * 1000 + std::max(0LL, tenth) * 100 : -1;
    }
    if (t.substr(i, 5) == " min ") { // "4 min 05 s"
        i += 5;
        const long long b = num(i);
        return b >= 0 && t.substr(i, 2) == " s" ? a * 60000 + b * 1000 : -1;
    }
    if (t.substr(i, 3) == " h ") { // "1 h 02 min"
        i += 3;
        const long long b = num(i);
        return b >= 0 && t.substr(i, 4) == " min" ? a * 3600000 + b * 60000 : -1;
    }
    return -1;
}

namespace {

// "[14:10:05.123 +  12.345s] text": the seconds since the monitor loaded, and the text.
bool splitLine(std::string_view line, double& at, std::string_view& text)
{
    if (line.size() < 20 || line[0] != '[')
        return false;
    const size_t plus = line.find('+');
    const size_t close = line.find("s] ");
    if (plus == std::string_view::npos || close == std::string_view::npos || plus > close)
        return false;
    std::string number(line.substr(plus + 1, close - plus - 1));
    number.erase(std::remove(number.begin(), number.end(), ' '), number.end());
    try {
        at = std::stod(number);
    } catch (...) {
        return false;
    }
    text = line.substr(close + 3);
    return true;
}

// The text between `key` and the next ". " (or the end).
std::string field(std::string_view text, std::string_view key, std::string_view end = ". ")
{
    const size_t at = text.find(key);
    if (at == std::string_view::npos)
        return {};
    const size_t from = at + key.size();
    const size_t to = text.find(end, from);
    return std::string(text.substr(from, to == std::string_view::npos ? std::string_view::npos : to - from));
}

std::string seconds(double s)
{
    char buf[32];
    std::snprintf(buf, sizeof(buf), "+%.1f s", s);
    return buf;
}

// Thread samples (any version): "Threads using CPU ...: thread 12 (main) 98%, thread 40 40%; main thread 98%"
// and "  thread 12 (main) is at: <stack>". A 0.8 log adds "Reading: <verdict> (...)".
struct Samples {
    std::string busiestTid;
    int busiestPercent = -1;
    std::map<std::string, std::string> stacks;
    void threads(std::string_view text)
    {
        busiestTid.clear();
        busiestPercent = 0;
        stacks.clear();
        const size_t colon = text.find("one core):");
        if (colon == std::string_view::npos)
            return;
        const std::string_view rest = text.substr(colon + 10);
        const size_t t = rest.find("thread ");
        if (t == std::string_view::npos)
            return;
        size_t i = t + 7;
        while (i < rest.size() && rest[i] >= '0' && rest[i] <= '9')
            busiestTid += rest[i++];
        const size_t pct = rest.find('%', i);
        if (pct == std::string_view::npos)
            return;
        size_t b = pct;
        while (b > 0 && rest[b - 1] >= '0' && rest[b - 1] <= '9')
            --b;
        if (b < pct)
            busiestPercent = std::stoi(std::string(rest.substr(b, pct - b)));
    }
    void stack(std::string_view text)
    {
        const size_t is = text.find(" is at: ");
        std::string tid;
        for (size_t i = text.find("thread ") + 7; i < text.size() && text[i] >= '0' && text[i] <= '9'; ++i)
            tid += text[i];
        stacks[tid] = std::string(text.substr(is + 8));
    }
    std::string verdict() const
    {
        if (busiestPercent < 0)
            return {};
        loadmon::ThreadReading r;
        r.busiestPercent = busiestPercent;
        if (const auto it = stacks.find(busiestTid); it != stacks.end())
            loadmon::readStack(r, it->second);
        return loadmon::silenceVerdict(r);
    }
};

std::string withSources(const std::string& plugin, const OutputSources* sources)
{
    if (!sources || plugin.empty())
        return plugin;
    const auto it = sources->find(toLower(plugin));
    if (it == sources->end() || it->second.empty())
        return plugin;
    size_t total = 0;
    for (const auto& [_, n] : it->second)
        total += n;
    std::string s = plugin + " (an output of this app: " + formatCount(total) + " records, most from ";
    for (size_t i = 0; i < it->second.size() && i < 3; ++i)
        s += (i ? ", " : "") + it->second[i].first + " " + formatCount(it->second[i].second);
    if (it->second.size() > 3)
        s += ", and " + std::to_string(it->second.size() - 3) + " more plugins";
    return s + ")";
}

// "Reading X.esp (1.0 MB of 2.0 MB read so far)" / "Opened plugin X.esp": the file name in it.
std::string observedPlugin(const std::string& observed)
{
    for (const char* prefix : {"Reading ", "Opened plugin "}) {
        if (observed.rfind(prefix, 0) != 0)
            continue;
        std::string name = observed.substr(std::string(prefix).size());
        if (const size_t sp = name.find(" ("); sp != std::string::npos)
            name.resize(sp);
        if (iendsWith(name, ".esp") || iendsWith(name, ".esm") || iendsWith(name, ".esl"))
            return name;
    }
    return {};
}

} // namespace

namespace {

// "Reads in the last 5 s: A.esp 12.0 MB, Textures.ba2 3.0 MB (+2 more files)": the window and the plugin
// read most in it (files are listed most read first).
bool readsLine(std::string_view t, long long& windowMs, std::string& plugin)
{
    const size_t s = t.find(" s: ");
    if (s == std::string_view::npos || s < 18)
        return false;
    try {
        windowMs = std::stoll(std::string(t.substr(18, s - 18))) * 1000;
    } catch (...) {
        return false;
    }
    std::string_view list = t.substr(s + 4);
    if (const size_t more = list.find(" (+"); more != std::string_view::npos)
        list = list.substr(0, more);
    plugin.clear();
    size_t start = 0;
    while (start < list.size()) {
        size_t end = list.find(", ", start);
        if (end == std::string_view::npos)
            end = list.size();
        std::string entry(list.substr(start, end - start));
        start = end + 2;
        // "<name> <number> MB": drop the last two words.
        for (int i = 0; i < 2; ++i)
            if (const size_t sp = entry.rfind(' '); sp != std::string::npos)
                entry.resize(sp);
        if (iendsWith(entry, ".esp") || iendsWith(entry, ".esm") || iendsWith(entry, ".esl")) {
            plugin = entry;
            return true;
        }
    }
    return true;
}

} // namespace

bool worldFileCell(std::string_view path, WorldFileCell& out)
{
    std::string p(path);
    std::replace(p.begin(), p.end(), '/', '\\');
    const std::string low = toLower(p);
    auto hex8At = [&](size_t at) {
        if (at + 8 > low.size())
            return false;
        for (size_t i = at; i < at + 8; ++i)
            if (!std::isxdigit(static_cast<unsigned char>(low[i])))
                return false;
        return true;
    };
    // The last "\meshes\precombined\" or "\vis\" (or one at the start), then "<plugin>\<file>".
    for (const bool previs : {false, true}) {
        const std::string key = previs ? "vis\\" : "meshes\\precombined\\";
        size_t at = std::string::npos;
        for (size_t from = 0;;) {
            const size_t f = low.find(key, from);
            if (f == std::string::npos)
                break;
            if (f == 0 || low[f - 1] == '\\')
                at = f;
            from = f + 1;
        }
        if (at == std::string::npos)
            continue;
        const size_t pluginAt = at + key.size();
        const size_t slash = low.find('\\', pluginAt);
        if (slash == std::string::npos || slash == pluginAt || low.find('\\', slash + 1) != std::string::npos)
            continue;
        const std::string plugin = p.substr(pluginAt, slash - pluginAt);
        const std::string lowPlugin = low.substr(pluginAt, slash - pluginAt);
        if (!iendsWith(lowPlugin, ".esp") && !iendsWith(lowPlugin, ".esm") && !iendsWith(lowPlugin, ".esl"))
            continue;
        const size_t file = slash + 1;
        if (!hex8At(file))
            continue;
        const std::string rest = low.substr(file + 8);
        if (previs ? rest != ".uvd" : (rest.empty() || rest[0] != '_' || !iendsWith(rest, ".nif")))
            continue;
        out.plugin = plugin;
        out.cell = p.substr(file, 8);
        for (auto& c : out.cell)
            c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
        out.previs = previs;
        return true;
    }
    return false;
}

LoadMonitorReading readLoadMonitorLog(std::string_view text)
{
    // The cell of each loose precombined mesh or previs file seen opened, by its file name (lower case): the
    // silence notes name only the file.
    std::map<std::string, WorldFileCell> cellOfFile;
    std::map<std::string, size_t> cellIndex; // "plugin|cell" (lower case) -> r.cellFiles
    LoadMonitorReading r;
    Samples samples;
    std::map<std::string, LoadMonitorReading::PluginTime> byPlugin; // lower-case name
    auto pluginTime = [&](const std::string& name) -> LoadMonitorReading::PluginTime& {
        auto& p = byPlugin[toLower(name)];
        if (p.name.empty())
            p.name = name;
        return p;
    };
    bool inSilence = false, inHang = false;
    auto lastVerdictTarget = [&]() -> std::string* {
        if (inHang && !r.hangs.empty())
            return &r.hangs.back().verdict;
        if (inSilence && !r.silences.empty())
            return &r.silences.back().verdict;
        return nullptr;
    };
    auto settleSamples = [&] {
        if (auto* target = lastVerdictTarget(); target && target->empty())
            *target = samples.verdict();
    };
    size_t start = 0;
    while (start <= text.size()) {
        size_t end = text.find('\n', start);
        if (end == std::string_view::npos)
            end = text.size();
        std::string_view line = text.substr(start, end - start);
        start = end + 1;
        if (!line.empty() && line.back() == '\r')
            line.remove_suffix(1);
        double at = 0;
        std::string_view t;
        if (!splitLine(line, at, t))
            continue;
        r.lastLineAt = at;
        if (t.rfind("Fallout 4 Multiplexer Load Monitor ", 0) == 0) {
            const auto rest = t.substr(35);
            r.version = std::string(rest.substr(0, rest.find_first_of(" :")));
            r.game = field(t, "(", ", thread");
            if (t.find("staying off") != std::string_view::npos) {
                r.stayedOff = true;
                r.stayedOffLine = std::string(t);
            }
        } else if (t.rfind("Stage: ", 0) == 0) {
            settleSamples();
            if (inSilence && !r.silences.empty())
                r.silences.back().ended = true; // a stage began: the game was seen again
            inSilence = false;
            const size_t bar = t.find(" | ");
            r.stages.push_back({std::string(t.substr(7, bar == std::string_view::npos ? std::string_view::npos : bar - 7)),
                                at, bar == std::string_view::npos ? std::string() : std::string(t.substr(bar + 3))});
            if (r.stages.back().name == "Main menu reached")
                r.mainMenu = true;
            if (r.stages.back().name == "Save loaded")
                r.saveLoaded = true;
        } else if (t.rfind("No observed activity for ", 0) == 0) {
            settleSamples();
            const long long ms = parseDuration(t.substr(25));
            LoadMonitorReading::Silence s;
            s.at = at;
            s.ms = ms;
            s.stage = field(t, "Stage: ", " (for ");
            s.lastObserved = field(t, "Last observed: ");
            s.lastPlugin = field(t, "Last plugin: ");
            s.lastArchive = field(t, "Last archive: ");
            if (s.lastObserved.rfind("Opened loose file ", 0) == 0) {
                const auto it = cellOfFile.find(toLower(s.lastObserved.substr(18)));
                if (it != cellOfFile.end()) {
                    s.cellPlugin = it->second.plugin;
                    s.cell = it->second.cell;
                    s.cellPrevis = it->second.previs;
                }
            }
            // A later note about the same silence: the stage and last item are the same, the time longer.
            if (inSilence && !r.silences.empty() && !r.silences.back().ended &&
                r.silences.back().lastObserved == s.lastObserved && r.silences.back().stage == s.stage) {
                r.silences.back().ms = std::max(r.silences.back().ms, ms);
                r.silences.back().verdict.clear(); // the newest samples say more
            } else {
                r.silences.push_back(std::move(s));
            }
            inSilence = true;
            inHang = false;
        } else if (t.rfind("Activity observed again after ", 0) == 0) {
            settleSamples();
            if (!r.silences.empty() && !r.silences.back().ended) {
                const long long ms = parseDuration(t.substr(30));
                r.silences.back().ms = std::max(r.silences.back().ms, ms);
                r.silences.back().ended = true;
            }
            inSilence = false;
        } else if (t.rfind("Game window NOT RESPONDING for ", 0) == 0) {
            settleSamples();
            const long long ms = parseDuration(t.substr(31));
            if (inHang && !r.hangs.empty() && !r.hangs.back().ended) {
                r.hangs.back().ms = std::max(r.hangs.back().ms, ms);
                r.hangs.back().verdict.clear();
            } else {
                LoadMonitorReading::Hang h;
                h.at = at;
                h.ms = ms;
                h.stage = field(t, "Stage: ", " (for ");
                h.lastObserved = field(t, " ago: ");
                r.hangs.push_back(std::move(h));
            }
            inHang = true;
            inSilence = false;
        } else if (t.rfind("Game window responding again after ", 0) == 0) {
            settleSamples();
            if (!r.hangs.empty() && !r.hangs.back().ended) {
                r.hangs.back().ms = std::max(r.hangs.back().ms, parseDuration(t.substr(36)));
                r.hangs.back().ended = true;
            }
            inHang = false;
        } else if (t.rfind("Reads in the last ", 0) == 0) {
            long long windowMs = 0;
            std::string plugin;
            if (readsLine(t, windowMs, plugin) && !plugin.empty()) {
                auto& p = pluginTime(plugin);
                p.readMs += windowMs;
                ++p.windows;
            }
        } else if (t.rfind("Threads using CPU", 0) == 0) {
            samples.threads(t);
        } else if (t.rfind("  thread ", 0) == 0 && t.find(" is at: ") != std::string_view::npos) {
            samples.stack(t);
        } else if (t.rfind("Reading: ", 0) == 0) {
            if (auto* target = lastVerdictTarget()) {
                std::string v(t.substr(9));
                if (const size_t cut = v.find(" (a guess"); cut != std::string::npos)
                    v.resize(cut);
                *target = v;
            }
            samples.busiestPercent = -1;
        } else if (t.rfind("Committed memory ", 0) == 0) {
            if (inSilence && !r.silences.empty()) {
                std::string m(t);
                if (const size_t cut = m.find(": the game"); cut != std::string::npos)
                    m.resize(cut);
                r.silences.back().memory = m;
            }
        } else if (t.rfind("Still running.", 0) == 0) {
            settleSamples();
            ++r.heartbeats;
            r.lastHeartbeatAt = at;
        } else if (t.rfind("Monitor unloading", 0) == 0) {
            r.unloaded = true;
        } else if (t.rfind("Opened loose file ", 0) == 0) {
            std::string path(t.substr(18));
            if (const size_t cut = path.rfind(" ("); cut != std::string::npos)
                path.resize(cut);
            WorldFileCell c;
            if (worldFileCell(path, c)) {
                const size_t slash = path.find_last_of("\\/");
                cellOfFile[toLower(slash == std::string::npos ? path : path.substr(slash + 1))] = c;
                const std::string key = toLower(c.plugin) + "|" + c.cell;
                auto [it, added] = cellIndex.emplace(key, r.cellFiles.size());
                if (added)
                    r.cellFiles.push_back({c.plugin, c.cell, 0, false});
                auto& cf = r.cellFiles[it->second];
                r.lastCellFile = it->second;
                if (c.previs)
                    cf.previs = true;
                else
                    ++cf.meshes;
            }
        } else if (t.rfind("Load time: ", 0) == 0) {
            r.loadTimes.emplace_back(t.substr(11));
        } else if (t.rfind("Warning: ", 0) == 0) {
            r.warnings.emplace_back(t.substr(9));
        } else if (t.rfind("Memory growth since the last report", 0) == 0) {
            r.lastGrowth = std::string(t);
        } else if (t.rfind("Memory by stage", 0) == 0) {
            r.lastStagesMemory = std::string(t);
        } else if (t.rfind("At game data ready: ", 0) == 0) {
            r.atDataReady = std::string(t.substr(20));
        } else if (t.rfind("At main menu: ", 0) == 0) {
            r.atMainMenu = std::string(t.substr(14));
        } else if ((t.rfind("Note: ", 0) == 0 && t.find("installed too") != std::string_view::npos) ||
                   (t.rfind("Observing the game's imports", 0) == 0 && t.find("NO") != std::string_view::npos) ||
                   (t.rfind("F4SE interfaces", 0) == 0 && t.find("NO") != std::string_view::npos)) {
            r.notes.emplace_back(t);
        }
    }
    settleSamples();
    // The silences after each plugin (the last one seen when it began).
    for (const auto& sil : r.silences) {
        std::string plugin = observedPlugin(sil.lastObserved);
        if (plugin.empty() && sil.lastPlugin != "(none)")
            plugin = sil.lastPlugin;
        if (plugin.empty())
            continue;
        auto& p = pluginTime(plugin);
        p.quietMs += sil.ms;
        ++p.silences;
    }
    for (auto& [_, p] : byPlugin)
        r.pluginTimes.push_back(std::move(p));
    std::stable_sort(r.pluginTimes.begin(), r.pluginTimes.end(),
                     [](const auto& a, const auto& b) { return a.total() > b.total(); });
    return r;
}

LoadMonitorEnd loadMonitorEndKind(const LoadMonitorReading& r)
{
    if (r.stayedOff)
        return LoadMonitorEnd::StayedOff;
    if (r.unloaded)
        return LoadMonitorEnd::ClosedNormally;
    if (!r.hangs.empty() && !r.hangs.back().ended)
        return LoadMonitorEnd::Hung;
    return LoadMonitorEnd::Crashed;
}

double mainMenuAt(const LoadMonitorReading& r)
{
    for (const auto& s : r.stages)
        if (s.name == "Main menu reached")
            return s.at;
    return -1;
}

std::string loadMonitorEnding(const LoadMonitorReading& r)
{
    if (r.stayedOff)
        return "The Load Monitor stayed off: an older edition is installed too and ran instead (remove it: "
               "Diagnostics > Load Monitor).";
    if (r.unloaded)
        return "The game closed normally.";
    if (!r.hangs.empty() && !r.hangs.back().ended)
        return "The game HUNG: its window stopped responding " + loadmon::duration(r.hangs.back().ms) +
               " before the log ends (then it was ended, from Task Manager or by Alt+F4).";
    const std::string stage = r.stages.empty() ? std::string("starting") : r.stages.back().name;
    if (!r.mainMenu && !r.saveLoaded)
        return "The log ends during the start-up (stage: " + stage +
               ") without the closing line: the game crashed or was ended while starting. Look for a crash log.";
    if (!r.stages.empty() && (r.stages.back().name == "Loading a save" ||
                              r.stages.back().name.rfind("New game", 0) == 0))
        return "The log ends while " + std::string(r.stages.back().name == "Loading a save" ? "loading a save" : "starting a new game") +
               ", without the closing line: the game crashed or was ended during the load. Look for a crash log.";
    return "The log ends without the closing line" +
           std::string(r.heartbeats ? " after an ordinary heartbeat" : "") +
           ": the game crashed (or was ended without hanging first). Look for a crash log from Buffout 4.";
}

std::string formatLoadMonitorReading(const LoadMonitorReading& r, const OutputSources* sources)
{
    std::ostringstream o;
    o << "Load Monitor " << (r.version.empty() ? std::string("(version not found)") : r.version);
    if (!r.game.empty())
        o << " (" << r.game << ")";
    o << "\n\nHow it ended: " << loadMonitorEnding(r) << "\n";
    if (r.stayedOff) {
        o << "\n" << r.stayedOffLine << "\n";
        return o.str();
    }
    if (!r.loadTimes.empty()) {
        o << "\nLoad times:\n";
        for (const auto& l : r.loadTimes)
            o << "  " << l << "\n";
    }
    if (!r.stages.empty()) {
        o << "\nTimeline (seconds since the monitor loaded, and how long each stage lasted):\n";
        for (size_t i = 0; i < r.stages.size(); ++i) {
            const auto& s = r.stages[i];
            const double next = i + 1 < r.stages.size() ? r.stages[i + 1].at : r.lastLineAt;
            o << "  " << seconds(s.at) << "  " << s.name << " (" << loadmon::duration(static_cast<long long>((next - s.at) * 1000))
              << (i + 1 < r.stages.size() ? "" : ", to the end of the log") << ")\n";
        }
    }
    if (!r.pluginTimes.empty()) {
        o << "\nWhere the loading time went, by plugin (the time it was the plugin read most, and the silences "
             "after it):\n";
        for (size_t i = 0; i < r.pluginTimes.size() && i < 10; ++i) {
            const auto& p = r.pluginTimes[i];
            o << "  " << i + 1 << ". " << withSources(p.name, sources) << ": about " << loadmon::duration(p.total());
            std::vector<std::string> parts;
            if (p.windows)
                parts.push_back("read most in " + std::to_string(p.windows) + " of the 5 s summaries");
            if (p.silences)
                parts.push_back(std::to_string(p.silences) + (p.silences == 1 ? " silence" : " silences") +
                                " after it, " + loadmon::duration(p.quietMs));
            if (!parts.empty())
                o << " (" << join(parts, "; ") << ")";
            o << "\n";
        }
        o << "  By time, not proof: most of a plugin's work is done in memory after its file is read, often while "
             "the next file is being read.\n";
    }
    if (!r.silences.empty()) {
        auto sorted = r.silences;
        std::stable_sort(sorted.begin(), sorted.end(), [](const auto& a, const auto& b) { return a.ms > b.ms; });
        long long total = 0;
        for (const auto& s : r.silences)
            total += s.ms;
        o << "\nSilences while loading (no file activity seen), " << r.silences.size() << " in all, "
          << loadmon::duration(total) << "; the longest:\n";
        for (size_t i = 0; i < sorted.size() && i < 5; ++i) {
            const auto& s = sorted[i];
            o << "  " << i + 1 << ". " << loadmon::duration(s.ms) << (s.ended ? "" : " (still silent when the log ends)")
              << " at " << seconds(s.at) << ", stage " << s.stage << ".\n";
            const auto plugin = observedPlugin(s.lastObserved);
            o << "     Last observed: " << (plugin.empty() ? s.lastObserved : withSources(plugin, sources) +
                                                                                   (s.lastObserved.rfind("Reading", 0) == 0
                                                                                        ? " (being read)"
                                                                                        : " (opened)"))
              << "\n";
            if (!s.cell.empty())
                o << "     Cell: " << s.cell << " of " << withSources(s.cellPlugin, sources)
                  << (s.cellPrevis ? " (its previs file, a loose file)" : " (its precombined meshes, loose files)")
                  << ". In xEdit it is the cell of " << s.cellPlugin << " whose FormID ends in " << s.cell.substr(2)
                  << " (the file name has load order 00); Diagnostics -> Check Cells checks its precombines and "
                     "previs against the load order.\n";
            if (!s.lastPlugin.empty() && s.lastPlugin != "(none)" && s.lastPlugin != plugin)
                o << "     Last plugin: " << withSources(s.lastPlugin, sources) << "\n";
            if (!s.verdict.empty())
                o << "     Threads: " << s.verdict << "\n";
            if (!s.memory.empty())
                o << "     Memory: " << s.memory << "\n";
        }
    }
    if (!r.hangs.empty()) {
        o << "\nGame window not responding (after a load):\n";
        for (const auto& h : r.hangs) {
            o << "  " << loadmon::duration(h.ms) << (h.ended ? "" : " (until the log ends)") << " at " << seconds(h.at)
              << ", stage " << h.stage << "; last observed: " << h.lastObserved << "\n";
            if (!h.verdict.empty())
                o << "     Threads: " << h.verdict << "\n";
        }
    }
    if (!r.cellFiles.empty()) {
        // By plugin, most cells first; the cells of the last one opened are what the game was loading last.
        std::map<std::string, std::pair<std::string, size_t>> byPlugin;
        for (const auto& c : r.cellFiles) {
            auto& e = byPlugin[toLower(c.plugin)];
            e.first = c.plugin;
            ++e.second;
        }
        std::vector<std::pair<std::string, size_t>> plugins;
        for (const auto& [k, e] : byPlugin)
            plugins.push_back(e);
        std::stable_sort(plugins.begin(), plugins.end(), [](const auto& a, const auto& b) { return a.second > b.second; });
        const auto& last = r.cellFiles[std::min(r.lastCellFile, r.cellFiles.size() - 1)];
        o << "\nCells with loose precombined meshes or previs files (these override the archives' copies; stale "
             "ones are a common cause of a crash or missing walls as a cell loads): "
          << r.cellFiles.size() << (r.cellFiles.size() == 1 ? " cell" : " cells") << " of " << plugins.size()
          << (plugins.size() == 1 ? " plugin" : " plugins") << ":\n";
        for (size_t i = 0; i < plugins.size() && i < 5; ++i)
            o << "  " << withSources(plugins[i].first, sources) << ": " << plugins[i].second
              << (plugins[i].second == 1 ? " cell" : " cells") << "\n";
        if (plugins.size() > 5)
            o << "  and " << plugins.size() - 5 << " more plugins\n";
        o << "  The last one opened: cell " << last.cell << " of " << last.plugin << " ("
          << (last.meshes ? std::to_string(last.meshes) + (last.meshes == 1 ? " mesh" : " meshes") : std::string())
          << (last.meshes && last.previs ? " and " : "") << (last.previs ? "its previs file" : "") << ").\n";
    }
    if (!r.warnings.empty()) {
        o << "\nMemory warnings:\n";
        for (const auto& w : r.warnings)
            o << "  " << w << "\n";
    }
    if (!r.lastGrowth.empty())
        o << "\n" << r.lastGrowth << "\n";
    if (!r.lastStagesMemory.empty())
        o << r.lastStagesMemory << "\n";
    if (!r.atDataReady.empty())
        o << "\nAt game data ready: " << r.atDataReady << "\n";
    if (!r.notes.empty()) {
        o << "\nNotes:\n";
        for (const auto& n : r.notes)
            o << "  " << n << "\n";
    }
    o << "\nThe last thing observed is where activity stopped being visible, not a confirmed cause: the game does "
         "most of its work in memory, where the monitor sees nothing. The thread readings are a guess from where "
         "the game's threads were. Use them to choose what to test next (for example without that plugin or DLL).\n";
    return o.str();
}

LoadMonitorReading readLoadMonitorFile(const fs::path& log)
{
    std::ifstream in(log, std::ios::binary);
    const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    return readLoadMonitorLog(text);
}

namespace {

struct StageTime {
    std::string name;
    long long ms = 0;
};

std::vector<StageTime> stageTimes(const LoadMonitorReading& r)
{
    std::vector<StageTime> out;
    std::map<std::string, int> seen;
    for (size_t i = 0; i < r.stages.size(); ++i) {
        const auto& s = r.stages[i];
        const double next = i + 1 < r.stages.size() ? r.stages[i + 1].at : r.lastLineAt;
        const int n = ++seen[s.name];
        out.push_back({n > 1 ? s.name + " (" + std::to_string(n) + ")" : s.name,
                       static_cast<long long>((next - s.at) * 1000)});
    }
    return out;
}

std::string change(long long a, long long b)
{
    if (a < 0 || b < 0)
        return "";
    const long long d = b - a;
    std::string s = (d >= 0 ? "+" : "-") + loadmon::duration(d >= 0 ? d : -d);
    if (a >= 1000 && (d >= 1000 || d <= -1000)) {
        const long long pct = d * 100 / a;
        s += " (" + std::string(pct >= 0 ? "+" : "") + std::to_string(pct) + "%)";
    }
    return s;
}

std::string pad(std::string s, size_t width)
{
    if (s.size() < width)
        s.append(width - s.size(), ' ');
    return s;
}

} // namespace

std::string compareLoadMonitorReadings(const LoadMonitorReading& a, const std::string& nameA,
                                       const LoadMonitorReading& b, const std::string& nameB,
                                       const OutputSources* sources)
{
    std::ostringstream o;
    o << "Two Load Monitor sessions compared\n";
    o << "  A: " << nameA << " (" << (a.version.empty() ? "?" : a.version) << "): " << loadMonitorEnding(a) << "\n";
    o << "  B: " << nameB << " (" << (b.version.empty() ? "?" : b.version) << "): " << loadMonitorEnding(b) << "\n";

    const double menuA = mainMenuAt(a), menuB = mainMenuAt(b);
    o << "\nTo the main menu (since the monitor loaded): A "
      << (menuA < 0 ? std::string("not reached") : loadmon::duration(static_cast<long long>(menuA * 1000))) << ", B "
      << (menuB < 0 ? std::string("not reached") : loadmon::duration(static_cast<long long>(menuB * 1000)));
    if (menuA >= 0 && menuB >= 0)
        o << ": " << change(static_cast<long long>(menuA * 1000), static_cast<long long>(menuB * 1000));
    o << "\n";

    const auto sa = stageTimes(a), sb = stageTimes(b);
    std::vector<std::string> names;
    for (const auto* list : {&sa, &sb})
        for (const auto& s : *list)
            if (std::find(names.begin(), names.end(), s.name) == names.end())
                names.push_back(s.name);
    if (!names.empty()) {
        auto find = [](const std::vector<StageTime>& v, const std::string& n) {
            for (const auto& s : v)
                if (s.name == n)
                    return s.ms;
            return -1LL;
        };
        size_t width = 28;
        for (const auto& n : names)
            width = std::max(width, n.size() + 2);
        o << "\n" << pad("Stage", width) << pad("A", 14) << pad("B", 14) << "Change\n";
        for (const auto& n : names) {
            const long long ta = find(sa, n), tb = find(sb, n);
            o << pad(n, width) << pad(ta < 0 ? "-" : loadmon::duration(ta), 14)
              << pad(tb < 0 ? "-" : loadmon::duration(tb), 14) << change(ta, tb) << "\n";
        }
        o << "(The last stage of each runs to the end of its log.)\n";
    }

    auto silenceTotal = [](const LoadMonitorReading& r) {
        long long t = 0;
        for (const auto& s : r.silences)
            t += s.ms;
        return t;
    };
    o << "\nSilences while loading: A " << a.silences.size() << " (" << loadmon::duration(silenceTotal(a)) << "), B "
      << b.silences.size() << " (" << loadmon::duration(silenceTotal(b)) << ")\n";
    // Silences in B after something A never went quiet after.
    std::vector<const LoadMonitorReading::Silence*> fresh;
    for (const auto& s : b.silences) {
        bool known = false;
        for (const auto& x : a.silences)
            known |= x.lastObserved == s.lastObserved || (!s.lastPlugin.empty() && x.lastPlugin == s.lastPlugin);
        if (!known)
            fresh.push_back(&s);
    }
    std::stable_sort(fresh.begin(), fresh.end(), [](const auto* x, const auto* y) { return x->ms > y->ms; });
    if (!fresh.empty()) {
        o << "New in B (A was not quiet there):\n";
        for (size_t i = 0; i < fresh.size() && i < 5; ++i) {
            const auto& s = *fresh[i];
            const auto plugin = observedPlugin(s.lastObserved);
            o << "  " << loadmon::duration(s.ms) << ", stage " << s.stage << ", after "
              << (plugin.empty() ? s.lastObserved : withSources(plugin, sources)) << "\n";
            if (!s.verdict.empty())
                o << "     Threads: " << s.verdict << "\n";
        }
    }

    if (!b.pluginTimes.empty()) {
        o << "\nSlowest plugins in B, with A's time:\n";
        for (size_t i = 0; i < b.pluginTimes.size() && i < 8; ++i) {
            const auto& p = b.pluginTimes[i];
            long long ta = -1;
            for (const auto& x : a.pluginTimes)
                if (iequals(x.name, p.name))
                    ta = x.total();
            o << "  " << withSources(p.name, sources) << ": B " << loadmon::duration(p.total()) << ", A "
              << (ta < 0 ? std::string("-") : loadmon::duration(ta));
            if (ta >= 0)
                o << " (" << change(ta, p.total()) << ")";
            o << "\n";
        }
    }
    if (a.warnings.size() || b.warnings.size())
        o << "\nMemory warnings: A " << a.warnings.size() << ", B " << b.warnings.size() << "\n";
    for (const auto& b2 : b.warnings)
        if (std::find(a.warnings.begin(), a.warnings.end(), b2) == a.warnings.end())
            o << "  new in B: " << b2 << "\n";
    if (!a.loadTimes.empty() || !b.loadTimes.empty()) {
        o << "\nLoad times:\n";
        for (const auto& l : a.loadTimes)
            o << "  A: " << l << "\n";
        for (const auto& l : b.loadTimes)
            o << "  B: " << l << "\n";
    }
    o << "\nTimes differ from run to run (a second start is often faster, with files in Windows' cache): compare "
         "sessions started the same way.\n";
    return o.str();
}

std::string compareLoadMonitorLogs(const fs::path& a, const fs::path& b, const OutputSources* sources)
{
    return compareLoadMonitorReadings(readLoadMonitorFile(a), pathToUtf8(a.filename()), readLoadMonitorFile(b),
                                      pathToUtf8(b.filename()), sources);
}

std::string slowerBuildNote(const std::vector<BuildHistoryEntry>& entries, const std::vector<loadmon::LoadTime>& times,
                            double ratio, long long minMs)
{
    std::vector<const BuildHistoryEntry*> exported;
    std::vector<std::time_t> when;
    for (const auto& e : entries)
        if (e.outcome == "exported") {
            exported.push_back(&e);
            when.push_back(e.time);
        }
    if (exported.size() < 2)
        return {};
    const auto per = loadTimesPerBuild(when, times);
    auto names = [](const BuildHistoryEntry& e) {
        std::vector<std::string> n;
        for (const auto* list : {&e.pluginsAdded, &e.pluginsUpdated, &e.newlyCompiledNames, &e.returnedNames})
            for (const auto& p : *list)
                if (std::find(n.begin(), n.end(), p) == n.end())
                    n.push_back(p);
        const size_t total = std::max(n.size(), e.pluginsAddedCount + e.pluginsUpdatedCount + e.newlyCompiled +
                                                    e.returnedNames.size());
        std::string s;
        for (size_t i = 0; i < n.size() && i < 3; ++i)
            s += (i ? ", " : "") + n[i];
        if (total > 3 && !s.empty())
            s += " and " + std::to_string(total - std::min<size_t>(n.size(), 3)) + " other plugins";
        return s;
    };
    for (int kind = 0; kind < 2; ++kind) {
        auto count = [&](size_t i) { return kind == 0 ? per[i].startups : per[i].saves; };
        auto ms = [&](size_t i) { return kind == 0 ? per[i].startupMs : per[i].saveMs; };
        size_t newer = per.size();
        for (size_t i = per.size(); i-- > 0;)
            if (count(i)) {
                newer = i;
                break;
            }
        if (newer == per.size() || newer == 0)
            continue;
        size_t older = newer;
        for (size_t i = newer; i-- > 0;)
            if (count(i)) {
                older = i;
                break;
            }
        if (older == newer)
            continue;
        const long long n = ms(newer), o = ms(older);
        if (n < o * ratio || n - o < minMs)
            continue;
        const auto& e = *exported[newer];
        std::string s = std::string(kind == 0 ? "Start-up" : "Loading a save") + " takes " + loadmon::duration(n) +
                        ", up from " + loadmon::duration(o) + " with the build of " +
                        build_history::formatTime(exported[older]->time) + ", since the build of " +
                        build_history::formatTime(e.time);
        const auto list = names(e);
        // Builds between the two (exported, without load times) changed plugins too.
        s += list.empty() ? std::string(".") : ", which added or changed " + list + ".";
        if (newer - older > 1)
            s += " (" + std::to_string(newer - older - 1) + " builds in between have no load times.)";
        return s + " From the Load Monitor's load times; compare two sessions in Diagnostics to see where.";
    }
    return {};
}

std::string loadMonitorNamesText(const OutputSources& sources, const std::string& build)
{
    std::string text = "# Written by Fallout 4 Multiplexer Renewed for the Load Monitor's overlay: the plugins most of "
                       "each output's records come from";
    if (!build.empty())
        text += " (" + build + ")";
    text += "\n";
    for (const auto& [output, list] : sources) {
        if (list.empty())
            continue;
        // The original spelling is not kept in the map: the overlay matches without case.
        std::string line = output + "\t";
        for (size_t i = 0; i < list.size() && i < 4; ++i)
            line += (i ? ", " : "") + list[i].first;
        if (list.size() > 4)
            line += " (+" + std::to_string(list.size() - 4) + " more)";
        text += line + "\n";
    }
    return text;
}

fs::path loadMonitorNamesFile()
{
    const auto docs = platform::fallout4DocumentsDir();
    return docs.empty() ? fs::path{} : docs / "F4SE" / loadmon::kNamesFile;
}

bool writeLoadMonitorNames(const OutputSources& sources, const std::string& build, const fs::path& file)
{
    if (file.empty())
        return false;
    try {
        std::error_code ec;
        fs::create_directories(file.parent_path(), ec);
        atomicWriteText(file, loadMonitorNamesText(sources, build));
        return true;
    } catch (const std::exception&) {
        return false;
    }
}

std::vector<loadmon::LoadTime> readLoadTimes(const fs::path& file)
{
    std::vector<loadmon::LoadTime> out;
    std::ifstream in(file, std::ios::binary);
    std::string line;
    while (std::getline(in, line)) {
        loadmon::LoadTime t;
        if (loadmon::parseLoadTime(line, t))
            out.push_back(std::move(t));
    }
    return out;
}

std::string formatLoadTimes(const std::vector<loadmon::LoadTime>& times, size_t limit)
{
    if (times.empty())
        return "No load times recorded yet (Load Monitor 0.8 or newer writes them).\n";
    std::ostringstream o;
    size_t shown = 0;
    for (auto it = times.rbegin(); it != times.rend() && shown < limit; ++it, ++shown) {
        o << it->when << "  " << it->kind << " " << loadmon::duration(it->ms);
        if (!it->detail.empty())
            o << " (" << it->detail << ")";
        if (it->peakCommit)
            o << ", peak memory " << loadmon::gigabytes(it->peakCommit);
        o << "\n";
    }
    if (times.size() > shown)
        o << "(" << times.size() - shown << " older not shown)\n";
    return o.str();
}

std::string loadMonitorReadingOf(const fs::path& log, const OutputSources* sources, const fs::path& loadTimes)
{
    std::ifstream in(log, std::ios::binary);
    if (!in)
        return {};
    const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    std::string out = pathToUtf8(log.filename()) + "\n" + formatLoadMonitorReading(readLoadMonitorLog(text), sources);
    if (!loadTimes.empty())
        out += "\nLoad times recorded (" + pathToUtf8(loadTimes.filename()) + "), newest first:\n" +
               formatLoadTimes(readLoadTimes(loadTimes), 20);
    return out;
}

OutputSources outputSourcesOf(const fs::path& buildFolder)
{
    std::error_code ec;
    for (const auto& dir : {buildFolder / "Data", buildFolder})
        if (!buildFolder.empty() && fs::is_regular_file(dir / "Multiplexer_FormMap.tsv", ec))
            return outputSources(CompilationEngine::readFormMap(dir / "Multiplexer_FormMap.tsv"));
    return {};
}

LoadMonitorForBundle loadMonitorForBundle(const std::vector<fs::path>& folders, const OutputSources* sources)
{
    LoadMonitorForBundle b;
    const auto files = findLoadMonitorFiles(folders);
    if (!files.log.empty()) {
        b.files.push_back({files.log, "load monitor/" + pathToUtf8(files.log.filename())});
        b.reading = loadMonitorReadingOf(files.log, sources, files.loadTimes);
    }
    for (size_t i = 0; i < files.keptLogs.size() && i < 2; ++i)
        b.files.push_back({files.keptLogs[i], "load monitor/earlier/" + pathToUtf8(files.keptLogs[i].filename())});
    if (!files.loadTimes.empty())
        b.files.push_back({files.loadTimes, "load monitor/" + pathToUtf8(files.loadTimes.filename())});
    for (const auto& old : files.oldEditionLogs)
        b.files.push_back({old, "load monitor/older edition/" + pathToUtf8(old.filename())});
    return b;
}

int exclusiveFullScreen(const fs::path& prefsIni)
{
    std::ifstream in(prefsIni, std::ios::binary);
    if (!in)
        return -1;
    bool display = false;
    int full = 0, borderless = 0;
    std::string line;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r')
            line.pop_back();
        const std::string l = toLower(trim(line));
        if (!l.empty() && l.front() == '[') {
            display = l == "[display]";
            continue;
        }
        if (!display)
            continue;
        const size_t eq = l.find('=');
        if (eq == std::string::npos)
            continue;
        const std::string key = trim(l.substr(0, eq)), value = trim(l.substr(eq + 1));
        if (key == "bfull screen")
            full = value == "1";
        else if (key == "bborderless")
            borderless = value == "1";
    }
    return full && !borderless ? 1 : 0;
}

std::time_t loadTimeWhen(const std::string& when)
{
    std::tm tm{};
    if (when.size() != 19 || std::sscanf(when.c_str(), "%d-%d-%d %d:%d:%d", &tm.tm_year, &tm.tm_mon, &tm.tm_mday,
                                          &tm.tm_hour, &tm.tm_min, &tm.tm_sec) != 6)
        return 0;
    tm.tm_year -= 1900;
    tm.tm_mon -= 1;
    tm.tm_isdst = -1;
    const std::time_t t = std::mktime(&tm);
    return t < 0 ? 0 : t;
}

std::vector<BuildLoadTimes> loadTimesPerBuild(const std::vector<std::time_t>& exportTimes,
                                              const std::vector<loadmon::LoadTime>& times)
{
    std::vector<BuildLoadTimes> out(exportTimes.size());
    std::vector<std::vector<long long>> startups(exportTimes.size()), saves(exportTimes.size());
    for (const auto& t : times) {
        const std::time_t when = loadTimeWhen(t.when);
        if (!when)
            continue;
        // The build exported last before this load.
        const auto it = std::upper_bound(exportTimes.begin(), exportTimes.end(), when);
        if (it == exportTimes.begin())
            continue;
        const size_t i = static_cast<size_t>(it - exportTimes.begin()) - 1;
        if (t.kind == "start-up")
            startups[i].push_back(t.ms);
        else if (t.kind == "save")
            saves[i].push_back(t.ms);
    }
    auto median = [](std::vector<long long>& v) {
        if (v.empty())
            return 0LL;
        std::sort(v.begin(), v.end());
        return v[v.size() / 2];
    };
    for (size_t i = 0; i < out.size(); ++i) {
        out[i].startups = startups[i].size();
        out[i].saves = saves[i].size();
        out[i].startupMs = median(startups[i]);
        out[i].saveMs = median(saves[i]);
    }
    return out;
}

std::string loadMonitorInstructions()
{
    return "Multiplexer Load Monitor (optional)\n"
           "===================================\n"
           "\n"
           "An F4SE plugin that only watches the game's start-up and loads: it logs and shows which stage the game\n"
           "is in, which file it was last seen reading, its memory, and how long each load took. It changes\n"
           "nothing. Use it to narrow down a long load or a hang; the app's Diagnostics > Read Load Monitor Log\n"
           "reads its log.\n"
           "\n"
           "Install\n"
           "-------\n"
           "Mod Organizer 2: Install a new mod from archive, choose \"Multiplexer Load Monitor.zip\", enable it.\n"
           "Vortex: drag \"Multiplexer Load Monitor.zip\" onto the Mods page, enable it and Deploy.\n"
           "By hand: copy Data\\F4SE\\Plugins\\MultiplexerLoadMonitor.dll (and its .ini) into the game's\n"
           "Data\\F4SE\\Plugins. Start the game through F4SE.\n"
           "\n"
           "Remove any older edition first (MultiplexerLoadMonitorExclusiveFS.dll, MultiplexerLoadMonitorMemory.dll,\n"
           "MultiplexerLoadMonitorMemoryExclusiveFS.dll): one of them would run instead.\n"
           "\n"
           "Its log is Data\\F4SE\\Plugins\\MultiplexerLoadMonitor.log (Mod Organizer 2: in overwrite), the five\n"
           "logs before it are in the \"MultiplexerLoadMonitor Logs\" folder beside it, and the load times in\n"
           "\"MultiplexerLoadMonitor Load Times.tsv\".\n"
           "\n"
           "Uninstall: disable or remove the mod, or delete the DLL.\n";
}

LoadMonitorPackage writeLoadMonitorPackage(const fs::path& dll, const fs::path& ini, const fs::path& root)
{
    LoadMonitorPackage p;
    std::error_code ec;
    if (dll.empty() || !fs::is_regular_file(dll, ec)) {
        p.problem = std::string(kLoadMonitorDll) + " was not found next to the application (" + pathToUtf8(dll) +
                    "); it is part of the Windows release";
        return p;
    }
    p.folder = root / kLoadMonitorFolderName;
    const fs::path plugins = p.folder / "Data" / "F4SE" / "Plugins";
    fs::create_directories(plugins, ec);
    if (ec) {
        p.problem = "could not create " + pathToUtf8(plugins) + ": " + ec.message();
        return p;
    }
    fs::copy_file(dll, plugins / kLoadMonitorDll, fs::copy_options::overwrite_existing, ec);
    if (ec) {
        p.problem = "could not copy the DLL: " + ec.message();
        return p;
    }
    if (!ini.empty() && fs::is_regular_file(ini, ec))
        fs::copy_file(ini, plugins / kLoadMonitorIni, fs::copy_options::overwrite_existing, ec);
    p.instructions = p.folder / "Multiplexer Load Monitor - Install.txt";
    {
        std::ofstream out(p.instructions, std::ios::binary | std::ios::trunc);
        out << loadMonitorInstructions();
    }
    p.zip = p.folder / kLoadMonitorZipName;
    try {
        writeZip(p.zip, p.folder / "Data", "Data/");
    } catch (const std::exception& e) {
        p.problem = std::string("could not write the zip: ") + e.what();
        return p;
    }
    p.written = true;
    return p;
}

void removeLoadMonitorPackage(const fs::path& root)
{
    const fs::path folder = root / kLoadMonitorFolderName;
    std::error_code ec;
    const fs::path plugins = folder / "Data" / "F4SE" / "Plugins";
    fs::remove(plugins / kLoadMonitorDll, ec);
    fs::remove(plugins / kLoadMonitorIni, ec);
    fs::remove(folder / kLoadMonitorZipName, ec);
    fs::remove(folder / "Multiplexer Load Monitor - Install.txt", ec);
    for (const fs::path& f : {plugins, folder / "Data" / "F4SE", folder / "Data", folder})
        if (fs::is_directory(f, ec) && fs::is_empty(f, ec))
            fs::remove(f, ec);
}

} // namespace fo4mx::diagnostics
