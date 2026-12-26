// Pipeline tests: the FormID reference, record access, export runs, archives and relinked configs.

#include "PipelineFixtures.hpp"
#include "Test.hpp"

using namespace fo4mx;
using namespace fo4mx::fixtures;

// ---- The FormID reference (Editor IDs of the base-game masters) ----

namespace {

// The same format tools/build_formid_reference.py writes.
void writeReference(const std::filesystem::path& file,
                    const std::vector<std::pair<std::string, std::vector<std::tuple<uint32_t, std::string, bool>>>>& plugins)
{
    BinaryWriter payload;
    payload.write<uint32_t>(static_cast<uint32_t>(plugins.size()));
    for (const auto& [name, rows] : plugins) {
        payload.write<uint16_t>(static_cast<uint16_t>(name.size()));
        for (char ch : name)
            payload.write<uint8_t>(static_cast<uint8_t>(ch));
        payload.write<uint32_t>(static_cast<uint32_t>(rows.size()));
        uint32_t maxId = 0;
        for (const auto& r : rows)
            maxId = std::max(maxId, std::get<0>(r));
        payload.write<uint32_t>(maxId);
    }
    std::vector<std::tuple<uint32_t, std::string, bool>> all;
    for (size_t p = 0; p < plugins.size(); ++p)
        for (const auto& [id, edid, over] : plugins[p].second)
            all.emplace_back(uint32_t(p) << 24 | id, edid, over);
    std::sort(all.begin(), all.end());
    std::string text;
    payload.write<uint32_t>(static_cast<uint32_t>(all.size()));
    for (const auto& [key, edid, over] : all) {
        payload.write<uint32_t>(key);
        payload.write<uint32_t>(static_cast<uint32_t>(text.size()) | (over ? 0x80000000u : 0u));
        text += edid;
        text += '\0';
    }
    payload.write<uint32_t>(static_cast<uint32_t>(text.size()));
    for (char ch : text)
        payload.write<uint8_t>(static_cast<uint8_t>(ch));
    auto body = payload.take();
    auto packed = zlibDeflate(body);
    BinaryWriter out;
    for (char ch : std::string("FO4XREF", 8))
        out.write<uint8_t>(static_cast<uint8_t>(ch));
    out.write<uint32_t>(1);
    out.write<uint32_t>(static_cast<uint32_t>(body.size()));
    out.write<uint32_t>(static_cast<uint32_t>(packed.size()));
    for (int i = 0; i < 32; ++i)
        out.write<uint8_t>(0);
    auto bytes = out.take();
    bytes.insert(bytes.end(), packed.begin(), packed.end());
    writeBytes(file, bytes);
}

} // namespace

TEST(formid_reference_shipped_file_reads_and_looks_up)
{
    const auto file = std::filesystem::path(FO4MX_SOURCE_DIR) / "resources" / FormIdReference::kFileName;
    auto ref = FormIdReference::load(file);
    CHECK_EQ(ref.plugins().size(), size_t(7));
    CHECK_EQ(ref.plugins()[0].name, std::string("Fallout4.esm"));
    CHECK_EQ(ref.plugins()[0].sourceRows, uint32_t(1549265));
    CHECK_EQ(ref.size(), size_t(141537));
    CHECK_EQ(ref.sourceSha256().size(), size_t(64));
    auto a = ref.find("fallout4.esm", 0x0C38F9); // plugin names in any letter case
    CHECK_EQ(a.size(), size_t(1));
    CHECK(a.size() == 1 && a[0].editorId == "MinDefendCastleWallsBreached" && !a[0].baseGameOverride);
    CHECK(ref.find("Fallout4.esm", 0x24A003).size() == 1 &&
          ref.find("Fallout4.esm", 0x24A003)[0].editorId == "sWorkshopMenuLogicText");
    // A DLC row is either its own record or its override of the Fallout4.esm record with that id.
    auto dlc = ref.find("DLCRobot.esm", 0x00DBC3);
    CHECK_EQ(dlc.size(), size_t(2));
    bool own = false, over = false;
    for (const auto& e : dlc) {
        own |= e.editorId == "DLC01Scrappable_EatOTronic01Dirty" && !e.baseGameOverride;
        over |= e.editorId == "CambridgeConstructionSiteExt02" && e.baseGameOverride;
    }
    CHECK(own && over);
    CHECK(ref.find("Fallout4.esm", 0x0E9610).empty()); // a placed reference without an Editor ID
    CHECK(ref.find("NotAMaster.esp", 0x000800).empty());
    CHECK(!ref.entries("DLCworkshop01.esm").empty());
}

// The FormID reference built into the programs is the shipped file, byte for byte.
TEST(formid_reference_built_in_matches_the_shipped_file)
{
    const auto built = FormIdReference::builtIn();
    CHECK(built.has_value()); // FO4MX_EMBED_REFERENCE is on by default
    if (!built)
        return;
    const auto file = FormIdReference::load(std::filesystem::path(FO4MX_SOURCE_DIR) / "resources" / FormIdReference::kFileName);
    CHECK_EQ(built->size(), file.size());
    CHECK_EQ(built->sourceSha256(), file.sourceSha256());
    CHECK(built->find("Fallout4.esm", 0x0C38F9).size() == 1 &&
          built->find("Fallout4.esm", 0x0C38F9)[0].editorId == "MinDefendCastleWallsBreached");
}

TEST(formid_reference_rejects_damaged_files)
{
    auto dir = tempDir("formidref_bad");
    // No file beside the program: the copy built into it (the same data), when it is built in.
    const auto missing = FormIdReference::tryLoad(dir / "missing.bin");
    CHECK(missing.has_value() == FormIdReference::builtIn().has_value());
    writeFile(dir / "bad.bin", "not a reference file at all, just text that is long enough to have a header");
    bool threw = false;
    try {
        FormIdReference::load(dir / "bad.bin");
    } catch (const std::exception&) {
        threw = true;
    }
    CHECK(threw);
    // A valid file cut short.
    writeReference(dir / "ok.bin", {{"Fallout4.esm", {{0x800, "A", false}}}});
    auto bytes = slurp(dir / "ok.bin");
    writeFile(dir / "short.bin", bytes.substr(0, bytes.size() - 3));
    threw = false;
    try {
        FormIdReference::load(dir / "short.bin");
    } catch (const std::exception&) {
        threw = true;
    }
    CHECK(threw);
    CHECK_EQ(FormIdReference::load(dir / "ok.bin").size(), size_t(1));
}

TEST(definition_check_compares_the_base_game_with_the_reference)
{
    auto root = buildInstall("formidref_compare");
    // buildInstall's Fallout4.esm defines 0x800 BaseKeyword, 0x801 BaseKeyword2, 0x900 Ammo10mm, ...
    writeReference(root / "ref.bin", {{"Fallout4.esm",
                                       {{0x800, "BaseKeyword", false},
                                        {0x801, "SomethingElse", false},
                                        {0x999, "NotThere", false}}},
                                      {"DLCRobot.esm", {{0x800, "Robot", false}}}});
    auto cfg = configFor(root);
    cfg.formIdReference = root / "ref.bin";
    Pipeline p(cfg);
    p.scan();
    auto ref = FormIdReference::load(cfg.formIdReference);
    auto cmp = compareWithReference(ref, p.session());
    CHECK_EQ(cmp.plugins.size(), size_t(1)); // DLCRobot.esm is not in this load order
    const auto& f4 = cmp.plugins[0];
    CHECK_EQ(f4.compared, size_t(3));
    CHECK_EQ(f4.matched, size_t(1));
    CHECK_EQ(f4.different, size_t(1));
    CHECK_EQ(f4.missing, size_t(1));
    CHECK(f4.extra >= 1); // Ammo10mm and others the reference does not list
    CHECK(!cmp.agrees());

    auto check = p.checkDefinitions();
    bool warned = false;
    for (const auto& is : check.report.issues)
        if (is.category == "Reference Check" && is.severity == Severity::Warning)
            warned |= is.message.find("SomethingElse") != std::string::npos &&
                      is.message.find("NotThere") != std::string::npos;
    CHECK(warned);

    // A reference that agrees gives one Info line, no warning.
    writeReference(root / "ref.bin", {{"Fallout4.esm", {{0x800, "BaseKeyword", false}, {0x801, "basekeyword2", false}}}});
    auto again = p.checkDefinitions();
    size_t infos = 0, warnings = 0;
    for (const auto& is : again.report.issues)
        if (is.category == "Reference Check")
            (is.severity == Severity::Info ? infos : warnings)++;
    CHECK_EQ(infos, size_t(1));
    CHECK_EQ(warnings, size_t(0));
}

// ---- Record access: the gaps against xEdit closed ----

TEST(new_record_definitions_locate_their_formids)
{
    const auto& defs = RecordDefinitions::get();
    for (const char* t : {"ASTP", "DLVW", "DUAL", "EYES", "LVSP", "TREE"})
        CHECK(defs.isCompilable(Signature::fromString(t)));
    CHECK(!defs.isCompilable(Signature::fromString("NOCM"))); // even xEdit only knows its data as bytes
    std::vector<uint8_t> dual(24, 0);
    for (uint32_t i = 0; i < 5; ++i)
        storeLE<uint32_t>(dual.data() + i * 4, 0x01000800 + i);
    auto dl = decodeLayout(defs, Signature("DUAL"), {Subrecord(Signature("DATA"), dual)});
    CHECK_EQ(dl.formIdSlots.size(), size_t(5));
    CHECK(dl.heuristic.empty());
    auto lv = decodeLayout(defs, Signature("LVSP"), {lvlo(1, 0x01000900, 1)});
    CHECK_EQ(lv.formIdSlots.size(), size_t(1));
    CHECK(lv.formIdSlots.size() == 1 && lv.formIdSlots[0].offset == 4);
    auto tr = decodeLayout(defs, Signature("TREE"),
                           {u32("PFIG", 0x01000800), u32("SNAM", 0x01000801), raw("PFPC", {1, 2, 3, 4}),
                            raw("CNAM", std::vector<uint8_t>(48, 0))});
    CHECK_EQ(tr.formIdSlots.size(), size_t(2));
    CHECK(tr.heuristic.empty());
    auto dv = decodeLayout(defs, Signature("DLVW"), {u32("QNAM", 0x01000800), u32("BNAM", 0x01000801), u32("BNAM", 0x01000802)});
    CHECK_EQ(dv.formIdSlots.size(), size_t(3));
}

TEST(plugin_header_reads_onam_and_the_tree_matches_the_traversal)
{
    auto dir = tempDir("recordtree");
    // A worldspace with an exterior cell holding a placed reference, plus a plain record.
    writePlugin(dir / "Tree.esm", {"Fallout4.esm"},
                {record("KYWD", 0x01000800, {zs("EDID", "K")}),
                 record("WRLD", 0x01000801, {zs("EDID", "World")}),
                 record("CELL", 0x01000802, {zs("EDID", "Cell"), raw("XCLC", std::vector<uint8_t>(12, 0))}),
                 record("REFR", 0x01000803, {u32("NAME", 0x01000800)})},
                RecordFlags::Master);
    auto file = PluginFile::load(dir / "Tree.esm");
    size_t records = 0, groups = 0;
    file.forEachRecord([&](const RecordLocation&) {
        ++records;
        return true;
    });
    file.forEachGroup([&](const GroupHeader&, uint32_t) { ++groups; });
    size_t treeRecords = 0, treeGroups = 0, maxDepth = 0;
    std::function<void(const std::vector<PluginNode>&, size_t)> walk = [&](const std::vector<PluginNode>& nodes, size_t depth) {
        maxDepth = std::max(maxDepth, depth);
        for (const auto& n : nodes) {
            (n.kind == PluginNode::Kind::Group ? treeGroups : treeRecords)++;
            walk(n.children, depth + 1);
        }
    };
    auto tree = file.tree();
    walk(tree, 0);
    CHECK(!tree.empty() && tree[0].kind == PluginNode::Kind::Record && tree[0].record.signature == sig::TES4);
    CHECK_EQ(treeRecords, records + 1); // + the TES4 header
    CHECK_EQ(treeGroups, groups);
    CHECK(maxDepth >= 4); // WRLD group > world children > block > sub-block > cell children ...
    bool refrFound = false;
    std::function<void(const std::vector<PluginNode>&)> find = [&](const std::vector<PluginNode>& nodes) {
        for (const auto& n : nodes) {
            refrFound |= n.kind == PluginNode::Kind::Record && n.record.signature == Signature("REFR");
            find(n.children);
        }
    };
    find(tree);
    CHECK(refrFound);

    // ONAM: the master records an ESM overrides, read into the header (and still kept for writing).
    Record tes4 = file.recordAt(0);
    BinaryWriter onam;
    onam.write<uint32_t>(0x00012345);
    onam.write<uint32_t>(0x0000ABCD);
    tes4.subrecords.emplace_back(Signature("ONAM"), onam.take());
    auto h = PluginHeader::fromRecord(tes4);
    CHECK_EQ(h.overriddenForms.size(), size_t(2));
    CHECK(h.overriddenForms.size() == 2 && h.overriddenForms[1] == 0x0000ABCD);
    bool kept = false;
    for (const auto& sr : h.toRecord().subrecords)
        kept |= sr.signature == Signature("ONAM");
    CHECK(kept);
}

TEST(referenced_by_covers_every_version_of_every_record)
{
    auto root = buildInstall("referencedby");
    auto cfg = configFor(root);
    Pipeline p(cfg);
    p.scan();
    auto& s = p.session();
    const auto* modA = s.findPlugin("ModA.esp");
    const auto* f4 = s.findPlugin("Fallout4.esm");
    // ModA_Gun is used by ModA's recipe, ModB's form list and ModB's leveled list.
    auto gun = refs::referencedBy(s, FormKey{modA->index, 0x000801});
    std::set<std::string> who;
    for (const auto& r : gun)
        who.insert(s.records[r.record].signature.str() + "@" + s.pluginName(s.records[r.record].plugin) + ":" +
                   r.via.str());
    CHECK(who.count("COBJ@ModA.esp:CNAM"));
    CHECK(who.count("FLST@ModB.esp:LNAM"));
    CHECK(who.count("LVLI@ModB.esp:LVLO"));
    // The base game pistol: every version of the list and leveled list that holds it, base game included.
    auto pistol = refs::referencedBy(s, FormKey{f4->index, 0x001000});
    size_t flstVersions = 0, lvliVersions = 0;
    for (const auto& r : pistol) {
        flstVersions += s.records[r.record].signature == Signature("FLST");
        lvliVersions += s.records[r.record].signature == Signature("LVLI");
    }
    CHECK_EQ(flstVersions, size_t(2)); // Fallout4.esm and ModB.esp
    CHECK_EQ(lvliVersions, size_t(2));
    // What one version refers to.
    for (const auto& r : s.records)
        if (r.signature == Signature("COBJ") && r.plugin == modA->index) {
            auto out = refs::referencesOf(s, r);
            bool hasGun = false;
            for (const auto& [to, via] : out)
                hasGun |= to == FormKey{modA->index, 0x000801} && via == Signature("CNAM");
            CHECK(hasGun);
        }
}

TEST(values_are_named_where_defined_and_bytes_elsewhere)
{
    const auto& defs = RecordDefinitions::get();
    auto weapon = record("WEAP", 0x01000801,
                         {zs("EDID", "Gun"), u32("FULL", 7), weaponData(0x00000900, 0x11), raw("XYZW", {1, 2, 3})});
    auto values = decodeValues(defs, weapon.signature(), weapon.subrecords, true);
    std::map<std::string, const FieldValue*> by;
    for (const auto& v : values)
        by[v.path] = &v;
    CHECK(by.count("EDID") && by["EDID"]->text == "Gun");
    CHECK(by.count("FULL") && by["FULL"]->text.find("string id") == 0); // localised plugin
    CHECK(by.count("DNAM\\Ammo") && by["DNAM\\Ammo"]->formId == 0x00000900);
    CHECK(by.count("DNAM\\Speed") && by["DNAM\\Speed"]->type == ValueType::Float);
    CHECK(by.count("DNAM\\Damage - Base"));
    CHECK(by.count("DNAM\\Stagger"));
    CHECK(by.count("DNAM\\Speed") && by["DNAM\\Speed"]->field == "Data");
    CHECK(by.count("XYZW") && !by["XYZW"]->described && by["XYZW"]->text == "01 02 03"); // unknown: bytes kept
    // Repeated subrecords and flags.
    auto list = record("LVLI", 0x01000802,
                       {raw("LVLD", {25}), raw("LVLF", {0x05}), raw("LLCT", {2}), lvlo(1, 0x00000900, 3),
                        lvlo(5, 0x01000801, 1)});
    auto lv = decodeValues(defs, list.signature(), list.subrecords);
    std::map<std::string, const FieldValue*> l;
    for (const auto& v : lv)
        l[v.path] = &v;
    CHECK(l.count("LVLD\\Chance None") && l["LVLD\\Chance None"]->number == 25);
    CHECK(l.count("LVLF\\Flags") && l["LVLF\\Flags"]->text.find("Use All") != std::string::npos);
    CHECK(l.count("LVLO#1\\Reference") && l["LVLO#1\\Reference"]->formId == 0x01000801);
    CHECK(l.count("LVLO#0\\Count") && l["LVLO#0\\Count"]->number == 3);
    // A field shorter than its layout says what is missing instead of reading past it.
    auto ammo = record("AMMO", 0x01000803, {raw("DATA", {10, 0, 0, 0})});
    bool missing = false;
    for (const auto& v : decodeValues(defs, ammo.signature(), ammo.subrecords))
        missing |= v.path == "DATA\\Weight" && !v.described;
    CHECK(missing);
}

TEST(generated_value_layouts_agree_with_the_formid_definitions)
{
    const auto& defs = RecordDefinitions::get();
    size_t fields = 0, types = 0;
    for (const auto& [sig, rd] : defs.records_) {
        size_t here = 0;
        for (const auto& [sub, f] : rd.fields)
            here += !f.values.empty();
        fields += here;
        types += here ? 1 : 0;
    }
    std::printf("  value layouts: %zu fields in %zu record types; %zu generated layouts not applied\n", fields, types,
                defs.valueConflicts_.size());
    for (const auto& c : defs.valueConflicts_)
        std::printf("    %s\n", c.c_str());
    CHECK(types >= 100);
    CHECK(defs.valueConflicts_.size() <= 25);
}

TEST(generated_values_name_structs_and_arrays)
{
    const auto& defs = RecordDefinitions::get();
    auto named = [&](const Record& r) {
        std::map<std::string, FieldValue> m;
        for (auto& v : decodeValues(defs, r.signature(), r.subrecords))
            m[v.path] = v;
        return m;
    };
    // A struct: ACTI RADR (radio receiver).
    BinaryWriter radr;
    radr.write<uint32_t>(0x01000900);
    radr.write<float>(88.5f);
    radr.write<float>(1.0f);
    radr.write<uint8_t>(1);
    radr.write<uint8_t>(0);
    auto acti = named(record("ACTI", 0x01000800, {Subrecord(Signature("RADR"), radr.take())}));
    CHECK(acti.count("RADR\\Sound Model") && acti["RADR\\Sound Model"].formId == 0x01000900);
    CHECK(acti.count("RADR\\Frequency") && acti["RADR\\Frequency"].number == 88.5);
    CHECK(acti.count("RADR\\Starts Active") && acti["RADR\\Starts Active"].number == 1);
    // An array: LCTN ACEP, 12 bytes per element (reference, enable parent, flags, unused).
    BinaryWriter acep;
    for (uint32_t i = 0; i < 2; ++i) {
        acep.write<uint32_t>(0x01000A00 + i);
        acep.write<uint32_t>(0x01000B00 + i);
        acep.write<uint8_t>(1);
        acep.write<uint8_t>(0);
        acep.write<uint16_t>(0);
    }
    auto lctn = named(record("LCTN", 0x01000801, {Subrecord(Signature("ACEP"), acep.take())}));
    CHECK(lctn.count("ACEP[1]\\Reference - Enable Parent") &&
          lctn["ACEP[1]\\Reference - Enable Parent"].formId == 0x01000B01);
    CHECK(lctn.count("ACEP[0]\\Reference - Flags") && lctn["ACEP[0]\\Reference - Flags"].text.find("0x1 (") == 0);
    // An array of floats (MUST FNAM cue points), and bytes past the last whole element.
    BinaryWriter cues;
    cues.write<float>(1.5f);
    cues.write<float>(3.0f);
    cues.write<uint8_t>(7);
    auto must = named(record("MUST", 0x01000802, {Subrecord(Signature("FNAM"), cues.take())}));
    CHECK(must.count("FNAM[1]\\Point") && must["FNAM[1]\\Point"].number == 3.0);
    CHECK(must.count("FNAM[rest]") && !must["FNAM[rest]"].described);
    // A struct longer than its layout says shows the extra bytes.
    auto refr = named(record("REFR", 0x01000803, {raw("XESP", {0, 8, 0, 1, 1, 0, 0, 0, 9, 9})}));
    CHECK(refr.count("XESP\\Reference") && refr["XESP\\Reference"].formId == 0x01000800);
    CHECK(refr.count("XESP\\(rest)") && refr["XESP\\(rest)"].text == "09 09");
}

TEST(definition_check_reports_value_layout_sizes)
{
    auto root = buildInstall("valuelayout");
    // AMMO DATA is 8 bytes (value, weight); an old-style one has only the value.
    writePlugin(root / "Game" / "Data" / "ModV.esp", {"Fallout4.esm"},
                {record("AMMO", 0x01000800, {zs("EDID", "ShortAmmo"), raw("DATA", {5, 0, 0, 0})}),
                 record("AMMO", 0x01000801, {zs("EDID", "FullAmmo"), raw("DATA", {5, 0, 0, 0, 0, 0, 128, 63})})});
    writeFile(root / "plugins.txt", "# test\n*ModA.esp\n*ModB.esp\n*ModC.esp\n*ModV.esp\n");
    auto cfg = configFor(root);
    Pipeline p(cfg);
    p.scan();
    auto check = p.checkDefinitions();
    bool reported = false;
    for (const auto& is : check.report.issues)
        if (is.category == "Value Layout" && is.severity == Severity::Info)
            reported |= is.message.find("AMMO DATA") == 0 && is.message.find("1 of 2") != std::string::npos &&
                        is.message.find("4 bytes (1)") != std::string::npos;
    CHECK(reported);
}


// ---- Export runs: every export in a folder of its own, earlier exports never changed ----

namespace {

// Every file under a folder with its content: to prove an export was not changed.
std::map<std::string, std::string> snapshotFolder(const std::filesystem::path& dir)
{
    std::map<std::string, std::string> out;
    for (const auto& e : std::filesystem::recursive_directory_iterator(dir))
        if (e.is_regular_file())
            out[pathToUtf8(e.path().lexically_relative(dir))] = slurp(e.path());
    return out;
}

ExportResult exportOnce(const PipelineConfig& cfg)
{
    Pipeline p(cfg);
    p.scan();
    p.analyse();
    CHECK(p.compile());
    return p.exportOutputs();
}

} // namespace

TEST(runs_each_export_gets_its_own_folder_and_earlier_ones_are_never_changed)
{
    auto root = buildInstall("runs_basic");
    auto cfg = configFor(root);
    cfg.exportOptions.outputDirectory = root / "Multiplexer Renewed Outputs";
    // The app's own database inside the folder that holds the exports (the report's setup).
    cfg.databasePath = root / "Multiplexer Renewed Outputs" / "Multiplexer" / "multiplexer.sqlite";
    auto first = exportOnce(cfg);
    CHECK(output::isRunName(first.runName));
    CHECK_EQ(first.packageRoot, root / "Multiplexer Renewed Outputs" / first.runName);
    CHECK(first.latestRecorded);
    CHECK(std::filesystem::exists(first.zipPath));
    const auto before = snapshotFolder(first.packageRoot);

    auto second = exportOnce(cfg);
    CHECK(second.runName != first.runName); // even within the same second: " (2)"
    CHECK(std::filesystem::exists(second.zipPath));
    CHECK(snapshotFolder(first.packageRoot) == before); // not moved, renamed, deleted or changed
    auto latest = output::latestRun(output::locate(cfg.exportOptions.outputDirectory, root / "Game", root / "Game" / "Data", {}));
    CHECK(latest && *latest == second.packageRoot);
    CHECK_EQ(slurp(root / "Multiplexer Renewed Outputs" / output::kLatestFile), second.runName + "\n");
    // No unfinished folder is left, the database stays where it is and is never packaged.
    for (const auto& e : std::filesystem::directory_iterator(root / "Multiplexer Renewed Outputs"))
        CHECK(!iendsWith(pathToUtf8(e.path().filename()), ".tmp"));
    CHECK(std::filesystem::exists(cfg.databasePath));
    CHECK(slurp(second.zipPath).find(".sqlite") == std::string::npos);
    // The next build reads its history (stable FormIDs) from the latest export.
    Pipeline p(cfg);
    p.scan();
    CHECK_EQ(p.session().buildRecordsDirectory, second.directory);
    CHECK(p.changes().status == BuildStatus::UpToDate);
}

TEST(runs_a_failed_export_never_becomes_the_latest)
{
    auto root = buildInstall("runs_failed");
    auto cfg = configFor(root);
    auto good = exportOnce(cfg);
    const auto before = snapshotFolder(good.packageRoot);
    auto failing = cfg;
    failing.beforeExportWrite = [](const std::filesystem::path&) { throw std::runtime_error("disk full"); };
    Pipeline p(failing);
    p.scan();
    p.analyse();
    CHECK(p.compile());
    bool threw = false;
    try {
        p.exportOutputs();
    } catch (const std::exception&) {
        threw = true;
    }
    CHECK(threw);
    CHECK(!p.exportResult()); // nothing in this session became an export
    const output::Location loc{root / "Output", output::Layout::Package};
    auto latest = output::latestRun(loc);
    CHECK(latest && *latest == good.packageRoot);
    CHECK_EQ(slurp(root / "Output" / output::kLatestFile), good.runName + "\n");
    CHECK(snapshotFolder(good.packageRoot) == before);
    size_t unfinished = 0;
    for (const auto& e : std::filesystem::directory_iterator(root / "Output"))
        unfinished += iendsWith(pathToUtf8(e.path().filename()), ".tmp") ? 1 : 0;
    CHECK_EQ(unfinished, size_t(1)); // left for diagnostics, never taken for a finished export
}

TEST(runs_names_never_collide_and_the_latest_survives_a_lost_pointer)
{
    auto dir = tempDir("runs_names");
    const output::Location loc{dir, output::Layout::Package};
    std::filesystem::create_directories(dir / "Multiplexer Output 081126 163020");     // finished, not ours
    std::filesystem::create_directories(dir / "Multiplexer Output 081126 163020 (2).tmp"); // crashed earlier
    auto a = output::beginRun(loc, "081126 163020");
    CHECK_EQ(a.name, std::string("Multiplexer Output 081126 163020 (3)"));
    CHECK(iendsWith(pathToUtf8(a.folder.filename()), ".tmp"));
    CHECK(std::filesystem::exists(a.folder / output::kRunMarker));
    auto b = output::beginRun(loc, "081126 163020");
    CHECK_EQ(b.name, std::string("Multiplexer Output 081126 163020 (4)"));
    // Nothing finished yet (the plain folder has no marker): no latest export.
    CHECK(!output::latestRun(loc));
    output::finishRun(b);
    CHECK(output::setLatest(b));
    output::finishRun(a);
    CHECK(output::setLatest(a));
    CHECK(output::latestRun(loc) && *output::latestRun(loc) == dir / "Multiplexer Output 081126 163020 (3)");
    // A lost or wrong pointer: the newest finished export by its name.
    std::filesystem::remove(dir / output::kLatestFile);
    CHECK(output::latestRun(loc) && *output::latestRun(loc) == dir / "Multiplexer Output 081126 163020 (4)");
    writeFile(dir / output::kLatestFile, "Multiplexer Output 081126 163020 (2).tmp\n");
    CHECK(output::latestRun(loc) && *output::latestRun(loc) == dir / "Multiplexer Output 081126 163020 (4)");
    auto c = output::beginRun(loc, "091126 080000"); // a later day sorts later, whatever the day number
    output::finishRun(c);
    std::filesystem::remove(dir / output::kLatestFile);
    CHECK(output::latestRun(loc) && *output::latestRun(loc) == dir / "Multiplexer Output 091126 080000");
    // Finishing never replaces an existing folder.
    auto d = output::beginRun(loc, "101126 090000");
    std::filesystem::create_directories(dir / "Multiplexer Output 101126 090000");
    output::finishRun(d);
    CHECK_EQ(d.name, std::string("Multiplexer Output 101126 090000 (2)"));
}

TEST(runs_cleanup_is_separate_safe_and_skips_what_it_cannot_move)
{
    auto dir = tempDir("runs_cleanup");
    const output::Location loc{dir, output::Layout::Package};
    std::vector<output::Run> runs;
    for (const char* stamp : {"011126 100000", "021126 100000", "031126 100000", "041126 100000"}) {
        auto r = output::beginRun(loc, stamp);
        writeFile(r.dataDir() / "Dummy_Plugin_01.esp", stamp);
        output::finishRun(r);
        output::setLatest(r);
        runs.push_back(r);
    }
    auto crashed = output::beginRun(loc, "051126 100000"); // never finished
    // Things that are not Multiplexer exports: never touched.
    std::filesystem::create_directories(dir / "Multiplexer Output 011026 100000"); // no marker
    writeFile(dir / "Multiplexer" / "multiplexer.sqlite", "db");
    writeFile(dir / "notes.txt", "mine");
    // The oldest is "in use": its folder cannot be renamed (simulated by a taken name).
    writeFile(dir / "Multiplexer Output 011126 100000.deleting" / "x", "busy");

    auto r = output::cleanupRuns(loc, 2, false);
    CHECK_EQ(r.removed.size(), size_t(1)); // 021126
    CHECK_EQ(r.skipped.size(), size_t(1)); // 011126, left as it is
    CHECK(std::filesystem::exists(runs[0].folder / "Data" / "Dummy_Plugin_01.esp"));
    CHECK(!std::filesystem::exists(runs[1].folder));
    CHECK(std::filesystem::exists(runs[2].folder));
    CHECK(std::filesystem::exists(runs[3].folder));
    CHECK(std::filesystem::exists(crashed.folder)); // unfinished kept unless asked
    CHECK(std::filesystem::exists(dir / "Multiplexer Output 011026 100000"));
    CHECK_EQ(slurp(dir / "Multiplexer" / "multiplexer.sqlite"), std::string("db"));
    CHECK_EQ(slurp(dir / "notes.txt"), std::string("mine"));
    // Never the latest, even with keep = 0; unfinished ones when asked.
    auto all = output::cleanupRuns(loc, 0, true);
    CHECK(std::filesystem::exists(runs[3].folder));
    CHECK(!std::filesystem::exists(crashed.folder));
    CHECK(!std::filesystem::exists(runs[2].folder));
    CHECK(output::latestRun(loc) && *output::latestRun(loc) == runs[3].folder);
}

TEST(runs_cleanup_keeps_the_build_in_use_and_finds_sizes_and_saved_reports)
{
    auto dir = tempDir("runs_builds");
    const output::Location loc{dir, output::Layout::Package};
    std::vector<output::Run> runs;
    for (const char* stamp : {"011126 100000", "021126 100000", "031126 100000", "041126 100000"}) {
        auto r = output::beginRun(loc, stamp);
        writeFile(r.dataDir() / "Dummy_Plugin_01.esp", std::string(100, 'x'));
        output::finishRun(r);
        output::setLatest(r);
        runs.push_back(r);
    }
    writeFile(runs[1].folder / "Multiplexer Reports" / "Multiplexer Report.html", "<html>");
    writeFile(runs[1].folder / "Multiplexer Reports" / "Multiplexer Report.txt", "text");

    // The folder a path inside an export belongs to; nothing for paths outside one.
    CHECK(output::runFolderOf(loc, runs[1].folder / "Data" / "Dummy_Plugin_01.esp") == runs[1].folder);
    CHECK(output::runFolderOf(loc, runs[1].folder) == runs[1].folder);
    CHECK(!output::runFolderOf(loc, dir / "notes.txt"));
    CHECK(!output::runFolderOf(loc, dir));
    CHECK(!output::runFolderOf(loc, tempDir("runs_builds_elsewhere") / "x"));

    CHECK(output::folderBytes(runs[0].folder) >= 100);
    CHECK_EQ(output::folderBytes(dir / "missing"), uint64_t(0));
    const auto reports = output::reportFiles(runs[1].folder);
    CHECK_EQ(reports.size(), size_t(2));
    CHECK_EQ(reports[0].filename().string(), std::string("Multiplexer Report.html"));
    CHECK(output::reportFiles(runs[0].folder).empty());

    // Keep the newest one, but the game still uses the second oldest (given by a path inside it): it stays too.
    auto r = output::cleanupRuns(loc, 1, false, {runs[1].folder / "Data"});
    CHECK(r.skipped.empty());
    CHECK_EQ(r.removed.size(), size_t(2));
    CHECK(std::filesystem::exists(runs[1].folder));
    CHECK(std::filesystem::exists(runs[3].folder));
    CHECK(!std::filesystem::exists(runs[0].folder));
    CHECK(!std::filesystem::exists(runs[2].folder));
}

TEST(runs_layouts_mods_folder_game_data_and_earlier_versions)
{
    // The earlier package setting "...\Multiplexer Output\Data": the exports go into "...\Multiplexer Output".
    const auto x = tempDir("runs_layouts");
    const auto gameDir = x / "Game";
    auto l1 = output::locate(gameDir / "Multiplexer Output" / "Data", gameDir, gameDir / "Data", {});
    CHECK(l1.layout == output::Layout::Package && l1.root == gameDir / "Multiplexer Output");
    auto l2 = output::locate({}, gameDir, gameDir / "Data", {});
    CHECK(l2.root == gameDir / "Multiplexer Output");
    auto l3 = output::locate(x / "MO2" / "mods" / "Fallout 4 Multiplexer Output", gameDir, gameDir / "Data", x / "MO2" / "mods");
    CHECK(l3.layout == output::Layout::ModFolder && l3.root == x / "MO2" / "mods");
    auto l4 = output::locate(gameDir / "Data", gameDir, gameDir / "Data", {});
    CHECK(l4.layout == output::Layout::GameData);

    // An export written by an earlier version into a single folder: its FormID map is still read.
    auto root = buildInstall("runs_legacy");
    auto cfg = configFor(root);
    auto first = exportOnce(cfg);
    writeFile(root / "Output" / "Multiplexer_FormMap.tsv", slurp(first.directory / "Multiplexer_FormMap.tsv"));
    std::filesystem::remove_all(first.packageRoot);
    std::filesystem::remove(root / "Output" / output::kLatestFile);
    Pipeline p(cfg);
    p.scan();
    CHECK_EQ(p.session().buildRecordsDirectory, root / "Output");

    // Straight into the game's Data folder: no export folder, no zip.
    auto game = cfg;
    game.exportOptions.outputDirectory = root / "Game" / "Data";
    auto r = exportOnce(game);
    CHECK(r.runName.empty());
    CHECK_EQ(r.directory, root / "Game" / "Data");
    CHECK(r.zipPath.empty());
}

// MCM configs and scripts the Auto-Merger rewrote must be the copies the game loads: under Vortex the
// original mod's file can win the conflict, and the menu then looks for "ModS.esp|812" in a plugin
// that is switched off. Switching over is blocked until the rewritten copy wins.
TEST(relinked_configs_must_win_before_switching_over)
{
    auto root = referenceInstall("relink_deploy");
    auto data = root / "Game" / "Data";
    writeFile(data / "MCM" / "Config" / "ModS" / "config.json",
              "{\"modName\": \"ModS\", \"pluginRequirements\": [\"ModS.esp\"],\n"
              " \"content\": [{\"valueOptions\": {\"sourceType\": \"GlobalValue\", \"sourceForm\": \"ModS.esp|812\"}}]}\n");
    auto cfg = configFor(root);
    cfg.compile.autoMerge = true;
    Pipeline p(cfg);
    p.scan();
    p.analyse();
    CHECK(p.compile());
    p.exportOutputs();
    auto r = resultOf(p);
    CHECK(r.compiledSuccessfully("ModS.esp"));
    installOutputs(p, root); // the plugins only: the original config still wins

    auto d = PostCompilation::check(p.session(), *p.compiledOutput(), r);
    CHECK(d.missingOutputs.empty());
    CHECK_EQ(d.relinkedNotLoaded.size(), size_t(1));
    CHECK(!d.relinkedNotLoaded.empty() && d.relinkedNotLoaded.front().find("config.json") != std::string::npos);
    bool blocked = false;
    for (const auto& b : d.blockers)
        blocked |= b.find("MCM config") != std::string::npos;
    CHECK(blocked);
    CHECK(PostCompilation::instructions(p.session(), r, d).find("Rewritten scripts and MCM configs") !=
          std::string::npos);
    for (const auto& g : PostCompilation::ghostChecks(p.session(), *p.compiledOutput(), r, d))
        CHECK(!g.ok());

    // The rewritten copy deployed over the original (whatever the letter case on disk): nothing blocks.
    const auto copy = p.exportResult()->directory / "mcm" / "config" / "mods" / "config.json";
    CHECK(slurpFile(copy).find("ModS.esp") == std::string::npos);
    std::filesystem::copy_file(copy, data / "MCM" / "Config" / "ModS" / "config.json",
                               std::filesystem::copy_options::overwrite_existing);
    d = PostCompilation::check(p.session(), *p.compiledOutput(), r);
    CHECK(d.relinkedNotLoaded.empty());
    CHECK(d.blockers.empty());
}

// Vortex deploys only the winning copy of each file. When an earlier build's rewritten MCM config wins (as it
// should), the mod's own config is only in Vortex's staging folder: it is read from there, so the next build
// finds the plugin's references and rewrites the config again. Without any original to read, the plugin stays
// in the load order instead of compiling with the config unseen (owner's build of 24 Nov: 212 files lost their
// rewritten copies this way, among them 75 MCM configs that then named switched-off plugins).
TEST(earlier_copy_under_vortex_reads_the_original_from_staging)
{
    auto root = referenceInstall("relink_vortex_staging");
    auto data = root / "Game" / "Data";
    const std::string original =
        "{\"modName\": \"ModS\", \"pluginRequirements\": [\"ModS.esp\"],\n"
        " \"content\": [{\"valueOptions\": {\"sourceType\": \"GlobalValue\", \"sourceForm\": \"ModS.esp|812\"}}]}\n";
    const auto config = data / "MCM" / "Config" / "ModS" / "config.json";
    writeFile(config, original);
    auto cfg = configFor(root);
    cfg.install.kind = InstallKind::Vortex;
    cfg.compile.autoMerge = true;
    std::string copy;
    {
        Pipeline p(cfg);
        p.scan();
        p.analyse();
        CHECK(p.compile());
        p.exportOutputs();
        copy = slurpFile(p.exportResult()->directory / "mcm" / "config" / "mods" / "config.json");
        CHECK(!copy.empty() && copy.find("ModS.esp") == std::string::npos);
    }
    // Deployed: the copy wins in Data; the original and the copy are in their mods' staging folders.
    const auto staging = root / "Vortex" / "staging";
    writeFile(staging / "ModS Mod" / "MCM" / "Config" / "ModS" / "config.json", original);
    writeFile(staging / "Multiplexer Output" / "MCM" / "Config" / "ModS" / "config.json", copy);
    writeFile(config, copy);
    auto deployment = [&] {
        json::Value files{json::Array{}};
        json::Value f{json::Object{}};
        f.set("relPath", "MCM\\Config\\ModS\\config.json");
        f.set("source", "Multiplexer Output");
        files.push(f);
        json::Value doc{json::Object{}};
        doc.set("stagingPath", pathToUtf8(staging));
        doc.set("files", files);
        writeFile(data / "vortex.deployment.json", doc.dump(2));
    };
    deployment();
    auto modsStatus = [&](bool expectCompiled) {
        Pipeline p(cfg);
        p.scan();
        const auto& s = p.session();
        bool requirement = false, pair = false, ownCopyOnly = false;
        for (const auto* r : referencesOf(s, "ModS.esp")) {
            requirement |= r->context == std::string("MCM pluginRequirements");
            pair |= r->context == std::string("Plugin|FormID pair");
            ownCopyOnly |= r->context == std::string("earlier build's copy without its original");
        }
        if (expectCompiled) {
            CHECK(requirement && pair && !ownCopyOnly);
            p.analyse();
            CHECK(p.compile());
            CHECK(p.compiledOutput()->isCompiled(s.findPlugin("ModS.esp")->index));
            bool planned = false;
            for (const auto& f : p.autoMerge()->files)
                planned |= f.path == "mcm\\config\\mods\\config.json" && f.planned;
            CHECK(planned);
        } else {
            CHECK(ownCopyOnly && !requirement);
            CHECK(s.findPlugin("ModS.esp")->eligibility != Eligibility::Eligible);
        }
    };
    modsStatus(true);

    // No original anywhere (not in Data, not in staging): fail closed.
    std::filesystem::remove_all(staging / "ModS Mod");
    modsStatus(false);
}

// Every rewritten "Plugin|FormID" pair is checked to name the same record as before: the type and Editor
// ID the load order gives the original are the ones the build mapped there and the output holds. A
// mismatch keeps the plugin out (fail closed). An MCM control reading as a global a record that is not
// one (the mod's own mistake) is noted, not blocked.
TEST(relinked_mcm_forms_name_the_same_record)
{
    auto root = referenceInstall("relink_verify");
    auto data = root / "Game" / "Data";
    writeFile(data / "MCM" / "Config" / "ModS" / "config.json",
              "{\"modName\": \"ModS\", \"pluginRequirements\": [\"ModS.esp\"],\n"
              " \"content\": [{\"valueOptions\": {\"sourceType\": \"GlobalValue\", \"sourceForm\": \"ModS.esp|812\"}}]}\n");
    auto cfg = configFor(root);
    cfg.compile.autoMerge = true;
    Pipeline p(cfg);
    p.scan();
    p.analyse();
    CHECK(p.compile());
    CHECK(p.compiledOutput()->isCompiled(p.session().findPlugin("ModS.esp")->index));
    const RelinkFile* file = nullptr;
    for (const auto& f : p.autoMerge()->files)
        if (f.path == "mcm\\config\\mods\\config.json")
            file = &f;
    CHECK(file != nullptr);
    if (!file)
        return;
    CHECK(file->planned);
    CHECK_EQ(file->verifiedPairs, size_t(1));
    bool noted = false;
    for (const auto& n : file->notes)
        noted |= n.find("read by an MCM control as a global but is a KYWD record") != std::string::npos;
    CHECK(noted);

    // The build's map says the pair's record is another one: the copy is not written, ModS stays out.
    auto wrong = *p.compiledOutput();
    const auto mods = p.session().findPlugin("ModS.esp")->index;
    for (auto& m : wrong.mappings)
        if (m.source.origin == mods && m.sourceObjectId == 0x812)
            m.sig = Signature("GLOB");
    auto report = *p.autoMerge();
    auto failed = AutoMerger::plan(p.session(), wrong, root / "Output", report);
    CHECK(failed.count(mods) == 1);
    for (const auto& f : report.files)
        if (f.path == "mcm\\config\\mods\\config.json") {
            CHECK(!f.planned);
            CHECK(f.validation.find("mapped to a GLOB record") != std::string::npos);
        }

    // The same with an Editor ID the record never had.
    wrong = *p.compiledOutput();
    for (auto& m : wrong.mappings)
        if (m.source.origin == mods && m.sourceObjectId == 0x812)
            m.editorId = "SomethingElse";
    report = *p.autoMerge();
    CHECK(AutoMerger::plan(p.session(), wrong, root / "Output", report).count(mods) == 1);
}

// A script property in a plugin's own record holding a plugin's file name (Sim Settlements 2 add-on
// configs: SS2 checks GetFormFromFile(the config's FormID, that name) and rejects the add-on when it
// does not match). Compiling would leave the name pointing at a plugin that is switched off: kept out,
// with or without the Auto-Merger. A name in a string array counts the same; other strings do not.
// A Sim Settlements 2 add-on pack whose config does not name its plugin (sAddonFilename empty, as the
// Dundee StoryWealth packs) compiles: SS2's RegisterAddonPack only checks the plugin when that name is
// set, and tracks registered packs by their config record. The script name may end with a NUL.
TEST(sim_settlements_add_on_pack_without_a_file_name_compiles)
{
    auto root = referenceInstall("refss2pack");
    auto data = root / "Game" / "Data";
    BinaryWriter w;
    w.write<int16_t>(6);
    w.write<int16_t>(2);
    w.write<uint16_t>(1);
    w.writeWString(std::string("SimSettlementsV2:MiscObjects:AddonPackConfiguration") + '\0');
    w.write<uint8_t>(0);
    w.write<uint16_t>(1);
    w.writeWString(std::string("MyItems") + '\0');
    w.write<uint8_t>(1); // object
    w.write<uint8_t>(1);
    w.write<uint16_t>(0);
    w.write<int16_t>(-1);
    w.write<uint32_t>(0x01000801);
    writePlugin(data / "ModS.esp", {"Fallout4.esm"},
                {record("MISC", 0x01000800, {zs("EDID", "SWC_AddonConfig"), Subrecord(Signature("VMAD"), w.take())}),
                 record("FLST", 0x01000801, {zs("EDID", "SWC_CPList")})});
    writeFile(root / "plugins.txt", "*ModA.esp\n*ModB.esp\n*ModC.esp\n*ModS.esp\n");
    auto cfg = configFor(root);
    cfg.compile.autoMerge = true;
    Pipeline p(cfg);
    p.scan();
    p.analyse();
    const auto& s = p.session();
    CHECK(referencesOf(s, "ModS.esp").empty());
    CHECK_EQ(s.findPlugin("ModS.esp")->eligibility, Eligibility::Eligible);
    CHECK(p.compile());
    CHECK(p.compiledOutput()->isCompiled(s.findPlugin("ModS.esp")->index));
}

// Plugin name and FormID pairs: the members a script reads from a struct are followed into
// GetFormFromFile (each paired with the other member of the same struct) and into a log line.
TEST(pair_members_followed_through_a_script)
{
    auto scan = pex::scan(pairScript());
    CHECK(scan.ok);
    const pex::PropertyRead* name = nullptr;
    const pex::PropertyRead* id = nullptr;
    const pex::PropertyRead* logged = nullptr;
    for (const auto& pr : scan.propertyReads) {
        if (pr.property == "struct:spluginname" && pr.use == pex::PropertyRead::Use::GetFormFromFile)
            name = &pr;
        if (pr.property == "struct:iformid" && pr.formIdArgument)
            id = &pr;
        if (pr.property == "concat:struct:spluginname" && pr.function == "Debug.Trace")
            logged = &pr;
    }
    CHECK(name && id && logged);
    if (!name || !id)
        return;
    CHECK_EQ(name->object, std::string("pair#universalform|akentry"));
    CHECK_EQ(name->partner, std::string("struct:iformid@pair#universalform|akentry"));
    CHECK_EQ(id->partner, std::string("struct:spluginname@pair#universalform|akentry"));
    bool compared = false;
    for (const auto& pr : pex::scan(pairScript(true)).propertyReads)
        compared |= pr.property == "struct:spluginname" && pr.opcode == "cmp_eq";
    CHECK(compared);
}

// The evidence report on pairs in records: a struct property (sPluginName "ModT.esp", iFormID) in ModS's
// record, read by a script that only looks the pair up and logs it, is clean; the same script comparing
// the name is not. Either way ModT stays out (report only).
TEST(pair_evidence_reports_how_scripts_use_the_pairs)
{
    for (bool compare : {false, true}) {
        auto root = referenceInstall(compare ? "refpairsnotclean" : "refpairsclean");
        auto data = root / "Game" / "Data";
        BinaryWriter w;
        w.write<int16_t>(6);
        w.write<int16_t>(2);
        w.write<uint16_t>(1);
        w.writeWString("Pair");
        w.write<uint8_t>(0);
        w.write<uint16_t>(1);
        w.writeWString("Entry");
        w.write<uint8_t>(7); // struct
        w.write<uint8_t>(1);
        w.write<uint32_t>(2);
        w.writeWString("iFormID");
        w.write<uint8_t>(3);
        w.write<uint8_t>(1);
        w.write<int32_t>(0x800);
        w.writeWString("sPluginName");
        w.write<uint8_t>(2);
        w.write<uint8_t>(1);
        w.writeWString("ModT.esp");
        writePlugin(data / "ModS.esp", {"Fallout4.esm"},
                    {record("KYWD", 0x01000812, {zs("EDID", "ModS_Keyword")}),
                     record("MISC", 0x01000813, {zs("EDID", "ModS_Pair"), Subrecord(Signature("VMAD"), w.take())})});
        writeBytes(data / "Scripts" / "Pair.pex", pairScript(compare));
        auto cfg = configFor(root);
        cfg.compile.autoMerge = true;
        Pipeline p(cfg);
        p.scan();
        p.analyse();
        const auto& s = p.session();
        const auto& ev = s.pairEvidence;
        const PluginIndex modT = s.findPlugin("ModT.esp")->index;
        CHECK_EQ(ev.pairs, size_t(1));
        CHECK_EQ(ev.pairsNaming.count(modT), size_t(1));
        CHECK_EQ(ev.holders.count("pair.entry"), size_t(1));
        CHECK_EQ(ev.clean(), !compare);
        CHECK_EQ(ev.notOk(), size_t(compare ? 1 : 0));
        size_t kept = 0;
        for (const auto& r : ev.reads)
            kept += r.ok;
        CHECK_EQ(kept, size_t(3)); // the name and the FormID into GetFormFromFile, the log line
        CHECK(s.findPlugin("ModT.esp")->eligibility != Eligibility::Eligible);
        CHECK(p.autoMerge() != nullptr);
        if (!p.autoMerge())
            continue;
        ReportContext ctx;
        ctx.session = &s;
        ctx.autoMerge = p.autoMerge();
        const std::string text = ReportGenerator::text(ReportKind::AutoMerger, ctx);
        CHECK(text.find("Plugin name and FormID pairs") != std::string::npos);
        CHECK(text.find(compare ? "Not clean" : "Verdict: Clean") != std::string::npos);
        CHECK(text.find("compared (cmp_eq)") != std::string::npos || !compare);
        const std::string json = ReportGenerator::json(ReportKind::AutoMerger, ctx);
        CHECK(json.find("keptOutOnlyByPairs") != std::string::npos);
        CHECK(json.find("ModT.esp") != std::string::npos);
    }
}

// A Sim Settlements 2 add-on config's sAddonFilename naming its own plugin: SS2 registers the pack only
// when GetFormFromFile(the config's own FormID, that name) is the config (SS2Main's bytecode), so the
// compiler writes the output's name there, where the config then is, and the plugin compiles. Any other
// plugin name in a script property (here ModT, in a string array) still keeps that plugin out.
TEST(references_script_property_in_a_record_keeps_the_plugin)
{
    auto root = referenceInstall("refvmadstring");
    auto data = root / "Game" / "Data";
    BinaryWriter w;
    w.write<int16_t>(6);
    w.write<int16_t>(2);
    w.write<uint16_t>(1);
    w.writeWString("SimSettlementsV2:MiscObjects:AddonPackConfiguration");
    w.write<uint8_t>(0);
    w.write<uint16_t>(3);
    w.writeWString("sAddonFilename");
    w.write<uint8_t>(2);
    w.write<uint8_t>(1);
    w.writeWString("ModS.esp");
    w.writeWString("sOther");
    w.write<uint8_t>(2);
    w.write<uint8_t>(1);
    w.writeWString("not a plugin name");
    w.writeWString("Requires");
    w.write<uint8_t>(12);
    w.write<uint8_t>(1);
    w.write<uint32_t>(1);
    w.writeWString("ModT.esp");
    writePlugin(data / "ModS.esp", {"Fallout4.esm"},
                {record("KYWD", 0x01000812, {zs("EDID", "ModS_Keyword")}),
                 record("MISC", 0x01000813, {zs("EDID", "ModS_AddonConfig"), Subrecord(Signature("VMAD"), w.take())})});
    auto cfg = configFor(root);
    cfg.compile.autoMerge = true;
    Pipeline p(cfg);
    p.scan();
    p.analyse();
    const auto& s = p.session();
    auto refs = referencesOf(s, "ModS.esp");
    CHECK_EQ(refs.size(), size_t(1));
    if (!refs.empty()) {
        CHECK_EQ(refs[0]->cls, ReferenceClass::Safe);
        CHECK_EQ(refs[0]->context, std::string(ReferenceScanner::kSs2AddonFilename));
        CHECK(refs[0]->location.find("ModS_AddonConfig") != std::string::npos);
    }
    auto modT = referencesOf(s, "ModT.esp"); // from the string array
    CHECK_EQ(modT.size(), size_t(1));
    if (!modT.empty())
        CHECK_EQ(modT[0]->cls, ReferenceClass::CompatibilityRequired);
    CHECK(s.findPlugin("ModT.esp")->eligibility != Eligibility::Eligible);
    CHECK_EQ(s.findPlugin("ModS.esp")->eligibility, Eligibility::Eligible);
    CHECK(p.compile());
    CHECK(p.compiledOutput()->isCompiled(s.findPlugin("ModS.esp")->index));
    CHECK_EQ(p.validation()->errors, uint64_t(0));
    auto result = p.exportOutputs();
    CHECK_EQ(p.validation()->errors, uint64_t(0)); // the written-content check agrees with the plan
    OutputSet out(result.pluginFiles);
    const auto* config = out.byEditorId("ModS_AddonConfig");
    CHECK(config != nullptr);
    if (!config)
        return;
    const auto* vmad = config->record.find(Signature("VMAD"));
    CHECK(vmad != nullptr);
    if (!vmad)
        return;
    const auto layout = decodeLayout(RecordDefinitions::get(), Signature("MISC"), config->record.subrecords);
    std::map<std::string, std::string> values;
    for (const auto& ss : layout.scriptStrings)
        values[ss.property] = ss.value;
    CHECK_EQ(values["sAddonFilename"], config->plugin); // the output plugin's own name
    CHECK_EQ(values["Requires"], std::string("ModT.esp"));
    const std::string text(vmad->data.begin(), vmad->data.end());
    CHECK(text.find("not a plugin name") != std::string::npos);
    CHECK(text.find("ModS.esp") == std::string::npos);
    bool noted = false;
    for (const auto& i : p.compiledOutput()->issues)
        noted |= i.category == "Script Property" && i.message.find("sAddonFilename") != std::string::npos;
    CHECK(noted);
}

// The replacement itself: only the named script's property, only when its value matches (a trailing NUL
// and letter case aside), and the bytes after it are kept.
TEST(vmad_script_string_is_replaced_in_place)
{
    BinaryWriter w;
    w.write<int16_t>(6);
    w.write<int16_t>(2);
    w.write<uint16_t>(2);
    w.writeWString("Other:Script");
    w.write<uint8_t>(0);
    w.write<uint16_t>(1);
    w.writeWString("sAddonFilename");
    w.write<uint8_t>(2);
    w.write<uint8_t>(1);
    w.writeWString("ModS.esp");
    w.writeWString(std::string("SimSettlementsV2:MiscObjects:AddonPackConfiguration") + '\0');
    w.write<uint8_t>(0);
    w.write<uint16_t>(2);
    w.writeWString("MyItems");
    w.write<uint8_t>(11);
    w.write<uint8_t>(1);
    w.write<uint32_t>(1);
    w.write<uint16_t>(0);
    w.write<int16_t>(-1);
    w.write<uint32_t>(0x01000801);
    w.writeWString("SADDONFILENAME");
    w.write<uint8_t>(2);
    w.write<uint8_t>(1);
    w.writeWString("mods.esp");
    w.write<uint32_t>(0xDEADBEEF); // data after the scripts (a quest's fragments): kept
    const auto vmad = w.take();
    const auto script = "SimSettlementsV2:MiscObjects:AddonPackConfiguration";
    auto out = replaceScriptString(vmad, script, "sAddonFilename", "ModS.esp", "Dummy_Plugin_01.esp");
    CHECK(out.has_value());
    if (out) {
        const std::string t(out->begin(), out->end());
        CHECK(t.find("Dummy_Plugin_01.esp") != std::string::npos);
        CHECK(t.find("ModS.esp") != std::string::npos); // the other script's property is not touched
        CHECK(t.find("mods.esp") == std::string::npos);
        CHECK_EQ(out->size(), vmad.size() + std::string("Dummy_Plugin_01.esp").size() - std::string("mods.esp").size());
        CHECK_EQ(loadLE<uint32_t>(out->data() + out->size() - 4), 0xDEADBEEFu);
    }
    CHECK(!replaceScriptString(vmad, script, "sAddonFilename", "Other.esp", "X.esp").has_value()); // value differs
    CHECK(!replaceScriptString(vmad, "No:Such", "sAddonFilename", "ModS.esp", "X.esp").has_value());
}

// Fallout 4 reads SResourceArchiveList2 into a 1,024-byte buffer: a longer value is cut and every archive
// past the cut never loads (the compiled plugins' scripts go missing: "Cannot open store for class").
// A plugin whose archives do not fit stays in the load order, and the value written never exceeds it.
TEST(archive_list_never_exceeds_what_the_game_reads)
{
    auto root = buildInstall("archivelistlimit");
    std::string longList;
    for (int i = 0; i < 48; ++i) // 48 x 19 characters and their separators: 1,006
        longList += (longList.empty() ? "" : ", ") + std::string("UserArchive") + std::to_string(1000 + i) + ".ba2";
    longList += ", X.ba2"; // 1,013: fits, but ", ModA - Main.ba2" (17 more) would not
    CHECK(longList.size() <= Exporter::kArchiveListLimit);
    writeFile(root / "ini" / "Fallout4Custom.ini", "[Archive]\nSResourceArchiveList2=" + longList + "\n");
    auto cfg = configFor(root);
    cfg.databasePath.clear();
    {
        // None of those archives is in Data: they load nothing, are left out, and ModA's archive fits.
        Pipeline none(cfg);
        none.scan();
        none.analyse();
        CHECK(none.compile());
        CHECK(none.compiledOutput()->isCompiled(none.session().findPlugin("ModA.esp")->index));
        const auto list = join(Exporter::archiveList(none.session(), *none.compiledOutput(), root / "nowhere"), ", ");
        CHECK(list.find("UserArchive") == std::string::npos);
        CHECK(list.find("ModA - Main.ba2") != std::string::npos);
    }
    // In Data, they are the user's own archives: kept, and ModA's no longer fits.
    for (int i = 0; i < 48; ++i)
        writeGeneralBa2(root / "Game" / "Data" / ("UserArchive" + std::to_string(1000 + i) + ".ba2"),
                        {{"meshes\\user\\a" + std::to_string(i) + ".nif", std::vector<uint8_t>(8, 1)}}, true);
    writeGeneralBa2(root / "Game" / "Data" / "X.ba2", {{"meshes\\user\\x.nif", std::vector<uint8_t>(8, 1)}}, true);
    Pipeline p(cfg);
    p.scan();
    p.analyse();
    CHECK(p.compile());
    const auto& s = p.session();
    const auto* modA = s.findPlugin("ModA.esp");
    CHECK(!p.compiledOutput()->isCompiled(modA->index));
    CHECK(s.autoRetained.count(modA->key) && s.autoRetained.at(modA->key).rfind("Archive list full", 0) == 0);
    CHECK(p.compiledOutput()->archivesToRegister.empty());
    auto result = p.exportOutputs();
    Exporter::applyArchiveIni(p.session(), *p.compiledOutput(), result.directory);
    std::ifstream in(root / "ini" / "Fallout4Custom.ini");
    std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    for (std::istringstream lines(text); std::getline(lines, text);)
        if (text.rfind("SResourceArchiveList2=", 0) == 0)
            CHECK(text.size() - std::string("SResourceArchiveList2=").size() <= Exporter::kArchiveListLimit);
}

// The game loads a plugin's voice archive in its own language (sLanguage), and the English one when the plugin
// has none in it. A compiled plugin's is listed the same way, or its lines would be silent.
TEST(voice_archives_follow_the_games_language)
{
    struct Case {
        const char* name;
        const char* ini;      // Fallout4.ini
        const char* setting;  // the language in Settings
        std::vector<std::string> shipped;
        std::string expected; // "" = none
    };
    for (const Case& c : std::vector<Case>{
             {"fallback", "[General]\nsLanguage=de\n", "en", {"en"}, "en"},
             {"own", "[General]\nsLanguage=DE\n", "en", {"en", "de"}, "de"},
             {"english", "[General]\nsLanguage=en\n", "en", {"en", "de"}, "en"},
             {"other", "[General]\nsLanguage=en\n", "en", {"de"}, ""},
             {"setting", "[Display]\niSize W=1920\n", "fr", {"en", "fr"}, "fr"},
             {"settingfallback", "[Display]\niSize W=1920\n", "fr", {"en", "de"}, "en"}}) {
        auto root = buildInstall(std::string("voicelanguage_") + c.name);
        writeFile(root / "ini" / "Fallout4.ini", c.ini);
        for (const auto& language : c.shipped)
            writeGeneralBa2(root / "Game" / "Data" / ("ModA - Voices_" + language + ".ba2"),
                            {{"sound\\voice\\moda.esp\\npcm\\00000800_1.fuz", std::vector<uint8_t>(16, 3)}}, true);
        auto cfg = configFor(root);
        cfg.databasePath.clear();
        cfg.install.language = c.setting;
        Pipeline p(cfg);
        p.scan();
        p.analyse();
        CHECK(p.compile());
        CHECK(p.compiledOutput()->isCompiled(p.session().findPlugin("ModA.esp")->index));
        const auto* line = p.session().assets.find("sound\\voice\\moda.esp\\npcm\\00000800_1.fuz");
        CHECK_EQ(line != nullptr, !c.expected.empty());
        std::vector<std::string> voices;
        for (const auto& a : Exporter::archiveList(p.session(), *p.compiledOutput(), root / "nowhere"))
            if (a.find(" - Voices_") != std::string::npos)
                voices.push_back(a);
        CHECK_EQ(join(voices, ", "), c.expected.empty() ? std::string() : "ModA - Voices_" + c.expected + ".ba2");
    }
}

// Fallout 4 reads Data\<plugin>.ini only while that plugin is active: the reference is Safe, because the
// compiler carries the settings into the output's INI (plugin_inis_are_carried_into_the_output); a file
// named after no plugin is not a reference.
TEST(references_plugin_ini_is_carried)
{
    for (bool archive : {false, true}) {
        auto root = referenceInstall(archive ? "refplugininiarc" : "refpluginini");
        writeFile(root / "Game" / "Data" / "ModS.ini",
                  archive ? "[Archive]\nsResourceIndexFileList=Fallout4 - Textures1.ba2\n" : "[Display]\nfFoo=1\n");
        writeFile(root / "Game" / "Data" / "Unrelated.ini", "[General]\n");
        auto cfg = configFor(root);
        Pipeline p(cfg);
        p.scan();
        p.analyse();
        const auto& s = p.session();
        auto refs = referencesOf(s, "ModS.esp");
        CHECK_EQ(refs.size(), size_t(1));
        if (!refs.empty()) {
            CHECK_EQ(refs[0]->cls, ReferenceClass::Safe);
            CHECK_EQ(refs[0]->context, std::string("plugin INI"));
            CHECK_EQ(refs[0]->assetPath, std::string("mods.ini"));
        }
        CHECK(referencesOf(s, "ModT.esp").empty());
        CHECK(p.compile());
        const auto* m = s.findPlugin("ModS.esp");
        // Archive settings: the build manages the archive list, and this INI (read after it) could replace it.
        CHECK_EQ(p.compiledOutput()->isCompiled(m->index), !archive);
        if (archive) {
            bool why = false;
            for (const auto& r : m->reasons)
                why |= r.find("Plugin INI") != std::string::npos && r.find("[Archive]") != std::string::npos;
            CHECK(why);
        }
    }
}

// "Clean" precombines: the precombined meshes take their geometry from <plugin> - Geometry.csg (indexed
// by <plugin>.cdx), which the game loads only while that plugin is in the load order; the meshes store a
// hash of the file name, so it cannot be renamed. Compiled and disabled, the plugin's precombined meshes
// would lose their geometry (seen in game: USAFSatellite01, f3DNPCVault75A). The plugin stays.
TEST(references_precombine_geometry_keeps_the_plugin)
{
    auto root = referenceInstall("refgeometry");
    writeFile(root / "Game" / "Data" / "ModS - Geometry.csg", "bcsg");
    writeFile(root / "Game" / "Data" / "ModS.cdx", "cdx");
    writeFile(root / "Game" / "Data" / "Unrelated - Geometry.csg", "bcsg");
    writeFile(root / "Game" / "Data" / "meshes" / "ModT - Geometry.csg", "bcsg"); // not in the Data root
    Pipeline p(configFor(root));
    p.scan();
    p.analyse();
    const auto& s = p.session();
    auto refs = referencesOf(s, "ModS.esp");
    CHECK_EQ(refs.size(), size_t(2));
    for (const auto* r : refs) {
        CHECK_EQ(r->cls, ReferenceClass::CompatibilityRequired);
        CHECK_EQ(r->context, std::string("precombine shared geometry"));
    }
    CHECK(referencesOf(s, "ModT.esp").empty());
    CHECK(s.findPlugin("ModS.esp")->eligibility != Eligibility::Eligible);
    CHECK(p.compile());
    CHECK(!p.compiledOutput()->isCompiled(s.findPlugin("ModS.esp")->index));
    CHECK(p.compiledOutput()->isCompiled(s.findPlugin("ModT.esp")->index));
}

// The F4SE archive loader: the archive list is no longer limited to the 1,023 characters the game reads.
// Export ships the DLL and the full list in the package; Apply writes the whole list; switching over waits
// until the loader is installed. Without the DLL, or on another game version, the limit applies as before.
// The game's 256 archives per index, for archives that come through the list: which limit raiser is
// installed decides whether switching over may go ahead (Daytripper 4's ExtendedArchiveLimit froze the
// game at the main menu with such a list; BSA Limit Expander loaded it).
TEST(archive_list_over_the_limit_needs_a_raiser_that_copes)
{
    const auto dir = std::filesystem::temp_directory_path() / "fo4mx_test_limits";
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir);
    auto locate = [&](const std::string& name) {
        auto p = dir / name;
        return std::filesystem::exists(p) ? p : std::filesystem::path();
    };
    std::vector<std::string> small{"Fallout4 - Animations.ba2", "ModA - Main.ba2", "ModA - Textures.ba2"};
    std::vector<std::string> big{"Fallout4 - Animations.ba2"};
    for (int i = 0; i < 250; ++i) {
        big.push_back("Mod" + std::to_string(i) + " - Main.ba2");
        big.push_back("Mod" + std::to_string(i) + " - Textures.ba2");
    }

    // Within the limit: nothing to say, whatever is installed.
    auto st = archiveLimitStatus(small, locate);
    CHECK(!st.overLimit);
    CHECK(st.blocker.empty() && st.warning.empty());
    CHECK_EQ(st.general, size_t(9 + 2));
    CHECK_EQ(st.textures, size_t(9 + 1));

    // Over it (260 general, 259 texture with the game's own) and no raiser: a warning.
    st = archiveLimitStatus(big, locate);
    CHECK(st.overLimit);
    CHECK_EQ(st.general, size_t(9 + 251));
    CHECK_EQ(st.textures, size_t(9 + 250));
    CHECK(st.blocker.empty());
    CHECK(st.warning.find("BSA Limit Expander") != std::string::npos);

    // Daytripper 4 alone, ExtendedArchiveLimit on by default: blocked.
    writeFile(dir / "Daytripper4.dll", "MZ");
    st = archiveLimitStatus(big, locate);
    CHECK(st.daytripper && st.daytripperLimit);
    CHECK(st.blocker.find("froze the game at the main menu") != std::string::npos);

    // With BSA Limit Expander too: still blocked, the two replace the same function.
    writeFile(dir / "BSALimitExpander.dll", "MZ");
    writeFile(dir / "Daytripper4.ini", "[Patches]\nExtendedArchiveLimit = true ; on\n");
    st = archiveLimitStatus(big, locate);
    CHECK(st.bsaLimitExpander && st.daytripperLimit);
    CHECK(st.blocker.find("turn ExtendedArchiveLimit off") != std::string::npos);
    CHECK(st.blocker.find("Daytripper4.ini") != std::string::npos);

    // ExtendedArchiveLimit turned off: BSA Limit Expander alone, nothing to say.
    writeFile(dir / "Daytripper4.ini", "[Patches]\r\nbExtendedArchiveLimit=0\r\n");
    st = archiveLimitStatus(big, locate);
    CHECK(st.daytripper && !st.daytripperLimit);
    CHECK(st.blocker.empty() && st.warning.empty());

    // Daytripper off and no BSA Limit Expander: the warning again.
    std::filesystem::remove(dir / "BSALimitExpander.dll");
    st = archiveLimitStatus(big, locate);
    CHECK(st.blocker.empty());
    CHECK(!st.warning.empty());
    std::filesystem::remove_all(dir);
}

TEST(archive_loader_lifts_the_list_limit)
{
    auto root = buildInstall("archiveloader");
    std::string longList;
    for (int i = 0; i < 48; ++i)
        longList += (longList.empty() ? "" : ", ") + std::string("UserArchive") + std::to_string(1000 + i) + ".ba2";
    longList += ", X.ba2"; // 1,013 characters of the user's own archives
    writeFile(root / "ini" / "Fallout4Custom.ini", "[Archive]\nSResourceArchiveList2=" + longList + "\n");
    for (int i = 0; i < 48; ++i)
        writeGeneralBa2(root / "Game" / "Data" / ("UserArchive" + std::to_string(1000 + i) + ".ba2"),
                        {{"meshes\\user\\a" + std::to_string(i) + ".nif", std::vector<uint8_t>(8, 1)}}, true);
    writeGeneralBa2(root / "Game" / "Data" / "X.ba2", {{"meshes\\user\\x.nif", std::vector<uint8_t>(8, 1)}}, true);
    const auto dll = root / "app" / Exporter::kArchiveLoaderDll;
    writeFile(dll, "MZ stand-in for the loader");

    auto cfg = configFor(root);
    cfg.databasePath.clear();
    cfg.f4seArchiveLoader = true;
    {
        // The DLL is not next to the application: the limit applies, and the report says why.
        auto off = cfg;
        off.archiveLoaderDll = root / "app" / "missing.dll";
        Pipeline p(off);
        p.scan();
        p.analyse();
        CHECK(p.compile());
        CHECK(!p.compiledOutput()->f4seArchiveLoader);
        CHECK(!p.compiledOutput()->isCompiled(p.session().findPlugin("ModA.esp")->index));
        bool said = false;
        for (const auto& is : p.validation()->issues)
            said |= is.category == "Archive Loader" && is.message.find("not used") != std::string::npos;
        CHECK(said);
    }
    {
        // Another game version: not used either.
        auto ng = cfg;
        ng.archiveLoaderDll = dll;
        ng.install.runtime = RuntimeProfile::NextGen;
        Pipeline p(ng);
        p.scan();
        p.analyse();
        CHECK(p.compile());
        CHECK(!p.compiledOutput()->f4seArchiveLoader);
    }
    cfg.archiveLoaderDll = dll;
    Pipeline p(cfg);
    p.scan();
    p.analyse();
    CHECK(p.compile());
    const auto* modA = p.session().findPlugin("ModA.esp");
    CHECK(p.compiledOutput()->isCompiled(modA->index)); // no "Archive list full"
    CHECK(p.compiledOutput()->f4seArchiveLoader);
    auto result = p.exportOutputs();
    const auto plugins = result.directory / "F4SE" / "Plugins";
    CHECK(std::filesystem::exists(plugins / Exporter::kArchiveLoaderDll));
    const auto manifest = slurpFile(plugins / Exporter::kArchiveManifest);
    CHECK(manifest.find("UserArchive1000.ba2\n") != std::string::npos);
    CHECK(manifest.find("ModA - Main.ba2\n") != std::string::npos);
    CHECK(manifest.find("UserArchive1000.ba2\n") < manifest.find("ModA - Main.ba2\n")); // INI order, ours last
    // The export's record names the loader's files where they are (not in the unfinished "<name>.tmp").
    {
        const auto rec = buildrecord::read(result.packageRoot);
        CHECK(rec.f4seArchiveLoader);
        CHECK_EQ(rec.app, versionString()); // which app build wrote it, with its source commit
        // The choices it was made with, beside it.
        CHECK(std::filesystem::is_regular_file(result.packageRoot / DecisionsFile::kFile));
        CHECK(rec.app.find(FO4MX_VERSION) == 0 && rec.app.find("(commit ") != std::string::npos);
        CHECK(std::string(buildCommit()).size() >= 7);
        auto marker = result.packageRoot / output::kRunMarker;
        if (!std::filesystem::exists(marker))
            marker = result.packageRoot.parent_path() / output::kRunMarker;
        CHECK(slurpFile(marker).find("app=" + versionString()) != std::string::npos);
        CHECK_EQ(rec.archiveLoaderFiles.size(), size_t(2));
        for (const auto& f : rec.archiveLoaderFiles)
            CHECK(!f.empty() && std::filesystem::is_regular_file(result.packageRoot / f));
    }

    // Apply writes the whole list, longer than the game reads: the loader supplies the rest.
    Exporter::applyArchiveIni(p.session(), *p.compiledOutput(), result.directory);
    const auto ini = slurpFile(root / "ini" / "Fallout4Custom.ini");
    CHECK(ini.find(longList + ", ModA - Main.ba2") != std::string::npos);

    // Switching over waits until the loader of this build is in the game's Data folder.
    installOutputs(p, root);
    auto r = resultOf(p);
    auto d = PostCompilation::check(p.session(), *p.compiledOutput(), r);
    CHECK(d.archiveLoaderNotLoaded.size() == 2);
    bool blocked = false, f4se = false;
    for (const auto& b : d.blockers)
        blocked |= b.find("archive loader") != std::string::npos;
    for (const auto& w : d.warnings)
        f4se |= w.find("through F4SE") != std::string::npos;
    CHECK(blocked);
    CHECK(f4se);
    std::filesystem::create_directories(root / "Game" / "Data" / "F4SE" / "Plugins");
    for (const char* name : {Exporter::kArchiveLoaderDll, Exporter::kArchiveManifest})
        std::filesystem::copy_file(plugins / name, root / "Game" / "Data" / "F4SE" / "Plugins" / name,
                                   std::filesystem::copy_options::overwrite_existing);
    d = PostCompilation::check(p.session(), *p.compiledOutput(), r);
    CHECK(d.archiveLoaderNotLoaded.empty());
    for (const auto& b : d.blockers)
        CHECK(b.find("archive loader") == std::string::npos);
}

namespace {
struct StaysResult {
    bool labInPatch = false, labLighting = false;
    bool worldInPatch = false, worldClimate = false;
    bool outsideInPatch = false, outsideLocation = false, outsideWithWorld = false;
    bool worldInOutput = false, outsideInOutput = false;
    bool quietCell = false; // a cell nothing changed: not written
    bool reported = false;
};
// Base.esm (stays) defines an interior cell, a worldspace and an exterior cell; ModP.esp changes their
// lighting, climate and location; ModL.esp, the winner, repeats Base's values. ModP and ModL stay. With
// `placedRef`, ModQ.esp (compiled, loading before ModP) places a reference in the exterior cell, so an
// output holds the worldspace and the cell (copied as the game loads them).
StaysResult compileWinnerStays(const char* name, bool merge, bool placedRef)
{
    auto root = buildInstall(name);
    auto data = root / "Game" / "Data";
    std::vector<uint8_t> xcllBase(92, 0), xcllP(92, 0);
    xcllP[0] = 0x22;
    auto lab = [&](const std::vector<uint8_t>& xcll) {
        std::vector<uint8_t> d(2, 0);
        d[0] = 1;
        return record("CELL", 0x01000803, {zs("EDID", "Lab"), raw("DATA", d), raw("XCLL", xcll)});
    };
    auto quiet = [&]() { return record("CELL", 0x01000805, {zs("EDID", "Quiet"), raw("DATA", {1, 0})}); };
    auto world = [&](uint32_t climate) {
        return record("WRLD", 0x01000810, {zs("EDID", "Wasteland"), u32("CNAM", climate)});
    };
    auto outside = [&](bool location) {
        std::vector<Subrecord> subs{zs("EDID", "Outside"), raw("DATA", {2, 0}), raw("XCLC", gridBytes(3, -4))};
        if (location)
            subs.push_back(u32("XLCN", 0x01000806));
        return record("CELL", 0x01000811, subs);
    };
    writePlugin(data / "Base.esm", {"Fallout4.esm"},
                {lab(xcllBase), quiet(), record("LCTN", 0x01000806, {zs("EDID", "Town")}),
                 record("CLMT", 0x01000807, {zs("EDID", "Dry")}), record("CLMT", 0x01000808, {zs("EDID", "Wet")}),
                 world(0x01000807), outside(false)},
                ESM);
    std::string order = "*Base.esm\n*ModA.esp\n*ModB.esp\n*ModC.esp\n";
    if (placedRef) {
        writePlugin(data / "ModQ.esp", {"Fallout4.esm", "Base.esm"},
                    {world(0x01000807), outside(false),
                     record("REFR", 0x02000800, {zs("EDID", "Signpost"), u32("NAME", 0x800)})});
        order += "*ModQ.esp\n";
    }
    writePlugin(data / "ModP.esp", {"Fallout4.esm", "Base.esm"},
                {lab(xcllP), quiet(), world(0x01000808), outside(true)});
    writePlugin(data / "ModL.esp", {"Fallout4.esm", "Base.esm"},
                {lab(xcllBase), quiet(), world(0x01000807), outside(false)});
    writeFile(root / "plugins.txt", order + "*ModP.esp\n*ModL.esp\n");
    auto cfg = configFor(root);
    cfg.analysis.excludedPlugins = {"Base.esm", "ModP.esp", "ModL.esp"};
    cfg.compile.mergeCellConfig = merge;
    Pipeline p(cfg);
    p.scan();
    p.analyse();
    StaysResult r;
    CHECK(p.compile());
    CHECK_EQ(p.validation()->errors, uint64_t(0));
    const auto& s = p.session();
    const auto* out = p.compiledOutput();
    if (placedRef)
        CHECK(out->isCompiled(s.findPlugin("ModQ.esp")->index));
    const PluginIndex base = s.findPlugin("Base.esm")->index;
    for (const auto& i : out->issues)
        r.reported |= i.category == "Cell Configuration";
    auto inPatch = [&](const EmittedRecord& e) { return out->outputs.at(static_cast<size_t>(e.output)).patch; };
    int worldOutput = -1, outsideOutput = -1;
    for (const auto& e : out->records) {
        auto sub = [&](const char* sig) -> const NormSub* {
            for (const auto& f : e.fields.fields)
                for (const auto& x : f.subs)
                    if (x.sig == Signature::fromString(sig))
                        return &x;
            return nullptr;
        };
        if (e.editorId == "Lab") {
            r.labInPatch = inPatch(e);
            const auto* x = sub("XCLL");
            r.labLighting = x && !x->bytes.empty() && x->bytes[0] == 0x22;
        } else if (e.editorId == "Quiet") {
            r.quietCell = true;
        } else if (e.editorId == "Wasteland") {
            (inPatch(e) ? r.worldInPatch : r.worldInOutput) = true;
            const auto* x = sub("CNAM");
            r.worldClimate = x && !x->refs.empty() && x->refs[0].second == FormKey{base, 0x808};
            worldOutput = e.output;
        } else if (e.editorId == "Outside") {
            (inPatch(e) ? r.outsideInPatch : r.outsideInOutput) = true;
            const auto* x = sub("XLCN");
            r.outsideLocation = x && !x->refs.empty() && x->refs[0].second == FormKey{base, 0x806};
            outsideOutput = e.output;
        }
    }
    r.outsideWithWorld = outsideOutput >= 0 && outsideOutput == worldOutput;
    auto result = p.exportOutputs();
    CHECK_EQ(p.validation()->errors, uint64_t(0)); // the written-content check agrees with the plan
    for (const auto& f : result.pluginFiles)
        CHECK(checkLayout(PluginFile::load(f), true).problems.empty());
    return r;
}
} // namespace

// Cell configuration merge for cells and worldspaces whose winning version stays in the load order: no
// output would write them, so the merged versions go to the patch (an exterior cell with its
// worldspace). One whose versions bring nothing forward is not written. When an output already holds
// the worldspace and the cell (a compiled reference in the cell), the merge is applied there.
TEST(cell_configuration_merge_writes_cells_whose_winner_stays)
{
    const auto on = compileWinnerStays("cellstayson", true, false);
    CHECK(on.labInPatch);
    CHECK(on.labLighting);
    CHECK(on.worldInPatch);
    CHECK(on.worldClimate);
    CHECK(on.outsideInPatch);
    CHECK(on.outsideLocation);
    CHECK(on.outsideWithWorld);
    CHECK(!on.quietCell);
    CHECK(on.reported);

    const auto off = compileWinnerStays("cellstaysoff", false, false);
    CHECK(!off.labInPatch);
    CHECK(!off.worldInPatch);
    CHECK(!off.outsideInPatch);
    CHECK(!off.reported);

    const auto held = compileWinnerStays("cellstaysheld", true, true);
    CHECK(held.worldInOutput);
    CHECK(held.worldClimate);
    CHECK(held.outsideInOutput);
    CHECK(held.outsideLocation);
    CHECK(held.outsideWithWorld);
    CHECK(held.labInPatch);
}

// Large references (WRLD RNAM): the game replaces a worldspace's list with a later plugin's. Base.esm lists a
// static in cell (0, 0); ModQ.esp (compiled) lists its own new static there too; ModL.esp (stays, the winner)
// has no RNAM. Today the game uses ModQ's list; after compiling ModQ the winner would leave Base's in force,
// so the written worldspace carries ModQ's list, translated to the output, and the patch reproduces it.
TEST(large_references_in_force_are_kept_when_their_plugin_compiles)
{
    auto root = buildInstall("largerefs");
    auto data = root / "Game" / "Data";
    auto rnam = [](std::vector<uint32_t> refs) {
        std::vector<uint8_t> d(8 + refs.size() * 8, 0);
        storeLE<uint32_t>(d.data() + 4, static_cast<uint32_t>(refs.size()));
        for (size_t i = 0; i < refs.size(); ++i)
            storeLE<uint32_t>(d.data() + 8 + i * 8, refs[i]);
        return raw("RNAM", d);
    };
    auto world = [&](std::optional<Subrecord> large) {
        std::vector<Subrecord> subs{zs("EDID", "Wasteland")};
        if (large)
            subs.push_back(*large);
        subs.push_back(u32("CNAM", 0x01000807));
        return record("WRLD", 0x01000810, subs);
    };
    writePlugin(data / "Base.esm", {"Fallout4.esm"},
                {record("CLMT", 0x01000807, {zs("EDID", "Dry")}), record("STAT", 0x01000820, {zs("EDID", "Tower")}),
                 world(rnam({0x01000820}))},
                ESM);
    writePlugin(data / "ModQ.esp", {"Fallout4.esm", "Base.esm"},
                {world(rnam({0x01000820, 0x02000800})), record("STAT", 0x02000800, {zs("EDID", "Pylon")})});
    writePlugin(data / "ModL.esp", {"Fallout4.esm", "Base.esm"}, {world(std::nullopt)});
    writeFile(root / "plugins.txt", "*Base.esm\n*ModA.esp\n*ModQ.esp\n*ModL.esp\n");
    auto cfg = configFor(root);
    cfg.analysis.excludedPlugins = {"Base.esm", "ModL.esp"};
    cfg.compile.mergeCellConfig = true;
    Pipeline p(cfg);
    p.scan();
    p.analyse();
    CHECK(p.compile());
    CHECK_EQ(p.validation()->errors, uint64_t(0));
    const auto& s = p.session();
    const auto* out = p.compiledOutput();
    CHECK(out->isCompiled(s.findPlugin("ModQ.esp")->index));
    bool reported = false;
    for (const auto& i : out->issues)
        reported |= i.category == "Large References" && i.severity == Severity::Info;
    CHECK(reported);
    auto result = p.exportOutputs();
    CHECK_EQ(p.validation()->errors, uint64_t(0)); // written-content check
    OutputSet files(result.pluginFiles);
    const auto* w = files.byEditorId("Wasteland");
    CHECK(w != nullptr);
    if (!w)
        return;
    const auto* r = w->record.find(Signature("RNAM"));
    CHECK(r && r->data.size() == 24);
    if (!r || r->data.size() != 24)
        return;
    CHECK_EQ(loadLE<uint32_t>(r->data.data() + 4), 2u);
    std::set<std::pair<std::string, uint32_t>> named{files.resolve(*w, loadLE<uint32_t>(r->data.data() + 8)),
                                                     files.resolve(*w, loadLE<uint32_t>(r->data.data() + 16))};
    CHECK(named.count({"Base.esm", 0x820}) == 1);
    const auto* pylon = files.byEditorId("Pylon");
    CHECK(pylon != nullptr);
    if (pylon)
        CHECK(named.count(files.identity(*pylon)) == 1); // ModQ's static, at its new FormID in the output
    for (const auto& f : result.pluginFiles)
        CHECK(checkLayout(PluginFile::load(f), true).problems.empty());
}

// When the two readings of today's list disagree (Base.esm lists cells (0, 0) and (1, 0), the compiled ModQ.esp
// only (0, 0)), nothing is guessed: the worldspace is left as it is and a warning says so.
TEST(large_references_left_as_they_are_when_today_is_ambiguous)
{
    auto root = buildInstall("largerefsamb");
    auto data = root / "Game" / "Data";
    auto rnam = [](int16_t x, std::vector<uint32_t> refs) {
        std::vector<uint8_t> d(8 + refs.size() * 8, 0);
        storeLE<uint16_t>(d.data() + 2, static_cast<uint16_t>(x));
        storeLE<uint32_t>(d.data() + 4, static_cast<uint32_t>(refs.size()));
        for (size_t i = 0; i < refs.size(); ++i)
            storeLE<uint32_t>(d.data() + 8 + i * 8, refs[i]);
        return raw("RNAM", d);
    };
    auto world = [&](std::vector<Subrecord> large) {
        std::vector<Subrecord> subs{zs("EDID", "Wasteland")};
        subs.insert(subs.end(), large.begin(), large.end());
        subs.push_back(u32("CNAM", 0x01000807));
        return record("WRLD", 0x01000810, subs);
    };
    writePlugin(data / "Base.esm", {"Fallout4.esm"},
                {record("CLMT", 0x01000807, {zs("EDID", "Dry")}), record("STAT", 0x01000820, {zs("EDID", "Tower")}),
                 world({rnam(0, {0x01000820}), rnam(1, {0x01000820})})},
                ESM);
    writePlugin(data / "ModQ.esp", {"Fallout4.esm", "Base.esm"},
                {world({rnam(0, {0x02000800})}), record("STAT", 0x02000800, {zs("EDID", "Pylon")})});
    writePlugin(data / "ModL.esp", {"Fallout4.esm", "Base.esm"}, {world({})});
    writeFile(root / "plugins.txt", "*Base.esm\n*ModA.esp\n*ModQ.esp\n*ModL.esp\n");
    auto cfg = configFor(root);
    cfg.analysis.excludedPlugins = {"Base.esm", "ModL.esp"};
    cfg.compile.mergeCellConfig = true;
    Pipeline p(cfg);
    p.scan();
    p.analyse();
    CHECK(p.compile());
    CHECK_EQ(p.validation()->errors, uint64_t(0));
    bool warned = false, carried = false;
    for (const auto& i : p.compiledOutput()->issues) {
        warned |= i.category == "Large References" && i.severity == Severity::Warning;
        carried |= i.category == "Large References" && i.severity == Severity::Info;
    }
    CHECK(warned);
    CHECK(!carried);
    for (const auto& e : p.compiledOutput()->records)
        if (e.editorId == "Wasteland")
            for (const auto& f : e.fields.fields)
                CHECK(f.sig != Signature("RNAM"));
}
