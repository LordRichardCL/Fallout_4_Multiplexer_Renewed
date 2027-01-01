#include "engine/MediumPlugins.hpp"

#include "engine/Session.hpp"
#include "util/Text.hpp"
#include "vfs/GameInstall.hpp"

#include <algorithm>
#include <map>
#include <vector>

namespace fo4mx {

void markMediumPlugins(Session& session)
{
    session.medium = {};
    session.mediumAsFull.clear();
    if (const auto* dll = session.vfs.find(toLower(std::string("F4SE\\Plugins\\") + kMediumPluginsDll))) {
        session.medium.installed = true;
        session.medium.source = session.vfs.winnerName(*dll);
    }
    // The DLL checks the game's version itself. Unknown to the app: the version chosen in Settings.
    const auto& version = session.install.gameVersion;
    const bool versionKnown = runtimeOfGameVersion(version).has_value(); // "unknown" when it could not be read
    session.medium.works = session.medium.installed &&
                           (versionKnown ? version.rfind("1.10.163", 0) == 0
                                         : session.install.config.runtime == RuntimeProfile::OldGen_1_10_163);
    size_t inGame = 0;
    auto mark = [&](PluginInfo& p) {
        p.medium = false;
        if (!p.header.isMediumFlagged() || p.isLight())
            return;
        // Read as a source only, or switched off: the game does not load it.
        const bool loads = p.active && !p.reactivated && !p.generated;
        std::string why;
        if (!session.medium.installed)
            why = std::string(kMediumPluginsDll) + " is not installed";
        else if (!session.medium.works)
            why = std::string(kMediumPluginsDll) + " works with Fallout 4 1.10.163 only" +
                  (versionKnown ? ", and the game is " + version : std::string());
        else if ((p.header.nextObjectId & 0xFFFFFF) > kMediumMaxObjectId + 1)
            why = "its header's next object ID is above 010000 (run the mod's FO4Edit script on it again)";
        else if (loads && inGame >= kMediumLimit)
            why = "there are more than " + std::to_string(kMediumLimit) + " medium plugins";
        if (!why.empty()) {
            if (loads)
                session.mediumAsFull.emplace_back(p.index, std::move(why));
            return;
        }
        p.medium = true;
        p.kind = iendsWith(p.name, ".esm") ? PluginKind::MediumESM : PluginKind::MediumESP;
        inGame += loads;
    };
    for (auto pi : session.loadOrder)
        mark(session.plugins[pi]);
    for (auto& p : session.plugins)
        if (!p.active)
            mark(p);
}

std::string mediumWarning(const Session& session)
{
    std::map<std::string, std::vector<std::string>> byReason;
    for (const auto& [plugin, why] : session.mediumAsFull)
        byReason[why].push_back(session.pluginName(plugin));
    std::string text;
    for (const auto& [why, names] : byReason) {
        const size_t shown = std::min<size_t>(names.size(), 5);
        text += (text.empty() ? "" : " ") + std::to_string(names.size()) +
                (names.size() == 1 ? " plugin is marked medium but loads as a full plugin: "
                                   : " plugins are marked medium but load as full plugins: ") +
                why + " (" + join(std::vector<std::string>(names.begin(), names.begin() + static_cast<std::ptrdiff_t>(shown)), ", ") +
                (names.size() > shown ? ", ..." : "") + ").";
    }
    if (!text.empty())
        text += " A save made while they were medium loses their records.";
    return text;
}

} // namespace fo4mx
