#pragma once

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace fo4mx::platform {

// "Documents/My Games/Fallout4" for the current user.
std::filesystem::path fallout4DocumentsDir();
// "%LOCALAPPDATA%/Fallout4" (where the game keeps plugins.txt).
std::filesystem::path fallout4LocalAppDataDir();
// "%LOCALAPPDATA%" or empty.
std::filesystem::path localAppDataDir();
// An environment variable as UTF-8 (std::getenv gives the ANSI code page on Windows); empty when not set.
std::string environmentText(const char* name);
// main()'s arguments as UTF-8. (Windows hands them to main() in the system code page, which loses every letter
// outside it: a game folder or plugin name typed there would not be found.)
std::vector<std::string> commandLineArguments(int argc, const char* const* argv);
// Install path from the registry (Steam / GOG), if any.
std::optional<std::filesystem::path> detectGamePath();
// File version of Fallout4.exe ("1.10.163.0"), or a best guess.
std::string detectGameVersion(const std::filesystem::path& gamePath);
// "%APPDATA%" (roaming), or ~/.config elsewhere; empty when unknown.
std::filesystem::path roamingAppDataDir();
// Whether a process with this executable name (e.g. "Vortex.exe", any letter case) is running.
bool isProcessRunning(const std::string& exeName);
// Per-user application data directory for our own settings and logs.
std::filesystem::path applicationDataDir();

// This process's memory: on Windows its commit charge (private bytes) and the
// highest it has been; elsewhere its resident set and the highest it has been.
// Zero when it can't be read.
struct MemoryUse {
    uint64_t current = 0;
    uint64_t peak = 0;
};
MemoryUse processMemory();

// While one exists, the PC does not go to sleep on its own (the screen may still turn off): a build of a large
// load order runs for half an hour or more, and sleep would pause it. Windows only (SetThreadExecutionState); it
// holds for the thread that made it, so make it on the thread doing the work. Elsewhere it does nothing.
class KeepAwake {
public:
    KeepAwake();
    ~KeepAwake();
    KeepAwake(const KeepAwake&) = delete;
    KeepAwake& operator=(const KeepAwake&) = delete;
    bool active() const { return active_; }

private:
    bool active_ = false;
};

} // namespace fo4mx::platform
