#include "diagnostics/StartupCheck.hpp"

#include "assets/AssetIndex.hpp"

#include "engine/AutoMerger.hpp"
#include "engine/CompilationEngine.hpp"
#include "esp/PluginFile.hpp"
#include "util/Platform.hpp"
#include "util/Text.hpp"

#include <algorithm>
#include <optional>
#include <cctype>
#include <cstdio>
#include <fstream>
#include <functional>
#include <iterator>
#include <map>
#include <set>
#include <sstream>
#include <tuple>
#include <unordered_map>
#include <unordered_set>

namespace fo4mx::diagnostics {

namespace {

std::string lower(std::string s)
{
    for (auto& ch : s)
        ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    return s;
}

std::string hex8(uint32_t v)
{
    char buf[16];
    std::snprintf(buf, sizeof(buf), "%08X", v);
    return buf;
}

bool isHex(char c)
{
    return std::isdigit(static_cast<unsigned char>(c)) || (c >= 'A' && c <= 'F');
}

// The FormID in "(0A001234)" ending at `close` (the index of ')').
bool idBefore(const std::string& s, size_t close, uint32_t& id)
{
    if (close < 9 || s[close - 9] != '(')
        return false;
    for (size_t i = close - 8; i < close; ++i)
        if (!isHex(s[i]))
            return false;
    id = static_cast<uint32_t>(std::stoul(s.substr(close - 8, 8), nullptr, 16));
    return true;
}

// A call-stack frame "\t[Name (0A001234)].Script.Function() - ...": the object running the script.
bool frameOwner(const std::string& line, uint32_t& id, std::string& name)
{
    const size_t open = line.find_first_not_of(" \t");
    if (open == std::string::npos || line[open] != '[')
        return false;
    const size_t end = line.find(")].", open);
    if (end == std::string::npos || !idBefore(line, end, id))
        return false;
    name = line.substr(open + 1, end - 9 - open - 1);
    while (!name.empty() && name.back() == ' ')
        name.pop_back();
    return true;
}

std::vector<std::string> splitLines(const std::string& text)
{
    std::vector<std::string> lines;
    std::string cur;
    std::istringstream in(text);
    while (std::getline(in, cur)) {
        if (!cur.empty() && cur.back() == '\r')
            cur.pop_back();
        lines.push_back(std::move(cur));
    }
    return lines;
}

std::string zstring(const Subrecord* s)
{
    return s ? s->asZString() : std::string();
}

// The scripts a VMAD attaches and the records its object properties name (as stored: file FormIDs).
void readVmad(const std::vector<uint8_t>& b, std::vector<std::string>& scripts, std::vector<uint32_t>& objects)
{
    size_t i = 0;
    auto need = [&](size_t n) {
        if (i + n > b.size())
            throw std::out_of_range("vmad");
    };
    auto u8 = [&] {
        need(1);
        return b[i++];
    };
    auto u16 = [&] {
        need(2);
        const uint16_t v = uint16_t(b[i] | (b[i + 1] << 8));
        i += 2;
        return v;
    };
    auto u32 = [&] {
        need(4);
        const uint32_t v = uint32_t(b[i]) | (uint32_t(b[i + 1]) << 8) | (uint32_t(b[i + 2]) << 16) |
                           (uint32_t(b[i + 3]) << 24);
        i += 4;
        return v;
    };
    auto wstring = [&] {
        const uint16_t n = u16();
        need(n);
        std::string s(reinterpret_cast<const char*>(b.data() + i), n);
        i += n;
        return s;
    };
    std::function<void(uint8_t)> value = [&](uint8_t type) {
        switch (type) {
        case 1: // object: unused, alias, FormID
            need(8);
            i += 4;
            objects.push_back(u32());
            return;
        case 2: wstring(); return;
        case 3:
        case 4: need(4); i += 4; return;
        case 5: need(1); i += 1; return;
        case 7: { // struct: members with name, type, status, value
            const uint32_t n = u32();
            for (uint32_t m = 0; m < n; ++m) {
                wstring();
                const uint8_t mt = u8();
                u8();
                value(mt);
            }
            return;
        }
        case 11: case 12: case 13: case 14: case 15: case 17: {
            const uint32_t n = u32();
            for (uint32_t k = 0; k < n; ++k)
                value(static_cast<uint8_t>(type - 10));
            return;
        }
        default: throw std::out_of_range("vmad type");
        }
    };
    try {
        u16(); // version
        u16(); // object format
        const uint16_t count = u16();
        for (uint16_t s = 0; s < count; ++s) {
            scripts.push_back(wstring());
            u8(); // status
            const uint16_t props = u16();
            for (uint16_t p = 0; p < props; ++p) {
                wstring();
                const uint8_t type = u8();
                u8(); // status
                value(type);
            }
        }
    } catch (const std::out_of_range&) {
        // what was read before the data ended stays
    }
}

struct RuntimeNumbers {
    std::unordered_map<std::string, uint32_t> full;  // lower-case name -> index
    std::unordered_map<std::string, uint32_t> light; // lower-case name -> slot
    std::unordered_map<std::string, uint32_t> medium; // lower-case name -> index after FD
    explicit RuntimeNumbers(const RuntimeLoadOrder& lo)
    {
        for (uint32_t i = 0; i < lo.full.size(); ++i)
            full.emplace(lower(lo.full[i]), i);
        for (uint32_t i = 0; i < lo.light.size(); ++i)
            light.emplace(lower(lo.light[i]), i);
        for (uint32_t i = 0; i < lo.medium.size(); ++i)
            medium.emplace(lower(lo.medium[i]), i);
    }
    bool has(const std::string& plugin) const
    {
        return full.count(lower(plugin)) || light.count(lower(plugin)) || medium.count(lower(plugin));
    }
    uint32_t id(const std::string& plugin, uint32_t local) const
    {
        const auto key = lower(plugin);
        if (auto f = full.find(key); f != full.end())
            return (f->second << 24) | (local & 0xFFFFFF);
        if (auto m = medium.find(key); m != medium.end())
            return 0xFD000000u | (m->second << 16) | (local & 0xFFFF);
        if (auto l = light.find(key); l != light.end())
            return 0xFE000000u | (l->second << 12) | (local & 0xFFF);
        return 0;
    }
};

} // namespace

StartupCheck checkStartup(const StartupCheckInputs& in)
{
    StartupCheck out;
    std::error_code ec;
    std::filesystem::path dir;
    for (const auto& d : {in.exportRoot / "Data", in.exportRoot})
        if (!in.exportRoot.empty() && std::filesystem::exists(d / "Multiplexer_FormMap.tsv", ec)) {
            dir = d;
            break;
        }
    const RuntimeNumbers numbers(in.loadOrder);

    // The build: its FormID map, then the quests and messages of its outputs.
    std::map<std::pair<std::string, uint32_t>, std::string> sourceOf; // (output lower, object) -> source plugin
    std::vector<std::string> outputs;
    if (!dir.empty()) {
        out.buildFound = true;
        std::set<std::string> seen;
        for (const auto& m : CompilationEngine::readFormMap(dir / "Multiplexer_FormMap.tsv")) {
            sourceOf[{lower(m.outputPlugin), m.objectId}] = m.sourcePlugin;
            if (seen.insert(lower(m.outputPlugin)).second)
                outputs.push_back(m.outputPlugin);
        }
    }
    // Records by the plugin that defines them and their object ID: found without the game's load order.
    using ObjectKey = std::pair<std::string, uint32_t>;
    std::map<ObjectKey, StartupMessage> boxes; // message-box MESG records
    std::vector<std::pair<StartupQuest, std::vector<ObjectKey>>> quests;
    for (const auto& name : outputs) {
        const auto file = dir / utf8ToPath(name);
        if (!std::filesystem::exists(file, ec))
            continue;
        if (numbers.has(name))
            out.outputsActive = true;
        PluginFile plugin;
        try {
            plugin = PluginFile::load(file);
        } catch (const std::exception&) {
            continue;
        }
        const auto& masters = plugin.header().masters;
        const bool localized = plugin.header().isLocalized();
        auto runtime = [&](uint32_t fileId) {
            const uint32_t top = fileId >> 24;
            return top < masters.size() ? numbers.id(masters[top].name, fileId) : numbers.id(name, fileId);
        };
        auto keyOf = [&](uint32_t fileId) -> ObjectKey {
            const uint32_t top = fileId >> 24;
            return {lower(top < masters.size() ? masters[top].name : name), fileId & 0xFFFFFF};
        };
        plugin.forEachRecord([&](const RecordLocation& loc) {
            const Signature sig = loc.header.signature;
            if (sig != Signature{"QUST"} && sig != sig::MESG)
                return true;
            const Record rec = Record::parse(loc.header, loc.rawData);
            if (sig == sig::MESG) {
                const auto* dnam = rec.find(Signature{"DNAM"});
                const uint32_t flags = dnam ? dnam->as<uint32_t>().value_or(0) : 0;
                if ((flags & 1) == 0) // not shown as a message box
                    return true;
                StartupMessage m;
                m.formId = runtime(loc.header.formId);
                m.editorId = rec.editorId();
                if (!localized) {
                    m.text = zstring(rec.find(Signature{"FULL"}));
                    if (m.text.empty())
                        m.text = zstring(rec.find(Signature{"DESC"}));
                }
                if (m.text.size() > 90)
                    m.text = m.text.substr(0, 87) + "...";
                boxes.emplace(keyOf(loc.header.formId), std::move(m));
                return true;
            }
            const auto* dnam = rec.find(Signature{"DNAM"});
            StartupQuest q;
            q.startGameEnabled = dnam && (dnam->as<uint16_t>().value_or(0) & 1);
            if (!q.startGameEnabled)
                return true;
            q.formId = runtime(loc.header.formId);
            q.outputPlugin = name;
            q.editorId = rec.editorId();
            if ((loc.header.formId >> 24) >= masters.size())
                if (auto s = sourceOf.find({lower(name), loc.header.formId & 0xFFFFFF}); s != sourceOf.end())
                    q.source = s->second;
            std::vector<uint32_t> objects;
            if (const auto* vmad = rec.find(sig::VMAD))
                readVmad(vmad->data, q.scripts, objects);
            std::vector<ObjectKey> keys;
            for (uint32_t o : objects)
                if (o)
                    keys.push_back(keyOf(o));
            quests.emplace_back(std::move(q), std::move(keys));
            return true;
        });
    }

    // The log: scripts the game did not find, scripts that did not attach, objects seen running, failed popups,
    // scripts that registered for MCM settings.
    const auto lines = splitLines(in.papyrusLog);
    out.logRead = !lines.empty();
    std::unordered_set<std::string> missing;
    std::vector<std::string> missingNames; // as the log names them, in the order they first appear
    std::unordered_map<uint32_t, std::string> bindFailed;
    std::unordered_set<uint32_t> running;
    std::set<std::string> mcmRegistered;
    std::map<std::pair<std::string, uint32_t>, FailedPopup> popups;
    for (size_t li = 0; li < lines.size(); ++li) {
        const std::string& line = lines[li];
        if (const size_t at = line.find("Cannot open store for class \""); at != std::string::npos) {
            const size_t from = at + 29, to = line.find('"', from);
            if (to != std::string::npos) {
                const std::string name = line.substr(from, to - from);
                if (missing.insert(lower(name)).second)
                    missingNames.push_back(name);
            }
            continue;
        }
        if (const size_t at = line.find("Unable to bind script "); at != std::string::npos) {
            const size_t from = at + 22, to = line.find(' ', from);
            const size_t because = line.find(") because");
            uint32_t id = 0;
            if (to != std::string::npos && because != std::string::npos && idBefore(line, because, id))
                bindFailed.emplace(id, line.substr(from, to - from));
            continue;
        }
        if (const size_t at = line.find("OnMCMSettingChange|"); at != std::string::npos) {
            size_t to = at + 19;
            while (to < line.size() && line[to] != '"' && line[to] != '\'' && line[to] != ' ')
                ++to;
            mcmRegistered.insert(lower(line.substr(at + 19, to - at - 19)));
        }
        uint32_t id = 0;
        std::string owner;
        if (frameOwner(line, id, owner)) {
            running.insert(id);
            continue;
        }
        for (const char* call : {"Show", "ShowAsHelpMessage", "ShowOnPipboy"}) {
            const std::string what = std::string("Cannot call ") + call + "() on a None object";
            if (line.find(what) == std::string::npos)
                continue;
            for (size_t k = li + 1; k < std::min(lines.size(), li + 4); ++k)
                if (frameOwner(lines[k], id, owner)) {
                    auto& p = popups[{call, id}];
                    p.call = call;
                    p.caller = owner;
                    p.formId = id;
                    ++p.count;
                    break;
                }
            break;
        }
    }

    // Batch order: by source plugin, then Editor ID (questCheckBatch writes allQuests in this order).
    std::sort(quests.begin(), quests.end(), [](const auto& a, const auto& b) {
        return std::make_tuple(lower(a.first.source.empty() ? a.first.outputPlugin : a.first.source),
                               lower(a.first.editorId), a.first.formId) <
               std::make_tuple(lower(b.first.source.empty() ? b.first.outputPlugin : b.first.source),
                               lower(b.first.editorId), b.first.formId);
    });
    std::vector<ConsoleQuestAnswer> answers;
    if (!in.consoleResult.empty()) {
        std::vector<std::string> ids;
        for (const auto& [q, objects] : quests)
            ids.push_back(questConsoleId(q));
        answers = readQuestCheckOutput(ids, in.consoleResult, out.consoleResults);
        out.consoleExpected = ids.size() * 2;
        out.consoleRead = out.consoleResults > 0 ||
                          std::any_of(answers.begin(), answers.end(), [](const auto& a) { return a.notFound; });
    }
    size_t qi = 0;
    for (auto& [q, objects] : quests) {
        ++out.startupQuests;
        if (out.consoleRead) {
            const auto& a = answers[qi];
            q.stage = a.stage;
            if (a.notFound) {
                q.console = StartupQuest::Console::NotFound;
                ++out.consoleNotFound;
            } else if (a.running == 1) {
                q.console = StartupQuest::Console::Running;
                ++out.consoleRunning;
            } else if (a.running == 0 && a.stage > 0) {
                q.console = StartupQuest::Console::Ran;
                ++out.consoleRan;
            } else if (a.running == 0) {
                q.console = StartupQuest::Console::NotRunning;
                ++out.consoleNotRunning;
            }
        }
        ++qi;
        std::set<ObjectKey> added;
        for (const auto& o : objects)
            if (auto b = boxes.find(o); b != boxes.end() && added.insert(o).second)
                q.messageBoxes.push_back(b->second);
        if (auto f = bindFailed.find(q.formId); q.formId && f != bindFailed.end()) {
            q.failedScript = f->second;
            q.state = missing.count(lower(f->second)) ? StartupQuest::State::ScriptMissing
                                                      : StartupQuest::State::ScriptWrongType;
            ++out.notStarted;
        } else if (q.formId && running.count(q.formId)) {
            q.state = StartupQuest::State::SeenRunning;
            ++out.seenRunning;
        }
        if (!q.messageBoxes.empty())
            ++out.withMessageBoxes;
        out.allQuests.push_back(q);
        if (q.state != StartupQuest::State::NoTrace || !q.messageBoxes.empty())
            out.quests.push_back(std::move(q));
    }
    // Each missing script, looked up in the scanned install, and its archive in the archive loader's log.
    {
        std::unordered_map<std::string, std::vector<uint32_t>> objectsOf; // script lower -> objects it failed on
        for (const auto& [id, script] : bindFailed)
            objectsOf[lower(script)].push_back(id);
        const auto opened = archivesOpened(in.archiveLoaderLog);
        out.loaderLogRead = !opened.empty();
        std::unordered_map<std::string, std::pair<size_t, size_t>> openedAt; // name -> (number, general number)
        for (size_t i = 0; i < opened.size(); ++i) {
            const bool texture = opened[i].find(" - textures") != std::string::npos;
            if (!texture)
                ++out.generalArchivesOpened;
            openedAt.try_emplace(opened[i], i + 1, texture ? 0 : out.generalArchivesOpened);
        }
        out.assetsChecked = in.assets != nullptr;
        for (const auto& name : missingNames) {
            MissingScript m;
            m.name = name;
            m.path = scriptAssetPath(name);
            if (in.assets) {
                const AssetEntry* e = in.assets->find(m.path);
                if (!e || e->sources.empty()) {
                    m.found = MissingScript::Found::NotShipped;
                } else {
                    const AssetSource& w = e->winner();
                    m.mod = in.assets->modName(w);
                    if (w.archive == kLooseFile || w.archive >= in.assets->archives.size()) {
                        m.found = MissingScript::Found::Loose;
                    } else {
                        m.found = MissingScript::Found::InArchive;
                        std::string a = in.assets->archives[w.archive].name;
                        if (const size_t slash = a.find_last_of("\\/"); slash != std::string::npos)
                            a = a.substr(slash + 1);
                        m.archive = a;
                        if (auto o = openedAt.find(lower(a)); o != openedAt.end()) {
                            m.archiveOpened = true;
                            m.openedAs = o->second.first;
                            m.generalNumber = o->second.second;
                        }
                    }
                }
            }
            std::set<std::string> plugins;
            if (auto f = objectsOf.find(lower(name)); f != objectsOf.end()) {
                m.objects = f->second.size();
                for (uint32_t id : f->second) {
                    const auto [plugin, local] = in.loadOrder.resolve(id);
                    if (plugin.empty())
                        continue;
                    auto s = sourceOf.find({lower(plugin), local});
                    plugins.insert(s != sourceOf.end() ? s->second : plugin);
                }
            }
            m.plugins.assign(plugins.begin(), plugins.end());
            out.missingScripts.push_back(std::move(m));
        }
        std::sort(out.missingScripts.begin(), out.missingScripts.end(),
                  [&](const MissingScript& a, const MissingScript& b) {
                      // Not shipped first, then archives the game did not open, then the rest, by mod.
                      auto rank = [&](const MissingScript& m) {
                          switch (m.found) {
                          case MissingScript::Found::NotShipped: return 0;
                          case MissingScript::Found::InArchive: return out.loaderLogRead && !m.archiveOpened ? 1 : 2;
                          case MissingScript::Found::Loose: return 3;
                          case MissingScript::Found::NotChecked: return 4;
                          }
                          return 4;
                      };
                      return std::make_tuple(rank(a), lower(a.mod), lower(a.name)) <
                             std::make_tuple(rank(b), lower(b.mod), lower(b.name));
                  });
    }

    std::sort(out.quests.begin(), out.quests.end(), [](const StartupQuest& a, const StartupQuest& b) {
        auto rank = [](const StartupQuest& q) {
            switch (q.state) {
            case StartupQuest::State::ScriptMissing:
            case StartupQuest::State::ScriptWrongType: return 0;
            case StartupQuest::State::NoTrace: return q.messageBoxes.empty() ? 3 : 1;
            case StartupQuest::State::SeenRunning: return 2;
            }
            return 3;
        };
        return std::make_tuple(rank(a), a.editorId) < std::make_tuple(rank(b), b.editorId);
    });

    for (auto& [key, p] : popups) {
        const auto [plugin, local] = in.loadOrder.resolve(p.formId);
        p.plugin = plugin;
        if (auto s = sourceOf.find({lower(plugin), local}); s != sourceOf.end()) {
            p.inOutput = true;
            p.source = s->second;
        }
        out.failedPopups.push_back(p);
    }
    std::sort(out.failedPopups.begin(), out.failedPopups.end(),
              [](const FailedPopup& a, const FailedPopup& b) { return a.inOutput > b.inOutput; });

    // MCM: the menus whose requirement the build relinked (from its relink list), and MCM's own log.
    if (!dir.empty())
        if (std::ifstream rel{dir / AutoMerger::kManifest}) {
            std::set<std::pair<std::string, std::string>> seenMenus;
            for (std::string row; std::getline(rel, row);) {
                if (!row.empty() && row.back() == '\r')
                    row.pop_back();
                if (row.empty() || row[0] == '#')
                    continue;
                std::vector<std::string> f;
                std::istringstream cells(row);
                for (std::string c; std::getline(cells, c, '\t');)
                    f.push_back(c);
                if (f.size() < 8)
                    continue;
                std::string path = f[0];
                std::replace(path.begin(), path.end(), '/', '\\');
                if (lower(path).rfind("mcm\\", 0) != 0)
                    continue;
                if (f[5] == "MCM pluginRequirements") {
                    const auto parts = split(path, '\\');
                    const std::string config = parts.size() > 2 ? parts[2] : path;
                    auto it = std::find_if(out.mcmMenus.begin(), out.mcmMenus.end(),
                                           [&](const McmMenu& m) { return lower(m.config) == lower(config); });
                    if (it == out.mcmMenus.end()) {
                        McmMenu m;
                        m.config = config;
                        m.scriptRegistered = mcmRegistered.count(lower(config)) > 0;
                        out.mcmMenus.push_back(std::move(m));
                        it = std::prev(out.mcmMenus.end());
                    }
                    const std::string pair = f[3] + " -> " + f[7];
                    if (seenMenus.insert({lower(config), lower(pair)}).second) {
                        it->required += (it->required.empty() ? "" : ", ") + f[3];
                        if (it->now.find(f[7]) == std::string::npos)
                            it->now += (it->now.empty() ? "" : ", ") + f[7];
                    }
                } else {
                    ++out.mcmReferences;
                }
            }
            std::sort(out.mcmMenus.begin(), out.mcmMenus.end(),
                      [](const McmMenu& a, const McmMenu& b) { return lower(a.config) < lower(b.config); });
        }
    for (const auto& line : splitLines(in.mcmLog)) {
        out.mcm.found = true;
        if (const size_t at = line.find("Number of mod setting files: "); at != std::string::npos)
            out.mcm.settingFiles = std::strtoul(line.c_str() + at + 29, nullptr, 10);
        else if (const size_t at2 = line.find("Registered "); at2 != std::string::npos &&
                                                               line.find(" mod settings") != std::string::npos)
            out.mcm.settings = std::strtoul(line.c_str() + at2 + 11, nullptr, 10);
        else if (line.rfind("WARNING", 0) == 0 || line.rfind("ERROR", 0) == 0 ||
                 line.find("error") != std::string::npos)
            out.mcm.warnings.push_back(line);
    }
    return out;
}

std::string questConsoleId(const StartupQuest& q)
{
    // An Editor ID with a space or a quote would not survive the console's parsing: the FormID then.
    const bool plain = !q.editorId.empty() && std::all_of(q.editorId.begin(), q.editorId.end(), [](char ch) {
        return std::isalnum(static_cast<unsigned char>(ch)) || ch == '_' || ch == '-' || ch == ':';
    });
    return plain ? q.editorId : hex8(q.formId);
}

std::string questCheckBatch(const std::vector<StartupQuest>& quests)
{
    std::string out;
    for (const auto& q : quests) {
        const std::string id = questConsoleId(q);
        out += "GetQuestRunning " + id + "\r\nGetStage " + id + "\r\n";
    }
    return out;
}

std::vector<ConsoleQuestAnswer> readQuestCheckOutput(const std::vector<std::string>& ids, std::string_view text,
                                                     size_t& matched)
{
    matched = 0;
    std::vector<ConsoleQuestAnswer> out(ids.size());
    std::unordered_map<std::string, size_t> index;
    for (size_t i = 0; i < ids.size(); ++i)
        index.emplace(lower(ids[i]), i);
    // The batch: for quest i, item 2i asks GetQuestRunning and item 2i + 1 GetStage.
    size_t next = 0;
    auto idIn = [&](const std::string& lowLine) -> std::optional<size_t> {
        // A token of the line (between spaces, quotes or brackets) that is one of the IDs.
        size_t i = 0;
        while (i < lowLine.size()) {
            while (i < lowLine.size() && std::string_view(" \t'\"()[],.").find(lowLine[i]) != std::string_view::npos)
                ++i;
            size_t j = i;
            while (j < lowLine.size() && std::string_view(" \t'\"()[],").find(lowLine[j]) == std::string_view::npos)
                ++j;
            std::string token = lowLine.substr(i, j - i);
            while (!token.empty() && token.back() == '.')
                token.pop_back();
            if (auto f = index.find(token); f != index.end())
                return f->second;
            i = j;
        }
        return std::nullopt;
    };
    for (std::string line : splitLines(std::string(text))) {
        while (!line.empty() && (line.back() == ' ' || line.back() == '\t'))
            line.pop_back();
        const std::string low = lower(line);
        const size_t arrow = low.find(">>");
        if (arrow == std::string::npos) {
            const bool echoRunning = low.rfind("getquestrunning ", 0) == 0, echoStage = low.rfind("getstage ", 0) == 0;
            if (echoRunning || echoStage) { // the command itself, echoed: back in step at it
                if (const auto q = idIn(low.substr(low.find(' ') + 1)))
                    next = *q * 2 + (echoStage ? 1 : 0);
                continue;
            }
            if (low.find("not found") != std::string::npos || low.find("error") != std::string::npos ||
                low.find("unknown") != std::string::npos)
                if (const auto q = idIn(low)) { // an ID the console does not know: both its commands fail
                    out[*q].notFound = true;
                    next = std::max(next, *q * 2 + 2);
                }
            continue;
        }
        std::string name = low.substr(0, arrow);
        while (!name.empty() && name.back() == ' ')
            name.pop_back();
        if (const size_t sp = name.rfind(' '); sp != std::string::npos) // "<ref>.GetStage" or a prefix
            name = name.substr(sp + 1);
        if (const size_t dot = name.rfind('.'); dot != std::string::npos)
            name = name.substr(dot + 1);
        const bool isRunning = name == "getquestrunning" || name == "getqr";
        const bool isStage = name == "getstage";
        if (!isRunning && !isStage)
            continue;
        const double value = std::strtod(line.c_str() + arrow + 2, nullptr);
        size_t item = next;
        while (item < ids.size() * 2 && (item % 2 == 1) != isStage)
            ++item;
        if (item >= ids.size() * 2)
            continue;
        auto& a = out[item / 2];
        if (isRunning)
            a.running = value != 0.0 ? 1 : 0;
        else
            a.stage = static_cast<int>(value);
        ++matched;
        next = item + 1;
    }
    return out;
}

std::string loadQuestCheckResult(const std::filesystem::path& file, const std::filesystem::path& exportRoot,
                                 std::string& note)
{
    std::error_code ec;
    if (file.empty() || !std::filesystem::exists(file, ec)) {
        note = "No console quest check result yet (" + pathToUtf8(file.filename()) + ").";
        return {};
    }
    // The build's time: its FormID map, written with the outputs.
    for (const auto& d : {exportRoot / "Data", exportRoot}) {
        const auto map = d / "Multiplexer_FormMap.tsv";
        if (!exportRoot.empty() && std::filesystem::exists(map, ec)) {
            const auto built = std::filesystem::last_write_time(map, ec);
            const auto ran = std::filesystem::last_write_time(file, ec);
            if (!ec && ran < built) {
                note = "The console quest check result (" + pathToUtf8(file) +
                       ") is older than this build: run the batch again.";
                return {};
            }
            break;
        }
    }
    std::ifstream in(file, std::ios::binary);
    std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    note = "Console quest check result read from " + pathToUtf8(file) + ".";
    return text;
}

std::vector<std::filesystem::path> questCheckResultPlaces(const std::filesystem::path& gameDir,
                                                          const std::filesystem::path& mo2Path,
                                                          const std::filesystem::path& picked)
{
    std::vector<std::filesystem::path> places;
    if (!picked.empty())
        places.push_back(picked);
    if (!gameDir.empty()) {
        places.push_back(gameDir / kQuestCheckResult);
        places.push_back(gameDir / "Data" / kQuestCheckResult);
    }
    const auto docs = platform::fallout4DocumentsDir();
    if (!docs.empty()) {
        places.push_back(docs / kQuestCheckResult);
        places.push_back(docs / "F4SE" / kQuestCheckResult);
    }
    if (!mo2Path.empty())
        places.push_back(mo2Path / "overwrite" / kQuestCheckResult);
    return places;
}

std::filesystem::path findQuestCheckResult(const std::vector<std::filesystem::path>& places, std::string& searched)
{
    std::filesystem::path best;
    std::filesystem::file_time_type bestTime{};
    searched.clear();
    std::error_code ec;
    for (const auto& f : places) {
        if (!searched.empty())
            searched += "; ";
        searched += pathToUtf8(f.parent_path());
        if (!std::filesystem::is_regular_file(f, ec))
            continue;
        const auto t = std::filesystem::last_write_time(f, ec);
        if (!ec && (best.empty() || t > bestTime)) {
            best = f;
            bestTime = t;
        }
    }
    return best;
}

bool writeQuestCheckBatch(const std::filesystem::path& file, const StartupCheck& check, std::string& note)
{
    if (check.allQuests.empty()) {
        note = "No start-game quests in the build: no console quest check to write.";
        return false;
    }
    const std::string batch = questCheckBatch(check.allQuests);
    {
        std::ifstream in(file, std::ios::binary);
        const std::string old((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        if (in && old == batch) {
            note = "Console quest check: " + pathToUtf8(file) + " (" + std::to_string(check.allQuests.size()) +
                   " quests).";
            return true;
        }
    }
    std::ofstream out(file, std::ios::binary | std::ios::trunc);
    out << batch;
    if (!out) {
        note = "The console quest check could not be written to " + pathToUtf8(file) + ".";
        return false;
    }
    note = "Console quest check written: " + pathToUtf8(file) + " (" + std::to_string(check.allQuests.size()) +
           " quests).";
    return true;
}

std::string formatStartupCheck(const StartupCheck& c)
{
    std::ostringstream o;
    o << "Startup popups and MCM menus\n============================\n";
    if (!c.buildFound) {
        o << "No build found (no Multiplexer_FormMap.tsv in the latest export): nothing to check.\n";
        return o.str();
    }
    if (!c.logRead)
        o << "No Papyrus log read: play a session first (Papyrus logging on in Fallout4Custom.ini: "
             "[Papyrus] bEnableLogging=1).\n";
    if (!c.outputsActive)
        o << "The outputs are not in the load order, so the log cannot name their records. Apply the build first.\n";
    o << "\nStartup quests in the outputs: " << c.startupQuests << "\n"
      << "  seen running in the log:      " << c.seenRunning << "\n"
      << "  could not start:              " << c.notStarted << "\n"
      << "  holding message boxes:        " << c.withMessageBoxes << "\n"
      << "A quest that starts without problems leaves no trace in a Papyrus log, so \"no trace\" is normal.\n";

    // The console quest check: what the game said of each quest.
    o << "\nConsole quest check\n-------------------\n";
    if (!c.consoleRead) {
        o << "Not run yet. It asks the game itself whether each start-game quest is running: the Papyrus log "
             "only shows problems. In game (after leaving Vault 111, where many mods start), open the console "
             "and type:\n"
          << "    scof \"" << kQuestCheckResult << "\"\n"
          << "    bat " << std::string(kQuestCheckBatch).substr(0, std::string(kQuestCheckBatch).size() - 4) << "\n"
          << "then quit the game (it may hold the result file open until then) and check again. "
          << kQuestCheckBatch << " is in the game folder (beside Fallout4.exe); the result file is written there. "
          << "A console replacement mod can stop scof from writing it: turn that mod off for one session, or save "
             "the console's text another way and use Open Result File.\n";
    } else {
        o << "Running:             " << c.consoleRunning << "\n"
          << "Ran and stopped:     " << c.consoleRan << "  (not running, a stage was set: it started)\n"
          << "Not running:         " << c.consoleNotRunning
          << "  (no stage set: it never started, or ran and stopped itself without setting one)\n"
          << "Unknown to the game: " << c.consoleNotFound << "\n";
        if (c.consoleResults < c.consoleExpected - 2 * c.consoleNotFound)
            o << "Only " << c.consoleResults << " of the " << c.consoleExpected
              << " answers were found in the result file: it may be from another build, or cut short. Run the "
                 "batch again after this check wrote it.\n";
        auto from2 = [](const StartupQuest& q) {
            return q.source.empty() ? "override in " + q.outputPlugin : q.source;
        };
        std::map<std::string, std::vector<const StartupQuest*>> notRunning;
        for (const auto& q : c.allQuests)
            if (q.console == StartupQuest::Console::NotRunning || q.console == StartupQuest::Console::NotFound)
                notRunning[from2(q)].push_back(&q);
        o << "\nNot running, by mod (" << notRunning.size() << " mod(s)):\n";
        if (notRunning.empty())
            o << "  none: every start-game quest the console was asked about has started\n";
        for (const auto& [mod, qs] : notRunning) {
            o << "  " << mod << "\n";
            for (const auto* q : qs)
                o << "      " << hex8(q->formId) << "  " << q->editorId << "  "
                  << (q->console == StartupQuest::Console::NotFound ? "UNKNOWN TO THE GAME: its plugin is not loaded"
                                                                    : "not running, no stage")
                  << (q->state == StartupQuest::State::ScriptMissing ||
                              q->state == StartupQuest::State::ScriptWrongType
                          ? " (its script could not attach: see below)"
                          : "")
                  << "\n";
        }
        o << "A quest that is not running may be waiting for something (a level, a location, a quest stage of the "
             "main story) or may run once and stop. Look at the mods listed here first; check them in game, or "
             "run the same check without the build to compare.\n";
    }

    auto label = [](StartupQuest::State s) {
        switch (s) {
        case StartupQuest::State::SeenRunning: return "started";
        case StartupQuest::State::ScriptMissing: return "NOT STARTED: the game did not find its script";
        case StartupQuest::State::ScriptWrongType: return "NOT STARTED: script extends another type";
        case StartupQuest::State::NoTrace: return "no trace (normal)";
        }
        return "";
    };
    auto from = [](const StartupQuest& q) {
        return q.source.empty() ? "override in " + q.outputPlugin : q.source;
    };

    o << "\nQuests that could not start\n---------------------------\n";
    size_t n = 0;
    for (const auto& q : c.quests)
        if (q.state == StartupQuest::State::ScriptMissing || q.state == StartupQuest::State::ScriptWrongType) {
            o << "  " << hex8(q.formId) << "  " << q.editorId << "  (" << from(q) << ")\n      " << label(q.state)
              << ": " << q.failedScript << "\n";
            ++n;
        }
    if (!n)
        o << "  none\n";
    o << "Whether a mod ships each missing script is under Missing scripts, next.\n";

    // Every script the game could not find, and where the scanned install has it.
    o << "\nMissing scripts\n---------------\n";
    if (c.missingScripts.empty()) {
        o << (c.logRead ? "  none: the log names no script the game could not find\n" : "  no log read\n");
    } else {
        size_t shipped = 0, notShipped = 0, loose = 0, notOpened = 0, pastLimit = 0;
        for (const auto& m : c.missingScripts) {
            notShipped += m.found == MissingScript::Found::NotShipped;
            loose += m.found == MissingScript::Found::Loose;
            if (m.found == MissingScript::Found::InArchive) {
                ++shipped;
                notOpened += c.loaderLogRead && !m.archiveOpened;
                pastLimit += m.archiveOpened && m.generalNumber > 255;
            }
        }
        o << "The Papyrus log names " << c.missingScripts.size()
          << " script(s) the game could not find (\"Cannot open store for class\"). A script that is missing never "
             "runs: whatever it sets up (a menu, a holotape, a message) never appears.\n";
        if (!c.assetsChecked) {
            o << "Not looked up: scan the install first, then check again. The scan reads every loose file and "
                 "archive the load order loads, and the check says which of them has each script.\n";
        } else {
            o << "Looked up in the scanned install (loose files and every archive the load order loads):\n"
              << "  in an archive:          " << shipped << "\n"
              << "  loose:                  " << loose << "\n"
              << "  not shipped by any mod: " << notShipped << "\n";
            if (c.loaderLogRead)
                o << "MultiplexerArchiveLoader.log read: the game opened " << c.generalArchivesOpened
                  << " general (non-texture) archives that session.\n";
            else
                o << "No MultiplexerArchiveLoader.log read (the F4SE archive loader is not in use, or has not "
                     "run): whether the game opened each archive is not known.\n";
            o << "What it means:\n";
            if (notShipped)
                o << "  - Not shipped by any mod (" << notShipped
                  << "): no loose file and no archive in your load order has it. The mod names a script it does not "
                     "ship, or the script comes with a part you have not installed (a requirement, an optional "
                     "file, a patch). Building does not remove scripts: this is the same without the build.\n";
            if (notOpened)
                o << "  - In an archive the game did not open (" << notOpened
                  << "): the archive is in your install but was not loaded that session. Run Apply to Game again "
                     "and check that the archive loader's list holds it.\n";
            if (pastLimit)
                o << "  - In an archive opened past the 255th general archive (" << pastLimit
                  << "): Fallout 4 itself registers at most 255; past that, an archive limit raiser (such as BSA "
                     "Limit Expander) must take it. If the base game's DLC archives also come past that point and "
                     "the DLC work, the limit raiser is working.\n";
            if (shipped > notOpened + pastLimit)
                o << "  - In an archive the game opened" << (c.loaderLogRead ? "" : " (as far as is known)") << " ("
                  << shipped - notOpened - pastLimit
                  << "): the file is there, so the game should find it. Check that the Papyrus log is from a "
                     "session after the last Apply to Game; an older log names scripts missing then.\n";
            if (loose)
                o << "  - Loose (" << loose
                  << "): the game reads loose scripts from Data\\Scripts. If your mod manager deploys the mod, "
                     "the log is likely from an earlier session.\n";
        }
        o << "\n";
        auto status = [&](const MissingScript& m) -> std::string {
            switch (m.found) {
            case MissingScript::Found::NotChecked: return "not looked up";
            case MissingScript::Found::NotShipped: return "NOT SHIPPED by any mod in the load order";
            case MissingScript::Found::Loose: return "loose file, from " + m.mod;
            case MissingScript::Found::InArchive: {
                std::string t = "in " + m.archive + (m.mod.empty() ? "" : " (" + m.mod + ")");
                if (c.loaderLogRead && !m.archiveOpened)
                    t += ": the game DID NOT OPEN this archive";
                else if (m.archiveOpened)
                    t += ": opened as archive " + std::to_string(m.openedAs) + ", general archive " +
                         std::to_string(m.generalNumber) + (m.generalNumber > 255 ? " (past 255)" : "");
                return t;
            }
            }
            return {};
        };
        for (const auto& m : c.missingScripts) {
            o << "  " << m.name << "\n      " << status(m) << "\n";
            if (!m.plugins.empty() || m.objects) {
                o << "      attached to " << m.objects << " object(s)";
                if (!m.plugins.empty()) {
                    o << " in ";
                    for (size_t i = 0; i < m.plugins.size() && i < 4; ++i)
                        o << (i ? ", " : "") << m.plugins[i];
                    if (m.plugins.size() > 4)
                        o << " and " << m.plugins.size() - 4 << " more";
                }
                o << "\n";
            }
        }
    }

    o << "\nStartup quests with message boxes\n---------------------------------\n";
    n = 0;
    for (const auto& q : c.quests) {
        if (q.messageBoxes.empty())
            continue;
        o << "  " << hex8(q.formId) << "  " << q.editorId << "  (" << from(q) << ")  " << label(q.state) << "\n";
        size_t k = 0;
        for (const auto& m : q.messageBoxes) {
            if (++k > 3) {
                o << "      ... " << (q.messageBoxes.size() - 3) << " more\n";
                break;
            }
            o << "      " << hex8(m.formId) << "  " << m.editorId << (m.text.empty() ? "" : ": \"" + m.text + "\"")
              << "\n";
        }
        ++n;
    }
    if (!n)
        o << "  none\n";
    o << "Most of these are menus or prompts shown when you use something; the ones a mod shows at start appear "
         "in the first minutes of a new game.\n";

    o << "\nPopups that found no message\n----------------------------\n";
    if (c.failedPopups.empty())
        o << "  none\n";
    for (const auto& p : c.failedPopups)
        o << "  " << p.call << "() x" << p.count << "  " << p.caller << " (" << hex8(p.formId) << ")  "
          << (p.inOutput ? "in " + p.plugin + ", from " + p.source + ": CHECK THIS ONE"
                         : (p.plugin.empty() ? std::string("not in the load order") : p.plugin + ", not compiled"))
          << "\n";
    if (!c.failedPopups.empty())
        o << "A message property that is None in a plugin that was not compiled is the mod's own setting.\n";

    o << "\nMCM menus\n---------\n";
    if (c.mcm.found)
        o << "MCM.log: " << c.mcm.settingFiles << " settings files, " << c.mcm.settings << " settings registered"
          << (c.mcm.warnings.empty() ? ", no warnings" : ", " + std::to_string(c.mcm.warnings.size()) + " warning(s)")
          << "\n";
    else
        o << "MCM.log not read.\n";
    for (const auto& w : c.mcm.warnings)
        o << "  " << w << "\n";
    o << c.mcmMenus.size() << " menu(s) require a plugin this build compiled; their requirement now names the "
      << "output, and " << c.mcmReferences << " Plugin|FormID reference(s) in MCM configs were relinked.\n"
      << "MCM hides a menu whose required plugin is not active, so each of these should appear in game. A missing "
         "one means the original config won the file conflict over the relinked copy.\n";
    for (const auto& m : c.mcmMenus)
        o << "  " << m.config << "  (" << m.required << " -> " << m.now << ")"
          << (m.scriptRegistered ? "  its script registered for setting changes" : "") << "\n";
    return o.str();
}

RuntimeLoadOrder loadOrderFromF4seLog(std::string_view text)
{
    RuntimeLoadOrder lo;
    bool inList = false;
    for (const auto& line : splitLines(std::string(text))) {
        if (line.find("Saving plugin list:") != std::string::npos ||
            line.find("Loading plugin list:") != std::string::npos) {
            if (!lo.full.empty() || !lo.light.empty())
                break; // the first list is enough: every save in a session writes the same one
            inList = true;
            continue;
        }
        if (!inList)
            continue;
        // Written when a save is loaded: "(<index in the save> -> <index now>)<tab>Name", the index now in
        // decimal; a light plugin's is 0xFE000 plus its light index.
        if (const size_t arrow = line.find(" -> "); arrow != std::string::npos && line.find('(') < arrow) {
            const size_t close = line.find(')', arrow);
            if (close == std::string::npos)
                continue;
            const unsigned long now = std::strtoul(line.c_str() + arrow + 4, nullptr, 10);
            std::string name = line.substr(close + 1);
            name.erase(0, name.find_first_not_of(" \t"));
            while (!name.empty() && (name.back() == ' ' || name.back() == '\t' || name.back() == '\r'))
                name.pop_back();
            if (name.empty())
                continue;
            if (now >= 0xFE000 && now < 0xFF000) {
                const size_t i = now - 0xFE000;
                if (lo.light.size() <= i)
                    lo.light.resize(i + 1);
                lo.light[i] = name;
            } else if (now < 0xFE) {
                if (lo.full.size() <= now)
                    lo.full.resize(now + 1);
                lo.full[now] = name;
            }
            continue;
        }
        const size_t open = line.find('[');
        const size_t close = line.find(']', open == std::string::npos ? 0 : open);
        if (open == std::string::npos || close == std::string::npos || line.find_first_not_of(" \t") != open) {
            if (!lo.full.empty() || !lo.light.empty())
                break;
            continue;
        }
        std::string name = line.substr(close + 1);
        name.erase(0, name.find_first_not_of(" \t"));
        while (!name.empty() && (name.back() == ' ' || name.back() == '\t'))
            name.pop_back();
        const std::string slot = line.substr(open + 1, close - open - 1);
        if (slot.rfind("FE:", 0) == 0) {
            const size_t i = std::strtoul(slot.c_str() + 3, nullptr, 10);
            if (lo.light.size() <= i)
                lo.light.resize(i + 1);
            lo.light[i] = name;
        } else {
            const size_t i = std::strtoul(slot.c_str(), nullptr, 10);
            if (lo.full.size() <= i)
                lo.full.resize(i + 1);
            lo.full[i] = name;
        }
    }
    return lo;
}

std::string scriptAssetPath(std::string_view scriptName)
{
    std::string p = "scripts\\";
    for (char c : scriptName)
        p += c == ':' ? '\\' : static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return p + ".pex";
}

std::vector<std::string> archivesOpened(std::string_view log)
{
    // "[time +  1.234s] BA2 #12  name - main.ba2  thread 123  [list]"
    std::vector<std::string> out;
    size_t pos = 0;
    while (pos < log.size()) {
        size_t end = log.find('\n', pos);
        if (end == std::string_view::npos)
            end = log.size();
        const std::string_view line = log.substr(pos, end - pos);
        pos = end + 1;
        const size_t at = line.find("] BA2 #");
        if (at == std::string_view::npos)
            continue;
        size_t from = at + 7;
        while (from < line.size() && std::isdigit(static_cast<unsigned char>(line[from])))
            ++from;
        while (from < line.size() && line[from] == ' ')
            ++from;
        const size_t to = line.find("  thread ", from);
        if (to == std::string_view::npos || to <= from)
            continue;
        out.push_back(lower(std::string(line.substr(from, to - from))));
    }
    return out;
}

void addMediumPlugins(RuntimeLoadOrder& lo, const std::filesystem::path& f4seLog, std::vector<std::string> fallback)
{
    lo.medium = mediumPluginsBeside(f4seLog);
    if (lo.medium.empty())
        lo.medium = std::move(fallback);
    // One of them with a full slot: the list is from before the DLL was removed.
    std::set<std::string> full;
    for (const auto& name : lo.full)
        full.insert(lower(name));
    if (std::any_of(lo.medium.begin(), lo.medium.end(), [&](const std::string& n) { return full.count(lower(n)) != 0; }))
        lo.medium.clear();
}

RuntimeLoadOrder loadOrderForLog(const std::filesystem::path& log, const std::filesystem::path& f4seLog,
                                 RuntimeLoadOrder fallback, std::string& source)
{
    const std::string name = lower(pathToUtf8(log.filename()));
    const bool older = name.size() > 12 && name.rfind("papyrus.", 0) == 0 && name.substr(name.size() - 4) == ".log" &&
                       name.substr(8, name.size() - 12) != "0" &&
                       std::all_of(name.begin() + 8, name.end() - 4, [](char c) { return std::isdigit(static_cast<unsigned char>(c)); });
    if (!older) {
        std::ifstream in(f4seLog, std::ios::binary);
        const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        auto lo = loadOrderFromF4seLog(text);
        if (!lo.full.empty()) {
            addMediumPlugins(lo, f4seLog, fallback.medium);
            source = "the load order the game had (" + pathToUtf8(f4seLog) + ")";
            return lo;
        }
    }
    source = older ? "the scanned load order (an older session's log: f4se.log holds only the latest session's)"
                   : "the scanned load order (f4se.log lists none: make or load a save to have F4SE write it)";
    return fallback;
}

std::filesystem::path defaultF4seLog()
{
    return platform::fallout4DocumentsDir() / "F4SE" / "f4se.log";
}

std::filesystem::path defaultArchiveLoaderLog()
{
    return platform::fallout4DocumentsDir() / "F4SE" / "MultiplexerArchiveLoader.log";
}

std::filesystem::path defaultMcmLog()
{
    return platform::fallout4DocumentsDir() / "F4SE" / "MCM.log";
}

} // namespace fo4mx::diagnostics
