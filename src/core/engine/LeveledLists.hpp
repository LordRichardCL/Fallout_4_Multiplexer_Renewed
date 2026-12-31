#pragma once

#include "engine/FieldModel.hpp"

#include <string>
#include <vector>

namespace fo4mx {

// A leveled item or NPC list with more entries than the game can read (kMaxLeveledEntries), as a shorter list
// that names sub-lists holding the rest. Read in the decompiled game (1.10.163, TESLeveledList's
// CalculateCurrentForm and CalculateCurrentFormList):
// - A list normally gives one entry: every entry of the levels in question is as likely as any other, and an
//   entry that is a leveled list is then asked in turn, with the player's level. So the entries of one level
//   go into a sub-list that several entries of the main list name: as many as keep that level's share.
// - A "Use All" list gives every entry up to the player's level, in order: the last ones go into sub-lists
//   that are "Use All" too, each named once.
// Conditions (COED), counts and chances stay with their entry.
struct LeveledSplit {
    struct SubList {
        uint16_t level = 0;          // of the main list's entries that name it
        std::vector<ListItem> items; // up to kMaxLeveledEntries
    };
    struct Slot {
        int subList = -1; // index into subLists, or -1: `item` as it was
        ListItem item;
    };
    std::vector<Slot> slots; // the main list, in level order
    std::vector<SubList> subLists;
    bool useAll = false;
};

// The main list's length: room is left for what is added while the game runs (scripts, RobCo Patcher: it adds
// nothing to a list that has 255 entries).
inline constexpr size_t kSplitListSlots = 200;

// The record's leveled list if it has more entries than the game can read, else null.
const Field* longLeveledList(const FieldSet& record);
// Whether a list of this type can be split: item and NPC lists (not spell lists, which the game reads in
// another way), with fewer levels than the main list has places.
bool canSplitLeveledList(Signature type, const Field& list);
// `record`'s list split; canSplitLeveledList must hold for it.
LeveledSplit splitLeveledList(const FieldSet& record);

// The record of split.subLists[i]: `record` with nothing but its size, its type's basics and those entries.
FieldSet subListRecord(const FieldSet& record, const LeveledSplit& split, size_t i, FormKey key);
std::string subListEditorId(const std::string& listEditorId, const LeveledSplit& split, size_t i);
// `record`'s entries replaced by the split's, the sub-lists named by their keys.
void useSplit(FieldSet& record, const LeveledSplit& split, const std::vector<FormKey>& keys);

} // namespace fo4mx
