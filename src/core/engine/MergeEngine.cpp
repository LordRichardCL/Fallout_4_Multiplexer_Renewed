#include "engine/MergeEngine.hpp"

#include "engine/LeveledLists.hpp"
#include "esp/RecordDefinitions.hpp"

#include <algorithm>
#include <functional>
#include <iterator>
#include <map>
#include <set>

namespace fo4mx {

const char* cellStatusName(CellStatus s)
{
    switch (s) {
    case CellStatus::Base: return "Base";
    case CellStatus::Same: return "Same";
    case CellStatus::Winning: return "Winning";
    case CellStatus::Merged: return "Merged";
    case CellStatus::Replaced: return "Replaced";
    case CellStatus::Absent: return "Absent";
    }
    return "";
}

namespace {

// Ordered union of field keys: the winner's order, other keys inserted after
// their predecessor in the plugin that introduced them.
std::vector<std::string> unionKeys(const std::vector<FieldSet>& chain)
{
    std::vector<std::string> order;
    for (const auto& f : chain.back().fields)
        order.push_back(f.key);
    for (size_t c = chain.size(); c-- > 0;) {
        const auto& fs = chain[c].fields;
        for (size_t i = 0; i < fs.size(); ++i) {
            if (std::find(order.begin(), order.end(), fs[i].key) != order.end())
                continue;
            auto pos = order.begin();
            for (size_t p = i; p-- > 0;) {
                auto it = std::find(order.begin(), order.end(), fs[p].key);
                if (it != order.end()) {
                    pos = it + 1;
                    break;
                }
            }
            // The winner's own fields between the predecessor and pos's successor may belong before
            // this one in xEdit's order (a contributor adds APPR after FNAM; the winner has DAMA
            // there): step past those so the written record keeps xEdit's order.
            const int rank = subrecordRank(chain[c].sig, fs[i].sig);
            if (rank >= 0) {
                while (pos != order.end()) {
                    const Field* here = nullptr;
                    for (const auto& set : chain)
                        if ((here = set.find(*pos)))
                            break;
                    if (!here || chain[c].find(*pos))
                        break; // a field this contributor holds keeps its order
                    const int hereRank = subrecordRank(chain[c].sig, here->sig);
                    if (hereRank < 0 || hereRank >= rank)
                        break;
                    ++pos;
                }
            }
            order.insert(pos, fs[i].key);
        }
    }
    return order;
}

const Field* templateField(const std::vector<FieldSet>& chain, const std::string& key)
{
    for (size_t c = chain.size(); c-- > 0;)
        if (auto f = chain[c].find(key))
            return f;
    return nullptr;
}

// Which chain entry each entry was made against. An override's changes are what differs from that
// version, so a patch that removes or reverts something its own master added is a change, and a
// plugin that only repeats its master's edit is not.
struct Lineage {
    std::vector<size_t> parents;

    Lineage(size_t n, const std::vector<size_t>& given) : parents(given)
    {
        if (parents.size() != n)
            parents.assign(n, 0);
        for (size_t c = 0; c < n; ++c)
            if (parents[c] >= c)
                parents[c] = 0;
    }
    size_t parent(size_t c) const { return parents[c]; }
    // True when b was made with a's version in its masters.
    bool isAncestor(size_t a, size_t b) const
    {
        while (b != 0) {
            b = parents[b];
            if (b == a)
                return true;
        }
        return false;
    }
};

// Whether both lists hold the same entries, in any order.
bool sameEntries(const Field& a, const Field& b)
{
    if (a.items.size() != b.items.size())
        return false;
    std::vector<const ListItem*> left;
    left.reserve(b.items.size());
    for (const auto& item : b.items)
        left.push_back(&item);
    for (const auto& item : a.items) {
        auto match = std::find_if(left.begin(), left.end(), [&](const ListItem* o) { return itemEquivalent(item, *o); });
        if (match == left.end())
            return false;
        left.erase(match);
    }
    return true;
}

// Merges list fields: start with the base items and replay every changer's
// additions and removals (against the version it was made against) in load order.
Field mergeList(const std::vector<const Field*>& values, const std::vector<size_t>& changers, const Field& shape,
                const Lineage& lineage, bool& hard, FieldAnalysis& fa, const std::function<bool(const Field&)>& splits)
{
    Field result = shape;
    result.items.clear();
    const Field* base = values[0];
    if (base)
        result.items = base->items;
    result.hadCount = false;
    for (const auto* v : values)
        if (v && v->hadCount)
            result.hadCount = true;

    if (shape.merge == MergeMode::Keyed) {
        // key -> (value, set by)
        std::map<FormKey, std::pair<ListItem, size_t>> keyed;
        std::vector<FormKey> order;
        if (base)
            for (const auto& it : base->items) {
                auto k = itemKey(it);
                if (keyed.emplace(k, std::make_pair(it, size_t(0))).second)
                    order.push_back(k);
            }

        for (size_t c : changers) {
            const Field* v = values[c];
            const Field* parent = values[lineage.parent(c)];
            std::map<FormKey, ListItem> parentValues;
            if (parent)
                for (const auto& it : parent->items)
                    parentValues.emplace(itemKey(it), it);
            std::set<FormKey> present;
            if (v) {
                for (const auto& it : v->items) {
                    auto k = itemKey(it);
                    present.insert(k);
                    auto pit = parentValues.find(k);
                    bool changed = pit == parentValues.end() || !itemEquivalent(pit->second, it);
                    if (!changed)
                        continue;
                    auto cur = keyed.find(k);
                    if (cur == keyed.end()) {
                        keyed.emplace(k, std::make_pair(it, c));
                        if (std::find(order.begin(), order.end(), k) == order.end())
                            order.push_back(k);
                    } else {
                        size_t setBy = cur->second.second;
                        if (setBy != 0 && !itemEquivalent(cur->second.first, it) && !lineage.isAncestor(setBy, c))
                            hard = true;
                        cur->second = {it, c};
                    }
                }
            }
            for (const auto& [k, _] : parentValues)
                if (!present.count(k))
                    keyed.erase(k);
        }
        result.items.clear(); // `keyed` holds the base items still present
        for (const auto& k : order) {
            auto it = keyed.find(k);
            if (it != keyed.end())
                result.items.push_back(it->second.first);
        }
        return result;
    }

    // Set / Multiset.
    auto replay = [&](size_t c) {
        const Field* v = values[c];
        const Field* parent = values[lineage.parent(c)];
        std::vector<ListItem> parentRemaining = parent ? parent->items : std::vector<ListItem>{};
        std::vector<ListItem> additions;
        if (v) {
            for (const auto& it : v->items) {
                auto match = std::find_if(parentRemaining.begin(), parentRemaining.end(),
                                          [&](const ListItem& b) { return itemEquivalent(b, it); });
                if (match != parentRemaining.end())
                    parentRemaining.erase(match);
                else
                    additions.push_back(it);
            }
        }
        // parentRemaining now holds the items this changer removed.
        for (const auto& removed : parentRemaining) {
            auto match = std::find_if(result.items.begin(), result.items.end(),
                                      [&](const ListItem& r) { return itemEquivalent(r, removed); });
            if (match != result.items.end())
                result.items.erase(match);
        }
        for (const auto& add : additions) {
            if (shape.merge == MergeMode::Set) {
                bool exists = std::any_of(result.items.begin(), result.items.end(),
                                          [&](const ListItem& r) { return itemEquivalent(r, add); });
                if (exists)
                    continue;
            }
            result.items.push_back(add);
        }
    };
    for (size_t c : changers)
        replay(c);
    if (!isLeveledList(result))
        return result;

    // A leveled list has to stay one the game can read (see kMaxLeveledEntries). One with too many entries is
    // split when it is written; where it cannot be, the last plugin's list is kept, then the others' changes,
    // the later plugins first: each one's whole or not at all, so an entry a plugin replaced does not go
    // without its replacement.
    if (result.items.size() > kMaxLeveledEntries)
        fa.leveledEntries = result.items.size();
    if (fa.leveledEntries && !splits(result)) {
        const std::vector<ListItem> baseItems = base ? base->items : std::vector<ListItem>{};
        std::vector<bool> in(values.size(), false);
        auto with = [&](std::vector<bool> set, size_t c) { // c and the versions it was made from
            for (; c != 0; c = lineage.parent(c))
                set[c] = true;
            return set;
        };
        auto build = [&](const std::vector<bool>& set) {
            result.items = baseItems;
            for (size_t c : changers)
                if (set[c])
                    replay(c);
        };
        in = with(in, values.size() - 1);
        for (size_t i = changers.size(); i-- > 0;) {
            if (in[changers[i]])
                continue;
            const auto more = with(in, changers[i]);
            build(more);
            if (result.items.size() <= kMaxLeveledEntries)
                in = more;
        }
        build(in);
        for (size_t c : changers)
            if (!in[c])
                fa.leveledLeftOut.push_back(c);
    }
    // The same entries as one of the versions: in that version's order, so that the result is not taken for a
    // change (the game puts them in level order either way). Otherwise in level order.
    for (size_t c = values.size(); c-- > 0;)
        if (values[c] && leveledListSlots(*values[c]) <= kMaxLeveledEntries && sameEntries(*values[c], result)) {
            result.items = values[c]->items;
            return result;
        }
    sortLeveledList(result);
    return result;
}

} // namespace

ChainAnalysis MergeEngine::analyse(const std::vector<FieldSet>& chain)
{
    MergeResult r = merge(chain, MergeOptions{});
    return r.analysis;
}

MergeResult MergeEngine::merge(const std::vector<FieldSet>& chain, const MergeOptions& options)
{
    MergeResult result;
    const size_t n = chain.size();
    if (n == 0)
        return result;
    const size_t winner = n - 1;

    const Lineage lineage(n, options.parents);
    std::set<size_t> changerSet;
    std::vector<bool> anyChange(n, false);

    FieldSet out;
    out.key = chain[winner].key;
    out.sig = chain[winner].sig;
    out.plugin = chain[winner].plugin;
    out.formVersion = chain[winner].formVersion;

    const auto keys = unionKeys(chain);
    // Units: the version each comes from, the last that changed any of its fields.
    auto unitOf = [&](const std::string& key) -> int {
        if (!options.units)
            return -1;
        const Field* f = templateField(chain, key);
        for (size_t u = 0; f && u < options.units->size(); ++u)
            for (const auto& s : (*options.units)[u])
                if (f->sig == s)
                    return static_cast<int>(u);
        return -1;
    };
    std::vector<int> unitSource(options.units ? options.units->size() : 0, -1);
    if (options.units && options.mergeCompatible && options.forcedWinner < 0)
        for (const auto& key : keys)
            if (const int u = unitOf(key); u >= 0)
                for (size_t c = 1; c < n; ++c)
                    if (!fieldEquivalent(chain[lineage.parent(c)].find(key), chain[c].find(key)))
                        unitSource[static_cast<size_t>(u)] = std::max(unitSource[static_cast<size_t>(u)], static_cast<int>(c));

    for (const auto& key : keys) {
        std::vector<const Field*> values(n);
        for (size_t c = 0; c < n; ++c)
            values[c] = chain[c].find(key);

        FieldAnalysis fa;
        const Field* shape = templateField(chain, key);
        fa.key = key;
        fa.label = shape->label;
        fa.listField = shape->isList();
        for (size_t c = 1; c < n; ++c)
            if (!fieldEquivalent(values[lineage.parent(c)], values[c]))
                fa.changers.push_back(c);

        // Hard conflict: two changers with different values for a scalar field, unless the later
        // one was made against the earlier one's version (it deliberately supersedes it).
        if (!fa.listField)
            for (size_t a = 0; a < fa.changers.size() && !fa.hard; ++a)
                for (size_t b = a + 1; b < fa.changers.size(); ++b)
                    if (!fieldEquivalent(values[fa.changers[a]], values[fa.changers[b]]) &&
                        !lineage.isAncestor(fa.changers[a], fa.changers[b])) {
                        fa.hard = true;
                        break;
                    }

        Field merged;
        bool present = true;
        const int unit = unitOf(key);
        const int unitFrom = unit >= 0 ? unitSource[static_cast<size_t>(unit)] : -1;
        if (unitFrom >= 0) {
            // Whole from the version the unit comes from (absent there: absent in the result).
            const Field* v = values[static_cast<size_t>(unitFrom)];
            present = v != nullptr;
            if (v)
                merged = *v;
            fa.source = static_cast<size_t>(unitFrom);
            if (fa.changers.size() > 1)
                fa.hard = fa.hard || std::any_of(fa.changers.begin(), fa.changers.end(), [&](size_t c) {
                              return !fieldEquivalent(values[c], v) && !lineage.isAncestor(c, static_cast<size_t>(unitFrom));
                          });
        } else if (options.forcedWinner >= 0) {
            const Field* v = values[static_cast<size_t>(options.forcedWinner)];
            present = v != nullptr;
            if (v)
                merged = *v;
            fa.source = static_cast<size_t>(options.forcedWinner);
        } else if (!options.mergeCompatible || fa.changers.empty()) {
            const Field* v = options.mergeCompatible ? values[0] : values[winner];
            present = v != nullptr;
            if (v)
                merged = *v;
            fa.source = options.mergeCompatible ? 0 : winner;
        } else if (fa.listField) {
            bool listHard = false;
            merged = mergeList(values, fa.changers, *shape, lineage, listHard, fa, [&](const Field& list) {
                return options.splitLeveledLists && canSplitLeveledList(out.sig, list);
            });
            fa.hard = fa.hard || listHard || !fa.leveledLeftOut.empty();
            fa.source = fa.changers.back();
            present = !merged.items.empty() || values[winner] != nullptr;
        } else {
            size_t last = fa.changers.back();
            present = values[last] != nullptr;
            if (present)
                merged = *values[last];
            fa.source = last;
        }

        const Field* resultPtr = present ? &merged : nullptr;
        fa.fromNonWinner = !fieldEquivalent(resultPtr, values[winner]);
        fa.cells.resize(n);
        for (size_t c = 0; c < n; ++c) {
            if (!values[c])
                fa.cells[c] = fieldEquivalent(nullptr, resultPtr) ? CellStatus::Same : CellStatus::Absent;
            else if (!fieldEquivalent(values[c], resultPtr))
                fa.cells[c] = CellStatus::Replaced;
            else if (c == fa.source && !fa.changers.empty())
                fa.cells[c] = (c == winner) ? CellStatus::Winning : CellStatus::Merged;
            else if (c == winner)
                fa.cells[c] = CellStatus::Winning;
            else
                fa.cells[c] = c == 0 ? CellStatus::Base : CellStatus::Same;
        }

        for (size_t c : fa.changers) {
            changerSet.insert(c);
            anyChange[c] = true;
        }
        if (!fa.changers.empty()) {
            result.analysis.hard |= fa.hard;
            if (fa.fromNonWinner)
                result.merged = true;
            result.analysis.fields.push_back(fa);
        }
        if (present)
            out.fields.push_back(std::move(merged));
    }

    result.analysis.changers.assign(changerSet.begin(), changerSet.end());
    for (size_t c = 1; c < n; ++c)
        if (!anyChange[c])
            result.analysis.itms.push_back(c);
    // With merging on, a result that differs from the last plugin means last-plugin-wins loses edits.
    result.analysis.winnerLosesChanges = options.mergeCompatible && options.forcedWinner < 0 && result.merged;
    result.contributors = result.analysis.changers;
    if (options.forcedWinner >= 0)
        result.merged = static_cast<size_t>(options.forcedWinner) != winner;
    result.fields = std::move(out);
    return result;
}

} // namespace fo4mx
