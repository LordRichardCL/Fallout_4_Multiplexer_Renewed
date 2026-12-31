#include "engine/WorldCheck.hpp"

#include "engine/Session.hpp"
#include "diagnostics/CrashLog.hpp"
#include "engine/ReferenceIndex.hpp"
#include "esp/PrevisFile.hpp"
#include "esp/Record.hpp"
#include "util/Binary.hpp"
#include "util/Text.hpp"

#include <algorithm>
#include <cstdio>
#include <map>
#include <set>
#include <tuple>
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
    std::vector<std::pair<uint32_t, FormKey>> pairs; // XCRI (mesh, reference) pairs, sorted
    std::set<FormKey> previs;      // XPRI references
    FormKey visCell;               // RVIS: the cell whose previs file holds this one (itself when absent)
    bool hasRvis = false;          // RVIS names a cell (an exterior cell in a 3x3 block's previs file)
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
            if (const uint32_t raw = loadLE<uint32_t>(x->data.data() + at); raw) {
                const FormKey ref = session.resolve(plugin, raw);
                l.precombined.insert(ref);
                l.pairs.emplace_back(loadLE<uint32_t>(x->data.data() + at + 4), ref);
            }
        std::sort(l.pairs.begin(), l.pairs.end());
    }
    if (const auto* x = rec.find(Signature("XPRI"))) {
        l.hasPrevis = x->data.size() >= 4;
        for (size_t at = 0; at + 4 <= x->data.size(); at += 4)
            if (const uint32_t raw = loadLE<uint32_t>(x->data.data() + at); raw)
                l.previs.insert(session.resolve(plugin, raw));
    }
    if (const auto* x = rec.find(Signature("RVIS")); x && x->data.size() >= 4)
        if (const uint32_t raw = loadLE<uint32_t>(x->data.data()); raw)
            if (const FormKey k = session.resolve(plugin, raw); k.valid()) {
                l.visCell = k;
                l.hasRvis = true;
            }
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
    case WorldFinding::Kind::PrevisClusterChanged: return "Previs cluster link changed";
    case WorldFinding::Kind::PrecombineMeshOverwritten: return "Precombined mesh from another mod";
    case WorldFinding::Kind::PrecombineListMismatch: return "Precombine list differs from its meshes";
    case WorldFinding::Kind::LightPluginCell: return "Precombines or previs in a light plugin";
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
    // Why `maker` cannot load after `responsible` (empty when it can): the game loads the base game and Creation
    // Club content first, every ESM-flagged plugin before plain ones, and a plugin's masters before it.
    auto cannotLoadAfter = [&](const std::string& maker, PluginIndex responsible) -> std::string {
        const auto* m = session.findPlugin(maker);
        const auto& p = session.plugins[responsible];
        if (!m)
            return " is not in the load order";
        if (m->baseGame)
            return " is the base game, which always loads first";
        if (m->creationClub)
            return " is Creation Club content, which loads before your mods";
        if (m->isMaster() && !p.isMaster())
            return " is a master file (ESM), which always loads before plain plugins like " + p.name;
        if (session.dependsOn(responsible, m->index))
            return " is a master of " + p.name + ", so it loads before it";
        return {};
    };
    // The fix for a plugin whose cell record breaks what `maker` made: load the maker after it where the load
    // order allows, else a patch or regenerated data.
    auto fixFor = [&](WorldFinding& f, PluginIndex responsible, const std::string& what) {
        const std::string why = cannotLoadAfter(f.maker, responsible);
        f.makerCanLoadAfter = why.empty();
        if (why.empty())
            f.fix = "Load " + f.maker + " after " + f.plugin + " (if " + f.plugin + "'s record for this cell is not "
                    "needed), use a patch made for both, or regenerate the " + what + " with both loaded";
        else
            f.fix = f.maker + why + ", so reordering cannot fix it: use a patch made for " + f.plugin + " and " + f.maker +
                    " (for example a previs pack such as PRP that covers " + f.plugin + "), or regenerate the " + what +
                    " with " + f.plugin + " loaded";
    };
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
    struct ClusterFile {
        std::string path;
        FormKey cell;
        std::string winner;
        bool ownLinks = true; // every cell needing it links there as the plugin that made the cell does
    };
    std::map<std::string, std::vector<std::string>> missingClusterFiles; // previs file -> cells needing it
    std::vector<ClusterFile> clusterOrder;
    std::set<FormKey> overwrittenCells; // reported as PrecombineMeshOverwritten
    // The game names a cell's files by the lower 24 bits of its FormID in the running game. For a light plugin
    // these hold its light slot, so the files the Creation Kit made (00000801...) are found only in slot 0.
    std::set<PluginIndex> lightMoved;
    {
        size_t slot = 0;
        for (const auto& p : session.plugins)
            if (p.active && p.isLight() && slot++)
                lightMoved.insert(p.index);
    }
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
        const bool lightCell = lightMoved.count(w.key.origin) != 0;
        const bool ownPrevis = l.hasPrevis && l.visCell == w.key;
        if (lightCell && (!l.meshes.empty() || ownPrevis)) {
            const std::string origin = session.pluginName(w.key.origin);
            const std::string what = l.meshes.empty() ? "previs file" : ownPrevis ? "precombined meshes and previs file"
                                                                                  : "precombined meshes";
            WorldFinding f;
            f.kind = WorldFinding::Kind::LightPluginCell;
            f.risk = WorldFinding::Risk::Visual;
            f.cell = f.record = w.key;
            f.cellLabel = f.recordLabel = cellLabel;
            f.plugin = origin;
            f.problem = "the cell belongs to " + origin + ", a light plugin, and has " + what +
                        ". The game looks for them under a name holding the plugin's light slot, so it does not find "
                        "them (only the first light plugin's are found): objects can be missing or show through walls, "
                        "and the cell runs slower";
            f.fix = "Use a version of the mod that is not ESL-flagged, or compile it with Move precombined new cells "
                    "on (interior cells): the output then holds the files under the name the game looks for";
            r.findings.push_back(std::move(f));
        }
        if (!l.meshes.empty()) {
            ++r.precombinedCells;
            if (r.assetsChecked && !lightCell) {
                // Found by the cell's own plugin (no folder for Fallout4.esm) and its FormID.
                const std::string origin = session.pluginName(w.key.origin);
                const std::string folder = iequals(origin, "Fallout4.esm") ? std::string() : origin + "\\";
                std::vector<std::string> missing;
                // The cell's own mod ships a mesh, but another mod's copy wins.
                const std::string ownMod = session.plugins[w.plugin].sourceMod;
                size_t overwritten = 0;
                std::string overMod, overExample;
                for (uint32_t m : l.meshes) {
                    ++r.meshesChecked;
                    const std::string path = normalizeAssetPath("meshes\\precombined\\" + folder + hex8(w.key.objectId) +
                                                                "_" + hex8(m) + "_oc.nif");
                    if (!assetExists(session, path))
                        missing.push_back(path);
                    else if (const auto* a = session.assets.find(path); a && a->conflicting() && !ownMod.empty()) {
                        const std::string& top = session.assets.modName(a->winner());
                        if (top != ownMod && std::any_of(a->sources.begin(), a->sources.end(), [&](const AssetSource& s) {
                                return session.assets.modName(s) == ownMod;
                            })) {
                            if (!overwritten++) {
                                overMod = top;
                                overExample = path;
                            }
                        }
                    }
                }
                if (overwritten) {
                    const bool base = session.plugins[w.plugin].baseGame || session.plugins[w.plugin].creationClub;
                    WorldFinding f;
                    f.kind = WorldFinding::Kind::PrecombineMeshOverwritten;
                    f.risk = base ? WorldFinding::Risk::Note : WorldFinding::Risk::Crash;
                    f.cell = f.record = w.key;
                    f.cellLabel = f.recordLabel = cellLabel;
                    f.plugin = winner; // the other mod is named in the text: it is a mod, not a plugin to load after
                    f.problem = winner + " (from " + ownMod + ") wins this cell and its mod ships the precombined meshes "
                                "its record lists, but " + overMod + "'s copies win " + std::to_string(overwritten) +
                                " of the " + std::to_string(l.meshes.size()) + " (e.g. " + overExample + "): " +
                                (base ? "a mod replacing the game's own meshes without changing the cell, fine when "
                                        "they are optimised copies of the same meshes"
                                      : "meshes made for another version of the cell can crash the game when it loads");
                    f.fix = "In the mod manager, let " + ownMod + "'s precombined meshes win over " + overMod +
                            "'s (or hide " + overMod + "'s copies for this cell), or use a previs patch made for both";
                    r.findings.push_back(std::move(f));
                    overwrittenCells.insert(w.key);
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
        if (ownPrevis) {
            ++r.previsCells;
            if (r.assetsChecked && !lightCell) {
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
        // An exterior cell in a 3x3 block's previs file: the file must be installed (reported once per file).
        if (l.hasRvis && l.visCell != w.key && r.assetsChecked) {
            const std::string path = normalizeAssetPath("vis\\" + session.pluginName(l.visCell.origin) + "\\" +
                                                        hex8(l.visCell.objectId) + ".uvd");
            if (!assetExists(session, path)) {
                // The link as the plugin that made the cell has it: then no one changed it, and that plugin ships
                // no file for the block (a block with nothing to precompute has none). Bethesda's own: not reported.
                bool ownLink = true;
                if (&inst.front() != &w) {
                    try {
                        const auto first = readCellLists(session, inst.front(), w.key);
                        ownLink = first.hasRvis && first.visCell == l.visCell;
                    } catch (const std::exception&) {
                        ownLink = false;
                    }
                }
                const bool bethesda = session.plugins[inst.front().plugin].baseGame ||
                                      session.plugins[inst.front().plugin].creationClub;
                if (!(ownLink && bethesda)) {
                    auto& cells = missingClusterFiles[path];
                    if (cells.empty())
                        clusterOrder.push_back({path, l.visCell, winner, true});
                    cells.push_back(cellLabel);
                    for (auto& c : clusterOrder)
                        if (c.path == path)
                            c.ownLinks = c.ownLinks && ownLink;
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
                f.maker = had;
                fixFor(f, w.plugin, pre ? "cell's precombines" : "cell's previs");
                r.findings.push_back(std::move(f));
            }
        }
        // The cluster link: the winner (not partial) changes or removes the RVIS an earlier version set.
        if (!partial) {
            int last = -1;
            for (int i = 0; i + 1 < int(inst.size()); ++i)
                if (chain[size_t(i)].hasRvis)
                    last = i;
            if (last >= 0 && (!l.hasRvis || l.visCell != chain[size_t(last)].visCell)) {
                WorldFinding f;
                f.kind = WorldFinding::Kind::PrevisClusterChanged;
                f.risk = WorldFinding::Risk::Visual;
                f.cell = f.record = w.key;
                f.cellLabel = f.recordLabel = cellLabel;
                f.plugin = winner;
                f.maker = session.pluginName(inst[size_t(last)].plugin);
                const std::string before = session.formLabel(chain[size_t(last)].visCell);
                f.problem = winner + " wins this exterior cell and " +
                            (l.hasRvis ? "links it to the previs file of " + session.formLabel(l.visCell)
                                       : std::string("removes its link to a previs file")) +
                            ", where " + f.maker + " links it to " + before +
                            "'s: the game looks for its visibility in the wrong place (objects vanish or pop in)";
                fixFor(f, w.plugin, "previs of this block");
                r.findings.push_back(std::move(f));
            }
        }
        // Who made the precombined meshes the game loads: the plugin of the mod providing the mesh files (the last
        // version from that mod with the winner's mesh list: a previs pack ships rebuilt meshes under the same names,
        // made with its own changes), else the first version with the winner's mesh list (later ones copy it). The
        // providing mod only tells plugins apart when not every version of the cell comes from it (a plain Data
        // folder names every plugin's mod "Data").
        auto meshGenerator = [&]() -> int {
            if (r.assetsChecked) {
                const std::string origin = session.pluginName(w.key.origin);
                const std::string folder = iequals(origin, "Fallout4.esm") ? std::string() : origin + "\\";
                const std::string provider = providerOf(
                    session, normalizeAssetPath("meshes\\precombined\\" + folder + hex8(w.key.objectId) + "_" +
                                                hex8(l.meshes.front()) + "_oc.nif"));
                bool allFromProvider = true;
                int last = -1;
                for (int i = 0; i < int(inst.size()); ++i) {
                    const bool from = !provider.empty() && session.plugins[inst[size_t(i)].plugin].sourceMod == provider;
                    allFromProvider = allFromProvider && from;
                    if (from && chain[size_t(i)].meshes == l.meshes)
                        last = i;
                }
                if (last >= 0 && !allFromProvider)
                    return last;
            }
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
                    f.maker = gen.name;
                    f.problem = winner + " wins this cell, but its previs file (" + path + ") was made for " + gen.name +
                                ", whose master list differs: the game reads it with " + winner + "'s, so " +
                                std::to_string(differ) + " of its " + std::to_string(ids) +
                                " FormIDs name other records or none (e.g. " + example +
                                "). Objects can vanish or pop in depending on where you stand (the console command "
                                "tpc makes them reappear)";
                    fixFor(f, w.plugin, "cell's previs");
                    r.findings.push_back(std::move(f));
                }
            }
        }
        // The winner's list for a mesh against the version the installed mesh was made for: the last version from
        // the mod providing the file that lists it.
        if (r.assetsChecked && !l.meshes.empty() && !overwrittenCells.count(w.key)) {
            const std::string winnerMod = session.plugins[w.plugin].sourceMod;
            const std::string origin = session.pluginName(w.key.origin);
            const std::string folder = iequals(origin, "Fallout4.esm") ? std::string() : origin + "\\";
            auto refsOf = [](const CellLists& c, uint32_t m) {
                std::vector<FormKey> v;
                for (const auto& [mesh, ref] : c.pairs) // sorted: the refs come out in order
                    if (mesh == m)
                        v.push_back(ref);
                return v;
            };
            size_t differ = 0;
            int maker = -1;
            std::string example;
            for (uint32_t m : l.meshes) {
                const std::string provider = providerOf(
                    session, normalizeAssetPath("meshes\\precombined\\" + folder + hex8(w.key.objectId) + "_" +
                                                hex8(m) + "_oc.nif"));
                if (provider.empty() || provider == winnerMod)
                    continue;
                int made = -1;
                for (int i = 0; i + 1 < int(inst.size()); ++i)
                    if (session.plugins[inst[size_t(i)].plugin].sourceMod == provider &&
                        std::find(chain[size_t(i)].meshes.begin(), chain[size_t(i)].meshes.end(), m) !=
                            chain[size_t(i)].meshes.end())
                        made = i;
                if (made < 0)
                    continue;
                const auto mine = refsOf(l, m), theirs = refsOf(chain[size_t(made)], m);
                if (mine == theirs)
                    continue;
                if (!differ++) {
                    maker = made;
                    example = hex8(m) + ": " + std::to_string(mine.size()) + " reference(s) in " + winner + "'s list, " +
                              std::to_string(theirs.size()) + " in " + session.pluginName(inst[size_t(made)].plugin) + "'s";
                }
            }
            if (differ) {
                WorldFinding f;
                f.kind = WorldFinding::Kind::PrecombineListMismatch;
                f.risk = WorldFinding::Risk::Crash;
                f.cell = f.record = w.key;
                f.cellLabel = f.recordLabel = cellLabel;
                f.plugin = winner;
                const auto& made = session.plugins[inst[size_t(maker)].plugin];
                f.maker = made.name;
                f.problem = winner + " wins this cell with a precombine list that pairs " + std::to_string(differ) +
                            " of its " + std::to_string(l.meshes.size()) + " meshes with other references than " +
                            made.name + " (from " + made.sourceMod + "), whose meshes are the ones installed (e.g. mesh " +
                            example + "): the game loads those meshes with " + winner +
                            "'s list, which can crash it when the cell loads";
                fixFor(f, w.plugin, "cell's precombines");
                r.findings.push_back(std::move(f));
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
                    f.maker = gen;
                    f.problem = f.plugin + " loads after " + gen + ", which this cell's precombined meshes were made "
                                "with, and changes " + std::to_string(e.first) + " reference(s) baked into them (" +
                                join(std::vector<std::string>(e.second.begin(), e.second.end()), ", ") +
                                ", e.g. " + example + "): the meshes still show them as they were, so objects can "
                                "float, double up or not go away";
                    fixFor(f, plugin, "cell's precombines");
                    r.findings.push_back(std::move(f));
                }
            }
        }
    }

    for (const auto& c : clusterOrder) {
        const auto& cells = missingClusterFiles[c.path];
        WorldFinding f;
        f.kind = WorldFinding::Kind::MissingPrevisFile;
        f.risk = c.ownLinks ? WorldFinding::Risk::Note : WorldFinding::Risk::Visual;
        f.cell = f.record = c.cell;
        f.cellLabel = f.recordLabel = session.formLabel(c.cell);
        f.plugin = c.winner;
        std::vector<std::string> some(cells.begin(), cells.begin() + std::min<size_t>(cells.size(), 4));
        f.problem = std::to_string(cells.size()) + " exterior cell(s) keep their previs in the 3x3 block file " + c.path +
                    " (" + join(some, ", ") + (cells.size() > 4 ? ", ..." : "") +
                    "), which is in no archive or loose file: objects can vanish or show through walls there";
        if (c.ownLinks)
            f.problem += " (the plugins that made these cells link them there and ship no file for it: the block "
                         "may have nothing to precompute, so this is likely as intended)";
        f.fix = "Install the mod that provides the previs files for this block, or load the plugin whose previs files "
                "you have last for these cells";
        r.findings.push_back(std::move(f));
    }

    // What still names each deleted navmesh: the navmesh index (NAVI), other navmeshes (their edge links) and
    // references in the same cell (door links). Only the winning versions count (what the game loads).
    std::map<FormKey, std::vector<std::string>> navReferrers;
    {
        std::set<FormKey> navTargets, navCells;
        for (const auto& d : deleted)
            if (d.inst->signature == navmSig) {
                navTargets.insert(d.inst->key);
                if (d.cell.valid())
                    navCells.insert(d.cell);
            }
        if (!navTargets.empty()) {
            progress.stage("Finding what still names the deleted navmeshes");
            const Signature naviSig("NAVI");
            for (uint32_t gi = 0; gi < session.groups.size(); ++gi) {
                const auto inst = session.instances(session.groups[gi]);
                if (inst.empty())
                    continue;
                const auto& w = inst.back();
                if (w.flags & RecordFlags::Deleted)
                    continue;
                const bool candidate = w.signature == naviSig || w.signature == navmSig ||
                                       (isPlaced(w.signature) && w.parentRaw &&
                                        navCells.count(session.resolve(session.plugins[w.plugin], w.parentRaw)));
                if (!candidate)
                    continue;
                try {
                    for (const auto& [to, via] : refs::referencesOf(session, w))
                        if (navTargets.count(to) && !(to == w.key)) {
                            const std::string what = w.signature == naviSig  ? "the navmesh index (NAVI, " +
                                                                                  session.pluginName(w.plugin) + ")"
                                                     : w.signature == navmSig ? "navmesh " + session.formLabel(w.key)
                                                                              : "reference " + session.formLabel(w.key) +
                                                                                    " (" + via.str() + ")";
                            auto& v = navReferrers[to];
                            if (std::find(v.begin(), v.end(), what) == v.end())
                                v.push_back(what);
                        }
                } catch (const std::exception&) {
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
            std::string named;
            if (auto it = navReferrers.find(w.key); it != navReferrers.end() && !it->second.empty()) {
                std::vector<std::string> some(it->second.begin(),
                                              it->second.begin() + std::min<size_t>(it->second.size(), 5));
                named = " Still named by " + std::to_string(it->second.size()) + ": " + join(some, "; ") +
                        (it->second.size() > 5 ? "; ..." : "") + ".";
            }
            f.problem = f.plugin + " deletes this navmesh of " + defined +
                        ": the game can crash when the area loads or an actor paths through it." + named + viaBuild;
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

    // The base game's and Creation Club's own cells as Bethesda shipped them (a DLC's edits of the game's precombines, test cells
    // whose meshes were never shipped): nothing anyone can or needs to fix.
    r.findings.erase(std::remove_if(r.findings.begin(), r.findings.end(),
                                    [&](const WorldFinding& f) {
                                        const auto* p = session.findPlugin(f.plugin);
                                        return p && (p->baseGame || p->creationClub);
                                    }),
                     r.findings.end());
    // A mod's duplicated test cells ("...DUPLICATE000") are usually never visited: missing files there are notes.
    for (auto& f : r.findings)
        if ((f.kind == WorldFinding::Kind::MissingPrecombinedMesh || f.kind == WorldFinding::Kind::MissingPrevisFile) &&
            f.cellLabel.find("DUPLICATE") != std::string::npos) {
            f.risk = WorldFinding::Risk::Note;
            f.problem += " (a duplicated test cell, usually never visited in game)";
        }
    // Deleted references: one finding per plugin and cell, with the count and examples.
    {
        std::vector<WorldFinding> kept;
        std::map<std::tuple<int, std::string, FormKey>, std::vector<WorldFinding>> groups;
        std::vector<std::tuple<int, std::string, FormKey>> order;
        for (auto& f : r.findings) {
            if (f.kind != WorldFinding::Kind::DeletedReference && f.kind != WorldFinding::Kind::DeletedReferenceInPrecombine) {
                kept.push_back(std::move(f));
                continue;
            }
            const auto key = std::make_tuple(int(f.kind), f.plugin, f.cell);
            auto& g = groups[key];
            if (g.empty())
                order.push_back(key);
            g.push_back(std::move(f));
        }
        for (const auto& key : order) {
            auto& g = groups[key];
            if (g.size() == 1) {
                kept.push_back(std::move(g.front()));
                continue;
            }
            WorldFinding f = g.front();
            std::vector<std::string> some;
            for (size_t i = 0; i < g.size() && i < 8; ++i)
                some.push_back(g[i].recordLabel);
            f.recordLabel = std::to_string(g.size()) + " references (" + join(some, ", ") + (g.size() > 8 ? ", ..." : "") + ")";
            const bool inPre = f.kind == WorldFinding::Kind::DeletedReferenceInPrecombine;
            f.problem = f.plugin + " deletes " + std::to_string(g.size()) + " references of other plugins in this cell" +
                        (inPre ? ", and the cell's precombine or previs list still names them: the game can crash when "
                                 "the cell loads"
                               : " instead of disabling them: anything still pointing at one (a script, a linked "
                                 "reference, an enable parent) can crash the game");
            if (const auto at = g.front().problem.find(" ("); at != std::string::npos &&
                                                             g.front().problem.find("is an output of the build") != std::string::npos)
                f.problem += g.front().problem.substr(at);
            kept.push_back(std::move(f));
        }
        r.findings = std::move(kept);
    }
    std::stable_sort(r.findings.begin(), r.findings.end(), [](const WorldFinding& a, const WorldFinding& b) {
        if (riskOrder(a.risk) != riskOrder(b.risk))
            return riskOrder(a.risk) < riskOrder(b.risk);
        return a.cellLabel < b.cellLabel;
    });

    // Per plugin responsible, with the action to take.
    std::map<std::string, WorldPluginSummary> sums;
    std::map<std::string, std::set<FormKey>> cellsOf;
    std::map<std::string, std::set<std::string>> makersOf, fixedMakersOf;
    std::set<std::string> missingToInstall; // plugins with missing files that are more than notes
    for (const auto& f : r.findings) {
        if ((f.kind == WorldFinding::Kind::MissingPrecombinedMesh || f.kind == WorldFinding::Kind::MissingPrevisFile) &&
            f.risk != WorldFinding::Risk::Note)
            missingToInstall.insert(f.plugin);
        auto& p = sums[f.plugin];
        p.plugin = f.plugin;
        (f.risk == WorldFinding::Risk::Crash ? p.crash : f.risk == WorldFinding::Risk::Visual ? p.visual : p.note)++;
        ++p.kinds[f.kind];
        if (f.cell.valid())
            cellsOf[f.plugin].insert(f.cell);
        if (!f.maker.empty() && f.maker != f.plugin)
            (f.makerCanLoadAfter ? makersOf : fixedMakersOf)[f.plugin].insert(f.maker);
    }
    for (auto& [name, p] : sums) {
        p.cells = cellsOf[name].size();
        p.makers.assign(makersOf[name].begin(), makersOf[name].end());
        p.fixedMakers.assign(fixedMakersOf[name].begin(), fixedMakersOf[name].end());
        const std::string makers = join(p.makers, ", ");
        const std::string fixedMakers = join(p.fixedMakers, ", ");
        std::vector<std::string> act;
        auto has = [&](WorldFinding::Kind k) { return p.kinds.count(k) != 0; };
        if (has(WorldFinding::Kind::DeletedNavmesh))
            act.push_back("restore the navmesh(es) it deletes (or a patch that does)");
        if (has(WorldFinding::Kind::DeletedReferenceInPrecombine) || has(WorldFinding::Kind::DeletedReference))
            act.push_back("in xEdit, run Undelete and Disable References on it");
        if (missingToInstall.count(name))
            act.push_back("install the precombined meshes and previs files its cell records expect (usually the "
                          "previs or precombine mod's archives)");
        else if (has(WorldFinding::Kind::MissingPrecombinedMesh) || has(WorldFinding::Kind::MissingPrevisFile))
            act.push_back("likely nothing to do: the files it does not ship are for test cells or previs blocks it "
                          "made that way");
        if (has(WorldFinding::Kind::LightPluginCell))
            act.push_back("use a version of it that is not ESL-flagged, or compile it with Move precombined new cells "
                          "on: the game cannot find a light plugin's precombines and previs");
        if (has(WorldFinding::Kind::PrecombineMeshOverwritten))
            act.push_back("in the mod manager, let its mod's precombined meshes win over the other mod's copies "
                          "(each finding names it), or use a previs patch made for both");
        if (has(WorldFinding::Kind::PrecombineListMismatch) || has(WorldFinding::Kind::PrevisWrongMasters) ||
            has(WorldFinding::Kind::StalePrecombine) ||
            has(WorldFinding::Kind::PrevisClusterChanged) || has(WorldFinding::Kind::PrecombinesDropped) ||
            has(WorldFinding::Kind::PrevisDropped))
        {
            if (!makers.empty())
                act.push_back("load " + makers + " after it (or use a patch made for both)");
            if (!fixedMakers.empty())
                act.push_back("it breaks precombines or previs of " + fixedMakers +
                              ", which load before it by design: use a previs/precombine patch for it (for example "
                              "PRP, if it covers it) or regenerate them with it loaded");
            if (makers.empty() && fixedMakers.empty())
                act.push_back("use a previs/precombine patch made for it, or regenerate them with it loaded");
        }
        p.action = join(act, "; ");
        r.byPlugin.push_back(p);
    }
    std::sort(r.byPlugin.begin(), r.byPlugin.end(), [](const WorldPluginSummary& a, const WorldPluginSummary& b) {
        if (a.crash != b.crash)
            return a.crash > b.crash;
        const size_t ta = a.crash + a.visual + a.note, tb = b.crash + b.visual + b.note;
        if (ta != tb)
            return ta > tb;
        return a.plugin < b.plugin;
    });
    return r;
}

std::string worldCheckForCrash(const WorldCheckResult& r, const Session& session, const diagnostics::CrashReport& crash)
{
    std::vector<FormKey> cells;
    for (const auto& ref : crash.refs) {
        if (ref.where.find("TESObjectCELL") == std::string::npos && ref.type.find("CELL") == std::string::npos)
            continue;
        const auto* p = session.findPlugin(ref.plugin);
        if (!p)
            continue;
        const FormKey k{p->index, ref.objectId};
        if (std::find(cells.begin(), cells.end(), k) == cells.end())
            cells.push_back(k);
    }
    if (cells.empty())
        return {};
    std::string o = "Cells in this crash, against Check Cells:\n";
    for (const auto& c : cells) {
        std::vector<const WorldFinding*> fs;
        for (const auto& f : r.findings)
            if (f.cell == c)
                fs.push_back(&f);
        const size_t crashes = static_cast<size_t>(
            std::count_if(fs.begin(), fs.end(), [](const WorldFinding* f) { return f->risk == WorldFinding::Risk::Crash; }));
        o += "  " + session.formLabel(c) + ": ";
        if (fs.empty()) {
            o += "no known problem\n";
            continue;
        }
        o += std::to_string(fs.size()) + " finding(s), " + std::to_string(crashes) + " crash risk(s)\n";
        for (const auto* f : fs)
            o += "    [" + std::string(worldRiskName(f->risk)) + "] " + worldFindingKindName(f->kind) + ": " +
                 f->recordLabel + " (" + f->plugin + ")\n";
    }
    return o;
}

std::string precombineCrashCheck(Session& session, const diagnostics::CrashReport& crash, const WorldCheckResult* checked)
{
    if (crash.precombines.empty())
        return {};
    const Signature cellSig("CELL");
    std::string o = "The precombined mesh" + std::string(crash.precombines.size() > 1 ? "es" : "") +
                    " in this crash, against the scanned load order:\n";
    for (size_t pi = 0; pi < crash.precombines.size() && pi < 3; ++pi) {
        const auto& p = crash.precombines[pi];
        // The cells with this object ID (in the plugin the log's path names, if any), and those whose winning record
        // lists the mesh.
        std::vector<uint32_t> candidates, matches;
        for (uint32_t gi = 0; gi < session.groups.size(); ++gi) {
            const auto inst = session.instances(session.groups[gi]);
            if (inst.empty())
                continue;
            const auto& w = inst.back();
            if (w.signature != cellSig || w.key.objectId != p.cellObjectId)
                continue;
            if (!p.plugin.empty() && !iequals(session.pluginName(w.key.origin), p.plugin))
                continue;
            candidates.push_back(gi);
            try {
                const auto l = readCellLists(session, w, w.key);
                if (std::find(l.meshes.begin(), l.meshes.end(), p.meshHash) != l.meshes.end())
                    matches.push_back(gi);
            } catch (const std::exception&) {
            }
        }
        o += "\n  " + p.name + ":\n";
        if (matches.empty()) {
            o += "    No cell's winning record in the scanned load order lists this mesh";
            if (candidates.empty())
                o += ", and no cell has object ID " + hex8(p.cellObjectId).substr(2) +
                     ": the crash log may come from another load order\n";
            else {
                o += " (cells with its object ID:";
                for (size_t i = 0; i < candidates.size() && i < 5; ++i)
                    o += (i ? ", " : " ") + session.formLabel(session.instances(session.groups[candidates[i]]).back().key);
                o += "). The game had a record that lists it, so the load order differs from the one scanned (rescan "
                     "the load order the game ran), or a plugin loaded by other means changed the cell\n";
            }
            continue;
        }
        for (uint32_t gi : matches) {
            const auto inst = session.instances(session.groups[gi]);
            const auto& w = inst.back();
            const FormKey cell = w.key;
            const std::string origin = session.pluginName(cell.origin);
            const std::string path = normalizeAssetPath("meshes\\precombined\\" +
                                                        (iequals(origin, "Fallout4.esm") ? std::string() : origin + "\\") +
                                                        hex8(cell.objectId) + "_" + hex8(p.meshHash) + "_oc.nif");
            const std::string winner = session.pluginName(w.plugin);
            const std::string winnerMod = session.plugins[w.plugin].sourceMod;
            o += "    Cell " + session.formLabel(cell) + ". Its winning record is from " + winner +
                 (winnerMod.empty() ? std::string() : " (mod: " + winnerMod + ")") + ".\n";
            // Every version of the cell: which lists this mesh.
            o += "    Plugins that change the cell, in load order:\n";
            std::vector<std::string> listing; // mods of the versions that list the mesh
            for (const auto& i : inst) {
                const auto& plugin = session.plugins[i.plugin];
                std::string what;
                try {
                    const auto l = readCellLists(session, i, cell);
                    const bool lists = std::find(l.meshes.begin(), l.meshes.end(), p.meshHash) != l.meshes.end();
                    if (lists)
                        listing.push_back(plugin.sourceMod);
                    what = lists ? "lists this mesh (" + std::to_string(l.meshes.size()) + " meshes)"
                         : l.meshes.empty() ? std::string("no precombined meshes")
                                            : "other meshes (" + std::to_string(l.meshes.size()) + ")";
                } catch (const std::exception&) {
                    what = "could not be read";
                }
                o += "      " + plugin.name + (plugin.sourceMod.empty() ? std::string() : " [" + plugin.sourceMod + "]") +
                     ": " + what + (&i == &w ? "  <- wins" : "") + "\n";
            }
            // Who provides the mesh file.
            std::string provider;
            if (const auto* a = session.assets.find(path)) {
                provider = session.assets.modName(a->winner());
                o += "    The mesh file " + path + " comes from " + session.assets.sourceLabel(a->winner());
                if (a->sources.size() > 1) {
                    o += "; it overwrites the copies in";
                    for (size_t s = a->sources.size() - 1; s-- > 0;)
                        o += " " + session.assets.sourceLabel(a->sources[s]) + (s ? "," : "");
                }
                o += ".\n";
            } else if (const auto* f = session.vfs.find(path)) {
                provider = session.vfs.winnerName(*f);
                o += "    The mesh file " + path + " comes from " + provider + ".\n";
            } else if (session.assetsScanned) {
                o += "    The mesh file " + path + " is in no archive or loose file of the scanned load order.\n";
            } else {
                o += "    The asset scan did not run, so the mesh file's mod is not known: scan with assets.\n";
            }
            // What it points to.
            bool sameModEverywhere = !provider.empty();
            for (const auto& i : inst)
                sameModEverywhere = sameModEverywhere && session.plugins[i.plugin].sourceMod == provider;
            std::string verdict;
            if (provider.empty())
                verdict = session.assetsScanned ? "The mesh the game loaded is not installed now: the load order differs "
                                                  "from the one the game ran"
                                                : std::string();
            else if (sameModEverywhere)
                verdict = "Every plugin and the mesh come from " + provider +
                          " (a plain Data folder does not tell mods apart): compare the plugins above with the mod that "
                          "installed the mesh";
            else if (provider == winnerMod)
                verdict = "The winning record and the mesh come from the same mod (" + provider +
                          "). If the crash repeats here, the mesh file may be damaged (reinstall " + provider +
                          "), or a reference in its precombine was changed by another plugin: Check Cells lists those";
            else if (std::find(listing.begin(), listing.end(), provider) != listing.end())
                verdict = "The mesh comes from " + provider + ", made for its own version of the cell, but " + winner +
                          " wins the cell. If " + winner + " changes the cell's references, the mesh no longer matches "
                          "them: load " + provider + "'s plugin after " + winner +
                          ", or use a previs patch made for both";
            else
                verdict = "The mesh comes from " + provider + ", which has no plugin that changes this cell: its file "
                          "replaces the mesh made for " + winner + (winnerMod.empty() ? "" : " (" + winnerMod + ")") +
                          ". Let " + (winnerMod.empty() ? winner : winnerMod) +
                          "'s mesh win (mod manager order), or use a previs patch made for both";
            if (!verdict.empty())
                o += "    What it points to: " + verdict + ".\n";
            if (checked) {
                size_t n = 0;
                for (const auto& f : checked->findings)
                    if (f.cell == cell) {
                        if (!n++)
                            o += "    Check Cells for this cell:\n";
                        o += "      [" + std::string(worldRiskName(f.risk)) + "] " + worldFindingKindName(f.kind) + ": " +
                             f.problem + "\n";
                    }
                if (!n)
                    o += "    Check Cells found no problem in this cell.\n";
            } else {
                o += "    Run Diagnostics -> Check Cells and read the crash log again to add this cell's known "
                     "problems.\n";
            }
        }
    }
    return o;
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
    o += "\nBy plugin (the one responsible), most crash risks first:\n";
    for (size_t i = 0; i < r.byPlugin.size() && i < 40; ++i) {
        const auto& p = r.byPlugin[i];
        o += "  " + p.plugin + ": " + std::to_string(p.crash) + " crash risk(s), " + std::to_string(p.visual) +
             " visual, " + std::to_string(p.note) + " note(s) in " + std::to_string(p.cells) + " cell(s). What to do: " +
             p.action + "\n";
    }
    if (r.byPlugin.size() > 40)
        o += "  ... " + std::to_string(r.byPlugin.size() - 40) + " more plugins\n";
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

std::string worldCheckSummaryTsv(const WorldCheckResult& r)
{
    std::string o = "#plugin\tcrash_risks\tvisual\tnotes\tcells\tbreaks_data_of\taction\n";
    for (const auto& p : r.byPlugin)
        o += p.plugin + "\t" + std::to_string(p.crash) + "\t" + std::to_string(p.visual) + "\t" + std::to_string(p.note) +
             "\t" + std::to_string(p.cells) + "\t" + join(p.makers, ", ") + "\t" + p.action + "\n";
    return o;
}

std::string worldCheckTsv(const WorldCheckResult& r)
{
    auto clean = [](std::string s) {
        std::replace(s.begin(), s.end(), '\t', ' ');
        std::replace(s.begin(), s.end(), '\n', ' ');
        return s;
    };
    std::string o = "#risk\tkind\tcell\trecord\tplugin\tbreaks_data_of\tproblem\tfix\n";
    for (const auto& f : r.findings)
        o += std::string(worldRiskName(f.risk)) + "\t" + worldFindingKindName(f.kind) + "\t" + clean(f.cellLabel) + "\t" +
             clean(f.recordLabel) + "\t" + clean(f.plugin) + "\t" + clean(f.maker) + "\t" + clean(f.problem) + "\t" +
             clean(f.fix) + "\n";
    return o;
}

} // namespace fo4mx
