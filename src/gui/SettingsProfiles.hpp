#pragma once

// Settings profiles: named sets of the build choices (the Compilation page's options, the plugins never compiled or
// chosen, the diagnostics helpers), kept under profiles/<name>/ in QSettings and shared as a .json file. The
// installation (game, mod manager, folders) is left out: it belongs to the PC, not to the way of building.

#include <QString>
#include <QStringList>

namespace gui::profiles {

// The settings keys a profile holds.
const QStringList& keys();
QStringList names();
// A profile's name as stored: trimmed, no slashes; empty when nothing is left.
QString cleanName(const QString& name);
// Copies the saved settings into the profile (replacing one with that name).
bool save(const QString& name);
// Copies the profile into the settings; false when there is no such profile.
bool load(const QString& name);
void remove(const QString& name);
// The profile last saved or used (empty when none, or it was deleted), and whether the saved settings have
// changed from it since.
QString inUse();
bool changedSinceUse();
bool exportTo(const QString& name, const QString& file, QString* error);
// Reads a profile file and saves it under its name (or `rename`); returns the name, empty on failure.
QString importFrom(const QString& file, QString* error, const QString& rename = {});

} // namespace gui::profiles
