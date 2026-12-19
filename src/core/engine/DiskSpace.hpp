#pragma once

#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <vector>

namespace fo4mx {

// Free disk space before a long task: what the build and export will write, by drive, against what is free.
// A build that runs out of space fails partway (often in its last minutes, writing the export).
struct DiskNeed {
    std::filesystem::path where; // a folder on the drive (need not exist yet: its nearest existing parent counts)
    std::string what;            // "the new export (the size of the last one)"
    uint64_t bytes = 0;
};

// The drives short of space, one sentence each, or empty. `spaceOf` reads a folder's free space (tests pass
// their own); needs on the same drive add up.
std::string assessDiskSpace(const std::vector<DiskNeed>& needs,
                            const std::function<std::filesystem::space_info(const std::filesystem::path&)>& spaceOf = {});

// Bytes in the files under a folder (0 when missing).
uint64_t folderSize(const std::filesystem::path& folder);

} // namespace fo4mx
