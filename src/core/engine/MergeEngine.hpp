#pragma once

#include "engine/FieldModel.hpp"

#include <string>
#include <vector>

namespace fo4mx {

enum class CellStatus : uint8_t {
    Base,     // value of the defining (first) plugin
    Same,     // identical to the result
    Winning,  // supplies the result (green)
    Merged,   // supplies the result although it is not the last plugin (yellow)
    Replaced, // differs from the result (red)
    Absent,
};
const char* cellStatusName(CellStatus s);

struct FieldAnalysis {
    std::string key;
    std::string label;
    std::vector<size_t> changers; // chain indices whose value differs from the version they were made against
    bool hard = false;            // two or more changers disagree
    bool listField = false;
    size_t source = 0;            // chain index that supplies the merged value
    bool fromNonWinner = false;   // merged value differs from the last plugin's value
    std::vector<CellStatus> cells; // per chain entry
    // A leveled list that holds more entries than the game can read (kMaxLeveledEntries) with every plugin's
    // changes: how many. The result has them all, to be split into sub-lists (LeveledLists.hpp), or, where it
    // cannot be split, as many as fit: then the chain entries whose changes are left out.
    size_t leveledEntries = 0;
    std::vector<size_t> leveledLeftOut;
};

struct ChainAnalysis {
    std::vector<FieldAnalysis> fields; // only fields some plugin changed
    std::vector<size_t> changers;      // chain indices that changed anything
    std::vector<size_t> itms;          // chain indices identical to the version they were made against
    bool hard = false;
    bool winnerLosesChanges = false;   // last-plugin-wins discards someone's edit
};

struct MergeOptions {
    bool mergeCompatible = true; // false = last plugin wins
    int forcedWinner = -1;       // chain index chosen by the user, or -1
    // Per chain entry, the earlier entry it was made against (Session::overrideParents). A plugin's
    // changes are what differs from that version, as in xEdit. Empty: every entry against chain[0].
    std::vector<size_t> parents;
    // Groups of subrecords that come whole from one version: the last plugin that changed any of them
    // (WholeTypeMerge units, such as an NPC's appearance). Null: none.
    const std::vector<std::vector<Signature>>* units = nullptr;
    // Whether the caller splits a leveled list too long for the game (canSplitLeveledList). False: the merged
    // list is kept to what the game can read, leaving plugins' changes out.
    bool splitLeveledLists = true;
};

struct MergeResult {
    FieldSet fields;
    ChainAnalysis analysis;
    bool merged = false; // result differs from the last plugin's record
    std::vector<size_t> contributors;
};

class MergeEngine {
public:
    // chain[0] is the base (first definition), chain.back() the load-order winner.
    static ChainAnalysis analyse(const std::vector<FieldSet>& chain);
    static MergeResult merge(const std::vector<FieldSet>& chain, const MergeOptions& options = {});
};

} // namespace fo4mx
