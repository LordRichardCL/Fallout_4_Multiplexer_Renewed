#include "engine/Recommendations.hpp"

#include "engine/RedundantPlugins.hpp"

#include <algorithm>
#include <map>
#include <set>

namespace fo4mx {

const char* recommendationKindName(RecommendationKind k)
{
    switch (k) {
    case RecommendationKind::MasterLoadsLater: return "Master loads later";
    case RecommendationKind::MissingMaster: return "Missing master";
    case RecommendationKind::NothingWins: return "Nothing reaches the game";
    case RecommendationKind::OnlyIdentical: return "Changes nothing";
    case RecommendationKind::OverlappingPatches: return "Overlapping patches";
    case RecommendationKind::Overwrites: return "Overwritten changes";
    }
    return "?";
}

namespace {

// A plugin the user installed and can move or switch off: active, not the game's own, not written by this app.
bool userPlugin(const PluginInfo& p)
{
    return p.active && !p.baseGame && !p.creationClub && !p.generated && p.scanned && p.error.empty();
}

std::string plural(size_t n, const char* one, const char* many)
{
    return std::to_string(n) + " " + (n == 1 ? one : many);
}

// "weapons and armour": the record types with the most records, by signature.
std::string typeList(const std::map<std::string, size_t>& types, size_t most = 3)
{
    std::vector<std::pair<std::string, size_t>> v(types.begin(), types.end());
    std::stable_sort(v.begin(), v.end(), [](const auto& a, const auto& b) { return a.second > b.second; });
    std::string s;
    for (size_t i = 0; i < v.size() && i < most; ++i)
        s += (i ? ", " : "") + v[i].first + " " + std::to_string(v[i].second);
    if (v.size() > most)
        s += ", …";
    return s;
}

std::string fieldList(const std::map<std::string, size_t>& fields, size_t most = 3)
{
    std::vector<std::pair<std::string, size_t>> v(fields.begin(), fields.end());
    std::stable_sort(v.begin(), v.end(), [](const auto& a, const auto& b) { return a.second > b.second; });
    std::string s;
    for (size_t i = 0; i < v.size() && i < most; ++i)
        s += (i ? ", " : "") + v[i].first;
    if (v.size() > most)
        s += ", …";
    return s;
}

// The masters that say what a patch is for: not the game's own files.
std::set<PluginIndex> modMasters(const Session& s, const PluginInfo& p)
{
    std::set<PluginIndex> out;
    for (auto m : p.masters)
        if (m < s.plugins.size() && !s.plugins[m].baseGame && !s.plugins[m].creationClub)
            out.insert(m);
    return out;
}

} // namespace

std::vector<Recommendation> recommend(const Session& session, const ConflictReport* conflicts,
                                      const RecommendationOptions& options)
{
    std::vector<Recommendation> out;
    std::map<RecommendationKind, size_t> perKind;
    auto add = [&](Recommendation r) {
        if (perKind[r.kind]++ < options.maxPerKind)
            out.push_back(std::move(r));
    };

    // Load order: masters after the plugins that need them, and masters that are not there.
    for (const auto& p : session.plugins) {
        if (!p.active || p.generated)
            continue;
        for (size_t i = 0; i < p.masters.size(); ++i) {
            const auto m = p.masters[i];
            if (m != kInvalidPlugin && m < session.plugins.size()) {
                const auto& mp = session.plugins[m];
                if (mp.active && mp.loadOrder > p.loadOrder && p.loadOrder >= 0) {
                    Recommendation r;
                    r.kind = RecommendationKind::MasterLoadsLater;
                    r.severity = 3;
                    r.title = mp.name + " loads after " + p.name + ", which needs it";
                    r.detail = p.name + " lists " + mp.name + " as a master, so the game expects it to load first. "
                               "Loaded after it, the game can crash at start-up or " + p.name +
                               "'s changes point at the wrong records.";
                    r.action = "Move " + mp.name + " above " + p.name +
                               " (sorting with LOOT, or Vortex's Sort Now, does this).";
                    r.plugins = {p.index, m};
                    add(std::move(r));
                }
                continue;
            }
        }
        for (const auto& missing : p.missingMasters) {
            if (missing.find("(loads after") != std::string::npos)
                continue; // the rule above
            Recommendation r;
            r.kind = RecommendationKind::MissingMaster;
            r.severity = 3;
            const bool off = missing.find("(not active)") != std::string::npos;
            const auto name = off ? missing.substr(0, missing.rfind(" (not active)")) : missing;
            r.title = p.name + " needs " + name + (off ? ", which is switched off" : ", which is not installed");
            r.detail = "The game does not start with a plugin whose master is missing (it closes at the "
                       "start-up screen).";
            r.action = off ? "Switch " + name + " on, or switch " + p.name + " off."
                           : "Install " + name + " (the mod page of " + p.name +
                                 " says where it comes from), or switch " + p.name + " off.";
            r.plugins = {p.index};
            add(std::move(r));
        }
    }

    // Which plugins could really go: also looks at what needs them (masters, archives, files naming them).
    const auto redundant = redundantPlugins(session, conflicts);
    auto redundancy = [&](PluginIndex p) -> const RedundantPlugin* {
        for (const auto& r : redundant)
            if (r.plugin == p)
                return &r;
        return nullptr;
    };

    // Plugins whose every record is identical to the version it overrides. Loading last, such copies undo the
    // changes of the plugins before them (ItmRecord::cancelsChanges).
    std::vector<size_t> cancels(session.plugins.size(), 0);
    if (conflicts)
        for (const auto& itm : conflicts->itms)
            if (itm.cancelsChanges && itm.plugin < cancels.size())
                cancels[itm.plugin]++;
    for (const auto& p : session.plugins) {
        if (!userPlugin(p) || p.newRecords != 0 || p.overrides == 0 || p.itmCount < p.overrides)
            continue;
        Recommendation r;
        r.kind = RecommendationKind::OnlyIdentical;
        r.plugins = {p.index};
        r.records = p.overrides;
        const bool one = p.overrides == 1;
        const std::string all = one ? "Its one record is" : p.overrides == 2 ? "Both its records are" : "All " + std::to_string(p.overrides) + " of its records are";
        if (const size_t c = cancels[p.index]) {
            r.severity = 2;
            r.title = p.name + " undoes other mods' changes in " + plural(c, "record", "records");
            r.detail = all + (one ? " a copy" : " copies") + " of the original (xEdit: Identical To Master), and it "
                             "loads after plugins that change " + (one ? "it" : "them") + ", so the game gets the "
                             "original back.";
            const auto* x = redundancy(p.index);
            r.action = x && !x->canSwitchOff()
                           ? "Move it above the plugins it undoes, unless it is meant to undo them. " +
                                 redundantAction(session, *x)
                           : "Switch it off, or move it above the plugins it undoes. Keep it only if it is meant to "
                             "undo them.";
        } else {
            r.severity = 1;
            r.title = p.name + " changes nothing";
            r.detail = all + " identical to the version it overrides (xEdit: Identical To Master).";
            const auto* x = redundancy(p.index);
            r.action = x ? redundantAction(session, *x)
                         : "Check what else needs it (other plugins, its archives, scripts) before switching it off.";
        }
        add(std::move(r));
    }

    if (!conflicts) {
        std::stable_sort(out.begin(), out.end(),
                         [](const Recommendation& a, const Recommendation& b) { return a.severity > b.severity; });
        return out;
    }

    // Per plugin: the records it wins and the records it loses; per pair (loser, winner): what the winner,
    // not made for the loser, overwrites.
    const size_t n = session.plugins.size();
    std::vector<size_t> wins(n, 0), loses(n, 0), kept(n, 0), lostCh(n, 0);
    std::vector<std::map<PluginIndex, size_t>> losesTo(n);
    struct Pair {
        size_t records = 0;
        size_t changes = 0;
        std::map<std::string, size_t> fields, types;
    };
    std::map<std::pair<PluginIndex, PluginIndex>, Pair> pairs;
    std::map<std::pair<PluginIndex, PluginIndex>, size_t> shared; // both in the chain (patch pairs)

    for (const auto& e : conflicts->entries) {
        if (e.winner >= n)
            continue;
        for (auto p : e.chain) {
            if (p >= n)
                continue;
            if (p == e.winner)
                wins[p]++;
            else if (p != e.chain.front()) {
                loses[p]++;
                losesTo[p][e.winner]++;
            }
        }
        // Patches made for the same mods that both change this record.
        for (size_t i = 1; i < e.chain.size(); ++i)
            for (size_t j = i + 1; j < e.chain.size(); ++j)
                if (e.chain[i] < n && e.chain[j] < n && session.plugins[e.chain[i]].newRecords == 0 &&
                    session.plugins[e.chain[j]].newRecords == 0)
                    shared[{e.chain[i], e.chain[j]}]++;

        std::set<std::pair<PluginIndex, PluginIndex>> seen;
        for (const auto& t : e.changes) {
            if (t.source >= n)
                continue;
            if (!isLost(t.status) || t.inMerged) {
                kept[t.source]++;
                continue;
            }
            lostCh[t.source]++;
            if (t.status != ChangeStatus::OmittedLater || t.lostAt >= n || t.lostAt == t.source)
                continue; // replaced or removed by a plugin made for it: on purpose
            if (session.dependsOn(t.lostAt, t.source))
                continue;
            auto& pr = pairs[{t.source, t.lostAt}];
            pr.changes++;
            pr.fields[t.field.empty() ? t.fieldKey : t.field]++;
            if (seen.insert({t.source, t.lostAt}).second) {
                pr.records++;
                pr.types[e.sig.str()]++;
            }
        }
    }

    // Plugins none of whose changed records reach the game.
    for (const auto& p : session.plugins) {
        if (!userPlugin(p) || p.newRecords != 0 || loses[p.index] == 0 || wins[p.index] != 0 || kept[p.index] != 0)
            continue;
        if (p.itmCount >= p.overrides)
            continue; // the rule above
        std::string by;
        std::vector<std::pair<PluginIndex, size_t>> v(losesTo[p.index].begin(), losesTo[p.index].end());
        std::stable_sort(v.begin(), v.end(), [](const auto& a, const auto& b) { return a.second > b.second; });
        for (size_t i = 0; i < v.size() && i < 3; ++i)
            by += (i ? ", " : "") + session.pluginName(v[i].first) + " (" + std::to_string(v[i].second) + ")";
        if (v.size() > 3)
            by += ", …";
        Recommendation r;
        r.kind = RecommendationKind::NothingWins;
        r.severity = 2;
        r.title = "None of " + p.name + "'s changes reach the game";
        r.detail = "Later plugins overwrite every one of the " + plural(loses[p.index], "record", "records") +
                   " it changes: " + by + ".";
        const auto* x = redundancy(p.index);
        r.action = "If you want its changes, load it after them or use a patch made for both. Otherwise: " +
                   (x ? redundantAction(session, *x)
                      : std::string("check what else needs it (other plugins, its archives, scripts) before "
                                    "switching it off."));
        r.plugins = {p.index};
        for (const auto& [w, c] : v)
            r.plugins.push_back(w);
        r.records = loses[p.index];
        add(std::move(r));
    }

    // Two patches for the same mods that change the same records.
    for (const auto& [key, count] : shared) {
        const auto& a = session.plugins[key.first];
        const auto& b = session.plugins[key.second];
        if (!userPlugin(a) || !userPlugin(b) || count < options.minOverwriteRecords)
            continue;
        if (session.dependsOn(b.index, a.index) || session.dependsOn(a.index, b.index))
            continue;
        const auto ma = modMasters(session, a), mb = modMasters(session, b);
        if (ma.empty() || ma != mb)
            continue;
        const auto& first = a.loadOrder < b.loadOrder ? a : b;
        const auto& last = a.loadOrder < b.loadOrder ? b : a;
        std::string forMods;
        size_t k = 0;
        for (auto m : ma) {
            if (k == 3) {
                forMods += ", …";
                break;
            }
            forMods += (k++ ? ", " : "") + session.pluginName(m);
        }
        Recommendation r;
        r.kind = RecommendationKind::OverlappingPatches;
        r.severity = 2;
        r.title = a.name + " and " + b.name + " look like patches for the same mods";
        r.detail = "Both are made for " + forMods + " and both change the same " + plural(count, "record", "records") +
                   "; " + last.name + " loads last and wins.";
        r.action = "Usually only one is needed: keep the newer or more complete one and switch the other off "
                   "(check their mod pages), or keep both with " + first.name + " meant to lose.";
        r.plugins = {first.index, last.index};
        r.records = count;
        add(std::move(r));
    }

    // The plugins that lose the most changes to a later plugin not made for them.
    std::vector<std::pair<std::pair<PluginIndex, PluginIndex>, const Pair*>> ranked;
    for (const auto& [key, pr] : pairs)
        if (pr.records >= options.minOverwriteRecords && userPlugin(session.plugins[key.first]))
            ranked.push_back({key, &pr});
    std::stable_sort(ranked.begin(), ranked.end(),
                     [](const auto& a, const auto& b) { return a.second->records > b.second->records; });
    for (size_t i = 0; i < ranked.size() && i < options.maxOverwrites; ++i) {
        const auto& [key, pr] = ranked[i];
        const auto& loser = session.plugins[key.first];
        const auto& winner = session.plugins[key.second];
        Recommendation r;
        r.kind = RecommendationKind::Overwrites;
        r.severity = 1;
        r.title = winner.name + " overwrites " + loser.name + " in " + plural(pr->records, "record", "records");
        r.detail = loser.name + " loses " + plural(pr->changes, "change", "changes") + " to it (fields: " +
                   fieldList(pr->fields) + "; records: " + typeList(pr->types) + "). " + winner.name +
                   " was not made with " + loser.name + " as a master, so it does not know about them.";
        r.action = "If " + loser.name + "'s changes matter more, load it after " + winner.name +
                   "; otherwise nothing to do. A build with Combine compatible changes keeps those that do not "
                   "clash; a patch for both keeps the rest.";
        r.plugins = {loser.index, winner.index};
        r.records = pr->records;
        add(std::move(r));
    }

    std::stable_sort(out.begin(), out.end(),
                     [](const Recommendation& a, const Recommendation& b) { return a.severity > b.severity; });
    return out;
}

std::string formatRecommendations(const std::vector<Recommendation>& list)
{
    if (list.empty())
        return "No recommendations: no load order problems, unused plugins, overlapping patches or large "
               "overwrites found.\n";
    std::string s = std::to_string(list.size()) + (list.size() == 1 ? " recommendation" : " recommendations") +
                    ", most serious first.\n";
    for (const auto& r : list) {
        const char* level = r.severity >= 3 ? "FIX" : r.severity == 2 ? "CHECK" : "NOTE";
        s += "\n[" + std::string(level) + "] " + r.title + "\n  " + r.detail + "\n  What to do: " + r.action + "\n";
    }
    return s;
}

} // namespace fo4mx
