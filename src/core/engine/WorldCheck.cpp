#include "engine/WorldCheck.hpp"

#include "engine/Session.hpp"
#include "esp/PrevisFile.hpp"
#include "esp/Record.hpp"
#include "util/Binary.hpp"
#include "util/Text.hpp"

#include <algorithm>
#include <cstdio>
#include <map>
#include <set>
#include <unordered_set>

namespace fo4mx {

namespace {

bool isPlaced(Signature s)
{
    static const std::set<std::string> kPlaced = {"REFR", "ACHR", "PGRE", "PMIS", "PHZD",
                                                  "PARW", "PBAR", "PBEA", "PCON", "PFLA"};
    return kPlaced.count(s.str()) != 0;
}

std::string hex8(uint32_t v)
{
    char buf[16];
    std::snprintf(buf, sizeof(buf), "%08X", v);
    return buf;
}

bool assetExists(const Session& s, const std::string& normalized)
{
    return s.assets.find(normalized) != nullptr || s.vfs.find(normalized) != nullptr;
}

// A cell's precombine and previs lists, as its winning record has them (FormIDs resolved).
struct CellLists {
    std::vector<uint32_t> meshes;
    std::set<FormKey> precombined; // XCRI references
    std::set<FormKey> previs;      // XPRI references
    FormKey visCell;               // RVIS: the cell whose previs file holds this one (itself when absent)
    bool hasPrevis = false;
};

CellLists readCellLists(Session& session, const RecordInstance& inst, FormKey cell)
{
    CellLists l;
    l.visCell = cell;
    const auto& plugin = session.plugins[inst.plugin];
    Record rec = session.loadRecord(inst);
    if (const auto* x = rec.find(Signature("XCRI")); x && x->data.size() >= 8) {
        const uint32_t meshCount = loadLE<uint32_t>(x->data.data());
        const size_t meshEnd = 8 + 4 * size_t(meshCount);
        for (uint32_t i = 0; i < meshCount && 8 + 4 * size_t(i) + 4 <= x->data.size(); ++i)
            l.meshes.push_back(loadLE<uint32_t>(x->data.data() + 8 + 4 * size_t(i)));
        // Then (reference, mesh ID) pairs.
        for (size_t at = meshEnd; at + 8 <= x->data.size(); at += 8)
            if (const uint32_t raw = loadLE<uint32_t>(x->data.data() + at); raw)
                l.precombined.insert(session.resolve(plugin, raw));
    }
    if (const auto* x = rec.find(Signature("XPRI"))) {
        l.hasPrevis = x->data.size() >= 4;
        for (size_t at = 0; at + 4 <= x->data.size(); at += 4)
            if (const uint32_t raw = loadLE<uint32_t>(x->data.data() + at); raw)
                l.previs.insert(session.resolve(plugin, raw));
    }
    if (const auto* x = rec.find(Signature("RVIS")); x && x->data.size() >= 4)
        if (const uint32_t raw = loadLE<uint32_t>(x->data.data()); raw)
            if (const FormKey k = session.resolve(plugin, raw); k.valid())
                l.visCell = k;
    return l;
}

// The mod providing an asset (archive or loose file), or empty when it is not installed.
std::string providerOf(const Session& s, const std::string& normalized)
{
    if (const auto* a = s.assets.find(normalized))
        return s.assets.modName(a->winner());
    if (const auto* f = s.vfs.find(normalized))
        return s.vfs.winnerName(*f);
    return {};
}

// The version of a record the game had when `atLoadPos` was the last plugin loaded: the last instance at or
// before it (nullptr when the record came later).
const RecordInstance* versionAt(std::span<const RecordInstance> chain, int32_t atLoadPos)
{
    const RecordInstance* v = nullptr;
    for (const auto& i : chain)
        if (i.loadPos <= atLoadPos)
            v = &i;
    return v;
}

// What a later version changes of what a precombined mesh bakes in: position and rotation, base object,
// scale, the "initially disabled" flag. Empty when none of these changed.
std::string bakedChange(Session& session, const RecordInstance& before, const RecordInstance& now)
{
    Record a = session.loadRecord(before), b = session.loadRecord(now);
    auto bytes = [](const Record& r, const char* sig) {
        const auto* x = r.find(Signature::fromString(sig));
        return x ? x->data : std::vector<uint8_t>{};
    };
    std::vector<std::string> what;
    if (bytes(a, "DATA") != bytes(b, "DATA"))
        what.push_back("moved");
    const auto na = bytes(a, "NAME"), nb = bytes(b, "NAME");
    if (na.size() >= 4 && nb.size() >= 4 &&
        session.resolve(session.plugins[before.plugin], loadLE<uint32_t>(na.data())) !=
            session.resolve(session.plugins[now.plugin], loadLE<uint32_t>(nb.data())))
        what.push_back("base object replaced");
    if (bytes(a, "XSCL") != bytes(b, "XSCL"))
        what.push_back("rescaled");
    constexpr uint32_t kInitiallyDisabled = 0x00000800;
    if ((before.flags & kInitiallyDisabled) != (now.flags & kInitiallyDisabled))
        what.push_back((now.flags & kInitiallyDisabled) ? "disabled" : "enabled");
    return join(what, ", ");
}

int riskOrder(WorldFinding::Risk r)
{
    return r == WorldFinding::Risk::Crash ? 0 : r == WorldFinding::Risk::Visual ? 1 : 2;
}

} // namespace

const char* worldFindingKindName(WorldFinding::Kind k)
{
    switch (k) {
    case WorldFinding::Kind::DeletedNavmesh: return "Deleted navmesh";
    case WorldFinding::Kind::DeletedReferenceInPrecombine: return "Deleted reference in a precombine";
    case WorldFinding::Kind::DeletedReference: return "Deleted reference";
    case WorldFinding::Kind::MissingPrecombinedMesh: return "Missing precombined mesh";
    case WorldFinding::Kind::MissingPrevisFile: return "Missing previs file";
    case WorldFinding::Kind::PrevisWrongMasters: return "Previs read with another master list";
    case WorldFinding::Kind::StalePrecombine: return "Precombines made stale";
    case WorldFinding::Kind::PrecombinesDropped: return "Precombines dropped";
    case WorldFinding::Kind::PrevisDropped: return "Previs dropped";
    }
    return "";
}

const char* worldRiskName(WorldFinding::Risk r)
{
    switch (r) {
    case WorldFinding::Risk::Crash: return "Crash risk";
    case WorldFinding::Risk::Visual: return "Visual";
    case WorldFinding::Risk::Note: return "Note";
    }
    return "";
}

size_t WorldCheckResult::crashRisks() const
{
    return static_cast<size_t>(std::count_if(findings.begin(), findings.end(),
                                             [](const WorldFinding& f) { return f.risk == WorldFinding::Risk::Crash; }));
}

WorldCheckResult checkWorld(Session& session, ProgressSink& progress)
{
    WorldCheckResult r;
    r.assetsChecked = session.assetsScanned;
    const Signature cellSig("CELL"), navmSig("NAVM");

    // 1. Deleted references and navmeshes: the winning version deletes another plugin's record.
    progress.stage("Looking for deleted references and navmeshes");
    struct Deleted {
        const RecordInstance* inst;
        FormKey cell;
    };
    std::vector<Deleted> deleted;
    std::vector<uint32_t> cellGroups;
    for (uint32_t gi = 0; gi < session.groups.size(); ++gi) {
        const auto inst = session.instances(session.groups[gi]);
        if (inst.empty())
            continue;
        const auto& w = inst.back();
        if (w.signature == cellSig) {
            cellGroups.push_back(gi);
            continue;
        }
        if (!(w.flags & RecordFlags::Deleted) || w.key.origin == w.plugin)
            continue; // not deleted, or a plugin's own new record (nothing else defined it)
        if (session.plugins[w.plugin].baseGame)
            continue; // the official DLCs delete some of the game's records by design
        if (!isPlaced(w.signature) && w.signature != navmSig)
            continue;
        FormKey cell;
        if (w.parentRaw)
            cell = session.resolve(session.plugins[w.plugin], w.parentRaw);
        deleted.push_back({&w, cell});
    }

    // 2. Cells: precombined meshes, previs files, and their lists naming deleted references.
    std::set<FormKey> deletedKeys;
    for (const auto& d : deleted)
        deletedKeys.insert(d.inst->key);
    std::map<FormKey, std::string> inPrecombineOf; // deleted reference -> "precombine"/"previs" of its cell
    progress.stage("Checking cells' precombined meshes and previs files");
    size_t done = 0;
    for (uint32_t gi : cellGroups) {
        if (progress.cancelled())
            throw CancelledError();
        if (++done % 2000 == 0)
            progress.progress(done, cellGroups.size(), "cells");
        const auto inst = session.instances(session.groups[gi]);
        const auto& w = inst.back();
        if (w.flags & RecordFlags::Deleted)
            continue;
        ++r.cellsChecked;
        CellLists l;
        try {
            l = readCellLists(session, w, w.key);
        } catch (const std::exception&) {
            continue; // an unreadable record is reported by the scan and the definition check
        }
        for (const auto& k : l.precombined)
            if (deletedKeys.count(k))
                inPrecombineOf[k] = "precombine";
        for (const auto& k : l.previs)
            if (deletedKeys.count(k) && !inPrecombineOf.count(k))
                inPrecombineOf[k] = "previs";
        const std::string cellLabel = session.formLabel(w.key);
        const std::string winner = session.pluginName(w.plugin);
        if (!l.meshes.empty()) {
            ++r.precombinedCells;
            if (r.assetsChecked) {
                // Found by the cell's own plugin (no folder for Fallout4.esm) and its FormID.
                const std::string origin = session.pluginName(w.key.origin);
                const std::string folder = iequals(origin, "Fallout4.esm") ? std::string() : origin + "\\";
                std::vector<std::string> missing;
                for (uint32_t m : l.meshes) {
                    ++r.meshesChecked;
                    const std::string path = normalizeAssetPath("meshes\\precombined\\" + folder + hex8(w.key.objectId) +
                                                                "_" + hex8(m) + "_oc.nif");
                    if (!assetExists(session, path))
                        missing.push_back(path);
                }
                if (!missing.empty()) {
                    WorldFinding f;
                    f.kind = WorldFinding::Kind::MissingPrecombinedMesh;
                    f.risk = WorldFinding::Risk::Crash;
                    f.cell = f.record = w.key;
                    f.cellLabel = f.recordLabel = cellLabel;
                    f.plugin = winner;
                    f.problem = std::to_string(missing.size()) + " of the " + std::to_string(l.meshes.size()) +
                                " precombined meshes the cell's record (" + winner +
                                ") names are in no archive or loose file, e.g. " + missing.front();
                    f.fix = "Install the mod that provides them (often the previs/precombine mod the cell record "
                            "comes from, e.g. its main archive), or load a plugin after it whose cell record matches "
                            "the meshes you have";
                    r.findings.push_back(std::move(f));
                }
            }
        }
        if (l.hasPrevis && l.visCell == w.key) {
            ++r.previsCells;
            if (r.assetsChecked) {
                const std::string path = normalizeAssetPath("vis\\" + session.pluginName(w.key.origin) + "\\" +
                                                            hex8(w.key.objectId) + ".uvd");
                if (!assetExists(session, path)) {
                    WorldFinding f;
                    f.kind = WorldFinding::Kind::MissingPrevisFile;
                    f.risk = WorldFinding::Risk::Visual;
                    f.cell = f.record = w.key;
                    f.cellLabel = f.recordLabel = cellLabel;
                    f.plugin = winner;
                    f.problem = "the cell's record (" + winner + ") has previs data, but " + path +
                                " is in no archive or loose file: objects can vanish or show through walls";
                    f.fix = "Install the mod that provides the previs files for this cell, or load the plugin whose "
                            "previs files you have last for this cell";
                    r.findings.push_back(std::move(f));
                }
            }
        }
        if (inst.size() < 2)
            continue; // one plugin: nothing later can break what it made
        // Every version of the cell, for who made its precombines and previs and who changed them since.
        std::vector<CellLists> chain;
        try {
            for (const auto& i : inst)
                chain.push_back(&i == &w ? l : readCellLists(session, i, w.key));
        } catch (const std::exception&) {
            continue;
        }
        constexpr uint32_t kPartial = 0x00004000; // a partial cell record keeps the fields it leaves out
        const bool partial = (w.flags & kPartial) != 0;
        // Dropped: the winner (not partial) has none, though an earlier version had them.
        if (!partial) {
            for (int kindNo = 0; kindNo < 2; ++kindNo) {
                const bool pre = kindNo == 0;
                const bool winnerHas = pre ? !l.meshes.empty() : l.hasPrevis;
                if (winnerHas)
                    continue;
                int last = -1;
                for (int i = 0; i + 1 < int(inst.size()); ++i)
                    if (pre ? !chain[size_t(i)].meshes.empty() : chain[size_t(i)].hasPrevis)
                        last = i;
                if (last < 0)
                    continue;
                WorldFinding f;
                f.kind = pre ? WorldFinding::Kind::PrecombinesDropped : WorldFinding::Kind::PrevisDropped;
                f.risk = WorldFinding::Risk::Note;
                f.cell = f.record = w.key;
                f.cellLabel = f.recordLabel = cellLabel;
                f.plugin = winner;
                const std::string had = session.pluginName(inst[size_t(last)].plugin);
                f.problem = winner + " wins this cell with a record that has no " +
                            (pre ? std::string("precombines") : std::string("previs data")) + ", though " + had +
                            " gives it some: the game " +
                            (pre ? std::string("draws each object on its own here (slower)")
                                 : std::string("works out what is visible as it goes (slower)"));
                f.fix = "If " + winner + " does not need to change this cell's record, load " + had +
                        " after it; or use a patch made for both, or regenerate the cell's precombines and previs";
                r.findings.push_back(std::move(f));
            }
        }
        // Who made the precombined meshes: the first version with the winner's mesh list (later ones copy it).
        auto meshGenerator = [&]() -> int {
            for (int i = 0; i < int(inst.size()); ++i)
                if (!chain[size_t(i)].meshes.empty() && chain[size_t(i)].meshes == l.meshes)
                    return i;
            return -1;
        };
        // Previs read with another master list.
        if (r.assetsChecked && l.hasPrevis && l.visCell == w.key) {
            const std::string path =
                normalizeAssetPath("vis\\" + session.pluginName(w.key.origin) + "\\" + hex8(w.key.objectId) + ".uvd");
            if (assetExists(session, path)) {
                const auto file = readPrevisFile(session.readAsset(path));
                ++r.previsFilesRead;
                // Which plugin's numbering the file was made in: of the versions with previs data, the one whose
                // master list resolves the most of its FormIDs to records that exist (ties: the plugin from the mod
                // providing the file, then the later one). The game reads it in the winner's.
                const std::string provider = providerOf(session, path);
                auto resolved = [&](const PluginInfo& p) {
                    size_t n = 0;
                    for (uint32_t raw : file.ids)
                        if (!PrevisFile::isCombinedObject(raw))
                            if (const FormKey k = session.resolve(p, raw); k.valid() && session.exists(k))
                                ++n;
                    return n;
                };
                int g = -1;
                size_t best = 0;
                bool bestFromProvider = false;
                const size_t winnerScore = file.recognised ? resolved(session.plugins[w.plugin]) : 0;
                if (file.recognised)
                    for (int i = 0; i < int(inst.size()); ++i) {
                        if (!chain[size_t(i)].hasPrevis)
                            continue;
                        const auto& pi = session.plugins[inst[size_t(i)].plugin];
                        const size_t score = &inst[size_t(i)] == &w ? winnerScore : resolved(pi);
                        const bool fromProvider = !provider.empty() && pi.sourceMod == provider;
                        if (g < 0 || score > best || (score == best && (fromProvider || !bestFromProvider))) {
                            g = i;
                            best = score;
                            bestFromProvider = fromProvider;
                        }
                    }
                if (g < 0 || g + 1 >= int(inst.size()) || best <= winnerScore)
                    g = -1; // made for the winner, or no numbering reads it better than the winner's
                const auto& win = session.plugins[w.plugin];
                size_t ids = 0, differ = 0;
                std::string example;
                if (g >= 0)
                    for (uint32_t raw : file.ids) {
                        if (PrevisFile::isCombinedObject(raw))
                            continue;
                        ++ids;
                        const FormKey made = session.resolve(session.plugins[inst[size_t(g)].plugin], raw),
                                      read = session.resolve(win, raw);
                        if (made != read) {
                            ++differ;
                            if (example.empty())
                                example = hex8(raw) + " was made as " +
                                          (made.valid() ? session.formLabel(made) : std::string("nothing")) +
                                          " and is read as " +
                                          (read.valid() && session.exists(read) ? session.formLabel(read)
                                                                               : std::string("nothing"));
                        }
                    }
                const PluginInfo* genPlugin = g >= 0 ? &session.plugins[inst[size_t(g)].plugin] : nullptr;
                if (differ) {
                    WorldFinding f;
                    f.kind = WorldFinding::Kind::PrevisWrongMasters;
                    f.risk = WorldFinding::Risk::Visual;
                    f.cell = f.record = w.key;
                    f.cellLabel = f.recordLabel = cellLabel;
                    f.plugin = winner;
                    const auto& gen = *genPlugin;
                    f.problem = winner + " wins this cell, but its previs file (" + path + ") was made for " + gen.name +
                                ", whose master list differs: the game reads it with " + winner + "'s, so " +
                                std::to_string(differ) + " of its " + std::to_string(ids) +
                                " FormIDs name other records or none (e.g. " + example +
                                "). Objects can vanish or pop in depending on where you stand (the console command "
                                "tpc makes them reappear)";
                    f.fix = "Load " + gen.name + " after " + winner +
                            " (if this cell's record from " + winner + " is not needed), use a patch made for both, or "
                            "regenerate the previs with " + winner + " loaded";
                    r.findings.push_back(std::move(f));
                }
            }
        }
        // Precombines made stale by a later plugin.
        if (!l.meshes.empty() && !l.precombined.empty()) {
            const int g = meshGenerator();
            if (g >= 0) {
                const int32_t genPos = inst[size_t(g)].loadPos;
                std::map<PluginIndex, std::pair<size_t, std::set<std::string>>> byPlugin; // changes per later plugin
                std::string example;
                for (const auto& ref : l.precombined) {
                    const auto* grp = session.findGroup(ref);
                    if (!grp)
                        continue;
                    const auto refs = session.instances(*grp);
                    const auto& now = refs.back();
                    const auto* then = versionAt(refs, genPos);
                    if (!then || now.loadPos <= genPos || now.hash == then->hash || (now.flags & RecordFlags::Deleted))
                        continue;
                    ++r.bakedRefsCompared;
                    std::string what;
                    try {
                        what = bakedChange(session, *then, now);
                    } catch (const std::exception&) {
                        continue;
                    }
                    if (what.empty())
                        continue;
                    auto& e = byPlugin[now.plugin];
                    ++e.first;
                    for (const auto& part : split(what, ','))
                        e.second.insert(trim(part));
                    if (example.empty())
                        example = session.formLabel(ref) + " (" + what + ")";
                }
                const std::string gen = session.pluginName(inst[size_t(g)].plugin);
                for (const auto& [plugin, e] : byPlugin) {
                    WorldFinding f;
                    f.kind = WorldFinding::Kind::StalePrecombine;
                    f.risk = WorldFinding::Risk::Visual;
                    f.cell = f.record = w.key;
                    f.cellLabel = f.recordLabel = cellLabel;
                    f.plugin = session.pluginName(plugin);
                    f.problem = f.plugin + " loads after " + gen + ", which this cell's precombined meshes were made "
                                "with, and changes " + std::to_string(e.first) + " reference(s) baked into them (" +
                                join(std::vector<std::string>(e.second.begin(), e.second.end()), ", ") +
                                ", e.g. " + example + "): the meshes still show them as they were, so objects can "
                                "float, double up or not go away";
                    f.fix = "Load " + gen + " after " + f.plugin + " for this cell if its changes are not needed, use a "
                            "patch made for both (or a precombine patch for " + f.plugin + "), or regenerate the cell's "
                            "precombines with both loaded";
                    r.findings.push_back(std::move(f));
                }
            }
        }
    }

    for (const auto& d : deleted) {
        const auto& w = *d.inst;
        WorldFinding f;
        f.record = w.key;
        f.cell = d.cell;
        f.recordLabel = session.formLabel(w.key);
        f.cellLabel = d.cell.valid() ? session.formLabel(d.cell) : std::string();
        f.plugin = session.pluginName(w.plugin);
        const std::string defined = session.pluginName(w.key.origin);
        // A build's output carries the deletion of a compiled mod: say so, and how to see which mod.
        const std::string viaBuild =
            session.plugins[w.plugin].generated
                ? " (" + f.plugin + " is an output of the build: the deletion comes from one of the mods it compiled; "
                                    "Switch back, or check this cell again without the build, to see which)"
                : std::string();
        if (w.signature == navmSig) {
            f.kind = WorldFinding::Kind::DeletedNavmesh;
            f.risk = WorldFinding::Risk::Crash;
            f.problem = f.plugin + " deletes this navmesh of " + defined +
                        ": the game can crash when the area loads or an actor paths through it" + viaBuild;
            f.fix = "In xEdit, undelete it (Undelete and Disable References does not cover navmeshes: restore it "
                    "from " + defined + "), or load a patch that restores it; tell the mod author";
        } else if (auto it = inPrecombineOf.find(w.key); it != inPrecombineOf.end()) {
            f.kind = WorldFinding::Kind::DeletedReferenceInPrecombine;
            f.risk = WorldFinding::Risk::Crash;
            f.problem = f.plugin + " deletes this reference of " + defined + ", and its cell's " + it->second +
                        " list still names it: the game can crash when the cell loads" + viaBuild;
            f.fix = "In xEdit, run Undelete and Disable References on " + f.plugin +
                    " (the reference stays, disabled), or regenerate the cell's precombines and previs";
        } else {
            f.kind = WorldFinding::Kind::DeletedReference;
            f.risk = WorldFinding::Risk::Note;
            f.problem = f.plugin + " deletes this reference of " + defined +
                        " instead of disabling it: anything still pointing at it (a script, a linked reference, "
                        "an enable parent) can crash the game" + viaBuild;
            f.fix = "In xEdit, run Undelete and Disable References on " + f.plugin;
        }
        r.findings.push_back(std::move(f));
    }

    std::stable_sort(r.findings.begin(), r.findings.end(), [](const WorldFinding& a, const WorldFinding& b) {
        if (riskOrder(a.risk) != riskOrder(b.risk))
            return riskOrder(a.risk) < riskOrder(b.risk);
        return a.cellLabel < b.cellLabel;
    });
    return r;
}

std::string formatWorldCheck(const WorldCheckResult& r, size_t maxFindings)
{
    std::string o = "Previs and precombine check\n\n";
    o += std::to_string(r.cellsChecked) + " cells checked; " + std::to_string(r.precombinedCells) +
         " with precombined meshes (" + std::to_string(r.meshesChecked) + " meshes looked for), " +
         std::to_string(r.previsCells) + " with their own previs data; " + std::to_string(r.previsFilesRead) +
         " previs files read for their numbering, " + std::to_string(r.bakedRefsCompared) +
         " baked references compared with the version their meshes were made from.\n";
    if (!r.assetsChecked)
        o += "The asset scan did not run, so missing meshes and previs files were not looked for: scan with assets "
             "to include them.\n";
    std::map<WorldFinding::Kind, size_t> byKind;
    for (const auto& f : r.findings)
        ++byKind[f.kind];
    o += "\n" + std::to_string(r.crashRisks()) + " crash risk(s), " + std::to_string(r.findings.size()) +
         " finding(s) in all:\n";
    for (const auto& [k, n] : byKind)
        o += "  " + std::string(worldFindingKindName(k)) + ": " + std::to_string(n) + "\n";
    if (r.findings.empty()) {
        o += "\nNothing found.\n";
        return o;
    }
    o += "\n";
    size_t shown = 0;
    for (const auto& f : r.findings) {
        if (shown++ == maxFindings) {
            o += "... " + std::to_string(r.findings.size() - maxFindings) + " more (the TSV has all of them)\n";
            break;
        }
        o += "[" + std::string(worldRiskName(f.risk)) + "] " + worldFindingKindName(f.kind) + ": " + f.recordLabel +
             (f.cellLabel.empty() || f.cellLabel == f.recordLabel ? std::string() : " in " + f.cellLabel) + "\n";
        o += "  " + f.problem + "\n  Fix: " + f.fix + "\n";
    }
    return o;
}

std::string worldCheckTsv(const WorldCheckResult& r)
{
    auto clean = [](std::string s) {
        std::replace(s.begin(), s.end(), '\t', ' ');
        std::replace(s.begin(), s.end(), '\n', ' ');
        return s;
    };
    std::string o = "#risk\tkind\tcell\trecord\tplugin\tproblem\tfix\n";
    for (const auto& f : r.findings)
        o += std::string(worldRiskName(f.risk)) + "\t" + worldFindingKindName(f.kind) + "\t" + clean(f.cellLabel) + "\t" +
             clean(f.recordLabel) + "\t" + clean(f.plugin) + "\t" + clean(f.problem) + "\t" + clean(f.fix) + "\n";
    return o;
}

} // namespace fo4mx
