#pragma once

#include "esp/Signature.hpp"

#include <string>
#include <vector>

namespace fo4mx {

// Record types compiled with the winning version taken whole that can have their compatible changes
// merged when the user asks for it (experimental, off by default): "Merge compatible changes in whole-record
// types". Each was checked for what has to stay together: a unit is a group of subrecords that always comes
// from one plugin's version (an NPC's appearance, so it matches the FaceGen files made from that version).
// Quests, races, packages and cells are not on the list: their parts depend on each other in ways the
// field layout does not show (a quest's script fragments and its stages), or cells already have their own
// configuration merge.
struct WholeTypeMerge {
    Signature type;
    std::string what; // shown in Settings and the reports
    std::vector<std::vector<Signature>> units;
};

const std::vector<WholeTypeMerge>& wholeTypeMerges();
const WholeTypeMerge* wholeTypeMerge(Signature type);
// "NPC_ (Non-Player Character), LVSP (...)": the list for display.
std::string wholeTypeMergeList();

} // namespace fo4mx
