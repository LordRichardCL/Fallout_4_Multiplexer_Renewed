#include "util/Platform.hpp"

#include "util/Text.hpp"

#include <cstdlib>
#include <cstring>
#include <fstream>

#ifdef _WIN32
#include <windows.h>
#include <shlobj.h>
#include <knownfolders.h>
#include <tlhelp32.h>
#include <psapi.h>
#include <shellapi.h>
#pragma comment(lib, "version.lib")
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "advapi32.lib")
#endif

namespace fo4mx::platform {

namespace {

std::filesystem::path envPath(const char* name)
{
#ifdef _WIN32
    wchar_t buf[32768];
    std::wstring wname(name, name + std::strlen(name));
    DWORD n = GetEnvironmentVariableW(wname.c_str(), buf, 32768);
    if (n == 0 || n >= 32768)
        return {};
    return std::filesystem::path(std::wstring(buf, n));
#else
    const char* v = std::getenv(name);
    return v ? std::filesystem::path(v) : std::filesystem::path();
#endif
}

} // namespace

std::string environmentText(const char* name)
{
    return pathToUtf8(envPath(name));
}

std::vector<std::string> commandLineArguments(int argc, const char* const* argv)
{
    std::vector<std::string> out;
#ifdef _WIN32
    int count = 0;
    if (wchar_t** wide = CommandLineToArgvW(GetCommandLineW(), &count)) {
        for (int i = 0; i < count; ++i)
            out.push_back(pathToUtf8(std::filesystem::path(wide[i])));
        LocalFree(wide);
        return out;
    }
#endif
    for (int i = 0; i < argc; ++i)
        out.emplace_back(argv[i]);
    return out;
}

std::filesystem::path fallout4DocumentsDir()
{
#ifdef _WIN32
    PWSTR raw = nullptr;
    std::filesystem::path docs;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Documents, 0, nullptr, &raw)))
        docs = raw;
    CoTaskMemFree(raw);
    if (!docs.empty())
        return docs / "My Games" / "Fallout4";
#endif
    auto home = envPath("HOME");
    return home.empty() ? std::filesystem::path() : home / "Documents" / "My Games" / "Fallout4";
}

std::filesystem::path localAppDataDir()
{
    auto p = envPath("LOCALAPPDATA");
    if (!p.empty())
        return p;
    auto home = envPath("HOME");
    return home.empty() ? std::filesystem::path() : home / ".local" / "share";
}

std::filesystem::path fallout4LocalAppDataDir()
{
    auto base = localAppDataDir();
    return base.empty() ? base : base / "Fallout4";
}

std::filesystem::path roamingAppDataDir()
{
    auto p = envPath("APPDATA");
    if (!p.empty())
        return p;
    auto home = envPath("HOME");
    return home.empty() ? std::filesystem::path() : home / ".config";
}

bool isProcessRunning(const std::string& exeName)
{
#ifdef _WIN32
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE)
        return false;
    PROCESSENTRY32W entry{};
    entry.dwSize = sizeof(entry);
    bool found = false;
    const std::wstring wanted(exeName.begin(), exeName.end()); // executable names here are ASCII
    for (BOOL ok = Process32FirstW(snap, &entry); ok && !found; ok = Process32NextW(snap, &entry))
        found = _wcsicmp(entry.szExeFile, wanted.c_str()) == 0;
    CloseHandle(snap);
    return found;
#else
    std::error_code ec;
    for (const auto& e : std::filesystem::directory_iterator("/proc", ec)) {
        std::ifstream in(e.path() / "comm");
        std::string comm;
        if (in && std::getline(in, comm) && iequals(comm, exeName))
            return true;
    }
    return false;
#endif
}

MemoryUse processMemory()
{
    MemoryUse use;
#ifdef _WIN32
    PROCESS_MEMORY_COUNTERS_EX pmc{};
    pmc.cb = sizeof(pmc);
    if (K32GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&pmc), sizeof(pmc))) {
        use.current = pmc.PrivateUsage;
        use.peak = pmc.PeakPagefileUsage;
    }
#else
    std::ifstream in("/proc/self/status");
    std::string line;
    auto kib = [&](const char* key, uint64_t& out) {
        const size_t n = std::strlen(key);
        if (line.compare(0, n, key) == 0)
            out = std::strtoull(line.c_str() + n, nullptr, 10) * 1024;
    };
    while (std::getline(in, line)) {
        kib("VmRSS:", use.current);
        kib("VmHWM:", use.peak);
    }
#endif
    if (use.peak < use.current)
        use.peak = use.current;
    return use;
}

std::filesystem::path applicationDataDir()
{
    auto base = localAppDataDir();
    if (base.empty())
        base = std::filesystem::temp_directory_path();
    return base / "Fallout4MultiplexerRenewed";
}

std::optional<std::filesystem::path> detectGamePath()
{
#ifdef _WIN32
    const wchar_t* keys[] = {L"SOFTWARE\\WOW6432Node\\Bethesda Softworks\\Fallout4",
                             L"SOFTWARE\\Bethesda Softworks\\Fallout4",
                             L"SOFTWARE\\WOW6432Node\\GOG.com\\Games\\1998527297"};
    const wchar_t* values[] = {L"Installed Path", L"Installed Path", L"path"};
    for (int i = 0; i < 3; ++i) {
        wchar_t buf[MAX_PATH * 2];
        DWORD size = sizeof(buf);
        if (RegGetValueW(HKEY_LOCAL_MACHINE, keys[i], values[i], RRF_RT_REG_SZ, nullptr, buf, &size) == ERROR_SUCCESS) {
            std::filesystem::path p(buf);
            std::error_code ec;
            if (std::filesystem::exists(p / "Fallout4.exe", ec))
                return p;
        }
    }
#endif
    return std::nullopt;
}

std::string detectGameVersion(const std::filesystem::path& gamePath)
{
#ifdef _WIN32
    auto exe = (gamePath / "Fallout4.exe").wstring();
    DWORD handle = 0;
    DWORD size = GetFileVersionInfoSizeW(exe.c_str(), &handle);
    if (size > 0) {
        std::string buffer(size, '\0');
        if (GetFileVersionInfoW(exe.c_str(), 0, size, buffer.data())) {
            VS_FIXEDFILEINFO* info = nullptr;
            UINT len = 0;
            if (VerQueryValueW(buffer.data(), L"\\", reinterpret_cast<void**>(&info), &len) && info) {
                return std::to_string(HIWORD(info->dwFileVersionMS)) + "." +
                       std::to_string(LOWORD(info->dwFileVersionMS)) + "." +
                       std::to_string(HIWORD(info->dwFileVersionLS)) + "." +
                       std::to_string(LOWORD(info->dwFileVersionLS));
            }
        }
    }
#endif
    // Fall back to the F4SE runtime DLL, which is named after the game version.
    std::error_code ec;
    if (!gamePath.empty()) {
        for (const auto& entry : std::filesystem::directory_iterator(gamePath, ec)) {
            auto name = toLower(pathToUtf8(entry.path().filename()));
            if (name.rfind("f4se_", 0) == 0 && name.size() > 9 && iendsWith(name, ".dll") &&
                name.find("loader") == std::string::npos && name.find("steam") == std::string::npos) {
                auto ver = name.substr(5, name.size() - 9);
                for (auto& c : ver)
                    if (c == '_')
                        c = '.';
                return ver + " (from F4SE)";
            }
        }
    }
    return "unknown";
}

KeepAwake::KeepAwake()
{
#ifdef _WIN32
    active_ = SetThreadExecutionState(ES_CONTINUOUS | ES_SYSTEM_REQUIRED) != 0;
#endif
}

KeepAwake::~KeepAwake()
{
#ifdef _WIN32
    if (active_)
        SetThreadExecutionState(ES_CONTINUOUS);
#endif
}

} // namespace fo4mx::platform
