#pragma once

#include <cstdint>
#include <filesystem>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace fo4mx {
struct BuildComparison;
}

namespace fo4mx::diagnostics {

// A Fallout 4 save (.fos): its header and the plugins it was made with. Saves hold records by FormID, and a
// FormID names its plugin by that plugin's place in this list, so the list says which plugins a save needs.
struct SaveGameInfo {
    uint32_t version = 0;
    uint32_t saveNumber = 0;
    std::string player;
    uint32_t level = 0;
    std::string location;
    std::string playTime;
    uint8_t formVersion = 0;
    std::string gameVersion;
    int64_t savedAt = 0;                   // when it was saved (Unix seconds, from the header; 0: unknown)
    std::vector<std::string> plugins;      // full plugins, in load order
    std::vector<std::string> lightPlugins; // light (ESL) plugins, in load order; medium ones after them
    bool mediumPlugins = false;            // made with medium plugins (<save>.fos.mm of MediumMasters.dll is beside it)
};

// Throws std::runtime_error when the file is not a Fallout 4 save or is damaged.
SaveGameInfo readSaveGame(const std::filesystem::path& file);
SaveGameInfo parseSaveGame(const std::vector<uint8_t>& bytes);

// The save against the load order it would be loaded with: now, or after switching to the next build.
struct SaveCheckInput {
    std::vector<std::string> loadOrder;    // plugins that will load with their records
    std::vector<std::string> compiledAway; // plugins the next build compiles (their records get new FormIDs)
    std::set<std::string> outputs;         // this app's output plugins (earlier builds' and the next one's)
    // Plugins an earlier build compiled. A save made with that build (it lists its outputs) holds their records
    // under the outputs' FormIDs; their names in it are that build's archive loaders, which hold no records.
    std::set<std::string> compiledBefore;
    const BuildComparison* comparison = nullptr; // the next build against the previous one, when compiled
    bool nextBuild = false;                // compared with the next build (else with the load order now)
    // The build the game loads now: its output plugins in the load order, and when the newest of them was
    // written. A save made before that, or naming outputs this build has not, was made with an earlier build.
    std::set<std::string> outputsInGame;
    int64_t buildInGameSince = 0;
};

struct SaveCheck {
    std::vector<std::string> missing;      // in the save, not loading: what the save holds of them is lost
    std::vector<std::string> compiledAway; // in the save, compiled by the next build: lost under their FormIDs
    std::vector<std::string> added;        // loading, not in the save (new to it: usually fine)
    std::vector<std::string> outputsInSave;
    // Records of the previous build that the next one moves, renumbers or drops, in the outputs the save lists
    // (an output the save does not list holds nothing of it), and the same by the plugin they come from, most first.
    size_t recordsChanged = 0;
    std::vector<std::pair<std::string, size_t>> lossByPlugin;
    // Made with an earlier build than the one the game loads now: its records were renumbered or moved, so
    // the save holds them under FormIDs that now name other records (or none).
    bool earlierBuild = false;
    std::vector<std::string> outputsGone; // outputs in the save that the build in the game does not have
    bool safe = true;
};

SaveCheck checkSave(const SaveGameInfo& save, const SaveCheckInput& input);
std::string formatSaveCheck(const SaveGameInfo& save, const SaveCheck& check, bool nextBuild);
// One line on what the save loses by plugin ("Nora, level 45 uses 9 plugins that lose 12,400 records:
// TheSewers.esm (8,100), ..."); empty when it loses no records.
std::string formatSaveLoss(const SaveGameInfo& save, const SaveCheck& check, size_t shown = 5);

// The newest .fos in `folder` (default: Documents\My Games\Fallout4\Saves).
std::filesystem::path newestSave(const std::filesystem::path& folder = {});
// A save by the name the game logs it under ("Save2_Commonwealth", with or without ".fos") in `folder`
// (default: Documents\My Games\Fallout4\Saves); empty when it is not there.
std::filesystem::path findSave(const std::string& name, const std::filesystem::path& folder = {});

} // namespace fo4mx::diagnostics
