#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

namespace fo4mx {

class Session;

// Medium plugins, as in Starfield, in Fallout 4: MediumMasters.dll (Nexus Mods, Fallout 4 mod 113060), an optional
// F4SE plugin for 1.10.163 only. A plugin with the medium flag then takes no full slot: up to 256 of them share the
// last one, FD, with FormIDs FD <medium index> <object ID up to FFFF>, and every full plugin after one gets a lower
// number than without the DLL. At least one medium plugin leaves 253 full ones (00..FC).
// What makes a plugin medium, as the DLL (1.0.0 beta 13) decides it: header flags & 0x600 == 0x400 (medium, not
// light), not an .esl, a next object ID up to 010000, and among the first 256 such plugins in the load order. Any
// other, and every one without the DLL, loads as an ordinary full plugin.
inline constexpr const char* kMediumPluginsDll = "MediumMasters.dll";
inline constexpr uint32_t kMediumMaxObjectId = 0xFFFF;
inline constexpr size_t kMediumLimit = 256;

// Finds the DLL, and sets PluginInfo::medium and kind for the plugins the game loads as medium; the others with the
// flag go to Session::mediumAsFull with the reason. Needs the load order.
void markMediumPlugins(Session& session);

// The active plugins with the medium flag that the game loads as full ones, and why; empty when there are none.
std::string mediumWarning(const Session& session);

} // namespace fo4mx
