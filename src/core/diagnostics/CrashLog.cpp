#include "diagnostics/CrashLog.hpp"

#include "diagnostics/GameFunctions.hpp"
#include "engine/CompilationEngine.hpp"
#include "util/Platform.hpp"
#include "util/Text.hpp"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <map>

namespace fo4mx::diagnostics {

namespace fs = std::filesystem;

namespace {

std::string trim(std::string_view s)
{
    const auto b = s.find_first_not_of(" \t\r");
    if (b == std::string_view::npos)
        return {};
    const auto e = s.find_last_not_of(" \t\r");
    return std::string(s.substr(b, e - b + 1));
}

std::string unquote(std::string s)
{
    if (s.size() >= 2 && s.front() == '"' && s.back() == '"')
        return s.substr(1, s.size() - 2);
    return s;
}

std::string hex8(uint32_t v)
{
    char buf[16];
    std::snprintf(buf, sizeof(buf), "%08X", v);
    return buf;
}

std::string hex6(uint32_t v)
{
    char buf[16];
    std::snprintf(buf, sizeof(buf), "%06X", v);
    return buf;
}

bool isHex(std::string_view s)
{
    return !s.empty() && std::all_of(s.begin(), s.end(), [](char c) { return std::isxdigit(static_cast<unsigned char>(c)); });
}

// "Module.dll+00ABCDEF" in a line, or "".
std::string moduleOffset(std::string_view l)
{
    for (size_t plus = l.find('+'); plus != std::string_view::npos; plus = l.find('+', plus + 1)) {
        size_t b = plus;
        while (b > 0 && !std::isspace(static_cast<unsigned char>(l[b - 1])))
            --b;
        size_t e = plus + 1;
        while (e < l.size() && std::isxdigit(static_cast<unsigned char>(l[e])))
            ++e;
        const std::string mod = toLower(std::string(l.substr(b, plus - b)));
        if (e > plus + 1 && (iendsWith(mod, ".exe") || iendsWith(mod, ".dll")))
            return std::string(l.substr(b, e - b));
    }
    return {};
}

// Precombined meshes named in a line: "0000E4CD_135B94FB_OC" (a node, or a file under Meshes\Precombined, which
// may have the cell's plugin as its folder).
void findPrecombines(std::string_view l, std::vector<CrashPrecombine>& out)
{
    const std::string low = toLower(std::string(l));
    for (size_t at = low.find("_oc"); at != std::string::npos; at = low.find("_oc", at + 3)) {
        if (at < 17 || low[at - 9] != '_')
            continue;
        const std::string_view cell = std::string_view(l).substr(at - 17, 8), hash = std::string_view(l).substr(at - 8, 8);
        if (!isHex(cell) || !isHex(hash))
            continue;
        if (at >= 18 && std::isalnum(static_cast<unsigned char>(l[at - 18])))
            continue; // part of a longer name
        if (at + 3 < l.size() && std::isalnum(static_cast<unsigned char>(l[at + 3])) &&
            low.compare(at + 3, 4, ".nif") != 0)
            continue;
        CrashPrecombine p;
        p.name = std::string(l.substr(at - 17, 20));
        p.cellObjectId = static_cast<uint32_t>(std::stoul(std::string(cell), nullptr, 16)) & 0xFFFFFF;
        p.meshHash = static_cast<uint32_t>(std::stoul(std::string(hash), nullptr, 16));
        // "...\precombined\Plugin.esp\0000E4CD_..."
        if (at >= 18 && (l[at - 18] == '\\' || l[at - 18] == '/')) {
            const size_t dir = low.rfind("precombined", at - 18);
            if (dir != std::string::npos && dir + 12 < at - 18)
                p.plugin = std::string(l.substr(dir + 12, at - 18 - (dir + 12)));
        }
        const bool seen = std::any_of(out.begin(), out.end(), [&](const CrashPrecombine& o) {
            return o.cellObjectId == p.cellObjectId && o.meshHash == p.meshHash;
        });
        if (!seen)
            out.push_back(std::move(p));
    }
}

} // namespace

namespace {
// "63" -> "CELL (63)": the form types a crash log names most (Fallout 4's numbering).
std::string formTypeName(const std::string& number)
{
    static const std::map<std::string, const char*> names = {
        {"4", "KYWD"},  {"21", "ACTI"}, {"25", "CONT"}, {"31", "STAT"}, {"36", "MSTT"}, {"39", "TREE"},
        {"40", "FLOR"}, {"41", "FURN"}, {"43", "WEAP"}, {"45", "NPC_"}, {"62", "WRLD"}, {"63", "CELL"},
        {"64", "REFR"}, {"65", "ACHR"}, {"67", "PGRE"}, {"72", "NAVM"}, {"81", "QUST"}};
    const auto it = names.find(number);
    return it == names.end() ? number : std::string(it->second) + " (" + number + ")";
}
} // namespace

CrashReport translateCrashLog(std::string_view text, const std::vector<FormMapping>& formMap,
                              const std::set<std::string>& outputsIn, const std::set<std::string>& redirectedIn,
                              const std::vector<std::string>& medium)
{
    CrashReport r;
    std::set<std::string> outputs, redirected;
    for (const auto& o : outputsIn)
        outputs.insert(toLower(o));
    for (const auto& m : formMap)
        outputs.insert(toLower(m.outputPlugin));
    for (const auto& o : redirectedIn)
        redirected.insert(toLower(o));
    std::map<std::pair<std::string, uint32_t>, const FormMapping*> byOutput;
    for (const auto& m : formMap)
        byOutput[{toLower(m.outputPlugin), m.objectId}] = &m;

    std::vector<std::string> lines;
    for (const auto& l : split(std::string(text), '\n', false))
        lines.push_back(l);

    // The load order the game had: "[0A] Name.esp" and "[FE:001] Name.esl".
    std::map<uint32_t, std::string> full;
    std::map<uint32_t, std::string> light;
    bool inPlugins = false, inStack = false;
    for (size_t li = 0; li < lines.size(); ++li) {
        const std::string& raw = lines[li];
        const std::string l = trim(raw);
        if (l.rfind("Fallout 4 v", 0) == 0 && r.game.empty())
            r.game = l;
        // The logger's header: "Buffout 4 v1.28.6 ...", "Addictol Crash Logger v1.9.0 Dec 13 2026 ..."
        if (r.logger.empty() && li < 10 &&
            (l.rfind("Buffout 4", 0) == 0 || l.find("Crash Logger") != std::string::npos)) {
            const size_t v = l.find(" v");
            const size_t e = v == std::string::npos ? std::string::npos : l.find(' ', v + 2);
            r.logger = l.substr(0, e);
        }
        if (l.rfind("Unhandled exception", 0) == 0 && r.exception.empty()) {
            r.exception = l;
            if (const size_t at = l.find(" at 0x"); at != std::string::npos)
                r.crashModule = moduleOffset(std::string_view(l).substr(at + 4));
        }
        if (l.find("CombinedCellGeometry") != std::string::npos || l.find("BSPackedCombined") != std::string::npos ||
            l.find("BSCombinedTriShape") != std::string::npos)
            r.inPrecombineLoad = true;
        findPrecombines(l, r.precombines);
        // "PROBABLE CALL STACK:" (Buffout 4), "CALL STACK ([P]robable / [S]tack scan):" (Addictol)
        if (!l.empty() && l.back() == ':' && l.find("CALL STACK") != std::string::npos) {
            inStack = true;
            continue;
        }
        if (inStack) {
            if (l.empty() || l.front() != '[') {
                inStack = false; // the section ends at a blank line or the next heading
            } else if (r.stack.size() < 12) {
                if (std::string frame = moduleOffset(l); !frame.empty()) {
                    // Addictol names the function after a "|": "| BSFoo::Bar(int)_2844AB4\tadd rdi, 0x18"
                    if (const size_t bar = l.find('|'); bar != std::string::npos) {
                        std::string fn = trim(std::string_view(l).substr(bar + 1));
                        fn = fn.substr(0, fn.find('\t'));
                        if (const size_t u = fn.rfind('_'); u != std::string::npos && isHex(fn.substr(u + 1)) &&
                                                             fn.size() - u - 1 >= 5)
                            fn.resize(u);
                        if (fn.size() > 120)
                            fn = fn.substr(0, 117) + "...";
                        if (!fn.empty())
                            frame += "  " + fn;
                    }
                    r.stack.push_back(std::move(frame));
                }
            }
        }
        // "PHYSICAL MEMORY: 30.81 GB/31.17 GB"
        if (l.rfind("PHYSICAL MEMORY:", 0) == 0) {
            double used = 0, total = 0;
            if (std::sscanf(l.c_str() + 16, " %lf GB/%lf GB", &used, &total) == 2 && total > 0) {
                r.memoryUsedGb = used;
                r.memoryTotalGb = total;
            }
        }
        if (l.find("(BGSLoadFormBuffer*)") != std::string::npos || l.find("(BGSLoadGameBuffer*)") != std::string::npos)
            r.loadingSave = true;
        // A save's name in a char* slot: "Exitsave0_C1AAEA28_..._2", "Quicksave0_...", "Autosave2_...", "Save12_..."
        if (r.saveName.empty())
            if (const size_t q = l.find("(char*) \""); q != std::string::npos) {
                const size_t b = q + 9, e = l.find('"', b);
                const std::string v = e == std::string::npos ? std::string() : l.substr(b, e - b);
                const std::string lv = toLower(v);
                for (const char* prefix : {"exitsave", "quicksave", "autosave", "save"})
                    if (lv.rfind(prefix, 0) == 0 && lv.size() > 12 && lv.find('_') != std::string::npos &&
                        lv.find(' ') == std::string::npos) {
                        r.saveName = v;
                        break;
                    }
            }
        if (l == "PLUGINS:") {
            inPlugins = true;
            r.recognised = true;
            continue;
        }
        if (!inPlugins)
            continue;
        if (l.empty() || l.back() == ':') {
            if (!l.empty())
                inPlugins = false;
            continue;
        }
        if (l.front() != '[')
            continue;
        const auto close = l.find(']');
        if (close == std::string::npos)
            continue;
        const std::string idx = l.substr(1, close - 1);
        const std::string name = trim(std::string_view(l).substr(close + 1));
        try {
            if (idx.rfind("FE:", 0) == 0)
                light[static_cast<uint32_t>(std::stoul(idx.substr(3), nullptr, 16))] = name;
            else
                full[static_cast<uint32_t>(std::stoul(idx, nullptr, 16))] = name;
            ++r.pluginsListed;
            if (outputs.count(toLower(name)))
                r.outputsLoaded.push_back(name);
        } catch (const std::exception&) {
        }
    }
    r.recognised = r.recognised || !r.exception.empty();

    // Places in the game's own program: named, for the version whose functions are known.
    if (gameFunctionsKnown(r.game)) {
        auto nameOf = [](const std::string& frame, bool returnAddress) -> std::string {
            const std::string_view program = "Fallout4.exe+";
            if (frame.size() <= program.size() || !iequals(std::string_view(frame).substr(0, program.size()), program) ||
                frame.size() > program.size() + 8 || !isHex(std::string_view(frame).substr(program.size())))
                return {}; // another module, or named by the log
            return std::string(gameFunctionAt(
                static_cast<uint32_t>(std::stoul(frame.substr(program.size()), nullptr, 16)), returnAddress));
        };
        r.crashFunction = nameOf(r.crashModule, false);
        r.gameNamesAdded = !r.crashFunction.empty();
        for (size_t i = 0; i < r.stack.size(); ++i)
            // The crash's own place is where it stopped; the others are where a call returns to.
            if (const std::string name = nameOf(r.stack[i], r.stack[i] != r.crashModule); !name.empty()) {
                r.stack[i] += "  " + name;
                r.gameNamesAdded = true;
            }
    }

    // Each FormID with what the log says around it (its block: the lines indented under one register or slot).
    std::set<std::string> seen;
    std::string where;
    for (size_t i = 0; i < lines.size(); ++i) {
        const std::string& raw = lines[i];
        const std::string l = trim(raw);
        if (!raw.empty() && raw[0] == '\t' && (raw.size() < 2 || raw[1] != '\t'))
            where = l; // "[RSP+38 ] 0x... (TESObjectREFR*)" or "RAX 0x... (...)"
        // "FormID: 0x..." or, in other Buffout 4 versions, "Form ID: 0x..."
        const size_t label = l.rfind("FormID:", 0) == 0 ? 7 : l.rfind("Form ID:", 0) == 0 ? 8 : 0;
        if (!label)
            continue;
        const std::string value = trim(std::string_view(l).substr(label));
        uint32_t id = 0;
        try {
            id = static_cast<uint32_t>(std::stoul(value, nullptr, 16));
        } catch (const std::exception&) {
            continue;
        }
        if (!seen.insert(hex8(id)).second)
            continue;
        CrashFormRef ref;
        ref.formId = hex8(id);
        ref.where = where;
        // The other lines of the same block (same indentation), before and after.
        const size_t indent = raw.find_first_not_of('\t');
        auto sameBlock = [&](size_t j) {
            return j < lines.size() && lines[j].find_first_not_of('\t') == indent && !trim(lines[j]).empty();
        };
        auto take = [&](const std::string& t) {
            if (t.rfind("Name:", 0) == 0)
                ref.name = unquote(trim(std::string_view(t).substr(5)));
            else if (t.rfind("Full Name:", 0) == 0 && ref.name.empty())
                ref.name = unquote(trim(std::string_view(t).substr(10)));
            else if (t.rfind("FormType:", 0) == 0)
                ref.type = trim(std::string_view(t).substr(9));
            else if (t.rfind("Form Type:", 0) == 0)
                ref.type = formTypeName(trim(std::string_view(t).substr(10)));
            else if (t.rfind("Modified by:", 0) == 0)
                ref.modifiedBy = trim(std::string_view(t).substr(12));
            else if (t.rfind("File:", 0) == 0 && ref.modifiedBy.empty())
                ref.modifiedBy = unquote(trim(std::string_view(t).substr(5))); // the last plugin that changed it
        };
        for (size_t j = i; j-- > 0 && sameBlock(j);)
            take(trim(lines[j]));
        for (size_t j = i + 1; sameBlock(j); ++j)
            take(trim(lines[j]));
        // The plugin, from the log's own load order.
        const uint32_t top = id >> 24;
        if (top == 0xFE) {
            const uint32_t slot = (id >> 12) & 0xFFF;
            ref.objectId = id & 0xFFF;
            if (auto it = light.find(slot); it != light.end())
                ref.plugin = it->second;
        } else if (top == 0xFD && !medium.empty() && !full.count(top)) {
            const uint32_t slot = (id >> 16) & 0xFF;
            ref.objectId = id & 0xFFFF;
            if (slot < medium.size())
                ref.plugin = medium[slot];
        } else if (top == 0xFF) {
            ref.plugin = "(created in game)";
            ref.objectId = id & 0xFFFFFF;
        } else {
            ref.objectId = id & 0xFFFFFF;
            if (auto it = full.find(top); it != full.end())
                ref.plugin = it->second;
        }
        const std::string key = toLower(ref.plugin);
        ref.redirected = redirected.count(key) != 0;
        if (outputs.count(key)) {
            ref.inOutput = true;
            if (auto it = byOutput.find({key, ref.objectId}); it != byOutput.end()) {
                ref.source = it->second->sourcePlugin;
                ref.sourceObjectId = it->second->sourceObjectId;
                ref.editorId = it->second->editorId;
                ref.signature = it->second->sig.str();
                ++r.translated;
            } else {
                ++r.untranslated;
            }
        } else {
            const std::string mods = toLower(ref.modifiedBy);
            for (const auto& o : outputs)
                if (mods.find(o) != std::string::npos)
                    ref.changedByOutput = true;
        }
        r.refs.push_back(std::move(ref));
    }
    return r;
}

std::string formatCrashReport(const CrashReport& r)
{
    std::string out;
    if (!r.recognised)
        return "This does not look like a Buffout 4 or Addictol Crash Logger log (no PLUGINS list or exception line).\n";
    if (!r.game.empty())
        out += r.game + (r.logger.empty() ? std::string() : ", logged by " + r.logger) + "\n";
    if (!r.exception.empty())
        out += r.exception + "\n";
    if (!r.crashModule.empty())
        out += "Crashed in: " + r.crashModule + (r.crashFunction.empty() ? "" : "  " + r.crashFunction) + "\n";
    if (!r.stack.empty()) {
        out += "Call stack (innermost first):\n";
        for (size_t i = 0; i < r.stack.size() && i < 8; ++i)
            out += "  " + r.stack[i] + "\n";
    }
    if (r.gameNamesAdded)
        out += std::string(kGameFunctionNote) + "\n";
    out += std::to_string(r.pluginsListed) + " plugins in the log's load order; " +
           std::to_string(r.outputsLoaded.size()) + " Multiplexer output plugin(s) among them" +
           (r.outputsLoaded.empty() ? std::string() : " (" + join(r.outputsLoaded, ", ") + ")") + ".\n";
    if (r.loadingSave || !r.saveName.empty())
        out += (r.loadingSave ? "\nThe crash happened while the game was loading a save" +
                                    (r.saveName.empty() ? std::string() : " (" + r.saveName + ")") + "."
                              : "\nThe log names a save (" + r.saveName +
                                    "): the game may have been loading it, or writing it. If it crashed while loading:") +
               " A save made with another load order (or before a rebuild) can hold objects the plugins no longer "
               "have: try a save made with this build or a new game, and use Diagnostics → Check a Save… on the one that crashed.\n";
    if (r.memoryTotalGb > 0 && r.memoryUsedGb >= r.memoryTotalGb * 0.95) {
        char buf[160];
        std::snprintf(buf, sizeof buf, "%.1f of %.1f GB", r.memoryUsedGb, r.memoryTotalGb);
        out += std::string("\nThe PC's memory was almost full when it crashed (") + buf +
               " in use). When RAM runs out, Windows pages to disk and the game can fail anywhere: close other "
               "programs, check the page file is on and large (or system managed), and see how much the game uses "
               "with the Load Monitor.\n";
    }
    if (!r.precombines.empty()) {
        const auto& p = r.precombines.front();
        out += std::string("\n") +
               (r.inPrecombineLoad ? "The crash happened while the game was loading a cell's precombined meshes"
                                   : "The log names a cell's precombined meshes") +
               ": " + p.name + " is mesh " + hex8(p.meshHash) + " of the cell with object ID " + hex6(p.cellObjectId) +
               (p.plugin.empty() ? " (Fallout4.esm's cell " + hex8(p.cellObjectId) +
                                       ", unless a mod's own cell has the same object ID)"
                                 : " in " + p.plugin) +
               ".";
        for (size_t i = 1; i < r.precombines.size() && i < 6; ++i)
            out += (i == 1 ? " Also named: " : ", ") + r.precombines[i].name;
        out += "\nThis usually means the cell's record and its precombined mesh files come from different mods: two "
               "previs/precombine mods for the same cell, a mod's meshes overwritten by another's, or a plugin loading "
               "after the previs mod that changes the cell without new meshes. A damaged mesh file is the other cause. "
               "What to do: scan the load order and read this crash log again from Diagnostics, which names the plugin "
               "that wins the cell and the mod the mesh comes from (Check Cells adds the cell's known problems). In "
               "xEdit, look the cell up by its FormID and compare the plugins that change it with the mod that provides "
               "Meshes\\Precombined\\" +
               (p.plugin.empty() ? std::string() : p.plugin + "\\") + p.name + ".nif.\n";
    }
    if (r.refs.empty()) {
        if (!r.precombines.empty())
            return out;
        out += "\nThe log names no FormIDs: the crash is not tied to a record it could name. Its call stack (which "
               "module crashed) is the place to look.\n";
        return out;
    }
    out += "\nRecords the crash log names (first mention first):\n";
    for (const auto& ref : r.refs) {
        out += "\n  " + ref.formId + "  " + (ref.plugin.empty() ? std::string("(plugin not in the log's list)") : ref.plugin) +
               " " + hex6(ref.objectId);
        if (!ref.type.empty())
            out += "  " + ref.type;
        if (!ref.name.empty())
            out += "  \"" + ref.name + "\"";
        out += "\n";
        if (!ref.where.empty())
            out += "      in: " + ref.where + "\n";
        if (ref.inOutput && !ref.source.empty())
            out += "      compiled from " + ref.source + " " + hex6(ref.sourceObjectId) +
                   (ref.editorId.empty() ? std::string() : " (" + ref.editorId + ")") +
                   (ref.signature.empty() ? std::string() : " [" + ref.signature + "]") +
                   ": look at that mod first\n";
        else if (ref.inOutput)
            out += "      in an output plugin, but not in this build's FormID map: the log may come from another "
                   "build, or the record is an override (its FormID is not new)\n";
        if (ref.changedByOutput)
            out += "      changed by the compiled outputs (" + ref.modifiedBy +
                   "): Compilation page → Generated Records shows which mods the compiled version comes from" +
                   (ref.type.rfind("CELL", 0) == 0
                        ? std::string("; for a cell, Diagnostics → Check Cells shows its precombines and previs")
                        : std::string()) +
                   "\n";
        if (ref.redirected)
            out += "      " + ref.plugin + " is a redirected copy (Master Redirection): its records are the original "
                   "plugin's, with masters pointing at the outputs\n";
    }
    out += "\n" + std::to_string(r.translated) + " FormID(s) translated to their original mod" +
           (r.untranslated ? ", " + std::to_string(r.untranslated) + " in an output but not in this build's map" : "") +
           ".\n";
    return out;
}

fs::path newestCrashLog(const fs::path& folderIn)
{
    const fs::path folder = folderIn.empty() ? platform::fallout4DocumentsDir() / "F4SE" : folderIn;
    fs::path best;
    fs::file_time_type bestTime{};
    std::error_code ec;
    for (const auto& e : fs::directory_iterator(folder, ec)) {
        const std::string name = pathToUtf8(e.path().filename());
        if (!istartsWith(name, "crash-") || !iendsWith(name, ".log"))
            continue;
        const auto t = e.last_write_time(ec);
        if (best.empty() || t > bestTime) {
            best = e.path();
            bestTime = t;
        }
    }
    return best;
}

} // namespace fo4mx::diagnostics
