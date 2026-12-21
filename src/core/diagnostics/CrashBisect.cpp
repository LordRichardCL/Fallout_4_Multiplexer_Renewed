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

void nextHalf(CrashBisect& b)
{
    b.off.clear();
    if (b.candidates.size() > 1)
        b.off.assign(b.candidates.begin(), b.candidates.begin() + static_cast<long>(b.candidates.size() / 2));
}

} // namespace

CrashBisect startCrashBisect(const std::vector<std::string>& suspects)
{
    CrashBisect b;
    std::set<std::string> seen;
    for (const auto& s : suspects) {
        const std::string t = trim(s);
        if (!t.empty() && seen.insert(toLower(t)).second)
            b.candidates.push_back(t);
    }
    nextHalf(b);
    return b;
}

void recordCrashBisect(CrashBisect& b, bool crashed)
{
    if (b.candidates.size() < 2)
        return;
    ++b.round;
    std::vector<std::string> on;
    for (const auto& c : b.candidates)
        if (std::find(b.off.begin(), b.off.end(), c) == b.off.end())
            on.push_back(c);
    b.history.push_back("Session " + std::to_string(b.round) + ": " + std::to_string(b.off.size()) +
                        " switched off, " + (crashed ? "still crashed" : "no crash") + ".");
    // Still crashing without the half switched off: it is in the half left on. Otherwise in the half switched off.
    b.candidates = crashed ? on : b.off;
    nextHalf(b);
}

std::string formatCrashBisect(const CrashBisect& b, const std::map<std::string, std::vector<std::string>>& dependents)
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
    out += std::to_string(b.candidates.size()) + " plugins still suspected (about " +
           std::to_string([n = b.candidates.size()] {
               int k = 0;
               for (size_t v = 1; v < n; v *= 2)
                   ++k;
               return k;
           }()) +
           " more sessions).\n\nFor the next session, switch these off in your mod manager (" +
           std::to_string(b.off.size()) + "):\n";
    std::set<std::string> listed;
    for (const auto& p : b.off)
        listed.insert(toLower(p));
    for (const auto& p : b.off) {
        out += "  " + p + "\n";
        if (const auto it = dependents.find(toLower(p)); it != dependents.end()) {
            std::vector<std::string> extra;
            for (const auto& d : it->second)
                if (listed.insert(toLower(d)).second)
                    extra.push_back(d);
            if (!extra.empty())
                out += "    and the plugins that need it: " + join(extra, ", ") + "\n";
        }
    }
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
    out << "# Fallout 4 Multiplexer Renewed crash search\nround\t" << b.round << "\n";
    for (const auto& c : b.candidates)
        out << "candidate\t" << c << "\n";
    for (const auto& c : b.off)
        out << "off\t" << c << "\n";
    for (const auto& h : b.history)
        out << "history\t" << h << "\n";
}

} // namespace fo4mx::diagnostics
