#include "engine/PostCompilation.hpp"
#include <tuple>
#include "engine/SwitchBack.hpp"

#include "engine/AutoMerger.hpp"
#include "engine/CompilationEngine.hpp"
#include "engine/Exporter.hpp"
#include "engine/Mo2Support.hpp"
#include "engine/OutputRuns.hpp"
#include "engine/Session.hpp"
#include "diagnostics/RecorderPackage.hpp"
#include "diagnostics/DiagHelpers.hpp"
#include "util/FileTransaction.hpp"
#include "util/Text.hpp"
#include "vfs/GameInstall.hpp"

#include <algorithm>
#include <fstream>
#include <iterator>
#include <unordered_map>
#include <unordered_set>

namespace fo4mx {

namespace fs = std::filesystem;

namespace {

// The mod this export is to the mod manager when it was written straight into its folder of mods (no zip
// to install); empty for a package.
std::string directExportMod(const Session& session, const CompilationResult& r)
{
    if (!r.zipPath.empty())
        return {};
    return output::modManagerModName(session.install, r.packageRoot);
}

std::string slurp(const fs::path& p)
{
    std::ifstream in(p, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

bool sameFile(const fs::path& a, const fs::path& b)
{
    std::error_code ec;
    if (!fs::is_regular_file(a, ec) || !fs::is_regular_file(b, ec))
        return false;
    if (fs::file_size(a, ec) != fs::file_size(b, ec))
        return false;
    return slurp(a) == slurp(b);
}

std::string norm(const fs::path& p)
{
    std::string g = toLower(pathToUtf8(p.lexically_normal().generic_u8string()));
    while (g.size() > 1 && g.back() == '/')
        g.pop_back();
    return g;
}

bool isLight(const PluginInfo& p)
{
    return p.kind == PluginKind::ESL || p.kind == PluginKind::LightESP || p.kind == PluginKind::LightESM;
}

// A plugin that stays in the game's load order after switching over.
bool staysActive(const PluginInfo& p, const CompiledOutput& c)
{
    return p.active && !p.generated && (!c.isCompiled(p.index) || c.hasArchiveLoader(p.index));
}

// The outputs in the order they must load: the compiled-state outputs as written, the patch last.
std::vector<std::string> outputLoadOrder(const CompiledOutput& c)
{
    std::vector<std::string> out;
    for (bool patch : {false, true})
        for (const auto& op : c.outputs)
            if (op.hasRecords() && op.patch == patch)
                out.push_back(op.name);
    return out;
}

// After switching over: every enabled plugin must load before the outputs, which load in their own
// order (the patch last). The build decided each record's winner on that assumption; a mod manager
// or LOOT sort that moves an output earlier lets the plugins after it win again.
void loadOrderAfterSwitch(const Session& session, const CompiledOutput& c, const std::vector<PluginListEntry>& entries,
                          DeploymentCheck& d)
{
    const auto outputs = outputLoadOrder(c);
    if (outputs.empty())
        return;
    std::vector<size_t> at(outputs.size(), SIZE_MAX);
    for (size_t i = 0; i < entries.size(); ++i)
        for (size_t k = 0; k < outputs.size(); ++k)
            if (entries[i].active && iequals(entries[i].name, outputs[k]))
                at[k] = i;
    for (size_t pos : at)
        if (pos == SIZE_MAX)
            return; // not switched over yet: Apply to Game puts them at the end
    const size_t first = *std::min_element(at.begin(), at.end());
    for (size_t i = first + 1; i < entries.size(); ++i) {
        if (!entries[i].active || std::find(at.begin(), at.end(), i) != at.end())
            continue;
        const auto* p = session.findPlugin(toLower(entries[i].name));
        if (p && c.hasArchiveLoader(p->index))
            continue; // an empty archive loader: it has no records to win with
        d.loadAfterOutputs.push_back(entries[i].name);
    }
    d.outputsOutOfOrder = !std::is_sorted(at.begin(), at.end());
    if (!d.loadAfterOutputs.empty())
        d.warnings.push_back(std::to_string(d.loadAfterOutputs.size()) + " enabled plugin(s) load after " + outputs.front() +
                             " (first: " + d.loadAfterOutputs.front() +
                             "). The outputs must load after every other plugin, or the plugins after them win "
                             "records this build decided otherwise. A re-sort (LOOT, Vortex's Sort Now) moved them: "
                             "Apply to Game puts them back at the end and leaves everything else in your order");
    if (d.outputsOutOfOrder)
        d.warnings.push_back("The outputs are not in their own order (" + join(outputs, ", ") +
                             "; " + outputs.back() + " last): Apply to Game puts them back");
}

// What changed in a load order file between two readings (loadOrderLines): plugins enabled, disabled, added,
// removed, and the first one whose place changed. At most `limit` entries.
std::vector<std::string> loadOrderChanges(const std::vector<std::string>& before, const std::vector<std::string>& after,
                                          size_t limit = 6)
{
    auto split = [](const std::vector<std::string>& lines, std::vector<std::string>& order,
                    std::unordered_map<std::string, bool>& active) {
        for (const auto& l : lines) {
            const bool on = !l.empty() && l[0] == '*';
            const std::string name = on ? l.substr(1) : l;
            if (active.emplace(name, on).second)
                order.push_back(name);
        }
    };
    std::vector<std::string> oldOrder, newOrder;
    std::unordered_map<std::string, bool> was, now;
    split(before, oldOrder, was);
    split(after, newOrder, now);
    std::vector<std::string> out;
    auto add = [&](std::string s) {
        if (out.size() < limit)
            out.push_back(std::move(s));
    };
    for (const auto& n : newOrder) {
        auto it = was.find(n);
        if (it == was.end())
            add(n + " added" + (now[n] ? " (enabled)" : ""));
        else if (it->second != now[n])
            add(n + (now[n] ? " enabled" : " disabled"));
    }
    for (const auto& n : oldOrder)
        if (!now.count(n))
            add(n + " removed");
    std::vector<std::string> a, b;
    for (const auto& n : oldOrder)
        if (now.count(n))
            a.push_back(n);
    for (const auto& n : newOrder)
        if (was.count(n))
            b.push_back(n);
    for (size_t i = 0; i < a.size() && i < b.size(); ++i)
        if (a[i] != b[i]) {
            add(b[i] + " moved (the order changed)");
            break;
        }
    return out;
}

} // namespace

ArchiveLimitStatus archiveLimitStatus(const std::vector<std::string>& list,
                                      const std::function<std::filesystem::path(const std::string&)>& locate)
{
    // The game's own lists in Fallout4.ini register before SResourceArchiveList2: Startup, Shaders,
    // Interface, Voices, Meshes, MeshesExtra, Misc, Sounds and Materials, and Textures1-9.
    constexpr size_t kGameGeneral = 9, kGameTextures = 9, kPerIndex = 256;
    ArchiveLimitStatus st;
    st.general = kGameGeneral;
    st.textures = kGameTextures;
    for (const auto& name : list) {
        const auto l = toLower(name);
        // "<plugin> - Textures.ba2", "- Textures2.ba2", ...: texture archives by the game's naming.
        (l.find(" - textures") != std::string::npos ? st.textures : st.general) += 1;
    }
    st.overLimit = st.general > kPerIndex || st.textures > kPerIndex;
    st.bsaLimitExpander = !locate("BSALimitExpander.dll").empty();
    st.daytripper = !locate("Daytripper4.dll").empty();
    if (st.daytripper) {
        st.daytripperLimit = true; // on unless its settings say otherwise
        for (const char* ini : {"Daytripper4.ini", "Daytripper4.toml", "Daytripper.ini"}) {
            const auto path = locate(ini);
            if (path.empty())
                continue;
            std::ifstream in(path, std::ios::binary);
            std::string line;
            while (std::getline(in, line)) {
                auto text = line;
                if (const auto c = text.find_first_of(";#"); c != std::string::npos)
                    text.erase(c);
                const auto eq = text.find('=');
                if (eq == std::string::npos || toLower(text.substr(0, eq)).find("extendedarchivelimit") == std::string::npos)
                    continue;
                std::string v = toLower(text.substr(eq + 1));
                v.erase(std::remove_if(v.begin(), v.end(), [](char ch) { return ch == ' ' || ch == '\t' || ch == '\r' || ch == '"'; }),
                        v.end());
                st.daytripperLimit = !(v == "0" || v == "false" || v == "off" || v == "no");
                st.daytripperSetting = ini + std::string(": ") + trim(line);
            }
            break;
        }
    }
    if (!st.overLimit)
        return st;
    const std::string counts = std::to_string(st.general) + " general and " + std::to_string(st.textures) +
                               " texture archives come through the archive list (with the game's own); the game holds "
                               "256 of each without an archive limit raiser";
    if (st.bsaLimitExpander && st.daytripperLimit)
        st.blocker = counts + ". BSA Limit Expander and Daytripper 4's ExtendedArchiveLimit are both on and replace the "
                              "same game function: turn ExtendedArchiveLimit off in Daytripper 4's settings" +
                     (st.daytripperSetting.empty() ? std::string() : " (" + st.daytripperSetting + ")");
    else if (st.daytripperLimit)
        st.blocker = counts + ". Daytripper 4's ExtendedArchiveLimit froze the game at the main menu with such a list "
                              "(tested on 1.10.163): install BSA Limit Expander and turn ExtendedArchiveLimit off in "
                              "Daytripper 4's settings";
    else if (!st.bsaLimitExpander)
        st.warning = counts + ", and no limit raiser this app recognises is installed (it knows BSA Limit Expander, which "
                              "works with such a list): without one the game freezes or crashes at the main menu. "
                              "Install BSA Limit Expander, unless another raiser already works with this list";
    return st;
}

DeploymentCheck PostCompilation::check(const Session& session, const CompiledOutput& c, const CompilationResult& result,
                                       const std::string& assumeEnabledMod)
{
    DeploymentCheck d;
    const auto kind = session.install.config.kind;

    if (!result.success)
        d.blockers.push_back("this build did not finish successfully, so nothing may be switched over to it");

    // Load-order limits after switching over.
    for (const auto& p : session.plugins) {
        if (p.generated || !p.active)
            continue;
        if (c.isCompiled(p.index)) {
            if (c.hasArchiveLoader(p.index))
                ++d.lightPluginsAfter; // replaced by an empty ESL of the same name
            continue;
        }
        ++(isLight(p) ? d.lightPluginsAfter : d.fullPluginsAfter);
    }
    for (const auto& op : c.outputs)
        if (op.hasRecords())
            ++(op.light ? d.lightPluginsAfter : d.fullPluginsAfter);
    if (d.fullPluginsAfter > kMaxFullPlugins)
        d.blockers.push_back(std::to_string(d.fullPluginsAfter) + " full plugins would be active; Fallout 4 has " +
                             std::to_string(kMaxFullPlugins) +
                             " slots, and plugins past them take another plugin's index (crashes, wrong records)");
    if (d.lightPluginsAfter > kMaxLightPlugins)
        d.blockers.push_back(std::to_string(d.lightPluginsAfter) + " light plugins would be active; Fallout 4 has " +
                             std::to_string(kMaxLightPlugins) + " light slots");

    // Outputs the game can see. Under MO2: through the profile's enabled mods (read fresh).
    if (kind == InstallKind::ModOrganizer2 && !session.install.profilePath.empty())
        d.missingOutputs = mo2::outputsNotVisible(session, result.outputPlugins, assumeEnabledMod);
    if (kind != InstallKind::ModOrganizer2 && !session.install.dataPath.empty()) {
        const bool writtenIntoData = norm(result.dataFolder) == norm(session.install.dataPath);
        for (const auto& f : result.outputPlugins) {
            if (writtenIntoData)
                continue;
            if (!sameFile(f, session.install.dataPath / f.filename()))
                d.missingOutputs.push_back(pathToUtf8(f.filename()));
        }
    }
    {
        if (!d.missingOutputs.empty()) {
            // Exported straight into the mod manager: the export is a mod there already, to enable.
            const std::string mod = directExportMod(session, result);
            const std::string install =
                !mod.empty() && kind == InstallKind::Vortex
                    ? "enable the mod \"" + mod + "\" in Vortex (restart Vortex or press Refresh on its Mods page "
                      "first, so it lists it) and Deploy"
                : !mod.empty() ? "enable the mod \"" + mod + "\" in Mod Organizer 2 (Apply to Game does)"
                : kind == InstallKind::ModOrganizer2 ? std::string("install Multiplexer Output.zip as a mod and enable it")
                                                     : std::string("install Multiplexer Output.zip");
            const std::string what = std::to_string(d.missingOutputs.size()) +
                                     " output plugin(s) are not installed in the game's Data folder yet (or differ "
                                     "from this build, first: " + d.missingOutputs.front() + "): " + install +
                                     " first";
            // Apply to Game switches plugins.txt itself, which must never disable the compiled
            // plugins while the game cannot see their replacement.
            d.blockers.push_back(what);
        }
    }

    // More than the game's 256 archives of a type through the list needs a limit raiser that copes.
    if (c.f4seArchiveLoader && !result.dataFolder.empty())
        if (auto manifest = findPathCaseInsensitive(result.dataFolder,
                                                    std::string("F4SE\\Plugins\\") + Exporter::kArchiveManifest);
            !manifest.empty()) {
            std::vector<std::string> list;
            std::ifstream in(manifest, std::ios::binary);
            std::string line;
            while (std::getline(in, line)) {
                line = trim(line);
                if (!line.empty() && line[0] != '#' && line[0] != ';')
                    list.push_back(line);
            }
            auto locate = [&](const std::string& name) -> fs::path {
                if (!session.install.dataPath.empty())
                    if (auto p = findPathCaseInsensitive(session.install.dataPath, "F4SE\\Plugins\\" + name); !p.empty())
                        return p;
                if (const auto* f = session.vfs.find(toLower("f4se\\plugins\\" + name)))
                    return session.vfs.winnerPath(*f);
                return {};
            };
            d.archiveLimits = archiveLimitStatus(list, locate);
            if (!d.archiveLimits.blocker.empty())
                d.blockers.push_back(d.archiveLimits.blocker);
            if (!d.archiveLimits.warning.empty())
                d.warnings.push_back(d.archiveLimits.warning);
        }

    // The Auto-Merger's rewritten scripts and MCM configs: the copy the game loads must be ours. Under
    // Vortex the original mod's file can win the conflict, and MCM then looks for "Plugin.esl|F99" in a
    // plugin that is switched off (the menu is empty or its settings do nothing).
    if (d.missingOutputs.empty() && !result.dataFolder.empty()) {
        std::vector<fs::path> copies;
        PathLookup lookup; // every relinked copy: each folder listed once
        for (const auto& [rel, hash] : AutoMerger::readManifest(result.dataFolder)) {
            (void)hash;
            if (auto p = lookup.find(result.dataFolder, rel); !p.empty())
                copies.push_back(p);
        }
        std::sort(copies.begin(), copies.end());
        if (kind == InstallKind::ModOrganizer2 && !session.install.profilePath.empty())
            d.relinkedNotLoaded = mo2::outputsNotVisible(session, copies, assumeEnabledMod, result.dataFolder);
        else if (kind != InstallKind::ModOrganizer2 && !session.install.dataPath.empty() &&
                 norm(result.dataFolder) != norm(session.install.dataPath))
            for (const auto& f : copies) {
                const auto rel = pathToUtf8(f.lexically_relative(result.dataFolder));
                const auto installed = lookup.find(session.install.dataPath, rel);
                if (installed.empty() || !sameFile(f, installed))
                    d.relinkedNotLoaded.push_back(rel);
            }
        // The F4SE archive loader and its list: without them the compiled plugins' archives past the 1,023
        // characters the game reads would never load.
        if (c.f4seArchiveLoader) {
            std::vector<fs::path> loader;
            for (const char* name : {Exporter::kArchiveLoaderDll, Exporter::kArchiveManifest})
                if (auto p = findPathCaseInsensitive(result.dataFolder, std::string("F4SE\\Plugins\\") + name); !p.empty())
                    loader.push_back(p);
            if (loader.size() < 2) {
                d.archiveLoaderNotLoaded.push_back("F4SE\\Plugins (missing from the build)");
            } else if (kind == InstallKind::ModOrganizer2 && !session.install.profilePath.empty()) {
                d.archiveLoaderNotLoaded = mo2::outputsNotVisible(session, loader, assumeEnabledMod, result.dataFolder);
            } else if (kind != InstallKind::ModOrganizer2 && !session.install.dataPath.empty() &&
                       norm(result.dataFolder) != norm(session.install.dataPath)) {
                for (const auto& f : loader) {
                    const auto rel = pathToUtf8(f.lexically_relative(result.dataFolder));
                    const auto installed = findPathCaseInsensitive(session.install.dataPath, rel);
                    if (installed.empty() || !sameFile(f, installed))
                        d.archiveLoaderNotLoaded.push_back(rel);
                }
            }
            if (!d.archiveLoaderNotLoaded.empty())
                d.blockers.push_back("the F4SE archive loader of this build is not installed in the game's Data folder yet "
                                     "(first: " + d.archiveLoaderNotLoaded.front() + "): install the package first, or "
                                     "the compiled plugins' archives past the first 1,023 characters of the list would "
                                     "never load");
            d.warnings.push_back("this build loads compiled plugins' archives through the F4SE archive loader: always "
                                 "start the game through F4SE (f4se_loader.exe, or your mod manager's F4SE entry)");
        }
        // Master Redirection copies: the original plugin must not win (plugins.txt puts it after the outputs,
        // and its compiled master is switched off).
        {
            std::vector<fs::path> redirected;
            for (const auto& rp : c.redirected)
                if (rp.failure.empty()) {
                    if (auto p = findPathCaseInsensitive(result.dataFolder, rp.name); !p.empty())
                        redirected.push_back(p);
                    else
                        d.redirectedNotLoaded.push_back(rp.name + " (missing from the build)");
                }
            if (!redirected.empty() && kind == InstallKind::ModOrganizer2 && !session.install.profilePath.empty()) {
                auto hidden = mo2::outputsNotVisible(session, redirected, assumeEnabledMod, result.dataFolder);
                d.redirectedNotLoaded.insert(d.redirectedNotLoaded.end(), hidden.begin(), hidden.end());
            }
            if (!d.redirectedNotLoaded.empty())
                d.blockers.push_back(std::to_string(d.redirectedNotLoaded.size()) +
                                     " redirected plugin copy(ies) of this build are not the ones the game loads "
                                     "(first: " + d.redirectedNotLoaded.front() +
                                     "): the original plugin wins, and it needs a compiled master that is switched "
                                     "off. Give the output mod a higher priority than the mods it conflicts with "
                                     "(top of Mod Organizer's left pane is lowest; the output belongs at the bottom)");
        }
        if (!d.relinkedNotLoaded.empty()) {
            std::string how;
            if (kind == InstallKind::Vortex)
                how = "in Vortex, open Mods, resolve the file conflicts so the output mod loads after the mods it "
                      "conflicts with (or always wins), then deploy";
            else if (kind == InstallKind::ModOrganizer2)
                how = "give the output mod a higher priority than the mods it conflicts with";
            else
                how = "install the package again, overwriting the existing files";
            d.blockers.push_back(std::to_string(d.relinkedNotLoaded.size()) +
                                 " script(s) or MCM config(s) rewritten by this build are not the copies the game "
                                 "loads (first: " + d.relinkedNotLoaded.front() +
                                 "): another mod's original wins and still names a compiled plugin, so MCM menus and "
                                 "scripts would look for records that are gone. " + how);
        }
    }

    // Compiled plugins still enabled in the plugins.txt the game (or the profile) uses.
    if (!session.install.pluginsFile.empty()) {
        std::unordered_set<std::string> enabled;
        for (const auto& e : parsePluginsTxt(slurp(session.install.pluginsFile)))
            if (e.active)
                enabled.insert(toLower(e.name));
        for (auto pi : c.compiledPlugins) {
            const auto& p = session.plugins[pi];
            if (enabled.count(p.key) && !c.hasArchiveLoader(pi))
                d.stillEnabled.push_back(p.name);
        }
        for (const auto& p : session.plugins)
            if (p.reactivated && !c.isCompiled(p.index) && !enabled.count(p.key))
                d.stillDisabled.push_back(p.name);
        if (!d.stillDisabled.empty())
            d.warnings.push_back(std::to_string(d.stillDisabled.size()) +
                                 " plugin(s) an earlier build compiled stay in the load order with this build but are "
                                 "switched off in " + pathToUtf8(session.install.pluginsFile.filename()) +
                                 " (first: " + d.stillDisabled.front() +
                                 "): enable them (Apply to Game does; they are listed under \"Enable these\" in "
                                 "Multiplexer_DisablePlugins.txt), or the game leaves them out");
        loadOrderAfterSwitch(session, c, parsePluginsTxt(slurp(session.install.pluginsFile)), d);
        if (!d.stillEnabled.empty())
            d.warnings.push_back(std::to_string(d.stillEnabled.size()) +
                                 " compiled plugin(s) are still enabled in " +
                                 pathToUtf8(session.install.pluginsFile.filename()) +
                                 ": the game would load their records twice, once from them and once from the outputs");
    }
    return d;
}

std::string PostCompilation::instructions(const Session& session, const CompilationResult& r, const DeploymentCheck& d)
{
    const auto kind = session.install.config.kind;
    std::string t;
    t += "Fallout 4 Multiplexer Renewed: switching your game over to this build\n";
    t += "======================================================================\n\n";
    t += "Mod manager (from Settings): " + std::string(installKindName(kind)) + "\n";
    t += "Compiled plugins: " + std::to_string(r.included.size()) + " (listed in Multiplexer_DisablePlugins.txt)\n";
    t += "Output plugins: " + std::to_string(r.outputPlugins.size()) + "\n";
    t += "Kept in the load order: " + std::to_string(r.excluded.size() + r.failed.size()) + "\n";
    t += "Active plugins after switching: " + std::to_string(d.fullPluginsAfter) + " full (limit " +
         std::to_string(kMaxFullPlugins) + "), " + std::to_string(d.lightPluginsAfter) + " light\n\n";

    if (!d.blockers.empty()) {
        t += "DO NOT SWITCH OVER YET\n";
        for (const auto& b : d.blockers)
            t += "  - " + b + "\n";
        t += "\n";
    }
    if (!d.relinkedNotLoaded.empty()) {
        t += "Rewritten scripts and MCM configs the game does not load yet (another mod's copy wins)\n";
        for (size_t i = 0; i < d.relinkedNotLoaded.size() && i < 50; ++i)
            t += "  - " + d.relinkedNotLoaded[i] + "\n";
        if (d.relinkedNotLoaded.size() > 50)
            t += "  ... and " + std::to_string(d.relinkedNotLoaded.size() - 50) + " more\n";
        t += "\n";
    }
    if (!d.warnings.empty()) {
        t += "Check first\n";
        for (const auto& w : d.warnings)
            t += "  - " + w + "\n";
        t += "\n";
    }

    // Steps, numbered in one sequence: the manager's own steps, then those every setup shares.
    std::vector<std::string> steps;
    const std::string directMod = directExportMod(session, r);
    if (!directMod.empty() && kind == InstallKind::ModOrganizer2) {
        steps = {"This export is already a mod in Mod Organizer 2's mods folder: \"" + directMod + "\" (no zip to\n"
                 "   install). In Mod Organizer 2, press Refresh (F5) so it lists it, and keep it at the bottom of the left\n"
                 "   pane so it wins every file conflict.",
                 "Close Mod Organizer 2 (it rewrites the profile's plugins.txt and modlist.txt when it closes).",
                 "In Multiplexer, Compilation page: Apply to Game. It enables \"" + directMod + "\" (and turns earlier\n"
                 "   Multiplexer Output mods off), disables the compiled plugins in the profile, enables the outputs at\n"
                 "   the end and keeps the compiled mods' archives loading (backups first). The mods themselves stay\n"
                 "   enabled: their meshes, textures and scripts are still used."};
    } else if (!directMod.empty() && kind == InstallKind::Vortex) {
        steps = {"This export is already a mod in Vortex's staging folder: \"" + directMod + "\" (no zip to install).\n"
                 "   Start Vortex, or if it is open, restart it or press Refresh on its Mods page, so it lists the new mod.",
                 "In Vortex, Mods page: enable \"" + directMod + "\" and disable (or remove) earlier \"Multiplexer\n"
                 "   Output\" mods. Let it win every file conflict (load after all other mods) and Deploy. Do not disable\n"
                 "   the original mods: their files are still used.",
                 "Close Vortex.",
                 "In Multiplexer: Apply to Game. Once the outputs are deployed and Vortex is closed, it disables the\n"
                 "   compiled plugins in plugins.txt, enables the outputs at the end and keeps the compiled mods'\n"
                 "   archives loading (every file backed up first).",
                 "Start Vortex and check its Plugins page: the plugins in Multiplexer_DisablePlugins.txt are disabled\n"
                 "   and the outputs enabled, at the end of the list. Do not enable the compiled plugins again.\n"
                 "   (Without Multiplexer: disable the listed plugins and enable the outputs in Vortex's Plugins page.)"};
    }
    if (steps.empty())
        switch (kind) {
        case InstallKind::ModOrganizer2:
            steps = {"Install the package as a mod: in Mod Organizer 2, Install a new mod from an archive and pick\n"
                     "   \"Multiplexer Output.zip\" (Apply to Game can copy it into MO2's downloads folder first). Keep it at\n"
                     "   the bottom of the left pane so it wins every file conflict. If your output folder is itself a\n"
                     "   folder in MO2's mods folder, Apply to Game can enable that mod for you instead.",
                     "Close Mod Organizer 2 (it rewrites the profile's plugins.txt and modlist.txt when it closes).",
                     "In Multiplexer, Compilation page: Apply to Game. It disables the compiled plugins in the profile,\n"
                     "   enables the outputs at the end and keeps the compiled mods' archives loading (backups first).\n"
                     "   The mods themselves stay enabled: their meshes, textures and scripts are still used."};
            break;
        case InstallKind::Vortex:
            steps = {"In Multiplexer, Compilation page: Apply to Game. With your Vortex downloads folder set (Settings),\n"
                     "   it copies \"Multiplexer Output.zip\" there; or drag the zip onto Vortex's Mods page yourself.",
                     "In Vortex: install and enable the package, let it win every file conflict (load after all other\n"
                     "   mods) and Deploy. Do not disable the original mods: their files are still used.",
                     "Close Vortex.",
                     "In Multiplexer: Apply to Game again. Once the outputs are deployed and Vortex is closed, it disables\n"
                     "   the compiled plugins in plugins.txt, enables the outputs at the end and keeps the compiled mods'\n"
                     "   archives loading (every file backed up first).",
                     "Start Vortex and check its Plugins page: the plugins in Multiplexer_DisablePlugins.txt are disabled\n"
                     "   and the outputs enabled, at the end of the list. Do not enable the compiled plugins again.\n"
                     "   (Without Multiplexer: disable the listed plugins and enable the outputs in Vortex's Plugins page.)"};
            break;
        case InstallKind::Standalone:
            steps = {"Extract \"Multiplexer Output.zip\" into the game folder (its Data folder merges with the game's),\n"
                     "   or copy the contents of this export's Data folder into the game's Data folder.",
                     "In Multiplexer, Compilation page: Apply to Game. After a summary and your confirmation it disables\n"
                     "   the compiled plugins in plugins.txt, enables the outputs at the end and keeps the compiled mods'\n"
                     "   archives loading. Every file is backed up first.",
                     "Optional, in the same step: ghost the compiled plugins (rename Example.esp to Example.esp.ghost) so\n"
                     "   no tool enables them again by accident."};
            break;
        }
    if (!r.diagHelpersZip.empty())
        steps.push_back(std::string("Optional: install \"") + diagnostics::kDiagHelpersZipName + "\" (" +
                        pathToUtf8(r.diagHelpersZip.parent_path()) + ")\n   as its own mod" +
                        (kind == InstallKind::Standalone ? std::string(" or by hand (see its Install.txt)")
                                                         : std::string(" (Apply to Game can copy it into the downloads folder too)")) +
                        ": the Diagnostic\n   Recorder and/or the Load Monitor. They record what the game loads, for "
                        "the reports, and change\n   nothing in the game. Remove the older \"Multiplexer Diagnostic "
                        "Recorder\" and \"Multiplexer Load\n   Monitor\" mods if you installed them: this one replaces them.");
    steps.push_back("Keep the original mods installed: only their plugins are switched off; meshes, textures, archives,\n"
                    "   scripts and sounds are still used.");
    steps.push_back("Start a new game. Saves made before switching refer to the old plugins. Restart the game first if\n"
                    "   you loaded a save in this session: a new game started after loading a save keeps some of it.");
    t += "Steps\n-----\n";
    for (size_t i = 0; i < steps.size(); ++i)
        t += std::to_string(i + 1) + ". " + steps[i] + "\n";
    t += "\n";

    t += "Load order\n----------\n";
    t += "The outputs load after every other plugin, in this order, with the patch last:\n";
    for (const auto& name : r.outputPlugins)
        t += "  " + pathToUtf8(name.filename()) + "\n";
    t += "Leave every other plugin where your mod manager or LOOT sorted it; only the outputs move. The build\n"
         "decided which version of each record wins with the outputs loading last: a plugin loading after them\n"
         "wins again, and can undo what the build merged. Apply to Game puts them at the end of plugins.txt (and\n"
         "loadorder.txt, where there is one) and changes nothing else.\n"
         "In a build with many placed references some outputs are ESM-flagged (load tiers, see the Compilation\n"
         "Report): the game itself loads those before every plain ESP. That is intended: they hold only records\n"
         "that no plain ESP changes, and the game then creates their references only when their cells load.\n";
    switch (kind) {
    case InstallKind::Vortex:
        t += "A later Sort Now (LOOT) in Vortex can move them. Check that they are still last on the Plugins page,\n"
             "or run Apply to Game again; Multiplexer warns about it on its next check.\n\n";
        break;
    case InstallKind::ModOrganizer2:
        t += "A later Sort (LOOT) in Mod Organizer 2 can move them. Check that they are still last in the right pane,\n"
             "or run Apply to Game again; Multiplexer warns about it on its next check.\n\n";
        break;
    case InstallKind::Standalone:
        t += "A LOOT sort can move them: run Apply to Game again afterwards; Multiplexer warns about it on its next\n"
             "check.\n\n";
        break;
    }

    t += "Undoing it\n----------\n";
    t += "- Every file this app changes is backed up beside it as <file>.multiplexer-backup-<date>-<time>; copy a\n"
         "  backup over the file to restore it.\n"
         "- A ghosted plugin is restored by renaming Example.esp.ghost back to Example.esp.\n"
         "- Disable the output plugins and enable the plugins in Multiplexer_DisablePlugins.txt again.\n";
    return t;
}

std::vector<GhostCheck> PostCompilation::ghostChecks(const Session& session, const CompiledOutput& c,
                                                     const CompilationResult& r, const DeploymentCheck& d)
{
    std::vector<GhostCheck> out;
    const auto kind = session.install.config.kind;

    // Masters of plugins that stay in the load order (and of the outputs) must stay loadable.
    std::unordered_map<std::string, std::string> neededBy; // lowercase master -> a plugin needing it
    for (const auto& p : session.plugins) {
        if (!staysActive(p, c))
            continue;
        for (const auto& m : p.header.masters)
            neededBy.emplace(toLower(m.name), p.name);
    }
    for (const auto& op : c.outputs)
        for (const auto& m : op.masterNames)
            neededBy.emplace(toLower(m), op.name);

    std::string global;
    if (kind == InstallKind::ModOrganizer2)
        global = "Mod Organizer 2 keeps disabled plugins switched off; ghosting is not used there";
    else if (!r.success)
        global = "the build did not finish successfully";
    else if (!d.blockers.empty())
        global = d.blockers.front();
    else if (!d.missingOutputs.empty())
        global = "the outputs are not installed in the game's Data folder yet";

    for (auto pi : c.compiledPlugins) {
        const auto& p = session.plugins[pi];
        GhostCheck g;
        g.plugin = p.name;
        g.file = p.path;
        g.ghost = p.path;
        if (!p.ghosted)
            g.ghost += std::string(kGhostSuffix);
        std::error_code ec;
        if (!global.empty())
            g.problem = global;
        else if (!r.compiledSuccessfully(p.name))
            g.problem = "not compiled successfully by this build";
        else if (p.ghosted)
            g.problem = "already ghosted";
        else if (p.generated || p.baseGame || p.creationClub || p.implicit)
            g.problem = "a base game, Creation Club or generated plugin";
        else if (c.hasArchiveLoader(pi))
            g.problem = "replaced by an archive loader of the same name";
        else if (kind == InstallKind::Vortex && session.install.vortexOwners.count(p.key))
            g.problem = "deployed by Vortex (" + session.install.vortexOwners.at(p.key) +
                        "): disable it in Vortex's Plugins page instead, or Vortex would restore it";
        else if (norm(p.path.parent_path()) != norm(session.install.dataPath))
            g.problem = "not directly in the game's Data folder (" + pathToUtf8(p.path.parent_path()) + ")";
        else if (!fs::is_regular_file(p.path, ec))
            g.problem = "the file is missing";
        else if (fs::file_size(p.path, ec) != p.fileSize)
            g.problem = "the file changed since the scan: scan and compile again";
        else if (fs::exists(g.ghost, ec))
            g.problem = pathToUtf8(g.ghost.filename()) + " already exists";
        else if (auto it = neededBy.find(p.key); it != neededBy.end())
            g.problem = "still a master of " + it->second + ", which stays in the load order";
        out.push_back(std::move(g));
    }
    return out;
}

ApplyPlan PostCompilation::planApply(FileTransaction& tx, const Session& session, const CompiledOutput& c,
                                     const CompilationResult& result, const fs::path& recordDirectory, bool ghost)
{
    ApplyOptions o;
    o.ghost = ghost;
    return planApply(tx, session, c, result, recordDirectory, o);
}

ApplyPlan PostCompilation::planApply(FileTransaction& tx, const Session& session, const CompiledOutput& c,
                                     const CompilationResult& result, const fs::path& recordDirectory,
                                     const ApplyOptions& o)
{
    ApplyPlan plan;
    const auto kind = session.install.config.kind;
    const bool enableMod = kind == InstallKind::ModOrganizer2 && !o.enableOutputMod.empty();
    plan.check = check(session, c, result, enableMod ? o.enableOutputMod : std::string());
    if (kind == InstallKind::Vortex && o.switchLoadOrder && o.managerRunning)
        plan.check.blockers.push_back("Vortex is running: close it first. Vortex keeps plugins.txt in step with its "
                                      "Plugins page and would overwrite the change");
    if (kind == InstallKind::ModOrganizer2 && o.switchLoadOrder && o.managerRunning)
        plan.check.blockers.push_back("Mod Organizer 2 is running: close it first. It writes the profile's plugins.txt "
                                      "and modlist.txt when it closes and would overwrite the change");
    plan.ghosts = ghostChecks(session, c, result, plan.check);

    // The package into Vortex's downloads folder: the step that makes the outputs installable.
    if (!o.zipTo.empty()) {
        std::error_code ec;
        if (!result.success)
            plan.zipProblem = "the build did not finish successfully";
        else if (result.zipPath.empty() || !fs::is_regular_file(result.zipPath, ec))
            plan.zipProblem = "Multiplexer Output.zip was not written by this export";
        else if (fs::exists(o.zipTo, ec) && !o.replaceZip)
            plan.zipProblem = pathToUtf8(o.zipTo.filename()) + " is already in the downloads folder";
        else {
            tx.copy(result.zipPath, o.zipTo, "the package, for Vortex to install", o.replaceZip);
            plan.copiesZip = true;
        }
    }
    // The DiagHelpers zip beside it, when asked for: installed the same way, as its own mod.
    if (!o.diagHelpersZipTo.empty()) {
        std::error_code ec;
        if (result.diagHelpersZip.empty() || !fs::is_regular_file(result.diagHelpersZip, ec))
            plan.diagHelpersZipProblem = "this export did not prepare the DiagHelpers (Settings: Diagnostic Recorder "
                                         "or Load Monitor, then export again)";
        else {
            tx.copy(result.diagHelpersZip, o.diagHelpersZipTo, "Multiplexer DiagHelpers, for the mod manager to install",
                    fs::exists(o.diagHelpersZipTo, ec));
            plan.copiesDiagHelpersZip = true;
        }
    }
    // The load order as it is now against the one scanned: Apply writes the scanned order and states, so a
    // change made since (a plugin enabled or disabled, a re-sort) would be undone. Unless the change is this
    // app's own last Apply, or Apply would not touch the file, it waits for a scan.
    if (o.switchLoadOrder && !session.install.pluginsFile.empty()) {
        const auto& pluginsTxt = session.install.pluginsFile;
        const auto loadOrderTxt = pluginsTxt.parent_path() / "loadorder.txt";
        // What Apply sets anyway is left out of the comparison: this app's outputs (this build's, earlier ones'
        // and Master Redirection's copies) and whether the plugins this build compiles are enabled.
        std::unordered_set<std::string> ours, switched;
        for (const auto& op : c.outputs)
            ours.insert(toLower(op.name));
        for (const auto& rp : c.redirected)
            ours.insert(toLower(rp.name));
        for (const auto& p : session.plugins) {
            if (p.generated)
                ours.insert(p.key);
            if (c.isCompiled(p.index) && !c.hasArchiveLoader(p.index))
                switched.insert(p.key);
        }
        auto userPart = [&](const std::vector<std::string>& lines) {
            std::vector<std::string> out;
            for (const auto& l : lines) {
                const bool on = !l.empty() && l[0] == '*';
                const std::string name = on ? l.substr(1) : l;
                if (!ours.count(name))
                    out.push_back(switched.count(name) ? name : l);
            }
            return out;
        };
        std::vector<std::string> changed;
        for (const auto& [file, flags, atScan] :
             {std::tuple{pluginsTxt, true, &session.install.pluginsTxtAtScan},
              std::tuple{loadOrderTxt, false, &session.install.loadOrderTxtAtScan}}) {
            std::error_code ec;
            if (!fs::exists(file, ec))
                continue;
            const std::string text = slurp(file);
            const auto now = userPart(loadOrderLines(text, flags));
            const auto then = userPart(*atScan);
            if (now == then || switch_back::leftByLatestApply(recordDirectory, file) ||
                Exporter::updatedLoadOrderFile(session, c, text, flags) == text)
                continue;
            for (auto& ch : loadOrderChanges(then, now))
                changed.push_back(pathToUtf8(file.filename()) + ": " + ch);
        }
        std::vector<std::string> keptOff;
        for (const auto& name : session.install.config.keepSwitchedOff)
            if (const auto* p = session.findPlugin(name); p && p->active && !c.isCompiled(p->index))
                keptOff.push_back(p->name);
        if (!keptOff.empty())
            plan.check.blockers.push_back(
                join(keptOff, ", ") + (keptOff.size() == 1 ? " is" : " are") +
                " set to stay switched off, but this build was made with " + (keptOff.size() == 1 ? "it" : "them") +
                " in the load order (other plugins or the outputs may need " + (keptOff.size() == 1 ? "it" : "them") +
                "). Run an Update Build first; it leaves " + (keptOff.size() == 1 ? "it" : "them") + " out");
        if (!changed.empty())
            plan.check.blockers.push_back(
                "Your load order changed since the scan (" + join(changed, "; ") +
                "). Applying now would undo that. Scan again (the build reopens, if it still fits) and Apply then: "
                "your changes are kept");
    }
    if (!plan.check.blockers.empty())
        return plan; // nothing else is planned: the caller shows the blockers

    // The load order: the MO2 profile, or the plugins.txt the game reads (Standalone, and Vortex
    // while it is closed: Vortex reads plugins.txt back when it starts).
    if (enableMod) {
        // The new export's mod on; earlier exports' mods off (their folders stay as they are).
        const std::string keep = o.enableOutputMod;
        mo2::planEnableMod(tx, session.install.profilePath, o.enableOutputMod, [keep](const std::string& mod) {
            return output::isRunName(mod) && !iequals(mod, keep);
        });
        plan.enablesMod = true;
    }
    if (o.switchLoadOrder && !session.install.pluginsFile.empty()) {
        Exporter::planProfile(tx, session, c, session.install.pluginsFile);
        plan.writesLoadOrder = true;
    }
    // The record of archives added to the INI is kept beside the exports, never inside one: a finished
    // export is never changed (its instructions were written when it was exported).
    Exporter::planArchiveIni(tx, session, c, recordDirectory);
    if (o.ghost && kind != InstallKind::ModOrganizer2) {
        planGhosting(tx, plan.ghosts);
        for (const auto& g : plan.ghosts)
            plan.ghosted += g.ok() ? 1 : 0;
    }
    return plan;
}

void PostCompilation::planGhosting(FileTransaction& tx, const std::vector<GhostCheck>& checks)
{
    for (const auto& g : checks)
        if (g.ok())
            tx.rename(g.file, g.ghost, "ghost " + g.plugin + " (compiled into the outputs)");
}

} // namespace fo4mx
