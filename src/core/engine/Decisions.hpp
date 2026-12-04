#pragma once

#include "engine/PatchPlan.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace fo4mx {

// Multiplexer_Decisions.json: the choices a user made for a load order, in a file to keep, share or apply to
// another install. Written into every export beside Multiplexer_Build.json (what the build was made with) and
// exported or imported on demand.
//  - resolutions: which plugin wins a record ("Plugin.esp" + object ID of the defining plugin, as the
//    Conflicts page and `fo4mx resolve` set them);
//  - plan: the compatibility patch plan's choices per record and change (carry or keep);
//  - excludedPlugins: the plugins left out of the build, for reference (Settings keeps them; not imported).
// Keyed by plugin names and object IDs, never load order positions, so a file applies to another load order
// holding the same plugins; choices naming plugins it does not have are kept and reported, not dropped.
struct ResolutionChoice {
    std::string origin;   // the plugin that defines the record
    uint32_t objectId = 0;
    std::string winner;   // the plugin chosen to win it
    bool operator==(const ResolutionChoice&) const = default;
};

struct DecisionsFile {
    static constexpr const char* kFile = "Multiplexer_Decisions.json";
    static constexpr int kFormat = 1;
    std::string app; // the app version that wrote it
    std::vector<ResolutionChoice> resolutions;
    PlanDecisions plan;
    std::vector<std::string> excludedPlugins;

    std::string toJson() const;
    // Throws std::runtime_error when the text is not a decisions file this app reads.
    static DecisionsFile fromJson(std::string_view text);
};

struct DecisionsImport {
    size_t resolutionsAdded = 0, resolutionsChanged = 0, resolutionsSame = 0;
    size_t planAdded = 0, planChanged = 0, planSame = 0;
    std::vector<std::string> unknownPlugins; // named by a choice but not in this load order (sorted, unique)
    std::string summary() const;
};

} // namespace fo4mx
