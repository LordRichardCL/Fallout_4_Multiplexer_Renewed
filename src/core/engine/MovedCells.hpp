#pragma once

#include <filesystem>
#include <map>
#include <string>
#include <vector>

namespace fo4mx {

class Session;
struct CompiledOutput;

// The new cells a build moved into its outputs with their precombined meshes and previs files (stage PC2), as a
// list to walk through in the game: how to get into each one, and what to look for. Written with each export as
// Multiplexer_MovedCells.tsv, so the list is there after the app restarts.
struct MovedCell {
    std::string editorId;             // what the console's coc command takes; empty: only through a door
    std::string plugin, output;
    std::string formId;               // its FormID in the output, without the load order byte
    size_t meshes = 0;                // precombined mesh files moved
    bool previs = false;
    std::vector<std::string> doorsIn; // where compiled doors lead in from ("Commonwealth -3,12", "MyModHall")
    std::string command() const { return editorId.empty() ? std::string() : "coc " + editorId; }
};

inline constexpr const char* kMovedCellsFile = "Multiplexer_MovedCells.tsv";

// Most precombined meshes first: those are the hardest test.
std::vector<MovedCell> movedCells(const Session& session, const CompiledOutput& out);
std::string movedCellsTable(const std::vector<MovedCell>& cells);
// From an export folder (the run folder or its Data folder); empty when that build moved none.
std::vector<MovedCell> readMovedCells(const std::filesystem::path& exportFolder);
// The list as text, with what was noted for each cell ("ok", "problem"; by FormID and output, see cellKey).
std::string formatMovedCells(const std::vector<MovedCell>& cells, const std::map<std::string, std::string>& results);
std::string cellKey(const MovedCell& cell);

} // namespace fo4mx
