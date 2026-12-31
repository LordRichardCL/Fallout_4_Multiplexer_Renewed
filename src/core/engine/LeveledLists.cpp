#include "engine/LeveledLists.hpp"

#include "util/Binary.hpp"

#include <algorithm>
#include <cmath>
#include <map>
#include <set>

namespace fo4mx {

namespace {

constexpr size_t kEntrySize = 12;      // level, unused, reference, count, chance none, unused
constexpr size_t kFewestSlots = 128;   // a main list is not made shorter than this for exact shares
constexpr size_t kMostEntries = 10000; // far past any real list; bounds the number of sub-lists

const Field* leveledField(const FieldSet& record)
{
    for (const auto& f : record.fields)
        if (isLeveledList(f))
            return &f;
    return nullptr;
}

uint8_t listFlags(const FieldSet& record)
{
    for (const auto& f : record.fields)
        if (f.sig == Signature("LVLF") && !f.subs.empty() && !f.subs[0].bytes.empty())
            return f.subs[0].bytes[0];
    return 0;
}

size_t partsOf(size_t entries) { return (entries + kMaxLeveledEntries - 1) / kMaxLeveledEntries; }

// How many entries of a main list of `total` each level gets, for its share of all `entries` to stay as near
// as whole numbers allow; at least one each.
std::vector<size_t> shares(const std::vector<size_t>& perLevel, size_t entries, size_t total)
{
    std::vector<size_t> out(perLevel.size());
    std::vector<std::pair<double, size_t>> rest;
    size_t sum = 0;
    for (size_t g = 0; g < perLevel.size(); ++g) {
        const double ideal = static_cast<double>(perLevel[g]) * static_cast<double>(total) / static_cast<double>(entries);
        out[g] = std::max<size_t>(1, static_cast<size_t>(ideal));
        sum += out[g];
        rest.emplace_back(static_cast<double>(out[g]) - ideal, g); // the most missing first
    }
    std::sort(rest.begin(), rest.end());
    for (size_t i = 0; i < rest.size() && sum < total; ++i)
        if (out[rest[i].second] < perLevel[rest[i].second]) {
            ++out[rest[i].second];
            ++sum;
        }
    for (; sum > total; --sum) // levels given one entry they had no share for
        --*std::max_element(out.begin(), out.end());
    // A level with more entries than one list holds is spread evenly over several.
    for (size_t g = 0; g < perLevel.size(); ++g)
        if (const size_t parts = partsOf(perLevel[g]); parts > 1)
            out[g] = std::max(parts, out[g] - out[g] % parts);
    return out;
}

// How far the levels' shares are from what they were (0: exact).
double shareError(const std::vector<size_t>& slots, const std::vector<size_t>& perLevel, size_t entries)
{
    size_t total = 0;
    for (size_t s : slots)
        total += s;
    double error = 0;
    for (size_t g = 0; g < slots.size(); ++g)
        error += std::abs(static_cast<double>(slots[g]) / static_cast<double>(total) -
                          static_cast<double>(perLevel[g]) / static_cast<double>(entries));
    return error;
}

} // namespace

const Field* longLeveledList(const FieldSet& record)
{
    const Field* list = leveledField(record);
    return list && list->items.size() > kMaxLeveledEntries ? list : nullptr;
}

bool canSplitLeveledList(Signature type, const Field& list)
{
    if ((type != Signature("LVLI") && type != Signature("LVLN")) || !isLeveledList(list) ||
        list.items.size() > kMostEntries)
        return false;
    std::set<uint16_t> levels;
    for (const auto& item : list.items) {
        if (item.subs.empty() || item.subs[0].bytes.size() < kEntrySize)
            return false;
        levels.insert(leveledEntryLevel(item));
    }
    return levels.size() <= kSplitListSlots;
}

LeveledSplit splitLeveledList(const FieldSet& record)
{
    LeveledSplit split;
    Field list = *leveledField(record);
    sortLeveledList(list);
    const size_t entries = list.items.size();
    // "Calculate for each item in count" is looked at first: such a list gives single entries.
    split.useAll = (listFlags(record) & 0x06) == 0x04;

    if (split.useAll) {
        size_t parts = 1;
        while (parts * kMaxLeveledEntries + kSplitListSlots - parts < entries)
            ++parts;
        const size_t kept = std::min(entries, kSplitListSlots - parts);
        for (size_t i = 0; i < kept; ++i)
            split.slots.push_back({-1, list.items[i]});
        const size_t left = entries - kept;
        for (size_t p = 0, at = kept; p < parts && at < entries; ++p) {
            const size_t take = left / parts + (p < left % parts ? 1 : 0);
            LeveledSplit::SubList sub;
            sub.level = leveledEntryLevel(list.items[at]); // the lowest in it
            sub.items.assign(list.items.begin() + static_cast<std::ptrdiff_t>(at),
                             list.items.begin() + static_cast<std::ptrdiff_t>(at + take));
            at += take;
            split.slots.push_back({static_cast<int>(split.subLists.size()), {}});
            split.subLists.push_back(std::move(sub));
        }
        return split;
    }

    std::map<uint16_t, std::vector<ListItem>> byLevel;
    for (auto& item : list.items)
        byLevel[leveledEntryLevel(item)].push_back(std::move(item));
    std::vector<size_t> perLevel;
    for (const auto& [level, items] : byLevel)
        perLevel.push_back(items.size());
    // The length that keeps the shares best; of equals the longest (what a script adds to the list then
    // counts for the least more than before).
    std::vector<size_t> best;
    double bestError = 0;
    for (size_t total = kSplitListSlots; total >= std::max(kFewestSlots, perLevel.size()); --total) {
        auto slots = shares(perLevel, entries, total);
        const double error = shareError(slots, perLevel, entries);
        if (best.empty() || error < bestError - 1e-9) {
            best = std::move(slots);
            bestError = error;
        }
    }

    size_t g = 0;
    for (auto& [level, items] : byLevel) {
        const size_t slots = best[g++];
        if (slots >= items.size()) {
            for (auto& item : items)
                split.slots.push_back({-1, std::move(item)});
            continue;
        }
        const size_t parts = partsOf(items.size());
        for (size_t p = 0, at = 0; p < parts; ++p) {
            const size_t take = items.size() / parts + (p < items.size() % parts ? 1 : 0);
            LeveledSplit::SubList sub;
            sub.level = level;
            for (size_t i = 0; i < take; ++i) {
                ListItem item = std::move(items[at++]);
                // Level 1: whatever level the game asks the sub-list for, all of it is in question. The main
                // list's entry holds the real level.
                storeLE<uint16_t>(item.subs[0].bytes.data(), 1);
                sub.items.push_back(std::move(item));
            }
            for (size_t i = 0; i < slots / parts; ++i)
                split.slots.push_back({static_cast<int>(split.subLists.size()), {}});
            split.subLists.push_back(std::move(sub));
        }
    }
    return split;
}

FieldSet subListRecord(const FieldSet& record, const LeveledSplit& split, size_t i, FormKey key)
{
    static const std::set<Signature> kKept = {Signature("EDID"), Signature("OBND"), Signature("LVLD"),
                                              Signature("LVLM"), Signature("LVLF"), Signature("LVLO")};
    FieldSet out;
    out.key = key;
    out.sig = record.sig;
    out.plugin = record.plugin;
    out.formVersion = record.formVersion;
    std::string editorId;
    for (const auto& f : record.fields) {
        const bool header = f.key == "@flags";
        if (!header && !kKept.count(f.sig))
            continue;
        Field field = f;
        if (isLeveledList(field)) {
            field.items = split.subLists[i].items;
            field.hadCount = true;
        } else if (field.sig == Signature("EDID") && !field.subs.empty()) {
            std::string name(field.subs[0].bytes.begin(), field.subs[0].bytes.end());
            name = subListEditorId(name.substr(0, name.find('\0')), split, i);
            field.subs[0].bytes.assign(name.begin(), name.end());
            field.subs[0].bytes.push_back(0);
        } else {
            for (auto& s : field.subs)
                std::fill(s.bytes.begin(), s.bytes.end(), uint8_t(0));
            if (field.sig == Signature("LVLF") && split.useAll && !field.subs.empty() && !field.subs[0].bytes.empty())
                field.subs[0].bytes[0] = 0x04;
        }
        out.fields.push_back(std::move(field));
    }
    return out;
}

std::string subListEditorId(const std::string& listEditorId, const LeveledSplit& split, size_t i)
{
    // By level, and by part where a level (or a "Use All" list) needs several.
    size_t part = 1, parts = 0;
    for (size_t s = 0; s < split.subLists.size(); ++s)
        if (split.useAll || split.subLists[s].level == split.subLists[i].level) {
            ++parts;
            part += s < i ? 1 : 0;
        }
    std::string name = listEditorId + "_MXSub";
    if (!split.useAll)
        name += "_L" + std::to_string(split.subLists[i].level);
    if (split.useAll || parts > 1)
        name += "_" + std::to_string(part);
    return name;
}

void useSplit(FieldSet& record, const LeveledSplit& split, const std::vector<FormKey>& keys)
{
    for (auto& f : record.fields) {
        if (!isLeveledList(f))
            continue;
        f.items.clear();
        f.hadCount = true;
        for (const auto& slot : split.slots) {
            if (slot.subList < 0) {
                f.items.push_back(slot.item);
                continue;
            }
            const auto at = static_cast<size_t>(slot.subList);
            NormSub entry;
            entry.sig = f.sig;
            entry.bytes.assign(kEntrySize, 0);
            storeLE<uint16_t>(entry.bytes.data(), split.subLists[at].level);
            storeLE<uint16_t>(entry.bytes.data() + 8, 1); // count
            entry.refs.emplace_back(4, keys[at]);
            f.items.push_back(ListItem{{std::move(entry)}});
        }
        return;
    }
}

} // namespace fo4mx
