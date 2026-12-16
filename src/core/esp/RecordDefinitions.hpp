#pragma once

#include "esp/RecordCatalogue.hpp"
#include "esp/Signature.hpp"
#include "esp/StringTables.hpp"

#include <string>
#include <unordered_map>
#include <vector>

namespace fo4mx {

// How the bytes of a subrecord are laid out, as far as FormIDs and strings
// are concerned. The compiler only needs to know where FormIDs live (so they
// can be rewritten) and which fields are localised strings (so they can be
// materialised), so every other value is treated as opaque bytes.
enum class FieldKind : uint8_t {
    Unknown,        // not described: may contain FormIDs (heuristically scanned)
    NoRefs,         // described: numbers / flags / markers, no FormIDs
    ZString,        // inline text
    LString,        // localised string (STRINGS)
    DLString,       // localised string (DLSTRINGS)
    ILString,       // localised string (ILSTRINGS)
    FormId,         // one FormID at offset 0 (size must be 4)
    FormIdArray,    // packed array of FormIDs
    Struct,         // fixed layout, FormIDs at `offsets`
    StructArray,    // packed array of `stride`-byte elements, FormIDs at `offsets` in each
    Vmad,           // Papyrus script attachments
    Condition,      // CTDA
    ObjectTemplate, // OBTS
    OmodData,       // OMOD DATA
    PerkData,       // PERK DATA (meaning depends on the preceding PRKE)
    PerkEntryData,  // PERK EPFD (meaning depends on the preceding EPFT)
    VendorLocation, // FACT PLVD
    TopicData,      // PDTO: type 0 = topic (FormID at +4), type 1 = 4-character subtype
    GameSetting,    // GMST DATA: a localised string when the Editor ID starts with 's', else a number
    Navmesh,        // NAVM NVNM: navmesh geometry (parent world/cell, edge links, door links)
    PrecutMap,      // NAVM MNAM: references with the triangles cut for them
    NavmeshInfo,    // NAVI NVMI: one navmesh's connections, island data and pathing cell
    PrecomputedPathing, // NAVI NVPP: precomputed paths and road markers
    PackageValue,   // PACK CNAM: the combat style before the data inputs, a data input value after
    PackageLocation, // PACK PLDT: location type, then a FormID for references, cells, objects, keywords
    PackageTarget,  // PACK PTDA: target type, then a FormID for references, objects, keywords
    ResponseData,   // INFO TRDA: emotion keyword (FFFFFFFF = none, as xEdit), response number, sound
    SceneHeadtracking, // SCEN HTID: a sound in a radio action (type 6), alias IDs in a dialogue action
    SoundDescriptorData, // SNDR BNAM: the base descriptor (an AutoWeapon descriptor), else numbers
    EffectShaderData, // EFSH DNAM: ambient sound (and addon models in the old format), by layout size
    FurnitureMarkers, // FURN/TERM SNAM: markers (offset, rotation, keyword at +16, entry types): 24 or 20 bytes each
    BookData,       // BOOK DNAM: flags, "teaches" (a FormID only for actor value, spell or perk), text offset
    PackageInputName, // PACK BNAM: a data input's name (text) right after its index (UNAM); else undecoded
};

// How two plugins' edits of a field combine during merging.
enum class MergeMode : uint8_t {
    Scalar,   // whole value; last changer wins
    Set,      // list of unique items; additions and removals merge
    Multiset, // list allowing duplicates (leveled list entries)
    Keyed,    // list keyed by the first FormID; values per key merge
};

// Value layer: what the bytes of a field mean, member by member (names and types from xEdit's
// definitions). Optional and descriptive only: FormID positions above stay the source of truth for
// compiling, and a field without members is still read whole (shown as bytes).
enum class ValueType : uint8_t { U8, U16, U32, I8, I16, I32, Float, FormId, Flags8, Flags16, Flags32, Enum8, Enum32, Bytes };
struct ValueMember {
    std::string name;
    ValueType type = ValueType::U32;
    uint16_t offset = 0;
    uint16_t size = 0;               // Bytes: length
    std::vector<std::string> labels; // Flags: bit names (bit 0 first); Enum: value names (0 first)
};

// Bytes a member occupies (its type's width; Bytes: its own size).
uint16_t valueMemberSize(const ValueMember& m);

struct FieldDef {
    FieldKind kind = FieldKind::Unknown;
    std::vector<uint16_t> offsets; // Struct / StructArray FormID offsets
    uint16_t stride = 0;           // StructArray element size
    uint16_t arrayStart = 0;       // StructArray: header bytes before the first element (no FormIDs)
    // StructArray: a uint32 count at `skipCountAt` gives `skipCount * skipStride` more bytes before the
    // first element (CELL XCRI: a counted list of mesh IDs precedes the references).
    uint16_t skipCountAt = 0xFFFF;
    uint16_t skipStride = 0;
    uint16_t requiredSize = 0;     // FormId / Struct: expected size (0 = any)
    bool partial = false;          // bytes outside `offsets` may hold undescribed FormIDs
    std::vector<std::pair<uint16_t, uint16_t>> plain; // partial structs: [begin, end) known to hold no FormIDs
    MergeMode merge = MergeMode::Scalar;
    Signature countSig;            // count subrecord written before this list (KSIZ, LLCT)
    uint8_t countWidth = 0;        // byte width of the count subrecord
    Signature companion;           // subrecord that belongs to each list item (COED after LVLO)
    std::string label;             // display name (xEdit's), when known
    std::vector<ValueMember> values; // value layer: named members (empty: not described value by value)
    uint16_t valueStride = 0;        // value layer: the members repeat every `valueStride` bytes (arrays)
    uint16_t valueSize = 0;          // value layer: bytes the members cover (one element for arrays)
    bool valuesComplete = false;     // value layer: the members are the whole layout (sizes can be checked)

    bool isLocalized() const
    {
        return kind == FieldKind::LString || kind == FieldKind::DLString || kind == FieldKind::ILString;
    }
    StringFileKind stringFile() const
    {
        return kind == FieldKind::DLString   ? StringFileKind::DLStrings
               : kind == FieldKind::ILString ? StringFileKind::ILStrings
                                             : StringFileKind::Strings;
    }
    // Lists spread over repeated subrecords (LNAM, LVLO) as opposed to arrays packed in one.
    bool isRepeatedList() const
    {
        return merge != MergeMode::Scalar && kind != FieldKind::FormIdArray && kind != FieldKind::StructArray;
    }
    bool isPackedArray() const { return kind == FieldKind::FormIdArray || kind == FieldKind::StructArray; }
};

// A run of subrecords that only make sense together (a model and its
// texture hashes, a condition list, an effect list). Regions are compared and
// merged atomically.
struct RegionDef {
    std::string name;
    std::vector<Signature> start;
    std::vector<Signature> members;
    Signature end; // optional terminator consumed as the last member

    bool startsWith(Signature s) const;
    bool contains(Signature s) const;
};

// What an asset path subrecord loads, which also fixes the folder the engine resolves it against.
enum class AssetRole : uint8_t { None, Mesh, Texture, Material, Sound, Icon };
const char* assetRoleName(AssetRole r);
const char* assetRoot(AssetRole r); // "meshes\\", ...; empty for None

struct RecordDef {
    Signature signature;
    std::string name;
    bool compilable = false;
    bool layout = false; // every subrecord that can hold a FormID is described (compilable when the catalogue allows)
    std::unordered_map<Signature, FieldDef> fields;
    std::vector<RegionDef> regions;
    std::unordered_map<Signature, AssetRole> assets; // overrides the common asset subrecords (None = not a path)
};

// Runtime profile: which game build the definitions describe.
enum class RuntimeProfile : uint8_t { OldGen_1_10_163, NextGen };

class RecordDefinitions {
public:
    static const RecordDefinitions& get(RuntimeProfile profile = RuntimeProfile::OldGen_1_10_163);

    const std::string& profileName() const { return profileName_; }
    // Changes whenever any definition changes (layouts, the value layer, names, how a type is handled).
    uint64_t fingerprint() const { return fingerprint_; }
    // Changes whenever what decides how records of type `s` decode, compare and merge changes: its own
    // definition and the parts every type reads. Keys the build cache's work on records of that type, so an
    // update that changes one type's definition recomputes only that type.
    uint64_t typeFingerprint(Signature s) const;
    const RecordDef* record(Signature s) const;
    // Record-specific definition first, then the common one. Never null.
    const FieldDef& field(Signature record, Signature sub) const;
    bool isCompilable(Signature s) const;
    const std::vector<Signature>& compilableTypes() const { return compilable_; }
    std::string recordName(Signature s) const;

    // The record type catalogue: names, categories, placement, group order and strategy.
    const RecordCatalogue& catalogue() const { return catalogue_ ? *catalogue_ : RecordCatalogue::get(); }
    const CatalogueEntry* catalogueEntry(Signature s) const { return catalogue().find(s); }
    // The catalogue's strategy where the layout supports it: Specialised or Winner only with a layout
    // (then compilable), Candidate only with a layout, Preserve otherwise.
    MergeStrategy strategy(Signature s) const;
    // Compiled with fields merged (Specialised), as opposed to winner-only or not at all.
    bool mergesFields(Signature s) const { return strategy(s) == MergeStrategy::Specialised; }
    // Only overrides of the type are compiled; new records of it keep their plugin out.
    bool overridesOnly(Signature s) const;
    // A full layout exists (compiled types and candidates): the definition check covers it.
    bool hasLayout(Signature s) const;
    // Plain-language support level for display ("Compiled", "Preserved: ...", "Unknown record type").
    std::string supportSummary(Signature s) const;
    // Catalogue rows marked Specialised, Winner or Candidate that have no layout (should be empty).
    const std::vector<Signature>& strategyWithoutLayout() const { return strategyWithoutLayout_; }

    // What the subrecord `sub` of a `record` loads as an asset path, if anything.
    AssetRole assetRole(Signature record, Signature sub) const;

    // Condition functions whose parameters are FormIDs.
    // Condition function parameters (xEdit's table): 0 = not a FormID, 1 = a FormID, 2 = a FormID
    // unless the condition's "use aliases" (0x02) or "use packdata" (0x08) flag makes it an index.
    uint8_t conditionParam(uint16_t function, int param) const;
    bool conditionFunctionKnown(uint16_t function) const;

    // Constructed by the profile builders.
    RecordDefinitions() = default;
    std::string profileName_;
    std::unordered_map<Signature, FieldDef> common_;
    std::unordered_map<Signature, RecordDef> records_;
    std::vector<Signature> compilable_;
    std::unordered_map<uint16_t, uint8_t> conditionFormParams_; // param1 | param2 << 4 (classes above)
    std::unordered_map<Signature, std::string> names_;
    std::unordered_map<Signature, AssetRole> commonAssets_;
    const RecordCatalogue* catalogue_ = nullptr;
    std::vector<Signature> strategyWithoutLayout_;
    uint64_t fingerprint_ = 0;
    uint64_t sharedFingerprint_ = 0;
    std::unordered_map<Signature, uint64_t> typeFingerprints_;
    // Generated value layouts not applied because they disagree with the FormID positions above.
    std::vector<std::string> valueConflicts_;

    // Compiling a type needs both a layout here and Specialised or Winner in the catalogue.
    void applyCatalogue(const RecordCatalogue& catalogue);
    void computeFingerprint();
};

// Where xEdit expects subrecord `sub` within a `record` (its position in xEdit's Fallout 4 definition,
// tools/gen_subrecord_order.py), or -1 when the record type or the subrecord is not listed. Used to
// place a field the written version lacks; never to reorder fields it holds.
int subrecordRank(Signature record, Signature sub);

} // namespace fo4mx
