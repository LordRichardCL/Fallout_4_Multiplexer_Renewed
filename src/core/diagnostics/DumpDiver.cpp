#include "diagnostics/DumpDiver.hpp"

#include "util/Json.hpp"
#include "util/Platform.hpp"
#include "util/Text.hpp"

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <ctime>
#include <fstream>
#include <map>

namespace fo4mx::diagnostics {

namespace fs = std::filesystem;

namespace {

std::string_view withoutBom(std::string_view t)
{
    if (t.size() >= 3 && static_cast<unsigned char>(t[0]) == 0xEF && static_cast<unsigned char>(t[1]) == 0xBB &&
        static_cast<unsigned char>(t[2]) == 0xBF)
        t.remove_prefix(3);
    return t;
}

// "VertibirdCombat.dll+0x134e2" or "d3d11.dll!D3D11CreateDeviceAndSwapChain+0x342" -> the module.
std::string moduleOf(std::string_view frame)
{
    const size_t cut = frame.find_first_of("!+");
    return std::string(frame.substr(0, cut));
}

// Windows, Direct3D and graphics driver modules: never the mod that asked for a device.
bool systemModule(const std::string& module)
{
    const std::string m = toLower(module);
    for (const char* p : {"d3d", "dxgi", "ntdll", "kernel", "ucrtbase", "msvcp", "vcruntime", "nvwgf", "nvldumd",
                          "amdxx", "atiu", "igd", "user32", "win32u", "combase", "dxcore"})
        if (m.rfind(p, 0) == 0)
            return true;
    return false;
}

// A thread's stack, innermost first: the device it asked for, and who asked.
bool deviceCreatorOf(const std::vector<std::string>& stack, DumpDiverReport::DeviceCreator& d)
{
    for (size_t i = 0; i < stack.size(); ++i) {
        for (const char* call : {"D3D11CreateDeviceAndSwapChain", "D3D11CreateDevice", "D3D12CreateDevice"}) {
            if (stack[i].find(std::string("!") + call) == std::string::npos)
                continue;
            d.call = call;
            for (size_t j = i + 1; j < stack.size(); ++j) {
                const std::string m = moduleOf(stack[j]);
                if (!systemModule(m) && toLower(m) != "fallout4.exe") {
                    d.module = m;
                    break;
                }
            }
            for (const auto& f : stack)
                if (toLower(moduleOf(f)).rfind("f4se_", 0) == 0)
                    d.fromF4seMessage = true;
            return !d.module.empty();
        }
    }
    return false;
}

uint32_t number(const json::Value& v)
{
    if (v.isNumber())
        return static_cast<uint32_t>(v.asNumber());
    return static_cast<uint32_t>(std::strtoul(v.asString().c_str(), nullptr, 0));
}

} // namespace

DumpDiverReport readDumpDiverJson(std::string_view text)
{
    DumpDiverReport r;
    json::Value d;
    try {
        d = json::Value::parse(withoutBom(text));
    } catch (const std::exception&) {
        return r;
    }
    if (!d.isObject() || d["tool"].asString().find("Dump Diver") == std::string::npos)
        return r;
    r.recognised = true;
    r.tool = d["tool"].asString() + (d["version"].isString() ? " " + d["version"].asString() : std::string());
    r.captured = d["captured"].asString();
    r.reason = d["reason"].asString();
    r.verdictTitle = d["verdict"]["title"].asString();
    r.verdictSummary = d["verdict"]["summary"].asString();
    r.crashThread = number(d["crash"]["thread"]);
    r.crashWhere = d["crash"]["where"].asString();
    std::map<std::string, std::string> modOf;
    if (d["modules"].isArray())
        for (const auto& m : d["modules"].asArray())
            if (!m["mod"].asString().empty())
                modOf[toLower(m["name"].asString())] = m["mod"].asString();
    std::map<uint32_t, size_t> exceptions;
    if (d["recent_exceptions"].isArray())
        for (const auto& e : d["recent_exceptions"].asArray())
            ++exceptions[number(e["thread"])];
    if (d["threads"].isArray())
        for (const auto& t : d["threads"].asArray()) {
            std::vector<std::string> stack;
            if (t["stack"].isArray())
                for (const auto& f : t["stack"].asArray())
                    stack.push_back(f.asString());
            DumpDiverReport::DeviceCreator c;
            if (!deviceCreatorOf(stack, c))
                continue;
            c.thread = number(t["tid"]);
            c.mod = modOf[toLower(c.module)];
            c.exceptions = exceptions[c.thread];
            r.deviceCreators.push_back(std::move(c));
        }
    return r;
}

DumpDiverReport readDumpDiverText(std::string_view text)
{
    DumpDiverReport r;
    const auto lines = split(std::string(withoutBom(text)), '\n', false);
    if (lines.empty() || lines[0].find("Dump Diver") == std::string::npos)
        return r;
    r.recognised = true;
    {
        std::string first = lines[0];
        r.tool = first.substr(0, first.find(" - "));
    }
    std::vector<std::pair<uint32_t, std::vector<std::string>>> threads;
    for (auto line : lines) {
        if (!line.empty() && line.back() == '\r')
            line.pop_back();
        if (line.rfind("Captured ", 0) == 0) {
            r.captured = line.substr(9, 19);
            if (const size_t p = line.find('('); p != std::string::npos)
                r.reason = line.substr(p + 1, line.find(')', p) - p - 1);
        } else if (line.rfind("VERDICT: ", 0) == 0) {
            r.verdictTitle = line.substr(9, line.find("   [") - 9);
        } else if (line.rfind("  exception ", 0) == 0) {
            if (const size_t at = line.find(" at "), on = line.find(" on thread "); at != std::string::npos &&
                                                                                    on != std::string::npos) {
                r.crashWhere = line.substr(at + 4, on - at - 4);
                r.crashThread = static_cast<uint32_t>(std::strtoul(line.c_str() + on + 11, nullptr, 10));
            }
        } else if (line.rfind("  Thread ", 0) == 0) {
            threads.push_back({static_cast<uint32_t>(std::strtoul(line.c_str() + 9, nullptr, 10)), {}});
        } else if (!threads.empty() && line.rfind("      #", 0) == 0) {
            const size_t sp = line.find(' ', 7);
            if (sp != std::string::npos) {
                std::string frame = line.substr(sp + 1);
                if (const size_t note = frame.find("  ["); note != std::string::npos)
                    frame.resize(note);
                threads.back().second.push_back(frame);
            }
        } else if (line.rfind("Recent exceptions", 0) == 0 || line.rfind("All threads", 0) == 0) {
            threads.emplace_back(0, std::vector<std::string>{}); // the sections with stacks are over
        }
    }
    for (const auto& [tid, stack] : threads) {
        DumpDiverReport::DeviceCreator c;
        if (tid && deviceCreatorOf(stack, c)) {
            c.thread = tid;
            r.deviceCreators.push_back(std::move(c));
        }
    }
    return r;
}

DumpDiverReport readDumpDiverFile(const fs::path& file)
{
    std::ifstream in(file, std::ios::binary);
    const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    return toLower(pathToUtf8(file.extension())) == ".json" ? readDumpDiverJson(text) : readDumpDiverText(text);
}

std::string formatDumpDiverReport(const DumpDiverReport& r)
{
    if (!r.recognised)
        return "This does not look like a Dump Diver report.\n";
    std::string o = r.tool + " report" + (r.captured.empty() ? "" : ", captured " + r.captured) +
                    (r.reason.empty() ? "" : " (" + r.reason + ")") + "\n";
    if (!r.verdictTitle.empty())
        o += "Dump Diver's verdict: " + r.verdictTitle + (r.verdictSummary.empty() ? "" : ". " + r.verdictSummary) + "\n";
    if (!r.crashWhere.empty())
        o += "Crash on thread " + std::to_string(r.crashThread) + " in " + r.crashWhere + "\n";
    if (r.deviceCreators.empty()) {
        o += "\nNo mod's DLL was creating a Direct3D device at the time.\n";
        return o;
    }
    o += "\nA mod's DLL was creating a Direct3D device at the time of the capture:\n";
    for (const auto& c : r.deviceCreators) {
        o += "  " + c.module + (c.mod.empty() ? "" : " (" + c.mod + ")") + ": " + c.call + " on thread " +
             std::to_string(c.thread) + (c.thread == r.crashThread ? " (the crashing thread)" : "") +
             (c.fromF4seMessage ? ", from an F4SE message" : "") +
             (c.exceptions ? ", " + std::to_string(c.exceptions) + " exception(s) on it just before" : std::string()) +
             "\n";
    }
    o += "  A plugin creating its own Direct3D device while the game renders can break the game's renderer: the "
         "game then crashes in dxgi or the graphics driver with no mod on the crashing thread's stack, so a crash "
         "reporter names no mod. Test without that mod (or update it); if the crashes stop, that was it.\n";
    return o;
}

fs::path defaultDumpDiverFolder()
{
    return platform::fallout4DocumentsDir() / "F4SE" / "DumpDiver";
}

bool isDumpDiverReport(const fs::path& file)
{
    const std::string name = toLower(pathToUtf8(file.filename()));
    const std::string ext = toLower(pathToUtf8(file.extension()));
    return name.rfind("dumpdiver_", 0) == 0 && (ext == ".json" || ext == ".txt");
}

fs::path dumpDiverReportNear(const fs::path& folder, std::time_t when, std::time_t within)
{
    // The .json (every thread's stack) first; the .txt when there is none (an older Dump Diver).
    auto search = [&](const char* extension) {
        std::error_code ec;
        fs::path best;
        long long bestGap = 0;
        for (fs::directory_iterator it(folder, ec), end; !ec && it != end; it.increment(ec)) {
            const auto& p = it->path();
            if (!isDumpDiverReport(p) || toLower(pathToUtf8(p.extension())) != extension)
                continue;
            std::error_code tec;
            const auto t = fs::last_write_time(p, tec);
            if (tec)
                continue;
            const auto tt =
                std::chrono::system_clock::to_time_t(std::chrono::clock_cast<std::chrono::system_clock>(t));
            // Nearest to `when`; with no `when`, the newest.
            const long long gap = when ? std::llabs(static_cast<long long>(tt - when)) : -static_cast<long long>(tt);
            if (when && gap > within)
                continue;
            if (best.empty() || gap < bestGap) {
                best = p;
                bestGap = gap;
            }
        }
        return best;
    };
    auto best = search(".json");
    return best.empty() ? search(".txt") : best;
}

bool dumpDiverInstalled(const std::filesystem::path& folder)
{
    std::error_code ec;
    return std::filesystem::is_directory(folder.empty() ? defaultDumpDiverFolder() : folder, ec);
}

std::string dumpDiverHint(const std::string& crashModule, bool installed)
{
    if (installed || crashModule.empty())
        return {};
    std::string m = crashModule.substr(0, crashModule.find('+'));
    if (!systemModule(m))
        return {};
    return "The crash is in " + m + " (Windows, Direct3D or the graphics driver), where a crash logger names no "
           "mod: the mod behind it is often on another thread. Dump Diver (optional, Nexus Mods 112592) records "
           "every thread's stack when the game crashes; with it installed, Read Crash Log names a mod's DLL that "
           "was, for example, creating a Direct3D device at the time.\n";
}

} // namespace fo4mx::diagnostics
