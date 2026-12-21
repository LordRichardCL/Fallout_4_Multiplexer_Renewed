#pragma once

#include <string>
#include <vector>

namespace fo4mx {

class Session;
class FileTransaction;
namespace diagnostics {
struct SaveGameInfo;
}

// Switching chosen plugins off (or back on) in the load order the game reads: plugins.txt, or the Mod Organizer 2
// profile's. Only the "*" in front of their names changes; every other byte of the file stays as it is.

// The file's text with `names` enabled or disabled. `changed` (optional): the ones that were not so already.
std::string setPluginsEnabled(const std::string& text, const std::vector<std::string>& names, bool on,
                              std::vector<std::string>* changed = nullptr);
// The plugins enabled in it, lowercase.
std::vector<std::string> enabledPlugins(const std::string& text);

struct PluginSwitchPlan {
    std::vector<std::string> changed;  // the plugins whose state changes
    std::vector<std::string> problems; // why nothing is planned (the game would not start, or the scan is old)
};

// Plans it into `tx`, checked against the file as it is now, not as scanned. Off: refused while a plugin that
// stays on (one of this app's outputs too) has one of them as a master, or a plugin was enabled since the scan.
// On: refused while a master of theirs is off or missing.
PluginSwitchPlan planPluginSwitch(FileTransaction& tx, const Session& session, const std::vector<std::string>& names,
                                  bool on);

// What switching `names` off means for this save, in a sentence or two: whether it was made with any of them.
std::string saveSwitchNote(const diagnostics::SaveGameInfo& save, const std::vector<std::string>& names);

} // namespace fo4mx
