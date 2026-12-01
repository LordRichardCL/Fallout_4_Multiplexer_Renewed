#include "diagnostics/HandleLimit.hpp"

#include "util/Platform.hpp"
#include "util/Text.hpp"

#include <algorithm>
#include <cstdlib>
#include <fstream>
#include <sstream>

namespace fo4mx::diagnostics {

namespace fs = std::filesystem;

namespace {

// The number after "key=" in `line` (digits, commas allowed), or 0.
uint64_t numberAfter(std::string_view line, std::string_view key)
{
    const auto at = line.find(key);
    if (at == std::string_view::npos)
        return 0;
    uint64_t v = 0;
    for (size_t i = at + key.size(); i < line.size(); ++i) {
        const char c = line[i];
        if (c >= '0' && c <= '9')
            v = v * 10 + uint64_t(c - '0');
        else if (c != ',')
            break;
    }
    return v;
}

std::string grouped(uint64_t v)
{
    std::string s = std::to_string(v), out;
    for (size_t i = 0; i < s.size(); ++i) {
        if (i && (s.size() - i) % 3 == 0)
            out += ',';
        out += s[i];
    }
    return out;
}

} // namespace

HandleCapRaise detectHandleCapRaise(const fs::path& gamePath)
{
    HandleCapRaise h;
    if (gamePath.empty())
        return h;
    const auto plugins = findPathCaseInsensitive(gamePath, "Data\\F4SE\\Plugins");
    if (plugins.empty())
        return h;
    if (auto dll = findPathCaseInsensitive(plugins, kHandleCapRaiseDll); !dll.empty()) {
        h.installed = true;
        h.dll = dll;
    }
    return h;
}

HandleLog parseHandleLog(std::string_view text)
{
    HandleLog r;
    size_t start = 0;
    while (start <= text.size()) {
        size_t end = text.find('\n', start);
        if (end == std::string_view::npos)
            end = text.size();
        std::string_view line = text.substr(start, end - start);
        if (!line.empty() && line.back() == '\r')
            line.remove_suffix(1);
        start = end + 1;
        if (line.empty())
            continue;
        if (const auto v = line.find("FalloutHandleCapRaise "); v != std::string_view::npos && r.version.empty()) {
            const auto rest = line.substr(v + 22);
            r.version = std::string(rest.substr(0, rest.find(' ')));
        }
        if (line.find("SUCCESS: reference-handle slots raised") != std::string_view::npos) {
            r.raised = true;
            if (const auto arrow = line.find("->"); arrow != std::string_view::npos)
                r.pool = numberAfter(line.substr(arrow), "-> ");
        } else if (line.find("SUCCESS: engine-owned reference-handle table initialized with") != std::string_view::npos) {
            r.raised = true;
            r.pool = numberAfter(line, "initialized with ");
        }
        if (line.find("ABORT") != std::string_view::npos || line.find("FATAL:") != std::string_view::npos)
            r.aborts.emplace_back(trim(std::string(line)));
        if (line.find("Addictol's legacy CreateHandle hook prevents") != std::string_view::npos)
            r.addictolBlocks = true;
        if (const auto at = line.find("handle usage: inUse="); at != std::string_view::npos) {
            HandleUsage u;
            u.when = trim(std::string(line.substr(0, at)));
            u.inUse = numberAfter(line, "inUse=");
            if (const auto slash = line.find('/', at); slash != std::string_view::npos)
                u.capacity = numberAfter(line.substr(slash), "/");
            u.free = numberAfter(line, " free=");
            u.aboveVanilla = numberAfter(line, "aboveVanilla=");
            r.peak = std::max(r.peak, u.inUse);
            r.peakAboveVanilla = std::max(r.peakAboveVanilla, u.aboveVanilla);
            if (!r.pool && u.capacity)
                r.pool = u.capacity;
            r.samples.push_back(std::move(u));
        }
    }
    if (r.addictolBlocks || (!r.aborts.empty() && !r.raised))
        r.raised = false;
    return r;
}

HandleLog readHandleLog(const fs::path& file)
{
    std::ifstream in(file, std::ios::binary);
    if (!in)
        return {};
    std::ostringstream ss;
    ss << in.rdbuf();
    return parseHandleLog(ss.str());
}

fs::path defaultHandleLog()
{
    return platform::fallout4DocumentsDir() / "F4SE" / kHandleCapRaiseLog;
}

std::string formatHandleLog(const HandleLog& log)
{
    std::string o = "Pointer Handle Limit Fix (FalloutHandleCapRaise" + (log.version.empty() ? "" : " " + log.version) +
                    ")\n\n";
    if (log.addictolBlocks)
        o += "NOT APPLIED: Addictol's older CreateHandle hook prevents the increase. Update Addictol to 1.5.0 or "
             "newer, or set [Warnings] bReferenceHandleLimit = false in Addictol's TOML, then restart the game.\n";
    else if (!log.raised && !log.aborts.empty()) {
        o += "NOT APPLIED: the game keeps its original pool of " + grouped(kVanillaReferenceHandles) +
             " reference handles. The plugin said:\n";
        for (size_t i = 0; i < log.aborts.size() && i < 5; ++i)
            o += "  " + log.aborts[i] + "\n";
        o += "An ABORT usually means another mod changes the same engine code, or the game version is not one it "
             "supports. It changes nothing then.\n";
    } else if (log.raised)
        o += "Applied: the pool of reference handles is " + grouped(log.pool ? log.pool : kRaisedReferenceHandles) +
             " (the game's own is " + grouped(kVanillaReferenceHandles) + ").\n";
    else
        o += "The log does not say whether the increase was applied (the game may have stopped before it was "
             "written).\n";
    if (log.samples.empty()) {
        o += "\nNo usage reports yet: the first comes once the player is in the world, then one every five "
             "minutes.\n";
        return o;
    }
    const uint64_t cap = log.pool ? log.pool : log.samples.back().capacity;
    o += "\nHandles in use (" + std::to_string(log.samples.size()) + " report(s)):\n";
    const size_t first = log.samples.size() > 12 ? log.samples.size() - 12 : 0;
    if (first)
        o += "  ... " + std::to_string(first) + " earlier report(s)\n";
    for (size_t i = first; i < log.samples.size(); ++i) {
        const auto& s = log.samples[i];
        o += "  " + (s.when.empty() ? std::string("report ") + std::to_string(i + 1) : s.when) + ": " +
             grouped(s.inUse) + " of " + grouped(s.capacity ? s.capacity : cap) +
             (s.aboveVanilla ? " (" + grouped(s.aboveVanilla) + " above the game's own pool)" : "") + "\n";
    }
    o += "\nMost in use: " + grouped(log.peak);
    if (cap)
        o += " of " + grouped(cap) + " (" + std::to_string(log.peak * 100 / cap) + "%)";
    o += ".\n";
    if (log.peak > kVanillaReferenceHandles)
        o += "That is more than the game's own pool of " + grouped(kVanillaReferenceHandles) +
             ": without this plugin, references past that point would not have loaded.\n";
    else if (log.peak > kVanillaReferenceHandles * 9 / 10)
        o += "That is close to the game's own pool of " + grouped(kVanillaReferenceHandles) +
             ": keep this plugin installed.\n";
    if (cap && log.peak > cap * 9 / 10)
        o += "Close to the raised pool too: fewer placed references at start-up would help (the Compilation "
             "Report's Startup References row).\n";
    return o;
}

} // namespace fo4mx::diagnostics
