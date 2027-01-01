#include "diagnostics/PapyrusLog.hpp"

#include "engine/CompilationEngine.hpp"
#include "engine/Session.hpp"
#include "util/Platform.hpp"
#include "util/Text.hpp"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <map>

namespace fo4mx::diagnostics {

std::pair<std::string, uint32_t> RuntimeLoadOrder::resolve(uint32_t id) const
{
    const uint32_t top = id >> 24;
    if (top == 0xFF)
        return {"(created in game)", id & 0xFFFFFF};
    if (top == 0xFE) {
        const uint32_t slot = (id >> 12) & 0xFFF;
        return {slot < light.size() ? light[slot] : std::string(), id & 0xFFF};
    }
    if (top == 0xFD && !medium.empty()) {
        const uint32_t slot = (id >> 16) & 0xFF;
        return {slot < medium.size() ? medium[slot] : std::string(), id & 0xFFFF};
    }
    return {top < full.size() ? full[top] : std::string(), id & 0xFFFFFF};
}

std::vector<std::string> mediumPluginsIn(std::string_view log)
{
    std::vector<std::string> out;
    constexpr std::string_view kLine = "medium ", kAfter = " (form IDs FD";
    for (size_t pos = 0; pos < log.size();) {
        const size_t end = std::min(log.find('\n', pos), log.size());
        const std::string_view line = log.substr(pos, end - pos);
        pos = end + 1;
        const size_t at = line.find(kLine), after = line.rfind(kAfter);
        if (at == std::string_view::npos || after == std::string_view::npos || at + kLine.size() + 4 > after ||
            line.substr(at + kLine.size() + 2, 2) != ": ")
            continue;
        const std::string index(line.substr(at + kLine.size(), 2));
        if (!std::isxdigit(static_cast<unsigned char>(index[0])) || !std::isxdigit(static_cast<unsigned char>(index[1])))
            continue;
        const size_t i = std::stoul(index, nullptr, 16);
        if (i == 0)
            out.clear(); // a later list replaces an earlier one
        if (out.size() <= i)
            out.resize(i + 1);
        const size_t name = at + kLine.size() + 4;
        out[i] = std::string(line.substr(name, after - name));
    }
    return out;
}

std::vector<std::string> mediumPluginsBeside(const std::filesystem::path& log)
{
    std::ifstream in(log.parent_path() / "MediumMasters.log", std::ios::binary);
    if (!in)
        return {};
    return mediumPluginsIn(std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>()));
}

namespace {

std::string upper(std::string s)
{
    for (auto& ch : s)
        ch = static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
    return s;
}

std::string hex6(uint32_t v)
{
    char buf[16];
    std::snprintf(buf, sizeof(buf), "%06X", v);
    return buf;
}

// "error: Cannot call X() on a None object" without the time stamp; the message part after "error: ".
std::string messageOf(const std::string& line, size_t at)
{
    std::string m = line.substr(at);
    while (!m.empty() && (m.back() == '\r' || m.back() == ' '))
        m.pop_back();
    return m;
}

} // namespace

namespace {

bool scriptChar(char ch)
{
    return std::isalnum(static_cast<unsigned char>(ch)) || ch == '_' || ch == ':';
}

// The script names a line gives: "].Script.Function(" in a stack, class "X" in "Cannot open store", "X.psc".
std::vector<std::pair<std::string, bool>> scriptsIn(const std::string& line) // (name, missing)
{
    std::vector<std::pair<std::string, bool>> out;
    for (size_t p = line.find("]."); p != std::string::npos; p = line.find("].", p + 2)) {
        size_t e = p + 2;
        while (e < line.size() && scriptChar(line[e]))
            ++e;
        if (e < line.size() && line[e] == '.' && e > p + 2)
            out.push_back({line.substr(p + 2, e - p - 2), false});
    }
    const std::string lower = toLower(line);
    if (auto at = lower.find("cannot open store for class \""); at != std::string::npos) {
        const size_t b = at + 29;
        const size_t e = line.find('"', b);
        if (e != std::string::npos && e > b)
            out.push_back({line.substr(b, e - b), true});
    }
    // A stack line names the script twice: "].ns:Script.Func() - "ns\Script.psc"". The file name loses the
    // namespace, so it is read only when the line names no script in a stack.
    const bool stackNamed = !out.empty();
    for (size_t p = stackNamed ? std::string::npos : lower.find(".psc\""); p != std::string::npos;
         p = lower.find(".psc\"", p + 5)) {
        size_t b = p;
        while (b > 0 && line[b - 1] != '"' && line[b - 1] != '\\' && line[b - 1] != '/')
            --b;
        if (p > b)
            out.push_back({line.substr(b, p - b), false});
    }
    return out;
}

} // namespace

ScriptOwner scriptOwnerOf(const Session& session)
{
    return [&session](const std::string& path) -> std::string {
        if (const auto* e = session.assets.find(path))
            return session.assets.modName(e->winner());
        if (const auto* f = session.vfs.find(path))
            return session.vfs.winnerName(*f);
        return {};
    };
}

long long papyrusLineTime(std::string_view line)
{
    // [MM/DD/YYYY - HH:MM:SSAM]
    if (line.size() < 25 || line[0] != '[' || line[3] != '/' || line[6] != '/' || line[11] != ' ' || line[12] != '-')
        return -1;
    auto num = [&](size_t at, size_t n) {
        long long v = 0;
        for (size_t i = at; i < at + n; ++i) {
            if (!std::isdigit(static_cast<unsigned char>(line[i])))
                return -1LL;
            v = v * 10 + (line[i] - '0');
        }
        return v;
    };
    const long long mo = num(1, 2), d = num(4, 2), y = num(7, 4);
    size_t at = 14;
    const size_t colon = line.find(':', at);
    if (mo < 1 || d < 1 || y < 0 || colon == std::string_view::npos || colon > at + 2)
        return -1;
    long long h = num(at, colon - at);
    const long long mi = num(colon + 1, 2), sec = num(colon + 4, 2);
    if (h < 0 || mi < 0 || sec < 0 || colon + 8 > line.size())
        return -1;
    const char ap = static_cast<char>(std::toupper(static_cast<unsigned char>(line[colon + 6])));
    if (ap == 'P' && h < 12)
        h += 12;
    else if (ap == 'A' && h == 12)
        h = 0;
    // Days from a civil date (Howard Hinnant's algorithm).
    const long long yy = y - (mo <= 2);
    const long long era = (yy >= 0 ? yy : yy - 399) / 400;
    const long long yoe = yy - era * 400;
    const long long doy = (153 * (mo + (mo > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    const long long days = era * 146097 + yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return days * 86400 + h * 3600 + mi * 60 + sec;
}

PapyrusReport translatePapyrusLog(std::string_view text, const RuntimeLoadOrder& lo,
                                  const std::vector<FormMapping>& formMap, const std::set<std::string>& redirectedIn,
                                  const ScriptOwner& scriptOwner)
{
    PapyrusReport r;
    std::map<std::string, size_t> scriptIndex;
    std::set<std::string> outputs, redirected;
    std::map<std::pair<std::string, uint32_t>, const FormMapping*> byOutput;
    for (const auto& m : formMap) {
        outputs.insert(toLower(m.outputPlugin));
        byOutput[{toLower(m.outputPlugin), m.objectId & 0xFFFFFF}] = &m;
    }
    for (const auto& s : redirectedIn)
        redirected.insert(toLower(s));
    std::map<std::string, size_t> refIndex;
    std::map<std::string, size_t> messageIndex;
    bool inStack = false; // the "stack:" lines under an error belong to it
    // The error being read: its lines, the native function it names when unbound, and its stack's first script.
    struct Block {
        size_t lines = 0;
        bool stack = false; // its "stack:" line was read
        std::string unbound, script;
        long long when = -1;
    } block;
    struct Unbound {
        std::map<std::string, size_t> functions;
        size_t calls = 0;
        long long first = -1, last = -1;
    };
    std::map<std::string, Unbound> unbound; // by caller script (lower case)
    std::map<std::string, size_t> blockLines; // by script (lower case)
    std::map<std::string, std::string> scriptName; // lower case -> as written
    auto endBlock = [&] {
        if (block.lines == 0)
            return;
        const std::string key = toLower(block.script);
        if (!block.script.empty())
            blockLines[key] += block.lines;
        if (!block.unbound.empty()) {
            auto& u = unbound[key];
            ++u.functions[block.unbound];
            ++u.calls;
            if (block.when >= 0) {
                if (u.first < 0 || block.when < u.first)
                    u.first = block.when;
                u.last = std::max(u.last, block.when);
            }
        }
        block = Block{};
    };
    for (const auto& raw : split(std::string(text), '\n', false)) {
        const std::string line = raw;
        if (line.empty())
            continue;
        ++r.lines;
        const std::string lower = toLower(line);
        bool isError = false;
        if (auto at = lower.find("] error: "); at != std::string::npos) {
            endBlock();
            ++r.errors;
            isError = true;
            inStack = true;
            const std::string msg = messageOf(line, at + 9);
            block.lines = 1;
            block.when = papyrusLineTime(line);
            constexpr std::string_view kUnbound = "Unbound native function \"";
            if (msg.rfind(kUnbound, 0) == 0) {
                const size_t q = msg.find('"', kUnbound.size());
                if (q != std::string::npos)
                    block.unbound = msg.substr(kUnbound.size(), q - kUnbound.size());
            }
            // Count by message without its FormIDs and numbers, so one error on many objects is one row.
            std::string key;
            for (char ch : msg)
                key += std::isdigit(static_cast<unsigned char>(ch)) ? '#' : ch;
            auto [it, fresh] = messageIndex.try_emplace(key, r.topErrors.size());
            if (fresh)
                r.topErrors.push_back({msg, 0});
            ++r.topErrors[it->second].count;
        } else if (lower.find("] warning: ") != std::string::npos) {
            ++r.warnings;
            if (block.lines && !block.stack) {
                // Between an error and its stack (the game writes "error", "warning", then "stack:"): the
                // stack that follows is the error's too.
                ++block.lines;
            } else {
                endBlock();
                inStack = false;
            }
        } else if (lower.find("papyrus log opened") != std::string::npos ||
                   lower.find("virtual machine") != std::string::npos) {
            endBlock();
            r.recognised = true;
            inStack = false;
        } else if (!line.empty() && line[0] == '[') {
            endBlock();
            inStack = false;
        } else if (inStack) {
            ++block.lines; // "stack:" and the call stack's lines
            block.stack |= lower.rfind("stack:", 0) == 0;
        }
        if (isError || r.errors || r.warnings)
            r.recognised = true;
        {
            std::set<std::string> seenHere;
            for (const auto& [name, missing] : scriptsIn(line)) {
                const std::string key = toLower(name);
                if (!seenHere.insert(key).second)
                    continue;
                auto [it, fresh] = scriptIndex.try_emplace(key, r.scripts.size());
                if (fresh) {
                    PapyrusScript sc;
                    sc.name = name;
                    if (scriptOwner) {
                        std::string path = "scripts\\" + key + ".pex";
                        std::replace(path.begin(), path.end(), ':', '\\');
                        sc.mod = scriptOwner(path);
                    }
                    r.scripts.push_back(std::move(sc));
                }
                if (inStack && !isError && block.script.empty() && !missing) {
                    block.script = name;
                    scriptName.emplace(key, name);
                }
                auto& sc = r.scripts[it->second];
                ++sc.mentions;
                if (isError || inStack)
                    ++sc.inErrors;
                sc.missing |= missing;
            }
        }
        // "(0A001234)": 8 hex digits in parentheses.
        for (size_t p = line.find('('); p != std::string::npos; p = line.find('(', p + 1)) {
            if (p + 10 > line.size() || line[p + 9] != ')')
                continue;
            const std::string hex = line.substr(p + 1, 8);
            if (!std::all_of(hex.begin(), hex.end(), [](char ch) { return std::isxdigit(static_cast<unsigned char>(ch)); }))
                continue;
            const auto id = static_cast<uint32_t>(std::stoul(hex, nullptr, 16));
            const std::string key = upper(hex);
            auto [it, fresh] = refIndex.try_emplace(key, r.refs.size());
            if (fresh) {
                PapyrusFormRef ref;
                ref.formId = key;
                // "[Name (" or "<Name (", or "[Type < (" (no name) before it.
                auto trimmed = [](std::string t) {
                    while (!t.empty() && t.back() == ' ')
                        t.pop_back();
                    while (!t.empty() && t.front() == ' ')
                        t.erase(t.begin());
                    return t;
                };
                // A bracket closed before the FormID (the line's "[12/13/2026 - 07:48:53PM]") is not its own.
                auto openBefore = [&](char ch) {
                    const size_t at = line.rfind(ch, p);
                    const char close = ch == '[' ? ']' : '>';
                    if (at == std::string::npos)
                        return at;
                    const size_t closed = line.find(close, at);
                    return closed != std::string::npos && closed < p && line.substr(at, closed - at + 1) != "<nullptr form>"
                               ? std::string::npos
                               : at;
                };
                const size_t lt = openBefore('<');
                const size_t lb = openBefore('[');
                const size_t open = lt == std::string::npos ? lb : lb == std::string::npos ? lt : std::max(lt, lb);
                if (line.compare(open == std::string::npos ? line.size() : open, 14, "<nullptr form>") == 0) {
                    ref.name = "<nullptr form>: the object no longer exists";
                } else if (open != std::string::npos) {
                    ref.name = trimmed(line.substr(open + 1, p - open - 1));
                    if (ref.name.empty() && open == lt && lb != std::string::npos && lb < lt)
                        ref.name = trimmed(line.substr(lb + 1, lt - lb - 1));
                } else if (const size_t to = line.rfind(" to ", p); to != std::string::npos && p - to < 120) {
                    // "... attached to Mosin_BCRQuest (420E26BF)", "Unable to bind script X to Name (ID)"
                    ref.name = trimmed(line.substr(to + 4, p - to - 4));
                    if (const size_t alias = ref.name.rfind(" on quest "); alias != std::string::npos)
                        ref.name = trimmed(ref.name.substr(alias + 10));
                }
                ref.firstLine = line;
                const auto [plugin, object] = lo.resolve(id);
                ref.plugin = plugin;
                ref.objectId = object;
                const std::string pk = toLower(plugin);
                ref.redirected = redirected.count(pk) != 0;
                if (outputs.count(pk)) {
                    ref.inOutput = true;
                    if (auto m = byOutput.find({pk, object}); m != byOutput.end()) {
                        ref.source = m->second->sourcePlugin;
                        ref.sourceObjectId = m->second->sourceObjectId;
                        ref.editorId = m->second->editorId;
                        ref.signature = m->second->sig.str();
                    }
                }
                r.refs.push_back(std::move(ref));
            }
            auto& ref = r.refs[it->second];
            ++ref.mentions;
            if (isError || inStack)
                ++ref.inErrors;
        }
    }
    endBlock();
    for (const auto& ref : r.refs)
        if (ref.inOutput)
            ++(ref.source.empty() ? r.untranslated : r.translated);
    auto modOf = [&](const std::string& key) {
        if (auto it = scriptIndex.find(key); it != scriptIndex.end())
            return r.scripts[it->second].mod;
        return std::string();
    };
    for (const auto& [key, u] : unbound) {
        PapyrusUnboundNatives n;
        n.script = key.empty() ? std::string() : scriptName[key];
        n.mod = modOf(key);
        n.calls = u.calls;
        std::vector<std::pair<std::string, size_t>> fs(u.functions.begin(), u.functions.end());
        std::stable_sort(fs.begin(), fs.end(), [](const auto& a, const auto& b) { return a.second > b.second; });
        for (const auto& f : fs)
            n.functions.push_back(f.first);
        if (u.last > u.first && u.first >= 0)
            n.perSecond = static_cast<double>(u.calls) / static_cast<double>(u.last - u.first);
        r.unbound.push_back(std::move(n));
    }
    std::stable_sort(r.unbound.begin(), r.unbound.end(),
                     [](const PapyrusUnboundNatives& a, const PapyrusUnboundNatives& b) { return a.calls > b.calls; });
    for (const auto& [key, lines] : blockLines)
        if (r.lines && lines * 10 >= r.lines)
            r.noisy.push_back({scriptName[key], modOf(key), lines});
    std::stable_sort(r.noisy.begin(), r.noisy.end(),
                     [](const PapyrusNoisyScript& a, const PapyrusNoisyScript& b) { return a.lines > b.lines; });
    std::stable_sort(r.scripts.begin(), r.scripts.end(), [](const PapyrusScript& a, const PapyrusScript& b) {
        if (a.inErrors != b.inErrors)
            return a.inErrors > b.inErrors;
        return a.mentions > b.mentions;
    });
    std::stable_sort(r.topErrors.begin(), r.topErrors.end(),
                     [](const PapyrusMessage& a, const PapyrusMessage& b) { return a.count > b.count; });
    std::stable_sort(r.refs.begin(), r.refs.end(), [](const PapyrusFormRef& a, const PapyrusFormRef& b) {
        const bool ta = !a.source.empty(), tb = !b.source.empty();
        if (ta != tb)
            return ta;
        if (a.inErrors != b.inErrors)
            return a.inErrors > b.inErrors;
        return a.mentions > b.mentions;
    });
    return r;
}

std::string formatPapyrusReport(const PapyrusReport& r, size_t limit)
{
    if (!r.recognised)
        return "This does not look like a Papyrus log (no Papyrus lines, errors or warnings).\n";
    std::string o = std::to_string(r.lines) + " lines, " + std::to_string(r.errors) + " errors, " +
                    std::to_string(r.warnings) + " warnings; " + std::to_string(r.refs.size()) +
                    " objects named by FormID, " + std::to_string(r.translated) +
                    " of them compiled records translated to their original mod" +
                    (r.untranslated ? " (" + std::to_string(r.untranslated) +
                                          " in an output but not in this build's map: another build?)"
                                    : std::string()) +
                    ".\n";
    auto modText = [](const std::string& mod) { return mod.empty() ? std::string() : " (" + mod + ")"; };
    if (!r.unbound.empty()) {
        o += "\nScripts calling functions no loaded F4SE plugin provides (\"Unbound native function\"):\n"
             "Their mod's F4SE plugin (DLL) is missing, did not load, or is for another game version, so every "
             "such call fails.\n";
        for (const auto& u : r.unbound) {
            std::string fns;
            for (size_t i = 0; i < u.functions.size() && i < 5; ++i)
                fns += (i ? ", " : "") + u.functions[i];
            if (u.functions.size() > 5)
                fns += " and " + std::to_string(u.functions.size() - 5) + " more";
            char rate[64] = "";
            if (u.perSecond >= 0.1)
                std::snprintf(rate, sizeof rate, ", about %.1f a second", u.perSecond);
            o += "  " + (u.script.empty() ? std::string("(no call stack written)") : u.script) + modText(u.mod) + ": " +
                 std::to_string(u.calls) + " failed call(s)" + rate + "; " + fns + "\n";
        }
        o += "  Reinstall the mod's DLL (Data\\F4SE\\Plugins) for your game version, or, when you removed the "
             "DLL on purpose, disable the mod's plugin too: its scripts keep running without it.\n";
    }
    if (!r.noisy.empty()) {
        o += "\nScripts filling the log (their errors and call stacks):\n";
        for (const auto& n : r.noisy)
            o += "  " + n.script + modText(n.mod) + ": " + std::to_string(n.lines) + " lines, " +
                 std::to_string(n.lines * 100 / std::max<size_t>(r.lines, 1)) + "% of the log\n";
    }
    if (!r.topErrors.empty()) {
        o += "\nMost frequent errors:\n";
        for (size_t i = 0; i < r.topErrors.size() && i < 20; ++i)
            o += "  " + std::to_string(r.topErrors[i].count) + "x  " + r.topErrors[i].text + "\n";
    }
    {
        std::vector<const PapyrusScript*> list;
        for (const auto& sc : r.scripts)
            if (sc.inErrors || sc.missing)
                list.push_back(&sc);
        if (!list.empty()) {
            o += "\nScripts in errors, and the mod that provides each:\n";
            for (size_t i = 0; i < list.size() && i < limit; ++i) {
                const auto& sc = *list[i];
                o += "  " + sc.name + "  " +
                     (sc.mod.empty() ? std::string("(no installed mod provides it)") : sc.mod) + "  (" +
                     std::to_string(sc.inErrors) + " in errors)" +
                     (sc.missing ? std::string("  the game could not load it") : std::string()) + "\n";
            }
            if (list.size() > limit)
                o += "  ... and " + std::to_string(list.size() - limit) + " more\n";
        }
    }
    if (!r.refs.empty()) {
        o += "\nObjects (compiled records first, then those in errors):\n";
        for (size_t i = 0; i < r.refs.size() && i < limit; ++i) {
            const auto& ref = r.refs[i];
            o += "\n  " + ref.formId + "  " + (ref.plugin.empty() ? std::string("(not in the current load order)") : ref.plugin) +
                 (ref.plugin.empty() ? "" : " " + hex6(ref.objectId)) + (ref.name.empty() ? "" : "  " + ref.name) +
                 "  (" + std::to_string(ref.mentions) + " mention(s)" +
                 (ref.inErrors ? ", " + std::to_string(ref.inErrors) + " in errors" : std::string()) + ")\n";
            if (!ref.source.empty())
                o += "      compiled from " + ref.source + " " + hex6(ref.sourceObjectId) +
                     (ref.editorId.empty() ? "" : " (" + ref.editorId + ")") +
                     (ref.signature.empty() ? "" : " [" + ref.signature + "]") + ": look at that mod first\n";
            else if (ref.inOutput)
                o += "      in an output plugin, but not in this build's FormID map\n";
            if (ref.redirected)
                o += "      " + ref.plugin + " is a redirected copy (Master Redirection) of the original plugin\n";
        }
        if (r.refs.size() > limit)
            o += "\n  ... and " + std::to_string(r.refs.size() - limit) + " more\n";
    }
    return o;
}

RuntimeLoadOrder runtimeLoadOrder(const Session& session)
{
    RuntimeLoadOrder lo;
    for (auto pi : session.loadOrder) {
        const auto& p = session.plugins[pi];
        (p.isLight() ? lo.light : p.medium ? lo.medium : lo.full).push_back(p.name);
    }
    return lo;
}

bool readBuildMap(const std::filesystem::path& root, std::vector<FormMapping>& map, std::set<std::string>& redirected)
{
    std::error_code ec;
    for (const auto& dir : {root / "Data", root}) {
        if (root.empty() || !std::filesystem::exists(dir / "Multiplexer_FormMap.tsv", ec))
            continue;
        map = CompilationEngine::readFormMap(dir / "Multiplexer_FormMap.tsv");
        std::ifstream r(dir / "Multiplexer_Redirected.tsv");
        for (std::string line; std::getline(r, line);)
            if (!line.empty() && line[0] != '#')
                redirected.insert(line.substr(0, line.find('\t')));
        return true;
    }
    return false;
}

std::string logBuildWarning(const std::filesystem::path& log, const std::filesystem::path& root)
{
    std::error_code ec;
    for (const auto& dir : {root / "Data", root}) {
        const auto map = dir / "Multiplexer_FormMap.tsv";
        if (root.empty() || !std::filesystem::exists(map, ec))
            continue;
        const auto built = std::filesystem::last_write_time(map, ec);
        if (ec)
            return {};
        const auto written = std::filesystem::last_write_time(log, ec);
        if (ec || written >= built)
            return {};
        return "WARNING: this log was written before this build was exported. The output plugins' FormIDs in it "
               "may belong to an earlier build, so translations can name the wrong mods. Read it against the build "
               "you played with, or play again with this one and read the new log.";
    }
    return {};
}

std::string readLogPart(const std::filesystem::path& file, bool fromEnd, uint64_t maxBytes, bool* clipped)
{
    if (clipped)
        *clipped = false;
    std::ifstream in(file, std::ios::binary);
    if (!in)
        return {};
    in.seekg(0, std::ios::end);
    const auto size = static_cast<uint64_t>(in.tellg());
    const uint64_t take = std::min(size, maxBytes);
    const uint64_t start = fromEnd ? size - take : 0;
    in.seekg(static_cast<std::streamoff>(start));
    std::string text(static_cast<size_t>(take), '\0');
    in.read(text.data(), static_cast<std::streamsize>(text.size()));
    text.resize(static_cast<size_t>(in.gcount()));
    if (take == size)
        return text;
    if (clipped)
        *clipped = true;
    // Whole lines only.
    if (fromEnd) {
        if (const auto nl = text.find('\n'); nl != std::string::npos)
            text.erase(0, nl + 1);
    } else if (const auto nl = text.rfind('\n'); nl != std::string::npos) {
        text.resize(nl + 1);
    }
    return text;
}

std::filesystem::path defaultPapyrusLog()
{
    return platform::fallout4DocumentsDir() / "Logs" / "Script" / "Papyrus.0.log";
}

} // namespace fo4mx::diagnostics
