#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace fo4mx::diagnostics {

// Fallout 4 keeps loaded references in a fixed pool of reference handles: 2,097,152 (2^21). Every placed
// reference of a plain ESP takes one at start-up; an ESM-flagged plugin's temporary references take one
// when their cell loads; spawned actors, projectiles and dropped items take one while they exist. With the
// pool full, references stop loading (seen on a large load order as references missing in game and a new
// game that never finished loading).
inline constexpr uint64_t kVanillaReferenceHandles = 2097152;

// "Pointer Handle Limit Fix" (Nexus Mods, Fallout 4 mod 108851): an F4SE plugin that raises the pool to
// 4,194,304 at start-up, on Fallout 4 1.10.163, 1.10.984, 1.11.221, 1.11.240 and VR. It writes
// FalloutHandleCapRaise.log in Documents\My Games\Fallout4\F4SE: whether the increase was applied, then the
// handles in use every five minutes.
inline constexpr uint64_t kRaisedReferenceHandles = 4194304;
inline constexpr const char* kHandleCapRaiseDll = "FalloutHandleCapRaise.dll";
inline constexpr const char* kHandleCapRaiseLog = "FalloutHandleCapRaise.log";

struct HandleCapRaise {
    bool installed = false;
    std::filesystem::path dll;
};

// Looks for the plugin in <game>\Data\F4SE\Plugins.
HandleCapRaise detectHandleCapRaise(const std::filesystem::path& gamePath);

struct HandleUsage {
    std::string when;          // the log line's own prefix (its time), as written
    uint64_t inUse = 0;
    uint64_t capacity = 0;
    uint64_t free = 0;
    uint64_t aboveVanilla = 0; // handles in use past the original 2,097,152
};

struct HandleLog {
    std::string version;       // "1.0.2"
    bool raised = false;       // "SUCCESS: reference-handle pool raised ..."
    uint64_t pool = 0;        // the pool it reported (4,194,304 when raised)
    std::vector<std::string> aborts; // "ABORT ..." / "FATAL ..." lines: the increase was not applied
    bool addictolBlocks = false;     // Addictol's older CreateHandle hook prevents the increase
    std::vector<HandleUsage> samples;
    uint64_t peak = 0;         // most handles in use in any sample
    uint64_t peakAboveVanilla = 0;
};

HandleLog parseHandleLog(std::string_view text);
// The log file read and parsed (empty when it cannot be read).
HandleLog readHandleLog(const std::filesystem::path& file);
// Documents\My Games\Fallout4\F4SE\FalloutHandleCapRaise.log
std::filesystem::path defaultHandleLog();
// A plain-text reading: applied or not (and why), the usage over the session and what it means.
std::string formatHandleLog(const HandleLog& log);

} // namespace fo4mx::diagnostics
