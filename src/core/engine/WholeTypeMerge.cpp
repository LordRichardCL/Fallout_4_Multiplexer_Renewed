#include "engine/WholeTypeMerge.hpp"

namespace fo4mx {

const std::vector<WholeTypeMerge>& wholeTypeMerges()
{
    static const std::vector<WholeTypeMerge> kTypes = {
        {Signature("NPC_"),
         "NPCs: factions, perks, inventory, spells, packages, keywords and stats merge; the appearance (race, "
         "head parts, hair, face morphs, tints, skin, weight) comes whole from the last plugin that changed it",
         {{Signature("RNAM"), Signature("WNAM"), Signature("PNAM"), Signature("HCLF"), Signature("BCLF"),
           Signature("NAM6"), Signature("NAM7"), Signature("NAM4"), Signature("MWGT"), Signature("FTST"),
           Signature("QNAM"), Signature("MSDK"), Signature("MSDV"), Signature("TETI"), Signature("TEND"),
           Signature("MRSV"), Signature("FMRI"), Signature("FMRS"), Signature("FMIN")}}},
        {Signature("LVSP"), "Leveled spells: entries added and removed by different plugins merge, as for items",
         {}},
        {Signature("LCTN"),
         "Locations: keywords, persistent and unique references, parent location, music and names merge", {}},
        {Signature("ECZN"), "Encounter zones: levels, flags, owner and location merge", {}},
        {Signature("CLAS"), "Classes: name, description and stat weights merge", {}},
        {Signature("CSTY"), "Combat styles: the separate groups of combat settings merge", {}},
    };
    return kTypes;
}

const WholeTypeMerge* wholeTypeMerge(Signature type)
{
    for (const auto& t : wholeTypeMerges())
        if (t.type == type)
            return &t;
    return nullptr;
}

std::string wholeTypeMergeList()
{
    std::string s;
    for (const auto& t : wholeTypeMerges())
        s += (s.empty() ? "" : ", ") + t.type.str();
    return s;
}

} // namespace fo4mx
