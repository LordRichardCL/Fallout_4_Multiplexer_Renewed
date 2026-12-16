#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace fo4mx::diagnostics {

// Memory and page file before playing (Ready to Test?). A large load order can use well over 16 GB of committed
// memory (one user's game peaked at 20.4 GB), and when RAM and the page file run out the game crashes or hangs
// wherever it is. Read from Windows: RAM, the commit limit (RAM plus the page files as they are now) and what is
// committed, and the page file settings (registry, Memory Management\PagingFiles). Nothing is changed.

// One PagingFiles entry: "C:\pagefile.sys 16384 32768" (fixed, MB), "C:\pagefile.sys 0 0" (system managed on
// that drive), "?:\pagefile.sys" (Windows manages every drive).
struct PageFileSetting {
    std::string path;
    bool systemManaged = false;
    uint64_t initialMb = 0, maximumMb = 0;
};

struct MemoryFacts {
    bool known = false;              // read from the system (Windows)
    uint64_t ramTotal = 0, ramAvailable = 0;
    uint64_t commitLimit = 0, commitUsed = 0; // bytes
    bool pageFilesKnown = false;     // the PagingFiles setting was read
    std::vector<PageFileSetting> pageFiles; // empty when known: no page file
};

// What the load order asks of memory, from the asset scan: the winning textures.
struct TextureLoad {
    uint64_t textureBytes = 0;  // all winning texture files
    size_t largeTextures = 0;   // of them, files of 16 MB or more (4K and up)
};

struct MemoryAssessment {
    enum class State { Pass, Warn } state = State::Pass;
    std::string detail;
};

std::vector<PageFileSetting> parsePagingFiles(const std::vector<std::string>& entries);
MemoryAssessment assessMemory(const MemoryFacts& facts, const TextureLoad& load);
MemoryFacts readMemoryFacts(); // known = false where it cannot be read (not Windows)

// Before a rebuild: the most memory the last build needed (`lastPeak`, the app's commit at its peak) against the
// commit free now (`appNow`: what the app already holds, counted in what is used). Empty when it fits with a
// gigabyte to spare, or when either is unknown; otherwise what to expect and what to do.
std::string assessBuildMemory(uint64_t lastPeak, uint64_t appNow, const MemoryFacts& facts);

} // namespace fo4mx::diagnostics
