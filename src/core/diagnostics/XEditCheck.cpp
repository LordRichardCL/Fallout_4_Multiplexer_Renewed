#include "diagnostics/XEditCheck.hpp"

#include "engine/CompilationEngine.hpp"
#include "util/Text.hpp"
#include "vfs/GameInstall.hpp"

#include <algorithm>
#include <fstream>
#include <regex>
#include <set>
#include <sstream>
#include <unordered_map>

namespace fo4mx::diagnostics {

namespace fs = std::filesystem;

bool isXEditName(const fs::path& exe)
{
    const auto name = toLower(pathToUtf8(exe.filename()));
    return name == "fo4edit.exe" || name == "fo4edit64.exe" || name == "xedit.exe" || name == "xedit64.exe";
}

namespace {

// A value as Mod Organizer 2 (QSettings) writes it: quoted, or @ByteArray(...).
std::string mo2Value(std::string v)
{
    v = trim(v);
    if (v.rfind("@ByteArray(", 0) == 0 && v.size() > 12 && v.back() == ')')
        v = v.substr(11, v.size() - 12);
    if (v.size() >= 2 && v.front() == '"' && v.back() == '"')
        v = v.substr(1, v.size() - 2);
    return v;
}

std::string readText(const fs::path& p)
{
    std::ifstream in(p, std::ios::binary);
    return in ? std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>()) : std::string{};
}

fs::path mo2Instance(const ResolvedInstall* install)
{
    if (!install || install->config.kind != InstallKind::ModOrganizer2)
        return {};
    fs::path instance = install->config.mo2Path;
    std::error_code ec;
    if (fs::is_regular_file(instance, ec))
        instance = instance.parent_path();
    return instance;
}

} // namespace

std::vector<std::pair<std::string, fs::path>> mo2Executables(std::string_view iniText)
{
    std::map<std::string, std::pair<std::string, std::string>> byNumber; // number -> (title, binary)
    bool inSection = false;
    std::istringstream in{std::string(iniText)};
    for (std::string line; std::getline(in, line);) {
        if (!line.empty() && line.back() == '\r')
            line.pop_back();
        const auto t = trim(line);
        if (t.empty() || t[0] == ';')
            continue;
        if (t[0] == '[') {
            inSection = iequals(t, "[customExecutables]");
            continue;
        }
        if (!inSection)
            continue;
        const auto eq = t.find('=');
        const auto slash = t.find_first_of("\\/");
        if (eq == std::string::npos || slash == std::string::npos || slash > eq)
            continue;
        const auto number = t.substr(0, slash);
        const auto key = toLower(trim(t.substr(slash + 1, eq - slash - 1)));
        const auto value = mo2Value(t.substr(eq + 1));
        if (key == "title")
            byNumber[number].first = value;
        else if (key == "binary")
            byNumber[number].second = value;
    }
    std::vector<std::pair<std::string, fs::path>> out;
    for (const auto& [n, tb] : byNumber)
        if (!tb.second.empty())
            out.push_back({tb.first, utf8ToPath(tb.second)});
    return out;
}

std::vector<XEditProgram> findXEdit(const ResolvedInstall* install, const fs::path& configured)
{
    std::vector<XEditProgram> out;
    std::set<std::string> seen;
    std::error_code ec;
    auto add = [&](const fs::path& exe, const std::string& title, const std::string& from) {
        if (exe.empty() || !fs::is_regular_file(exe, ec))
            return;
        const auto key = toLower(pathToUtf8(fs::weakly_canonical(exe, ec)));
        if (!seen.insert(key).second) {
            if (!title.empty()) // found again in MO2's list: keep its title
                for (auto& p : out)
                    if (toLower(pathToUtf8(fs::weakly_canonical(p.exe, ec))) == key && p.mo2Title.empty())
                        p.mo2Title = title;
            return;
        }
        out.push_back({exe, title, from});
    };
    auto scanFolder = [&](const fs::path& dir, const std::string& from, int depth) {
        if (dir.empty() || !fs::is_directory(dir, ec))
            return;
        std::vector<std::pair<fs::path, int>> stack{{dir, 0}};
        while (!stack.empty()) {
            auto [d, level] = stack.back();
            stack.pop_back();
            for (fs::directory_iterator it(d, fs::directory_options::skip_permission_denied, ec), end; !ec && it != end;
                 it.increment(ec)) {
                if (it->is_regular_file(ec) && isXEditName(it->path()))
                    add(it->path(), {}, from);
                else if (level < depth && it->is_directory(ec)) {
                    const auto name = toLower(pathToUtf8(it->path().filename()));
                    // Only folders an xEdit is likely in: not the Data folder, mods or downloads.
                    if (name.find("edit") != std::string::npos || name == "tools" || name == "utilities")
                        stack.push_back({it->path(), level + 1});
                }
            }
            ec.clear();
        }
    };

    add(configured, {}, "Settings");
    const auto instance = mo2Instance(install);
    if (!instance.empty())
        if (const auto ini = findChildCaseInsensitive(instance, "ModOrganizer.ini"); !ini.empty())
            for (const auto& [title, exe] : mo2Executables(readText(ini)))
                if (isXEditName(exe))
                    add(exe, title, "Mod Organizer 2");
    if (install && !install->gamePath.empty()) {
        scanFolder(install->gamePath, "game folder", 2);
        scanFolder(install->gamePath.parent_path(), "beside the game folder", 1);
    }
    if (!instance.empty()) {
        scanFolder(instance, "Mod Organizer 2 folder", 2);
        scanFolder(instance.parent_path(), "beside Mod Organizer 2", 1);
    }
    return out;
}

XEditLaunch xEditLaunch(const XEditProgram& program, const ResolvedInstall* install)
{
    XEditLaunch l;
    l.workingDir = program.exe.parent_path();
    const auto stem = toLower(pathToUtf8(program.exe.stem()));
    std::vector<std::string> gameArg;
    if (stem == "xedit" || stem == "xedit64")
        gameArg.push_back("-fo4"); // the generic name: say which game
    const auto instance = mo2Instance(install);
    if (!instance.empty()) {
        // Through MO2, so xEdit sees the mods (the output mod among them). A portable instance has
        // ModOrganizer.exe in it; its executables are named by title.
        const auto mo2 = findChildCaseInsensitive(instance, "ModOrganizer.exe");
        if (!mo2.empty() && !program.mo2Title.empty()) {
            l.program = mo2;
            l.args = {"moshortcut://:" + program.mo2Title};
            l.workingDir = instance;
            l.note = "Started through Mod Organizer 2 (its executable \"" + program.mo2Title +
                     "\"), so xEdit sees your mods.";
            return l;
        }
        l.note = program.mo2Title.empty()
                     ? "Add " + pathToUtf8(program.exe.filename()) +
                           " to Mod Organizer 2's executables (the gears button) and start it from there: started "
                           "on its own it does not see MO2's mods."
                     : "Start \"" + program.mo2Title +
                           "\" from Mod Organizer 2: started on its own it does not see MO2's mods.";
        return l;
    }
    l.program = program.exe;
    l.args = gameArg;
    return l;
}

fs::path newestXEditLog(const std::vector<XEditProgram>& programs)
{
    fs::path best;
    fs::file_time_type bestTime{};
    std::error_code ec;
    for (const auto& p : programs)
        for (const auto& name : {pathToUtf8(p.exe.stem()) + "_log.txt", std::string("FO4Edit_log.txt")}) {
            const auto f = findChildCaseInsensitive(p.exe.parent_path(), name);
            if (f.empty())
                continue;
            const auto t = fs::last_write_time(f, ec);
            if (!ec && (best.empty() || t > bestTime)) {
                best = f;
                bestTime = t;
            }
        }
    return best;
}

namespace {

// "FO4Edit_log.txt" messages: what a check-for-errors line says, with FormIDs, names and numbers taken out.
std::string kindOf(std::string m)
{
    static const std::regex bracket(R"(\[[^\]]*\])"), quoted(R"("[^"]*")"), number(R"(\b[0-9A-Fa-f]{6,8}\b|\b\d+\b)");
    m = std::regex_replace(m, bracket, "[…]");
    m = std::regex_replace(m, quoted, "\"…\"");
    m = std::regex_replace(m, number, "#");
    m = trim(m);
    while (!m.empty() && (m.back() == '.' || m.back() == ' '))
        m.pop_back();
    return m;
}

bool parseHex(std::string_view s, uint32_t& v)
{
    if (s.empty() || s.size() > 8)
        return false;
    v = 0;
    for (char c : s) {
        v <<= 4;
        if (c >= '0' && c <= '9')
            v |= uint32_t(c - '0');
        else if (c >= 'A' && c <= 'F')
            v |= uint32_t(c - 'A' + 10);
        else if (c >= 'a' && c <= 'f')
            v |= uint32_t(c - 'a' + 10);
        else
            return false;
    }
    return true;
}

} // namespace

XEditCheck readXEditCheck(std::string_view text, const std::vector<FormMapping>& formMap)
{
    XEditCheck c;
    std::set<std::string> outputs;
    std::unordered_map<std::string, const FormMapping*> byOutputId; // "<output lowercase>|<object id>"
    for (const auto& m : formMap) {
        outputs.insert(toLower(m.outputPlugin));
        byOutputId[toLower(m.outputPlugin) + "|" + std::to_string(m.objectId)] = &m;
    }
    static const std::regex header(R"(Checking for Errors in (?:\[([0-9A-Fa-f]{2})(?:[: ]([0-9A-Fa-f]{3}))?\] )?(.+?)\s*$)");
    static const std::regex done(R"(Errors found:\s*(\d+))");
    static const std::regex recordId(R"(\[([A-Z0-9_]{4}):([0-9A-Fa-f]{8})\])");

    std::string plugin;
    bool inOutput = false;
    int fullIndex = -1, lightIndex = -1;
    std::string record, signature;
    uint32_t formId = 0;
    std::istringstream in{std::string(text)};
    for (std::string line; std::getline(in, line);) {
        if (!line.empty() && line.back() == '\r')
            line.pop_back();
        std::smatch m;
        if (std::regex_search(line, m, header)) {
            c.recognised = true;
            plugin = trim(m[3].str());
            c.plugins.push_back(plugin);
            inOutput = outputs.count(toLower(plugin)) != 0;
            uint32_t v = 0;
            fullIndex = lightIndex = -1;
            if (m[1].matched && parseHex(m[1].str(), v)) {
                if (v == 0xFE && m[2].matched && parseHex(m[2].str(), v))
                    lightIndex = int(v);
                else if (v != 0xFE)
                    fullIndex = int(v);
            }
            record.clear();
            continue;
        }
        if (std::regex_search(line, m, done)) {
            c.reportedErrors += std::stoul(m[1].str());
            plugin.clear();
            continue;
        }
        if (plugin.empty())
            continue;
        const auto t = trim(line);
        if (t.empty())
            continue;
        const auto arrow = t.find("->");
        const bool error = arrow != std::string::npos || t.find("<Error") != std::string::npos ||
                           t.find("Error:") != std::string::npos;
        if (!error) {
            if (std::regex_search(t, m, recordId)) {
                record = t;
                signature = m[1].str();
                parseHex(m[2].str(), formId);
            }
            continue;
        }
        XEditError e;
        e.plugin = plugin;
        e.record = record;
        e.signature = signature;
        e.formId = formId;
        e.inOutput = inOutput;
        std::string path = arrow == std::string::npos ? std::string{} : trim(t.substr(0, arrow));
        e.message = arrow == std::string::npos ? t : trim(t.substr(arrow + 2));
        // "WEAP \ KWDA - Keywords \ #0": the element path without the record type.
        if (const auto first = path.find(" \\ "); first != std::string::npos && first <= 4)
            path = path.substr(first + 3);
        e.field = path;
        e.kind = kindOf(e.message);
        if (inOutput && !record.empty()) {
            // The output's own records carry its load index; overrides carry a master's.
            uint32_t objectId = 0;
            if (fullIndex >= 0) {
                e.ownRecord = (formId >> 24) == uint32_t(fullIndex);
                objectId = formId & 0xFFFFFF;
            } else if (lightIndex >= 0) {
                e.ownRecord = (formId >> 12) == (0xFE000u | uint32_t(lightIndex));
                objectId = formId & 0xFFF;
            } else {
                e.ownRecord = true; // no index in the header: try the map
                objectId = formId & 0xFFFFFF;
            }
            if (e.ownRecord) {
                if (auto it = byOutputId.find(toLower(plugin) + "|" + std::to_string(objectId)); it != byOutputId.end()) {
                    e.source = it->second->sourcePlugin;
                    e.sourceObjectId = it->second->sourceObjectId;
                    e.editorId = it->second->editorId;
                    c.translated++;
                }
            }
        }
        c.byKind[e.kind]++;
        c.byPlugin[plugin]++;
        if (!e.source.empty())
            c.bySource[e.source]++;
        c.inOutputs += e.inOutput;
        c.errors.push_back(std::move(e));
    }
    return c;
}

namespace {

std::vector<std::pair<std::string, size_t>> ranked(const std::map<std::string, size_t>& m)
{
    std::vector<std::pair<std::string, size_t>> v(m.begin(), m.end());
    std::stable_sort(v.begin(), v.end(), [](const auto& a, const auto& b) { return a.second > b.second; });
    return v;
}

std::string hex8(uint32_t v)
{
    char b[16];
    std::snprintf(b, sizeof b, "%08X", v);
    return b;
}

} // namespace

std::string formatXEditCheck(const XEditCheck& c, size_t examples)
{
    if (!c.recognised)
        return "No \"Check for Errors\" results found. In xEdit, select the plugins, right-click, choose Check for "
               "Errors, wait for \"All Done\", then close xEdit (it saves FO4Edit_log.txt beside itself), or copy "
               "the Messages tab into a text file.\n";
    std::string s;
    s += "Checked " + std::to_string(c.plugins.size()) + (c.plugins.size() == 1 ? " plugin" : " plugins") + ": ";
    for (size_t i = 0; i < c.plugins.size() && i < 8; ++i)
        s += (i ? ", " : "") + c.plugins[i];
    if (c.plugins.size() > 8)
        s += ", …";
    s += ".\n";
    if (c.errors.empty()) {
        s += "No errors found";
        if (c.reportedErrors)
            s += " in the lines read (xEdit counted " + std::to_string(c.reportedErrors) + ")";
        return s + ".\n";
    }
    s += std::to_string(c.errors.size()) + (c.errors.size() == 1 ? " error" : " errors");
    if (c.inOutputs)
        s += ", " + std::to_string(c.inOutputs) + " in the build's output plugins (" + std::to_string(c.translated) +
             " traced to the mod they came from)";
    s += ".\n\nBy kind:\n";
    for (const auto& [k, n] : ranked(c.byKind))
        s += "  " + std::to_string(n) + "  " + k + "\n";
    s += "\nBy plugin:\n";
    for (const auto& [k, n] : ranked(c.byPlugin))
        s += "  " + std::to_string(n) + "  " + k + "\n";
    if (!c.bySource.empty()) {
        s += "\nOutput errors by the mod the record came from (check that mod's own plugin in xEdit: an error "
             "it has too is the mod's, not the build's):\n";
        for (const auto& [k, n] : ranked(c.bySource))
            s += "  " + std::to_string(n) + "  " + k + "\n";
    }
    s += "\nErrors:\n";
    for (size_t i = 0; i < c.errors.size() && i < examples; ++i) {
        const auto& e = c.errors[i];
        s += "- " + e.plugin + ": " + (e.record.empty() ? std::string("(no record)") : e.record) + "\n";
        if (!e.field.empty())
            s += "    " + e.field + "\n";
        s += "    " + e.message + "\n";
        if (!e.source.empty())
            s += "    From " + e.source + " [" + e.signature + ":" + hex8(e.sourceObjectId).substr(2) + "]" +
                 (e.editorId.empty() ? "" : " " + e.editorId) + "\n";
        else if (e.inOutput && !e.ownRecord)
            s += "    An override the output makes of another plugin's record.\n";
    }
    if (c.errors.size() > examples)
        s += "… and " + std::to_string(c.errors.size() - examples) + " more.\n";
    return s;
}

} // namespace fo4mx::diagnostics
