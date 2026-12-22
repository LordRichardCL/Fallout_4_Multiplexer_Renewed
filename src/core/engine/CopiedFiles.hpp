#pragma once

#include "engine/ChangeDetector.hpp"
#include "vfs/VirtualFileSystem.hpp"

#include <filesystem>
#include <string>
#include <vector>

namespace fo4mx {

// A file an export copied from a mod, as its lists beside the outputs name it (voices, faces, LOD billboards, archive
// winners, previs files, moved cells' meshes). The game uses the copy, so when the mod updates its own file the copy
// is out of date until the next build.
struct CopiedFile {
    std::string copy;    // under the output folder
    std::string source;  // the mod's file
    std::string archive; // the archive it came from; empty: a loose file
    bool exact = true;   // the copy has its source's size (a translated previs file need not)
};

// The copies an export lists. Those of lists written before they named the archive are left out: where they came from
// is not known.
std::vector<CopiedFile> readCopiedFiles(const std::filesystem::path& outputDirectory);

// Loose files the copies came from that are gone or have another size than the copy, and loose files added since over
// ones copied from an archive, by the mod providing them now.
// (Sizes, not dates: a mod manager's deployment changes dates. A change that keeps the size is not seen.)
std::vector<CopiedChange> changedLooseSources(const std::filesystem::path& outputDirectory, const VirtualFileSystem& vfs);

// Marks the archives and mods in `report` whose updated files the build holds older copies of: a rebuild is needed.
void addCopiedChanges(ChangeReport& report, const std::filesystem::path& outputDirectory,
                      const std::vector<CopiedChange>& loose);

} // namespace fo4mx
