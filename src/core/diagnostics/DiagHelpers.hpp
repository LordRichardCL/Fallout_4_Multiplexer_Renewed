#pragma once

#include <filesystem>
#include <string>
#include <vector>

namespace fo4mx::diagnostics {

// The optional F4SE plugins in one package, "Multiplexer DiagHelpers": the Diagnostic Recorder and the Load
// Monitor (each when asked for), to install as one mod. It is always a zip, written beside the build (never
// into it, and never into the mod manager's own folder of mods, also when a build is exported straight there):
//   <root>\DiagHelpers\Data\F4SE\Plugins\MultiplexerDiagnosticRecorder.dll
//   <root>\DiagHelpers\Data\F4SE\Plugins\MultiplexerLoadMonitor.dll (and its .ini)
//   <root>\DiagHelpers\Multiplexer DiagHelpers.zip   (Data\ at its root)
//   <root>\DiagHelpers\Multiplexer DiagHelpers - Install.txt
// The F4SE archive loader is not one of them: it is part of the build's output.
constexpr const char* kDiagHelpersFolderName = "DiagHelpers";
constexpr const char* kDiagHelpersZipName = "Multiplexer DiagHelpers.zip";
constexpr const char* kDiagHelpersInstructionsName = "Multiplexer DiagHelpers - Install.txt";

struct DiagHelpersPackage {
    bool written = false; // at least one helper is in it
    bool recorder = false, monitor = false;
    std::filesystem::path folder, zip, instructions;
    std::string recorderProblem, monitorProblem; // why one asked for is not in it
};

// An empty DLL path leaves that helper out. Writes the package afresh (a helper no longer asked for goes);
// with neither helper written, removes it.
DiagHelpersPackage writeDiagHelpersPackage(const std::filesystem::path& recorderDll,
                                           const std::filesystem::path& monitorDll,
                                           const std::filesystem::path& monitorIni, const std::filesystem::path& root);
// Removes the package, and the separate "Diagnostic Recorder" and "Load Monitor" packages of earlier versions
// (only the files they wrote; folders only when empty).
void removeDiagHelpersPackage(const std::filesystem::path& root);
void removeOldHelperPackages(const std::filesystem::path& root);

std::string diagHelpersInstructions(bool recorder, bool monitor);

} // namespace fo4mx::diagnostics
