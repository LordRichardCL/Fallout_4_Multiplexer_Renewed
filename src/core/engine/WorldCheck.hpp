#pragma once

#include "esp/FormId.hpp"
#include "util/Progress.hpp"

#include <cstddef>
#include <map>
#include <string>
#include <vector>

namespace fo4mx {

class Session;
namespace diagnostics {
struct CrashReport;
}

// Previs and precombine check (docs/WORLD_CHECK.md): what in the load order as it stands, with or without a
// build, can crash the game or break a cell, read from the winning version of every record.
//  - Deleted references and navmeshes: a plugin that deletes another plugin's placed reference or navmesh
//    (instead of disabling it). Anything still pointing at it can crash the game; a cell's precombine or
//    previs list still naming it is checked here, and makes it a crash risk.
//  - Missing precombined meshes: a cell's precombine list (XCRI) names meshes the game loads with the cell
//    (meshes\precombined\<cell's plugin>\<cell>_<mesh>_oc.nif); one no archive or loose file provides can
//    crash the game when the cell loads.
//  - Missing previs files: a cell with previs data (XPRI) whose vis\<plugin>\<cell>.uvd is not there.
//  - Previs read with another master list: the game reads a previs file's FormIDs in the numbering of the
//    plugin whose cell record wins; when that is not the plugin the file was made with (the one from the mod
//    providing the file) and their master lists differ, objects vanish or pop in.
//  - Stale precombines: a plugin loading after the one the precombined meshes were made with moves,
//    replaces, rescales or disables a reference baked into them (floating, doubled or missing objects).
//  - Precombines or previs dropped: the winning cell record (not a partial one) has none, though an earlier
//    plugin added them (the cell loads slower).
//  - Exterior previs clusters: an exterior cell's previs lives in its 3x3 block's file (RVIS); a winning record
//    that changes or removes that link, or a cluster file that is not installed.
//  - Precombined meshes from another mod: the mod of the winning cell record ships the meshes its list names,
//    but another mod's copies of those files win (mod manager order); or the winning record lists, for a mesh,
//    other references than the version of the cell the installed mesh was made for (the mod providing the
//    file). Either way the game loads meshes that do not match the record, which can crash it as the cell loads
//    (in BGSCombinedCellGeometryDB). A plain Data folder does not tell mods apart, so neither is reported there.
//  - Deleted navmeshes are checked for what still names them (the navmesh index, other navmeshes' edges, door
//    links in the same cell).
// byPlugin sums it up per plugin responsible, with the action to take.
// Nothing is changed: it only reads.
struct WorldFinding {
    enum class Kind {
        DeletedNavmesh,
        DeletedReferenceInPrecombine,
        DeletedReference,
        MissingPrecombinedMesh,
        MissingPrevisFile,
        PrevisWrongMasters, // the cell's winner reads its previs file with another master list than it was made with
        StalePrecombine,    // a later plugin moves, replaces, rescales or disables references baked into precombines
        PrecombinesDropped, // the winning cell record drops precombines an earlier plugin added
        PrevisDropped,      // ... or previs data
        PrevisClusterChanged, // an exterior cell's link to its 3x3 block's previs file (RVIS) changed or removed
        PrecombineMeshOverwritten, // the cell's own mod ships its precombined meshes, but another mod's copies win
        PrecombineListMismatch,    // the winner pairs a mesh with other references than the version it was made for
        LightPluginCell, // a light plugin's own cell has precombine or previs data: the game cannot find its files
    };
    enum class Risk { Crash, Visual, Note };
    Kind kind = Kind::DeletedReference;
    Risk risk = Risk::Note;
    FormKey cell;        // the cell it is in (invalid when not known)
    FormKey record;      // the record concerned (the deleted record, or the cell)
    std::string cellLabel;
    std::string recordLabel;
    std::string plugin;  // the plugin responsible: the one deleting it, or the cell's winner
    std::string maker;   // the plugin whose data it breaks (the previs or precombine maker), when there is one
    // Whether `maker` can load after `plugin` at all: not when it is the base game or Creation Club content, an
    // ESM-flagged plugin while `plugin` is a plain one, or one of `plugin`'s masters.
    bool makerCanLoadAfter = false;
    std::string problem; // what is wrong, in words
    std::string fix;     // what to do about it
};
const char* worldFindingKindName(WorldFinding::Kind k);
const char* worldRiskName(WorldFinding::Risk r);

// The findings of one plugin (the one responsible), with what to do about them.
struct WorldPluginSummary {
    std::string plugin;
    size_t crash = 0, visual = 0, note = 0;
    size_t cells = 0;                      // distinct cells
    std::map<WorldFinding::Kind, size_t> kinds;
    std::vector<std::string> makers;       // plugins whose data it breaks
    std::vector<std::string> fixedMakers;  // ... of them, those that cannot load after it (a patch is needed)
    std::string action;                    // what to do, in words
};

struct WorldCheckResult {
    std::vector<WorldFinding> findings; // crash risks first, then by cell
    std::vector<WorldPluginSummary> byPlugin; // most crash risks first, then most findings
    size_t cellsChecked = 0;
    size_t precombinedCells = 0;
    size_t meshesChecked = 0;
    size_t previsCells = 0;
    size_t previsFilesRead = 0;   // previs files read to compare numberings
    size_t bakedRefsCompared = 0; // references of precombined meshes compared with the version they were made from
    bool assetsChecked = false; // the asset scan ran (meshes and previs files can be looked for)
    size_t crashRisks() const;
};

WorldCheckResult checkWorld(Session& session, ProgressSink& progress = nullProgress());

// The findings for the cells a crash log names (TESObjectCELL in its registers or stack), as text: empty when it
// names no cell. `session` gives the crash log's plugin names their place in the load order.
std::string worldCheckForCrash(const WorldCheckResult& r, const Session& session, const diagnostics::CrashReport& crash);

// The precombined meshes a crash log names (a node "0000E4CD_135B94FB_OC"), against the scanned load order: the
// cell whose winning record lists that mesh, which plugin wins it and from which mod, which plugins change it and
// which list the mesh, and which mods provide the mesh file, with what that points to. With `checked` (Check Cells
// ran), the cell's findings are added. Empty when the log names no precombined mesh.
std::string precombineCrashCheck(Session& session, const diagnostics::CrashReport& crash,
                                 const WorldCheckResult* checked = nullptr);

// The findings as text (a summary, then each finding), and as tab-separated rows for tools.
std::string formatWorldCheck(const WorldCheckResult& r, size_t maxFindings = 500);
std::string worldCheckTsv(const WorldCheckResult& r);
std::string worldCheckSummaryTsv(const WorldCheckResult& r);

} // namespace fo4mx
