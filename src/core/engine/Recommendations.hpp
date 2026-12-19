#pragma once

#include "engine/ConflictEngine.hpp"
#include "engine/Session.hpp"

#include <string>
#include <vector>

namespace fo4mx {

// What to look at in a load order before compiling it, in plain words, from the scan and the conflict
// analysis alone (rules, not guesses about what a mod is for). Each one names the plugins and what to do.
enum class RecommendationKind : uint8_t {
    MasterLoadsLater,  // a master loads after a plugin that needs it
    MissingMaster,     // a master that is not installed or not enabled
    NothingWins,       // a plugin none of whose changed records reach the game
    OnlyIdentical,     // every record identical to the version it overrides; loading last, it undoes others
    OverlappingPatches, // two patches for the same mods that change the same records
    Overwrites,        // a plugin that loses many changes to a later one not made for it
};
const char* recommendationKindName(RecommendationKind k);

struct Recommendation {
    RecommendationKind kind = RecommendationKind::Overwrites;
    int severity = 1; // 3: the game may not start or crash; 2: a mod does not work as installed; 1: worth a look
    std::string title;  // one line
    std::string detail; // what was found, with numbers
    std::string action; // what to do
    std::vector<PluginIndex> plugins;
    size_t records = 0;
};

struct RecommendationOptions {
    size_t maxOverwrites = 8;      // the pairs with the most overwritten records
    size_t minOverwriteRecords = 5; // fewer records than this between two plugins is not worth a line
    size_t maxPerKind = 25;
};

// Most serious first. `conflicts` may be null (only the load order rules then).
std::vector<Recommendation> recommend(const Session& session, const ConflictReport* conflicts,
                                      const RecommendationOptions& options = {});
std::string formatRecommendations(const std::vector<Recommendation>& list);

} // namespace fo4mx
