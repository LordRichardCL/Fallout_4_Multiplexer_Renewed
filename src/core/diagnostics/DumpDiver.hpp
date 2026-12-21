#pragma once

#include <cstdint>
#include <ctime>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace fo4mx::diagnostics {

// Dump Diver (an F4SE crash and freeze reporter) writes a report beside each dump, in
// Documents\My Games\Fallout4\F4SE\DumpDiver: DumpDiver_Fallout4_<date>_<time>_Crash.json (every thread's stack)
// and a .txt (the threads it found involved). Read here for what its own verdict cannot see: a mod's DLL
// creating a Direct3D device on another thread while the game renders, which can break the renderer so that
// the game crashes in dxgi or the driver with no mod on the crashing thread's stack.
struct DumpDiverReport {
    bool recognised = false;
    std::string tool;                    // "Dump Diver 1.0.2"
    std::string captured, reason;        // "2026-12-20 21:32:18", "crash"
    std::string verdictTitle, verdictSummary;
    uint32_t crashThread = 0;
    std::string crashWhere;              // "ntdll.dll!RtlRaiseException+0x37d"
    struct DeviceCreator {
        uint32_t thread = 0;
        std::string call;                // "D3D11CreateDeviceAndSwapChain"
        std::string module;              // the DLL that called it: "VertibirdCombat.dll"
        std::string mod;                 // the mod Dump Diver names for that DLL, when it does
        bool fromF4seMessage = false;    // called from an F4SE message listener
        size_t exceptions = 0;           // exceptions on that thread just before the capture
    };
    std::vector<DeviceCreator> deviceCreators;
};

DumpDiverReport readDumpDiverJson(std::string_view text);
// The .txt report: only the threads it lists with their stacks ("Threads involved", "Other busy threads").
DumpDiverReport readDumpDiverText(std::string_view text);
// By the file's extension (.json or .txt).
DumpDiverReport readDumpDiverFile(const std::filesystem::path& file);
std::string formatDumpDiverReport(const DumpDiverReport& report);

// Documents\My Games\Fallout4\F4SE\DumpDiver
std::filesystem::path defaultDumpDiverFolder();
// The report of a capture within `within` of `when` (the newest when `when` is 0): its .json, else its .txt.
std::filesystem::path dumpDiverReportNear(const std::filesystem::path& folder, std::time_t when,
                                          std::time_t within = 300);
bool isDumpDiverReport(const std::filesystem::path& file);

// Whether Dump Diver is installed: its report folder exists (it makes it at the game's start).
bool dumpDiverInstalled(const std::filesystem::path& folder = {});
// For a crash whose module is Windows, Direct3D or a graphics driver (`crashModule`, "dxgi.dll+0x38251") when
// Dump Diver is not installed: a note that a crash logger names no mod there, and that Dump Diver (optional)
// records every thread's stack, which can. Empty otherwise.
std::string dumpDiverHint(const std::string& crashModule, bool installed);

} // namespace fo4mx::diagnostics
