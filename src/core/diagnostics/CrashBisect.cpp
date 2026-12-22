#include "diagnostics/CrashBisect.hpp"

#include "engine/BuildHistory.hpp"
#include "util/Platform.hpp"
#include "util/Text.hpp"

#include <algorithm>
#include <fstream>
#include <set>

namespace fo4mx::diagnostics {

namespace fs = std::filesystem;

namespace {

// `seed` and everything needing it, through any depth (names as given, each once).
std::vector<std::string> withDependents(const std::vector<std::string>& seed, const PluginDependents& dependents)
{
    std::vector<std::string> out;
    std::set<std::string> seen;
    for (const auto& p : seed)
        if (seen.insert(toLower(p)).second)
            out.push_back(p);
    for (size_t i = 0; i < out.size(); ++i)
        if (const auto it = dependents.find(toLower(out[i])); it != dependents.end())
            for (const auto& d : it->second)
                if (seen.insert(toLower(d)).second)
                    out.push_back(d);
    return out;
}

// The candidates switched off along with `half` (it and the candidates needing it).
std::vector<std::string> candidatesOff(const CrashBisect& b, const std::vector<std::string>& half,
                                       const PluginDependents& dependents)
{
    std::set<std::string> off;
    for (const auto& p : withDependents(half, dependents))
        off.insert(toLower(p));
    std::vector<std::string> out;
    for (const auto& c : b.candidates)
        if (off.count(toLower(c)))
            out.push_back(c);
    return out;
}

void nextHalf(CrashBisect& b, const PluginDependents& dependents)
{
    b.off.clear();
    const size_t n = b.candidates.size();
    if (b.finished() || n == 0)
        return;
    if (n == 1) { // every session crashed so far: is it really this one?
        b.off = b.candidates;
        return;
    }
    // The first half; if what needs it takes every candidate with it, the second half; if that too, half of
    // them without their dependents (the text then lists those to switch off as well).
    const std::vector<std::string> first(b.candidates.begin(), b.candidates.begin() + static_cast<long>(n / 2));
    const std::vector<std::string> second(b.candidates.begin() + static_cast<long>(n / 2), b.candidates.end());
    for (const auto* half : {&first, &second}) {
        auto off = candidatesOff(b, *half, dependents);
        if (off.size() < n) {
            b.off = std::move(off);
            return;
        }
    }
    b.off = first;
}

} // namespace

CrashBisect startCrashBisect(const std::vector<std::string>& suspects, const PluginDependents& dependents)
{
    CrashBisect b;
    std::set<std::string> seen;
    for (const auto& s : suspects) {
        const std::string t = trim(s);
        if (!t.empty() && seen.insert(toLower(t)).second)
            b.candidates.push_back(t);
    }
    nextHalf(b, dependents);
    return b;
}

void recordCrashBisect(CrashBisect& b, bool crashed, const PluginDependents& dependents)
{
    if (!b.active() || b.finished())
        return;
    ++b.round;
    std::set<std::string> offKeys;
    for (const auto& p : b.off)
        offKeys.insert(toLower(p));
    std::vector<std::string> on, off;
    for (const auto& c : b.candidates)
        (offKeys.count(toLower(c)) ? off : on).push_back(c);
    b.history.push_back("Session " + std::to_string(b.round) + ": " + std::to_string(b.off.size()) +
                        " switched off, " + (crashed ? "still crashed" : "no crash") + ".");
    b.cleared = b.cleared || !crashed;
    if (crashed && b.candidates.size() == 1) { // the last one off, and still a crash
        b.ruledOut = true;
        b.off.clear();
        return;
    }
    // Still crashing without the half switched off: it is in the half left on. Otherwise in the half switched off.
    auto next = crashed ? on : off;
    if (next.empty()) { // every candidate was on (or off): this session tells nothing; keep them
        b.history.back() += " Nothing ruled out.";
        next = b.candidates;
    }
    b.candidates = std::move(next);
    nextHalf(b, dependents);
}

std::vector<std::string> crashBisectSwitchOff(const CrashBisect& b, const PluginDependents& dependents)
{
    return withDependents(b.off, dependents);
}

std::string formatCrashBisect(const CrashBisect& b, const PluginDependents& dependents)
{
    if (!b.active())
        return "No crash search running.\n";
    std::string out;
    for (const auto& h : b.history)
        out += h + "\n";
    if (!b.history.empty())
        out += "\n";
    if (b.found()) {
        out += "Found: " + b.candidates[0] + ". The crash came and went with it. Switch everything back on, then "
               "update, replace or remove this plugin (and check its requirements and load order position).\n";
        return out;
    }
    if (b.ruledOut) {
        out += "None of the suspects: the game crashed with each of them switched off in turn, so the crash comes "
               "from something that was not on the list. Switch everything back on. Read Crash Log (Diagnostics) names "
               "what the crash happened in; look also at F4SE plugins (DLLs), the save and the graphics driver, or "
               "start a new search with more plugins on the list.\n";
        return out;
    }
    if (b.candidates.size() == 1) {
        out += "One suspect left: " + b.candidates[0] + ". Every session crashed so far, so it is not certain yet: one "
               "more session, with it switched off.\n\n";
    }
    int sessions = b.candidates.size() == 1 ? 1 : 0;
    for (size_t v = 1; v < b.candidates.size(); v *= 2)
        ++sessions;
    if (b.candidates.size() > 1)
        out += std::to_string(b.candidates.size()) + " plugins still suspected (about " + std::to_string(sessions) +
               (sessions == 1 ? " more session" : " more sessions") + ").\n\n";
    out += "For the next session, switch these off in your mod manager (" +
           std::to_string(crashBisectSwitchOff(b, dependents).size()) + "):\n";
    for (const auto& p : b.off)
        out += "  " + p + "\n";
    const auto all = crashBisectSwitchOff(b, dependents);
    if (all.size() > b.off.size())
        out += "    and the plugins that need them: " +
               join(std::vector<std::string>(all.begin() + static_cast<long>(b.off.size()), all.end()), ", ") + "\n";
    // Suspected too, and tested by being on this time.
    const std::set<std::string> off(all.begin(), all.end());
    std::vector<std::string> on;
    for (const auto& p : b.candidates)
        if (!off.count(p))
            on.push_back(p);
    if (!on.empty())
        out += "\nAlso suspected, but left on this time: " + join(on, ", ") + ".\n";
    out += "\nKeep the rest on. Play the way that crashed, then record whether it crashed again. Switch the "
           "plugins back on once the search is over. A save made in a session with plugins switched off can lose "
           "their data: test on a copy, or a new game.\n";
    return out;
}

std::vector<std::string> crashBisectSuspects(const BuildHistoryEntry& e)
{
    std::vector<std::string> out;
    for (const auto* list : {&e.pluginsAdded, &e.pluginsUpdated, &e.newlyCompiledNames, &e.returnedNames})
        out.insert(out.end(), list->begin(), list->end());
    return startCrashBisect(out).candidates; // de-duplicated
}

fs::path defaultCrashBisectFile()
{
    return platform::applicationDataDir() / "Multiplexer Crash Bisect.txt";
}

CrashBisect readCrashBisect(const fs::path& file)
{
    CrashBisect b;
    std::ifstream in(file, std::ios::binary);
    for (std::string line; std::getline(in, line);) {
        if (!line.empty() && line.back() == '\r')
            line.pop_back();
        const auto tab = line.find('\t');
        if (tab == std::string::npos)
            continue;
        const std::string key = line.substr(0, tab), value = line.substr(tab + 1);
        if (key == "round")
            b.round = std::atoi(value.c_str());
        else if (key == "candidate")
            b.candidates.push_back(value);
        else if (key == "off")
            b.off.push_back(value);
        else if (key == "history")
            b.history.push_back(value);
        else if (key == "cleared")
            b.cleared = value == "1";
        else if (key == "ruled out")
            b.ruledOut = value == "1";
    }
    return b;
}

void writeCrashBisect(const fs::path& file, const CrashBisect& b)
{
    std::error_code ec;
    if (!b.active()) {
        fs::remove(file, ec);
        return;
    }
    fs::create_directories(file.parent_path(), ec);
    std::ofstream out(file, std::ios::binary | std::ios::trunc);
    out << "# Fallout 4 Multiplexer Renewed crash search\nround\t" << b.round << "\ncleared\t" << (b.cleared ? 1 : 0)
        << "\nruled out\t" << (b.ruledOut ? 1 : 0) << "\n";
    for (const auto& c : b.candidates)
        out << "candidate\t" << c << "\n";
    for (const auto& c : b.off)
        out << "off\t" << c << "\n";
    for (const auto& h : b.history)
        out << "history\t" << h << "\n";
}

} // namespace fo4mx::diagnostics
