#pragma once

#include "esp/RecordDefinitions.hpp"
#include "util/IniFile.hpp"
#include "vfs/VirtualFileSystem.hpp"

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace fo4mx {

enum class InstallKind : uint8_t { ModOrganizer2, Vortex, Standalone };
const char* installKindName(InstallKind k);

// Which plugins a build reads as sources. Earlier builds' outputs (generated plugins) are never sources.
enum class PluginSources : uint8_t {
    // The enabled plugins, and those the last build compiled (switched off since, as Apply to Game leaves them).
    EnabledAndCompiled,
    // Every plugin listed in plugins.txt (or loadorder.txt), switched off or not, and those the last build
    // compiled (not ghosted ones, or those kept switched off).
    AllListed,
    // Only the plugins enabled now: those the last build compiled and switched off are left out, so what they
    // held is missing from the build (unless enabled again).
    EnabledOnly,
};
const char* pluginSourcesName(PluginSources s);

struct InstallConfig {
    InstallKind kind = InstallKind::Standalone;
    std::filesystem::path gamePath;     // Fallout 4 folder (contains Fallout4.exe and Data)
    std::filesystem::path mo2Path;      // MO2 instance folder (contains ModOrganizer.ini)
    std::string mo2Profile;             // empty = MO2's selected profile
    std::filesystem::path pluginsFile;  // optional plugins.txt override
    std::filesystem::path iniDirectory; // optional "My Games/Fallout4" override
    std::string language = "en"; // used when the game's INIs name none (ResolvedInstall::gameLanguage)
    RuntimeProfile runtime = RuntimeProfile::OldGen_1_10_163;
    // Vortex: its downloads folder for this game ("...\downloads\fallout4"), where Apply to Game
    // can copy the package for Vortex to install. Empty: not set.
    std::filesystem::path vortexDownloads;
    // Vortex: its staging folder for Fallout 4 (Vortex: Settings > Mods > Mod Staging Folder), where every
    // installed mod has its own folder. Empty: the one Vortex's last deployment names (vortex.deployment.json).
    std::filesystem::path vortexStaging;
    // Plugins an earlier build compiled that the user keeps switched off: not read as sources again, and Apply to
    // Game leaves them off (otherwise a plugin a build switched off is switched back on when it no longer compiles).
    std::vector<std::string> keepSwitchedOff;
    // Which plugins a build reads as sources.
    PluginSources sources = PluginSources::EnabledAndCompiled;
    bool operator==(const InstallConfig&) const = default;
};

struct ModInfo {
    std::string name;
    std::filesystem::path path;
    int32_t priority = 0;
    bool enabled = true;
};

struct PluginListEntry {
    std::string name;
    bool active = false;
    bool implicit = false; // always loaded by the engine (base game, DLC, Creation Club)
    // Listed under its ghost file name ("Example.esp.ghost", as Vortex lists a ghosted plugin); `name` is the
    // plugin's own name ("Example.esp").
    bool ghostListed = false;
};

struct ResolvedInstall {
    InstallConfig config;
    std::filesystem::path gamePath;
    std::filesystem::path dataPath;
    std::filesystem::path profilePath;   // MO2 profile folder
    std::filesystem::path modsPath;      // MO2 mods folder
    std::filesystem::path overwritePath; // MO2 overwrite folder
    std::filesystem::path downloadsPath; // MO2 downloads folder (download_directory)
    std::filesystem::path pluginsFile;   // plugins.txt actually used
    std::filesystem::path iniDirectory;  // folder whose Fallout4*.ini were read
    std::vector<ModInfo> mods;           // enabled + disabled, ascending priority
    std::vector<PluginListEntry> plugins; // recorded load order (implicit plugins first)
    std::vector<std::string> creationClub;
    IniFile ini;
    std::string gameVersion;
    std::unordered_map<std::string, std::string> vortexOwners; // normalised path -> Vortex mod
    // Vortex's staging folder (the one set up, else vortex.deployment.json "stagingPath"): every installed
    // mod's own files, also those that lose a conflict and are therefore not in the Data folder.
    std::filesystem::path vortexStaging;
    std::vector<std::string> warnings;
    // The load order files as read: plugins.txt, and the loadorder.txt beside it (Mod Organizer 2, Vortex;
    // empty when there is none), each as "<name>" / "*<name>" per plugin line, lowercase, ".ghost" taken off.
    // Apply to Game compares them with the files as they are then, so changes made since are not overwritten.
    std::vector<std::string> pluginsTxtAtScan;
    std::vector<std::string> loadOrderTxtAtScan;

    // Archives the engine loads from INI settings, in load order.
    std::vector<std::string> iniArchives() const;
    // The game's language ("en", "de"...), lowercase, for voice archives and string tables: sLanguage in the
    // game's INIs, or, when they do not say, the language chosen in Settings.
    std::string gameLanguage() const;
    size_t enabledModCount() const;
};

// Names of the plugins that are always loaded by Fallout 4 (base game + DLC).
const std::vector<std::string>& basePlugins();
bool isBaseGamePlugin(std::string_view name);

// Reads the mod manager / game configuration. Throws on unusable configuration.
// The runtime a Fallout4.exe version belongs to: Old Gen up to 1.10.163, Next Gen from 1.10.980 (and 1.11.x);
// nullopt when the version is unknown or not a version.
std::optional<RuntimeProfile> runtimeOfGameVersion(std::string_view version);
// What to say when the runtime chosen in Settings does not match the game found (empty when it does, or the
// version is unknown).
std::string runtimeMismatch(RuntimeProfile chosen, std::string_view gameVersion);

ResolvedInstall resolveInstall(const InstallConfig& config);

// Adds the Data folder and (for MO2) all enabled mods + overwrite to the VFS, then scans.
void populateVfs(const ResolvedInstall& install, VirtualFileSystem& vfs, ProgressSink& progress = nullProgress());

// Mod Organizer 2 instances for Fallout 4 on this PC: global instances in
// %LOCALAPPDATA%\ModOrganizer\<name>, whose ModOrganizer.ini names Fallout 4. A portable instance
// is wherever the user installed MO2 and cannot be found this way. Never chosen between: the user picks.
std::vector<std::filesystem::path> findMo2Instances();

// Parses a plugins.txt (asterisk format). Lines without '*' are inactive. A line naming a ghost file
// ("Example.esp.ghost") is that plugin ("Example.esp"), with `ghostListed` set.
std::vector<PluginListEntry> parsePluginsTxt(const std::string& text);
// A plugin line's plugin name: "Example.esp.ghost" -> "Example.esp"; any other name as it is.
std::string withoutGhostSuffix(std::string name);
// The plugin lines of a plugins.txt or loadorder.txt, for comparing two versions of it: "<name>" or "*<name>"
// (with `flags`: plugins.txt), lowercase, without ".ghost"; comments and empty lines left out.
std::vector<std::string> loadOrderLines(const std::string& text, bool flags);

} // namespace fo4mx
