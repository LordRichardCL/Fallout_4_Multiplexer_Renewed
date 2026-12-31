#include "Test.hpp"

#include <algorithm>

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
    // Exactly 255: everything fits.
    auto fits = MergeEngine::merge(
        {leveledList(base), leveledList(plus(base, 1, 50, 5)), leveledList(plus(base, 2, 55, 9))});
    CHECK_EQ(entriesOf(fits.fields).size(), size_t(255));
    CHECK(!fits.analysis.hard);

    // 256: the last plugin's 56 stay, the first one's 50 are left out, and the analysis says so.
    auto over = MergeEngine::merge(
        {leveledList(base), leveledList(plus(base, 1, 50, 5)), leveledList(plus(base, 2, 56, 9))});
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
                                     leveledList(plus(base, 2, 90, 5)), leveledList(plus(base, 3, 60, 9))});
    list = entriesOf(small.fields);
    CHECK_EQ(countFrom(list, 1), size_t(10));
    CHECK_EQ(countFrom(list, 2), size_t(0));
    CHECK_EQ(countFrom(list, 3), size_t(60));

    // A mod left out takes nothing with it: the entry it replaced stays.
    auto swapped = plus(base, 1, 80, 5);
    swapped.erase(swapped.begin());
    auto kept = MergeEngine::merge({leveledList(base), leveledList(swapped), leveledList(plus(base, 2, 60, 9))});
    list = entriesOf(kept.fields);
    CHECK_EQ(countFrom(list, 0), size_t(150));
    CHECK_EQ(countFrom(list, 1), size_t(0));

    // A patch made on a mod's list brings that mod with it.
    MergeOptions mo;
    mo.parents = {0, 0, 0, 1};
    const auto one = plus(base, 1, 50, 5);
    auto patched = MergeEngine::merge(
        {leveledList(base), leveledList(one), leveledList(plus(base, 2, 60, 5)), leveledList(plus(one, 3, 1, 9))}, mo);
    list = entriesOf(patched.fields);
    CHECK_EQ(countFrom(list, 1), size_t(50));
    CHECK_EQ(countFrom(list, 2), size_t(0));
    CHECK_EQ(countFrom(list, 3), size_t(1));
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
