// Record layouts for Fallout 4 1.10.163, part of buildOldGen (RecordDefinitions.cpp): camera shots to placed references and the rest (CAMS onwards).

#include "esp/RecordDefinitionsBuild.hpp"

namespace fo4mx::defbuild {

void oldGenLayoutsPart3(RecordDefinitions& d, Builder& b)
{
    (void)d;
    const FieldDef spellList = spellListDef();
    b.record("CAMS", "Camera Shot", true)
        .field("DATA", noRefs())
        .field("MNAM", formId())   // image space modifier
        .conditionRegion()
        .modelRegions();
    b.record("CPTH", "Camera Path", true)
        .field("ANAM", structAt({0, 4}, 8)) // parent, previous
        .field("DATA", noRefs())
        .field("SNAM", formIdList(MergeMode::Multiset)) // camera shots
        .conditionRegion();
    b.record("SPGD", "Shader Particle Geometry", true).field("DATA", noRefs()).field("MNAM", zstring());
    b.record("SCCO", "Scene Collection", true)
        .field("QNAM", formId())   // quest
        .field("SNAM", formId())   // scene
        .field("XNAM", noRefs())   // coordinates
        .field("VNAM", unknown())  // undecoded in xEdit: scanned
        .add(region("Scene", {"SNAM"}, {"SNAM", "XNAM"}));
    // Package, from xEdit's PACK. Data inputs, the procedure tree and the begin/end/change events
    // repeat the same subrecords, so everything from PKDT on is one region, kept in order exactly.
    // CNAM is the combat style before the first data input and a value after it; PLDT and PTDA hold
    // a FormID only for some types; the script data has package fragments, decoded in full.
    std::initializer_list<const char*> packageBody = {
        "PKDT", "PSDT", "CITC", "CTDA", "CIS1", "CIS2", "IDLF", "IDLC", "IDLT", "IDLA", "IDLB",
        "CNAM", "QNAM", "PKCU",                                                        // header
        "ANAM", "BNAM", "PDTO", "PLDT", "PTDA", "TPIC", "UNAM", "PNAM", "XNAM",        // data inputs
        "PRCB", "FNAM", "PKC2", "PFO2", "PFOR",                                        // procedure tree
        "POBA", "POEA", "POCA", "INAM"};                                               // events
    b.record("PACK", "Package", true)
        .field("PKDT", noRefs())   // flags, type, interrupt override, speed
        .field("PSDT", noRefs())   // schedule
        .field("IDLF", noRefs())
        .field("IDLC", noRefs())
        .field("IDLT", noRefs())
        .field("IDLA", formIdArray(MergeMode::Multiset)) // idle animations
        .field("IDLB", unknown())  // undecoded in xEdit: scanned
        .field("CNAM", special(FieldKind::PackageValue))
        .field("QNAM", formId())   // owner quest
        .field("PKCU", structAt({4}, 12)) // data input count, package template, version counter
        .field("ANAM", zstring())  // data input type, branch type
        .field("BNAM", special(FieldKind::PackageInputName)) // data input name after UNAM; else undecoded: scanned
        .field("PDTO", special(FieldKind::TopicData))
        .field("PLDT", special(FieldKind::PackageLocation))
        .field("PTDA", special(FieldKind::PackageTarget))
        .field("TPIC", formId())   // dialogue topic
        .field("UNAM", noRefs())   // data input index
        .field("PNAM", noRefs())   // data input flags, procedure type
        .field("XNAM", noRefs())   // marker
        .field("PRCB", noRefs())   // branch count, flags
        .field("FNAM", noRefs())   // procedure flags
        .field("PKC2", noRefs())   // data input index
        .field("PFO2", noRefs())   // flags override
        .field("PFOR", unknown())  // undecoded in xEdit: scanned
        .field("POBA", noRefs())
        .field("POEA", noRefs())
        .field("POCA", noRefs())
        .field("INAM", formId())   // idle
        .add(region("Package", packageBody, packageBody));
    b.record("LCTN", "Location", true)
        .field("ANAM", noRefs()) // xEdit: actor fade mult (float)
        .field("ACPR", structArray(12, {0, 4})) // persistent references: ref, world/cell, grid
        .field("LCPR", structArray(12, {0, 4}))
        .field("RCPR", formIdArray())
        .field("ACUN", structArray(12, {0, 4, 8})) // unique NPCs: NPC, actor ref, location
        .field("LCUN", structArray(12, {0, 4, 8}))
        .field("RCUN", formIdArray())
        .field("ACSR", structArray(16, {0, 4, 8})) // special references: type, ref, world/cell, grid
        .field("LCSR", structArray(16, {0, 4, 8}))
        .field("RCSR", formIdArray())
        .field("ACEC", structAt({0}))  // worldspace, then cell coordinates
        .field("LCEC", structAt({0}))
        .field("RCEC", structAt({0}))
        .field("ACID", formIdArray())  // initially disabled references
        .field("LCID", formIdArray())
        .field("ACEP", structArray(12, {0, 4})) // enable parents: ref, parent, flags
        .field("LCEP", structArray(12, {0, 4}))
        .field("PNAM", formId())   // parent location
        .field("NAM1", formId())   // music
        .field("FNAM", formId())   // unreported crime faction
        .field("MNAM", formId())   // world location marker
        .field("RNAM", noRefs())
        .field("CNAM", noRefs());
    b.record("CSTY", "Combat Style", true) // numbers and flags only
        .field("CSGD", noRefs())
        .field("CSRA", noRefs()) // xEdit: ranged accuracy mult (float)
        .field("CSMD", unknown())  // undecoded in xEdit: scanned
        .field("CSME", noRefs())
        .field("CSCR", noRefs())
        .field("CSLR", noRefs())
        .field("CSCV", noRefs()) // xEdit: cover search distance mult (float, default 0.5)
        .field("CSFL", noRefs())
        .field("DATA", noRefs());
    b.record("WATR", "Water", true)
        .field("ANAM", noRefs())
        .field("FNAM", noRefs())
        .field("TNAM", formId())   // material
        .field("SNAM", formId())   // open sound
        .field("XNAM", formId())   // consume spell
        .field("YNAM", formId())   // contact spell
        .field("INAM", formId())   // image space
        .field("DATA", noRefs())
        .field("DNAM", noRefs())   // visual data
        .field("GNAM", noRefs())
        .field("NAM0", noRefs())
        .field("NAM1", noRefs())
        .field("NAM2", zstring())  // noise textures
        .field("NAM3", zstring())
        .field("NAM4", zstring());
    b.record("REGN", "Region", true)
        .field("RCLR", noRefs())
        .field("WNAM", formId())   // worldspace
        .field("RPLI", noRefs())
        .field("RPLD", noRefs())   // area points
        .field("RDAT", noRefs())   // data entry header
        .field("RDMO", formId())   // music
        .field("RDSA", structArray(12, {0})) // sounds: sound, flags, chance
        .field("RDMP", lstring())  // map name
        .field("RDOT", structArray(52, {0})) // objects
        .field("RDGS", structArray(8, {0}))  // grasses
        .field("RDWT", structArray(12, {0, 8})) // weathers: weather, chance, global
        .field("RLDM", noRefs())
        .field("ANAM", noRefs())
        .add(region("Region Data Entry", {"RDAT"}, {"RDAT", "ICON", "RDMO", "RDSA", "RDMP", "RDOT", "RDGS", "RDWT", "RLDM", "ANAM"}));
    b.record("DEBR", "Debris", true).field("DATA", noRefs()); // percentage, model file, collision; MODT is common
    // RACE: several subrecords repeat with different roles (empty gender markers, strings); each is
    // described by what it can hold in any position (NAM2: empty marker or the collar texture set).
    b.record("RACE", "Race", true)
        .field("SPCT", noRefs())
        .field("SPLO", spellList)  // actor effects
        .field("WNAM", formId())   // skin
        .field("BOD2", noRefs())   // biped body template
        // Data: severable / explodable explosion, debris, impact data set; crippling; subsegment explosion.
        .field("DATA", structAt({146, 150, 154, 158, 162, 166, 176, 180, 184, 188}, 200))
        .field("MNAM", noRefs())   // male marker
        .field("FNAM", noRefs())   // female marker
        .field("ANAM", zstring())  // skeletal model
        .field("NAM0", noRefs())
        .field("NAM1", noRefs())
        .field("NAM2", structAt({0})) // empty marker, or the collar texture set
        .field("NAM3", noRefs())
        .field("MTNM", zstring())  // movement type names
        .field("VTCK", formIdArray(MergeMode::Multiset)) // voices: male, female
        .field("HCLF", formIdArray(MergeMode::Multiset)) // default hair colours: male, female
        .field("TINL", noRefs())
        .field("PNAM", noRefs())
        .field("UNAM", noRefs())   // FaceGen clamps
        .field("ATKR", formId())   // attack race
        .field("ATKD", structAt({8}, 44))
        .field("ATKE", zstring())
        .field("ATKW", formId())
        .field("ATKS", formId())
        .field("ATKT", zstring())
        .field("INDX", noRefs())   // body / head part index
        .field("GNAM", formId())   // body part data
        .field("NAM4", formId())   // impact material type
        .field("NAM5", formId())   // impact data set
        .field("NAM7", formId())   // dismember blood art
        .field("CNAM", formId())   // meat cap texture set
        .field("ONAM", formId())   // open corpse sound
        .field("LNAM", formId())   // close corpse sound
        .field("NAME", zstring())  // biped object names
        .field("RBPC", formIdArray(MergeMode::Multiset)) // biped object conditions (AVIF)
        .field("MTYP", formId())   // movement type override
        .field("SPED", noRefs())
        .field("VNAM", noRefs())   // equipment flags
        .field("QNAM", formId())   // equip slot
        .field("ZNAM", zstring())  // equip slot node (not the common combat style FormID)
        .field("UNWP", formId())   // unarmed weapon
        .field("PHTN", zstring())
        .field("PHWT", noRefs())   // phoneme targets
        .field("WKMV", formId())
        .field("SWMV", formId())
        .field("FLMV", formId())
        .field("SNMV", formId())   // base movement defaults
        .field("NNAM", noRefs())   // neck fat adjustments
        .field("HEAD", formId())   // head part
        .field("RPRM", formIdList(MergeMode::Multiset)) // race presets
        .field("RPRF", formIdList(MergeMode::Multiset))
        .field("AHCM", formIdList(MergeMode::Multiset)) // hair colours
        .field("AHCF", formIdList(MergeMode::Multiset))
        .field("FTSM", formIdList())  // face details
        .field("FTSF", formIdList())
        .field("DFTM", formId())   // default face texture
        .field("DFTF", formId())
        .field("TTGP", lstring())  // tint group / option name
        .field("TETI", noRefs())
        .field("TTEF", noRefs())
        .field("TTET", zstring())  // tint textures
        .field("TTEB", noRefs())
        .field("TTEC", structArray(14, {0})) // template colours: colour, alpha, index, blend
        .field("TTED", noRefs())
        .field("TTGE", noRefs())
        .field("MPGN", zstring())  // morph groups
        .field("MPPC", noRefs())
        .field("MPPI", noRefs())
        .field("MPPN", lstring())
        .field("MPPM", zstring())
        .field("MPPT", formId())   // morph preset texture
        .field("MPPF", noRefs())
        .field("MPPK", noRefs())
        .field("MPGS", noRefs())
        .field("FMRI", noRefs())   // face morphs
        .field("FMRN", lstring())
        .field("WMAP", zstring())  // wrinkle map
        .field("NAM8", formId())   // morph race
        .field("RNAM", formId())   // armour race
        .field("SRAC", formId())   // subgraph template race
        .field("SADD", formId())   // subgraph additive race
        .field("SAKD", formIdList(MergeMode::Multiset)) // subgraph actor keywords
        .field("SGNM", zstring())
        .field("SAPT", zstring())
        .field("STKD", formIdList(MergeMode::Multiset)) // subgraph target keywords
        .field("SRAF", noRefs())
        .field("PTOP", noRefs())
        .field("NTOP", noRefs())
        .field("MSID", noRefs())
        .field("MSM0", zstring())
        .field("MSM1", zstring())
        .field("MLSI", noRefs())
        .field("HNAM", zstring())  // hair colour lookup texture
        .field("HLTX", zstring())
        .field("QSTI", formId())   // dialogue quest
        .field("BMMP", noRefs())   // bone scale data
        .field("BSMP", noRefs())
        .field("BSMB", zstring())
        .field("BSMS", noRefs())
        .add(region("Attack", {"ATKD"}, {"ATKD", "ATKE", "ATKW", "ATKS", "ATKT"}));
    // SCEN: phases, actors and actions. HTID is an actor ID array, an empty marker or a sound FormID
    // depending on the action type, so it is left undescribed (scanned).
    b.record("SCEN", "Scene", true)
        .field("FNAM", noRefs())
        .field("HNAM", noRefs())   // phase markers
        .field("NAM0", zstring())  // phase / action name
        .field("NEXT", noRefs())
        .field("WNAM", noRefs())
        .field("SCQS", noRefs())   // set parent quest stage
        .field("ALID", noRefs())   // actor (alias) IDs
        .field("LNAM", noRefs())
        .field("DNAM", noRefs())
        .field("ANAM", noRefs())   // action type
        .field("INAM", noRefs())
        .field("SNAM", noRefs())   // start phase / timer
        .field("ENAM", noRefs())
        .field("DATA", formId())   // topic
        .field("DMAX", noRefs())
        .field("DMIN", noRefs())
        .field("CRIS", noRefs())
        .field("DEMO", noRefs())
        .field("DEVA", noRefs())
        .field("HTID", special(FieldKind::SceneHeadtracking))
        .field("DTID", noRefs())   // NPC headtracking actor IDs
        .field("VENC", formId())
        .field("PLVD", formId())
        .field("JOUT", formId())
        .field("DALC", formId())   // dialogue subtypes (keywords)
        .field("ONAM", formId())   // audio output override
        .field("PNAM", formId())   // parent quest / anim archetype / package
        .field("TNAM", noRefs())
        .field("PTOP", formId())
        .field("NTOP", formId())
        .field("NETO", formId())
        .field("QTOP", formId())   // player responses (topics)
        .field("NPOT", formId())
        .field("NNGT", formId())
        .field("NNUT", formId())
        .field("NQUT", formId())   // NPC responses (topics)
        .field("NPOS", formId())
        .field("NNGS", formId())
        .field("NNUS", formId())
        .field("NQUS", formId())   // NPC response subtypes (keywords)
        .field("DTGT", noRefs())
        .field("STSC", formId())   // topic
        .field("LCEP", formId())   // start scene
        .field("INTT", noRefs())
        .field("SSPN", zstring())
        .field("VNAM", noRefs())   // actor behaviour settings
        .field("CNAM", noRefs())
        .field("ACTV", noRefs())
        .field("NNAM", zstring())  // notes
        .field("XNAM", noRefs())
        .conditionRegion();
    b.record("DIAL", "Dialog Topic", true)
        .field("PNAM", noRefs())   // priority
        .field("BNAM", formId())   // branch
        .field("QNAM", formId())   // quest
        .field("KNAM", formId())   // keyword
        .field("DATA", noRefs())   // flags, category, subtype
        .field("SNAM", noRefs())   // subtype name (4 characters)
        .field("TIFC", noRefs());  // info count
    b.record("INFO", "Dialog response", true)
        .field("ENAM", noRefs())   // response flags
        .field("TPIC", formId())   // previous topic
        .field("PNAM", formId())   // previous INFO
        .field("DNAM", formId())   // shared INFO
        .field("GNAM", formId())   // INFO group
        .field("IOVR", zstring())  // override file name
        .field("TRDA", special(FieldKind::ResponseData)) // response data: emotion keyword (FFFFFFFF = none), sound
        .field("NAM1", FieldDef{FieldKind::ILString}) // response text (dialogue strings)
        .field("NAM2", zstring())
        .field("NAM3", zstring())
        .field("NAM4", zstring())
        .field("SNAM", formId())   // speaker idle
        .field("LNAM", formId())   // listener idle
        .field("TNAM", noRefs())
        .field("NAM9", noRefs())   // text hash
        .field("SRAF", formId())   // camera path
        .field("WZMD", noRefs())
        .field("RNAM", lstring())  // prompt (STRINGS, unlike the other INFO strings)
        .field("ANAM", formId())   // speaker
        .field("TSCE", formId())   // start scene
        .field("ALFA", noRefs())
        .field("ONAM", formId())   // audio output override
        .field("GREE", noRefs())
        .field("TIQS", noRefs())
        .field("NAM0", zstring())  // start scene phase
        .field("INCC", noRefs())   // challenge
        .field("MODQ", formId())   // reset global
        .field("INAM", noRefs())   // subtitle priority
        .add(region("Response", {"TRDA"}, {"TRDA", "NAM1", "NAM2", "NAM3", "NAM4", "SNAM", "LNAM", "TNAM", "NAM9", "SRAF", "WZMD"}))
        .conditionRegion();
    // Large references: cell Y, X, a 32-bit count, then (reference, Y, X) entries.
    FieldDef largeRefs = structArray(8, {0}, MergeMode::Scalar);
    largeRefs.arrayStart = 8;
    b.record("WRLD", "Worldspace", true)
        .field("RNAM", largeRefs)
        .field("MHDT", noRefs())   // max height data
        .field("WCTR", noRefs())   // fixed centre cell
        .field("LTMP", formId())   // interior lighting
        .field("XEZN", formId())   // encounter zone
        .field("XLCN", formId())   // location
        .field("WNAM", formId())   // parent worldspace
        .field("PNAM", noRefs())   // parent flags
        .field("CNAM", formId())   // climate
        .field("NAM2", formId())   // water
        .field("NAM3", formId())   // LOD water
        .field("NAM4", noRefs())
        .field("DNAM", noRefs())   // land data
        .field("ICON", zstring())  // map image
        .field("MNAM", noRefs())   // map data
        .field("ONAM", noRefs())   // map offset
        .field("NAMA", noRefs())
        .field("DATA", noRefs())   // flags
        .field("NAM0", noRefs())
        .field("NAM9", noRefs())   // object bounds
        .field("ZNAM", formId())   // music
        .field("NNAM", zstring())
        .field("XWEM", zstring())
        .field("TNAM", zstring())
        .field("UNAM", zstring())  // HD LOD textures
        .field("WLEV", noRefs())
        .field("OFST", noRefs())
        .field("CLSZ", noRefs())
        .modelRegions(); // cloud model
    // Cell, from xEdit's CELL definition. XCRI: mesh count, reference count, the mesh IDs, then
    // (reference, mesh ID) pairs. Precombined meshes are found by the cell's defining plugin
    // (Precombined\<plugin>\<cell>_<mesh>_OC.nif), so an override never changes where they are.
    FieldDef combinedRefs = structArray(8, {0}, MergeMode::Scalar);
    combinedRefs.arrayStart = 8;
    combinedRefs.skipCountAt = 0;
    combinedRefs.skipStride = 4;
    b.record("CELL", "Cell", true)
        .field("DATA", noRefs())   // flags
        .field("VISI", noRefs())   // previs timestamp
        .field("RVIS", formId())   // in previs file of (cell)
        .field("PCMB", noRefs())   // precombined timestamp
        .field("XCLC", noRefs())   // grid
        .field("XCLL", noRefs())   // lighting
        .field("CNAM", noRefs())   // precombined object level XY
        .field("ZNAM", noRefs())   // precombined object level Z
        .field("TVDT", noRefs())   // terrain visibility
        .field("MHDT", noRefs())   // max height data
        .field("LTMP", formId())   // lighting template
        .field("XCLW", noRefs())   // water height
        .field("XCLR", formIdArray()) // regions
        .field("XLCN", formId())   // location
        .field("XWCN", noRefs())   // water current count
        .field("XWCU", noRefs())   // water current velocities
        .field("XCWT", formId())   // water
        .field("XOWN", structAt({0})) // owner
        .field("XRNK", noRefs())   // faction rank
        .field("XILL", formId())   // lock list
        .field("XILW", structAt({0}, 16)) // exterior LOD: worldspace, offsets
        .field("XWEM", zstring())  // water environment map
        .field("XCCM", formId())   // sky/weather from region
        .field("XCAS", formId())   // acoustic space
        .field("XEZN", formId())   // encounter zone
        .field("XCMO", formId())   // music type
        .field("XCIM", formId())   // image space
        .field("XGDR", formId())   // god rays
        .field("XPRI", formIdArray(MergeMode::Scalar)) // previs reference index
        .field("XCRI", combinedRefs); // combined reference index
    b.record("LAND", "Landscape", true)
        .field("DATA", noRefs())
        .field("VNML", noRefs())   // normals
        .field("VHGT", noRefs())   // heights
        .field("VCLR", noRefs())   // vertex colours
        .field("BTXT", structAt({0}, 8)) // base layer: landscape texture, quadrant, layer
        .field("ATXT", structAt({0}, 8)) // alpha layer header
        .field("VTXT", noRefs())   // alpha layer data
        .field("MPCD", noRefs());  // hi-res heightfield

    // Placed references (REFR, ACHR and the placed projectile types), from xEdit's REFR, ACHR and
    // ReferenceRecord definitions. They live inside cells, so they are analysed and checked, never compiled.
    auto placed = [&](const char* sig, const char* name) -> Builder& {
        b.record(sig, name, true)
            .field("NAME", formId())   // base object / projectile
            .field("XEZN", formId())   // encounter zone
            .field("XHTW", noRefs())
            .field("XFVC", noRefs())
            .field("XPWR", structAt({0}))   // reflected / refracted by: water reference, type
            .field("XLKR", structAt({0, 4})) // linked reference: keyword, reference
            .field("XAPD", noRefs())
            .field("XAPR", structAt({0}, 8)) // activate parent: reference, delay
            .field("XASP", formId())   // acoustic parent
            .field("XATP", noRefs())
            .field("XAMC", noRefs())
            .field("XLKT", noRefs())
            .field("XLYR", formId())   // layer
            .field("XMSP", formId())   // material swap
            .field("XRFG", formId())   // reference group
            .field("XCVR", noRefs())
            .field("XESP", structAt({0}, 8)) // enable parent: reference, flags
            .field("XOWN", structAt({0}))    // owner (Fallout 4: owner, unused, no crime)
            .field("XRNK", noRefs())
            .field("XRGD", noRefs())   // ragdoll bones
            .field("XRGB", noRefs())
            .field("XHLT", noRefs())
            .field("XHLP", noRefs())   // health (float; e.g. 455AC000 = 3500.0 on an ACHR)
            .field("XEMI", formId())   // emittance
            .field("XMBR", formId())   // multibound reference
            .field("XIS2", noRefs())
            .field("XIBS", noRefs())
            .field("XLRT", formIdArray()) // location ref types
            .field("XLRL", formId())   // location reference
            .field("XSCL", noRefs())
            .field("XLOD", noRefs())
            .field("XLTW", formIdList()) // lit water
            .field("XPRD", noRefs())   // patrol idle time
            .field("XPPA", noRefs())
            .field("INAM", formId())   // patrol idle / image space
            .field("PDTO", special(FieldKind::TopicData)) // topic, or a 4-character subtype
            .field("XLCN", formId())   // persistent location
            .field("XLCM", noRefs())
            .field("XCNT", noRefs())
            .field("XRDS", noRefs())
            .field("XATR", formId())   // attach ref
            .field("XWCN", noRefs())
            .field("XWCU", noRefs())   // water current velocities
            .field("XPLK", structAt({0})) // spline connection
            .field("XACT", noRefs())   // action flag
            .field("XLOC", structAt({4})) // lock: level, key
            .field("ONAM", noRefs())   // open by default
            .field("DATA", noRefs())   // position, rotation
            .field("MNAM", zstring()); // comments
        return b;
    };
    placed("REFR", "Placed Object")
        .field("XMBO", noRefs())
        .field("XPRM", noRefs())   // primitive
        .field("XPOD", formIdArray(MergeMode::Multiset)) // portals: origin, destination
        .field("XPTL", noRefs())
        .field("XORD", formIdArray(MergeMode::Multiset)) // linked occlusion references
        .field("XOCP", noRefs())
        .field("XRMR", noRefs())
        .field("LNAM", formId())   // room lighting template
        .field("XLRM", formIdList()) // linked rooms
        .field("XMBP", noRefs())
        .field("XLIG", noRefs())   // light data
        .field("XALP", noRefs())
        .field("XTEL", structAt({0, 32})) // teleport: door, position/rotation, flags, transition interior
        .field("XTNM", formId())   // teleport location name
        .field("XRDO", noRefs())   // radio
        .field("XBSD", noRefs())   // spline
        .field("XPDD", noRefs())   // projected decal
        .field("XSPC", formId())   // spawn container
        .field("XLIB", formId())   // leveled item base object
        .field("XTRI", noRefs())   // collision layer index
        .field("XNDP", structAt({0}, 8)) // navmesh door link: navmesh, triangle
        .field("XMRK", noRefs())
        .field("FNAM", noRefs())   // map flags
        .field("TNAM", noRefs())   // map marker type
        .field("XWPG", noRefs())
        .field("XWPN", structAt({0, 4, 8}, 12)) // power grid connection: node, node, line
        .field("XCVL", noRefs())
        .field("XCZR", formId())   // water current reference
        .field("XCZC", formId())   // water current cell
        .field("XCZA", unknown()); // undecoded in xEdit: scanned
    placed("ACHR", "Placed NPC").field("TNAM", formId()); // patrol topic
    for (auto [sig, name] : {std::pair{"PARW", "Placed Arrow"}, {"PBAR", "Placed Barrier"}, {"PBEA", "Placed Beam"},
                             {"PCON", "Placed Cone/Voice"}, {"PFLA", "Placed Flame"}, {"PGRE", "Placed Projectile"},
                             {"PHZD", "Placed Hazard"}, {"PMIS", "Placed Missile"}})
        placed(sig, name);

    // Asset paths beyond the common model and icon subrecords. Names of every other record type
    // come from the catalogue (resources/record_catalogue.csv).
    // In armours and armour addons MODL holds FormIDs (armatures, additional races), not a mesh.
    b.edit("ARMO").asset("MODL", AssetRole::None);
    b.edit("ARMA").asset("MODL", AssetRole::None);
    b.edit("TXST");
    for (const char* t : {"TX00", "TX01", "TX02", "TX03", "TX04", "TX05", "TX06", "TX07"})
        b.asset(t, AssetRole::Texture);
    b.asset("MNAM", AssetRole::Material);
    // BNAM only names the material being replaced; the replacement (SNAM) is what loads.
    b.edit("MSWP").asset("SNAM", AssetRole::Material);
    b.edit("SNDR").asset("ANAM", AssetRole::Sound);
    b.edit("EFSH").asset("NAM7", AssetRole::Texture).asset("NAM8", AssetRole::Texture).asset("NAM9", AssetRole::Texture);
    b.edit("LIGH").asset("NAM0", AssetRole::Texture);
    b.edit("PROJ").asset("NAM1", AssetRole::Mesh);
    b.edit("AMMO").asset("NAM1", AssetRole::Mesh); // shell casing model
}

} // namespace fo4mx::defbuild
