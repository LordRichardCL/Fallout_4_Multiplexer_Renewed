#pragma once

#include <cstddef>
#include <filesystem>
#include <string>

namespace fo4mx {

// The results database (multiplexer.sqlite) holds what a scan, analysis and build found, all of which can be
// made again, and the user's conflict winner choices, which cannot. A crash or power cut while it is written
// can leave it damaged; opening it then failed every task until the file was deleted by hand.
//
// checkResultsDatabase opens it and reads its schema and the winner choices. When SQLite says the file is
// damaged ("file is not a database", "database disk image is malformed"), the file is set aside as
// <name>.unreadable (kept for a support request), a new one is created, and the winner choices are put back:
// those still readable in the damaged file, else the last decisions backup. Anything else (locked, no
// permission) is left alone: only damage is acted on.
struct DatabaseCheck {
    bool recovered = false;
    std::string problem;              // what SQLite said
    std::filesystem::path setAside;   // the damaged file's new name
    size_t choicesRestored = 0;
    std::string restoredFrom;         // "the damaged database", "the decisions backup" or ""
    std::string notice() const;       // for the user; empty when nothing happened
};

DatabaseCheck checkResultsDatabase(const std::filesystem::path& database);
// The same for damage found later, while a task read the file (SQLite reads a damaged page only when a query
// reaches it): `problem` is what SQLite said. The file must be closed first. Does nothing when `problem` is not
// damage (isDatabaseDamage).
DatabaseCheck recoverResultsDatabase(const std::filesystem::path& database, const std::string& problem);

// Beside the database: <stem>_decisions.backup.json, the user's choices written after each change
// (engine/Decisions.hpp), read back when the database had to be recreated.
std::filesystem::path decisionsBackupPath(const std::filesystem::path& database);

// Whether an error message from SQLite means a damaged file.
bool isDatabaseDamage(const std::string& message);

} // namespace fo4mx
