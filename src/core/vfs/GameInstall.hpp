#pragma once

#include "esp/RecordDefinitions.hpp"
#include "util/IniFile.hpp"
#include "vfs/VirtualFileSystem.hpp"

#include <filesystem>
#include <string>
#include <unordered_map>
#include <vector>

namespace fo4mx {

enum class InstallKind : uint8_t { ModOrganizer2, Vortex, Standalone };
const char* installKindName(InstallKind k);

struct InstallConfig {
    InstallKind kind = InstallKind::Standalone;
    std::filesystem::path gamePath;     // Fallout 4 folder (contains Fallout4.exe and Data)
    std::filesystem::path mo2Path;      // MO2 instance folder (contains ModOrganizer.ini)
    std::string mo2Profile;             // empty = MO2's selected profile
    std::filesystem::path pluginsFile;  // optional plugins.txt override
    std::filesystem::path iniDirectory; // optional "My Games/Fallout4" override
    std::string language = "en";
    RuntimeProfile runtime = RuntimeProfile::OldGen_1_10_163;
    // Vortex: its downloads folder for this game ("...\downloads\fallout4"), where Apply to Game
    // can copy the package for Vortex to install. Empty: not set.
    std::filesystem::path vortexDownloads;
    // Vortex: its staging folder for Fallout 4 (Vortex: Settings > Mods > Mod Staging Folder), where every
    // installed mod has its own folder. Empty: the one Vortex's last deployment names (vortex.deployment.json).
    std::filesystem::path vortexStaging;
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

    // Archives the engine loads from INI settings, in load order.
    std::vector<std::string> iniArchives() const;
    size_t enabledModCount() const;
};

// Names of the plugins that are always loaded by Fallout 4 (base game + DLC).
const std::vector<std::string>& basePlugins();
bool isBaseGamePlugin(std::string_view name);

// Reads the mod manager / game configuration. Throws on unusable configuration.
ResolvedInstall resolveInstall(const InstallConfig& config);

// Adds the Data folder and (for MO2) all enabled mods + overwrite to the VFS, then scans.
void populateVfs(const ResolvedInstall& install, VirtualFileSystem& vfs, ProgressSink& progress = nullProgress());

// Mod Organizer 2 instances for Fallout 4 on this PC: global instances in
// %LOCALAPPDATA%\ModOrganizer\<name>, whose ModOrganizer.ini names Fallout 4. A portable instance
// is wherever the user installed MO2 and cannot be found this way. Never chosen between: the user picks.
std::vector<std::filesystem::path> findMo2Instances();

// Parses a plugins.txt (asterisk format). Lines without '*' are inactive.
std::vector<PluginListEntry> parsePluginsTxt(const std::string& text);

} // namespace fo4mx
