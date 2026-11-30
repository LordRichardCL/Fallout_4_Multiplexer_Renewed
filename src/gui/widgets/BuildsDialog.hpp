#pragma once

class QWidget;

namespace gui {

class AppController;

// Lists the finished builds in the output folder (date, size, latest, in use, report) and deletes the
// older ones, keeping the newest N (a saved setting), the latest and the one the game uses.
void showBuildsDialog(AppController* app, QWidget* parent);

} // namespace gui
