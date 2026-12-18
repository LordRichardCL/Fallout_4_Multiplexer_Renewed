#pragma once

#include "engine/Session.hpp"
#include "util/Progress.hpp"

namespace fo4mx {

struct ScanOptions {
    unsigned threads = 0; // 0 = automatic
    // Also read inactive plugins, apart from the load order, to say what each would bring if enabled
    // (InactivePreview). Never changes what is scanned for the build.
    bool previewInactive = false;
    bool operator==(const ScanOptions&) const = default;
};

// Stage 1: discovers plugins in the virtual Data folder, determines the load
// order, resolves masters and indexes every record of every active plugin.
class PluginScanner {
public:
    static void scan(Session& session, const ScanOptions& options = {}, ProgressSink& progress = nullProgress());

    // Builds plugin entries, load order and master links from headers only.
    static void discoverPlugins(Session& session, ProgressSink& progress = nullProgress());
    // Listed in plugins.txt or loadorder.txt, switched off, and readable: what PluginSources::AllListed
    // adds as a source (not a ghosted file, an output of a build, or a plugin the game loads implicitly).
    static bool switchedOffInList(const PluginInfo& p);
    // The plugins that option concerns in a scanned session (included or not), by name in load order.
    static std::vector<std::string> switchedOffPlugins(const Session& session);
    // Plugins the last build compiled that are switched off now (read as sources unless PluginSources::EnabledOnly
    // or kept switched off): what a build of enabled plugins only leaves out. By name in load order.
    static std::vector<std::string> compiledAndSwitchedOff(const Session& session);
    // Indexes records of all active plugins and groups them by FormKey.
    static void indexRecords(Session& session, const ScanOptions& options, ProgressSink& progress = nullProgress());
};

} // namespace fo4mx
