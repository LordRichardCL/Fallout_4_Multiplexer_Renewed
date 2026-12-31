#include "diagnostics/LoadMonitorLog.hpp"

#include "assets/AssetIndex.hpp"
#include "ba2/Ba2Archive.hpp"
#include "diagnostics/GameFunctions.hpp"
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
#include <chrono>
#include <iterator>
#include <map>
#include <set>
#include <cstdio>
#include <ctime>
#include <fstream>
#include <sstream>
#include <tuple>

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
            const auto name = pathToUtf8(it->path().filename());
            if (it->is_regular_file(ec) && name.rfind("MultiplexerLoadMonitor ", 0) == 0 && iendsWith(name, ".log"))
                out.keptLogs.push_back(it->path());
        }
    }
    // Their names hold the time, so they sort newest first by name.
    std::sort(out.keptLogs.begin(), out.keptLogs.end(),
              [](const fs::path& a, const fs::path& b) { return pathToUtf8(a.filename()) > pathToUtf8(b.filename()); });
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
// and "  thread 12 (main) is at: <stack>". A 0.8 log adds "Reading: <verdict> (...)". The thread loading a save
// is named in its PreLoadGame stage, and from 0.9.5 in the samples too.
struct Samples {
    std::vector<loadmon::ThreadUse> list;
    bool fresh = false;            // read, and not yet put into a verdict
    unsigned long loadThread = 0;  // while a save loads
    loadmon::SameDllCounter sameDll;

    static unsigned long number(std::string_view t, size_t& i)
    {
        unsigned long v = 0;
        while (i < t.size() && t[i] >= '0' && t[i] <= '9' && v < 400000000ul)
            v = v * 10 + static_cast<unsigned long>(t[i++] - '0');
        return v;
    }
    loadmon::ThreadUse& thread(unsigned long tid, std::string_view label)
    {
        auto it = std::find_if(list.begin(), list.end(), [&](const auto& t) { return t.tid == tid; });
        if (it == list.end())
            it = list.insert(list.end(), loadmon::ThreadUse{});
        it->tid = tid;
        it->main |= label.find("main") != std::string_view::npos;
        it->loadingSave = tid == loadThread && tid != 0;
        return *it;
    }
    void threads(std::string_view text)
    {
        list.clear();
        fresh = false;
        const size_t colon = text.find("one core):");
        if (colon == std::string_view::npos)
            return;
        fresh = true;
        // "thread 12 (main) 98%, thread 40 40%", up to "; main thread 98%".
        std::string_view rest = text.substr(colon + 10);
        rest = rest.substr(0, rest.find(';'));
        for (size_t at = rest.find("thread "); at != std::string_view::npos; at = rest.find("thread ", at)) {
            at += 7;
            const unsigned long tid = number(rest, at);
            const size_t pct = rest.find('%', at);
            if (pct == std::string_view::npos)
                return;
            size_t b = pct;
            while (b > at && rest[b - 1] >= '0' && rest[b - 1] <= '9')
                --b;
            if (tid && b < pct) {
                auto& t = thread(tid, rest.substr(at, b - at));
                t.percent = static_cast<int>(number(rest, b));
            }
            at = pct;
        }
    }
    void stack(std::string_view text)
    {
        const size_t is = text.find(" is at: ");
        size_t i = text.find("thread ") + 7;
        const unsigned long tid = number(text, i);
        if (tid && i <= is)
            thread(tid, text.substr(i, is - i)).stack = std::string(text.substr(is + 8));
    }
    // `episode` tells one silence or hang from the next.
    std::string verdict(long long episode, double at)
    {
        fresh = false;
        auto r = loadmon::judgeThreads(list);
        sameDll.add(r, episode, static_cast<long long>(at * 1000));
        return loadmon::silenceVerdict(r);
    }
    // The game's functions on the call stack of the thread the verdict speaks of; "" for none with a name.
    std::string gameCode() const { return gameFunctionsIn(loadmon::judgeThreads(list).stack); }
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
    return loadmon::observedPluginName(observed);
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
    for (const char* tail : {" (streamed sound only", " (+"}) // 0.9.2 marks music-only windows
        if (const size_t more = list.find(tail); more != std::string_view::npos)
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

namespace {

// "3.2 GB" / "820.0 MB" at `at` in the text: the size in MB (-1 when not a size).
double sizeMb(std::string_view t, size_t at = 0)
{
    size_t i = at;
    while (i < t.size() && t[i] == ' ')
        ++i;
    size_t j = i;
    while (j < t.size() && ((t[j] >= '0' && t[j] <= '9') || t[j] == '.'))
        ++j;
    if (j == i)
        return -1;
    double v = 0;
    try {
        v = std::stod(std::string(t.substr(i, j - i)));
    } catch (...) {
        return -1;
    }
    const auto unit = t.substr(j, 3);
    if (unit == " GB")
        return v * 1024;
    if (unit == " MB")
        return v;
    return -1;
}

double numberAt(std::string_view t, size_t at)
{
    size_t j = at;
    while (j < t.size() && ((t[j] >= '0' && t[j] <= '9') || t[j] == '.'))
        ++j;
    if (j == at)
        return -1;
    try {
        return std::stod(std::string(t.substr(at, j - at)));
    } catch (...) {
        return -1;
    }
}

// "Reads in the last 5 s: A.esp 12.0 MB, B.ba2 3.0 MB (+2 more files)": the MB of the files listed.
double readsMb(std::string_view t)
{
    double total = 0;
    for (size_t at = t.find(" MB"); at != std::string_view::npos; at = t.find(" MB", at + 3)) {
        size_t i = at;
        while (i > 0 && ((t[i - 1] >= '0' && t[i - 1] <= '9') || t[i - 1] == '.'))
            --i;
        if (i < at && i > 0 && t[i - 1] == ' ')
            total += numberAt(t, i);
    }
    return total;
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

long long ba2EntryAt(const Ba2Archive& archive, std::uint64_t offset)
{
    const auto& entries = archive.entries();
    for (size_t i = 0; i < entries.size(); ++i) {
        const auto& e = entries[i];
        if (e.chunks.empty()) {
            const std::uint64_t stored = e.packedSize ? e.packedSize : e.unpackedSize;
            if (offset >= e.offset && offset < e.offset + std::max<std::uint64_t>(stored, 1))
                return static_cast<long long>(i);
        } else {
            for (const auto& c : e.chunks) {
                const std::uint64_t stored = c.packedSize ? c.packedSize : c.unpackedSize;
                if (offset >= c.offset && offset < c.offset + std::max<std::uint64_t>(stored, 1))
                    return static_cast<long long>(i);
            }
        }
    }
    return -1;
}

namespace {

// Where each entry's data is, sorted, to look up many places in one archive.
struct Ba2Pieces {
    struct Piece {
        std::uint64_t from, to;
        size_t entry;
    };
    std::vector<Piece> pieces;
    std::uint64_t longest = 0, end = 0;
    explicit Ba2Pieces(const Ba2Archive& archive)
    {
        const auto& entries = archive.entries();
        const auto add = [&](std::uint64_t at, std::uint64_t packed, std::uint64_t size, size_t i) {
            const std::uint64_t stored = std::max<std::uint64_t>(packed ? packed : size, 1);
            pieces.push_back({at, at + stored, i});
            longest = std::max(longest, stored);
            end = std::max(end, at + stored);
        };
        for (size_t i = 0; i < entries.size(); ++i) {
            if (entries[i].chunks.empty())
                add(entries[i].offset, entries[i].packedSize, entries[i].unpackedSize, i);
            for (const auto& c : entries[i].chunks)
                add(c.offset, c.packedSize, c.unpackedSize, i);
        }
        std::sort(pieces.begin(), pieces.end(),
                  [](const Piece& a, const Piece& b) { return a.from != b.from ? a.from < b.from : a.entry < b.entry; });
    }
    std::vector<size_t> in(std::uint64_t from, std::uint64_t size) const
    {
        std::vector<size_t> out;
        const std::uint64_t to = from + size;
        // No piece that starts more than the longest one before the place can reach it.
        auto it = std::lower_bound(pieces.begin(), pieces.end(), from > longest ? from - longest : 0,
                                   [](const Piece& p, std::uint64_t at) { return p.from < at; });
        for (; it != pieces.end() && it->from < to; ++it)
            if (it->to > from && std::find(out.begin(), out.end(), it->entry) == out.end())
                out.push_back(it->entry);
        return out;
    }
};

// The game reads archives in blocks of this size, from multiples of it: where a read begins says which block was
// read, not which file in it was wanted.
constexpr std::uint64_t kReadBlock = 65536;

std::string entryPath(const Ba2Entry& e)
{
    return e.path.empty() ? unnamedBa2Path(e) : e.path;
}

} // namespace

std::vector<size_t> ba2EntriesIn(const Ba2Archive& archive, std::uint64_t from, std::uint64_t size)
{
    return Ba2Pieces(archive).in(from, size);
}

namespace {

// "Meshes\SomeMod" (the first two folders), or the first folder for a file directly in it.
std::string folderOf(const std::string& path)
{
    const size_t a = path.find('\\');
    if (a == std::string::npos)
        return "(Data)";
    const size_t b = path.find('\\', a + 1);
    if (b == std::string::npos)
        return path.substr(0, a);
    return path.substr(0, b);
}

} // namespace

LoadMonitorAssets resolveLoadMonitorAssets(const LoadMonitorReading& r, const AssetIndex& assets)
{
    LoadMonitorAssets out;
    // The file inside the archive at each silence's archive position.
    out.silenceFiles.resize(r.silences.size());
    for (size_t i = 0; i < r.silences.size(); ++i) {
        const auto& sil = r.silences[i];
        if (!sil.hasArchiveOffset || sil.archive.empty())
            continue;
        for (const auto& a : assets.archives) {
            if (!a.archive || toLower(a.name) != toLower(sil.archive))
                continue;
            const auto inside = ba2EntriesIn(*a.archive, sil.archiveOffset, sil.archiveOffset % kReadBlock ? 1 : kReadBlock);
            if (inside.empty())
                break;
            std::string names = inside.size() > 1 ? "one of " : "";
            for (size_t k = 0; k < inside.size() && k < 4; ++k)
                names += (k ? ", " : "") + entryPath(a.archive->entries()[inside[k]]);
            if (inside.size() > 4)
                names += " and " + std::to_string(inside.size() - 4) + " more stored beside them";
            out.silenceFiles[i] = names + " (in " + a.name + (a.modName.empty() ? std::string() : ", from " + a.modName) + ")";
            break;
        }
    }
    // The files in the parts of archives read while saves loaded.
    if (!r.archiveReads.empty()) {
        std::map<std::string, const ArchiveInfo*> byName;
        for (const auto& a : assets.archives)
            if (a.archive)
                byName.emplace(toLower(a.name), &a);
        std::map<const ArchiveInfo*, Ba2Pieces> pieces;
        std::map<std::tuple<size_t, const ArchiveInfo*, size_t>, size_t> known; // load, archive, entry -> filesRead
        for (const auto& read : r.archiveReads) {
            const auto it = byName.find(toLower(read.archive));
            if (it == byName.end()) {
                out.unknownArchives.insert(read.archive);
                continue;
            }
            const ArchiveInfo* a = it->second;
            const auto& places = pieces.try_emplace(a, *a->archive).first->second;
            for (const auto& range : read.ranges) {
                const std::uint64_t to = std::min(range.from + range.size, places.end);
                for (std::uint64_t at = range.from; at < to; at += kReadBlock) {
                    const auto inside = places.in(at, std::min(kReadBlock, to - at));
                    for (const size_t e : inside) {
                        const auto [k, fresh] = known.try_emplace({read.load, a, e}, out.filesRead.size());
                        if (fresh)
                            out.filesRead.push_back({read.at, read.load, entryPath(a->archive->entries()[e]), a->name, a->modName, false});
                        out.filesRead[k->second].sure |= inside.size() == 1;
                    }
                }
            }
        }
    }
    // Files not found that no mod provides, by folder.
    std::map<std::string, LoadMonitorAssets::Missing> missing;
    std::set<std::string> seen;
    for (const auto& path : r.notFound) {
        const std::string n = normalizeAssetPath(path);
        if (!seen.insert(n).second || !loadmon::missingMatters(n))
            continue;
        if (assets.find(n)) {
            ++out.notFoundProvided; // an archive (or another spelling) has it: the game found it there
            continue;
        }
        const std::string folder = folderOf(path);
        auto& m = missing[toLower(folder)];
        if (m.folder.empty())
            m.folder = folder;
        ++m.count;
        ++out.missingTotal;
        if (m.examples.size() < 3)
            m.examples.push_back(path);
    }
    for (auto& [k, m] : missing)
        out.missing.push_back(std::move(m));
    std::stable_sort(out.missing.begin(), out.missing.end(), [](const auto& a, const auto& b) { return a.count > b.count; });
    // Loose files that an archive also has: the loose copy wins (the game reads it), by the mod providing it.
    std::map<std::string, LoadMonitorAssets::Override> overrides;
    std::map<std::string, std::map<std::string, size_t>> lost;
    seen.clear();
    for (const auto& path : r.looseFiles) {
        const std::string n = normalizeAssetPath(path);
        if (!seen.insert(n).second)
            continue;
        const AssetEntry* e = assets.find(n);
        if (!e || e->sources.empty())
            continue;
        const AssetSource* archived = nullptr;
        const AssetSource* loose = nullptr;
        for (const auto& src : e->sources)
            (src.archive != kLooseFile ? archived : loose) = &src;
        if (!archived || !loose) {
            ++out.looseOnly;
            continue;
        }
        const std::string mod = assets.modName(*loose); // the game opened the loose copy: it is the one read
        auto& o = overrides[toLower(mod)];
        if (o.mod.empty())
            o.mod = mod;
        ++o.files;
        ++out.overrideTotal;
        if (o.examples.size() < 3)
            o.examples.push_back(path);
        ++lost[toLower(mod)][assets.archives[archived->archive].name];
    }
    for (auto& [k, o] : overrides) {
        for (const auto& [a, n] : lost[k])
            o.archives.emplace_back(a, n);
        std::stable_sort(o.archives.begin(), o.archives.end(), [](const auto& a, const auto& b) { return a.second > b.second; });
        out.overrides.push_back(std::move(o));
    }
    std::stable_sort(out.overrides.begin(), out.overrides.end(), [](const auto& a, const auto& b) { return a.files > b.files; });
    return out;
}

std::string loadMonitorFilesTable(const LoadMonitorReading& r, const LoadMonitorAssets& assets)
{
    std::string s = "Seconds\tSave\tRead\tFile\tArchive\tMod\r\n";
    char at[32];
    for (const auto& f : assets.filesRead) {
        std::snprintf(at, sizeof(at), "%.1f", f.at);
        s += std::string(at) + "\t" + (f.load < r.saveLoads.size() ? r.saveLoads[f.load] : std::string()) + "\t" +
             (f.sure ? "yes" : "this or a file beside it") + "\t" + f.path + "\t" + f.archive + "\t" + f.mod + "\r\n";
    }
    return s;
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
    double samplesAt = 0;
    // Kept from an earlier sample of the same silence when the newest one's stack has no name.
    auto nameGameCode = [&] {
        if (!samples.fresh || !gameFunctionsKnown(r.game))
            return;
        std::string* target = inHang && !r.hangs.empty()         ? &r.hangs.back().gameCode
                              : inSilence && !r.silences.empty() ? &r.silences.back().gameCode
                                                                 : nullptr;
        if (!target)
            return;
        if (std::string code = samples.gameCode(); !code.empty())
            *target = std::move(code);
    };
    auto settleSamples = [&] {
        nameGameCode();
        if (auto* target = lastVerdictTarget(); target && samples.fresh)
            *target = samples.verdict(inHang ? -2 - static_cast<long long>(r.hangs.size())
                                             : static_cast<long long>(r.silences.size()),
                                      samplesAt);
        samples.fresh = false;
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
        r.lastLineAt = std::max(r.lastLineAt, at); // a compact log ends with the last files opened
        if (t.rfind("Fallout 4 Multiplexer Load Monitor ", 0) == 0) {
            const auto rest = t.substr(35);
            r.version = std::string(rest.substr(0, rest.find_first_of(" :")));
            r.game = field(t, "(", ", thread");
            if (t.find("staying off") != std::string_view::npos) {
                r.stayedOff = true;
                r.stayedOffLine = std::string(t);
            }
        } else if (t.rfind("Settings: ", 0) == 0) {
            r.compact = t.find(", compact log on") != std::string_view::npos;
        } else if (t.rfind("Loose files by folder: ", 0) == 0) {
            r.looseFolders = std::string(t.substr(23));
        } else if (t.rfind("Not found and not listed: ", 0) == 0) {
            r.notListed = std::string(t.substr(26));
        } else if (t.rfind("Started: ", 0) == 0) {
            r.started = std::string(t.substr(9, 19));
        } else if (t.rfind("Stage: ", 0) == 0) {
            settleSamples();
            if (inSilence && !r.silences.empty())
                r.silences.back().ended = true; // a stage began: the game was seen again
            inSilence = false;
            const size_t bar = t.find(" | ");
            samples.loadThread = 0;
            if (t.rfind("Stage: Loading a save | ", 0) == 0)
                if (const size_t th = t.rfind(" (thread "); th != std::string_view::npos) {
                    size_t i = th + 9;
                    samples.loadThread = Samples::number(t, i);
                }
            r.stages.push_back({std::string(t.substr(7, bar == std::string_view::npos ? std::string_view::npos : bar - 7)),
                                at, bar == std::string_view::npos ? std::string() : std::string(t.substr(bar + 3))});
            if (r.stages.back().name == "Main menu reached")
                r.mainMenu = true;
            if (r.stages.back().name == "Save loaded") {
                r.saveLoaded = true;
                // The save loaded now: the one being loaded (its PreLoadGame stage, just before).
                std::string save;
                for (size_t i = r.stages.size() - 1; i-- > 0;)
                    if (r.stages[i].name == "Loading a save") {
                        save = field(r.stages[i].what, "PreLoadGame: ", " (thread");
                        break;
                    }
                for (auto& f : r.failedLoads)
                    if (!f.loadedAfter && f.save == save) {
                        f.loadedAfter = true;
                        f.loadedAt = at;
                    }
            } else if (r.stages.back().name == "Save load failed") {
                LoadMonitorReading::FailedLoad f;
                f.at = at;
                for (size_t i = r.stages.size() - 1; i-- > 0;)
                    if (r.stages[i].name == "Loading a save") {
                        f.save = field(r.stages[i].what, "PreLoadGame: ", " (thread");
                        f.seconds = at - r.stages[i].at;
                        break;
                    }
                r.failedLoads.push_back(std::move(f));
            }
        } else if (const bool quick = t.rfind("Quick check: no observed activity for ", 0) == 0;
                   quick || t.rfind("No observed activity for ", 0) == 0) {
            settleSamples();
            const long long ms = parseDuration(t.substr(quick ? 38 : 25));
            LoadMonitorReading::Silence s;
            s.quickOnly = quick;
            s.at = at;
            s.ms = s.notedMs = ms;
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
                r.silences.back().quickOnly &= quick;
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
            } else {
                LoadMonitorReading::Hang h;
                h.at = at;
                h.ms = h.notedMs = ms;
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
            r.points.push_back({at, readsMb(t), -1});
            long long windowMs = 0;
            std::string plugin;
            if (readsLine(t, windowMs, plugin) && !plugin.empty()) {
                auto& p = pluginTime(plugin);
                p.readMs += windowMs;
                ++p.windows;
            }
        } else if (t.rfind("Threads using CPU", 0) == 0) {
            samples.threads(t);
            samplesAt = at;
        } else if (t.rfind("  thread ", 0) == 0 && t.find(" is at: ") != std::string_view::npos) {
            samples.stack(t);
        } else if (t.rfind("Reading: ", 0) == 0) {
            // Monitors before 0.9.5 named the busiest thread even when it only drew the loading screen: their
            // samples are read again here.
            if (samples.fresh && loadmon::compareVersions(r.version, "0.9.5") < 0) {
                settleSamples();
            } else if (auto* target = lastVerdictTarget()) {
                std::string v(t.substr(9));
                if (const size_t cut = v.find(" (a guess"); cut != std::string::npos)
                    v.resize(cut);
                *target = v;
                nameGameCode();
            }
            samples.fresh = false;
        } else if (t.rfind("Committed memory ", 0) == 0) {
            if (inSilence && !r.silences.empty()) {
                std::string m(t);
                if (const size_t cut = m.find(": the game"); cut != std::string::npos)
                    m.resize(cut);
                r.silences.back().memory = m;
            }
        } else if (t.rfind("Read by any route during this silence: ", 0) == 0) {
            if (inSilence && !r.silences.empty())
                r.silences.back().reads = std::string(t);
        } else if (t.rfind("File reads: ", 0) == 0) {
            r.hiddenReads = std::string(t.substr(12));
        } else if (t.rfind("Mod data in the save: ", 0) == 0) {
            r.modData.emplace_back(t.substr(22));
        } else if (t.rfind("Still running.", 0) == 0) {
            settleSamples();
            ++r.heartbeats;
            r.lastHeartbeatAt = at;
        } else if (t.rfind("Monitor unloading", 0) == 0) {
            r.unloaded = true;
        } else if (t.rfind("Opened loose file ", 0) == 0) {
            if (!r.failedLoads.empty() && at - r.failedLoads.back().at < 3.0 &&
                toLower(std::string(t)).find("messageboxmenu.swf") != std::string::npos)
                r.failedLoads.back().messageBox = true;
            std::string path(t.substr(18));
            if (const size_t cut = path.rfind(" ("); cut != std::string::npos)
                path.resize(cut);
            // Under Data (also for the loose files that replace an archive's copy).
            {
                std::string low = toLower(path);
                std::replace(low.begin(), low.end(), '/', '\\');
                const size_t d = low.rfind("\\data\\");
                if (d != std::string::npos)
                    r.looseFiles.push_back(path.substr(d + 6));
                else if (low.rfind("data\\", 0) == 0)
                    r.looseFiles.push_back(path.substr(5));
            }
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
        } else if (t.rfind("Last archive position: ", 0) == 0) {
            const size_t by = t.rfind(" at byte ");
            if (by != std::string_view::npos && inSilence && !r.silences.empty()) {
                auto& sil = r.silences.back();
                sil.archive = std::string(t.substr(23, by - 23));
                try {
                    sil.archiveOffset = std::stoull(std::string(t.substr(by + 9)));
                    sil.hasArchiveOffset = true;
                } catch (...) {
                }
            }
        } else if (t.rfind("Not found: ", 0) == 0) {
            r.notFound.emplace_back(t.substr(11));
        } else if (t.rfind("Loose file: ", 0) == 0) {
            r.looseFiles.emplace_back(t.substr(12));
        } else if (t.rfind("File opens: ", 0) == 0) {
            r.openTimes = std::string(t);
            if (const size_t a = t.find("average "); a != std::string_view::npos)
                r.averageOpenMs = numberAt(t, a + 8);
            if (const size_t a = t.find("slowest "); a != std::string_view::npos)
                r.slowestOpenMs = numberAt(t, a + 8);
        } else if (t.rfind("Reading speed: ", 0) == 0) {
            r.readSpeed = std::string(t);
            r.drives.clear();
            // "C: 820 MB/s (3.2 GB read, 4.0 s inside reads; 12345 reads), D: ..."
            for (size_t at = t.find(" MB/s ("); at != std::string_view::npos; at = t.find(" MB/s (", at + 7)) {
                size_t i = at;
                while (i > 0 && t[i - 1] >= '0' && t[i - 1] <= '9')
                    --i;
                if (i < 3 || t[i - 1] != ' ' || t[i - 2] != ':')
                    continue;
                LoadMonitorReading::DriveSpeed d;
                d.drive = t[i - 3];
                d.mbPerSecond = numberAt(t, i);
                d.mbRead = sizeMb(t, at + 7);
                if (const size_t in = t.find(" read, ", at); in != std::string_view::npos)
                    d.secondsInReads = numberAt(t, in + 7);
                r.drives.push_back(d);
            }
        } else if (t.rfind("Files named so far: ", 0) == 0) {
            r.namedSoFar = std::string(t.substr(20));
        } else if (t.rfind("Loading during play: ", 0) == 0) {
            LoadMonitorReading::PlayLoad p;
            p.at = at;
            p.ms = parseDuration(t.substr(21, t.find(", ") == std::string_view::npos ? std::string_view::npos
                                                                                    : t.find(", ") - 21));
            if (const size_t c = t.find(", "); c != std::string_view::npos)
                p.mb = sizeMb(t, c + 2);
            if (const size_t m = t.find("; most from "); m != std::string_view::npos)
                p.top = std::string(t.substr(m + 12));
            r.playLoads.push_back(std::move(p));
        } else if (t.rfind("Memory: game ", 0) == 0) {
            LoadMonitorReading::Point pt;
            pt.at = at;
            pt.commitGb = sizeMb(t, 13) / 1024;
            r.points.push_back(pt);
            if (const size_t v = t.find("; video memory "); v != std::string_view::npos) {
                const double used = sizeMb(t, v + 15) / 1024;
                const size_t of = t.find(" of ", v + 15);
                const double budget = of == std::string_view::npos ? -1 : sizeMb(t, of + 4) / 1024;
                if (used >= 0 && budget > 0 && used >= r.vramPeakGb) {
                    r.vramPeakGb = used;
                    r.vramBudgetGb = budget;
                    r.vramPeakAt = at;
                    r.vramPeakStage = r.stages.empty() ? std::string() : r.stages.back().name;
                }
            }
        } else if (t.rfind("Load time: ", 0) == 0) {
            r.loadTimes.emplace_back(t.substr(11));
        } else if (t.rfind("Save order: ", 0) == 0) {
            r.saveNotes.push_back(seconds(at) + "  " + std::string(t.substr(12)));
            r.saveLoads.emplace_back(t.substr(12, t.rfind(", first save") != std::string_view::npos
                                                      ? t.rfind(", first save") - 12
                                                      : t.rfind(", loaded after") != std::string_view::npos
                                                            ? t.rfind(", loaded after") - 12
                                                            : std::string_view::npos));
        } else if (t.rfind("Save needs: ", 0) == 0) {
            r.saveNeeds.emplace_back(t.substr(12));
        } else if (t.rfind("Plugin needs: ", 0) == 0) {
            r.pluginNeeds.emplace_back(t.substr(14));
        } else if (LoadMonitorReading::ArchiveRead read; loadmon::parseArchiveReads(t, read.archive, read.ranges)) {
            if (!r.saveLoads.empty()) {
                read.at = at;
                read.load = r.saveLoads.size() - 1;
                r.archiveReads.push_back(std::move(read));
            }
        } else if (t.rfind("Save history: ", 0) == 0) {
            r.saveNotes.emplace_back(t.substr(14));
        } else if (loadmon::F4seMod m; loadmon::parseF4seModLine(t, m)) {
            r.f4seMods.push_back(std::move(m));
        } else if (t.rfind("Warning: ", 0) == 0) {
            r.warnings.emplace_back(t.substr(9));
        } else if (t.rfind("Memory growth since the last report", 0) == 0) {
            r.lastGrowth = std::string(t);
        } else if (t.rfind("Memory by stage", 0) == 0) {
            r.lastStagesMemory = std::string(t);
        } else if (t.rfind("At game data ready: ", 0) == 0) {
            r.atDataReady = std::string(t.substr(20));
            // Before 0.9.8 the log did not say it: files opened, and no read of them seen.
            if (r.atDataReady.rfind("0 archives", 0) != 0 &&
                r.atDataReady.find("reads seen: plugins 0 (0.0 MB), archives 0 (0.0 MB)") != std::string::npos)
                r.hiddenReads = loadmon::hiddenReadsText({});
        } else if (t.rfind("At main menu: ", 0) == 0) {
            r.atMainMenu = std::string(t.substr(14));
        } else if ((t.rfind("Note: ", 0) == 0 && t.find("installed too") != std::string_view::npos) ||
                   (t.rfind("Observing the game's imports", 0) == 0 && t.find("NO") != std::string_view::npos) ||
                   (t.rfind("F4SE interfaces", 0) == 0 && t.find("NO") != std::string_view::npos)) {
            r.notes.emplace_back(t);
        }
    }
    settleSamples();
    // A few quiet seconds in a load that went on are nothing to list.
    r.silences.erase(std::remove_if(r.silences.begin(), r.silences.end(), [](const auto& s) { return s.quickOnly && s.ended; }),
                     r.silences.end());
    // Memory that kept climbing and falling back during a silence, from the memory lines in it (they go on
    // after its last note).
    for (auto& sil : r.silences) {
        const double from = sil.at - static_cast<double>(sil.notedMs) / 1000.0;
        const double to = sil.ended || &sil != &r.silences.back() ? from + static_cast<double>(sil.ms) / 1000.0 : r.lastLineAt;
        std::vector<std::uint64_t> commits;
        for (const auto& p : r.points)
            if (p.commitGb > 0 && p.commitGb < 1e6 && p.at >= from && p.at <= to)
                commits.push_back(static_cast<std::uint64_t>(p.commitGb * 1024.0) << 20);
        if (const auto swings = loadmon::memorySwings(commits); swings.repeating())
            sil.memory = loadmon::memoryDuringSilence(0, swings);
    }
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

long long quietAtEnd(const LoadMonitorReading& r)
{
    if (r.silences.empty() || r.silences.back().ended)
        return 0;
    const auto& s = r.silences.back();
    return std::max(s.ms, s.notedMs + static_cast<long long>((r.lastLineAt - s.at) * 1000));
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
                              r.stages.back().name.rfind("New game", 0) == 0)) {
        // Nothing read for a minute and more at the end: a load that never finished, not a crash.
        const long long quiet = quietAtEnd(r);
        if (quiet >= 60000) {
            const auto& s = r.silences.back();
            return "The log ends " +
                   std::string(r.stages.back().name == "Loading a save" ? "during a save load"
                                                                        : "while a new game was starting") +
                   ", which had not finished: nothing was read for " + loadmon::duration(quiet) +
                   " or longer, so the game was probably stuck and then ended by hand." +
                   (s.verdict.empty() ? "" : " Threads: " + s.verdict + " (a guess from where the threads were).");
        }
        // Quiet, but not for long: the log cannot tell a slow load from a stuck one, or from a crash.
        if (quiet >= 5000) {
            const auto& s = r.silences.back();
            return "The log ends too early to be sure: " +
                   std::string(r.stages.back().name == "Loading a save" ? "a save" : "a new game") +
                   " was still loading, and nothing had been read for only " + loadmon::duration(quiet) +
                   ". It may have been stuck, slow, or crashed. Load it again and leave it for 2 to 3 minutes, then "
                   "read the new log." +
                   (s.verdict.empty() ? "" : " Threads: " + s.verdict + " (a guess from where the threads were).");
        }
        return "The log ends while " + std::string(r.stages.back().name == "Loading a save" ? "loading a save" : "starting a new game") +
               ", without the closing line: the game crashed or was ended during the load. Look for a crash log.";
    }
    return "The log ends without the closing line" +
           std::string(r.heartbeats ? " after an ordinary heartbeat" : "") +
           ": the game crashed (or was ended without hanging first). Look for a crash log from Buffout 4.";
}

std::string formatLoadMonitorReading(const LoadMonitorReading& r, const OutputSources* sources,
                                     const LoadMonitorAssets* assets)
{
    std::ostringstream o;
    o << "Load Monitor " << (r.version.empty() ? std::string("(version not found)") : r.version);
    if (!r.game.empty())
        o << " (" << r.game << ")";
    if (!r.started.empty())
        o << "\nSession started " << r.started;
    else if (!r.fileWritten.empty())
        o << "\nThe log has no date (monitors before 0.9.3 do not write one); its file was last written "
          << r.fileWritten;
    o << "\n";
    // A log from another day, or by an older monitor, is easily taken for the latest session's.
    {
        const std::string day = (r.started.empty() ? r.fileWritten : r.started).substr(0, 10);
        char today[16] = "";
        const std::time_t now = std::time(nullptr);
        if (const std::tm* tm = std::localtime(&now))
            std::strftime(today, sizeof today, "%Y-%m-%d", tm);
        if (day.size() == 10 && today[0] && day < today)
            o << "This log is from " << day << ", not today: if you played since, the monitor did not write a "
                 "newer log here (not installed, an older edition ran instead, or it writes to another folder).\n";
    }
    if (!r.version.empty() && loadmon::compareVersions(r.version, loadmon::kMonitorVersionText) < 0)
        o << "Written by Load Monitor " << r.version << ", and this app was made for " << loadmon::kMonitorVersionText
          << ". Update the Multiplexer Load Monitor mod (Nexus Mods) if you can; an older one logs less.\n";
    if (r.stayedOff) {
        o << "\n" << r.stayedOffLine << "\n";
        return o.str();
    }
    if (r.compact)
        o << "A compact log (Compact=1): files are counted, and only the last ones opened are named. For a log with "
             "every file, set Compact=0 in MultiplexerLoadMonitor.ini.\n";
    if (!r.loadTimes.empty()) {
        o << "\nLoad times:\n";
        for (const auto& l : r.loadTimes)
            o << "  " << l << "\n";
    }
    if (!r.saveNotes.empty()) {
        o << "\nSaves, in the order they were loaded:\n";
        for (const auto& n : r.saveNotes)
            o << "  " << n << "\n";
    }
    if (!r.hiddenReads.empty())
        o << "\nNote: " << r.hiddenReads << ".\n";
    if (!r.modData.empty()) {
        o << "\nWhat the F4SE mods stored beside the saves (Detail=1; each mod by its own short code):\n";
        for (const auto& m : r.modData)
            o << "  " << m << "\n";
    }
    if (!r.saveNeeds.empty() || !r.pluginNeeds.empty()) {
        o << "\nWhat the saves and the plugins need (Detail=1):\n";
        for (const auto& n : r.saveNeeds)
            o << "  " << n << "\n";
        for (size_t i = 0; i < r.pluginNeeds.size() && i < 40; ++i)
            o << "  " << r.pluginNeeds[i] << "\n";
        if (r.pluginNeeds.size() > 40)
            o << "  and " << r.pluginNeeds.size() - 40 << " more plugins (Plugin needs: lines in the log)\n";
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
        std::vector<const LoadMonitorReading::Silence*> sortedFrom;
        for (const auto& x : r.silences)
            sortedFrom.push_back(&x);
        std::stable_sort(sortedFrom.begin(), sortedFrom.end(), [](const auto* a, const auto* b) { return a->ms > b->ms; });
        long long total = 0;
        for (const auto& s : r.silences)
            total += s.ms;
        o << "\nSilences while loading (no file activity seen), " << r.silences.size() << " in all, "
          << loadmon::duration(total) << "; the longest:\n";
        for (size_t i = 0; i < sortedFrom.size() && i < 5; ++i) {
            const auto& s = *sortedFrom[i];
            o << "  " << i + 1 << ". " << loadmon::duration(s.ms) << (s.ended ? "" : " (still silent when the log ends)")
              << " at " << seconds(s.at) << ", stage " << s.stage << ".\n";
            const auto plugin = observedPlugin(s.lastObserved);
            o << "     Last observed: " << (plugin.empty() ? s.lastObserved : withSources(plugin, sources) +
                                                                                   (s.lastObserved.rfind("Reading", 0) == 0
                                                                                        ? " (being read)"
                                                                                        : " (opened)"))
              << "\n";
            if (s.hasArchiveOffset) {
                std::string inside;
                if (assets)
                    for (size_t k = 0; k < r.silences.size() && k < assets->silenceFiles.size(); ++k)
                        if (&r.silences[k] == sortedFrom[i])
                            inside = assets->silenceFiles[k];
                o << "     In the archive: "
                  << (inside.empty() ? s.archive + " at byte " + std::to_string(s.archiveOffset) +
                                           (assets ? " (no file of the scanned archives is there)"
                                                   : " (scan the load order in the app to name the file there)")
                                     : inside)
                  << "\n";
            }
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
            if (!s.gameCode.empty())
                o << "     In the game: " << s.gameCode << "\n";
            if (!s.memory.empty())
                o << "     Memory: " << s.memory << "\n";
            if (!s.reads.empty())
                o << "     " << s.reads << "\n";
        }
    }
    if (!r.archiveReads.empty()) {
        o << (r.compact ? "\nThe last files read from archives before a load went quiet (Detail=1):\n"
                        : "\nFiles read from archives while saves loaded (Detail=1):\n");
        if (!assets) {
            std::set<std::string> archives;
            for (const auto& a : r.archiveReads)
                archives.insert(toLower(a.archive));
            o << "  Parts of " << archives.size() << " archives were read. Scan the load order in the app to name the files.\n";
        } else {
            for (size_t load = 0; load < r.saveLoads.size(); ++load) {
                std::vector<const LoadMonitorAssets::FileRead*> files;
                std::map<std::string, size_t> kinds;
                size_t sure = 0;
                for (const auto& f : assets->filesRead)
                    if (f.load == load) {
                        files.push_back(&f);
                        sure += f.sure;
                        const size_t dot = f.path.find_last_of('.');
                        ++kinds[dot == std::string::npos ? std::string("(none)") : f.path.substr(dot)];
                    }
                if (files.empty())
                    continue;
                o << "  " << r.saveLoads[load] << ": " << sure << " read for certain, and " << files.size() - sure
                  << " more that may only be stored beside one that was\n";
                std::vector<std::pair<std::string, size_t>> byKind(kinds.begin(), kinds.end());
                std::stable_sort(byKind.begin(), byKind.end(), [](const auto& a, const auto& b) { return a.second > b.second; });
                o << "    Kinds:";
                for (size_t i = 0; i < byKind.size() && i < 8; ++i)
                    o << (i ? ", " : " ") << byKind[i].first << " " << byKind[i].second;
                o << "\n";
                const auto show = [&](const LoadMonitorAssets::FileRead& f) {
                    o << "      " << seconds(f.at) << "  " << f.path << (f.sure ? "" : " (or a file beside it)") << " (in " << f.archive
                      << (f.mod.empty() ? "" : ", from " + f.mod) << ")\n";
                };
                std::vector<const LoadMonitorAssets::FileRead*> skeletons;
                for (const auto* f : files)
                    if (const std::string low = toLower(f->path); low.find("skeleton") != std::string::npos && iendsWith(low, ".nif"))
                        skeletons.push_back(f);
                if (!skeletons.empty()) {
                    o << "    Skeletons, " << skeletons.size() << ":\n";
                    for (size_t i = 0; i < skeletons.size() && i < 15; ++i)
                        show(*skeletons[i]);
                }
                o << "    The last ones read for the first time:\n";
                for (size_t i = files.size() > 12 ? files.size() - 12 : 0; i < files.size(); ++i)
                    show(*files[i]);
            }
            if (!assets->unknownArchives.empty())
                o << "  " << assets->unknownArchives.size() << " archives read are not in the scanned load order (for example "
                  << *assets->unknownArchives.begin() << ").\n";
        }
        o << "  A file the game already had in memory is not read again, and a file that is in no archive is never read: "
             "one that is not listed was not necessarily missing.\n";
    }
    if (!r.hangs.empty()) {
        o << "\nGame window not responding (after a load):\n";
        for (const auto& h : r.hangs) {
            o << "  " << loadmon::duration(h.ms) << (h.ended ? "" : " (until the log ends)") << " at " << seconds(h.at)
              << ", stage " << h.stage << "; last observed: " << h.lastObserved << "\n";
            if (!h.verdict.empty())
                o << "     Threads: " << h.verdict << "\n";
            if (!h.gameCode.empty())
                o << "     In the game: " << h.gameCode << "\n";
        }
    }
    const auto coded = [](const auto& x) { return !x.gameCode.empty(); };
    if (std::any_of(r.silences.begin(), r.silences.end(), coded) || std::any_of(r.hangs.begin(), r.hangs.end(), coded))
        o << "\n\"In the game\" is what the game itself was doing then, the newest step first. " << kGameFunctionNote
          << "\n";
    if (!r.failedLoads.empty()) {
        o << "\nSave loads the game refused:\n";
        for (const auto& f : r.failedLoads) {
            o << "  at " << seconds(f.at) << ": " << (f.save.empty() ? std::string("(save not named)") : f.save);
            if (f.seconds >= 0)
                o << ", refused after " << loadmon::duration(static_cast<long long>(f.seconds * 1000));
            o << (f.messageBox ? "; a message box opened" : "")
              << (f.loadedAfter ? "; the same save loaded at " + seconds(f.loadedAt) : std::string()) << "\n";
        }
        o << "  Refused at once with a message box is usually the game's \"This save relies on content that is no "
             "longer present\": plugins it was made with are missing or switched off. Loaded on the next try, the "
             "save goes on without what those plugins added. Check a Save (Diagnostics) lists the plugins it "
             "names that your load order does not have, and what moved to another plugin with this build.\n";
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
          << (r.compact ? "at least " : "") << r.cellFiles.size() << (r.cellFiles.size() == 1 ? " cell" : " cells") << " of " << plugins.size()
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
    if (!r.playLoads.empty()) {
        std::vector<const LoadMonitorReading::PlayLoad*> longest;
        long long total = 0;
        for (const auto& p : r.playLoads) {
            longest.push_back(&p);
            total += p.ms;
        }
        std::stable_sort(longest.begin(), longest.end(), [](const auto* a, const auto* b) { return a->ms > b->ms; });
        o << "\nLoading during play (bursts of reading from plugins and archives after the save loaded: doors, fast "
             "travel, new areas), "
          << r.playLoads.size() << " in all, " << loadmon::duration(total) << "; the longest:\n";
        for (size_t i = 0; i < longest.size() && i < 5; ++i) {
            const auto& p = *longest[i];
            char mb[32];
            std::snprintf(mb, sizeof(mb), "%.0f MB", p.mb);
            o << "  " << i + 1 << ". " << loadmon::duration(p.ms) << ", " << mb << " read, ending at " << seconds(p.at);
            if (!p.top.empty())
                o << "; most from " << p.top;
            o << "\n";
        }
        o << "  These are timed from file reads, not from the loading screen itself.\n";
    }
    if (!r.openTimes.empty() || !r.readSpeed.empty()) {
        o << "\nFile access:\n";
        if (!r.openTimes.empty())
            o << "  " << r.openTimes << "\n";
        if (!r.readSpeed.empty())
            o << "  " << r.readSpeed << "\n";
        if (r.averageOpenMs >= 2)
            o << "  Opening a file takes " << loadmon::milliseconds(r.averageOpenMs)
              << " on average (well under 1 ms is usual): something looks at each file as it opens, usually "
                 "antivirus. Add the game folder and your mod manager's mods (or staging) folder to its "
                 "exclusions.\n";
        for (const auto& d : r.drives)
            if (d.mbRead >= 512 && d.mbPerSecond > 0 && d.mbPerSecond < 150)
                o << "  " << d.drive << ": reads at about " << static_cast<long long>(d.mbPerSecond)
                  << " MB/s, like a hard disk: loading waits for it. The game and its mods on an SSD load much "
                     "faster.\n";
    }
    if (r.vramBudgetGb > 0) {
        char buf[200];
        std::snprintf(buf, sizeof(buf), "\nVideo memory: at most %.1f GB used of a %.1f GB budget (%.0f%%), at %s",
                      r.vramPeakGb, r.vramBudgetGb, r.vramPeakGb * 100 / r.vramBudgetGb, seconds(r.vramPeakAt).c_str());
        o << buf << (r.vramPeakStage.empty() ? "" : ", stage " + r.vramPeakStage) << ".\n";
        if (r.vramPeakGb >= r.vramBudgetGb * 0.9)
            o << "  Near the budget: textures beyond it go to system memory, which stutters and can crash the game "
                 "as a cell loads. Lower the texture sizes (or use fewer texture mods).\n";
    }
    if (!r.notFound.empty()) {
        o << "\nFiles the game asked for that were not in Data: " << r.notFound.size() << " named in the log";
        if (!assets) {
            o << ". Scan the load order in the app to see which of them no mod provides.\n";
        } else if (!assets->missingTotal) {
            o << "; every asset among them is in an archive or a mod (the game looks for loose files first), so "
                 "none is missing.\n";
        } else {
            o << "; " << assets->missingTotal << (assets->missingTotal == 1 ? " asset" : " assets")
              << " no mod provides (meshes, textures, materials, sounds, scripts):\n";
            for (size_t i = 0; i < assets->missing.size() && i < 8; ++i) {
                const auto& m = assets->missing[i];
                o << "  " << m.folder << ": " << m.count << " (for example " << join(m.examples, ", ") << ")\n";
            }
            if (assets->missing.size() > 8)
                o << "  and " << assets->missing.size() - 8 << " more folders\n";
            o << "  A missing mesh is drawn as nothing or a red '!', a missing texture as purple; the folder usually "
                 "names the mod. Reinstall it, or install the mod it needs.\n";
        }
    }
    if (!r.notListed.empty())
        o << "\nLooked for and not found, only counted (this is usual): " << r.notListed << "\n";
    if (!r.looseFolders.empty())
        o << "\nLoose files the game opened, by folder: " << r.looseFolders
          << "\n  With Compact=0 the log names them, and this app says which replace an archive's copy.\n";
    else if (!r.looseFiles.empty()) {
        o << "\nLoose files the game opened: " << r.looseFiles.size();
        if (!assets) {
            o << ". Scan the load order in the app to see which replace an archive's copy.\n";
        } else if (!assets->overrideTotal) {
            o << "; none of them replaces a file that an archive also has.\n";
        } else {
            o << "; " << assets->overrideTotal << " replace the copy in an archive (the loose one is what the game "
                 "reads):\n";
            for (size_t i = 0; i < assets->overrides.size() && i < 8; ++i) {
                const auto& v = assets->overrides[i];
                o << "  " << v.mod << ": " << v.files << (v.files == 1 ? " file" : " files") << " over ";
                for (size_t k = 0; k < v.archives.size() && k < 2; ++k)
                    o << (k ? ", " : "") << v.archives[k].first << " (" << v.archives[k].second << ")";
                if (v.archives.size() > 2)
                    o << " and " << v.archives.size() - 2 << " more archives";
                o << "; for example " << join(v.examples, ", ") << "\n";
            }
            o << "  Usually on purpose (a patch or a fix). Loose files left from an older version of a mod are a "
                 "common cause of crashes and missing walls; reinstall that mod to clear them.\n";
        }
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
    if (!r.f4seMods.empty()) {
        o << "\nF4SE mods in use, " << r.f4seMods.size() << " (their DLLs):\n  ";
        for (size_t i = 0; i < r.f4seMods.size(); ++i)
            o << (i ? ", " : "") << r.f4seMods[i].dll << (r.f4seMods[i].version.empty() ? "" : " " + r.f4seMods[i].version);
        o << "\n";
    }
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

    // The F4SE mods: what one session had and the other did not, and other versions.
    if (a.f4seMods.empty() != b.f4seMods.empty()) {
        o << "\nF4SE mods: only " << (a.f4seMods.empty() ? "B" : "A")
          << " lists them (Load Monitor 0.9.6 or newer does), so they can't be compared.\n";
    } else if (!a.f4seMods.empty()) {
        std::vector<std::string> lines;
        auto find = [](const std::vector<loadmon::F4seMod>& v, const std::string& dll) -> const loadmon::F4seMod* {
            for (const auto& m : v)
                if (iequals(m.dll, dll))
                    return &m;
            return nullptr;
        };
        auto shown = [](const loadmon::F4seMod& m) { return m.version.empty() ? std::string("no version") : m.version; };
        for (const auto& m : a.f4seMods) {
            const auto* other = find(b.f4seMods, m.dll);
            if (!other)
                lines.push_back("only in A: " + m.dll + " (" + shown(m) + ")");
            else if (other->version != m.version)
                lines.push_back("another version: " + m.dll + ", A " + shown(m) + ", B " + shown(*other));
        }
        for (const auto& m : b.f4seMods)
            if (!find(a.f4seMods, m.dll))
                lines.push_back("only in B: " + m.dll + " (" + shown(m) + ")");
        o << "\nF4SE mods: A " << a.f4seMods.size() << ", B " << b.f4seMods.size()
          << (lines.empty() ? ", the same ones and versions\n" : "\n");
        for (const auto& l : lines)
            o << "  " << l << "\n";
    }
    for (const auto* list : {&a.saveNotes, &b.saveNotes})
        if (!list->empty()) {
            o << "\nSaves loaded in " << (list == &a.saveNotes ? "A" : "B") << ", in order:\n";
            for (const auto& n : *list)
                o << "  " << n << "\n";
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
        // Each list names at most so many: the ones it only counts are added (a plugin in two lists is one).
        auto unnamed = [](size_t count, const std::vector<std::string>& names) {
            return count > names.size() ? count - names.size() : 0;
        };
        const size_t total = n.size() + unnamed(e.pluginsAddedCount, e.pluginsAdded) +
                             unnamed(e.pluginsUpdatedCount, e.pluginsUpdated);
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

LoadMonitorTimeline loadMonitorTimeline(const LoadMonitorReading& r)
{
    LoadMonitorTimeline t;
    t.end = r.lastLineAt;
    for (size_t i = 0; i < r.stages.size(); ++i) {
        const double to = i + 1 < r.stages.size() ? r.stages[i + 1].at : r.lastLineAt;
        t.stages.push_back({r.stages[i].at, std::max(to, r.stages[i].at), r.stages[i].name});
    }
    for (const auto& s : r.silences) {
        const double from = std::max(0.0, s.at - static_cast<double>(s.notedMs ? s.notedMs : s.ms) / 1000.0);
        t.silences.push_back({from, from + static_cast<double>(s.ms) / 1000.0, loadmon::duration(s.ms) + " silent, last: " + s.lastObserved});
    }
    for (const auto& h : r.hangs) {
        const double from = std::max(0.0, h.at - static_cast<double>(h.notedMs ? h.notedMs : h.ms) / 1000.0);
        t.hangs.push_back({from, from + static_cast<double>(h.ms) / 1000.0, loadmon::duration(h.ms) + " not responding"});
    }
    for (const auto& p : r.playLoads) {
        const double from = std::max(0.0, p.at - static_cast<double>(p.ms) / 1000.0);
        t.playLoads.push_back({from, p.at, "Loading during play, " + loadmon::duration(p.ms) + (p.top.empty() ? "" : ": " + p.top)});
    }
    for (const auto& pt : r.points) {
        if (pt.readMb >= 0) {
            t.reads.emplace_back(pt.at, pt.readMb);
            t.maxReadMb = std::max(t.maxReadMb, pt.readMb);
        }
        if (pt.commitGb >= 0) {
            t.commit.emplace_back(pt.at, pt.commitGb);
            t.maxCommitGb = std::max(t.maxCommitGb, pt.commitGb);
        }
    }
    for (const auto* spans : {&t.silences, &t.hangs, &t.playLoads})
        for (const auto& sp : *spans)
            t.end = std::max(t.end, sp.to);
    return t;
}

std::vector<double> timelineTicks(double end, int count)
{
    std::vector<double> out;
    if (end <= 0 || count < 1)
        return out;
    static const double steps[] = {1, 2, 5, 10, 15, 30, 60, 120, 300, 600, 900, 1800, 3600, 7200, 14400};
    double step = steps[std::size(steps) - 1];
    for (double s : steps)
        if (end / s <= count) {
            step = s;
            break;
        }
    for (double x = 0; x <= end + 1e-9; x += step)
        out.push_back(x);
    return out;
}

std::string timelineTickLabel(double seconds)
{
    const long long s = static_cast<long long>(seconds + 0.5);
    char buf[32];
    if (s < 60)
        std::snprintf(buf, sizeof(buf), "%llds", s);
    else if (s < 3600)
        std::snprintf(buf, sizeof(buf), s % 60 ? "%lld:%02lld" : "%lld min", s / 60, s % 60);
    else
        std::snprintf(buf, sizeof(buf), "%lld:%02lld h", s / 3600, (s % 3600) / 60);
    return buf;
}

namespace {
std::string xmlEscape(std::string_view text)
{
    std::string o;
    for (char c : text) {
        switch (c) {
        case '&': o += "&amp;"; break;
        case '<': o += "&lt;"; break;
        case '>': o += "&gt;"; break;
        case '"': o += "&quot;"; break;
        default: o += c;
        }
    }
    return o;
}
std::string num(double v)
{
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%.1f", v);
    return buf;
}
} // namespace

std::string loadMonitorTimelineSvg(const LoadMonitorTimeline& t, int width)
{
    // Rows: stages 8-38, silences/hangs 46-60, loading during play 66-80, reads and memory 92-212, axis 230.
    const double left = 10, right = width - 10.0, plotW = right - left;
    const double end = t.end > 0 ? t.end : 1;
    auto x = [&](double s) { return left + plotW * std::clamp(s / end, 0.0, 1.0); };
    std::ostringstream o;
    o << "<svg xmlns=\"http://www.w3.org/2000/svg\" class=\"timeline\" viewBox=\"0 0 " << width
      << " 250\" width=\"100%\" role=\"img\" aria-label=\"Load Monitor session time line\">\n";
    const char* stageFill[] = {"var(--stage-a, #2f6f4f)", "var(--stage-b, #3d8a63)"};
    for (size_t i = 0; i < t.stages.size(); ++i) {
        const auto& sp = t.stages[i];
        const double w = std::max(1.0, x(sp.to) - x(sp.from));
        o << "<g><title>" << xmlEscape(sp.label) << " (" << xmlEscape(timelineTickLabel(sp.from)) << " to "
          << xmlEscape(timelineTickLabel(sp.to)) << ")</title><rect x=\"" << num(x(sp.from)) << "\" y=\"8\" width=\""
          << num(w) << "\" height=\"30\" fill=\"" << stageFill[i % 2] << "\"/>";
        if (w > 60) // room for a label
            o << "<text x=\"" << num(x(sp.from) + 4) << "\" y=\"27\" font-size=\"11\" fill=\"#ffffff\">"
              << xmlEscape(sp.label.substr(0, static_cast<size_t>(w / 6.5))) << "</text>";
        o << "</g>\n";
    }
    auto spans = [&](const std::vector<LoadMonitorTimeline::Span>& v, double y, const char* fill) {
        for (const auto& sp : v)
            o << "<rect x=\"" << num(x(sp.from)) << "\" y=\"" << y << "\" width=\""
              << num(std::max(2.0, x(sp.to) - x(sp.from))) << "\" height=\"14\" fill=\"" << fill << "\"><title>"
              << xmlEscape(sp.label) << "</title></rect>\n";
    };
    spans(t.silences, 46, "var(--silence, #e0a030)");
    spans(t.hangs, 46, "var(--hang, #e05050)");
    spans(t.playLoads, 66, "var(--play, #4a90d9)");
    // Reads: a bar per summary, as tall as the MB read.
    const double plotTop = 92, plotH = 120;
    if (t.maxReadMb > 0)
        for (size_t i = 0; i < t.reads.size(); ++i) {
            // A summary covers the 5 s before it (after a silence, not the time since the last one).
            const double from = std::max({0.0, t.reads[i].first - 5, i ? t.reads[i - 1].first : 0.0});
            const double h = plotH * t.reads[i].second / t.maxReadMb;
            o << "<rect x=\"" << num(x(from)) << "\" y=\"" << num(plotTop + plotH - h) << "\" width=\""
              << num(std::max(1.0, x(t.reads[i].first) - x(from) - 0.5)) << "\" height=\"" << num(h)
              << "\" fill=\"var(--reads, #3ddc84)\" opacity=\"0.75\"/>\n";
        }
    // Committed memory: a line scaled to its own largest value.
    if (t.commit.size() > 1 && t.maxCommitGb > 0) {
        o << "<polyline fill=\"none\" stroke=\"var(--memory, #c678dd)\" stroke-width=\"2\" points=\"";
        for (const auto& [at, gb] : t.commit)
            o << num(x(at)) << "," << num(plotTop + plotH - plotH * gb / t.maxCommitGb) << " ";
        o << "\"/>\n";
    }
    o << "<line x1=\"" << left << "\" y1=\"" << plotTop + plotH << "\" x2=\"" << right << "\" y2=\"" << plotTop + plotH
      << "\" stroke=\"var(--axis, #888888)\"/>\n";
    for (double tick : timelineTicks(end))
        o << "<text x=\"" << num(x(tick)) << "\" y=\"230\" font-size=\"11\" text-anchor=\"middle\" "
          << "fill=\"var(--axis, #888888)\">" << xmlEscape(timelineTickLabel(tick)) << "</text>\n";
    char scale[160];
    std::snprintf(scale, sizeof(scale), "read per summary, up to %.0f MB; committed memory, up to %.1f GB",
                  t.maxReadMb, t.maxCommitGb);
    o << "<text x=\"" << left << "\" y=\"" << plotTop - 2 << "\" font-size=\"10\" fill=\"var(--axis, #888888)\">"
      << xmlEscape(scale) << "</text>\n";
    o << "</svg>";
    return o.str();
}

std::string loadMonitorHtmlReport(const std::string& title, const LoadMonitorTimeline& t, const std::string& reading)
{
    std::ostringstream o;
    o << "<!doctype html>\n<html lang=\"en\"><head><meta charset=\"utf-8\">"
         "<meta name=\"viewport\" content=\"width=device-width, initial-scale=1\">"
         "<title>"
      << xmlEscape(title)
      << "</title>\n<style>\n"
         ":root{--bg:#ffffff;--fg:#1d2420;--muted:#5d6b64;--panel:#f3f6f4;--line:#d5ddd8;--axis:#6d7a73;"
         "--stage-a:#2f6f4f;--stage-b:#3d8a63;--silence:#d08a10;--hang:#d03a3a;--play:#2f78c4;--reads:#2fae69;"
         "--memory:#9a4fbf}\n"
         "@media (prefers-color-scheme: dark){:root{--bg:#0f1311;--fg:#d7e4dc;--muted:#8aa196;--panel:#161c19;"
         "--line:#2a3530;--axis:#8aa196;--reads:#3ddc84;--memory:#c678dd;--silence:#e0a030;--hang:#ff5c5c;"
         "--play:#5cb8ff}}\n"
         "body{background:var(--bg);color:var(--fg);font:15px/1.5 system-ui,-apple-system,'Segoe UI',sans-serif;"
         "margin:0 auto;max-width:1000px;padding:16px}\n"
         "h1{font-size:20px;margin:8px 0 4px}p.sub{color:var(--muted);margin:0 0 12px}\n"
         ".card{background:var(--panel);border:1px solid var(--line);border-radius:8px;padding:12px;margin:12px 0}\n"
         ".legend{display:flex;flex-wrap:wrap;gap:12px;font-size:13px;color:var(--muted)}\n"
         ".legend span::before{content:'';display:inline-block;width:10px;height:10px;margin-right:5px;"
         "border-radius:2px;background:var(--c)}\n"
         "pre{white-space:pre-wrap;word-break:break-word;font:13px/1.45 ui-monospace,Consolas,monospace;margin:0}\n"
         "svg text{font-family:system-ui,sans-serif}\n"
         "</style></head><body>\n<h1>"
      << xmlEscape(title)
      << "</h1>\n<p class=\"sub\">Written by Fallout 4 Multiplexer Renewed from a Load Monitor log. The last thing "
         "observed is where activity stopped being visible, not a confirmed cause.</p>\n";
    if (!t.empty())
        o << "<div class=\"card\">" << loadMonitorTimelineSvg(t)
          << "\n<div class=\"legend\"><span style=\"--c:var(--stage-a)\">Stages</span>"
             "<span style=\"--c:var(--silence)\">Silences while loading</span>"
             "<span style=\"--c:var(--hang)\">Not responding</span>"
             "<span style=\"--c:var(--play)\">Loading during play</span>"
             "<span style=\"--c:var(--reads)\">Read per 5 s</span>"
             "<span style=\"--c:var(--memory)\">Committed memory</span></div></div>\n";
    o << "<div class=\"card\"><pre>" << xmlEscape(reading) << "</pre></div>\n</body></html>\n";
    return o.str();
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

std::string formatLoadTimes(const std::vector<loadmon::LoadTime>& all, size_t limit)
{
    const auto times = loadmon::settledLoadTimes(all);
    if (times.empty())
        return "No load times recorded yet (Load Monitor 0.8 or newer writes them).\n";
    std::ostringstream o;
    size_t shown = 0;
    for (auto it = times.rbegin(); it != times.rend() && shown < limit; ++it, ++shown) {
        o << it->when << "  " << it->kind;
        if (it->kind != "save not finished")
            o << " " << loadmon::duration(it->ms);
        if (!it->detail.empty())
            o << " (" << it->detail << ")";
        if (!it->order.empty())
            o << ", " << it->order;
        if (it->peakCommit)
            o << ", peak memory " << loadmon::gigabytes(it->peakCommit);
        o << "\n";
    }
    if (times.size() > shown)
        o << "(" << times.size() - shown << " older not shown)\n";
    return o.str();
}

namespace {
std::string formatLoadMonitorReadingWith(const LoadMonitorReading& r, const OutputSources* sources,
                                         const AssetIndex* assets)
{
    if (!assets)
        return formatLoadMonitorReading(r, sources);
    const auto resolved = resolveLoadMonitorAssets(r, *assets);
    return formatLoadMonitorReading(r, sources, &resolved);
}
} // namespace

std::string loadMonitorReadingOf(const fs::path& log, const OutputSources* sources, const fs::path& loadTimes,
                                 const AssetIndex* assets)
{
    std::ifstream in(log, std::ios::binary);
    if (!in)
        return {};
    const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    auto reading = readLoadMonitorLog(text);
    {
        std::error_code ec;
        const auto t = fs::last_write_time(log, ec);
        if (!ec) {
            const std::time_t tt =
                std::chrono::system_clock::to_time_t(std::chrono::clock_cast<std::chrono::system_clock>(t));
            char buf[32];
            if (const std::tm* tm = std::localtime(&tt); tm && std::strftime(buf, sizeof buf, "%Y-%m-%d %H:%M:%S", tm))
                reading.fileWritten = buf;
        }
    }
    std::string out = pathToUtf8(log.filename()) + "\n" + formatLoadMonitorReadingWith(reading, sources, assets);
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

LoadMonitorForBundle loadMonitorForBundle(const std::vector<fs::path>& folders, const OutputSources* sources,
                                          const AssetIndex* assets)
{
    LoadMonitorForBundle b;
    const auto files = findLoadMonitorFiles(folders);
    if (!files.log.empty()) {
        b.files.push_back({files.log, "load monitor/" + pathToUtf8(files.log.filename())});
        b.reading = loadMonitorReadingOf(files.log, sources, files.loadTimes, assets);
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
    std::vector<std::vector<long long>> startups(exportTimes.size()), saves(exportTimes.size()),
        plays(exportTimes.size());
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
        else if (t.kind == "in play")
            plays[i].push_back(t.ms);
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
        out[i].plays = plays[i].size();
        out[i].playMs = median(plays[i]);
    }
    return out;
}

std::string loadMonitorSuggestion()
{
    return "the Multiplexer Load Monitor, a separate F4SE mod on Nexus Mods, shows what the game is loading and logs "
           "where a long load or a hang stopped. Install it with your mod manager like any other mod; this app then "
           "reads its log.";
}

} // namespace fo4mx::diagnostics
