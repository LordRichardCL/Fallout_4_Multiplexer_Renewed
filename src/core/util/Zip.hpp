#pragma once

#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <vector>

namespace fo4mx {

struct ZipStats {
    size_t files = 0;
    uint64_t bytes = 0; // uncompressed
};

// Writes every file under `folder` into a zip archive at `zip`, each named `prefix` + its path
// relative to `folder` with forward slashes (for example "Data/Dummy_Plugin_01.esp"). Files are
// deflated, except formats that are already compressed (voice, textures, archives), which are
// stored. Zip64 records are written when the archive needs them (over 65,535 files or 4 GB), so any
// size works. Written to a temporary file first and renamed, so a failed run leaves no broken zip.
ZipStats writeZip(const std::filesystem::path& zip, const std::filesystem::path& folder, const std::string& prefix);
// The same, leaving out files for which `skip(path relative to folder)` is true.
ZipStats writeZip(const std::filesystem::path& zip, const std::filesystem::path& folder, const std::string& prefix,
                  const std::function<bool(const std::filesystem::path&)>& skip);

// Reads a zip back the way an extractor does and checks every entry: the end records (zip64 too), each
// central directory entry against its local header (name, method, sizes), and its data (inflated when
// deflated) against the recorded size and CRC-32. `problems` lists what is wrong, with the entry's name.
struct ZipCheck {
    size_t entries = 0;
    uint64_t bytes = 0; // uncompressed, of the entries checked
    std::vector<std::string> problems;
    bool ok() const { return problems.empty(); }
};
ZipCheck verifyZip(const std::filesystem::path& zip, size_t maxProblems = 50);

} // namespace fo4mx
