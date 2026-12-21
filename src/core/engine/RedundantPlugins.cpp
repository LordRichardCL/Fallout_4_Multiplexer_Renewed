#include "engine/RedundantPlugins.hpp"

#include "util/Text.hpp"

#include <algorithm>
#include <set>

namespace fo4mx {

namespace {

std::string names(const std::vector<std::string>& list, size_t most = 3)
{
    std::string s;
    for (size_t i = 0; i < list.size() && i < most; ++i)
        s += (i ? ", " : "") + list[i];
    if (list.size() > most)
        s += " and " + std::to_string(list.size() - most) + " more";
    return s;
}

} // namespace

std::vector<RedundantPlugin> redundantPlugins(const Session& session, const ConflictReport* conflicts)
{
    if (!conflicts || !session.assetsScanned) // the archives and files that need a plugin are not known yet
        return {};
    const size_t n = session.plugins.size();
    std::vector<RedundantPlugin> found(n);
    std::vector<char> candidate(n, 0);
    std::set<std::string> enabled; // in the load order the game reads
    for (const auto& e : session.install.plugins)
        if (e.active)
            enabled.insert(toLower(e.name));
    for (const auto& p : session.plugins) {
        found[p.index].plugin = p.index;
        // One read as a source though it is switched off (compiled by the build in use) takes no slot now.
        candidate[p.index] = p.active && !p.reactivated && !p.includedOff && !p.baseGame && !p.creationClub && !p.generated && p.scanned &&
                             p.error.empty() && p.newRecords == 0 && p.injected == 0;
    }

    std::vector<std::pair<FormKey, PluginIndex>> itms;
    itms.reserve(conflicts->itms.size());
    for (const auto& i : conflicts->itms) {
        itms.push_back({i.key, i.plugin});
        if (i.cancelsChanges && i.plugin < n)
            found[i.plugin].undoes++;
    }
    std::sort(itms.begin(), itms.end());

    // From the winner back: a record counts as replaced only once a later plugin really changes it. One that is
    // last, or followed only by copies (which may hold its version), still matters.
    for (const auto& g : session.groups) {
        const auto chain = session.instances(g);
        bool replaced = false;
        for (size_t i = chain.size(); i-- > 0;) {
            const auto p = chain[i].plugin;
            const bool copy = i > 0 && std::binary_search(itms.begin(), itms.end(), std::pair{chain[i].key, p});
            if (p < n && candidate[p]) {
                if (copy)
                    found[p].identical++;
                else if (i > 0 && replaced)
                    found[p].overridden++;
                else
                    candidate[p] = 0;
            }
            replaced |= !copy;
        }
    }
    // Overrides of another record type are left out of the groups (the game ignores them).
    std::vector<size_t> ignored(n, 0);
    for (const auto& m : session.typeMismatches)
        if (m.plugin < n)
            ignored[m.plugin]++;
    for (const auto& p : session.plugins)
        if (candidate[p.index] && found[p.index].identical + found[p.index].overridden + ignored[p.index] < p.overrides)
            candidate[p.index] = 0; // a record not accounted for
    // A change the winner carries, or that a build merges back in, does reach the game.
    for (const auto& e : conflicts->entries)
        for (const auto& t : e.changes)
            if (t.source < n && candidate[t.source] && (!isLost(t.status) || t.inMerged))
                candidate[t.source] = 0;

    // What else depends on the plugin being there.
    std::vector<std::set<std::string>> files(n);
    for (const auto& r : session.nameReferences)
        if (r.plugin < n && candidate[r.plugin] && r.cls != ReferenceClass::Safe)
            files[r.plugin].insert(r.assetPath);
    std::vector<std::vector<PluginIndex>> dependents(n);
    for (const auto& p : session.plugins) {
        if (p.active)
            for (auto m : p.masters)
                if (m < n && candidate[m] && m != p.index)
                    dependents[m].push_back(p.index);
        // This app's outputs are never sources, but the build in the game needs its masters.
        if (p.generated && !p.active && enabled.count(p.key))
            for (const auto& name : p.header.masters)
                if (const auto* m = session.findPlugin(name.name); m && candidate[m->index])
                    dependents[m->index].push_back(p.index);
    }
    for (const auto& p : session.plugins) {
        if (!candidate[p.index])
            continue;
        auto& needed = found[p.index].needed;
        if (!p.archives.empty())
            needed.push_back("it loads " + names(p.archives) + ", whose files leave the game with it");
        if (session.vfs.find(toLower(p.baseName()) + ".ini"))
            needed.push_back("the game reads " + p.baseName() + ".ini because of it");
        if (const auto& f = files[p.index]; !f.empty())
            needed.push_back("scripts or other files name it: " + names({f.begin(), f.end()}));
    }
    // A plugin that needs it goes off with it only if that one can go too: repeat until nothing changes.
    std::vector<char> stays(n, 0);
    for (size_t i = 0; i < n; ++i)
        stays[i] = !candidate[i] || !found[i].needed.empty();
    for (bool changed = true; changed;) {
        changed = false;
        for (size_t i = 0; i < n; ++i)
            if (!stays[i] && std::any_of(dependents[i].begin(), dependents[i].end(), [&](auto d) { return stays[d]; }))
                stays[i] = changed = true;
    }

    std::vector<RedundantPlugin> out;
    for (const auto& p : session.plugins) {
        if (!candidate[p.index])
            continue;
        auto& r = found[p.index];
        std::vector<std::string> by;
        for (auto d : dependents[p.index]) {
            if (stays[d])
                by.push_back(session.pluginName(d));
            else
                r.together.push_back(d);
        }
        if (!by.empty())
            r.needed.push_back(names(by) + (by.size() == 1 ? " has" : " have") + " it as a master");
        // A plugin without records that is needed is there for that: nothing to say about it.
        if (r.identical + r.overridden || r.needed.empty())
            out.push_back(std::move(r));
    }
    std::stable_sort(out.begin(), out.end(), [&](const auto& a, const auto& b) {
        return session.plugins[a.plugin].loadOrder < session.plugins[b.plugin].loadOrder;
    });
    return out;
}

std::string describeRedundant(const RedundantPlugin& r)
{
    const size_t total = r.identical + r.overridden;
    if (!total)
        return "It holds no records the game uses.";
    const std::string all = total == 1 ? "Its one record is " : "All " + std::to_string(total) + " of its records are ";
    if (!r.overridden)
        return all + (total == 1 ? "a copy" : "copies") + " of the original.";
    if (!r.identical)
        return all + "replaced by later plugins.";
    return "Of its " + std::to_string(total) + " records, later plugins replace " + std::to_string(r.overridden) +
           " and the other " + std::to_string(r.identical) +
           (r.identical == 1 ? " is a copy of the original." : " are copies of the original.");
}

std::string redundantAction(const Session& session, const RedundantPlugin& r)
{
    if (!r.needed.empty())
        return "Leave it on: " + join(r.needed, "; ") + ".";
    std::string s = "It can be switched off: no plugin that stays needs it, it loads no archive, and no script or "
                    "settings file found names it.";
    if (!r.together.empty()) {
        std::vector<std::string> with;
        for (auto p : r.together)
            with.push_back(session.pluginName(p));
        s += " Switch off with it: " + names(with, with.size()) + " (they need it, and are not needed either).";
    }
    if (r.undoes)
        s += " Other mods' changes to " + std::to_string(r.undoes) + (r.undoes == 1 ? " record" : " records") +
             " then reach the game again; keep it only if it is meant to undo them.";
    return s;
}

std::string redundantTotal(const Session& session, const std::vector<RedundantPlugin>& list)
{
    size_t full = 0, light = 0;
    for (const auto& r : list)
        if (r.canSwitchOff())
            (session.plugins[r.plugin].isLight() ? light : full)++;
    if (!(full + light))
        return {};
    std::string slots;
    if (full)
        slots = std::to_string(full) + " full";
    if (light)
        slots += (full ? " and " : "") + std::to_string(light) + " light";
    return std::to_string(full + light) + (full + light == 1 ? " plugin" : " plugins") +
           " can be switched off, freeing " + slots + (full + light == 1 ? " slot." : " slots.");
}

} // namespace fo4mx
