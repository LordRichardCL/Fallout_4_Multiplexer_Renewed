#include "engine/WorldCheck.hpp"

#include "engine/Session.hpp"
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
    std::string o = "Previs and precombine check (step 1: deleted records, missing meshes and previs files)\n\n";
    o += std::to_string(r.cellsChecked) + " cells checked; " + std::to_string(r.precombinedCells) +
         " with precombined meshes (" + std::to_string(r.meshesChecked) + " meshes looked for), " +
         std::to_string(r.previsCells) + " with their own previs data.\n";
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
