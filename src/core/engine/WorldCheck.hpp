#pragma once

#include "esp/FormId.hpp"
#include "util/Progress.hpp"

#include <cstddef>
#include <string>
#include <vector>

namespace fo4mx {

class Session;

// Previs and precombine check, step 1 (docs/WORLD_CHECK.md): what in the load order as it stands, with or
// without a build, can crash the game or break a cell, read from the winning version of every record.
//  - Deleted references and navmeshes: a plugin that deletes another plugin's placed reference or navmesh
//    (instead of disabling it). Anything still pointing at it can crash the game; a cell's precombine or
//    previs list still naming it is checked here, and makes it a crash risk.
//  - Missing precombined meshes: a cell's precombine list (XCRI) names meshes the game loads with the cell
//    (meshes\precombined\<cell's plugin>\<cell>_<mesh>_oc.nif); one no archive or loose file provides can
//    crash the game when the cell loads.
//  - Missing previs files: a cell with previs data (XPRI) whose vis\<plugin>\<cell>.uvd is not there.
// Nothing is changed: it only reads.
struct WorldFinding {
    enum class Kind { DeletedNavmesh, DeletedReferenceInPrecombine, DeletedReference, MissingPrecombinedMesh, MissingPrevisFile };
    enum class Risk { Crash, Visual, Note };
    Kind kind = Kind::DeletedReference;
    Risk risk = Risk::Note;
    FormKey cell;        // the cell it is in (invalid when not known)
    FormKey record;      // the record concerned (the deleted record, or the cell)
    std::string cellLabel;
    std::string recordLabel;
    std::string plugin;  // the plugin responsible: the one deleting it, or the cell's winner
    std::string problem; // what is wrong, in words
    std::string fix;     // what to do about it
};
const char* worldFindingKindName(WorldFinding::Kind k);
const char* worldRiskName(WorldFinding::Risk r);

struct WorldCheckResult {
    std::vector<WorldFinding> findings; // crash risks first, then by cell
    size_t cellsChecked = 0;
    size_t precombinedCells = 0;
    size_t meshesChecked = 0;
    size_t previsCells = 0;
    bool assetsChecked = false; // the asset scan ran (meshes and previs files can be looked for)
    size_t crashRisks() const;
};

WorldCheckResult checkWorld(Session& session, ProgressSink& progress = nullProgress());

// The findings as text (a summary, then each finding), and as tab-separated rows for tools.
std::string formatWorldCheck(const WorldCheckResult& r, size_t maxFindings = 500);
std::string worldCheckTsv(const WorldCheckResult& r);

} // namespace fo4mx
