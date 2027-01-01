#pragma once

#include <cstddef>
#include <cstdint>
#include <ctime>
#include <filesystem>
#include <string>
#include <vector>

namespace fo4mx {

struct ResolvedInstall;

// A copy of the newest saves, made just before Apply to Game switches the load order over. Saves hold records
// by FormID; a save made after switching and loaded under the old load order (or the reverse) can lose what the
// compiled plugins added, and the game overwrites saves in place (autosaves, quicksaves). This keeps a way back.
//
// The newest kSaves .fos files and their F4SE co-saves (<name>.f4se; <name>.fos.mm with medium plugins) are
// copied, with their dates, into "<My Games\Fallout4>\Multiplexer Save Backups\Before Apply <date time>" (Switch
// Back makes "Before Switch Back <date time>" the same way). Only the newest kKept such folders are kept; nothing
// else in the backup folder is ever removed. When the newest saves are already in the latest backup unchanged
// (Apply pressed twice, as Vortex's two steps do), nothing is copied.
namespace save_backup {

constexpr size_t kSaves = 5;
constexpr size_t kKept = 5;
constexpr const char* kRootName = "Multiplexer Save Backups";
constexpr const char* kPrefix = "Before "; // "Before Apply <date time>", "Before Switch Back <date time>"

// Where the game writes this install's saves: the MO2 profile's own "saves" folder when the profile keeps its
// saves (LocalSaves=true), else "My Games\Fallout4" + the INI's SLocalSavePath (default "Saves").
std::filesystem::path savesFolder(const ResolvedInstall& install);
// "My Games\Fallout4\Multiplexer Save Backups" (beside the INIs, not inside the saves folder the game lists).
std::filesystem::path backupRoot(const ResolvedInstall& install);

struct Plan {
    std::filesystem::path savesFolder;
    std::filesystem::path root;               // where the backup goes
    std::vector<std::filesystem::path> files; // saves and co-saves to copy, newest save first
    size_t saves = 0;
    uintmax_t bytes = 0;
    std::filesystem::path alreadyIn; // the newest saves are already, unchanged, in this backup
    std::string summary() const;     // one line for the Apply to Game preview
};

Plan plan(const std::filesystem::path& savesFolder, const std::filesystem::path& root, size_t count = kSaves);

struct Result {
    std::filesystem::path folder; // the new backup (empty when nothing was copied)
    size_t saves = 0;
    uintmax_t bytes = 0;
    std::vector<std::filesystem::path> removed; // older backups removed (beyond kKept)
};

// Copies what plan() found into a new folder "Before <what> <date time>" (written as "<name>.tmp", renamed when
// complete), then removes the oldest backups beyond `keep`. Throws, leaving no partial backup, when a copy fails
// (disk full...).
Result run(const Plan& plan, const std::filesystem::path& root, size_t keep = kKept,
           std::time_t now = std::time(nullptr), const std::string& what = "Apply");

} // namespace save_backup
} // namespace fo4mx
