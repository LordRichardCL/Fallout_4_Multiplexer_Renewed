#pragma once

#include "engine/ConflictEngine.hpp"
#include "engine/Session.hpp"

#include <string>
#include <vector>

namespace fo4mx {

// A plugin that adds no records and none of whose changes reach the game: each of its records is a copy of
// the version it was made from, or replaced by a later plugin that itself changes the record. Switching it
// off frees a slot without changing a record in the game, unless something else needs the plugin (`needed`).
struct RedundantPlugin {
    PluginIndex plugin = kInvalidPlugin;
    size_t identical = 0;  // records that are copies of the original
    size_t overridden = 0; // records later plugins replace
    size_t undoes = 0;     // copies that put the original back over another mod's change: off, that change returns
    std::vector<std::string> needed;   // why it cannot simply be switched off
    std::vector<PluginIndex> together; // redundant plugins that need it: switch them off with it
    bool canSwitchOff() const { return needed.empty(); }
};

// In load order. Needs the conflict analysis: without it, nothing is claimed.
std::vector<RedundantPlugin> redundantPlugins(const Session& session, const ConflictReport* conflicts);

// "All 12 of its records are replaced by later plugins." and so on.
std::string describeRedundant(const RedundantPlugin& r);
// What to do about it, with what needs it or goes off with it.
std::string redundantAction(const Session& session, const RedundantPlugin& r);
// "3 plugins can be switched off, freeing 2 full and 1 light slots." (empty: none).
std::string redundantTotal(const Session& session, const std::vector<RedundantPlugin>& list);

} // namespace fo4mx
