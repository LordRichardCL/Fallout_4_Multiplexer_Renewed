#include "Test.hpp"

#include <algorithm>
#include <cmath>
#include <map>
#include <set>

#include "engine/LeveledLists.hpp"
#include "engine/MergeEngine.hpp"

using namespace fo4mx;

namespace {

FormKey K(uint32_t origin, uint32_t id)
{
    return FormKey{origin, id};
}

NormSub scalar(const char* sig, std::vector<uint8_t> bytes)
{
    NormSub s;
    s.sig = Signature::fromString(sig);
    s.bytes = std::move(bytes);
    return s;
}

NormSub keywords(const std::vector<FormKey>& ks)
{
    NormSub s;
    s.sig = Signature("KWDA");
    s.bytes.assign(ks.size() * 4, 0);
    for (size_t i = 0; i < ks.size(); ++i)
        s.refs.emplace_back(static_cast<uint32_t>(i * 4), ks[i]);
    return s;
}

FieldSet weapon(const std::string& name, std::vector<FormKey> kws, uint8_t value)
{
    NormRecord r;
    r.key = K(0, 0x1000);
    r.sig = Signature("WEAP");
    r.subs.push_back(scalar("EDID", {'G', 0}));
    std::vector<uint8_t> full(name.begin(), name.end());
    full.push_back(0);
    r.subs.push_back(scalar("FULL", full));
    NormSub ksiz = scalar("KSIZ", {0, 0, 0, 0});
    r.subs.push_back(ksiz);
    r.subs.push_back(keywords(kws));
    r.subs.push_back(scalar("DATA", {value, 0, 0, 0}));
    return splitFields(r, RecordDefinitions::get());
}

} // namespace

TEST(merge_compatible_fields)
{
    auto base = weapon("Pistol", {K(0, 1)}, 10);
    auto a = weapon("Better Pistol", {K(0, 1)}, 10); // changes name
    auto b = weapon("Pistol", {K(0, 1)}, 25);        // changes value
    auto r = MergeEngine::merge({base, a, b});
    CHECK(!r.analysis.hard);
    CHECK(r.merged); // B (last) alone would lose A's name
    CHECK(r.analysis.winnerLosesChanges);
    auto joined = joinFields(r.fields);
    std::string fullText;
    uint8_t value = 0;
    for (const auto& s : joined) {
        if (s.sig == Signature("FULL"))
            fullText = reinterpret_cast<const char*>(s.bytes.data());
        if (s.sig == Signature("DATA"))
            value = s.bytes[0];
    }
    CHECK_EQ(fullText, std::string("Better Pistol"));
    CHECK_EQ(int(value), 25);
}

TEST(merge_hard_conflict_last_changer_wins)
{
    auto base = weapon("Pistol", {}, 10);
    auto a = weapon("Pistol A", {}, 10);
    auto b = weapon("Pistol B", {}, 10);
    auto r = MergeEngine::merge({base, a, b});
    CHECK(r.analysis.hard);
    bool found = false;
    for (const auto& f : r.analysis.fields)
        if (f.hard) {
            found = true;
            CHECK(f.cells[1] == CellStatus::Replaced);
            CHECK(f.cells[2] == CellStatus::Winning);
        }
    CHECK(found);
}

TEST(merge_keyword_lists_add_and_remove)
{
    auto base = weapon("P", {K(0, 1), K(0, 2)}, 1);
    auto a = weapon("P", {K(0, 1), K(0, 2), K(5, 0x800)}, 1); // adds a mod keyword
    auto b = weapon("P", {K(0, 1), K(6, 0x900)}, 1);          // removes 2, adds another
    auto r = MergeEngine::merge({base, a, b});
    CHECK(!r.analysis.hard);
    const Field* kw = r.fields.find("array:KWDA");
    CHECK(kw != nullptr);
    std::vector<FormKey> got;
    for (const auto& it : kw->items)
        got.push_back(it.subs[0].refs[0].second);
    CHECK_EQ(got.size(), size_t(3));
    CHECK(got[0] == K(0, 1));
    CHECK(std::find(got.begin(), got.end(), K(5, 0x800)) != got.end());
    CHECK(std::find(got.begin(), got.end(), K(6, 0x900)) != got.end());
    CHECK(std::find(got.begin(), got.end(), K(0, 2)) == got.end());
    // KSIZ is regenerated with the merged count.
    auto joined = joinFields(r.fields);
    for (const auto& s : joined)
        if (s.sig == Signature("KSIZ"))
            CHECK_EQ(int(s.bytes[0]), 3);
}

TEST(merge_leveled_list_multiset)
{
    auto make = [](std::vector<std::pair<FormKey, uint8_t>> entries) {
        NormRecord r;
        r.key = K(0, 0x2000);
        r.sig = Signature("LVLI");
        r.subs.push_back(scalar("EDID", {'L', 0}));
        r.subs.push_back(scalar("LLCT", {static_cast<uint8_t>(entries.size())}));
        for (auto [k, level] : entries) {
            NormSub s = scalar("LVLO", std::vector<uint8_t>(12, 0));
            s.bytes[0] = level;
            s.bytes[8] = 1;
            s.refs.emplace_back(4, k);
            r.subs.push_back(s);
        }
        return splitFields(r, RecordDefinitions::get());
    };
    auto base = make({{K(0, 1), 1}, {K(0, 1), 1}});
    auto a = make({{K(0, 1), 1}, {K(0, 1), 1}, {K(7, 0x800), 5}});
    auto b = make({{K(0, 1), 1}, {K(0, 1), 1}, {K(8, 0x800), 10}});
    auto r = MergeEngine::merge({base, a, b});
    const Field* list = r.fields.find("list:LVLO");
    CHECK(list != nullptr);
    CHECK_EQ(list->items.size(), size_t(4)); // duplicates kept + both additions
    auto joined = joinFields(r.fields);
    for (const auto& s : joined)
        if (s.sig == Signature("LLCT"))
            CHECK_EQ(int(s.bytes[0]), 4);
}

namespace {

using Entries = std::vector<std::pair<FormKey, uint16_t>>;

FieldSet leveledList(const Entries& entries)
{
    NormRecord r;
    r.key = K(0, 0x2000);
    r.sig = Signature("LVLI");
    r.subs.push_back(scalar("EDID", {'L', 0}));
    r.subs.push_back(scalar("LLCT", {static_cast<uint8_t>(entries.size())}));
    for (const auto& [k, level] : entries) {
        NormSub s = scalar("LVLO", std::vector<uint8_t>(12, 0));
        s.bytes[0] = uint8_t(level & 0xFF);
        s.bytes[1] = uint8_t(level >> 8);
        s.bytes[8] = 1;
        s.refs.emplace_back(4, k);
        r.subs.push_back(s);
    }
    return splitFields(r, RecordDefinitions::get());
}

// `list` with `count` entries of plugin `origin` at `level` after it.
Entries plus(Entries list, uint32_t origin, int count, uint16_t level)
{
    for (int i = 0; i < count; ++i)
        list.push_back({K(origin, 0x800 + uint32_t(i)), level});
    return list;
}

// The entries of the merged list by the plugin their item comes from, in order.
Entries entriesOf(const FieldSet& fields)
{
    Entries out;
    if (const Field* list = fields.find("list:LVLO"))
        for (const auto& it : list->items)
            out.push_back({it.subs[0].refs[0].second, uint16_t(it.subs[0].bytes[0] | it.subs[0].bytes[1] << 8)});
    return out;
}

size_t countFrom(const Entries& list, uint32_t origin)
{
    return size_t(std::count_if(list.begin(), list.end(), [&](const auto& e) { return e.first.origin == origin; }));
}

} // namespace

// The game reads at most 255 entries of a leveled list: a longer one loads empty or nearly so. The last plugin's
// list is kept, then the others' changes, later plugins first, each whole or not at all.
TEST(merge_leveled_list_keeps_to_the_games_255_entries)
{
    const auto base = plus({}, 0, 150, 1);
    MergeOptions keep; // for a list that cannot be split (or no output to hold the sub-lists)
    keep.splitLeveledLists = false;
    // Exactly 255: everything fits.
    auto fits = MergeEngine::merge(
        {leveledList(base), leveledList(plus(base, 1, 50, 5)), leveledList(plus(base, 2, 55, 9))}, keep);
    CHECK_EQ(entriesOf(fits.fields).size(), size_t(255));
    CHECK(!fits.analysis.hard);

    // 256: the last plugin's 56 stay, the first one's 50 are left out, and the analysis says so.
    auto over = MergeEngine::merge(
        {leveledList(base), leveledList(plus(base, 1, 50, 5)), leveledList(plus(base, 2, 56, 9))}, keep);
    auto list = entriesOf(over.fields);
    CHECK_EQ(list.size(), size_t(206));
    CHECK_EQ(countFrom(list, 1), size_t(0));
    CHECK_EQ(countFrom(list, 2), size_t(56));
    CHECK(over.analysis.hard);
    bool told = false;
    for (const auto& f : over.analysis.fields)
        if (f.leveledEntries) {
            told = true;
            CHECK_EQ(f.leveledEntries, size_t(256));
            CHECK(f.leveledLeftOut == std::vector<size_t>{1});
        }
    CHECK(told);
    for (const auto& s : joinFields(over.fields))
        if (s.sig == Signature("LLCT"))
            CHECK_EQ(int(s.bytes[0]), 206);

    // A mod that does not fit does not keep a smaller one out.
    auto small = MergeEngine::merge({leveledList(base), leveledList(plus(base, 1, 10, 5)),
                                     leveledList(plus(base, 2, 90, 5)), leveledList(plus(base, 3, 60, 9))}, keep);
    list = entriesOf(small.fields);
    CHECK_EQ(countFrom(list, 1), size_t(10));
    CHECK_EQ(countFrom(list, 2), size_t(0));
    CHECK_EQ(countFrom(list, 3), size_t(60));

    // A mod left out takes nothing with it: the entry it replaced stays.
    auto swapped = plus(base, 1, 80, 5);
    swapped.erase(swapped.begin());
    auto kept = MergeEngine::merge({leveledList(base), leveledList(swapped), leveledList(plus(base, 2, 60, 9))}, keep);
    list = entriesOf(kept.fields);
    CHECK_EQ(countFrom(list, 0), size_t(150));
    CHECK_EQ(countFrom(list, 1), size_t(0));

    // A patch made on a mod's list brings that mod with it.
    MergeOptions mo = keep;
    mo.parents = {0, 0, 0, 1};
    const auto one = plus(base, 1, 50, 5);
    auto patched = MergeEngine::merge(
        {leveledList(base), leveledList(one), leveledList(plus(base, 2, 60, 5)), leveledList(plus(one, 3, 1, 9))}, mo);
    list = entriesOf(patched.fields);
    CHECK_EQ(countFrom(list, 1), size_t(50));
    CHECK_EQ(countFrom(list, 2), size_t(0));
    CHECK_EQ(countFrom(list, 3), size_t(1));
}


namespace {

// What the game does with a leveled list (TESLeveledList::CalculateCurrentForm and CalculateCurrentFormList in
// the decompiled 1.10.163), as the exact chance of each item, or, for a "Use All" list, how often it is given.
struct GameList {
    bool allLevels = false, useAll = false;
    std::vector<std::pair<uint16_t, FormKey>> entries; // as stored: in level order
};

void odds(const std::map<FormKey, GameList>& lists, const FormKey& which, uint16_t level, double chance,
          std::map<FormKey, double>& out)
{
    const auto& list = lists.at(which);
    std::vector<FormKey> choices;
    uint16_t last = 0;
    for (const auto& [l, k] : list.entries) {
        if (l > level)
            break;
        if (l > last && !list.useAll && !list.allLevels)
            choices.clear(); // only the highest level reached
        last = std::max(last, l);
        choices.push_back(k);
    }
    for (const auto& k : choices) {
        const double each = list.useAll ? chance : chance / double(choices.size());
        if (lists.count(k))
            odds(lists, k, level, each, out);
        else
            out[k] += each;
    }
}

GameList gameList(const FieldSet& fields)
{
    GameList g;
    for (const auto& f : fields.fields)
        if (f.sig == Signature("LVLF")) {
            g.allLevels = f.subs[0].bytes[0] & 1;
            g.useAll = f.subs[0].bytes[0] & 4;
        }
    for (const auto& [k, l] : entriesOf(fields))
        g.entries.push_back({l, k});
    return g;
}

// `entries` as a list with `flags`, split; the largest difference of an item's chance at any player level, as a
// part of what it was. Checks what the game needs of every list written.
double worstShift(const Entries& entries, uint8_t flags, size_t* made = nullptr)
{
    FieldSet record = leveledList(entries);
    Field lvlf;
    lvlf.key = "LVLF#0";
    lvlf.sig = Signature("LVLF");
    lvlf.subs.push_back(scalar("LVLF", {flags}));
    record.fields.insert(record.fields.begin() + 2, lvlf);
    const Field* list = record.find("list:LVLO");
    CHECK(canSplitLeveledList(record.sig, *list));
    const auto split = splitLeveledList(record);
    if (made)
        *made = split.subLists.size();
    const FormKey main = record.key;
    std::map<FormKey, GameList> before, after;
    FieldSet sorted = record;
    sortLeveledList(*sorted.find("list:LVLO"));
    before[main] = gameList(sorted);
    std::vector<FormKey> keys;
    size_t inSubs = 0;
    for (size_t i = 0; i < split.subLists.size(); ++i) {
        keys.push_back(K(9, 0x900 + uint32_t(i)));
        const auto sub = subListRecord(record, split, i, keys.back());
        CHECK(sub.sig == record.sig);
        after[keys.back()] = gameList(sub);
        CHECK(after[keys.back()].entries.size() <= kMaxLeveledEntries && !after[keys.back()].entries.empty());
        inSubs += after[keys.back()].entries.size();
    }
    FieldSet shortened = record;
    useSplit(shortened, split, keys);
    after[main] = gameList(shortened);
    CHECK(after[main].entries.size() <= 215); // room for what scripts and RobCo Patcher add
    CHECK(std::is_sorted(after[main].entries.begin(), after[main].entries.end(),
                         [](const auto& a, const auto& b) { return a.first < b.first; }));
    double worst = 0;
    std::set<uint16_t> levels{1, 2, 7, 300};
    for (const auto& [k, l] : entries)
        levels.insert(l);
    for (uint16_t level : levels) {
        std::map<FormKey, double> was, is;
        odds(before, main, level, 1.0, was);
        odds(after, main, level, 1.0, is);
        CHECK_EQ(was.size(), is.size()); // nothing lost, nothing given too early
        for (const auto& [k, chance] : was)
            worst = std::max(worst, std::abs(is[k] - chance) / chance);
    }
    return worst;
}

} // namespace

// A list too long for the game is split into sub-lists: every item stays, and stays as likely as it was.
TEST(leveled_list_split_keeps_every_item_and_its_chance)
{
    size_t made = 0;
    // One level: 340 entries, as two sub-lists of 170.
    CHECK(worstShift(plus(plus(plus({}, 1, 100, 1), 2, 120, 1), 3, 120, 1), 0, &made) < 1e-9);
    CHECK_EQ(made, size_t(2));
    CHECK(worstShift(plus({}, 1, 256, 1), 0, &made) < 1e-9); // 2 x 128
    CHECK(worstShift(plus({}, 1, 257, 1), 0) < 0.01);        // a prime number of them: as near as it gets
    CHECK(worstShift(plus({}, 1, 1000, 1), 1) < 0.01);

    // Several levels, only the highest reached counting: exact, as each level is on its own.
    Entries levels;
    for (uint16_t l = 1; l <= 60; ++l)
        levels = plus(levels, l, 5, l);
    CHECK(worstShift(levels, 0, &made) < 1e-9);
    CHECK_EQ(made, size_t(60));
    // ... and every level counting ("Calculate from all levels"): the levels keep their shares too.
    CHECK(worstShift(levels, 1) < 1e-9); // 60 x 3 of 60 x 5
    Entries uneven = plus(plus(plus({}, 1, 200, 1), 2, 101, 10), 3, 39, 25);
    CHECK(worstShift(uneven, 0) < 1e-9);
    CHECK(worstShift(uneven, 1) < 0.02);
    CHECK(worstShift(uneven, 3) < 0.02);
    // An item alone at its level still takes one whole entry of the shorter list: likelier than it was, by a half.
    CHECK(worstShift(plus(plus({}, 1, 300, 1), 2, 1, 10), 1) < 0.55);
    // Out of level order in the plugin: the game puts them in order either way.
    CHECK(worstShift(plus(plus({}, 1, 150, 9), 2, 150, 3), 1) < 0.02);

    // "Use All": every item is given once, from its own level on.
    CHECK(worstShift(uneven, 4, &made) < 1e-9);
    CHECK_EQ(made, size_t(1));
    CHECK(worstShift(levels, 4, &made) < 1e-9);
    CHECK(worstShift(plus({}, 1, 2000, 1), 4, &made) < 1e-9);
    CHECK(made >= size_t(8));
}

// What the sub-lists carry over: conditions, counts and chances with their entries; not the list's own chance,
// limit or model.
TEST(leveled_sub_lists_hold_only_their_entries)
{
    NormRecord r;
    r.key = K(0, 0x2000);
    r.sig = Signature("LVLN");
    r.flags = 0x400;
    r.subs = {scalar("EDID", {'L', 'C', 0}), scalar("OBND", std::vector<uint8_t>(12, 7)), scalar("LVLD", {30}),
              scalar("LVLM", {4}), scalar("LVLF", {3}), scalar("LLCT", {44})};
    NormSub special = scalar("LVLG", std::vector<uint8_t>(4, 0));
    special.refs.emplace_back(0, K(0, 0x99));
    r.subs.push_back(special);
    for (uint32_t i = 0; i < 300; ++i) {
        NormSub s = scalar("LVLO", {5, 0, 0, 0, 0, 0, 0, 0, uint8_t(1 + i % 3), 0, uint8_t(i % 50), 0});
        s.refs.emplace_back(4, K(1, 0x800 + i));
        r.subs.push_back(s);
        if (i % 2)
            r.subs.push_back(scalar("COED", std::vector<uint8_t>(12, uint8_t(i))));
    }
    r.subs.push_back(scalar("MODL", {'m', 0}));
    const FieldSet list = splitFields(r, RecordDefinitions::get());
    CHECK(longLeveledList(list) != nullptr);
    const auto split = splitLeveledList(list);
    CHECK_EQ(split.subLists.size(), size_t(2));
    size_t entries = 0, owners = 0;
    for (size_t i = 0; i < split.subLists.size(); ++i) {
        const auto sub = subListRecord(list, split, i, K(1, 0x5000 + uint32_t(i)));
        CHECK_EQ(sub.flags(), uint32_t(0));
        std::vector<std::string> sigs;
        for (const auto& s : joinFields(sub)) {
            if (s.sig != Signature("LVLO") && s.sig != Signature("COED"))
                sigs.push_back(s.sig.str());
            if (s.sig == Signature("EDID"))
                CHECK(std::string(s.bytes.begin(), s.bytes.end() - 1) == subListEditorId("LC", split, i));
            if (s.sig == Signature("LLCT"))
                CHECK_EQ(size_t(s.bytes[0]), split.subLists[i].items.size());
            if (s.sig == Signature("LVLD") || s.sig == Signature("LVLM") || s.sig == Signature("LVLF"))
                CHECK_EQ(int(s.bytes[0]), 0);
            if (s.sig == Signature("LVLO")) {
                const uint32_t n = s.refs[0].second.objectId - 0x800;
                CHECK(s.bytes[8] == 1 + n % 3 && s.bytes[10] == n % 50);
                ++entries;
            }
            owners += s.sig == Signature("COED");
        }
        CHECK(sigs == std::vector<std::string>({"EDID", "OBND", "LVLD", "LVLM", "LVLF", "LLCT"}));
    }
    CHECK_EQ(entries, size_t(300));
    CHECK_EQ(owners, size_t(150));
    CHECK(subListEditorId("LC", split, 0) == "LC_MXSub_L5_1" && subListEditorId("LC", split, 1) == "LC_MXSub_L5_2");
    // The list itself keeps everything but its entries.
    FieldSet main = list;
    useSplit(main, split, {K(1, 0x5000), K(1, 0x5001)});
    bool special2 = false, model = false;
    for (const auto& s : joinFields(main)) {
        special2 |= s.sig == Signature("LVLG");
        model |= s.sig == Signature("MODL");
        if (s.sig == Signature("LVLD"))
            CHECK_EQ(int(s.bytes[0]), 30);
        if (s.sig == Signature("LLCT"))
            CHECK_EQ(int(s.bytes[0]), 200);
    }
    CHECK(special2 && model);
    CHECK_EQ(main.flags(), uint32_t(0x400));

    // Not split: spell lists, and lists with more levels than fit.
    FieldSet spells = list;
    spells.sig = Signature("LVSP");
    CHECK(!canSplitLeveledList(spells.sig, *longLeveledList(spells)));
    Entries many;
    for (uint16_t l = 1; l <= 260; ++l)
        many = plus(many, l, 1, l);
    const auto each = leveledList(many);
    CHECK(!canSplitLeveledList(each.sig, *longLeveledList(each)));
    // The merge leaves nothing out of a list that can be split.
    const auto base = plus({}, 0, 150, 1);
    auto merged = MergeEngine::merge(
        {leveledList(base), leveledList(plus(base, 1, 90, 5)), leveledList(plus(base, 2, 90, 9))});
    CHECK_EQ(entriesOf(merged.fields).size(), size_t(330));
    CHECK(!merged.analysis.hard);
}

// An entry after a higher-level one costs the game an entry of the 255 too, so a merged list is in level order;
// a list only one plugin changes is written as that plugin has it.
TEST(merge_leveled_list_is_written_in_level_order)
{
    Entries base;
    for (int i = 0; i < 80; ++i)
        base.push_back({K(0, 0x100 + uint32_t(i)), uint16_t(1 + i / 2)});
    auto r = MergeEngine::merge(
        {leveledList(base), leveledList(plus(base, 1, 45, 1)), leveledList(plus(base, 2, 45, 1))});
    const auto list = entriesOf(r.fields);
    CHECK_EQ(list.size(), size_t(170));
    CHECK(std::is_sorted(list.begin(), list.end(), [](const auto& a, const auto& b) { return a.second < b.second; }));
    const Field* field = r.fields.find("list:LVLO");
    CHECK(field && leveledListSlots(*field) == 170);
    CHECK(!r.analysis.hard);

    const auto unordered = plus(base, 1, 3, 1);
    auto single = MergeEngine::merge({leveledList(base), leveledList(unordered)});
    CHECK(!single.merged);
    CHECK(entriesOf(single.fields) == unordered);
}

TEST(merge_forced_winner_and_no_merge_mode)
{
    auto base = weapon("Pistol", {}, 10);
    auto a = weapon("Better Pistol", {}, 10);
    auto b = weapon("Pistol", {}, 25);
    MergeOptions lastWins;
    lastWins.mergeCompatible = false;
    auto r1 = MergeEngine::merge({base, a, b}, lastWins);
    CHECK(!r1.merged);
    MergeOptions forced;
    forced.forcedWinner = 1;
    auto r2 = MergeEngine::merge({base, a, b}, forced);
    CHECK(r2.merged);
    for (const auto& s : joinFields(r2.fields))
        if (s.sig == Signature("DATA"))
            CHECK_EQ(int(s.bytes[0]), 10);
}

// Overrides are compared with the version they were made against (their own masters), as in xEdit.
TEST(merge_against_own_master_version)
{
    auto base = weapon("P", {K(0, 1)}, 10);
    auto modX = weapon("P", {K(0, 1), K(5, 0x800)}, 20);   // adds a keyword, raises the value
    auto other = weapon("Other", {K(0, 1)}, 10);           // unrelated plugin renames it
    auto patch = weapon("P", {K(0, 1)}, 10);               // has modX as master: removes and reverts both
    MergeOptions mo;
    mo.parents = {0, 0, 0, 1};

    auto r = MergeEngine::merge({base, modX, other, patch}, mo);
    CHECK(!r.analysis.hard); // the patch supersedes modX deliberately
    const Field* kw = r.fields.find("array:KWDA");
    CHECK(kw != nullptr);
    CHECK_EQ(kw->items.size(), size_t(1)); // the patch's removal is kept
    std::string fullText;
    uint8_t value = 0;
    for (const auto& s : joinFields(r.fields)) {
        if (s.sig == Signature("FULL"))
            fullText = reinterpret_cast<const char*>(s.bytes.data());
        if (s.sig == Signature("DATA"))
            value = s.bytes[0];
    }
    CHECK_EQ(int(value), 10);                    // the deliberate revert is kept
    CHECK_EQ(fullText, std::string("Other"));    // and the unrelated change still merges in

    // Without lineage everything is compared with the base: the patch looks like it changed nothing.
    auto flat = MergeEngine::merge({base, modX, other, patch});
    CHECK(std::find(flat.analysis.itms.begin(), flat.analysis.itms.end(), size_t(3)) != flat.analysis.itms.end());
}

TEST(merge_repeating_master_edit_is_itm)
{
    auto base = weapon("P", {}, 10);
    auto dlc = weapon("P", {}, 20);
    auto mod = weapon("P", {}, 20); // made with the DLC as master and changes nothing of its own
    MergeOptions mo;
    mo.parents = {0, 0, 1};
    auto r = MergeEngine::merge({base, dlc, mod}, mo);
    CHECK_EQ(r.analysis.itms.size(), size_t(1));
    CHECK_EQ(r.analysis.itms[0], size_t(2));
    CHECK_EQ(r.analysis.changers.size(), size_t(1));
}

// A record can hold the same packed array (or list) in separate runs, each part of the structure
// around it: RACE has a TTEC colour list in every tint template. Splitting and joining must keep
// each run in its own place. (They were gathered into the first run: every tint colour of the race
// ended up in its first template, the others had none, and the player's face was drawn dark.)
TEST(separate_runs_of_a_packed_array_keep_their_place)
{
    auto colours = [](std::vector<std::pair<FormKey, uint8_t>> entries) {
        NormSub s = scalar("TTEC", std::vector<uint8_t>(entries.size() * 14, 0));
        for (size_t i = 0; i < entries.size(); ++i) {
            s.bytes[i * 14 + 8] = entries[i].second; // template index
            s.refs.emplace_back(static_cast<uint32_t>(i * 14), entries[i].first);
        }
        return s;
    };
    NormRecord r;
    r.key = K(0, 0x13746);
    r.sig = Signature("RACE");
    r.subs.push_back(scalar("EDID", {'H', 0}));
    r.subs.push_back(scalar("TETI", {0x14, 0, 0xB1, 0x04}));
    r.subs.push_back(scalar("TTGP", {'G', 0}));
    r.subs.push_back(colours({{K(0, 0xE6E16), 1}, {K(0, 0xE6E17), 2}}));
    r.subs.push_back(scalar("TTED", {0, 0, 0, 0}));
    r.subs.push_back(scalar("TETI", {0x14, 0, 0xB2, 0x04}));
    r.subs.push_back(scalar("TTGP", {'S', 0}));
    r.subs.push_back(colours({{K(5, 0x800), 3}}));
    r.subs.push_back(scalar("TTED", {0, 0, 0, 0}));
    auto set = splitFields(r, RecordDefinitions::get());
    auto joined = joinFields(set);
    CHECK_EQ(joined.size(), r.subs.size());
    for (size_t i = 0; i < std::min(joined.size(), r.subs.size()); ++i) {
        CHECK(joined[i].sig == r.subs[i].sig);
        CHECK(joined[i].bytes == r.subs[i].bytes);
        CHECK(joined[i].refs == r.subs[i].refs);
    }
    // Merging versions that agree leaves it as it was.
    auto merged = MergeEngine::merge({set, set});
    auto again = joinFields(merged.fields);
    CHECK_EQ(again.size(), r.subs.size());
    for (size_t i = 0; i < std::min(again.size(), r.subs.size()); ++i)
        CHECK(again[i].bytes == r.subs[i].bytes);
}

TEST(field_a_contributor_adds_takes_xedits_place_among_the_winners)
{
    // The winner adds DAMA after FNAM; another plugin adds APPR after FNAM. xEdit's ARMO order is
    // ... DATA FNAM DAMA TNAM APPR ..., so APPR goes after DAMA, not straight after FNAM.
    auto armor = [](std::vector<const char*> extra) {
        NormRecord r;
        r.key = K(0, 0x316D4);
        r.sig = Signature("ARMO");
        r.subs.push_back(scalar("EDID", {'H', 0}));
        r.subs.push_back(scalar("DATA", std::vector<uint8_t>(12, 0)));
        r.subs.push_back(scalar("FNAM", std::vector<uint8_t>(8, 0)));
        for (const char* sig : extra) {
            NormSub s = scalar(sig, std::vector<uint8_t>(8, 0));
            if (std::string(sig) == "APPR") {
                s.bytes.resize(4);
                s.refs.emplace_back(0, K(0, 0x1234));
            }
            r.subs.push_back(s);
        }
        return splitFields(r, RecordDefinitions::get());
    };
    auto base = armor({});
    auto appr = armor({"APPR"});
    auto dama = armor({"DAMA"});
    auto joined = joinFields(MergeEngine::merge({base, appr, dama}).fields);
    std::vector<std::string> order;
    for (const auto& s : joined)
        order.push_back(s.sig.str());
    CHECK((order == std::vector<std::string>{"EDID", "DATA", "FNAM", "DAMA", "APPR"}));
}

TEST(impact_data_set_entries_are_one_subrecord_each)
{
    auto impacts = [](std::vector<std::pair<uint32_t, uint32_t>> entries) {
        NormRecord r;
        r.key = K(0, 0x5FD76);
        r.sig = Signature("IPDS");
        r.subs.push_back(scalar("EDID", {'I', 0}));
        for (auto [material, impact] : entries) {
            NormSub s = scalar("PNAM", std::vector<uint8_t>(8, 0));
            s.refs.emplace_back(0, K(0, material));
            s.refs.emplace_back(4, K(0, impact));
            r.subs.push_back(s);
        }
        return splitFields(r, RecordDefinitions::get());
    };
    auto base = impacts({{0x223D2, 0x5FD75}});
    auto joined = joinFields(base);
    CHECK_EQ(joined.size(), size_t(2));
    // One plugin adds an entry for a second material, another changes the first one's impact.
    auto added = impacts({{0x223D2, 0x5FD75}, {0x223D3, 0x800}});
    auto changed = impacts({{0x223D2, 0x801}});
    auto merged = joinFields(MergeEngine::merge({base, added, changed}).fields);
    CHECK_EQ(merged.size(), size_t(3));
    for (size_t i = 1; i < merged.size(); ++i) {
        CHECK(merged[i].sig == Signature("PNAM"));
        CHECK_EQ(merged[i].bytes.size(), size_t(8));
    }
    if (merged.size() == 3) {
        CHECK(merged[1].refs[1].second == K(0, 0x801));
        CHECK(merged[2].refs[0].second == K(0, 0x223D3));
    }
}
