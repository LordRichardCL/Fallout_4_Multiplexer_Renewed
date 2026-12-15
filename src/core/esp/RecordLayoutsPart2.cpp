// Record layouts for Fallout 4 1.10.163, part of buildOldGen (RecordDefinitions.cpp): actor values to camera records (AVIF onwards).

#include "esp/RecordDefinitionsBuild.hpp"

namespace fo4mx::defbuild {

void oldGenLayoutsPart2(RecordDefinitions& d, Builder& b)
{
    (void)d;
    b.record("AVIF", "Actor Value", true)
        .field("ANAM", lstring()) // abbreviation
        .field("NAM0", noRefs())  // default value
        .field("AVFL", noRefs())  // flags
        .field("NAM1", noRefs()); // type

    b.record("EQUP", "Equip Type", true)
        .field("PNAM", formIdArray(MergeMode::Set)) // slot parents
        .field("DATA", noRefs()); // flags

    b.record("LSCR", "Load Screen", true)
        .field("DESC", lstring()) // the one DESC read from STRINGS, not DLSTRINGS (xEdit's localization rules)
        .field("NNAM", formId()) // loading screen model (static)
        .field("TNAM", formId()) // transform
        .field("ZNAM", noRefs()) // xEdit: zoom min, max (floats); not the common put-down sound
        .field("ONAM", noRefs()) // xEdit: rotation min, max (int16)
        .conditionRegion();

    b.record("DMGT", "Damage Type", true).field("DNAM", structArray(8, {0, 4}, MergeMode::Scalar)); // actor value, spell

    b.record("ZOOM", "Zoom", true).field("GNAM", structAt({8}, 24)); // FOV, overlay, image space, offset

    b.record("AMDL", "Aim Model", true).field("DNAM", noRefs()); // cone of fire and recoil numbers

    b.record("ARTO", "Art Object", true).field("DNAM", noRefs()).modelRegions(); // art type

    b.record("EFSH", "Effect Shader", true)
        .field("DNAM", special(FieldKind::EffectShaderData))
        .field("NAM7", zstring()) // holes texture
        .field("NAM8", zstring()) // membrane palette
        .field("NAM9", zstring()) // particle palette
        .modelRegions();

    b.record("MATO", "Material Object", true).modelRegions();

    b.record("FLOR", "Flora", true)
        .field("PNAM", noRefs())
        .field("FNAM", noRefs())
        .field("PFIG", formId()) // ingredient
        .field("SNAM", formId()) // harvest sound
        .field("PFPC", noRefs()) // seasonal ingredient chances
        .modelRegions();

    b.record("KSSM", "Sound Keyword Mapping", true)
        .field("DNAM", formId())                  // primary descriptor
        .field("ENAM", formId())                  // exterior tail
        .field("VNAM", formId())                  // VATS descriptor
        .field("TNAM", noRefs())                  // VATS threshold
        .field("RNAM", structAt({4}, 8))          // reverb class, sound descriptor
        .field("KNAM", formIdList(MergeMode::Set)); // keywords

    b.record("LCRT", "Location Reference Type", true).field("CNAM", noRefs());

    b.record("RFCT", "Visual Effect", true).field("DATA", structAt({0, 4}, 12)); // art object, effect shader, flags

    b.record("TRNS", "Transform", true).field("DATA", noRefs()); // position, rotation, scale, zoom

    b.record("DFOB", "Default Object", true).field("DATA", formId());

    b.record("CLFM", "Color", true).field("CNAM", noRefs()).field("FNAM", noRefs()).conditionRegion();

    // Stage 4 candidates, transcribed from xEdit's wbDefinitionsFO4.pas (every subrecord it defines
    // for the type). Whether they compile, and how, is set by the catalogue: they start as Candidate
    // and become Winner (compiled, winning version taken whole) once the definition check confirms
    // them on a real load order.
    b.record("AACT", "Action", true)
        .field("CNAM", noRefs())   // colour
        .field("DNAM", zstring())  // notes
        .field("TNAM", noRefs())   // keyword type
        .field("DATA", formId());  // attraction rule
    b.record("ASPC", "Acoustic Space", true)
        .field("SNAM", formId())   // looping sound
        .field("RDAT", formId())   // region sound
        .field("BNAM", formId())   // environment type (REVB)
        .field("XTRI", noRefs())
        .field("WNAM", noRefs());
    b.record("COLL", "Collision Layer", true)
        .field("BNAM", noRefs())
        .field("FNAM", noRefs())   // debug colour
        .field("GNAM", noRefs())   // flags
        .field("MNAM", zstring())  // name
        .field("INTV", noRefs())
        .field("CNAM", formIdArray()); // collides with
    b.record("SNCT", "Sound Category", true)
        .field("FNAM", noRefs())
        .field("PNAM", formId())   // parent category
        .field("ONAM", formId())   // menu slider category
        .field("VNAM", noRefs())
        .field("UNAM", noRefs())
        .field("MNAM", noRefs())
        .field("CNAM", noRefs());
    b.record("SOPM", "Sound Output Model", true)
        .field("NAM1", noRefs())
        .field("MNAM", noRefs())
        .field("VNAM", noRefs())
        .field("ONAM", noRefs())
        .field("ATTN", noRefs())
        .field("ENAM", formId());  // effect chain (AECH)
    b.record("REVB", "Reverb Parameters", true).field("DATA", noRefs()).field("ANAM", noRefs());
    b.record("LAYR", "Layer", true).field("PNAM", formId());
    b.record("MOVT", "Movement Type", true)
        .field("MNAM", zstring())
        .field("SPED", noRefs())   // speeds (floats; layout depends on form version)
        .field("INAM", noRefs())
        .field("JNAM", noRefs())
        .field("LNAM", noRefs());
    b.record("LGTM", "Lighting Template", true)
        .field("DATA", noRefs())   // colours, fog and fade distances
        .field("DALC", noRefs())   // directional ambient colours
        .field("WGDR", formId());  // god rays
    b.record("GDRY", "God Rays", true).field("DATA", noRefs());
    b.record("LENS", "Lens Flare", true)
        .field("CNAM", noRefs())
        .field("LFSP", noRefs())   // sprite count
        .field("DNAM", zstring())  // sprite ID
        .field("FNAM", zstring())  // texture
        .field("LFSD", noRefs());
    b.record("STAG", "Animation Sound Tag Set", true).field("TNAM", structAt({0})); // sound, then the action text
    b.record("AECH", "Audio Effect Chain", true).field("KNAM", noRefs()).field("DNAM", noRefs());
    b.record("OVIS", "Object Visibility Manager", true).field("INDX", formId()).field("DATA", noRefs());
    b.record("DOBJ", "Default Object Manager", true).field("DNAM", structArray(8, {4})); // (use, object) pairs
    b.record("ANIO", "Animated Object", true).field("BNAM", zstring()); // model subrecords are common

    // Stage 5 candidates, in the order the Blocking Types ranking of a real load order put them, from
    // xEdit's wbDefinitionsFO4.pas. GMST is left out: string settings store localized string IDs
    // depending on their Editor ID, which the field model cannot express.
    b.record("ADDN", "Addon Node", true)
        .field("DATA", noRefs())   // addon index (NIFs refer to it by index)
        .field("SNAM", formId())   // sound
        .field("LNAM", formId())   // light
        .field("DNAM", noRefs());  // particle cap, flags
    b.record("HDPT", "Head Part", true)
        .field("DATA", noRefs())   // flags
        .field("PNAM", noRefs())   // type
        .field("HNAM", formIdList()) // extra parts
        .field("NAM0", noRefs())   // part type
        .field("NAM1", zstring())  // part file name
        .field("TNAM", formId())   // texture set
        .field("CNAM", formId())   // colour
        .field("RNAM", formId())   // valid races (form list)
        .conditionRegion();
    b.record("IMAD", "Image Space Adapter", true).field("DNAM", noRefs());
    // Interpolator arrays only (no FormIDs). YNAM is listed so the common YNAM (a FormID) does not apply.
    for (const char* sub : {"BNAM", "VNAM", "TNAM", "NAM3", "RNAM", "SNAM", "UNAM", "NAM1", "NAM2", "WNAM", "XNAM",
                            "YNAM", "NAM5", "NAM6", "NAM4"})
        b.field(sub, noRefs());
    for (uint32_t i = 0; i <= 0x14; ++i) { // index byte + "IAD": HDR and cinematic multiply / add interpolators
        const uint32_t iad = (uint32_t('I') << 8) | (uint32_t('A') << 16) | (uint32_t('D') << 24);
        b.field(Signature(iad | i), noRefs());
        b.field(Signature(iad | (i + 0x40)), noRefs());
    }
    b.record("LTEX", "Landscape Texture", true)
        .field("TNAM", formId())   // texture set
        .field("MNAM", formId())   // material type
        .field("HNAM", noRefs())   // havok data
        .field("GNAM", formIdList()); // grasses
    b.record("GRAS", "Grass", true).field("DATA", noRefs());
    b.record("IMGS", "Image Space", true)
        .field("ENAM", noRefs())
        .field("HNAM", noRefs())
        .field("CNAM", noRefs())
        .field("TNAM", noRefs())
        .field("DNAM", noRefs())
        .field("TX00", zstring()); // LUT texture
    b.record("BPTD", "Body Part Data", true)
        .field("BPTN", lstring())  // part name
        .field("BPNN", zstring())
        .field("BPNT", zstring())
        // Node data: debris, explosions, impact data sets, actor value and crippling effects.
        .field("BPND", structAt({4, 8, 16, 20, 52, 56, 67, 79, 83, 87, 91}, 101))
        .field("NAM1", zstring())
        .field("NAM4", zstring())
        .field("NAM5", noRefs())   // model info
        .field("ENAM", zstring())
        .field("FNAM", zstring())
        .field("BNAM", formId())   // dismember blood art
        .field("INAM", formId())   // blood impact material
        .field("JNAM", formId())   // cripple blood impact material
        .field("CNAM", formId())   // meat cap texture set
        .field("NAM2", formId())   // collar texture set
        .field("DNAM", zstring()); // twist variable prefix

    // Stage 7a: NPC_, transcribed from xEdit's wbDefinitionsFO4.pas (and the shared wbFaction,
    // wbActorSounds and wbNPCTemplateActorEntry). The catalogue compiles only overrides of it: new
    // NPCs are tied to their plugin by FaceGen data stored under the plugin's name.
    FieldDef npcFaction = structAt({0}); // faction, rank (no padding in Fallout 4)
    npcFaction.merge = MergeMode::Keyed;
    const FieldDef cnto = containerItems();
    const FieldDef spellList = spellListDef();
    FieldDef perk = structAt({0}); // perk, rank
    perk.merge = MergeMode::Keyed;
    perk.countSig = S("PRKZ");
    perk.countWidth = 4;
    b.record("NPC_", "Non-Player Character", true)
        .field("ACBS", noRefs())   // configuration: flags, levels, template flags
        .field("SNAM", npcFaction)
        .field("INAM", formId())   // death item
        .field("VTCK", formId())   // voice type
        .field("TPLT", formId())   // default template
        .field("LTPT", formId())   // legendary template
        .field("LTPC", formId())   // legendary chance (global)
        .field("TPTA", structAt({0, 4, 8, 12, 16, 20, 24, 28, 32, 36, 40, 44, 48}, 52)) // template actors
        .field("RNAM", formId())   // race
        .field("SPCT", noRefs())
        .field("SPLO", spellList)  // actor effects
        .field("WNAM", formId())   // skin
        .field("ANAM", formId())   // far away model
        .field("ATKR", formId())   // attack race
        .field("ATKD", structAt({8}, 44)) // attack data: spell at +8
        .field("ATKE", zstring())
        .field("ATKW", formId())   // weapon slot
        .field("ATKS", formId())   // required slot
        .field("ATKT", zstring())
        .field("SPOR", formId())
        .field("OCOR", formId())
        .field("GWOR", formId())
        .field("ECOR", formId())
        .field("FCPL", formId())
        .field("RCLR", formId())   // override package lists
        .field("PRKZ", noRefs())
        .field("PRKR", perk)
        .field("FTYP", formId())   // forced location ref type
        .field("NTRM", formId())   // native terminal
        .field("COCT", noRefs())
        .field("CNTO", cnto)       // inventory
        .field("COED", structPlain({0}, {{8, 12}}))
        .field("AIDT", noRefs())   // AI data
        .field("PKID", formIdList(MergeMode::Multiset)) // packages (ordered)
        .field("CNAM", formId())   // class
        .field("SHRT", lstring())  // short name
        .field("DATA", noRefs())   // marker
        .field("DNAM", noRefs())   // calculated health, action points, far away distance
        .field("PNAM", formIdList()) // head parts
        .field("HCLF", formId())   // hair colour
        .field("BCLF", formId())   // facial hair colour
        .field("ZNAM", formId())   // combat style
        .field("GNAM", formId())   // gift filter
        .field("NAM5", unknown())  // undecoded in xEdit: scanned
        .field("NAM6", noRefs())
        .field("NAM7", noRefs())
        .field("NAM4", noRefs())   // height
        .field("MWGT", noRefs())   // weight
        .field("NAM8", noRefs())   // sound level
        .field("CS2H", noRefs())
        .field("CS2K", formId())   // sound keyword
        .field("CS2D", formId())   // sound
        .field("CS2E", noRefs())
        .field("CS2F", noRefs())
        .field("CSCR", formId())   // inherits sounds from
        .field("PFRN", formId())   // power armour stand
        .field("DOFT", formId())   // default outfit
        .field("SOFT", formId())   // sleeping outfit
        .field("DPLT", formId())   // default package list
        .field("CRIF", formId())   // crime faction
        .field("FTST", formId())   // head texture
        .field("QNAM", noRefs())   // texture lighting
        .field("MSDK", noRefs())   // morph keys
        .field("MSDV", noRefs())   // morph values
        .field("TETI", noRefs())   // tint layer index
        .field("TEND", noRefs())   // tint layer data
        .field("MRSV", noRefs())   // body morph regions
        .field("FMRI", noRefs())   // face morph index
        .field("FMRS", noRefs())   // face morph values
        .field("FMIN", noRefs())   // morph intensity
        .add(region("Attack", {"ATKD"}, {"ATKD", "ATKE", "ATKW", "ATKS", "ATKT"}))
        .add(region("Sound", {"CS2K"}, {"CS2K", "CS2D"}))
        .add(region("Tint Layer", {"TETI"}, {"TETI", "TEND"}))
        .add(region("Face Morph", {"FMRI"}, {"FMRI", "FMRS"}))
        .modelRegions();

    // WTHR, from xEdit's wbDefinitionsFO4.pas and the shared weather definitions
    // (wbDefinitionsCommon.pas, Fallout 4 branches).
    FieldDef weatherSound = structAt({0}, 8); // sound, type
    weatherSound.merge = MergeMode::Multiset;
    b.record("WTHR", "Weather", true)
        .field("LNAM", noRefs())   // max cloud layers
        .field("MNAM", formId())   // precipitation (SPGD)
        .field("NNAM", formId())   // visual effect (RFCT)
        .field("ONAM", noRefs())
        .field("RNAM", noRefs())
        .field("QNAM", noRefs())   // cloud speeds
        .field("PNAM", noRefs())   // cloud colours
        .field("JNAM", noRefs())   // cloud alphas
        .field("NAM0", noRefs())   // weather colours
        .field("NAM4", noRefs())
        .field("FNAM", noRefs())   // fog distance
        .field("DATA", noRefs())   // wind, transitions, flags, lightning colour
        .field("NAM1", noRefs())   // disabled cloud layers
        .field("SNAM", weatherSound)
        .field("TNAM", formIdList()) // sky statics
        .field("IMSP", formIdArray(MergeMode::Scalar)) // image spaces per time of day: 4, or 8 from form version 111
        .field("WGDR", structAt({0, 4, 8, 12, 16, 20, 24, 28}, 32)) // god rays per time of day
        .field("DALC", noRefs())   // directional ambient colours
        .field("GNAM", formId())   // sun glare lens flare
        .field("UNAM", structAt({0, 8})) // magic: lightning strike spell, weather activate spell
        .field("VNAM", noRefs())
        .field("WNAM", noRefs())
        .modelRegions(); // aurora model
    // Cloud texture layers: "00TX" .. "?0TX", "@0TX", "A0TX" .. "O0TX" (32 layers).
    for (int i = 0; i < 32; ++i) {
        const char c = static_cast<char>(i < 17 ? '0' + i : 'A' + (i - 17));
        const char sub[5] = {c, '0', 'T', 'X', 0};
        b.field(sub, zstring());
    }

    // Further types requested for analysis, transcribed from xEdit's wbDefinitionsFO4.pas. All start as
    // Candidates: described for conflict analysis and the definition check, compiled only once confirmed.
    b.record("VTYP", "Voice Type", true).field("DNAM", noRefs());
    b.record("ECZN", "Encounter Zone", true).field("DATA", structAt({0, 4}, 12)); // owner, location, levels
    b.record("RFGP", "Reference Group", true)
        .field("NNAM", zstring())
        .field("RNAM", formId())   // reference
        .field("PNAM", formId());  // pack-in
    b.record("PKIN", "Pack-In", true)
        .field("FLTR", zstring())
        .field("CNAM", formId())   // cell
        .field("VNAM", noRefs());
    b.record("CLAS", "Class", true).field("DATA", noRefs()); // FULL, DESC, ICON, PRPS are common
    b.record("CLMT", "Climate", true)
        .field("WLST", structArray(12, {0, 8})) // weather, chance, global
        .field("FNAM", zstring())  // sun texture
        .field("GNAM", zstring())  // sun glare texture
        .field("TNAM", noRefs());  // timing
    b.record("DLBR", "Dialog Branch", true)
        .field("QNAM", formId())   // quest
        .field("TNAM", noRefs())
        .field("DNAM", noRefs())
        .field("SNAM", formId());  // starting topic
    b.record("IDLE", "Idle Animation", true)
        .field("DNAM", zstring())  // behaviour graph
        .field("ENAM", zstring())  // animation event
        .field("ANAM", structAt({0, 4}, 8)) // parent, previous
        .field("DATA", noRefs())
        .field("GNAM", zstring())  // animation file
        .conditionRegion();
    b.record("MUSC", "Music Type", true)
        .field("FNAM", noRefs())
        .field("PNAM", noRefs())
        .field("WNAM", noRefs())
        .field("TNAM", formIdArray(MergeMode::Multiset)); // tracks
    b.record("MUST", "Music Track", true)
        .field("CNAM", noRefs())
        .field("FLTV", noRefs())
        .field("DNAM", noRefs())
        .field("ANAM", zstring())  // track file
        .field("BNAM", zstring())  // finale file
        .field("LNAM", noRefs())   // loop data
        .field("FNAM", noRefs())   // xEdit: cue points (array of floats)
        .field("SNAM", formIdArray(MergeMode::Multiset)) // tracks
        .conditionRegion();
    b.record("RELA", "Relationship", true).field("DATA", structAt({0, 4, 12}, 16)); // parent, child, association
    b.record("IDLM", "Idle Marker", true)
        .field("IDLF", noRefs())
        .field("IDLC", noRefs())
        .field("IDLT", noRefs())
        .field("IDLA", formIdArray(MergeMode::Multiset)) // animations
        .field("IDLB", unknown())  // undecoded in xEdit: scanned
        .field("PNAM", formId())   // anim archetype keyword
        .field("QNAM", formId())   // flavour anim keyword
        .modelRegions();
    b.record("TACT", "Talking Activator", true)
        .field("PNAM", unknown())  // undecoded in xEdit: scanned
        .field("SNAM", formId())   // looping sound
        .field("FNAM", unknown())  // undecoded in xEdit: scanned
        .field("VNAM", formId())   // voice type
        .modelRegions();
    b.record("FSTS", "Footstep Set", true)
        .field("XCNT", noRefs())   // counts
        .field("DATA", formIdArray(MergeMode::Multiset)); // footsteps
    b.record("FSTP", "Footstep", true).field("DATA", formId()).field("ANAM", zstring());
    b.record("MATT", "Material Type", true)
        .field("PNAM", formId())   // parent
        .field("MNAM", zstring())
        .field("CNAM", noRefs())
        .field("BNAM", noRefs())
        .field("FNAM", noRefs())
        .field("HNAM", formId())   // havok impact data set
        .field("ANAM", zstring()); // breakable FX
    FieldDef categoryMultiplier = structAt({0}, 8); // category, multiplier
    categoryMultiplier.merge = MergeMode::Keyed;
    b.record("SCSN", "Audio Category Snapshot", true)
        .field("PNAM", noRefs())
        .field("CNAM", categoryMultiplier);
    b.record("BNDS", "Bendable Spline", true).field("DNAM", noRefs()).field("TNAM", formId());
    b.record("SMEN", "Story Manager Event Node", true)
        .field("PNAM", formId())   // parent node
        .field("SNAM", formId())   // previous node
        .field("DNAM", noRefs())
        .field("XNAM", noRefs())
        .field("ENAM", noRefs())   // event type
        .conditionRegion();
    // Story manager quest and branch nodes (xEdit SMQN, SMBN). SMQN lists its quests: NNAM quest,
    // RNAM hours until reset, kept in order.
    // Game setting: its value's type follows the first letter of its Editor ID (xEdit GMST).
    b.record("GMST", "Game Setting", true).field("DATA", special(FieldKind::GameSetting));
    // Navmeshes (xEdit NAVM, NAVI). NVNM: geometry, edge links to other navmeshes, door links;
    // MNAM: references with the triangles cut for them. NAVI holds one NVMI per navmesh (its
    // connections, island data and pathing cell), the precomputed paths and the deleted navmeshes.
    b.record("NAVM", "Navmesh", true)
        .field("NVNM", special(FieldKind::Navmesh))
        .field("ONAM", formIdArray()) // base objects
        .field("PNAM", noRefs())      // preferred connector vertices
        .field("NNAM", noRefs())      // non-connector vertices
        .field("MNAM", special(FieldKind::PrecutMap));
    b.record("NAVI", "Navmesh Info Map", true)
        .field("NVER", noRefs()) // version
        .field("NVMI", special(FieldKind::NavmeshInfo))
        .field("NVPP", special(FieldKind::PrecomputedPathing))
        .field("NVSI", formIdArray()); // deleted navmeshes
    b.record("SMBN", "Story Manager Branch Node", true)
        .field("PNAM", formId())   // parent node
        .field("SNAM", formId())   // previous node
        .field("DNAM", noRefs())
        .field("XNAM", noRefs())
        .conditionRegion();
    b.record("SMQN", "Story Manager Quest Node", true)
        .field("PNAM", formId())   // parent node
        .field("SNAM", formId())   // previous node
        .field("DNAM", noRefs())
        .field("XNAM", noRefs())   // max concurrent quests
        .field("MNAM", noRefs())   // number of quests to run
        .field("HNAM", noRefs())   // hours until reset
        .field("QNAM", noRefs())   // quest count
        .field("NNAM", formId())   // quest
        .field("RNAM", noRefs())   // hours until reset
        .conditionRegion()
        .add(region("Quests", {"QNAM", "NNAM"}, {"QNAM", "NNAM", "RNAM"}));

    // Quest, from xEdit's QUST. Stages, objectives and aliases repeat the same subrecords (each alias
    // has its own keyword and inventory lists), so everything from DNAM on is one region, kept in
    // order exactly; its FormIDs are still found and rewritten by the fields below. The script data
    // (VMAD) has quest fragments and alias scripts, decoded in full.
    std::initializer_list<const char*> questBody = {
        "DNAM", "ENAM", "LNAM", "XNAM", "QTGL", "FLTR", "CTDA", "CIS1", "CIS2", "NEXT",
        "INDX", "QSDT", "NAM2", "CNAM", "NAM0",                                   // stages, log entries
        "QOBJ", "FNAM", "NNAM", "QSTA",                                           // objectives
        "ANAM", "ALST", "ALLS", "ALCS", "ALID", "ALFI", "ALFR", "ALUA", "ALFA", "ALRT", "ALEQ", "ALEA",
        "ALCO", "ALCA", "ALCL", "ALNA", "ALNT", "ALFE", "ALFD", "ALCC", "KSIZ", "KWDA", "COCT", "CNTO",
        "SPOR", "OCOR", "GWOR", "ECOR", "ALLA", "ALDN", "ALFV", "ALDI", "ALSP", "ALFC", "ALPC", "VTCK",
        "ALED", "ALFL", "KNAM", "ALMI",                                           // aliases
        "GNAM", "SNAM"};
    b.record("QUST", "Quest", true)
        .field("DNAM", noRefs())   // flags, priority, delay, type
        .field("ENAM", noRefs())   // event
        .field("LNAM", formId())   // location
        .field("XNAM", formId())   // completion XP global
        .field("QTGL", formIdList()) // text display globals
        .field("NEXT", noRefs())   // marker between dialogue and story manager conditions
        .field("INDX", noRefs())   // stage index, flags
        .field("QSDT", noRefs())   // log entry flags
        .field("NAM2", zstring())  // note
        .field("CNAM", lstring())  // log entry
        .field("NAM0", formId())   // next quest
        .field("QOBJ", noRefs())   // objective index
        .field("FNAM", noRefs())   // objective or alias flags
        .field("NNAM", lstring())  // objective display text
        .field("QSTA", structAt({8})) // target: alias, flags, keyword
        .field("ANAM", noRefs())   // next alias ID
        .field("ALST", noRefs())   // reference alias ID
        .field("ALLS", noRefs())   // location alias ID
        .field("ALCS", noRefs())   // ref collection alias ID
        .field("ALID", zstring())  // alias name
        .field("ALFI", noRefs())
        .field("ALFR", formId())   // specific reference
        .field("ALUA", formId())   // unique actor
        .field("ALFA", noRefs())
        .field("ALRT", formId())   // location ref type
        .field("ALEQ", formId())   // external alias quest
        .field("ALEA", noRefs())
        .field("ALCO", formId())   // create reference to object
        .field("ALCA", noRefs())
        .field("ALCL", noRefs())
        .field("ALNA", noRefs())
        .field("ALNT", noRefs())
        .field("ALFE", noRefs())
        .field("ALFD", noRefs())
        .field("ALCC", noRefs())
        .field("COCT", noRefs())
        .field("CNTO", structAt({0}, 8)) // item, count
        .field("SPOR", formId())   // override package lists
        .field("OCOR", formId())
        .field("GWOR", formId())
        .field("ECOR", formId())
        .field("ALLA", structArray(8, {0}, MergeMode::Scalar)) // linked aliases: keyword, alias
        .field("ALDN", formId())   // display name
        .field("ALFV", formId())   // forced voice
        .field("ALDI", formId())   // death item
        .field("ALSP", formId())   // spell
        .field("ALFC", formId())   // faction
        .field("ALPC", formId())   // package
        .field("VTCK", formId())   // voice types
        .field("ALED", noRefs())   // alias end
        .field("ALFL", formId())   // specific location
        .field("KNAM", formId())   // keyword
        .field("ALMI", noRefs())
        .field("GNAM", formId())   // quest group
        .field("SNAM", zstring())  // SWF file
        .add(region("Quest", questBody, questBody));
}

} // namespace fo4mx::defbuild
