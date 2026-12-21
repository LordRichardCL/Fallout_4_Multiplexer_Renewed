#include "engine/PluginSwitch.hpp"

#include "diagnostics/SaveGame.hpp"
#include "engine/Session.hpp"
#include "util/FileTransaction.hpp"
#include "util/Text.hpp"

#include <fstream>
#include <iterator>
#include <unordered_set>

namespace fo4mx {

namespace fs = std::filesystem;

namespace {

std::unordered_set<std::string> keysOf(const std::vector<std::string>& names)
{
    std::unordered_set<std::string> keys;
    for (const auto& n : names)
        keys.insert(toLower(n));
    return keys;
}

} // namespace

std::string setPluginsEnabled(const std::string& text, const std::vector<std::string>& names, bool on,
                              std::vector<std::string>* changed)
{
    const auto wanted = keysOf(names);
    std::string out;
    out.reserve(text.size() + names.size());
    for (size_t start = 0; start < text.size();) {
        const size_t nl = text.find('\n', start);
        const size_t end = nl == std::string::npos ? text.size() : nl + 1;
        std::string line = text.substr(start, end - start);
        start = end;
        const auto entries = parsePluginsTxt(line);
        if (entries.size() == 1 && entries[0].active != on && wanted.count(toLower(entries[0].name))) {
            if (on)
                line.insert(line.find_first_not_of(" \t"), "*");
            else
                line.erase(line.find('*'), 1);
            if (changed)
                changed->push_back(entries[0].name);
        }
        out += line;
    }
    return out;
}

std::vector<std::string> enabledPlugins(const std::string& text)
{
    std::vector<std::string> out;
    for (const auto& e : parsePluginsTxt(text))
        if (e.active)
            out.push_back(toLower(e.name));
    return out;
}

PluginSwitchPlan planPluginSwitch(FileTransaction& tx, const Session& session, const std::vector<std::string>& names,
                                  bool on)
{
    PluginSwitchPlan plan;
    const auto& file = session.install.pluginsFile;
    std::error_code ec;
    if (file.empty() || !fs::is_regular_file(file, ec)) {
        plan.problems.push_back("the load order file (plugins.txt) was not found");
        return plan;
    }
    std::string text;
    {
        std::ifstream in(file, std::ios::binary);
        text.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
        if (!in && !in.eof()) {
            plan.problems.push_back("the load order file (plugins.txt) could not be read");
            return plan;
        }
    }
    std::vector<std::string> changed;
    const std::string after = setPluginsEnabled(text, names, on, &changed);
    if (changed.empty())
        return plan;
    const auto enabledAfter = enabledPlugins(after);
    const std::unordered_set<std::string> enabled(enabledAfter.begin(), enabledAfter.end());
    const auto switched = keysOf(changed);
    if (on) {
        for (const auto& name : changed) {
            const auto* p = session.findPlugin(name);
            if (!p) {
                plan.problems.push_back(name + " is not installed any more");
                continue;
            }
            for (const auto& m : p->header.masters) {
                const auto* master = session.findPlugin(m.name);
                if (!master)
                    plan.problems.push_back(name + " needs " + m.name + ", which is not installed");
                else if (!enabled.count(master->key) && !master->implicit && !master->baseGame && !master->creationClub)
                    plan.problems.push_back(name + " needs " + master->name + ", which is switched off");
            }
        }
    } else {
        for (const auto& key : enabledAfter) {
            const auto* p = session.findPlugin(key);
            if (!p) {
                plan.problems.push_back(key + " is enabled but was not there at the last scan: Scan again first");
                continue;
            }
            for (const auto& m : p->header.masters)
                if (switched.count(toLower(m.name)))
                    plan.problems.push_back(p->name + " stays on and has " + m.name + " as a master: the game would "
                                                                                      "close at the start-up screen");
        }
    }
    if (!plan.problems.empty())
        return plan;
    tx.write(file, after,
             std::to_string(changed.size()) + (changed.size() == 1 ? " plugin" : " plugins") + " switched " +
                 (on ? "back on" : "off"));
    plan.changed = std::move(changed);
    return plan;
}

std::string saveSwitchNote(const diagnostics::SaveGameInfo& save, const std::vector<std::string>& names)
{
    const auto wanted = keysOf(names);
    std::vector<std::string> used;
    for (const auto* list : {&save.plugins, &save.lightPlugins})
        for (const auto& p : *list)
            if (wanted.count(toLower(p)))
                used.push_back(p);
    const std::string who = "Your newest save (" + save.player + ", level " + std::to_string(save.level) + ")";
    if (used.empty())
        return who + " was not made with " + (names.size() == 1 ? "it" : "any of them") + ".";
    std::string list;
    for (size_t i = 0; i < used.size() && i < 5; ++i)
        list += (i ? ", " : "") + used[i];
    if (used.size() > 5)
        list += " and " + std::to_string(used.size() - 5) + " more";
    return who + " was made with " + list + ". " +
           (used.size() == 1 ? "It adds no records of its own" : "They add no records of their own") +
           ", so the save holds nothing under " + (used.size() == 1 ? "its" : "their") +
           " FormIDs, but the game will warn that content is missing when it loads. Keep that save until a new one "
           "has loaded.";
}

} // namespace fo4mx
