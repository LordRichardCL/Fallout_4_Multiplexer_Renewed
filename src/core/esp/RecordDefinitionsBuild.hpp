#pragma once

// Internal to the record definitions (RecordDefinitions.cpp, RecordLayouts*.cpp, RecordValues.cpp): the helpers
// that describe fields and records, and the builders that fill a RecordDefinitions in order. Not for other code:
// use RecordDefinitions::get().

#include "esp/RecordDefinitions.hpp"

#include "util/Text.hpp"

#include <algorithm>
#include <initializer_list>
#include <string>
#include <vector>

namespace fo4mx::defbuild {

inline Signature S(const char* s)
{
    return Signature::fromString(s);
}

inline FieldDef noRefs()
{
    return FieldDef{FieldKind::NoRefs};
}
// Explicitly undescribed: overrides a common definition that does not apply to this record.
inline FieldDef unknown()
{
    return FieldDef{FieldKind::Unknown};
}
inline FieldDef zstring()
{
    return FieldDef{FieldKind::ZString};
}
inline FieldDef lstring()
{
    return FieldDef{FieldKind::LString};
}
inline FieldDef dlstring()
{
    return FieldDef{FieldKind::DLString};
}
inline FieldDef formId()
{
    FieldDef f{FieldKind::FormId};
    f.requiredSize = 4;
    return f;
}
inline FieldDef formIdList(MergeMode mode = MergeMode::Set)
{
    FieldDef f = formId();
    f.merge = mode;
    return f;
}
inline FieldDef formIdArray(MergeMode mode = MergeMode::Set)
{
    FieldDef f{FieldKind::FormIdArray};
    f.merge = mode;
    return f;
}
inline FieldDef structAt(std::initializer_list<uint16_t> offsets, uint16_t requiredSize = 0, bool partial = false)
{
    FieldDef f{FieldKind::Struct};
    f.offsets = offsets;
    f.requiredSize = requiredSize;
    f.partial = partial;
    return f;
}
// A partial struct whose byte ranges `plain` are known (from xEdit) to hold numbers and flags.
inline FieldDef structPlain(std::initializer_list<uint16_t> offsets, std::vector<std::pair<uint16_t, uint16_t>> plain)
{
    FieldDef f = structAt(offsets, 0, true);
    f.plain = std::move(plain);
    return f;
}
inline FieldDef structArray(uint16_t stride, std::initializer_list<uint16_t> offsets, MergeMode mode = MergeMode::Keyed)
{
    FieldDef f{FieldKind::StructArray};
    f.stride = stride;
    f.offsets = offsets;
    f.merge = mode;
    return f;
}
inline FieldDef special(FieldKind kind)
{
    return FieldDef{kind};
}

inline RegionDef region(const char* name, std::initializer_list<const char*> start, std::initializer_list<const char*> members,
                 const char* end = nullptr)
{
    RegionDef r;
    r.name = name;
    for (auto s : start)
        r.start.push_back(S(s));
    for (auto s : members)
        r.members.push_back(S(s));
    if (end)
        r.end = S(end);
    return r;
}

inline uint16_t memberSize(const ValueMember& m)
{
    return valueMemberSize(m);
}

inline uint16_t coveredSize(const std::vector<ValueMember>& members)
{
    uint16_t covered = 0;
    for (const auto& m : members)
        covered = std::max<uint16_t>(covered, static_cast<uint16_t>(m.offset + memberSize(m)));
    return covered;
}

class Builder {
public:
    explicit Builder(RecordDefinitions& defs) : defs_(defs) {}

    Builder& record(const char* sig, const char* name, bool compilable)
    {
        current_ = S(sig);
        auto& rd = defs_.records_[current_];
        rd.signature = current_;
        rd.name = name;
        rd.compilable = compilable;
        rd.layout = compilable;
        defs_.names_[current_] = name;
        if (compilable)
            defs_.compilable_.push_back(current_);
        return *this;
    }
    // Selects an already defined record to add to.
    Builder& edit(const char* sig)
    {
        current_ = S(sig);
        return *this;
    }
    Builder& asset(const char* sub, AssetRole role)
    {
        defs_.records_[current_].assets[S(sub)] = role;
        return *this;
    }
    Builder& field(Signature sub, FieldDef def)
    {
        defs_.records_[current_].fields[sub] = std::move(def);
        return *this;
    }
    Builder& field(const char* sub, FieldDef def)
    {
        defs_.records_[current_].fields[S(sub)] = std::move(def);
        return *this;
    }
    // Value layer: names and types of a field's members (keeps its FormID description).
    Builder& values(const char* sub, const char* label, std::vector<ValueMember> members)
    {
        auto& fields = defs_.records_[current_].fields;
        auto it = fields.find(S(sub));
        if (it == fields.end())
            it = fields.emplace(S(sub), defs_.field(current_, S(sub))).first; // the common definition
        it->second.label = label;
        it->second.valueSize = coveredSize(members);
        it->second.valuesComplete = true; // hand-written layouts are whole
        it->second.values = std::move(members);
        return *this;
    }
    Builder& add(RegionDef r)
    {
        defs_.records_[current_].regions.push_back(std::move(r));
        return *this;
    }
    // Common regions shared by most item records.
    Builder& modelRegions()
    {
        add(region("Object Template", {"OBTE"}, {"OBTE", "OBTF", "FULL", "OBTS"}, "STOP"));
        add(region("Model", {"MODL"}, {"MODL", "MODT", "MODC", "MODS", "MODF"}));
        add(region("Destructible", {"DEST"}, {"DEST", "DAMC", "DSTD", "DSTA", "DMDL", "DMDT", "DMDC", "DMDS", "DSTF"}));
        add(region("Icon", {"ICON"}, {"ICON", "MICO"}));
        return *this;
    }
    Builder& effectRegions()
    {
        return add(region("Effects", {"EFID"}, {"EFID", "EFIT", "CTDA", "CIS1", "CIS2"}));
    }
    Builder& conditionRegion()
    {
        return add(region("Conditions", {"CITC", "CTDA"}, {"CITC", "CTDA", "CIS1", "CIS2"}));
    }

private:
    RecordDefinitions& defs_;
    Signature current_;
};

// A named member of a field's value layout.
inline ValueMember V(const char* name, ValueType type, uint16_t offset, std::vector<std::string> labels = {})
{
    ValueMember m;
    m.name = name;
    m.type = type;
    m.offset = offset;
    m.labels = std::move(labels);
    return m;
}
inline ValueMember Bytes(const char* name, uint16_t offset, uint16_t size)
{
    ValueMember m = V(name, ValueType::Bytes, offset);
    m.size = size;
    return m;
}

// Applies one generated layout (RecordValues.cpp).
void applyGenerated(RecordDefinitions& d, const char* rec, const char* sub, const char* label, uint16_t stride,
                    bool complete, std::vector<ValueMember> members);
// The generated layouts (esp/ValueDefinitions.inc) in four parts, applied in order by buildValues.
void generatedValues1(RecordDefinitions& d);
void generatedValues2(RecordDefinitions& d);
void generatedValues3(RecordDefinitions& d);
void generatedValues4(RecordDefinitions& d);

// CNTO: container items (item, count), counted by COCT, each with its COED; kept as a multiset.
inline FieldDef containerItems()
{
    FieldDef f = structAt({0}, 8);
    f.merge = MergeMode::Multiset;
    f.countSig = S("COCT");
    f.countWidth = 4;
    f.companion = S("COED");
    return f;
}

// SPLO: actor effects, counted by SPCT.
inline FieldDef spellListDef()
{
    FieldDef f = formIdList(MergeMode::Set);
    f.countSig = S("SPCT");
    f.countWidth = 4;
    return f;
}

// buildOldGen describes the records in three parts, called in this order (the order matters: a later part can
// change what an earlier one set): RecordLayoutsPart1.cpp, then these two.
void buildOldGen(RecordDefinitions& d); // RecordLayoutsPart1.cpp: every layout (calls parts 2 and 3)
void oldGenLayoutsPart2(RecordDefinitions& d, Builder& b); // RecordLayoutsPart2.cpp
void oldGenLayoutsPart3(RecordDefinitions& d, Builder& b); // RecordLayoutsPart3.cpp
// The value layer: named members of the structs (RecordValues.cpp), after the catalogue is applied.
void buildValues(RecordDefinitions& d);

} // namespace fo4mx::defbuild
