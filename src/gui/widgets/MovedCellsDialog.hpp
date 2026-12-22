#pragma once

#include "engine/MovedCells.hpp"

class QWidget;

namespace gui {

// "Cells to Walk Through": the build's moved cells with the console command for each, and what was found there.
void showMovedCells(QWidget* parent, const std::vector<fo4mx::MovedCell>& cells);
// What was noted for each cell of the build being tested (kept with the test steps, which a new export starts over).
std::map<std::string, std::string> movedCellResults();

} // namespace gui
