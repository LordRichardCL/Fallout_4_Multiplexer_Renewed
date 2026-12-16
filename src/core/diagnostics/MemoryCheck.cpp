#include "diagnostics/MemoryCheck.hpp"

#include "util/Text.hpp"

#include <algorithm>
#include <cstdio>
#include <sstream>

#ifdef _WIN32
#include <windows.h>
#endif

namespace fo4mx::diagnostics {

namespace {

constexpr uint64_t kGb = 1024ull * 1024 * 1024;

std::string gb(uint64_t bytes)
{
    char buf[32];
    std::snprintf(buf, sizeof buf, "%.1f GB", double(bytes) / double(kGb));
    return buf;
}

} // namespace

std::vector<PageFileSetting> parsePagingFiles(const std::vector<std::string>& entries)
{
    std::vector<PageFileSetting> out;
    for (const auto& e : entries) {
        std::istringstream in(e);
        PageFileSetting p;
        if (!(in >> p.path))
            continue;
        uint64_t a = 0, b = 0;
        const bool sizes = static_cast<bool>(in >> a >> b);
        p.systemManaged = !sizes || (a == 0 && b == 0) || p.path.rfind("?:", 0) == 0;
        if (!p.systemManaged) {
            p.initialMb = a;
            p.maximumMb = b;
        }
        out.push_back(std::move(p));
    }
    return out;
}

MemoryAssessment assessMemory(const MemoryFacts& f, const TextureLoad& load)
{
    MemoryAssessment a;
    std::vector<std::string> warn, info;
    const uint64_t pageNow = f.commitLimit > f.ramTotal ? f.commitLimit - f.ramTotal : 0;
    const uint64_t commitFree = f.commitLimit > f.commitUsed ? f.commitLimit - f.commitUsed : 0;
    info.push_back(gb(f.ramTotal) + " RAM (" + gb(f.ramAvailable) + " free now), page file " + gb(pageNow) +
                   " now; " + gb(commitFree) + " of " + gb(f.commitLimit) + " commit free");
    if (f.ramTotal && f.ramTotal < 15 * kGb)
        warn.push_back("less than 16 GB of RAM: a large load order can need more, so the page file has to make up "
                       "the rest (keep it on and large)");
    if (f.pageFilesKnown) {
        if (f.pageFiles.empty())
            warn.push_back("no page file: when RAM runs out the game crashes instead of slowing down. Turn one on "
                           "(System Properties → Advanced → Performance Settings → Advanced → Virtual memory): "
                           "system managed, or a fixed size of 20 GB or more");
        else {
            bool managed = false;
            uint64_t maxMb = 0;
            for (const auto& p : f.pageFiles) {
                managed = managed || p.systemManaged;
                maxMb += p.maximumMb;
            }
            if (managed)
                info.push_back("page file system managed (it grows while you play; a fixed size of 20 GB or more "
                               "avoids the stutter of growing)");
            else if (maxMb < 16384)
                warn.push_back("page file fixed at " + std::to_string(maxMb / 1024) + " GB at most: raise the "
                               "maximum to 20 GB or more, or let Windows manage it");
            else
                info.push_back("page file fixed at up to " + std::to_string(maxMb / 1024) + " GB");
        }
    }
    // Free commit before the game starts: what other programs already hold is not there for the game.
    if (f.commitLimit && commitFree < 16 * kGb)
        warn.push_back("only " + gb(commitFree) + " of commit is free before the game starts (" + gb(f.commitUsed) +
                       " already in use): close other programs (browsers, launchers, overlays) or enlarge the page "
                       "file");
    else if (f.ramTotal && f.ramAvailable < 4 * kGb)
        warn.push_back("only " + gb(f.ramAvailable) + " of RAM is free now: close other programs before you play");
    if (load.textureBytes)
        info.push_back("the load order's textures total " + gb(load.textureBytes) +
                       (load.largeTextures ? ", " + std::to_string(load.largeTextures) + " of them 16 MB or more (4K and up)"
                                           : std::string()));
    if (load.largeTextures >= 2000 && f.ramTotal && f.ramTotal < 24 * kGb)
        warn.push_back(std::to_string(load.largeTextures) + " textures of 4K and up with " + gb(f.ramTotal) +
                       " of RAM: 2K versions of the largest texture packs use a quarter of the memory");
    a.state = warn.empty() ? MemoryAssessment::State::Pass : MemoryAssessment::State::Warn;
    a.detail = join(info, "; ") + ".";
    if (!warn.empty())
        a.detail = join(warn, ". ") + ". (" + a.detail.substr(0, a.detail.size() - 1) + ".)";
    return a;
}

std::string assessBuildMemory(uint64_t lastPeak, uint64_t appNow, const MemoryFacts& f)
{
    if (!f.known || lastPeak == 0 || f.commitLimit == 0)
        return {};
    const uint64_t needed = lastPeak > appNow ? lastPeak - appNow : 0;
    const uint64_t free = f.commitLimit > f.commitUsed ? f.commitLimit - f.commitUsed : 0;
    if (needed + kGb <= free)
        return {};
    std::string text = "The last build needed up to " + gb(lastPeak) + " of memory; " + gb(free) +
                       " is free now (RAM and page file, after what other programs use).";
    const bool systemManaged = std::any_of(f.pageFiles.begin(), f.pageFiles.end(),
                                           [](const PageFileSetting& p) { return p.systemManaged; });
    if (systemManaged || !f.pageFilesKnown)
        text += " Windows will have to enlarge the page file as it goes, which slows the build and can fail when its "
                "drive is short of space. Closing other programs (browsers, launchers, the mod manager) first helps.";
    else if (f.pageFiles.empty())
        text += " There is no page file, so the build can fail when memory runs out. Close other programs first, or "
                "turn on a system-managed page file (System > About > Advanced system settings > Performance).";
    else
        text += " The page file has a fixed size, so the build can fail when memory runs out. Close other programs "
                "first, or make the page file system managed or larger (System > About > Advanced system settings > "
                "Performance).";
    return text;
}

MemoryFacts readMemoryFacts()
{
    MemoryFacts f;
#ifdef _WIN32
    MEMORYSTATUSEX m{};
    m.dwLength = sizeof(m);
    if (!GlobalMemoryStatusEx(&m))
        return f;
    f.known = true;
    f.ramTotal = m.ullTotalPhys;
    f.ramAvailable = m.ullAvailPhys;
    f.commitLimit = m.ullTotalPageFile; // RAM plus the page files as they are now
    f.commitUsed = m.ullTotalPageFile - m.ullAvailPageFile;
    HKEY key = nullptr;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"SYSTEM\\CurrentControlSet\\Control\\Session Manager\\Memory Management", 0,
                      KEY_QUERY_VALUE, &key) == ERROR_SUCCESS) {
        DWORD type = 0, size = 0;
        if (RegQueryValueExW(key, L"PagingFiles", nullptr, &type, nullptr, &size) == ERROR_SUCCESS &&
            type == REG_MULTI_SZ) {
            std::wstring buf(size / sizeof(wchar_t) + 2, L'\0');
            if (RegQueryValueExW(key, L"PagingFiles", nullptr, &type, reinterpret_cast<BYTE*>(buf.data()), &size) ==
                ERROR_SUCCESS) {
                std::vector<std::string> entries;
                for (size_t at = 0; at < buf.size() && buf[at];) {
                    const size_t end = buf.find(L'\0', at);
                    const std::wstring one = buf.substr(at, end - at);
                    std::string narrow;
                    for (wchar_t c : one) // paths and numbers: ASCII
                        narrow += c < 128 ? static_cast<char>(c) : '?';
                    entries.push_back(std::move(narrow));
                    at = end + 1;
                }
                f.pageFiles = parsePagingFiles(entries);
                f.pageFilesKnown = true;
            }
        }
        RegCloseKey(key);
    }
#endif
    return f;
}

} // namespace fo4mx::diagnostics
