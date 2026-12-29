#pragma once

// The platform-independent part of the Fallout 4 Multiplexer Load Monitor: what kind of file a path
// is, the shared record of what was last observed, per-file read counters, and the text of the log
// and overlay lines. No Windows and no game code here, so the unit tests build it on every platform.
//
// Everything this records is something that was observed to happen (an F4SE message arrived, the game
// opened a file, the game read from a file, an F4SE callback ran). It never infers that a step has
// finished, and it never moves to a stage because time passed. The last observed operation is not a
// confirmed cause of a hang: when the game goes quiet, the work it is doing may be inside the engine,
// where no file is opened or read and nothing here can see it.

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <deque>
#include <memory>
#include <mutex>
#include <shared_mutex>
#include <set>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace fo4mx::loadmon {

// This version of the monitor (the DLL writes it in its first line; the app says when a log is older).
constexpr const char* kMonitorVersionText = "0.10.0";

// Which of two "X.Y.Z" versions is newer: <0, 0 or >0. Missing parts count as 0.
inline int compareVersions(std::string_view a, std::string_view b)
{
    for (int part = 0; part < 3; ++part) {
        auto take = [](std::string_view& s) {
            int v = 0;
            while (!s.empty() && s.front() >= '0' && s.front() <= '9') {
                v = v * 10 + (s.front() - '0');
                s.remove_prefix(1);
            }
            if (!s.empty() && s.front() == '.')
                s.remove_prefix(1);
            return v;
        };
        const int x = take(a), y = take(b);
        if (x != y)
            return x < y ? -1 : 1;
    }
    return 0;
}

// A setting that is on or off: 1/0, and true/false, yes/no, on/off. Anything else is the default. What follows a
// space or a ";" is a comment.
inline bool settingOn(std::string_view text, bool otherwise)
{
    while (!text.empty() && (text.front() == ' ' || text.front() == '\t'))
        text.remove_prefix(1);
    std::string s(text.substr(0, text.find_first_of(" \t;")));
    for (char& c : s)
        if (c >= 'A' && c <= 'Z')
            c = static_cast<char>(c + ('a' - 'A'));
    if (s == "true" || s == "yes" || s == "on")
        return true;
    if (s == "false" || s == "no" || s == "off")
        return false;
    if (s.empty() || s.find_first_not_of("0123456789") != std::string::npos)
        return otherwise;
    return s.find_first_not_of('0') != std::string::npos;
}

constexpr const char* kNotACause =
    "LAST OBSERVED OPERATION != CONFIRMED CAUSE OF HANG: the game may be working inside the engine, where "
    "this monitor sees nothing";

enum class FileKind { Plugin, Archive, Save, Loose, Other };

inline std::string lowerAscii(std::string_view s)
{
    std::string out(s);
    for (auto& c : out)
        if (c >= 'A' && c <= 'Z')
            c = static_cast<char>(c - 'A' + 'a');
    return out;
}

inline bool endsWith(std::string_view s, std::string_view tail)
{
    return s.size() >= tail.size() && s.substr(s.size() - tail.size()) == tail;
}

// The file name without its folders.
inline std::string fileName(std::string_view path)
{
    const auto cut = path.find_last_of("\\/");
    return std::string(cut == std::string_view::npos ? path : path.substr(cut + 1));
}

// Whether a lower-case path is inside the game's Data folder. dataDir is the lower-case full path of
// Data with a trailing separator; relative paths are taken from the game folder, which is how the game
// names most of its files ("Data\Textures\...").
inline bool underData(std::string_view lowerPath, std::string_view lowerDataDir)
{
    std::string p(lowerPath);
    std::replace(p.begin(), p.end(), '/', '\\');
    if (p.rfind(".\\", 0) == 0)
        p.erase(0, 2);
    if (p.rfind("data\\", 0) == 0)
        return true;
    std::string d(lowerDataDir);
    std::replace(d.begin(), d.end(), '/', '\\');
    return !d.empty() && p.rfind(d, 0) == 0;
}

// One key per file however the game spells its path: the game names the same plugin "DATA\\x.esp",
// "E:\\...\\DATA\\x.esp" and "E:/.../DATA/x.esp". Lower case, backslashes, relative to the game folder
// when inside Data.
inline std::string fileKey(std::string_view path, std::string_view lowerDataDir)
{
    std::string p = lowerAscii(path);
    std::replace(p.begin(), p.end(), '/', '\\');
    while (p.rfind(".\\", 0) == 0)
        p.erase(0, 2);
    std::string d(lowerDataDir);
    std::replace(d.begin(), d.end(), '/', '\\');
    if (!d.empty() && p.rfind(d, 0) == 0)
        p = "data\\" + p.substr(d.size());
    return p;
}

// A loose precombined mesh (Data\Meshes\Precombined\...) or previs file (Data\Vis\...): logged even with
// LooseFiles=0, since a loose one overrides the archives' and is a common cause of a crash as a cell loads.
inline bool isPrecombineOrPrevis(std::string_view path, std::string_view lowerDataDir)
{
    const std::string k = fileKey(path, lowerDataDir);
    return k.rfind("data\\meshes\\precombined\\", 0) == 0 || k.rfind("data\\vis\\", 0) == 0;
}

// Sound the game streams while it plays (the main menu's music, the radio, voices): read a little at a
// time for as long as it plays, on the sound thread. Its reads are not loading, so they do not end a
// silence (the main menu's music would hide minutes of the engine building its data). Opening one still
// counts.
inline bool isStreamedSound(std::string_view name)
{
    const std::string n = lowerAscii(name);
    return endsWith(n, ".xwm") || endsWith(n, ".wav") || endsWith(n, ".fuz");
}

inline FileKind classify(std::string_view path, std::string_view lowerDataDir)
{
    const std::string p = lowerAscii(path);
    if (endsWith(p, ".esm") || endsWith(p, ".esp") || endsWith(p, ".esl"))
        return FileKind::Plugin;
    if (endsWith(p, ".ba2"))
        return FileKind::Archive;
    if (endsWith(p, ".fos") || endsWith(p, ".ess")) // Fallout 4's own saves are .fos
        return FileKind::Save;
    return underData(p, lowerDataDir) ? FileKind::Loose : FileKind::Other;
}

inline const char* kindName(FileKind k)
{
    switch (k) {
    case FileKind::Plugin: return "plugin";
    case FileKind::Archive: return "archive";
    case FileKind::Save: return "save";
    case FileKind::Loose: return "loose file";
    default: return "file";
    }
}

// "12.3 s", "4 min 05 s", "1 h 02 min".
inline std::string duration(long long ms)
{
    if (ms < 0)
        ms = 0;
    char buf[48];
    if (ms < 60000)
        std::snprintf(buf, sizeof(buf), "%lld.%lld s", ms / 1000, ms % 1000 / 100);
    else if (ms < 3600000)
        std::snprintf(buf, sizeof(buf), "%lld min %02lld s", ms / 60000, ms % 60000 / 1000);
    else
        std::snprintf(buf, sizeof(buf), "%lld h %02lld min", ms / 3600000, ms % 3600000 / 60000);
    return buf;
}

inline std::string megabytes(std::uint64_t bytes)
{
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%.1f MB", static_cast<double>(bytes) / (1024.0 * 1024.0));
    return buf;
}

// The shared record of what was last observed. Every member is written under one lock; readers take a
// copy. Times are milliseconds since the monitor loaded.
struct Snapshot {
    std::string stage = "Starting";
    long long stageSince = 0;
    std::string current;            // the item being worked on, as last observed
    long long currentSince = 0;
    std::string previous;           // the item before it
    std::string lastCompleted;      // the last event known to have happened in full (a message, a callback)
    std::string lastPlugin;         // the last plugin file opened or read
    std::string lastArchive;        // the last archive opened or read
    long long lastActivity = -1;    // the last observation of any kind (-1: none yet)
};

class State {
public:
    // Stages change only on an observed event, never on a timer.
    void stage(std::string name, long long now)
    {
        std::lock_guard<std::mutex> lock(m_);
        if (s_.stage == name)
            return touchLocked(now);
        s_.stage = std::move(name);
        s_.stageSince = now;
        touchLocked(now);
    }

    void current(std::string item, long long now)
    {
        std::lock_guard<std::mutex> lock(m_);
        if (s_.current != item) {
            if (!s_.current.empty())
                s_.previous = std::move(s_.current);
            s_.current = std::move(item);
            s_.currentSince = now;
        }
        touchLocked(now);
    }

    void completed(std::string what, long long now)
    {
        std::lock_guard<std::mutex> lock(m_);
        s_.lastCompleted = std::move(what);
        touchLocked(now);
    }

    void plugin(std::string name)
    {
        std::lock_guard<std::mutex> lock(m_);
        s_.lastPlugin = std::move(name);
    }

    void archive(std::string name)
    {
        std::lock_guard<std::mutex> lock(m_);
        s_.lastArchive = std::move(name);
    }

    // Replaces the current item's text (its counters changed) without restarting its time.
    void refresh(std::string item, long long now)
    {
        std::lock_guard<std::mutex> lock(m_);
        s_.current = std::move(item);
        touchLocked(now);
    }

    void touch(long long now)
    {
        std::lock_guard<std::mutex> lock(m_);
        touchLocked(now);
    }

    Snapshot snapshot() const
    {
        std::lock_guard<std::mutex> lock(m_);
        return s_;
    }

private:
    void touchLocked(long long now)
    {
        if (now > s_.lastActivity)
            s_.lastActivity = now;
    }

    mutable std::mutex m_;
    Snapshot s_;
};

// The drive letter a path is on (0 for A: ... 25 for Z:); a relative path ("Data\\...") is on the Data
// folder's drive. -1 for anything else (a network path).
inline int driveIndex(std::string_view path, std::string_view lowerDataDir = {})
{
    auto letter = [](std::string_view p) -> int {
        if (p.size() >= 2 && p[1] == ':') {
            const char c = static_cast<char>(std::tolower(static_cast<unsigned char>(p[0])));
            if (c >= 'a' && c <= 'z')
                return c - 'a';
        }
        return -1;
    };
    const int own = letter(path);
    if (own >= 0)
        return own;
    if (path.rfind("\\\\", 0) == 0 || path.rfind("//", 0) == 0)
        return -1;
    return letter(lowerDataDir);
}

// One tracked file: every open of the same path shares it, so the counters are per file for the session.
struct TrackedFile {
    std::string name;  // file name only
    FileKind kind = FileKind::Other;
    std::atomic<std::uint64_t> size{0};
    std::atomic<std::uint64_t> bytes{0};
    std::atomic<std::uint64_t> reads{0};
    std::atomic<std::uint32_t> opens{0};
    std::uint64_t summarised = 0; // bytes at the last interval summary (summary thread only)
    // Archives: where in the file the last read started (~0: not known), so the app can name the file
    // inside the archive.
    std::atomic<std::uint64_t> lastOffset{~0ull};
    int drive = -1; // 0 for A: ... 25 for Z:, -1 another kind of path
    bool streamed = false; // streamed sound (isStreamedSound): its reads are not loading activity
};

// Which open handle belongs to which tracked file, for observing reads. Look-ups take a shared lock and
// touch only atomics, so the game's reading threads do not wait for each other.
class FileTable {
public:
    explicit FileTable(std::string lowerDataDir = {}) : dataDir_(std::move(lowerDataDir)) {}
    void setDataDir(std::string lowerDataDir)
    {
        std::unique_lock<std::shared_mutex> lock(m_);
        dataDir_ = std::move(lowerDataDir);
    }

    TrackedFile* opened(std::uintptr_t handle, const std::string& path, FileKind kind, std::uint64_t size)
    {
        std::unique_lock<std::shared_mutex> lock(m_);
        const std::string key = fileKey(path, dataDir_);
        auto it = byPath_.find(key);
        TrackedFile* f = nullptr;
        if (it == byPath_.end()) {
            files_.push_back(std::make_unique<TrackedFile>());
            f = files_.back().get();
            f->name = fileName(path);
            f->kind = kind;
            f->drive = driveIndex(path, dataDir_);
            f->streamed = isStreamedSound(f->name);
            byPath_.emplace(key, f);
        } else {
            f = it->second;
        }
        if (size)
            f->size.store(size, std::memory_order_relaxed);
        f->opens.fetch_add(1, std::memory_order_relaxed);
        byHandle_[handle] = f;
        return f;
    }

    // Returns the file it was, if it is one of these.
    TrackedFile* closed(std::uintptr_t handle)
    {
        TrackedFile* f = find(handle);
        if (f) {
            std::unique_lock<std::shared_mutex> lock(m_);
            byHandle_.erase(handle);
        }
        return f;
    }

    TrackedFile* find(std::uintptr_t handle) const
    {
        std::shared_lock<std::shared_mutex> lock(m_);
        const auto it = byHandle_.find(handle);
        return it == byHandle_.end() ? nullptr : it->second;
    }

    // Files read from since the last call, most bytes first: (file, bytes in the interval).
    std::vector<std::pair<const TrackedFile*, std::uint64_t>> takeInterval()
    {
        std::vector<std::pair<const TrackedFile*, std::uint64_t>> out;
        std::shared_lock<std::shared_mutex> lock(m_);
        for (const auto& f : files_) {
            const std::uint64_t now = f->bytes.load(std::memory_order_relaxed);
            if (now > f->summarised)
                out.emplace_back(f.get(), now - f->summarised);
            f->summarised = now;
        }
        std::sort(out.begin(), out.end(), [](const auto& a, const auto& b) { return a.second > b.second; });
        return out;
    }

    struct Totals {
        std::size_t files[5] = {};
        std::uint64_t reads[5] = {};
        std::uint64_t bytes[5] = {};
    };

    Totals totals() const
    {
        Totals t;
        std::shared_lock<std::shared_mutex> lock(m_);
        for (const auto& f : files_) {
            const auto k = static_cast<std::size_t>(f->kind);
            ++t.files[k];
            t.reads[k] += f->reads.load(std::memory_order_relaxed);
            t.bytes[k] += f->bytes.load(std::memory_order_relaxed);
        }
        return t;
    }

private:
    mutable std::shared_mutex m_;
    std::string dataDir_;
    std::deque<std::unique_ptr<TrackedFile>> files_;
    std::unordered_map<std::string, TrackedFile*> byPath_;
    std::unordered_map<std::uintptr_t, TrackedFile*> byHandle_;
};

// "Reading Fallout4.esm (12.0 MB of 312.4 MB requested so far)". The amount is what the game asked
// for, which is not progress: a file can be read more than once, or not in order.
inline std::string readingText(const TrackedFile& f)
{
    std::string s = "Reading " + f.name + " (" + megabytes(f.bytes.load(std::memory_order_relaxed));
    if (const std::uint64_t size = f.size.load(std::memory_order_relaxed))
        s += " of " + megabytes(size);
    return s + " read so far)";
}

// The log line for the interval summary, or empty when nothing was read.
inline std::string intervalLine(const std::vector<std::pair<const TrackedFile*, std::uint64_t>>& reads,
                                long long seconds, std::size_t shown = 4)
{
    if (reads.empty())
        return {};
    std::string s = "Reads in the last " + std::to_string(seconds) + " s: ";
    for (std::size_t i = 0; i < reads.size() && i < shown; ++i)
        s += (i ? ", " : "") + reads[i].first->name + " " + megabytes(reads[i].second);
    if (reads.size() > shown)
        s += " (+" + std::to_string(reads.size() - shown) + " more files)";
    bool onlySound = true;
    for (const auto& r : reads)
        onlySound = onlySound && r.first->streamed;
    if (onlySound)
        s += " (streamed sound only: not counted as loading)";
    return s;
}

// The watchdog's note when nothing has been observed for a while.
inline std::string quietLine(const Snapshot& s, long long now)
{
    std::string line = "No observed activity for " + duration(now - s.lastActivity) + ". Stage: " + s.stage +
                       " (for " + duration(now - s.stageSince) + "). Last observed: " +
                       (s.current.empty() ? std::string("(nothing yet)") : s.current) + ". Previous: " +
                       (s.previous.empty() ? std::string("(none)") : s.previous) + ". Last plugin: " +
                       (s.lastPlugin.empty() ? std::string("(none)") : s.lastPlugin) + ". Last archive: " +
                       (s.lastArchive.empty() ? std::string("(none)") : s.lastArchive) + ". ";
    return line + kNotACause;
}

// 0.9.6: while a save loads, the threads are looked at after these times without activity too, before the first
// note: a player who closes the game early still leaves a log that shows something.
constexpr long long kQuickChecksMs[] = {5000, 8000, 11000};

inline std::string quickCheckLine(const Snapshot& s, long long now)
{
    return "Quick check: no observed activity for " + duration(now - s.lastActivity) + ". Stage: " + s.stage + " (for " +
           duration(now - s.stageSince) + "). Last observed: " +
           (s.current.empty() ? std::string("(nothing yet)") : s.current) + ". Last plugin: " +
           (s.lastPlugin.empty() ? std::string("(none)") : s.lastPlugin) + ". Last archive: " +
           (s.lastArchive.empty() ? std::string("(none)") : s.lastArchive) + ".";
}

// The overlay's advice while a save load is silent (0.9.6): how long to wait so that the log says something.
constexpr long long kEnoughSilenceMs = 120000;

inline std::string waitLine(long long silenceMs)
{
    if (silenceMs >= kEnoughSilenceMs)
        return "This looks stuck. The log has enough now: you can close the game";
    const long long left = kEnoughSilenceMs - silenceMs;
    return std::string("It may still load. If it looks stuck, please wait ") +
           (left > 90000 ? "about 2 more minutes" : left > 40000 ? "about 1 more minute" : "a little longer") +
           " so the log can help";
}

// After a load, the heartbeat: a short line every HeartbeatSeconds that says the game is still running and
// whether its window answers Windows. A log that ends in heartbeats marked NOT RESPONDING is a hang; one that
// ends without the closing line ("Monitor unloading") after an ordinary heartbeat is a crash or a forced
// close. windowState: 1 responding, 0 not responding (for hungMs), -1 no game window found.
inline std::string heartbeatLine(const Snapshot& s, long long now, int windowState, long long hungMs)
{
    std::string line = "Still running. Game window: ";
    if (windowState > 0)
        line += "responding";
    else if (windowState == 0)
        line += "NOT RESPONDING for " + duration(hungMs);
    else
        line += "not found (minimised or not shown)";
    line += ". Stage: " + s.stage + " (for " + duration(now - s.stageSince) + ")";
    if (s.lastActivity >= 0)
        line += ". Last observed " + duration(now - s.lastActivity) + " ago: " +
                (s.current.empty() ? std::string("(nothing yet)") : s.current);
    return line;
}

// The game window stopped answering Windows (its main thread handles no messages): a hang or a long freeze.
inline std::string notRespondingLine(const Snapshot& s, long long now, long long hungMs)
{
    return "Game window NOT RESPONDING for " + duration(hungMs) +
           " (the game's main thread is not handling window messages: a hang or a long freeze). Stage: " + s.stage +
           " (for " + duration(now - s.stageSince) + "). Last observed " +
           (s.lastActivity >= 0 ? duration(now - s.lastActivity) + " ago" : std::string("never")) + ": " +
           (s.current.empty() ? std::string("(nothing yet)") : s.current) + ". " + kNotACause;
}

inline std::string respondingAgainLine(long long hungMs)
{
    return "Game window responding again after " + duration(hungMs) + " without answering";
}

// The overlay's bar: how much of the file the game is reading has been read. A real measurement for that
// one file (what the game asked for, against the file's size), not progress of the whole load: nothing
// tells how much of a load is left. Without a file being read there is nothing to measure, and the bar
// says so instead of moving.
struct BarState {
    bool measurable = false;
    double fraction = 0;
    std::string label;
};

inline BarState fileBar(const std::string& name, std::uint64_t bytes, std::uint64_t size)
{
    BarState b;
    if (name.empty() || size == 0) {
        b.label = "No file being read: the game is working in memory";
        return b;
    }
    b.measurable = true;
    b.fraction = bytes >= size ? 1.0 : static_cast<double>(bytes) / static_cast<double>(size);
    const int percent = static_cast<int>(b.fraction * 100.0);
    b.label = name + ": " + std::to_string(percent) + "% read" + (bytes > size ? " (parts read again)" : "");
    return b;
}

// A key combination from the INI ("F10", "Ctrl+X", "Ctrl+Shift+M"): a Windows virtual-key code and the
// modifiers held with it. vk 0: none (the setting is empty, "none", or not understood).
struct HotKey {
    int vk = 0;
    bool ctrl = false, shift = false, alt = false;
};

inline HotKey parseHotKey(std::string_view text)
{
    HotKey k;
    std::string t = lowerAscii(text);
    t.erase(std::remove(t.begin(), t.end(), ' '), t.end());
    if (t.empty() || t == "none" || t == "0")
        return k;
    size_t start = 0;
    std::vector<std::string> parts;
    for (size_t i = 0; i <= t.size(); ++i)
        if (i == t.size() || t[i] == '+') {
            parts.push_back(t.substr(start, i - start));
            start = i + 1;
        }
    int vk = 0;
    for (const auto& p : parts) {
        if (p == "ctrl" || p == "control")
            k.ctrl = true;
        else if (p == "shift")
            k.shift = true;
        else if (p == "alt")
            k.alt = true;
        else if (vk)
            return {}; // two keys
        else if (p.size() == 1 && ((p[0] >= 'a' && p[0] <= 'z') || (p[0] >= '0' && p[0] <= '9')))
            vk = std::toupper(static_cast<unsigned char>(p[0]));
        else if (p.size() >= 2 && p.size() <= 3 && p[0] == 'f' && std::all_of(p.begin() + 1, p.end(), [](char c) { return c >= '0' && c <= '9'; })) {
            const int n = std::stoi(p.substr(1));
            if (n < 1 || n > 24)
                return {};
            vk = 0x70 + n - 1; // VK_F1..VK_F24
        } else {
            static const std::pair<const char*, int> kNamed[] = {
                {"home", 0x24}, {"end", 0x23}, {"insert", 0x2D}, {"delete", 0x2E}, {"pageup", 0x21},
                {"pagedown", 0x22}, {"pause", 0x13}, {"scrolllock", 0x91}};
            for (const auto& [name, code] : kNamed)
                if (p == name)
                    vk = code;
            if (!vk)
                return {};
        }
    }
    k.vk = vk;
    if (!vk)
        return {};
    return k;
}

// Where the overlay sits in the game window: a corner or the middle of the top or bottom edge.
enum class Corner { TopLeft, TopCenter, TopRight, BottomLeft, BottomCenter, BottomRight };

// "TopLeft", "top left", "Top-Middle", "bottom centre"...: case, spaces, '-' and '_' do not matter, and
// middle, centre and center mean the same. Anything else: top left.
inline Corner parseCorner(std::string_view text)
{
    std::string t;
    for (char c : lowerAscii(text))
        if (c != ' ' && c != '-' && c != '_')
            t += c;
    for (const char* mid : {"middle", "centre"})
        if (auto at = t.find(mid); at != std::string::npos)
            t.replace(at, std::string(mid).size(), "center");
    if (t == "topcenter" || t == "top")
        return Corner::TopCenter;
    if (t == "topright")
        return Corner::TopRight;
    if (t == "bottomleft")
        return Corner::BottomLeft;
    if (t == "bottomcenter" || t == "bottom")
        return Corner::BottomCenter;
    if (t == "bottomright")
        return Corner::BottomRight;
    return Corner::TopLeft;
}

// The overlay's top-left corner inside a client area of the given size, `margin` from its edges.
inline std::pair<int, int> placeBox(Corner c, int clientW, int clientH, int boxW, int boxH, int margin)
{
    const bool right = c == Corner::TopRight || c == Corner::BottomRight;
    const bool center = c == Corner::TopCenter || c == Corner::BottomCenter;
    const bool bottom = c == Corner::BottomLeft || c == Corner::BottomCenter || c == Corner::BottomRight;
    int x = right ? clientW - boxW - margin : center ? (clientW - boxW) / 2 : margin;
    int y = bottom ? clientH - boxH - margin : margin;
    return {std::max(0, x), std::max(0, y)};
}

// The overlay's text, one entry per line. `memory` (empty with Memory=0) is shown above the last line.
inline std::vector<std::string> overlayLines(const Snapshot& s, long long now, const std::string& memory = {},
                                             const std::string& note = {}, const std::vector<std::string>& extra = {})
{
    std::vector<std::string> out;
    out.push_back("Multiplexer Load Monitor");
    out.push_back("Stage: " + s.stage);
    out.push_back("Current: " + (s.current.empty() ? std::string("(nothing observed yet)") : s.current));
    out.push_back("Previous: " + (s.previous.empty() ? std::string("(none)") : s.previous));
    std::string times = "On current: " + duration(s.current.empty() ? 0 : now - s.currentSince);
    if (s.lastActivity >= 0 && now - s.lastActivity >= 5000)
        times += "   No new activity: " + duration(now - s.lastActivity);
    out.push_back(times);
    for (const auto& e : extra)
        out.push_back(e);
    if (!memory.empty())
        out.push_back(memory);
    if (!note.empty())
        out.push_back(note);
    out.push_back("Last observed is not a confirmed cause");
    return out;
}

// ---- in-game overlay (exclusive full screen) --------------------------------------------------------
//
// The overlay is painted with GDI into a 32-bit top-down bitmap (bytes B, G, R, X per pixel; as a
// little-endian 32-bit word 0xXXRRGGBB), then copied into a texture in the game's own back-buffer format
// and onto the back buffer just before the frame is shown. A copy needs the same format family, so the
// pixels are rewritten for the back buffer's layout first.

enum class PixelLayout { Unsupported, Rgba8, Bgra8, Rgb10A2 };

// The layout for a DXGI_FORMAT value (numbers from dxgiformat.h), or Unsupported (HDR float formats and
// anything else: the in-game overlay is then not drawn, and the log says why).
inline PixelLayout pixelLayoutFor(std::uint32_t dxgiFormat)
{
    switch (dxgiFormat) {
    case 27: // R8G8B8A8_TYPELESS
    case 28: // R8G8B8A8_UNORM
    case 29: // R8G8B8A8_UNORM_SRGB
        return PixelLayout::Rgba8;
    case 87: // B8G8R8A8_UNORM
    case 88: // B8G8R8X8_UNORM
    case 90: // B8G8R8A8_TYPELESS
    case 91: // B8G8R8A8_UNORM_SRGB
    case 92: // B8G8R8X8_TYPELESS
    case 93: // B8G8R8X8_UNORM_SRGB
        return PixelLayout::Bgra8;
    case 23: // R10G10B10A2_TYPELESS
    case 24: // R10G10B10A2_UNORM
        return PixelLayout::Rgb10A2;
    default:
        return PixelLayout::Unsupported;
    }
}

// One GDI pixel (0x..RRGGBB) in the given layout, fully opaque, as the 32-bit word the texture holds.
inline std::uint32_t convertPixel(std::uint32_t gdi, PixelLayout layout)
{
    const std::uint32_t r = (gdi >> 16) & 0xFF, g = (gdi >> 8) & 0xFF, b = gdi & 0xFF;
    switch (layout) {
    case PixelLayout::Rgba8:
        return 0xFF000000u | (b << 16) | (g << 8) | r;
    case PixelLayout::Bgra8:
        return 0xFF000000u | (r << 16) | (g << 8) | b;
    case PixelLayout::Rgb10A2: {
        // 8 bits to 10: repeat the top bits (0xFF -> 0x3FF, 0 -> 0).
        const auto ten = [](std::uint32_t v) { return (v << 2) | (v >> 6); };
        return 0xC0000000u | (ten(b) << 20) | (ten(g) << 10) | ten(r);
    }
    default:
        return 0;
    }
}

// The swap chain's Present, per v-table: the game's swap chain and any other the process makes (an
// overlay's, ENB's) may have different v-tables, each with its own previous function to call. Entries
// are added under the caller's lock and read without one (from the render thread): an entry is written
// before the count that makes it visible.
struct PresentChain {
    struct Entry {
        const void* vtable = nullptr;
        void* previous = nullptr;
    };
    Entry entries[8];
    std::atomic<int> count{0};

    void* find(const void* vtable) const
    {
        const int n = count.load(std::memory_order_acquire);
        for (int i = 0; i < n; ++i)
            if (entries[i].vtable == vtable)
                return entries[i].previous;
        return nullptr;
    }
    // False when it is full (the v-table is then not wrapped) or already known.
    bool add(const void* vtable, void* previous)
    {
        const int n = count.load(std::memory_order_relaxed);
        if (n >= 8 || find(vtable))
            return false;
        entries[n].vtable = vtable;
        entries[n].previous = previous;
        count.store(n + 1, std::memory_order_release);
        return true;
    }
};

// ---- memory -------------------------------------------------------------------------------------------
//
// Read from Windows about once a second, never from the game's own memory manager: the game process's
// committed memory (private bytes, what counts against the page file), its working set (what is in RAM),
// both peaks, the handle count; the system's free RAM and commit charge against its limit; and, where
// DXGI 1.4 is available, the game's video memory use against the budget Windows gives it.

struct MemorySample {
    std::uint64_t commit = 0;         // process private bytes
    std::uint64_t peakCommit = 0;
    std::uint64_t workingSet = 0;
    std::uint64_t peakWorkingSet = 0;
    std::uint32_t handles = 0;
    std::uint64_t ramFree = 0;        // system
    std::uint64_t ramTotal = 0;
    std::uint64_t commitUsed = 0;     // system commit charge
    std::uint64_t commitLimit = 0;
    std::uint64_t vramUsed = 0;       // this process, local (dedicated) segment; 0 with vramBudget 0: unknown
    std::uint64_t vramBudget = 0;
};

inline std::string gigabytes(std::uint64_t bytes)
{
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%.1f GB", static_cast<double>(bytes) / (1024.0 * 1024.0 * 1024.0));
    return buf;
}

// A change in bytes, signed, in MB below 1 GB and GB above: "+350 MB", "-1.2 GB".
inline std::string memoryDelta(long long bytes)
{
    const double mb = static_cast<double>(bytes < 0 ? -bytes : bytes) / (1024.0 * 1024.0);
    char buf[32];
    if (mb >= 1024.0)
        std::snprintf(buf, sizeof(buf), "%c%.1f GB", bytes < 0 ? '-' : '+', mb / 1024.0);
    else
        std::snprintf(buf, sizeof(buf), "%c%.0f MB", bytes < 0 ? '-' : '+', mb);
    return buf;
}

// In a compact log: whether a reading stays, beside the one before that did. Every 30 s, and sooner when the
// game's memory moved by 1 GB (it climbs and falls back in some hangs) or its video memory by 5% of the budget.
inline bool memoryWorthALine(const MemorySample& before, const MemorySample& m, long long ms)
{
    const auto apart = [](std::uint64_t a, std::uint64_t b) { return a > b ? a - b : b - a; };
    return ms >= 30000 || apart(m.commit, before.commit) >= (1ull << 30) ||
           (m.vramBudget && apart(m.vramUsed, before.vramUsed) >= m.vramBudget / 20);
}

// The log's full line.
inline std::string memoryLine(const MemorySample& m)
{
    std::string s = "Memory: game " + gigabytes(m.commit) + " committed (peak " + gigabytes(m.peakCommit) +
                    "), " + gigabytes(m.workingSet) + " in RAM (peak " + gigabytes(m.peakWorkingSet) + "), " +
                    std::to_string(m.handles) + " handles; system RAM " + gigabytes(m.ramFree) + " free of " +
                    gigabytes(m.ramTotal) + ", commit " + gigabytes(m.commitUsed) + " of " + gigabytes(m.commitLimit);
    if (m.vramBudget)
        s += "; video memory " + gigabytes(m.vramUsed) + " of " + gigabytes(m.vramBudget) + " budget";
    return s;
}

// The overlay's line.
inline std::string memoryOverlayLine(const MemorySample& m)
{
    std::string s = "Memory: " + gigabytes(m.commit) + " (peak " + gigabytes(m.peakCommit) + ")   RAM free " +
                    gigabytes(m.ramFree);
    if (m.vramBudget)
        s += "   VRAM " + gigabytes(m.vramUsed) + " / " + gigabytes(m.vramBudget);
    return s;
}

// Memory growth by what was being worked on: each sample's change in committed memory is put against the
// plugin or archive being read at that time (the caller passes "" when none was read in the last few
// seconds: the growth then goes under the stage), and against the stage. It shows where memory grew, by
// time; like the rest of the monitor, it is not proof of what used it. Each report covers the time since
// the previous one (mark()): start-up, then each save load.
class MemoryTracker {
public:
    struct Growth {
        std::string what;
        long long bytes = 0; // net change while it was the one being worked on
        long long seconds = 0;
    };
    struct StageMemory {
        std::string stage;
        std::uint64_t atStart = 0;
        std::uint64_t peak = 0;
        std::uint64_t last = 0;
    };

    // One sample, taken at `now` ms while `item` was being worked on (a file name, or "" for none) in `stage`.
    // Returns the warnings that became true with it (each once, until it is no longer true).
    std::vector<std::string> sample(const MemorySample& m, long long now, const std::string& item,
                                    const std::string& stage)
    {
        std::lock_guard<std::mutex> lock(mu_);
        if (have_) {
            const long long delta = static_cast<long long>(m.commit) - static_cast<long long>(last_.commit);
            const long long secs = (now - lastAt_) / 1000;
            const std::string key = item.empty() ? "(no plugin or archive being read: " + stage + ")" : item;
            auto it = index_.find(key);
            if (it == index_.end()) {
                index_.emplace(key, growth_.size());
                growth_.push_back({key, delta, secs});
            } else {
                growth_[it->second].bytes += delta;
                growth_[it->second].seconds += secs;
            }
        }
        stageLocked(stage, m.commit);
        last_ = m;
        lastAt_ = now;
        have_ = true;
        history_.push_back({now, m.commit});
        while (history_.size() > 3600) // an hour at one sample a second
            history_.pop_front();

        // Each warning is given when its limit is crossed, and again only after the value has gone well back
        // (a value hovering at the limit gives one warning, not one each time it crosses).
        std::vector<std::string> out;
        // The system's commit charge near its limit: allocations start failing there (a page file too
        // small for the load order is a common cause of crashes while loading).
        if (m.commitLimit) {
            const std::uint64_t left = m.commitLimit - std::min(m.commitUsed, m.commitLimit);
            const std::uint64_t limit = std::max<std::uint64_t>(m.commitLimit / 10, 2ull << 30);
            if (!commitWarned_ && left < limit) {
                commitWarned_ = true;
                out.push_back("Warning: the system's commit charge is near its limit (" + gigabytes(m.commitUsed) +
                              " of " + gigabytes(m.commitLimit) +
                              "): Windows can refuse memory to the game soon. A larger page file raises the limit");
            } else if (commitWarned_ && left > limit + limit / 2) {
                commitWarned_ = false;
            }
        }
        if (m.ramTotal) {
            const std::uint64_t limit = std::max<std::uint64_t>(m.ramTotal / 20, 512ull << 20);
            if (!ramWarned_ && m.ramFree < limit) {
                ramWarned_ = true;
                out.push_back("Warning: free RAM is low (" + gigabytes(m.ramFree) + " of " + gigabytes(m.ramTotal) +
                              "): Windows is moving memory to the page file, which slows loading");
            } else if (ramWarned_ && m.ramFree > limit * 2) {
                ramWarned_ = false;
            }
        }
        if (m.vramBudget) {
            if (!vramWarned_ && m.vramUsed > m.vramBudget / 100 * 95) {
                vramWarned_ = true;
                out.push_back("Warning: video memory use is at its budget (" + gigabytes(m.vramUsed) + " of " +
                              gigabytes(m.vramBudget) + "): textures may be moved to system memory, which stutters");
            } else if (vramWarned_ && m.vramUsed < m.vramBudget / 100 * 85) {
                vramWarned_ = false;
            }
        }
        return out;
    }

    // Committed memory at (or just after) time `t`, from the last hour's samples; -1 when unknown.
    long long commitAt(long long t) const
    {
        std::lock_guard<std::mutex> lock(mu_);
        for (const auto& [at, commit] : history_)
            if (at >= t)
                return static_cast<long long>(commit);
        return have_ ? static_cast<long long>(last_.commit) : -1;
    }

    // The samples of committed memory from time `t` on (of the last hour), oldest first.
    std::vector<std::uint64_t> commitsSince(long long t) const
    {
        std::lock_guard<std::mutex> lock(mu_);
        std::vector<std::uint64_t> out;
        for (const auto& [at, commit] : history_)
            if (at >= t)
                out.push_back(commit);
        return out;
    }

    // A report was written: the next one covers what happens from here (the stage in progress included).
    void mark()
    {
        std::lock_guard<std::mutex> lock(mu_);
        growth_.clear();
        index_.clear();
        stagesFrom_ = stages_.empty() ? 0 : stages_.size() - 1;
        if (!stages_.empty()) {
            auto& s = stages_.back();
            s.atStart = s.last;
            s.peak = s.last;
        }
    }

    // A stage began (an observed event): its memory is counted from the last sample.
    void stage(const std::string& name)
    {
        std::lock_guard<std::mutex> lock(mu_);
        if (have_)
            stageLocked(name, last_.commit);
    }

    // The items with the largest growth, largest first (only growth above `minBytes`).
    std::vector<Growth> top(size_t n, long long minBytes) const
    {
        std::lock_guard<std::mutex> lock(mu_);
        std::vector<Growth> g;
        for (const auto& x : growth_)
            if (x.bytes >= minBytes)
                g.push_back(x);
        std::sort(g.begin(), g.end(), [](const Growth& a, const Growth& b) {
            return a.bytes != b.bytes ? a.bytes > b.bytes : a.what < b.what;
        });
        if (g.size() > n)
            g.resize(n);
        return g;
    }

    // The stages since the last report.
    std::vector<StageMemory> stages() const
    {
        std::lock_guard<std::mutex> lock(mu_);
        return {stages_.begin() + static_cast<std::ptrdiff_t>(std::min(stagesFrom_, stages_.size())), stages_.end()};
    }

    bool last(MemorySample& out) const
    {
        std::lock_guard<std::mutex> lock(mu_);
        out = last_;
        return have_;
    }

private:
    void stageLocked(const std::string& name, std::uint64_t commit)
    {
        if (stages_.empty() || stages_.back().stage != name)
            stages_.push_back({name, commit, commit, commit});
        auto& s = stages_.back();
        s.peak = std::max(s.peak, commit);
        s.last = commit;
    }

    mutable std::mutex mu_;
    bool have_ = false;
    MemorySample last_;
    long long lastAt_ = 0;
    std::vector<Growth> growth_;
    std::unordered_map<std::string, size_t> index_;
    std::vector<StageMemory> stages_;
    size_t stagesFrom_ = 0;
    std::deque<std::pair<long long, std::uint64_t>> history_;
    bool commitWarned_ = false, ramWarned_ = false, vramWarned_ = false;
};

// "Memory growth by what was being read ...: A.esp +1.2 GB (40 s), B.ba2 +300 MB (5 s)". Empty without any.
inline std::string growthLine(const std::vector<MemoryTracker::Growth>& g)
{
    if (g.empty())
        return {};
    std::string s = "Memory growth since the last report, by the plugin or archive being read at the time "
                    "(time-based, not proof of what used it): ";
    for (size_t i = 0; i < g.size(); ++i) {
        if (i)
            s += ", ";
        s += g[i].what + " " + memoryDelta(g[i].bytes) + " (" + std::to_string(g[i].seconds) + " s)";
    }
    return s;
}

// Committed memory that climbs, falls back to about where it began and climbs again: the same work done over
// and over (a list grown from damaged data in a loop, say), which a single start-to-end difference hides.
struct MemorySwings {
    int falls = 0;               // times it fell back after climbing 4 GB or more
    std::uint64_t high = 0;      // the highest it reached
    std::uint64_t low = 0;       // where it fell back to, the last time
    std::uint64_t last = 0;
    bool repeating() const { return falls >= 2 || (falls == 1 && last >= low + (1ull << 30)); }
};

inline MemorySwings memorySwings(const std::vector<std::uint64_t>& commits)
{
    MemorySwings m;
    if (commits.empty())
        return m;
    constexpr std::uint64_t kClimb = 4ull << 30;
    const std::uint64_t base = commits.front();
    std::uint64_t top = base;
    bool fell = false; // fell back, and has not climbed 4 GB again
    for (const std::uint64_t c : commits) {
        m.last = c;
        m.high = std::max(m.high, c);
        if (fell) {
            m.low = std::min(m.low, c);
            if (c < m.low + kClimb)
                continue;
            fell = false;
            top = c;
        }
        top = std::max(top, c);
        // Back within a third of the climb: a list being moved as it grows gives back less than that.
        if (top >= base + kClimb && c <= base + (top - base) / 3) {
            ++m.falls;
            m.low = c;
            fell = true;
        }
    }
    return m;
}

// For a silence note: what committed memory did since the silence began (no file activity seen). Growth
// means the game is still working in memory (building forms, cells, scripts); no change means it is not
// allocating: it may be computing (see the thread line that follows) or waiting; climbing and falling back
// means the same work may be repeating.
inline std::string memoryDuringSilence(long long delta, const MemorySwings& swings = {})
{
    if (swings.repeating())
        return "Committed memory climbed to " + gigabytes(swings.high) + " and fell back to " + gigabytes(swings.low) +
               (swings.falls == 1 ? std::string(" and is climbing again")
                                  : ", " + std::to_string(swings.falls) + " times so far,") +
               " during this silence: the game may be repeating the same work, so waiting longer may not help";
    const long long mb = (delta < 0 ? -delta : delta) / (1024 * 1024);
    if (mb < 16)
        return "Committed memory did not change during this silence (" + memoryDelta(delta) +
               "): the game is not allocating; it is computing or waiting (thread samples, when on, tell which)";
    if (delta > 0)
        return "Committed memory grew " + memoryDelta(delta) +
               " during this silence: the game is still working in memory (building forms, cells, scripts)";
    return "Committed memory fell " + memoryDelta(delta).substr(1) + " during this silence: the game is freeing memory";
}

// "Memory by stage: Opening plugin files 1.0 GB -> 4.2 GB (peak 4.5 GB), ...".
inline std::string stagesLine(const std::vector<MemoryTracker::StageMemory>& st)
{
    if (st.empty())
        return {};
    std::string s = "Memory by stage since the last report (committed at its start -> at its end, peak): ";
    for (size_t i = 0; i < st.size(); ++i) {
        if (i)
            s += "; ";
        s += st[i].stage + " " + gigabytes(st[i].atStart) + " -> " + gigabytes(st[i].last) + " (" +
             memoryDelta(static_cast<long long>(st[i].last) - static_cast<long long>(st[i].atStart)) + ", peak " +
             gigabytes(st[i].peak) + ")";
    }
    return s;
}

// ---- logs kept from earlier sessions -----------------------------------------------------------------
//
// The log is replaced at each start; the one before is moved to the "MultiplexerLoadMonitor Logs" folder
// beside it under the time it was last written, so the log of a hang survives starting the game again to
// retry. The newest KeepLogs (default 5) are kept.

constexpr const char* kKeptLogsFolder = "MultiplexerLoadMonitor Logs";

// "MultiplexerLoadMonitor 2026-12-19 14-10-05.log": sorts by time as text.
inline std::string keptLogName(int year, int month, int day, int hour, int minute, int second)
{
    char buf[96];
    std::snprintf(buf, sizeof(buf), "MultiplexerLoadMonitor %04d-%02d-%02d %02d-%02d-%02d.log", year, month, day, hour,
                  minute, second);
    return buf;
}

// Of the kept logs' file names, the ones to delete so that the newest `keep` stay (other files are not
// touched: only names keptLogName makes).
inline std::vector<std::string> keptLogsToRemove(std::vector<std::string> names, size_t keep)
{
    std::vector<std::string> ours;
    for (auto& n : names)
        if (n.rfind("MultiplexerLoadMonitor ", 0) == 0 && endsWith(lowerAscii(n), ".log") && n.size() == 46)
            ours.push_back(std::move(n));
    std::sort(ours.begin(), ours.end());
    if (ours.size() <= keep)
        return {};
    ours.resize(ours.size() - keep);
    return ours;
}

// ---- load times --------------------------------------------------------------------------------------
//
// One line per load in "MultiplexerLoadMonitor Load Times.tsv" beside the log, kept across sessions: when
// it ended, what (start-up: from the game process starting to the main menu; save: from PreLoadGame to
// PostLoadGame), how long, the save's name, the game's peak committed memory, and the monitor's version.
// The app puts them against its builds (Build History), so a build that made loading slower shows.

constexpr const char* kLoadTimesFile = "MultiplexerLoadMonitor Load Times.tsv";

struct LoadTime {
    std::string when;  // "2026-12-19 14:10:05" (local time)
    std::string kind;  // "start-up", "save", "save failed", "in play"; "save started" (0.9.6) as a load begins
    long long ms = 0;
    std::string detail; // the save's file name
    std::uint64_t peakCommit = 0;
    std::string version;
    std::string order; // 0.9.6, saves: "first save loaded since the game started", "loaded after ..."
};

inline std::string loadTimeLine(const LoadTime& t)
{
    std::string d = t.detail;
    std::replace(d.begin(), d.end(), '\t', ' ');
    return t.when + "\t" + t.kind + "\t" + std::to_string(t.ms) + "\t" + d + "\t" + std::to_string(t.peakCommit) +
           "\t" + t.version + (t.order.empty() ? std::string() : "\t" + t.order);
}

// False for a header, a damaged line, or anything else.
inline bool parseLoadTime(std::string_view line, LoadTime& out)
{
    if (!line.empty() && line.back() == '\r')
        line.remove_suffix(1);
    std::vector<std::string> f;
    size_t start = 0;
    for (size_t i = 0; i <= line.size(); ++i)
        if (i == line.size() || line[i] == '\t') {
            f.emplace_back(line.substr(start, i - start));
            start = i + 1;
        }
    if (f.size() < 3 || f[0].size() != 19 || f[0][4] != '-' || f[2].empty() ||
        !std::all_of(f[2].begin(), f[2].end(), [](char c) { return c >= '0' && c <= '9'; }) || f[2].size() > 12)
        return false;
    out = LoadTime{};
    out.when = f[0];
    out.kind = f[1];
    out.ms = std::stoll(f[2]);
    if (f.size() > 3)
        out.detail = f[3];
    if (f.size() > 4 && !f[4].empty() && f[4].size() < 20 &&
        std::all_of(f[4].begin(), f[4].end(), [](char c) { return c >= '0' && c <= '9'; }))
        out.peakCommit = std::stoull(f[4]);
    if (f.size() > 5)
        out.version = f[5];
    if (f.size() > 6)
        out.order = f[6];
    return true;
}

// ---- the saves of a session, and loads that never finished (0.9.6) ------------------------------------

// A save's file name without the character's name in it: "Save126_D0107_4E41_QASmoke_031013_20261229013218_50_2"
// is "Save126 (QASmoke, level 50)". The number alone is not enough: the game uses it again after an earlier
// save was loaded. A name of another form is cut at its first "_".
inline std::string shortSaveName(std::string_view file)
{
    std::vector<std::string> f;
    size_t start = 0;
    for (size_t i = 0; i <= file.size(); ++i)
        if (i == file.size() || file[i] == '_') {
            f.emplace_back(file.substr(start, i - start));
            start = i + 1;
        }
    const auto digits = [](const std::string& s, size_t least, size_t most) {
        return s.size() >= least && s.size() <= most &&
               std::all_of(s.begin(), s.end(), [](char c) { return c >= '0' && c <= '9'; });
    };
    // From the end: a number, the level, the time saved (14 digits), the time played, then the place, which can
    // have a "_" of its own. Before the place: the character's id and name, in hexadecimal.
    const size_t n = f.size();
    if (n < 7 || !digits(f[n - 3], 14, 14) || !digits(f[n - 4], 4, 10) || !digits(f[n - 2], 1, 4))
        return f.front();
    const auto coded = [](const std::string& s) {
        return s.size() >= 2 && std::all_of(s.begin(), s.end(), [](char c) {
                   return (c >= '0' && c <= '9') || (c >= 'A' && c <= 'F') || c == 'S';
               });
    };
    size_t p = 1;
    while (p < 3 && p < n - 5 && coded(f[p]))
        ++p;
    std::string place = f[p];
    for (size_t i = p + 1; i < n - 4; ++i)
        place += "_" + f[i];
    return f.front() + " (" + place + ", level " + f[n - 2] + ")";
}

// Which save was loaded before which: a save that loads only after another one is a clue no file read shows.
class SaveOrder {
public:
    // A save is being loaded: how it comes in this session.
    std::string start(const std::string& save) const
    {
        std::string s = last_.empty() ? std::string("first save loaded since the game started") : "loaded after " + last_;
        if (!refused_.empty())
            s += refused_ == save ? std::string(" (tried again after the game refused it)")
                                  : " (the game had refused " + shortSaveName(refused_) + " just before)";
        return s;
    }
    void finished(const std::string& save, bool loaded)
    {
        refused_ = loaded ? std::string() : save;
        if (loaded)
            last_ = shortSaveName(save);
    }
    void newGame()
    {
        refused_.clear();
        last_ = "a new game";
    }

private:
    std::string last_, refused_;
};

// The save loads of earlier sessions that began and never ended, from the load times file: the game crashed, or
// was closed, while the save loaded.
class SaveHistory {
public:
    // The file's lines in order, then this session's.
    void add(const LoadTime& t)
    {
        if (t.kind == "save started") {
            settle();
            pending_ = t;
        } else if (t.kind == "start-up") {
            settle();
        } else if (t.kind == "save" || t.kind == "save failed") {
            pending_ = LoadTime{};
            if (t.kind == "save")
                unfinished_.erase(t.detail);
        }
    }
    // After the file's last line: the load still open is the last session's.
    void endOfFile()
    {
        last_ = pending_;
        settle();
    }
    // The load the last session ended in, if any.
    std::string lastSessionLine() const
    {
        return last_.kind.empty() ? std::string()
                                  : "Last time, the load of " + shortSaveName(last_.detail) + " never finished (" + when(last_) +
                                        "): the game was closed or crashed while it loaded";
    }
    // As a save starts to load: it did not finish the last time it was tried.
    std::string noteAtStart(const std::string& save) const
    {
        const auto it = unfinished_.find(save);
        return it == unfinished_.end() ? std::string() : "This save never finished loading the last time (" + when(it->second) + ")";
    }
    // When it has loaded (before that is added): what differs from the time it did not.
    std::string noteWhenLoaded(const std::string& save, const std::string& order) const
    {
        const auto it = unfinished_.find(save);
        if (it == unfinished_.end())
            return {};
        std::string s = "This save loaded now (" + order + "), and never finished the last time (" + when(it->second) + ")";
        if (!it->second.order.empty() && it->second.order != order)
            s += ". The order the saves are loaded in may matter";
        return s;
    }

private:
    static std::string when(const LoadTime& t) { return t.when + (t.order.empty() ? std::string() : ", " + t.order); }
    void settle()
    {
        if (!pending_.kind.empty())
            unfinished_[pending_.detail] = pending_;
        pending_ = LoadTime{};
    }
    LoadTime pending_, last_;
    std::unordered_map<std::string, LoadTime> unfinished_; // by the save's file name
};

// The load times without the "save started" lines of loads that ended; one that never did is "save not finished".
inline std::vector<LoadTime> settledLoadTimes(const std::vector<LoadTime>& times)
{
    std::vector<LoadTime> out;
    for (size_t i = 0; i < times.size(); ++i) {
        if (times[i].kind != "save started") {
            out.push_back(times[i]);
            continue;
        }
        size_t next = i + 1;
        while (next < times.size() && times[next].kind == "in play")
            ++next;
        if (next < times.size() && (times[next].kind == "save" || times[next].kind == "save failed"))
            continue;
        out.push_back(times[i]);
        out.back().kind = "save not finished";
    }
    return out;
}

// ---- the F4SE mods in use (0.9.6) ----------------------------------------------------------------------

// Whether a loaded module is an F4SE plugin: in an "F4SE\Plugins" folder (the game's Data, or a mod's own folder
// with Mod Organizer 2).
inline bool f4sePluginPath(std::string_view path)
{
    std::string p = lowerAscii(path);
    std::replace(p.begin(), p.end(), '/', '\\');
    const size_t slash = p.rfind('\\');
    static const std::string folder = "\\f4se\\plugins";
    return slash != std::string::npos && slash >= folder.size() && endsWith(p, ".dll") &&
           p.compare(slash - folder.size(), folder.size(), folder) == 0;
}

// The file version in a DLL's version resource ("1.9.0", "1.9.0.2"), or empty when there is none.
inline std::string fixedFileVersion(std::string_view resource)
{
    const auto word = [&](size_t at) {
        std::uint32_t v = 0;
        for (size_t i = 0; i < 4; ++i)
            v |= static_cast<std::uint32_t>(static_cast<unsigned char>(resource[at + i])) << (8 * i);
        return v;
    };
    for (size_t at = 0; at + 16 <= resource.size(); at += 4) {
        if (word(at) != 0xFEEF04BDu) // VS_FIXEDFILEINFO's signature
            continue;
        const std::uint32_t high = word(at + 8), low = word(at + 12);
        if (!high && !low)
            return {};
        std::string s = std::to_string(high >> 16) + "." + std::to_string(high & 0xFFFF) + "." + std::to_string(low >> 16);
        if (low & 0xFFFF)
            s += "." + std::to_string(low & 0xFFFF);
        return s;
    }
    return {};
}

// The version an F4SE plugin gives itself (F4SEPlugin_Version), packed as F4SE packs its own; a plain small
// number is kept as one.
inline std::string packedPluginVersion(std::uint32_t v)
{
    if (v < 0x10000)
        return v ? std::to_string(v) : std::string();
    return std::to_string(v >> 24) + "." + std::to_string((v >> 16) & 0xFF) + "." + std::to_string((v >> 4) & 0xFFF);
}

struct F4seMod {
    std::string dll, version;
};

inline std::string f4seModLine(const F4seMod& m)
{
    return "F4SE mod: " + m.dll + (m.version.empty() ? std::string(" (no version)") : " " + m.version);
}

inline bool parseF4seModLine(std::string_view line, F4seMod& out)
{
    if (line.rfind("F4SE mod: ", 0) != 0)
        return false;
    const std::string rest(line.substr(10));
    const size_t dll = lowerAscii(rest).rfind(".dll");
    if (dll == std::string::npos)
        return false;
    out.dll = rest.substr(0, dll + 4);
    out.version = rest.size() > dll + 5 ? rest.substr(dll + 5) : std::string();
    if (out.version == "(no version)")
        out.version.clear();
    return true;
}

// The overlay's line while loading: how long so far and, when known, how long the same kind of load took
// last time ("Loading for 1 min 12 s (last time 3 min 10 s to the main menu)").
inline std::string elapsedLine(bool save, long long elapsedMs, long long lastMs)
{
    std::string s = (save ? "Loading the save for " : "Starting for ") + duration(elapsedMs);
    if (lastMs > 0)
        s += std::string(" (last time ") + duration(lastMs) + (save ? " for a save)" : " to the main menu)");
    return s;
}

// ---- what the threads say during a silence -----------------------------------------------------------
//
// A plain reading of the thread samples: computing in the game, waiting, or busy inside a DLL that is not
// the game's or Windows'. A guess from where the threads are, never a confirmed cause.

struct ThreadReading {
    int busiestPercent = 0;    // the CPU use of the thread judged: the save's loading thread, else the busiest
    std::string busiestModule; // the module its innermost frame is in ("Fallout4.exe", "ntdll.dll", "X.dll")
    std::string busiestModDll; // the mod's DLL it is working in ("" when the game or Windows is)
    bool loadingSave = false;  // it is the thread that loads the save
    std::string callerDll;     // the game is working, called through this mod's DLL (often only a hook)
    std::string overlayDll;    // an overlay (Steam, Discord, ...) that sits in the game's window loop
    bool callerUnknown = false; // only a DLL other mods' work passes through was seen: the stack ended there
    int samples = 0;           // how many samples in a row found it in the same DLL (0: not counted)
    long long samplesMs = 0;   // ... and over how long
    std::string stack;         // where the thread judged was, innermost first: "X.dll+0x12 <- Fallout4.exe+0x34"
};

inline bool windowsModule(std::string_view name)
{
    const std::string n = lowerAscii(name);
    static const char* kWindows[] = {"ntdll.dll",    "kernelbase.dll", "kernel32.dll", "ucrtbase.dll", "msvcrt.dll",
                                     "user32.dll",   "win32u.dll",     "gdi32.dll",    "gdi32full.dll", "combase.dll",
                                     "d3d11.dll",    "dxgi.dll",       "xinput1_3.dll", "ws2_32.dll",  "advapi32.dll",
                                     "rpcrt4.dll",   "sechost.dll",    "shell32.dll",  "ole32.dll",    "dbghelp.dll",
                                     "nvwgf2umx.dll", "amdxx64.dll",   "igd10iumd64.dll"};
    for (const char* w : kWindows)
        if (n == w)
            return true;
    // Mod Organizer 2's virtual folders are on every file call: they count as Windows' file functions.
    return n.rfind("msvcp", 0) == 0 || n.rfind("vcruntime", 0) == 0 || n.rfind("api-ms-", 0) == 0 ||
           n == "usvfs_x64.dll";
}

// Overlays and screen recorders: they are called from the game's window loop on every frame, so they are on
// the main thread's stack in every session, whatever the game is waiting for.
inline bool overlayModule(std::string_view name)
{
    const std::string n = lowerAscii(name);
    static const char* kOverlays[] = {"gameoverlayrenderer64.dll", "discordhook64.dll", "rtsshooks64.dll",
                                      "nvspcap64.dll", "graphics-hook64.dll", "igo64.dll",
                                      "eosovh-win64-shipping.dll"};
    for (const char* o : kOverlays)
        if (n == o)
            return true;
    return false;
}

// DLLs other mods' work passes through: the script extender, and fixes that take over the game's memory
// functions. On a stack with another mod's DLL, that one is named.
inline bool passedThroughModule(std::string_view name)
{
    const std::string n = lowerAscii(name);
    return n.rfind("f4se_", 0) == 0 || n == "addictol.dll" || n == "buffout4.dll" || n == "bakascrapheap.dll" ||
           n.rfind("x-cell", 0) == 0 || n.rfind("tbbmalloc", 0) == 0 || n.rfind("mimalloc", 0) == 0;
}

inline bool gameModule(std::string_view name)
{
    const std::string n = lowerAscii(name);
    return n == "fallout4.exe" || n == "fallout4vr.exe";
}

// The module names of a stack written as "A.dll+0x1 <- B.exe+0x2 <- ...", innermost first.
inline std::vector<std::string> stackModules(std::string_view stack)
{
    std::vector<std::string> out;
    size_t start = 0;
    while (start < stack.size()) {
        size_t end = stack.find(" <- ", start);
        if (end == std::string_view::npos)
            end = stack.size();
        const std::string_view frame = stack.substr(start, end - start);
        if (const size_t plus = frame.find("+0x"); plus != std::string_view::npos && plus > 0)
            out.emplace_back(frame.substr(0, plus));
        start = end + 4;
    }
    return out;
}

constexpr int kStackFrames = 24; // the most frames read of one stack

inline int stackFrames(std::string_view stack)
{
    if (stack.find("0x") == std::string_view::npos) // "could not be read"
        return 0;
    int n = 1;
    for (size_t at = stack.find(" <- "); at != std::string_view::npos; at = stack.find(" <- ", at + 4))
        ++n;
    return n;
}

// Whether a stack was read to its end: to where Windows started the thread (in ntdll.dll), or to the limit.
inline bool stackComplete(std::string_view stack)
{
    const int frames = stackFrames(stack);
    if (frames >= kStackFrames)
        return true;
    const size_t last = stack.rfind(" <- ");
    return frames >= 2 && lowerAscii(stack.substr(last + 4)).rfind("ntdll.dll+", 0) == 0;
}

// A stack is walked while its thread runs on, so a thread in a tight loop can change it under the walk, which
// then ends early. It is read again, up to `tries` times in all, until it is complete; else the longest is kept.
template <class Read, class Pause>
std::string readStackWithRetries(Read read, Pause pause, int tries)
{
    std::string best = read();
    for (int i = 1; i < tries && !stackComplete(best); ++i) {
        pause();
        std::string again = read();
        if (stackComplete(again) || stackFrames(again) > stackFrames(best))
            best = std::move(again);
    }
    return best;
}

// Fills the reading's modules from the judged thread's stack. The DLL named is the innermost one of a mod,
// before the DLLs its work passes through. When the game's own code is innermost, a mod further out is named
// only if F4SE called it (its own work, calling the game): otherwise it is likely a hook the game runs through
// all the time. An overlay is never named: it is noted apart.
inline void readStack(ThreadReading& r, std::string_view stack)
{
    const auto mods = stackModules(stack);
    r.busiestModule = mods.empty() ? std::string() : mods.front();
    r.busiestModDll.clear();
    r.callerDll.clear();
    r.overlayDll.clear();
    r.callerUnknown = false;
    std::string passedThrough, caller;
    bool game = false;
    for (const auto& m : mods) {
        if (gameModule(m)) {
            game = true;
            caller.clear();
        } else if (overlayModule(m)) {
            if (!game && passedThrough.empty())
                r.overlayDll = m;
            if (!r.overlayDll.empty())
                break; // in the window loop: what is further out only started the loop
        } else if (passedThroughModule(m)) {
            if (!caller.empty() && lowerAscii(m).rfind("f4se_", 0) == 0) {
                r.busiestModDll = caller;
                break;
            }
            if (!game && passedThrough.empty())
                passedThrough = m;
        } else if (!windowsModule(m) && lowerAscii(m) != "multiplexerloadmonitor.dll") {
            if (!game) {
                r.busiestModDll = m;
                break;
            }
            if (caller.empty())
                caller = m;
            if (r.callerDll.empty())
                r.callerDll = m;
        }
    }
    if (r.busiestModDll.empty() && r.overlayDll.empty() && !passedThrough.empty()) {
        r.busiestModDll = passedThrough;
        r.callerUnknown = !game && !stackComplete(stack);
    }
}

// One thread of a sample. `stack` is empty when it was not looked at.
struct ThreadUse {
    unsigned long tid = 0;
    int percent = 0;          // of one core
    bool main = false;
    bool loadingSave = false; // the thread F4SE's PreLoadGame message came on
    std::string stack;
};

// Which thread says what the game is doing. While a save loads that is the thread loading it: the main
// thread only draws the loading screen then, and uses a whole core doing it. Otherwise the busiest thread;
// of threads about equally busy (within 10%), one that is in a mod's DLL.
inline ThreadReading judgeThreads(const std::vector<ThreadUse>& threads)
{
    const ThreadUse* loading = nullptr;
    for (const auto& t : threads)
        if (t.loadingSave)
            loading = &t;
    const auto counts = [&](const ThreadUse& t) { return !loading || loading->main || !t.main; };
    const ThreadUse* busiest = nullptr;
    for (const auto& t : threads)
        if (counts(t) && (!busiest || t.percent > busiest->percent))
            busiest = &t;
    const ThreadUse* judged = busiest;
    if (loading && (loading->percent >= 20 || !busiest || busiest->percent < 20))
        judged = loading;
    ThreadReading r;
    if (!judged)
        return r;
    const auto read = [](const ThreadUse& t) {
        ThreadReading x;
        x.busiestPercent = t.percent;
        x.loadingSave = t.loadingSave;
        x.stack = t.stack;
        readStack(x, t.stack);
        return x;
    };
    r = read(*judged);
    if (judged == loading || !r.busiestModDll.empty())
        return r;
    for (const auto& t : threads)
        if (counts(t) && t.percent >= 20 && t.percent + 10 >= judged->percent)
            if (ThreadReading other = read(t); !other.busiestModDll.empty())
                return other;
    return r;
}

// Counts the samples in a row that found the same DLL during one silence or hang (`episode` tells them apart).
class SameDllCounter {
public:
    void add(ThreadReading& r, long long episode, long long now)
    {
        const std::string dll = lowerAscii(r.busiestModDll);
        // A sample whose caller is unknown says nothing against the mod found before it.
        if (r.callerUnknown && episode == episode_ && !dll_.empty() && dll != dll_)
            return;
        if (dll != dll_ || episode != episode_) {
            dll_ = dll;
            episode_ = episode;
            count_ = 0;
            since_ = now;
        }
        if (dll.empty())
            return;
        r.samples = ++count_;
        r.samplesMs = now - since_;
    }

private:
    std::string dll_;
    long long episode_ = -1, since_ = 0;
    int count_ = 0;
};

// The same DLL for this long, not only in the quick checks of a silence's first seconds.
constexpr long long kSteadyMs = 45000;

inline std::string silenceVerdict(const ThreadReading& r)
{
    const std::string percent = std::to_string(r.busiestPercent) + "%";
    if (r.busiestPercent < 2) {
        if (r.loadingSave)
            return "Waiting: the thread loading the save is not using the CPU" +
                   (r.busiestModDll.empty() ? std::string() : ", and it is inside " + r.busiestModDll) +
                   ". If this lasts for minutes, the game may be stuck (a deadlock)";
        return "Waiting: no thread is using the CPU. If this lasts for minutes, the game may be stuck (a deadlock)";
    }
    if (r.busiestPercent >= 20 && !r.busiestModDll.empty()) {
        std::string s = "Busy inside " + r.busiestModDll + " (" + percent + " CPU)";
        if (r.loadingSave)
            s += " on the thread loading the save";
        if (r.samples >= 2)
            s += ", the same in " + std::to_string(r.samples) + " samples over " + duration(r.samplesMs);
        if (r.callerUnknown)
            return s + ". Other mods' work passes through this DLL, and what called it could not be read: the cause "
                       "may be another mod";
        if (r.samples >= 3 && r.samplesMs >= kSteadyMs)
            return s + ": it may be stuck there. Test without the mod this DLL comes from";
        return s + ", a DLL that is neither the game's nor Windows': if this lasts, test without the mod it comes from";
    }
    if (r.busiestPercent >= 20 && !r.overlayDll.empty())
        return "The main thread is only running the game's window (" + percent + " CPU). " + r.overlayDll +
               " is an overlay that is always there, so it is rarely the cause";
    if (r.busiestPercent >= 50 && (gameModule(r.busiestModule) || r.busiestModule.empty()))
        return "Working in memory (CPU busy in the game, " + percent +
               (r.callerDll.empty() ? std::string() : ", called through " + r.callerDll + ", often only a hook") +
               "): normal for a large load order";
    if (r.busiestPercent >= 50)
        return "Busy in Windows (" + r.busiestModule + ", " + percent +
               " CPU): often memory being allocated or files being found";
    return "Working slowly (" + std::string(r.loadingSave ? "the thread loading the save " : "busiest thread ") + percent +
           " CPU): the game is mostly waiting, for the disk or another thread";
}

// ---- the mods behind output plugins (0.8) -------------------------------------------------------------
//
// The app writes "MultiplexerLoadMonitor Names.tsv" with each export: one line per output plugin of the
// build, "<output>\t<the plugins most of its records come from>". The overlay then names them beside the
// file being read, so "Dummy_Plugin_05.esp" says which mods it holds.

constexpr const char* kNamesFile = "MultiplexerLoadMonitor Names.tsv";

using SourceNames = std::unordered_map<std::string, std::string>; // output (lower case) -> its sources

inline SourceNames parseSourceNames(std::string_view text)
{
    SourceNames out;
    std::size_t start = 0;
    while (start < text.size()) {
        std::size_t end = text.find('\n', start);
        if (end == std::string_view::npos)
            end = text.size();
        std::string_view line = text.substr(start, end - start);
        start = end + 1;
        if (!line.empty() && line.back() == '\r')
            line.remove_suffix(1);
        if (line.empty() || line[0] == '#')
            continue;
        const std::size_t tab = line.find('\t');
        if (tab == std::string_view::npos || tab == 0 || tab + 1 >= line.size())
            continue;
        out[lowerAscii(std::string(line.substr(0, tab)))] = std::string(line.substr(tab + 1));
    }
    return out;
}

// Where a plugin's name ends in "X (1).esp (1.0 MB ...)": after the first ".esp", ".esm" or ".esl" (0: none).
inline std::size_t nameEnd(const std::string& text)
{
    const std::string l = lowerAscii(text);
    std::size_t end = 0;
    for (const char* ext : {".esp", ".esm", ".esl"})
        if (const std::size_t at = l.find(ext); at != std::string::npos && (end == 0 || at + 4 < end))
            end = at + 4;
    return end;
}

// The plugin named in an observed item ("Reading X.esp (...)", "Opened plugin X.esp"), or empty.
inline std::string observedPluginName(const std::string& observed)
{
    for (const char* prefix : {"Reading ", "Opened plugin "}) {
        const std::string p = prefix;
        if (observed.compare(0, p.size(), p) != 0)
            continue;
        std::string name = observed.substr(p.size());
        // Without what follows it (" (1.0 MB of 2.0 MB read so far)"), not cut at a bracket of its own
        // ("Patch (1).esp").
        if (const std::size_t sp = lowerAscii(name).find(" (", nameEnd(name)); sp != std::string::npos)
            name.resize(sp);
        const std::string l = lowerAscii(name);
        if (l.size() > 4 && (l.compare(l.size() - 4, 4, ".esp") == 0 || l.compare(l.size() - 4, 4, ".esm") == 0 ||
                             l.compare(l.size() - 4, 4, ".esl") == 0))
            return name;
    }
    return {};
}

// "Mods in it: A.esp, B.esm, ..." for the output plugin being read, or empty when it is not one of the build's.
inline std::string sourceNamesLine(const SourceNames& names, const std::string& current, std::size_t limit = 90)
{
    if (names.empty())
        return {};
    const std::string plugin = observedPluginName(current);
    if (plugin.empty())
        return {};
    const auto it = names.find(lowerAscii(plugin));
    if (it == names.end())
        return {};
    std::string line = "Mods in it: " + it->second;
    if (line.size() > limit) {
        std::size_t end = limit - 3;
        while (end > 0 && (static_cast<unsigned char>(line[end]) & 0xC0) == 0x80)
            --end; // not in the middle of a letter outside ASCII
        line.resize(end);
        line += "...";
    }
    return line;
}


// ---- file access: open times, reading speed, files not found, loose files -----------------------------
//
// How long the game's file opens take (a scanner that looks at every file as it opens, such as antivirus,
// makes each one slow), how fast each drive reads, the files the game asked for under Data that were not
// there, and the loose files it opened. The app puts the last two against the mod list: a file not found
// that no mod provides is missing; a loose file that an archive also has overrides the archive's copy.

// The path under Data ("Textures\Foo.dds", its own case), or empty when the path is not in Data.
inline std::string dataRelative(std::string_view path, std::string_view lowerDataDir)
{
    std::string p(path);
    std::replace(p.begin(), p.end(), '/', '\\');
    while (p.rfind(".\\", 0) == 0)
        p.erase(0, 2);
    const std::string low = lowerAscii(p);
    if (low.rfind("data\\", 0) == 0)
        return p.substr(5);
    std::string d(lowerDataDir);
    std::replace(d.begin(), d.end(), '/', '\\');
    if (!d.empty() && low.rfind(d, 0) == 0)
        return p.substr(d.size());
    return {};
}

// Names seen once each, up to a limit (a log line per new name; the rest are only counted).
class NameOnce {
public:
    explicit NameOnce(std::size_t limit) : limit_(limit) {}
    // True the first time a name is seen while under the limit.
    bool first(const std::string& name)
    {
        const std::string key = lowerAscii(name);
        std::lock_guard<std::mutex> lock(m_);
        ++total_;
        if (seen_.size() >= limit_)
            return seen_.count(key) == 0 ? (++over_, false) : false;
        return seen_.emplace(key, 0).second;
    }
    std::size_t distinct() const
    {
        std::lock_guard<std::mutex> lock(m_);
        return seen_.size() + over_;
    }
    bool full() const
    {
        std::lock_guard<std::mutex> lock(m_);
        return seen_.size() >= limit_;
    }

private:
    mutable std::mutex m_;
    std::unordered_map<std::string, char> seen_;
    std::size_t limit_ = 0, total_ = 0, over_ = 0;
};

// Times in microseconds, kept with atomics so the game's threads never wait for each other.
struct AccessStats {
    std::atomic<std::uint64_t> opens{0}, openUs{0}, maxOpenUs{0};
    std::atomic<std::uint64_t> driveBytes[26] = {}, driveUs[26] = {}, driveReads[26] = {};
    std::mutex slowestLock;
    std::string slowest; // the path of the slowest open

    void opened(std::uint64_t us, const std::string& path)
    {
        opens.fetch_add(1, std::memory_order_relaxed);
        openUs.fetch_add(us, std::memory_order_relaxed);
        std::uint64_t prev = maxOpenUs.load(std::memory_order_relaxed);
        while (us > prev && !maxOpenUs.compare_exchange_weak(prev, us, std::memory_order_relaxed)) {
        }
        if (us > prev) {
            std::lock_guard<std::mutex> lock(slowestLock);
            slowest = path;
        }
    }
    void read(int drive, std::uint64_t bytes, std::uint64_t us)
    {
        if (drive < 0 || drive > 25)
            return;
        driveBytes[drive].fetch_add(bytes, std::memory_order_relaxed);
        driveUs[drive].fetch_add(us, std::memory_order_relaxed);
        driveReads[drive].fetch_add(1, std::memory_order_relaxed);
    }
};

inline std::string milliseconds(double ms)
{
    char buf[32];
    std::snprintf(buf, sizeof(buf), ms < 10 ? "%.2f ms" : "%.0f ms", ms);
    return buf;
}

// "File opens: 2,345 (Data and saves), average 0.40 ms, slowest 120 ms (Data\Textures\x.dds)".
inline std::string openTimesLine(std::uint64_t opens, std::uint64_t totalUs, std::uint64_t maxUs,
                                 const std::string& slowest)
{
    if (!opens)
        return {};
    std::string s = "File opens: " + std::to_string(opens) + ", average " +
                    milliseconds(static_cast<double>(totalUs) / 1000.0 / static_cast<double>(opens)) + ", slowest " +
                    milliseconds(static_cast<double>(maxUs) / 1000.0);
    if (!slowest.empty())
        s += " (" + slowest + ")";
    return s;
}

// "Reading speed: C: 820 MB/s (3.2 GB read, 4.0 s inside reads; 12,345 reads), D: ..." (drives with at least
// 1 MB read).
inline std::string readSpeedLine(const std::uint64_t* bytes, const std::uint64_t* us, const std::uint64_t* reads)
{
    std::string s;
    for (int d = 0; d < 26; ++d) {
        if (bytes[d] < (1u << 20))
            continue;
        const double seconds = static_cast<double>(us[d]) / 1e6;
        const double mbs = seconds > 0 ? static_cast<double>(bytes[d]) / (1024.0 * 1024.0) / seconds : 0;
        char buf[160];
        std::snprintf(buf, sizeof(buf), "%c: %.0f MB/s (%s read, %.1f s inside reads; %llu reads)", 'A' + d, mbs,
                      bytes[d] >= (1ull << 30) ? gigabytes(bytes[d]).c_str() : megabytes(bytes[d]).c_str(), seconds,
                      static_cast<unsigned long long>(reads[d]));
        s += (s.empty() ? "" : ", ") + std::string(buf);
    }
    return s.empty() ? s : "Reading speed: " + s;
}

inline void accessLines(AccessStats& a, std::vector<std::string>& out)
{
    std::string slowest;
    {
        std::lock_guard<std::mutex> lock(a.slowestLock);
        slowest = a.slowest;
    }
    std::uint64_t b[26], u[26], r[26];
    for (int d = 0; d < 26; ++d) {
        b[d] = a.driveBytes[d].load(std::memory_order_relaxed);
        u[d] = a.driveUs[d].load(std::memory_order_relaxed);
        r[d] = a.driveReads[d].load(std::memory_order_relaxed);
    }
    if (auto l = openTimesLine(a.opens.load(), a.openUs.load(), a.maxOpenUs.load(), slowest); !l.empty())
        out.push_back(l);
    if (auto l = readSpeedLine(b, u, r); !l.empty())
        out.push_back(l);
}

// During a silence: where in the last archive read the game was, so the app can name the file inside it
// ("Last archive position: SomeMod - Main.ba2 at byte 123456789").
inline std::string archivePositionLine(const std::string& archive, std::uint64_t offset)
{
    return "Last archive position: " + archive + " at byte " + std::to_string(offset);
}

// ---- loading during play -------------------------------------------------------------------------------
//
// F4SE does not say when a loading screen starts or ends during play (doors, fast travel), so the monitor
// times bursts of reading from plugins and archives after a save has loaded: a 5 s window with at least
// `startBytes` read starts one, a window under `endBytes` ends it.

class PlayLoadDetector {
public:
    struct Burst {
        long long startMs = 0, ms = 0;
        std::uint64_t bytes = 0;
        std::vector<std::pair<std::string, std::uint64_t>> top; // most read first
    };
    PlayLoadDetector(std::uint64_t startBytes = 24ull << 20, std::uint64_t endBytes = 4ull << 20)
        : start_(startBytes), end_(endBytes)
    {
    }
    // One window (it ended at `now`, lasted `windowMs`): true and `out` when a burst ended with it.
    bool window(long long now, long long windowMs, const std::vector<std::pair<std::string, std::uint64_t>>& reads,
                Burst& out)
    {
        std::uint64_t total = 0;
        for (const auto& r : reads)
            total += r.second;
        if (!active_) {
            if (total < start_)
                return false;
            active_ = true;
            cur_ = Burst{};
            cur_.startMs = now - windowMs;
        } else if (total < end_) {
            active_ = false;
            cur_.ms = lastEnd_ - cur_.startMs;
            std::sort(cur_.top.begin(), cur_.top.end(), [](const auto& a, const auto& b) { return a.second > b.second; });
            if (cur_.top.size() > 5)
                cur_.top.resize(5);
            out = cur_;
            return true;
        }
        cur_.bytes += total;
        lastEnd_ = now;
        for (const auto& r : reads) {
            auto it = std::find_if(cur_.top.begin(), cur_.top.end(), [&](const auto& t) { return t.first == r.first; });
            if (it == cur_.top.end())
                cur_.top.push_back(r);
            else
                it->second += r.second;
        }
        return false;
    }
    void reset() { active_ = false; }
    bool active() const { return active_; }

private:
    std::uint64_t start_, end_;
    bool active_ = false;
    long long lastEnd_ = 0;
    Burst cur_;
};

// When a new game has loaded. F4SE says when New Game was chosen, never when its world is there, so it is taken
// as loaded once at least `minMs` have passed and the game has read little (under `quietBytes` a window) for
// `quietMs`. The caller also asks that the window answers.
class NewGameWatch {
public:
    explicit NewGameWatch(long long minMs = 20000, long long quietMs = 10000, std::uint64_t quietBytes = 4ull << 20)
        : minMs_(minMs), quietMs_(quietMs), quietBytes_(quietBytes)
    {
    }
    // New Game was chosen at `at` (the same one again: nothing changes).
    void start(long long at)
    {
        if (at != startedAt_)
            startedAt_ = busyAt_ = at;
    }
    // One window of reading ended at `now`.
    void window(long long now, std::uint64_t bytes)
    {
        if (bytes >= quietBytes_)
            busyAt_ = now;
    }
    bool settled(long long now) const
    {
        return startedAt_ >= 0 && now - startedAt_ >= minMs_ && now - busyAt_ >= quietMs_;
    }

private:
    long long minMs_, quietMs_;
    std::uint64_t quietBytes_;
    long long startedAt_ = -1, busyAt_ = -1;
};

// "Loading during play: 12 s, 340.0 MB read (from +812.0 s); most from A.ba2 300.0 MB, B.esp 2.0 MB".
inline std::string playLoadLine(const PlayLoadDetector::Burst& b)
{
    char start[32];
    std::snprintf(start, sizeof(start), "+%.1f s", static_cast<double>(b.startMs) / 1000.0);
    std::string s = "Loading during play: " + duration(b.ms) + ", " + megabytes(b.bytes) + " read (from " + start +
                    ")";
    for (std::size_t i = 0; i < b.top.size(); ++i)
        s += (i ? ", " : "; most from ") + b.top[i].first + " " + megabytes(b.top[i].second);
    return s;
}

// The overlay's line while loading, with how far along it probably is from the last load of the same kind:
// "Starting for 1 min 12 s (last time 3 min 10 s: about 38%)", or "... (last time 3 min 10 s; 20 s longer
// so far)".
inline std::string progressLine(bool save, long long elapsedMs, long long lastMs)
{
    std::string s = (save ? "Loading the save for " : "Starting for ") + duration(elapsedMs);
    if (lastMs <= 0)
        return s;
    const std::string last = duration(lastMs) + (save ? " for a save" : " to the main menu");
    if (elapsedMs <= lastMs)
        return s + " (last time " + last + ": about " + std::to_string(elapsedMs * 100 / lastMs) + "%)";
    return s + " (last time " + last + "; " + duration(elapsedMs - lastMs) + " longer so far)";
}

// ---- the short report (0.9.6) ----------------------------------------------------------------------------
//
// "MultiplexerLoadMonitor Report.txt" beside the log: one page that can be pasted into a comment, without folder
// paths or the character's name. The last session's is kept beside it under kLastReportFile.

constexpr const char* kReportFile = "MultiplexerLoadMonitor Report.txt";
constexpr const char* kLastReportFile = "MultiplexerLoadMonitor Report (last session).txt";

// Windows paths in a text cut to the file's name (a folder can hold the user's name).
inline std::string withoutPaths(std::string_view text)
{
    const auto letter = [](char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); };
    const auto driveAt = [&](size_t i) {
        return i + 2 < text.size() && letter(text[i]) && text[i + 1] == ':' && (text[i + 2] == '\\' || text[i + 2] == '/') &&
               (i == 0 || !letter(text[i - 1]));
    };
    std::string out;
    for (size_t i = 0; i < text.size();) {
        if (!driveAt(i)) {
            out += text[i++];
            continue;
        }
        size_t cut = i + 2;
        for (size_t j = i + 3; j < text.size() && !driveAt(j) && std::string_view("\"<>|\r\n").find(text[j]) == std::string_view::npos; ++j)
            if (text[j] == '\\')
                cut = j;
        i = cut + 1;
    }
    return out;
}

// How far a reading of the threads can be trusted. Never "certain": it is where the threads were, not why.
inline std::string howSure(const ThreadReading& r)
{
    if (r.busiestPercent < 20 || r.busiestModDll.empty())
        return "no mod was seen at work, so none is named";
    if (r.callerUnknown)
        return "low, because what called " + r.busiestModDll + " could not be read";
    if (r.samples >= 3 && r.samplesMs >= kSteadyMs)
        return "medium, the same in " + std::to_string(r.samples) + " looks over " + duration(r.samplesMs) + " (not proof)";
    return "low, only " + std::to_string(std::max(1, r.samples)) + (r.samples > 1 ? " looks" : " look") + " in a short time";
}

struct ReportSave {
    std::string clock, name, order; // "10:50:11", shortSaveName, SaveOrder
    std::string result;             // "loaded in 22.1 s"; empty while it loads
    long long startedAt = 0;
};

struct ReportQuiet {
    long long ms = 0;    // how long nothing was seen (0: there was no silence)
    bool ended = false;  // it went on
    bool window = false; // during play: the game's window did not answer (else: no file activity while loading)
    std::string stage, lastSeen, memory;
    std::string reads;   // 0.9.8: what was read by any route meanwhile
    bool sampled = false;
    ThreadReading reading;
    std::vector<std::string> places; // 0.9.9: where the thread was in that mod's DLL, a line per place, the first ones

    // A look at the threads. One whose caller could not be read says nothing against the mod found before it.
    void look(const ThreadReading& r)
    {
        if (!r.callerUnknown || !sampled || reading.busiestModDll.empty()) {
            if (lowerAscii(r.busiestModDll) != lowerAscii(reading.busiestModDll))
                places.clear();
            reading = r;
        }
        sampled = true;
        if (r.busiestModDll.empty() || r.stack.empty() || lowerAscii(r.busiestModDll) != lowerAscii(reading.busiestModDll))
            return;
        // One line per innermost place; the longest stack seen there, which tells most about who called it.
        const auto inner = [](const std::string& s) { return s.substr(0, s.find(" <- ")); };
        for (auto& p : places)
            if (inner(p) == inner(r.stack)) {
                if (r.stack.size() > p.size())
                    p = r.stack;
                return;
            }
        if (places.size() < 5)
            places.push_back(r.stack);
    }
};

// ---- what a save and the plugins need, and what is read from the archives (0.9.7, unless Detail=0) -----
// All of it comes from files: the save's own plugin list, each plugin's own list of masters, Plugins.txt and
// Fallout4.ccc as the game process sees them, and the reads the monitor observes anyway.

inline std::vector<std::string> textLines(std::string_view text)
{
    std::vector<std::string> out;
    if (text.rfind("\xEF\xBB\xBF", 0) == 0)
        text.remove_prefix(3);
    while (!text.empty()) {
        const size_t e = text.find('\n');
        std::string_view l = text.substr(0, e);
        text.remove_prefix(e == std::string_view::npos ? text.size() : e + 1);
        while (!l.empty() && (l.back() == '\r' || l.back() == ' ' || l.back() == '\t'))
            l.remove_suffix(1);
        while (!l.empty() && (l.front() == ' ' || l.front() == '\t'))
            l.remove_prefix(1);
        if (!l.empty() && l.front() != '#')
            out.emplace_back(l);
    }
    return out;
}

// The plugins the game loads: its own, the Creation Club ones Fallout4.ccc lists, and those with a star in
// Plugins.txt. Not known when Plugins.txt could not be read or marks none (then only "in Data or not" is told).
struct ActivePlugins {
    std::vector<std::string> names;  // the starred ones, as written
    std::set<std::string> on;        // all of them, lower case
    bool known = false;
};
inline ActivePlugins activePlugins(std::string_view pluginsTxt, std::string_view ccc)
{
    ActivePlugins a;
    for (const char* base : {"fallout4.esm", "dlcrobot.esm", "dlcworkshop01.esm", "dlccoast.esm", "dlcworkshop02.esm",
                             "dlcworkshop03.esm", "dlcnukaworld.esm", "dlcultrahighresolution.esm"})
        a.on.insert(base);
    for (const auto& l : textLines(ccc))
        a.on.insert(lowerAscii(l));
    for (const auto& l : textLines(pluginsTxt)) {
        if (l.front() != '*')
            continue;
        a.names.push_back(l.substr(1));
        a.on.insert(lowerAscii(a.names.back()));
    }
    a.known = !a.names.empty();
    return a;
}

struct NeededPlugin {
    std::string name;
    bool inData = false; // there, but switched off
};
// Of the plugins named, those the game does not load. `inData(name)`: whether the file is in Data.
template <class InData>
std::vector<NeededPlugin> notLoaded(const std::vector<std::string>& needed, const ActivePlugins& active, InData&& inData)
{
    std::vector<NeededPlugin> out;
    for (const auto& n : needed) {
        const bool there = inData(n);
        if (!there || (active.known && !active.on.count(lowerAscii(n))))
            out.push_back({n, there});
    }
    return out;
}
// "ammo.esl (not in Data), Old.esp (in Data, but switched off)"
inline std::string neededText(const std::vector<NeededPlugin>& v, size_t most = 40)
{
    std::string s;
    for (size_t i = 0; i < v.size() && i < most; ++i)
        s += (i ? ", " : "") + v[i].name + (v[i].inData ? " (in Data, but switched off)" : " (not in Data)");
    if (v.size() > most)
        s += " and " + std::to_string(v.size() - most) + " more";
    return s;
}
inline std::string pluginNeedsLine(const std::string& plugin, const std::vector<NeededPlugin>& v)
{
    return "Plugin needs: " + plugin + " needs " + neededText(v);
}
inline std::string saveNeedsLine(const std::string& save, size_t all, const std::vector<NeededPlugin>& v)
{
    return "Save needs: " + save + ": " +
           (v.empty() ? "all " + std::to_string(all) + " plugins it was made with are loaded"
                      : std::to_string(v.size()) + " of the " + std::to_string(all) +
                            " plugins it was made with not loaded: " + neededText(v));
}

// Little-endian numbers and length-prefixed text out of a file's bytes; `ok` turns false at their end.
struct ByteReader {
    std::string_view b;
    size_t at = 0;
    bool ok = true;
    std::uint64_t number(int bytes)
    {
        if (!ok || b.size() - at < static_cast<size_t>(bytes)) {
            ok = false;
            return 0;
        }
        std::uint64_t v = 0;
        for (int i = 0; i < bytes; ++i)
            v |= static_cast<std::uint64_t>(static_cast<unsigned char>(b[at + static_cast<size_t>(i)])) << (8 * i);
        at += static_cast<size_t>(bytes);
        return v;
    }
    std::string text(size_t n)
    {
        if (!ok || b.size() - at < n) {
            ok = false;
            return {};
        }
        std::string s(b.substr(at, n));
        at += n;
        return s;
    }
    std::string text16() { return text(static_cast<size_t>(number(2))); }
};

// A plugin's masters, from the bytes at its start (its TES4 record). `more`: how many bytes from the start hold
// the whole record, when these are too few. False when it is not a plugin.
inline bool pluginMasters(std::string_view bytes, std::vector<std::string>& masters, std::uint64_t& more)
{
    masters.clear();
    more = 0;
    ByteReader r{bytes};
    if (r.text(4) != "TES4")
        return false;
    const std::uint64_t size = r.number(4);
    r.at = 24; // the record header
    if (bytes.size() < 24)
        return false;
    if (bytes.size() < 24 + size)
        more = 24 + size;
    r.b = bytes.substr(0, static_cast<size_t>(std::min<std::uint64_t>(bytes.size(), 24 + size)));
    while (r.ok && r.at < r.b.size()) {
        const std::string type = r.text(4);
        std::string data = r.text16();
        if (!r.ok)
            break;
        if (type == "MAST") {
            data = data.substr(0, data.find('\0'));
            if (!data.empty())
                masters.push_back(std::move(data));
        }
    }
    return true;
}

// The plugins a save (.fos) was made with. `fetch(offset, size)` returns the file's bytes there (fewer at its
// end): the list comes after a header and a screenshot, which is skipped. False when it cannot be read.
template <class Fetch>
bool savePlugins(Fetch&& fetch, std::vector<std::string>& plugins)
{
    plugins.clear();
    const std::string head = fetch(std::uint64_t{0}, size_t{65536});
    ByteReader r{head};
    if (r.text(12) != "FO4_SAVEGAME")
        return false;
    const std::uint64_t headerSize = r.number(4);
    const std::uint64_t start = r.at;
    r.number(4); // version
    r.number(4); // save number
    r.text16();  // the character's name: never kept
    r.number(4); // level
    r.text16();  // place
    r.text16();  // play time
    r.text16();  // race
    r.text(2 + 4 + 4 + 8); // sex, experience, experience for the next level, the time it was saved
    const std::uint64_t width = r.number(4), height = r.number(4);
    if (!r.ok || headerSize < r.at - start || headerSize > (1u << 20) || width > 16384 || height > 16384)
        return false;
    const std::string rest = fetch(start + headerSize + width * height * 4, size_t{1} << 20);
    ByteReader p{rest};
    p.number(1); // form version
    p.text16();  // game version
    const std::uint64_t size = p.number(4);
    const size_t from = p.at;
    for (std::uint64_t n = p.number(1); p.ok && n; --n)
        plugins.push_back(p.text16());
    if (p.ok && p.at - from < size) // light plugins, in saves of game versions that load them
        for (std::uint64_t n = p.number(2); p.ok && n; --n)
            plugins.push_back(p.text16());
    if (!p.ok || p.at - from > size) {
        plugins.clear();
        return false;
    }
    return true;
}

// What each F4SE mod stored with a save: the .f4se file beside it (0.9.8). F4SE writes a header of 20 bytes, then
// for each mod its code, the number of its parts and their length, then the parts, each with a header of 12.
struct CoSaveMod {
    std::string code; // the mod's own short name, "F4EE"; a number in hex when it is not text
    std::uint64_t bytes = 0;
    std::uint32_t parts = 0;
    bool broken = false; // its parts do not add up to its length
};
struct CoSave {
    std::vector<CoSaveMod> mods; // largest first
    std::uint64_t size = 0;
    bool damaged = false; // a mod's data is broken or cut off, or fewer or more mods than the header says
};
inline std::string coSaveCode(std::uint32_t code)
{
    if (!code)
        return "F4SE itself";
    std::string s;
    for (int i = 24; i >= 0; i -= 8)
        s += static_cast<char>((code >> i) & 0xFF);
    if (std::all_of(s.begin(), s.end(), [](char c) {
            return (c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || c == '_' || c == '-' || c == '!';
        }))
        return s;
    char hex[16];
    std::snprintf(hex, sizeof(hex), "0x%08X", static_cast<unsigned>(code));
    return hex;
}
// False when it is not such a file, or of a newer form. Only the headers are read, through a small window.
template <class Fetch>
bool readCoSave(Fetch&& fetch, std::uint64_t size, CoSave& out)
{
    out = CoSave{};
    out.size = size;
    std::string window;
    std::uint64_t windowAt = 0;
    const auto numbers = [&](std::uint64_t at, std::uint32_t* v, size_t count) {
        const size_t n = count * 4;
        if (at + n > size)
            return false;
        if (at < windowAt || at + n > windowAt + window.size()) {
            window = fetch(at, size_t{16384});
            windowAt = at;
            if (window.size() < n)
                return false;
        }
        ByteReader r{std::string_view(window).substr(static_cast<size_t>(at - windowAt), n)};
        for (size_t i = 0; i < count; ++i)
            v[i] = static_cast<std::uint32_t>(r.number(4));
        return true;
    };
    std::uint32_t h[5];
    if (!numbers(0, h, 5) || h[0] != 0x45533446u /* "F4SE" */ || h[1] != 1)
        return false;
    size_t partsLeft = 200000; // checked: more would take long, and is told by the count
    std::uint64_t at = 20;
    std::uint32_t m[3];
    while (out.mods.size() < 1000 && numbers(at, m, 3)) {
        CoSaveMod mod;
        mod.code = coSaveCode(m[0]);
        mod.parts = m[1];
        mod.bytes = m[2];
        at += 12;
        const std::uint64_t end = at + m[2];
        mod.broken = end > size;
        if (!mod.broken && m[1] <= partsLeft) {
            partsLeft -= m[1];
            std::uint64_t p = at;
            std::uint32_t part[3];
            for (std::uint32_t i = 0; i < m[1] && !mod.broken; ++i) {
                mod.broken = p + 12 > end || !numbers(p, part, 3);
                p += 12 + (mod.broken ? 0 : std::uint64_t{part[2]});
            }
            mod.broken = mod.broken || p != end;
        }
        out.damaged = out.damaged || mod.broken;
        out.mods.push_back(std::move(mod));
        at = end;
    }
    out.damaged = out.damaged || out.mods.size() != h[4];
    std::stable_sort(out.mods.begin(), out.mods.end(), [](const CoSaveMod& a, const CoSaveMod& b) { return a.bytes > b.bytes; });
    return true;
}
// Worth a look: most mods store kilobytes. A choice of this monitor's, not a limit of the game's.
constexpr std::uint64_t kLargeModData = 10ull << 20;
inline std::string coSaveLine(const std::string& save, const CoSave& c)
{
    const auto amount = [](std::uint64_t b) { return b < (1u << 20) ? std::to_string((b + 1023) / 1024) + " KB" : megabytes(b); };
    std::string s = "Mod data in the save: " + save + ": " + amount(c.size) + " from " + std::to_string(c.mods.size()) + " F4SE mods";
    std::string broken;
    for (size_t i = 0; i < c.mods.size(); ++i) {
        const auto& m = c.mods[i];
        if (i < 20)
            s += (i ? ", " : ": ") + m.code + " " + amount(m.bytes) + " in " + std::to_string(m.parts) + (m.parts == 1 ? " part" : " parts") +
                 (m.bytes >= kLargeModData ? " (LARGE)" : "");
        if (m.broken)
            broken += (broken.empty() ? "" : ", ") + m.code;
    }
    if (c.mods.size() > 20)
        s += " and " + std::to_string(c.mods.size() - 20) + " smaller";
    if (c.damaged)
        s += ". It looks DAMAGED" + (broken.empty() ? std::string(": the number of mods does not match") : ": the data of " + broken + " does not add up");
    return s;
}

// What the whole process read during a silence, from Windows' own count (0.9.8): reads by any route, also those
// of a mod that reads the files in the game's place. Files mapped into memory are not in it.
inline std::string silenceReadsLine(std::uint64_t bytes, long long ms)
{
    const double perSecond = ms > 0 ? static_cast<double>(bytes) * 1000.0 / static_cast<double>(ms) : 0.0;
    return "Read by any route during this silence: " + megabytes(bytes) +
           (bytes >= (20u << 20) && perSecond >= 1024.0 * 1024.0
                ? ". The game is still reading files in a way this monitor can't see, so this may be a slow load, not a stuck one"
                : ". Next to nothing, so it does not look like a load that is waiting for files (files mapped into memory are not counted)");
}
// The game opened archives and plugins, and none of its reads were seen. `by`: the DLL that took over the game's
// ReadFile, when that can be told.
inline std::string hiddenReadsText(const std::string& by)
{
    return "the game's file reads can't be seen in this session: " +
           (by.empty() ? std::string("another mod seems to read the files in the game's place") : by + " has taken them over") +
           ". A silence may be reading that goes unseen, and Detail=1 can't list what is read";
}

// ---- the compact log (0.10.0, Compact=1) ----------------------------------------------------------------
// Nine tenths of a full log are a line for each file opened. A compact one counts them, and keeps the last ones
// at its end, written over as others come: a log that stops short still ends with what was opened last.
class CompactLog {
public:
    static constexpr size_t kLast = 20;
    struct Write {
        std::uint64_t at = 0; // from here ...
        std::string bytes;    // ... to the file's new end
        bool cut = false;     // the file was longer
    };
    // A line that stays.
    Write keep(const std::string& line)
    {
        status_.clear(); // older than this line, and says no more than it
        Write w = end(line);
        end_ += line.size();
        return w;
    }
    // One file opened: stays while it is one of the last.
    Write file(const std::string& line)
    {
        files_.push_back(line);
        if (files_.size() > kLast)
            files_.pop_front();
        return end({});
    }
    // "Still running" and the like: takes the place of the one before.
    Write status(const std::string& line)
    {
        status_ = line;
        return end({});
    }
    // Something happened that the last files may explain: they stay, where they are.
    void settle()
    {
        end_ += lastFiles().size();
        files_.clear();
    }

private:
    std::string lastFiles() const
    {
        std::string s;
        for (const auto& f : files_)
            s += f;
        return s.empty() ? s : "-- The last files opened (a compact log does not list the others):\r\n" + s;
    }
    Write end(const std::string& line)
    {
        Write w{end_, line + lastFiles() + status_, false};
        const std::uint64_t size = w.at + w.bytes.size();
        w.cut = size < size_;
        size_ = size;
        return w;
    }
    std::deque<std::string> files_;
    std::string status_;
    std::uint64_t end_ = 0, size_ = 0; // what stays ends here; the file does
};

// How many of each: "Textures\\Shared 44, Meshes\\Actors 12 and 3 more (5)". Most first.
class Tally {
public:
    void add(const std::string& key)
    {
        std::lock_guard<std::mutex> lock(m_);
        auto& e = counts_[lowerAscii(key)];
        if (e.first.empty())
            e.first = key;
        ++e.second;
        changed_ = true;
    }
    // Empty when nothing came since the last time.
    std::string changes(size_t most)
    {
        std::lock_guard<std::mutex> lock(m_);
        if (!changed_)
            return {};
        changed_ = false;
        std::vector<std::pair<std::string, size_t>> v;
        for (const auto& [k, e] : counts_)
            v.push_back(e);
        std::sort(v.begin(), v.end(), [](const auto& a, const auto& b) { return a.second != b.second ? a.second > b.second : a.first < b.first; });
        std::string s;
        size_t rest = 0;
        for (size_t i = 0; i < v.size(); ++i)
            if (i < most)
                s += (i ? ", " : "") + v[i].first + " " + std::to_string(v[i].second);
            else
                rest += v[i].second;
        if (v.size() > most)
            s += " and " + std::to_string(v.size() - most) + " more (" + std::to_string(rest) + ")";
        return s;
    }

private:
    std::mutex m_;
    std::unordered_map<std::string, std::pair<std::string, size_t>> counts_;
    bool changed_ = false;
};
// The first two folders of a path under Data, "Textures\\Shared"; "(Data)" for a file directly in it.
inline std::string topFolder(std::string_view rel)
{
    const size_t a = rel.find('\\');
    if (a == std::string_view::npos)
        return "(Data)";
    return std::string(rel.substr(0, std::min(rel.find('\\', a + 1) == std::string_view::npos ? a : rel.find('\\', a + 1), rel.size())));
}
inline std::string extensionOf(std::string_view name)
{
    const size_t dot = name.find_last_of('.');
    return dot == std::string_view::npos ? "(no extension)" : lowerAscii(name.substr(dot));
}
// Whether a file the game did not find can matter: something it draws, animates, plays or runs. Strings files
// (looked for beside every plugin, localised or not), INIs and archives are only tried.
inline bool missingMatters(std::string_view rel)
{
    static const char* kinds[] = {".nif", ".dds", ".bgsm", ".bgem", ".hkx", ".wav", ".xwm", ".fuz", ".lip",
                                  ".pex", ".swf", ".uvd", ".tri", ".ssf", ".bto", ".btr", ".gfx"};
    if (lowerAscii(rel.substr(0, 8)) == "strings\\")
        return false;
    const std::string e = extensionOf(rel);
    return std::any_of(std::begin(kinds), std::end(kinds), [&](const char* k) { return e == k; });
}
// Names on as few lines as go: "Plugins switched on, 1 to 130 of 748: A.esp; B.esp".
inline std::vector<std::string> nameLines(const std::string& what, const std::vector<std::string>& names, size_t length = 3000)
{
    std::vector<std::string> out;
    for (size_t i = 0; i < names.size();) {
        const size_t first = i;
        std::string s;
        for (; i < names.size() && (s.empty() || s.size() + names[i].size() < length); ++i)
            s += (s.empty() ? "" : "; ") + names[i];
        out.push_back(what + ", " + std::to_string(first + 1) + " to " + std::to_string(i) + " of " + std::to_string(names.size()) + ": " + s);
    }
    return out;
}

// The parts of archives read while a save loads. The game's reading threads add to it; the detail thread writes
// what came since, about twice a second, as one line per archive with neighbouring reads joined:
// "Archive reads: SomeMod - Main.ba2 | 1F0000+20000 250000+10000" (where and how much, in hex).
class ArchiveReads {
public:
    static constexpr size_t kMost = 400000; // reads kept per session: far beyond a long load, so a loop ends
    // For a compact log: only the last ones, until they are asked for.
    void onlyLast(size_t n) { last_ = n; }
    void add(const TrackedFile* f, std::uint64_t at, std::uint64_t size)
    {
        std::lock_guard<std::mutex> lock(m_);
        if (last_ && size) {
            if (reads_.size() < last_)
                reads_.push_back({f, at, size});
            else
                reads_[next_++ % last_] = {f, at, size};
            return;
        }
        if (count_ >= kMost || !size)
            return;
        ++count_;
        reads_.push_back({f, at, size});
    }
    // Another save starts to load: what was read for the one before does not belong to it.
    void forgetLast()
    {
        std::lock_guard<std::mutex> lock(m_);
        if (!last_)
            return;
        reads_.clear();
        next_ = 0;
    }
    std::vector<std::string> lines()
    {
        std::vector<Read> reads;
        bool full = false;
        {
            std::lock_guard<std::mutex> lock(m_);
            reads.swap(reads_);
            next_ = 0;
            full = count_ >= kMost && !toldFull_;
            toldFull_ = toldFull_ || full;
        }
        std::vector<std::string> out;
        std::stable_sort(reads.begin(), reads.end(), [](const Read& a, const Read& b) {
            return a.f != b.f ? a.f->name != b.f->name ? a.f->name < b.f->name : a.f < b.f : a.at < b.at;
        });
        std::string line;
        for (size_t i = 0; i < reads.size();) {
            const TrackedFile* f = reads[i].f;
            const std::uint64_t from = reads[i].at;
            std::uint64_t to = from + reads[i].size;
            for (++i; i < reads.size() && reads[i].f == f && reads[i].at <= to; ++i)
                to = std::max(to, reads[i].at + reads[i].size);
            char range[48];
            std::snprintf(range, sizeof(range), " %llX+%llX", static_cast<unsigned long long>(from),
                          static_cast<unsigned long long>(to - from));
            if (line.empty())
                line = "Archive reads: " + f->name + " |";
            line += range;
            if (i == reads.size() || reads[i].f != f || line.size() > 3000) {
                out.push_back(std::move(line));
                line.clear();
            }
        }
        if (full)
            out.push_back("Archive reads: too many to list, no more are written this session");
        return out;
    }

private:
    struct Read {
        const TrackedFile* f;
        std::uint64_t at, size;
    };
    std::mutex m_;
    std::vector<Read> reads_;
    size_t count_ = 0, last_ = 0, next_ = 0;
    bool toldFull_ = false;
};
struct ArchiveRange {
    std::uint64_t from = 0, size = 0;
};
inline bool parseArchiveReads(std::string_view line, std::string& archive, std::vector<ArchiveRange>& ranges)
{
    constexpr std::string_view start = "Archive reads: ";
    const size_t bar = line.find(" |");
    if (line.rfind(start, 0) != 0 || bar == std::string_view::npos || bar <= start.size())
        return false;
    archive = std::string(line.substr(start.size(), bar - start.size()));
    ranges.clear();
    line.remove_prefix(bar + 2);
    ArchiveRange r;
    std::uint64_t v = 0;
    int digits = 0;
    bool second = false;
    for (size_t i = 0; i <= line.size(); ++i) {
        const char c = i < line.size() ? line[i] : ' ';
        const int d = c >= '0' && c <= '9' ? c - '0' : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
        if (d >= 0 && digits < 16) {
            v = v * 16 + static_cast<unsigned>(d);
            ++digits;
            continue;
        }
        if (c == '+' && digits) {
            r.from = v;
            second = true;
        } else {
            if (second && digits && v && v < (1ull << 40) && r.from < (1ull << 48)) // a line cut short ends in half a range
                ranges.push_back({r.from, v});
            second = false;
        }
        v = 0;
        digits = 0;
    }
    return true;
}

struct ReportData {
    std::string version, game, started; // "F4SE 0.7.9, Fallout 4 1.11.240", "2026-12-29 10:49:06"
    long long now = 0;                  // since the monitor loaded
    std::string stage, startup;         // startup: "59.9 s to the main menu"
    std::string lastSession;            // SaveHistory::lastSessionLine
    std::vector<ReportSave> saves;
    std::vector<std::string> notes;     // SaveHistory's notes
    ReportQuiet quiet;
    std::string opened, memory;         // "842 archives and 753 plugin files", the memory line
    std::vector<F4seMod> mods;
    bool modsKnown = false;
    std::string saveNeeds;                // 0.9.7 (Detail=1): what the last save needs that is not loaded
    std::vector<std::string> pluginNeeds; // "B.esp needs ammo.esl (not in Data)"
    bool detail = false;                  // Detail=1 (the default since 0.9.9)
    std::string modData;                  // 0.9.8 (Detail=1): what the F4SE mods stored with the last save
    std::string hiddenReads;              // 0.9.8: hiddenReadsText, when it is so
};

// For the report: what the author of the DLL the game was stuck in needs to look it up (0.9.9). Empty when no mod's
// DLL was found at work.
inline std::string authorPart(const ReportData& d)
{
    const ThreadReading& r = d.quiet.reading;
    if (!d.quiet.sampled || d.quiet.places.empty() || r.busiestModDll.empty())
        return {};
    const auto version = [&](const std::string& dll) {
        for (const auto& m : d.mods)
            if (lowerAscii(m.dll) == lowerAscii(dll))
                return m.version.empty() ? std::string(" (it gives no version)") : " " + m.version;
        return std::string(" (version not known)");
    };
    std::string o = "\nFor the mod author (paste this into a bug report; it is where the game was, not proof of a fault):\n";
    o += "  DLL: " + r.busiestModDll + version(r.busiestModDll) + "\n";
    o += "  Game: " + d.game + "\n";
    o += "  When: " + d.quiet.stage;
    if (!d.saves.empty() && r.loadingSave)
        o += ", " + d.saves.back().order;
    o += ", " + duration(d.quiet.ms) + (d.quiet.window ? " without an answer from the game window" : " without file activity") +
         (d.quiet.ended ? ", then it went on" : "") + "\n";
    o += "  Thread: " + std::string(r.loadingSave ? "the one loading the save" : "not the one loading a save") + ", " +
         std::to_string(r.busiestPercent) + "% of a core" +
         (r.samples > 1 ? ", in this DLL in " + std::to_string(r.samples) + " looks over " + duration(r.samplesMs) : "") + "\n";
    o += "  Where (offsets from each DLL's start, innermost first):\n";
    std::vector<std::string> others;
    for (const auto& p : d.quiet.places) {
        o += "    " + p + "\n";
        for (const auto& m : d.mods)
            if (lowerAscii(m.dll) != lowerAscii(r.busiestModDll) && (" " + lowerAscii(p)).find(" " + lowerAscii(m.dll) + "+0x") != std::string::npos &&
                std::find(others.begin(), others.end(), m.dll + version(m.dll)) == others.end())
                others.push_back(m.dll + version(m.dll));
    }
    for (size_t i = 0; i < others.size(); ++i)
        o += (i ? ", " : "  Other mods on the way there: ") + others[i] + (i + 1 == others.size() ? "\n" : "");
    if (r.callerUnknown)
        o += "  What called the DLL could not be read.\n";
    return o;
}

inline std::string reportText(const ReportData& d)
{
    std::string o = "Multiplexer Load Monitor " + d.version + ": short report\n";
    o += "Folder paths and the character's name are left out. The log beside this file, MultiplexerLoadMonitor.log, has more.\n\n";
    o += "Session: " + d.started + ", " + d.game + "\n";
    o += "Written " + duration(d.now) + " after the start, at the stage: " + d.stage + "\n";
    o += "Start-up: " + (d.startup.empty() ? std::string("the main menu was not reached yet") : d.startup) + "\n";
    if (!d.lastSession.empty())
        o += d.lastSession + "\n";

    o += "\nSaves loaded:\n";
    if (d.saves.empty())
        o += "  none\n";
    for (const auto& s : d.saves)
        o += "  " + s.clock + "  " + s.name + ": " +
             (s.result.empty() ? "NOT FINISHED after " + duration(d.now - s.startedAt) : s.result) + " (" + s.order + ")\n";
    for (const auto& n : d.notes)
        o += "  " + n + "\n";

    const bool loading = !d.saves.empty() && d.saves.back().result.empty();
    const bool stuck = d.quiet.ms > 0 && !d.quiet.ended;
    if (d.quiet.ms > 0) {
        const ThreadReading& r = d.quiet.reading;
        o += (d.quiet.window ? "\nWhere it froze:\n  The game window did not answer for " : "\nWhere it went quiet:\n  No file was read for ") +
             duration(d.quiet.ms) + " at the stage: " + d.quiet.stage +
             (d.quiet.ended ? " (then it went on)" : d.quiet.window ? " (still frozen when this was written)" : " (still quiet when this was written)") +
             "\n";
        o += "  Last file seen: " + d.quiet.lastSeen + " (not a confirmed cause)\n";
        if (d.quiet.sampled) {
            o += "  Threads: " + silenceVerdict(r) + "\n";
            o += "  How sure: " + howSure(r) + "\n";
        }
        if (!d.quiet.memory.empty())
            o += "  Memory: " + d.quiet.memory + "\n";
        if (!d.quiet.reads.empty())
            o += "  " + d.quiet.reads + "\n";
    }
    if (stuck && loading) {
        o += "\nWorth trying:\n";
        if (d.quiet.ms < kEnoughSilenceMs)
            o += "  Leave the load for 2 to 3 minutes: this is too early to tell a slow load from a stuck one.\n";
        if (d.saves.back().order.rfind("first save", 0) == 0)
            o += "  Load another save first, then this one, and tell the person helping you whether that works.\n";
        else
            o += "  Load an older save, and tell the person helping you whether that works.\n";
        if (d.quiet.sampled && d.quiet.reading.busiestPercent >= 20 && !d.quiet.reading.busiestModDll.empty() &&
            !d.quiet.reading.callerUnknown)
            o += "  Test without the mod " + d.quiet.reading.busiestModDll + " comes from. Do not save during the test.\n";
    }
    o += authorPart(d);
    // A load that never finished, now or last time (until a save loads): what would tell more.
    const bool loadedOne = std::any_of(d.saves.begin(), d.saves.end(), [](const ReportSave& s) { return s.result.rfind("loaded", 0) == 0; });
    if (!d.detail && ((stuck && loading) || (!d.lastSession.empty() && !loadedOne)))
        o += "\nFor more detail:\n  Detail is switched off (Detail=0 in MultiplexerLoadMonitor.ini). Set Detail=1, try that save once "
             "more and send the new log.\n";
    if (!d.hiddenReads.empty())
        o += "\nNote: " + d.hiddenReads + ".\n";

    if (!d.saveNeeds.empty() || !d.pluginNeeds.empty()) {
        o += "\nPlugins that are needed but not loaded:\n";
        if (!d.saveNeeds.empty())
            o += "  " + d.saveNeeds + "\n";
        for (size_t i = 0; i < d.pluginNeeds.size() && i < 15; ++i)
            o += "  " + d.pluginNeeds[i] + "\n";
        if (d.pluginNeeds.size() > 15)
            o += "  and " + std::to_string(d.pluginNeeds.size() - 15) + " more plugins (in the full log)\n";
    }
    if (!d.modData.empty())
        o += "\nStored by F4SE mods beside the last save (each mod by its own short code):\n  " + d.modData + "\n";
    o += "\nLoad order: " + (d.opened.empty() ? std::string("not read yet") : d.opened) + "\n";
    if (!d.memory.empty())
        o += d.memory + "\n";
    o += "\nF4SE mods in use";
    if (!d.modsKnown)
        o += ": not listed yet\n";
    else {
        o += " (" + std::to_string(d.mods.size()) + "):\n";
        for (const auto& m : d.mods)
            o += "  " + m.dll + (m.version.empty() ? std::string() : " " + m.version) + "\n";
    }
    return withoutPaths(o);
}

} // namespace fo4mx::loadmon
