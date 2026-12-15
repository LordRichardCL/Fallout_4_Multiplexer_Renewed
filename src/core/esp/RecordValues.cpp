// The value layer of the record definitions: named members of the structs (types, flags, enums), generated
// layouts applied where they agree with the FormID positions.

#include "esp/RecordDefinitionsBuild.hpp"

namespace fo4mx::defbuild {

// Applies one generated layout (esp/ValueDefinitions.inc) where it is safe: on a field this app reads
// as numbers, a struct or an array (not text, scripts or the special layouts), not already described
// by hand, and only when its FormIDs sit exactly where this app's own definition puts them.
void applyGenerated(RecordDefinitions& d, const char* rec, const char* sub, const char* label, uint16_t stride,
                    bool complete, std::vector<ValueMember> members)
{
    const Signature r = S(rec), s = S(sub);
    if (!d.record(r))
        return;
    FieldDef def = d.field(r, s);
    if (!def.values.empty())
        return;
    switch (def.kind) {
    case FieldKind::NoRefs:
    case FieldKind::Unknown:
    case FieldKind::Struct:
    case FieldKind::StructArray: break;
    default: return;
    }
    std::vector<uint16_t> generated;
    const uint16_t covered = coveredSize(members);
    for (const auto& m : members)
        if (m.type == ValueType::FormId)
            generated.push_back(m.offset);
    std::sort(generated.begin(), generated.end());
    std::string problem;
    if (def.kind == FieldKind::StructArray) {
        if (stride != def.stride || def.arrayStart != 0 || def.skipCountAt != 0xFFFF)
            problem = "array element size differs";
    } else if (stride && def.kind != FieldKind::NoRefs && def.kind != FieldKind::Unknown) {
        problem = "array where this app has a single value";
    }
    if (problem.empty() && def.kind != FieldKind::Unknown) {
        std::vector<uint16_t> own;
        for (auto o : def.offsets)
            if (def.kind == FieldKind::StructArray || o + 4 <= covered)
                own.push_back(o);
        std::sort(own.begin(), own.end());
        if (own != generated)
            problem = "FormIDs at other offsets";
    }
    if (!problem.empty()) {
        d.valueConflicts_.push_back(std::string(rec) + " " + sub + ": " + problem);
        return;
    }
    def.label = label;
    def.valueSize = stride ? stride : covered;
    def.valuesComplete = complete;
    def.values = std::move(members);
    def.valueStride = stride;
    d.records_[r].fields[s] = std::move(def);
}

// The value layer: member names, types and offsets from xEdit's wbDefinitionsFO4.pas and
// wbDefinitionsCommon.pas. Extend type by type; nothing in compiling depends on it.

void buildValues(RecordDefinitions& d)
{
    using T = ValueType;
    Builder b(d);
    // Common: object bounds (wbObjectBounds: two Vec3Int of int16).
    {
        auto& obnd = d.common_[S("OBND")];
        obnd.label = "Object Bounds";
        obnd.values = {V("Min X", T::I16, 0), V("Min Y", T::I16, 2), V("Min Z", T::I16, 4),
                       V("Max X", T::I16, 6), V("Max Y", T::I16, 8), V("Max Z", T::I16, 10)};
        obnd.valueSize = 12;
        obnd.valuesComplete = true;
    }
    b.edit("WEAP")
        .values("DNAM", "Data",
                {V("Ammo", T::FormId, 0), V("Speed", T::Float, 4), V("Reload Speed", T::Float, 8),
                 V("Reach", T::Float, 12), V("Min Range", T::Float, 16), V("Max Range", T::Float, 20),
                 V("Attack Delay", T::Float, 24), V("Unused", T::Float, 28),
                 V("Damage - OutOfRange Mult", T::Float, 32), V("On Hit", T::U32, 36), V("Skill", T::FormId, 40),
                 V("Resist", T::FormId, 44), V("Flags", T::Flags32, 48), V("Capacity", T::U16, 52),
                 V("Animation Type", T::U8, 54), V("Damage - Secondary", T::Float, 55), V("Weight", T::Float, 59),
                 V("Value", T::U32, 63), V("Damage - Base", T::U16, 67), V("Sound Level", T::U32, 69),
                 V("Sound - Attack", T::FormId, 73), V("Sound - Attack 2D", T::FormId, 77),
                 V("Sound - Attack Loop", T::FormId, 81), V("Sound - Attack Fail", T::FormId, 85),
                 V("Sound - Idle", T::FormId, 89), V("Sound - Equip Sound", T::FormId, 93),
                 V("Sound - UnEquip Sound", T::FormId, 97), V("Sound - Fast Equip Sound", T::FormId, 101),
                 V("Accuracy Bonus", T::U8, 105), V("Animation Attack Seconds", T::Float, 106), Bytes("Unknown", 110, 2),
                 V("Action Point Cost", T::Float, 112), V("Full Power Seconds", T::Float, 116),
                 V("Min Power Per Shot", T::Float, 120), V("Stagger", T::U32, 124), Bytes("Unknown", 128, 4)})
        .values("FNAM", "Firing",
                {V("Animation Fire Seconds", T::Float, 0), V("Rumble - Left Motor Strength", T::Float, 4),
                 V("Rumble - Right Motor Strength", T::Float, 8), V("Rumble - Duration", T::Float, 12),
                 V("Animation Reload Seconds", T::Float, 16), Bytes("Bolt Anim Seconds", 20, 4),
                 V("Sighted Transition Seconds", T::Float, 24), V("# Projectiles", T::U8, 28),
                 V("Override Projectile", T::FormId, 29), V("Pattern", T::U32, 33), V("Rumble - Period (ms)", T::U32, 37)})
        .values("CRDT", "Critical Data",
                {V("Crit Damage Mult", T::Float, 0), V("Crit Charge Bonus", T::Float, 4), V("Crit Effect", T::FormId, 8)});
    b.edit("ARMO")
        .values("DATA", "Data", {V("Value", T::I32, 0), V("Weight", T::Float, 4), V("Health", T::U32, 8)})
        .values("FNAM", "Armor", {V("Armor Rating", T::U16, 0), V("Base Addon Index", T::U16, 2),
                                  V("Stagger Rating", T::U8, 4), Bytes("Unused", 5, 3)});
    b.edit("AMMO")
        .values("DATA", "Data", {V("Value", T::U32, 0), V("Weight", T::Float, 4)})
        .values("DNAM", "Ammo Data", {V("Projectile", T::FormId, 0),
                                      V("Flags", T::Flags8, 4, {"Ignores Normal Weapon Resistance", "Non-Playable", "Has Count Based 3D"}),
                                      Bytes("Unused", 5, 3), V("Damage", T::Float, 8), V("Health", T::U32, 12)});
    b.edit("MISC").values("DATA", "Data", {V("Value", T::I32, 0), V("Weight", T::Float, 4)});
    b.edit("BOOK").values("DATA", "Data", {V("Value", T::U32, 0), V("Weight", T::Float, 4)});
    b.edit("KEYM").values("DATA", "Data", {V("Value", T::I32, 0), V("Weight", T::Float, 4)});
    b.edit("ALCH").values("ENIT", "Effect Data",
                          {V("Value", T::I32, 0), V("Flags", T::Flags32, 4), V("Addiction", T::FormId, 8),
                           V("Addiction Chance", T::Float, 12), V("Sound - Consume", T::FormId, 16)});
    b.edit("GLOB")
        .values("FNAM", "Type", {V("Type", T::U8, 0)}) // 's' short, 'l' long, 'f' float
        .values("FLTV", "Value", {V("Value", T::Float, 0)});
    // Leveled lists (wbLeveledListEntry for Fallout 4: level, unused, reference, count, chance none, unused).
    const std::vector<ValueMember> lvlo = {V("Level", T::U16, 0), Bytes("Unused", 2, 2), V("Reference", T::FormId, 4),
                                           V("Count", T::U16, 8), V("Chance None", T::U8, 10), Bytes("Unused", 11, 1)};
    const std::vector<std::string> lvlFlags = {"Calculate from all levels <= player's level",
                                               "Calculate for each item in count", "Use All", "Special Loot"};
    for (const char* list : {"LVLI", "LVLN", "LVSP"})
        b.edit(list)
            .values("LVLD", "Chance None", {V("Chance None", T::U8, 0)})
            .values("LVLM", "Max Count", {V("Max Count", T::U8, 0)})
            .values("LVLF", "Flags", {V("Flags", T::Flags8, 0, lvlFlags)})
            .values("LLCT", "Count", {V("Count", T::U8, 0)})
            .values("LVLO", "Leveled List Entry", lvlo);
    b.edit("NPC_").values("ACBS", "Configuration",
                          {V("Flags", T::Flags32, 0), V("XP Value Offset", T::I16, 4), V("Level", T::U16, 6),
                           V("Calc min level", T::U16, 8), V("Calc max level", T::U16, 10),
                           V("Disposition Base", T::I16, 12), V("Template Flags", T::Flags16, 14),
                           V("Bleedout Override", T::U16, 16), Bytes("Unused", 18, 2)});
    b.edit("TREE")
        .values("PFPC", "Ingredient Production",
                {V("Spring", T::U8, 0), V("Summer", T::U8, 1), V("Fall", T::U8, 2), V("Winter", T::U8, 3)})
        .values("CNAM", "Tree Data",
                {V("Trunk Flexibility", T::Float, 0), V("Branch Flexibility", T::Float, 4),
                 V("Trunk Amplitude", T::Float, 8), V("Front Amplitude", T::Float, 12),
                 V("Back Amplitude", T::Float, 16), V("Side Amplitude", T::Float, 20),
                 V("Front Frequency", T::Float, 24), V("Back Frequency", T::Float, 28),
                 V("Side Frequency", T::Float, 32), V("Leaf Flexibility", T::Float, 36),
                 V("Leaf Amplitude", T::Float, 40), V("Leaf Frequency", T::Float, 44)});
    b.edit("DUAL").values("DATA", "Data",
                          {V("Projectile", T::FormId, 0), V("Explosion", T::FormId, 4), V("Effect Shader", T::FormId, 8),
                           V("Hit Effect Art", T::FormId, 12), V("Impact Data Set", T::FormId, 16),
                           V("Inherit Scale", T::Flags32, 20, {"Hit Effect Art", "Projectile", "Explosion"})});
    b.edit("ASTP").values("DATA", "Flags", {V("Flags", T::Flags32, 0, {"Family Association"})});
    b.edit("EYES").values("DATA", "Flags",
                          {V("Flags", T::Flags8, 0, {"Playable", "Not Male", "Not Female"})});

    // Every other fixed layout xEdit describes (tools/gen_value_defs.py); the hand-written ones above
    // take precedence. Four parts, each in its own file (RecordValuesGenerated<n>.cpp), in order.
    generatedValues1(d);
    generatedValues2(d);
    generatedValues3(d);
    generatedValues4(d);

    // Partial structs (bytes outside the FormID slots were undescribed) whose value layer is xEdit's
    // complete layout, with its FormID members exactly at the slots the decoder rewrites: every other byte
    // up to the layout's size is a number, flag or unused value xEdit names, so it is described. Bytes past
    // that size (another form version) stay undescribed. WEAP DNAM/FNAM/CRDT, HAZD DNAM, STAT DNAM, ACTI RADR.
    auto describeGaps = [](FieldDef& f) {
        if (!f.partial || !f.valuesComplete || f.valueStride || !f.valueSize || f.values.empty() ||
            f.kind != FieldKind::Struct)
            return;
        std::vector<uint16_t> forms, slots(f.offsets.begin(), f.offsets.end());
        for (const auto& m : f.values)
            if (m.type == ValueType::FormId)
                forms.push_back(m.offset);
        std::sort(forms.begin(), forms.end());
        std::sort(slots.begin(), slots.end());
        if (forms != slots || coveredSize(f.values) != f.valueSize)
            return;
        f.plain = {{0, f.valueSize}};
    };
    for (auto& [sig, rd] : d.records_)
        for (auto& [sub, f] : rd.fields)
            describeGaps(f);
}

} // namespace fo4mx::defbuild
