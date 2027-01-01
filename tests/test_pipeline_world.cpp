// Pipeline tests: cells, worldspaces, navmeshes, previs and precombines in compiled outputs.

#include "PipelineFixtures.hpp"
#include "Test.hpp"

using namespace fo4mx;
using namespace fo4mx::fixtures;

// A placed reference its plugin stores in a top-level group (a malformed plugin) cannot be written
// where it belongs: its plugin stays in the load order instead of the export failing (build 82).
TEST(reference_stored_outside_a_cell_keeps_its_plugin)
{
    auto root = buildInstall("toplevelrefr");
    auto data = root / "Game" / "Data";
    // Written as a top-level KYWD group, then renamed: a top-level REFR group holding a REFR.
    writePlugin(data / "ModBad.esp", {"Fallout4.esm"},
                {record("KYWD", 0x01000900, {zs("EDID", "LooseRef"), u32("NAME", 0x800)})});
    {
        std::ifstream in(data / "ModBad.esp", std::ios::binary);
        std::string bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        in.close();
        for (size_t at = bytes.find("KYWD"); at != std::string::npos; at = bytes.find("KYWD", at + 4))
            bytes.replace(at, 4, "REFR");
        writeFile(data / "ModBad.esp", bytes);
    }
    writeFile(root / "plugins.txt", "*ModA.esp\n*ModB.esp\n*ModC.esp\n*ModBad.esp\n");
    Pipeline p(configFor(root));
    p.scan();
    p.analyse();
    CHECK(p.compile());
    CHECK_EQ(p.validation()->errors, uint64_t(0));
    const auto& kept = p.session().autoRetained;
    CHECK(kept.count("modbad.esp") && kept.at("modbad.esp").find("outside any cell") != std::string::npos);
    auto result = p.exportOutputs(); // must not throw
    CHECK(!result.pluginFiles.empty());
}

// A cell's previs (XPRI) and combined (XCRI) reference lists stay sorted by FormID after their FormIDs
// are rewritten into the output's master numbering. ModS lists its masters out of load order (MastB
// before MastA), so its sorted lists come out in the opposite order once rewritten.
TEST(cell_reference_lists_stay_sorted_after_rewriting)
{
    auto root = buildInstall("sortedlists");
    auto data = root / "Game" / "Data";
    writePlugin(data / "MastA.esp", {"Fallout4.esm"}, {record("KYWD", 0x01000801, {zs("EDID", "RefA")})});
    writePlugin(data / "MastB.esp", {"Fallout4.esm"}, {record("KYWD", 0x01000801, {zs("EDID", "RefB")})});
    std::vector<uint8_t> xpri(8);
    storeLE<uint32_t>(xpri.data(), 0x01000801);     // MastB's record
    storeLE<uint32_t>(xpri.data() + 4, 0x02000801); // MastA's record
    std::vector<uint8_t> xcri(8 + 4 + 16, 0);
    storeLE<uint32_t>(xcri.data(), 1);
    storeLE<uint32_t>(xcri.data() + 4, 4);
    storeLE<uint32_t>(xcri.data() + 8, 0xABCDEF01);
    storeLE<uint32_t>(xcri.data() + 12, 0x01000801);
    storeLE<uint32_t>(xcri.data() + 16, 0xABCDEF01);
    storeLE<uint32_t>(xcri.data() + 20, 0x02000801);
    storeLE<uint32_t>(xcri.data() + 24, 0xABCDEF01);
    writePlugin(data / "ModS.esp", {"Fallout4.esm", "MastB.esp", "MastA.esp"},
                {record("CELL", 0x00000805, {zs("EDID", "VanillaCell"), raw("XPRI", xpri), raw("XCRI", xcri)}),
                 record("KYWD", 0x03000800, {zs("EDID", "OwnRecord")})});
    writeFile(root / "plugins.txt", "*ModA.esp\n*ModB.esp\n*ModC.esp\n*MastA.esp\n*MastB.esp\n*ModS.esp\n");
    auto cfg = configFor(root);
    cfg.analysis.excludedPlugins = {"MastA.esp", "MastB.esp"};
    Pipeline p(cfg);
    p.scan();
    p.analyse();
    CHECK(p.compile());
    CHECK_EQ(p.validation()->errors, uint64_t(0));
    const auto* out = p.compiledOutput();
    CHECK(out->isCompiled(p.session().findPlugin("ModS.esp")->index));
    bool found = false;
    for (const auto& op : out->outputs)
        for (const auto& rec : op.built) {
            if (rec.header.signature != Signature("CELL"))
                continue;
            for (const auto& sr : rec.subrecords) {
                if (sr.signature == Signature("XPRI")) {
                    found = true;
                    CHECK_EQ(sr.data.size(), size_t(8));
                    const uint32_t a = loadLE<uint32_t>(sr.data.data()), b = loadLE<uint32_t>(sr.data.data() + 4);
                    CHECK(a < b);
                    // MastA loads first, so its record now has the lower master index.
                    CHECK_EQ(op.masterNames.at(a >> 24), std::string("MastA.esp"));
                }
                if (sr.signature == Signature("XCRI")) {
                    const uint32_t a = loadLE<uint32_t>(sr.data.data() + 12), b = loadLE<uint32_t>(sr.data.data() + 20);
                    CHECK(a < b);
                    CHECK_EQ(op.masterNames.at(a >> 24), std::string("MastA.esp"));
                    CHECK_EQ(loadLE<uint32_t>(sr.data.data() + 16), 0xABCDEF01u); // mesh stays with its reference
                }
            }
        }
    CHECK(found);
}

// An override of another record type (made for an older version of its master, where the FormID was
// a different record): the game keeps the first definition and ignores the override (checked in game
// with StoryWealth-eXoArmors' recipe "overriding" Enclave-X02's placed light). Both plugins compile,
// the original is written and the override is reported, not written.
TEST(override_of_another_record_type_is_ignored_as_in_game)
{
    auto root = buildInstall("typemismatch");
    auto data = root / "Game" / "Data";
    writePlugin(data / "Armor.esp", {"Fallout4.esm"},
                {record("KYWD", 0x01000801, {zs("EDID", "ArmorKeyword")})});
    writePlugin(data / "ArmorPatch.esp", {"Fallout4.esm", "Armor.esp"},
                {record("GLOB", 0x01000801, {zs("EDID", "StaleOverride"), raw("FNAM", {'f'}), u32("FLTV", 0)}),
                 record("KYWD", 0x02000800, {zs("EDID", "PatchKeyword")})});
    writeFile(root / "plugins.txt", "*ModA.esp\n*ModB.esp\n*ModC.esp\n*Armor.esp\n*ArmorPatch.esp\n");
    Pipeline p(configFor(root));
    p.scan();
    const auto& s = p.session();
    CHECK_EQ(s.typeMismatches.size(), size_t(1));
    if (s.typeMismatches.size() != 1)
        return;
    CHECK(s.typeMismatches[0].signature == Signature("GLOB"));
    CHECK(s.typeMismatches[0].original == Signature("KYWD"));
    CHECK_EQ(s.pluginName(s.typeMismatches[0].plugin), std::string("ArmorPatch.esp"));
    // Only the first definition is in the override chain, so it is the winner.
    const auto key = s.typeMismatches[0].key;
    CHECK(s.findGroup(key) != nullptr);
    if (!s.findGroup(key))
        return;
    CHECK_EQ(s.findGroup(key)->size(), 1u);
    CHECK(s.winner(key)->signature == Signature("KYWD"));
    p.analyse();
    CHECK(p.compile());
    CHECK_EQ(p.validation()->errors, uint64_t(0));
    const auto* out = p.compiledOutput();
    CHECK(out->isCompiled(s.findPlugin("Armor.esp")->index));
    CHECK(out->isCompiled(s.findPlugin("ArmorPatch.esp")->index));
    CHECK(s.autoRetained.empty());
    bool reported = false;
    for (const auto& i : out->issues)
        if (i.category == "Broken in Source" && i.message.find("overrides a KYWD of Armor.esp") != std::string::npos)
            reported = true;
    CHECK(reported);
    auto it = out->indexByKey.find(key);
    CHECK(it != out->indexByKey.end());
    if (it != out->indexByKey.end())
        CHECK(out->records[it->second].sig == Signature("KYWD"));
}

// P2a: a new reference listed only in its cell's precombine data (XCRI) compiles: the precombined
// meshes hold no FormIDs and are found by the cell, which keeps its FormID; XCRI is rewritten with the
// new FormID. A new reference also in the previs data (XPRI) keeps its plugin out (the .uvd holds its
// FormID). The cell here is World.esm's own, so World.esm stays (a new cell with precombines).
TEST(new_reference_in_precombines_only_compiles)
{
    auto root = buildInstall("precombined");
    auto data = root / "Game" / "Data";
    writePlugin(data / "World.esm", {"Fallout4.esm"},
                {record("CELL", 0x01000803, {zs("EDID", "Vault")}),
                 record("CELL", 0x01000805, {zs("EDID", "Vault2")}),
                 record("REFR", 0x01000804, {zs("EDID", "Chair"), u32("NAME", 0x800)})},
                ESM);
    // XCRI: 1 mesh, 1 reference: mesh ID, then (reference, mesh ID).
    auto xcriFor = [](uint32_t ref) {
        std::vector<uint8_t> x(8 + 4 + 8, 0);
        storeLE<uint32_t>(x.data(), 1);
        storeLE<uint32_t>(x.data() + 4, 2);
        storeLE<uint32_t>(x.data() + 8, 0xABCDEF01);
        storeLE<uint32_t>(x.data() + 12, ref);
        storeLE<uint32_t>(x.data() + 16, 0xABCDEF01);
        return x;
    };
    writePlugin(data / "ModQ.esp", {"Fallout4.esm", "World.esm"},
                {record("CELL", 0x01000803, {zs("EDID", "Vault"), raw("XCRI", xcriFor(0x02000800))}),
                 record("REFR", 0x02000800, {zs("EDID", "Combined"), u32("NAME", 0x800)})});
    std::vector<uint8_t> xpri(4);
    storeLE<uint32_t>(xpri.data(), 0x02000800);
    writePlugin(data / "ModV.esp", {"Fallout4.esm", "World.esm"},
                {record("CELL", 0x01000805, {zs("EDID", "Vault2"), raw("XPRI", xpri), raw("XCRI", xcriFor(0x02000800))}),
                 record("REFR", 0x02000800, {zs("EDID", "Previs"), u32("NAME", 0x800)})});
    writeFile(root / "plugins.txt", "*World.esm\n*ModA.esp\n*ModB.esp\n*ModC.esp\n*ModQ.esp\n*ModV.esp\n");
    Pipeline p(configFor(root));
    p.scan();
    p.analyse();
    CHECK_EQ(p.session().findPlugin("ModQ.esp")->eligibility, Eligibility::Eligible);
    CHECK(p.compile());
    CHECK_EQ(p.validation()->errors, uint64_t(0));
    const auto& s = p.session();
    const auto* out = p.compiledOutput();
    CHECK(out->isCompiled(s.findPlugin("ModQ.esp")->index));
    CHECK(!out->isCompiled(s.findPlugin("ModV.esp")->index));
    CHECK(s.autoRetained.count("modv.esp") == 1 &&
          s.autoRetained.at("modv.esp").find("previs data") != std::string::npos);
    CHECK(s.autoRetained.count("world.esm") == 1); // its own cells carry precombine data
    // The output's cell lists the reference by its new FormID, still with its mesh.
    const FormKey ref{s.findPlugin("ModQ.esp")->index, 0x800};
    bool found = false;
    for (const auto& op : out->outputs)
        for (const auto& rec : op.built) {
            if (rec.header.signature != Signature("CELL"))
                continue;
            // The cell keeps its Editor ID (coc finds interior cells by it).
            bool edid = false;
            for (const auto& sr : rec.subrecords)
                edid |= sr.signature == Signature("EDID") && std::string(sr.data.begin(), sr.data.end()).rfind("Vault", 0) == 0;
            CHECK(edid);
            for (const auto& sr : rec.subrecords)
                if (sr.signature == Signature("XCRI")) {
                    found = true;
                    bool ok = true;
                    CHECK_EQ(loadLE<uint32_t>(sr.data.data() + 12), out->translate(s, ref, op.index, &ok));
                    CHECK(ok);
                    CHECK_EQ(loadLE<uint32_t>(sr.data.data() + 16), 0xABCDEF01u);
                }
        }
    CHECK(found);
    bool noted = false;
    for (const auto& i : out->issues)
        noted |= i.category == "Precombined Reference" && i.severity == Severity::Info;
    CHECK(noted);
}

// A cell kept out for its previs data (a new reference in the previs file of its cluster's cell, RVIS)
// gets read-only evidence: its previs file's IDs read in the
// numbering of each plugin that could own them, compared with the cell's XPRI; and its precombined
// meshes looked up by the cell's plugin and FormID (no folder for Fallout4.esm).
TEST(previs_check_reports_what_the_previs_file_holds)
{
    auto root = buildInstall("previscheck");
    auto data = root / "Game" / "Data";
    std::vector<uint8_t> xpri(4);
    storeLE<uint32_t>(xpri.data(), 0x01000800);
    std::vector<uint8_t> xcri(8 + 4, 0);
    storeLE<uint32_t>(xcri.data(), 1);
    storeLE<uint32_t>(xcri.data() + 8, 0x1234ABCD);
    writePlugin(data / "ModP.esp", {"Fallout4.esm"},
                {record("CELL", 0x00000805, {zs("EDID", "VanillaCell"), u32("RVIS", 0x00000806), raw("XPRI", xpri),
                                              raw("XCRI", xcri)}),
                 record("REFR", 0x01000800, {zs("EDID", "PrevisRef"), u32("NAME", 0x800)})});
    std::vector<uint8_t> uvd(0x150 + 8, 0);
    storeLE<uint32_t>(uvd.data(), 0xD6000012);
    storeLE<uint32_t>(uvd.data() + 0x08, uint32_t(uvd.size()));
    storeLE<uint32_t>(uvd.data() + 0x40, 2);
    storeLE<uint32_t>(uvd.data() + 0x50, 0x150);
    storeLE<uint32_t>(uvd.data() + 0x150, 0xFD000000);
    storeLE<uint32_t>(uvd.data() + 0x154, 0x01000800); // ModP's reference, in ModP's numbering
    std::filesystem::create_directories(data / "Vis" / "Fallout4.esm");
    writeFile(data / "Vis" / "Fallout4.esm" / "00000806.uvd", std::string(uvd.begin(), uvd.end()));
    std::filesystem::create_directories(data / "Meshes" / "Precombined");
    writeFile(data / "Meshes" / "Precombined" / "00000805_1234ABCD_OC.nif", "nif");
    writeFile(root / "plugins.txt", "*ModA.esp\n*ModB.esp\n*ModC.esp\n*ModP.esp\n");
    Pipeline p(configFor(root));
    p.scan();
    p.analyse();
    CHECK(p.compile());
    CHECK(p.session().autoRetained.count("modp.esp") == 1);
    const auto& checks = p.session().previsChecks;
    CHECK_EQ(checks.size(), size_t(1));
    if (checks.empty())
        return;
    const std::string& t = checks.begin()->second;
    CHECK(t.find("Precombined meshes found: 1 of 1") != std::string::npos);
    CHECK(t.find("vis\\fallout4.esm\\00000806.uvd") != std::string::npos); // the file RVIS names
    CHECK(t.find("2 IDs, 1 combined objects, 1 FormIDs") != std::string::npos);
    CHECK(t.find("Read in ModP.esp's numbering: 1 exist, 1 in XPRI, 0 in XCRI; 0 XPRI references not in the file") !=
          std::string::npos);
    // Everything matches in the winning plugin's numbering: nothing listed.
    CHECK(t.find("File IDs not in XPRI") == std::string::npos);
    CHECK(t.find("XPRI references not in the file (") == std::string::npos);
    // In Fallout4.esm's numbering the same value names one of its own records (an index past a
    // plugin's masters is the plugin itself, as in game), which is in no list of this cell.
    CHECK(t.find("Read in Fallout4.esm's numbering: 1 exist, 0 in XPRI, 0 in XCRI; 1 XPRI references not in the file") !=
          std::string::npos);
    bool reported = false;
    for (const auto& i : p.validation()->issues)
        reported |= i.category == "Previs Check";
    CHECK(reported);
}

// P1.1: when the previs file and the cell's XPRI differ, the check names the differences in the
// winning cell record's numbering: file IDs that are no XPRI reference, and XPRI references the file
// lacks.
TEST(previs_check_names_what_does_not_match)
{
    auto root = buildInstall("previsdiff");
    auto data = root / "Game" / "Data";
    std::vector<uint8_t> xpri(8);
    storeLE<uint32_t>(xpri.data(), 0x01000800);
    storeLE<uint32_t>(xpri.data() + 4, 0x01000801);
    writePlugin(data / "ModP.esp", {"Fallout4.esm"},
                {record("CELL", 0x00000805, {zs("EDID", "VanillaCell"), u32("RVIS", 0x00000806), raw("XPRI", xpri)}),
                 record("REFR", 0x01000800, {zs("EDID", "InFile"), u32("NAME", 0x800)}),
                 record("REFR", 0x01000801, {zs("EDID", "NotInFile"), u32("NAME", 0x800)})});
    std::vector<uint8_t> uvd(0x150 + 8, 0);
    storeLE<uint32_t>(uvd.data(), 0xD6000012);
    storeLE<uint32_t>(uvd.data() + 0x08, uint32_t(uvd.size()));
    storeLE<uint32_t>(uvd.data() + 0x40, 2);
    storeLE<uint32_t>(uvd.data() + 0x50, 0x150);
    storeLE<uint32_t>(uvd.data() + 0x150, 0x01000800); // matches
    storeLE<uint32_t>(uvd.data() + 0x154, 0x01000999); // a record ModP does not have
    std::filesystem::create_directories(data / "Vis" / "Fallout4.esm");
    writeFile(data / "Vis" / "Fallout4.esm" / "00000806.uvd", std::string(uvd.begin(), uvd.end()));
    writeFile(root / "plugins.txt", "*ModA.esp\n*ModB.esp\n*ModC.esp\n*ModP.esp\n");
    Pipeline p(configFor(root));
    p.scan();
    p.analyse();
    CHECK(p.compile());
    const auto& checks = p.session().previsChecks;
    CHECK_EQ(checks.size(), size_t(1));
    if (checks.empty())
        return;
    const std::string& t = checks.begin()->second;
    CHECK(t.find("File IDs not in XPRI (1): 01000999 = nothing in ModP.esp") != std::string::npos);
    CHECK(t.find("XPRI references not in the file (1): NotInFile [REFR:") != std::string::npos);
}

// Version Control Info is kept: each written record carries the header values of the version written
// (the winner's), as the game sees them today. The game compares cells' and references' timestamps
// with the cells' precombine and previs data and treats "none" as changed, disabling them; an output
// that wrote every record with none broke USAFSatellite01 (found with PJM's previsbine tools).
TEST(version_control_info_of_the_written_version_is_kept)
{
    auto root = buildInstall("versioncontrol");
    auto data = root / "Game" / "Data";
    auto withVc = [](Record r, uint32_t vc1, uint16_t vc2) {
        r.header.versionControl1 = vc1;
        r.header.versionControl2 = vc2;
        return r;
    };
    const uint32_t cellDate = (26u << 9) | (10u << 5) | 31u; // 2026-10-31
    writePlugin(data / "ModD.esp", {"Fallout4.esm"},
                {withVc(record("KYWD", 0x01000800, {zs("EDID", "Defined")}), 0x00010000 | 100, 7)});
    writePlugin(data / "ModV.esp", {"Fallout4.esm", "ModD.esp"},
                {withVc(record("CELL", 0x00000805, {zs("EDID", "VanillaCell")}), 0x00AB0000 | cellDate, 0x1A2B),
                 withVc(record("REFR", 0x02000800, {zs("EDID", "NewRef"), u32("NAME", 0x800)}), 0x00CD0000 | 200, 0x0101),
                 withVc(record("KYWD", 0x01000800, {zs("EDID", "DefinedEdit")}), 0x00EF0000 | 300, 9)});
    writeFile(root / "plugins.txt", "*ModA.esp\n*ModB.esp\n*ModC.esp\n*ModD.esp\n*ModV.esp\n");
    Pipeline p(configFor(root));
    p.scan();
    p.analyse();
    CHECK(p.compile());
    CHECK_EQ(p.validation()->errors, uint64_t(0));
    const auto* out = p.compiledOutput();
    CHECK(out->isCompiled(p.session().findPlugin("ModV.esp")->index));
    std::map<std::string, std::pair<uint32_t, uint16_t>> seen;
    for (const auto& op : out->outputs)
        for (const auto& rec : op.built)
            seen[rec.editorId()] = {rec.header.versionControl1, rec.header.versionControl2};
    CHECK(seen.count("VanillaCell") && seen["VanillaCell"].first == (0x00AB0000u | cellDate) &&
          seen["VanillaCell"].second == 0x1A2B);
    CHECK(seen.count("NewRef") && seen["NewRef"].first == (0x00CD0000u | 200) && seen["NewRef"].second == 0x0101);
    // The keyword is ModD's record; ModV's version wins, so ModV's values are written.
    CHECK(seen.count("DefinedEdit") && seen["DefinedEdit"].first == (0x00EF0000u | 300) && seen["DefinedEdit"].second == 9);

    // And they reach the file.
    auto result = p.exportOutputs();
    bool checked = false;
    for (const auto& f : result.pluginFiles) {
        auto file = PluginFile::load(f);
        file.forEachRecord([&](const RecordLocation& loc) {
            if (loc.header.signature == Signature("CELL")) {
                CHECK_EQ(loc.header.versionControl1, 0x00AB0000u | cellDate);
                checked = true;
            }
            return true;
        });
    }
    CHECK(checked);
}

// A forced winner (the user chose an earlier plugin's version) is written with that plugin's Version
// Control Info, not the last plugin's: for cells and references it decides how the game treats their
// precombine and previs data.
TEST(forced_winner_keeps_its_own_version_control_info)
{
    auto root = buildInstall("forcedvc");
    auto data = root / "Game" / "Data";
    auto withVc = [](Record r, uint32_t vc1, uint16_t vc2) {
        r.header.versionControl1 = vc1;
        r.header.versionControl2 = vc2;
        return r;
    };
    writePlugin(data / "ModV.esp", {"Fallout4.esm"},
                {withVc(record("CELL", 0x00000805, {zs("EDID", "VanillaCellV")}), 0x00110000 | 111, 1)});
    writePlugin(data / "ModW.esp", {"Fallout4.esm"},
                {withVc(record("CELL", 0x00000805, {zs("EDID", "VanillaCellW")}), 0x00220000 | 222, 2)});
    writeFile(root / "plugins.txt", "*ModA.esp\n*ModB.esp\n*ModC.esp\n*ModV.esp\n*ModW.esp\n");
    auto cfg = configFor(root);
    Pipeline probe(cfg);
    probe.scan();
    const auto* fo4 = probe.session().findPlugin("Fallout4.esm");
    const auto* modV = probe.session().findPlugin("ModV.esp");
    CHECK(fo4 && modV);
    if (!fo4 || !modV)
        return;
    cfg.compile.forcedWinners[FormKey{fo4->index, 0x805}.packed()] = modV->index;
    Pipeline p(cfg);
    p.scan();
    p.analyse();
    CHECK(p.compile());
    CHECK_EQ(p.validation()->errors, uint64_t(0));
    bool found = false;
    for (const auto& op : p.compiledOutput()->outputs)
        for (const auto& rec : op.built) {
            if (rec.header.signature != Signature("CELL"))
                continue;
            found = true;
            CHECK_EQ(rec.editorId(), std::string("VanillaCellV")); // ModV's version is written...
            CHECK_EQ(rec.header.versionControl1, 0x00110000u | 111); // ...with ModV's header values
            CHECK_EQ(rec.header.versionControl2, uint16_t(1));
        }
    CHECK(found);
}

namespace {
// A previs file with the given IDs in its table (header as the game's files have it).
std::string previsBytes(const std::vector<uint32_t>& ids)
{
    std::vector<uint8_t> b(0x150 + 4 * ids.size(), 0);
    storeLE<uint32_t>(b.data(), 0xD6000012);
    storeLE<uint32_t>(b.data() + 0x08, uint32_t(b.size()));
    storeLE<uint32_t>(b.data() + 0x40, uint32_t(ids.size()));
    storeLE<uint32_t>(b.data() + 0x50, 0x150);
    for (size_t i = 0; i < ids.size(); ++i)
        storeLE<uint32_t>(b.data() + 0x150 + 4 * i, ids[i]);
    return std::string(b.begin(), b.end());
}
} // namespace

// P2b: a cell written to an output wins in game, so its previs file is read in the output's numbering.
// ModW lists MastX as its master 01; the output lists MastZ before it (02), so the file's FormIDs are
// translated and the copy written loose; ModW's new reference in XPRI compiles with it. The copy is
// listed with its hash, so a later scan does not take it for a source.
TEST(previs_file_is_translated_into_the_output_numbering)
{
    auto root = buildInstall("previstranslate");
    auto data = root / "Game" / "Data";
    writePlugin(data / "MastZ.esp", {"Fallout4.esm"}, {record("KYWD", 0x01000800, {zs("EDID", "ZWord")})});
    writePlugin(data / "MastX.esp", {"Fallout4.esm"}, {record("KYWD", 0x01000800, {zs("EDID", "XRef")})});
    writePlugin(data / "ModZ.esp", {"Fallout4.esm", "MastZ.esp"}, {record("KYWD", 0x01000800, {zs("EDID", "ZWordEdit")})});
    std::vector<uint8_t> xpri(8);
    storeLE<uint32_t>(xpri.data(), 0x01000800);
    storeLE<uint32_t>(xpri.data() + 4, 0x02000800);
    writePlugin(data / "ModW.esp", {"Fallout4.esm", "MastX.esp"},
                {record("CELL", 0x00000805, {zs("EDID", "VanillaCell"), raw("XPRI", xpri)}),
                 record("REFR", 0x02000800, {zs("EDID", "NewPrevisRef"), u32("NAME", 0x800)})});
    std::filesystem::create_directories(data / "Vis" / "Fallout4.esm");
    writeFile(data / "Vis" / "Fallout4.esm" / "00000805.uvd", previsBytes({0xFD000000, 0x01000800, 0x02000800}));
    writeFile(root / "plugins.txt", "*ModA.esp\n*ModB.esp\n*ModC.esp\n*MastZ.esp\n*MastX.esp\n*ModZ.esp\n*ModW.esp\n");
    auto cfg = configFor(root);
    cfg.analysis.excludedPlugins = {"MastZ.esp", "MastX.esp"};
    Pipeline p(cfg);
    p.scan();
    p.analyse();
    CHECK(p.compile());
    CHECK_EQ(p.validation()->errors, uint64_t(0));
    const auto& s = p.session();
    const auto* out = p.compiledOutput();
    CHECK(out->isCompiled(s.findPlugin("ModW.esp")->index));
    CHECK_EQ(out->previsFiles.size(), size_t(1));
    if (out->previsFiles.empty())
        return;
    const auto& pf = out->previsFiles[0];
    CHECK_EQ(pf.path, std::string("vis\\fallout4.esm\\00000805.uvd"));
    CHECK_EQ(pf.numbering, std::string("ModW.esp"));
    CHECK_EQ(pf.formIds, size_t(2));
    const auto cellIt = out->indexByKey.find(pf.cell);
    CHECK(cellIt != out->indexByKey.end());
    if (cellIt == out->indexByKey.end())
        return;
    const int o = out->records[cellIt->second].output;
    bool ok = true;
    const uint32_t xref = out->translate(s, FormKey{s.findPlugin("MastX.esp")->index, 0x800}, o, &ok);
    const uint32_t wref = out->translate(s, FormKey{s.findPlugin("ModW.esp")->index, 0x800}, o, &ok);
    CHECK(ok);
    CHECK(xref != 0x01000800u); // MastX is not master 01 of the output
    CHECK_EQ(loadLE<uint32_t>(pf.bytes.data() + 0x150), 0xFD000000u); // combined objects untouched
    CHECK_EQ(loadLE<uint32_t>(pf.bytes.data() + 0x154), xref);
    CHECK_EQ(loadLE<uint32_t>(pf.bytes.data() + 0x158), wref);
    CHECK_EQ(pf.bytes.size(), size_t(0x150 + 12));
    bool noted = false;
    for (const auto& i : out->issues)
        noted |= i.category == "Previs Numbering" && i.severity == Severity::Info;
    CHECK(noted);

    auto result = p.exportOutputs();
    const auto written = result.directory / "vis" / "fallout4.esm" / "00000805.uvd";
    CHECK(std::filesystem::exists(written));
    CHECK(std::filesystem::exists(result.directory / "Multiplexer_Previs.tsv"));
    CHECK_EQ(result.previsFiles, size_t(1));
    std::ifstream in(written, std::ios::binary);
    std::string disk((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    CHECK(disk == std::string(pf.bytes.begin(), pf.bytes.end()));
    CHECK(Exporter::archiveWinnerCopies(result.directory).count("vis\\fallout4.esm\\00000805.uvd") == 1);
}

// Previs follow-up 3: an ID in a source previs file that points to no record today (a record its plugin
// does not contain, or a master index past its master list) finds nothing in the game now. It is given an
// ID that finds nothing in the output either, instead of keeping the cell's plugins out: in the owner's
// build one such ID in Vault111Cryo's file kept about a dozen plugins out. Each distinct ID gets its own,
// above every record the output holds; real records are translated as before.
TEST(previs_ids_that_point_to_no_record_are_mapped_to_nothing)
{
    auto root = buildInstall("previsnowhere");
    auto data = root / "Game" / "Data";
    writePlugin(data / "MastX.esp", {"Fallout4.esm"}, {record("KYWD", 0x01000800, {zs("EDID", "XRef")})});
    std::vector<uint8_t> xpri(4);
    storeLE<uint32_t>(xpri.data(), 0x01000800);
    writePlugin(data / "ModW.esp", {"Fallout4.esm", "MastX.esp"},
                {record("CELL", 0x00000805, {zs("EDID", "VanillaCell"), raw("XPRI", xpri)}),
                 record("REFR", 0x02000800, {zs("EDID", "NewPrevisRef"), u32("NAME", 0x800)})});
    std::filesystem::create_directories(data / "Vis" / "Fallout4.esm");
    // a real record of MastX, ModW's own missing record 999 (twice), and master index 09 (ModW has 2 masters)
    writeFile(data / "Vis" / "Fallout4.esm" / "00000805.uvd",
              previsBytes({0x01000800, 0x02000999, 0x09000001, 0x02000999}));
    writeFile(root / "plugins.txt", "*ModA.esp\n*ModB.esp\n*ModC.esp\n*MastX.esp\n*ModW.esp\n");
    auto cfg = configFor(root);
    cfg.analysis.excludedPlugins = {"MastX.esp"};
    Pipeline p(cfg);
    p.scan();
    p.analyse();
    CHECK(p.compile());
    CHECK_EQ(p.validation()->errors, uint64_t(0));
    const auto& s = p.session();
    const auto* out = p.compiledOutput();
    CHECK(out->isCompiled(s.findPlugin("ModW.esp")->index)); // no longer kept out
    CHECK_EQ(out->previsFiles.size(), size_t(1));
    if (out->previsFiles.empty())
        return;
    const auto& pf = out->previsFiles[0];
    CHECK_EQ(pf.formIds, size_t(4));
    const int o = out->records[out->indexByKey.at(pf.cell)].output;
    const auto& op = out->outputs[size_t(o)];
    bool ok = true;
    const uint32_t xref = out->translate(s, FormKey{s.findPlugin("MastX.esp")->index, 0x800}, o, &ok);
    CHECK(ok);
    const uint32_t a = loadLE<uint32_t>(pf.bytes.data() + 0x150);
    const uint32_t b = loadLE<uint32_t>(pf.bytes.data() + 0x154);
    const uint32_t c = loadLE<uint32_t>(pf.bytes.data() + 0x158);
    const uint32_t d = loadLE<uint32_t>(pf.bytes.data() + 0x15C);
    CHECK_EQ(a, xref);
    CHECK_EQ(b, d);   // the same missing ID gets the same replacement
    CHECK(b != c);    // distinct missing IDs get distinct ones
    uint32_t maxNew = 0;
    for (uint32_t ri : op.records)
        if (out->records[ri].isNew)
            maxNew = std::max(maxNew, out->records[ri].objectId);
    for (uint32_t v : {b, c}) {
        CHECK_EQ(v >> 24, uint32_t(op.masterNames.size())); // the output's own range
        CHECK((v & 0xFFFFFF) > maxNew);                       // above every record it holds
    }
    bool noted = false;
    for (const auto& i : out->issues)
        noted |= i.category == "Previs Numbering" && i.message.find("point to no record today") != std::string::npos;
    CHECK(noted);
}

// Previs follow-up 2: a previs file with no IDs (no ID table, offset 0) reads the same in any
// numbering, so the cell's plugins compile and the original file is used unchanged (Diamond City's
// 00000FE1 kept three plugins out).
TEST(previs_file_without_ids_needs_no_translation)
{
    auto root = buildInstall("previsempty");
    auto data = root / "Game" / "Data";
    writePlugin(data / "ModW.esp", {"Fallout4.esm"},
                {record("CELL", 0x00000805, {zs("EDID", "VanillaCell")}),
                 record("REFR", 0x01000800, {zs("EDID", "NewRef"), u32("NAME", 0x800)})});
    std::filesystem::create_directories(data / "Vis" / "Fallout4.esm");
    std::vector<uint8_t> empty(0x150, 0);
    storeLE<uint32_t>(empty.data(), 0xD6000012);
    storeLE<uint32_t>(empty.data() + 0x08, uint32_t(empty.size()));
    writeFile(data / "Vis" / "Fallout4.esm" / "00000805.uvd", std::string(empty.begin(), empty.end()));
    writeFile(root / "plugins.txt", "*ModA.esp\n*ModB.esp\n*ModC.esp\n*ModW.esp\n");
    auto cfg = configFor(root);
    Pipeline p(cfg);
    p.scan();
    p.analyse();
    CHECK(p.compile());
    CHECK_EQ(p.validation()->errors, uint64_t(0));
    const auto* out = p.compiledOutput();
    CHECK(out->isCompiled(p.session().findPlugin("ModW.esp")->index));
    CHECK(out->previsFiles.empty()); // nothing to translate: the original is used
    for (const auto& [plugin, why] : p.session().autoRetained)
        CHECK(why.find("not recognised") == std::string::npos);
}

// Translate previs files off (for comparing in game): the same plugins compile, nothing is written,
// and the report says the original file is used.
TEST(previs_translation_can_be_turned_off)
{
    auto root = buildInstall("previsoff");
    auto data = root / "Game" / "Data";
    writePlugin(data / "MastZ.esp", {"Fallout4.esm"}, {record("KYWD", 0x01000800, {zs("EDID", "ZWord")})});
    writePlugin(data / "MastX.esp", {"Fallout4.esm"}, {record("KYWD", 0x01000800, {zs("EDID", "XRef")})});
    writePlugin(data / "ModZ.esp", {"Fallout4.esm", "MastZ.esp"}, {record("KYWD", 0x01000800, {zs("EDID", "ZWordEdit")})});
    std::vector<uint8_t> xpri(8);
    storeLE<uint32_t>(xpri.data(), 0x01000800);
    storeLE<uint32_t>(xpri.data() + 4, 0x02000800);
    writePlugin(data / "ModW.esp", {"Fallout4.esm", "MastX.esp"},
                {record("CELL", 0x00000805, {zs("EDID", "VanillaCell"), raw("XPRI", xpri)}),
                 record("REFR", 0x02000800, {zs("EDID", "NewPrevisRef"), u32("NAME", 0x800)})});
    std::filesystem::create_directories(data / "Vis" / "Fallout4.esm");
    writeFile(data / "Vis" / "Fallout4.esm" / "00000805.uvd", previsBytes({0xFD000000, 0x01000800, 0x02000800}));
    writeFile(root / "plugins.txt", "*ModA.esp\n*ModB.esp\n*ModC.esp\n*MastZ.esp\n*MastX.esp\n*ModZ.esp\n*ModW.esp\n");
    auto cfg = configFor(root);
    cfg.analysis.excludedPlugins = {"MastZ.esp", "MastX.esp"};
    cfg.compile.translatePrevis = false;
    Pipeline p(cfg);
    p.scan();
    p.analyse();
    CHECK(p.compile());
    CHECK_EQ(p.validation()->errors, uint64_t(0));
    const auto* out = p.compiledOutput();
    CHECK(out->isCompiled(p.session().findPlugin("ModW.esp")->index));
    CHECK(out->previsFiles.empty());
    bool noted = false;
    for (const auto& i : out->issues)
        noted |= i.category == "Previs Numbering" && i.message.find("not translated") != std::string::npos;
    CHECK(noted);
    auto result = p.exportOutputs();
    CHECK(!std::filesystem::exists(result.directory / "vis" / "fallout4.esm" / "00000805.uvd"));
    CHECK(!std::filesystem::exists(result.directory / "Multiplexer_Previs.tsv"));
}

// Cell inheritance (PJM's previsbine guide): as the game reads each version of a cell, a non-partial
// version's flags, PCMB and VISI become current, its XPRI/XCRI only when present and not empty, and a
// partial version (flag 0x4000) changes none of these. The compiler works out the lists the game uses
// today from the whole chain and writes them into the cell; only what that cannot express (a partial
// version over a compiled version it would take its fields from) keeps the cell's chain out.
namespace {
struct InheritResult {
    bool earlierCompiled = false;
    bool laterCompiled = false;
    bool reported = false;  // a Cell Inheritance issue in the final round
    bool inherited = false; // an Info issue: lists written from an earlier version
    bool writtenXpri = false, writtenXcri = false; // the written cell has non-empty lists
    std::string retained;   // why ModP.esp was kept out
};

// Base.esm (stays) -> ModP.esp -> ModL.esp, each with a version of the cell. `lists`: 0 none,
// 1 non-empty XPRI and XCRI, 2 present but empty.
InheritResult compileInheritance(const char* name, int baseLists, int earlierLists, uint32_t earlierFlags,
                                 int laterLists, uint32_t laterFlags, bool excludeEarlier = false)
{
    auto root = buildInstall(name);
    auto data = root / "Game" / "Data";
    std::vector<uint8_t> xpri(4);
    storeLE<uint32_t>(xpri.data(), 0x01000804);
    std::vector<uint8_t> xcri(8 + 4 + 8, 0);
    storeLE<uint32_t>(xcri.data(), 1);
    storeLE<uint32_t>(xcri.data() + 4, 2);
    storeLE<uint32_t>(xcri.data() + 8, 0xABCDEF01);
    storeLE<uint32_t>(xcri.data() + 12, 0x01000804);
    storeLE<uint32_t>(xcri.data() + 16, 0xABCDEF01);
    auto cell = [&](int lists, uint32_t flags) {
        std::vector<Subrecord> subs{zs("EDID", "Lab")};
        if (lists == 1) {
            subs.push_back(raw("XPRI", xpri));
            subs.push_back(raw("XCRI", xcri));
        } else if (lists == 2) {
            subs.push_back(raw("XPRI", {}));
            subs.push_back(raw("XCRI", std::vector<uint8_t>(8, 0)));
        }
        return record("CELL", 0x01000803, subs, flags);
    };
    writePlugin(data / "Base.esm", {"Fallout4.esm"},
                {cell(baseLists, 0), record("REFR", 0x01000804, {zs("EDID", "Desk"), u32("NAME", 0x800)})}, ESM);
    writePlugin(data / "ModP.esp", {"Fallout4.esm", "Base.esm"},
                {cell(earlierLists, earlierFlags), record("KYWD", 0x02000800, {zs("EDID", "EarlierOwn")})});
    writePlugin(data / "ModL.esp", {"Fallout4.esm", "Base.esm"},
                {cell(laterLists, laterFlags), record("KYWD", 0x02000800, {zs("EDID", "LaterOwn")})});
    writeFile(root / "plugins.txt", "*Base.esm\n*ModA.esp\n*ModB.esp\n*ModC.esp\n*ModP.esp\n*ModL.esp\n");
    auto cfg = configFor(root);
    cfg.analysis.excludedPlugins = {"Base.esm"};
    if (excludeEarlier)
        cfg.analysis.excludedPlugins.push_back("ModP.esp");
    Pipeline p(cfg);
    p.scan();
    p.analyse();
    InheritResult r;
    CHECK(p.compile());
    CHECK_EQ(p.validation()->errors, uint64_t(0));
    const auto& s = p.session();
    const auto* out = p.compiledOutput();
    r.earlierCompiled = out->isCompiled(s.findPlugin("ModP.esp")->index);
    r.laterCompiled = out->isCompiled(s.findPlugin("ModL.esp")->index);
    for (const auto& i : out->issues) {
        r.reported |= i.category == "Cell Inheritance";
        r.inherited |= i.category == "Cell Inheritance" && i.severity == Severity::Info;
    }
    if (s.autoRetained.count("modp.esp"))
        r.retained = s.autoRetained.at("modp.esp");
    // The cell as written (when it is).
    for (const auto& e : out->records)
        if (e.sig == Signature("CELL"))
            for (const auto& f : e.fields.fields)
                for (const auto& sub : f.subs) {
                    if (sub.sig == Signature("XPRI") && !sub.refs.empty())
                        r.writtenXpri = true;
                    if (sub.sig == Signature("XCRI") && sub.bytes.size() >= 8 && sub.bytes[0] != 0)
                        r.writtenXcri = true;
                }
    return r;
}
} // namespace

TEST(cell_override_omitting_previs_lists_is_written_with_the_inherited_ones)
{
    // ModL omits the lists that ModP (compiled, leaving the load order) supplies today.
    const auto r = compileInheritance("inheritomit", 0, 1, 0, 0, 0);
    CHECK(r.earlierCompiled);
    CHECK(r.laterCompiled);
    CHECK(r.inherited);
    CHECK(r.writtenXpri);
    CHECK(r.writtenXcri);
}

TEST(cell_override_with_empty_previs_lists_keeps_the_inherited_ones)
{
    // Present but empty lists do not become current: ModP's stay current today.
    const auto r = compileInheritance("inheritempty", 0, 1, 0, 2, 0);
    CHECK(r.earlierCompiled);
    CHECK(r.laterCompiled);
    CHECK(r.inherited);
    CHECK(r.writtenXpri);
    CHECK(r.writtenXcri);
}

TEST(cell_override_with_its_own_lists_needs_nothing_inherited)
{
    const auto r = compileInheritance("inheritown", 0, 1, 0, 1, 0);
    CHECK(r.earlierCompiled);
    CHECK(r.laterCompiled);
    CHECK(!r.reported);
    CHECK(r.writtenXpri);
}

TEST(partial_cell_over_a_compiled_full_version_keeps_its_chain_out)
{
    // ModL is partial; the full version under it is ModP's, which compiling would remove.
    const auto r = compileInheritance("inheritpartial", 0, 0, 0, 1, 0x4000);
    CHECK(!r.earlierCompiled);
    CHECK(!r.laterCompiled);
    CHECK(r.retained.find("partial cell") != std::string::npos);
}

TEST(partial_cell_over_a_compiled_partial_version_keeps_its_chain_out)
{
    const auto r = compileInheritance("inheritpartial2", 1, 1, 0x4000, 0, 0x4000);
    CHECK(!r.earlierCompiled);
    CHECK(!r.laterCompiled);
    CHECK(r.retained.find("partial cell") != std::string::npos);
}

TEST(partial_cell_over_versions_that_stay_compiles)
{
    // ModP stays (excluded); the partial ModL loads over it as today.
    const auto r = compileInheritance("inheritpartialstays", 1, 0, 0, 0, 0x4000, true);
    CHECK(!r.earlierCompiled);
    CHECK(r.laterCompiled);
    CHECK(!r.reported);
}

TEST(partial_earlier_version_changes_no_lists)
{
    // ModP is partial with lists: they never became current. Base's (it stays) are, and still are.
    const auto r = compileInheritance("inheritpartialearlier", 1, 1, 0x4000, 0, 0);
    CHECK(r.earlierCompiled);
    CHECK(r.laterCompiled);
    CHECK(!r.inherited); // Base.esm supplies them and stays
}

TEST(cell_inheritance_from_plugins_that_stay_compiles)
{
    // Only Base.esm (excluded, so it stays) has the lists the written version omits.
    const auto r = compileInheritance("inheritstays", 1, 0, 0, 0, 0);
    CHECK(r.earlierCompiled);
    CHECK(r.laterCompiled);
    CHECK(!r.reported);
}

namespace {
struct CellConfigResult {
    bool lightingFromP = false;  // XCLL is ModP's
    bool locationFromP = false;  // XLCN names Base's location
    bool publicArea = false;     // DATA flag Public Area (bit 5)
    bool offLimits = false;      // record flag Off Limits (bit 17)
    size_t regions = 0;          // XCLR entries
    bool winnerPrevis = false;   // ModL's XPRI kept
    bool reported = false;       // a "Cell Configuration" line
    bool fieldOrder = true;      // added fields in their place: XCLR and XLCN before XPRI, as in the sources
};

// Base.esm (stays) defines the cell, two regions and a location. ModP.esp changes its lighting, location,
// Public Area, Off Limits and adds a region; ModL.esp, the winner, repeats Base's values and has previs
// data and no region list. Both compile.
CellConfigResult compileCellConfig(const char* name, bool merge)
{
    auto root = buildInstall(name);
    auto data = root / "Game" / "Data";
    std::vector<uint8_t> xcllBase(92, 0), xcllP(92, 0);
    xcllP[0] = 0x11; // another ambient colour
    std::vector<uint8_t> xpri(4);
    storeLE<uint32_t>(xpri.data(), 0x01000804);
    auto cell = [&](const std::vector<uint8_t>& xcll, uint16_t dataFlags, bool location, std::vector<uint32_t> regions,
                    bool previs, uint32_t flags) {
        std::vector<Subrecord> subs{zs("EDID", "Lab")};
        std::vector<uint8_t> d(2);
        storeLE<uint16_t>(d.data(), dataFlags);
        subs.push_back(raw("DATA", d));
        subs.push_back(raw("XCLL", xcll));
        if (!regions.empty())
            subs.push_back(formIds("XCLR", regions));
        if (location)
            subs.push_back(u32("XLCN", 0x01000806));
        if (previs)
            subs.push_back(raw("XPRI", xpri));
        return record("CELL", 0x01000803, subs, flags);
    };
    writePlugin(data / "Base.esm", {"Fallout4.esm"},
                {cell(xcllBase, 0x0001, false, {0x01000807}, false, 0),
                 record("REFR", 0x01000804, {zs("EDID", "Desk"), u32("NAME", 0x800)}),
                 record("LCTN", 0x01000806, {zs("EDID", "LabLocation")}),
                 record("REGN", 0x01000807, {zs("EDID", "RegionA")}),
                 record("REGN", 0x01000808, {zs("EDID", "RegionB")})},
                ESM);
    writePlugin(data / "ModP.esp", {"Fallout4.esm", "Base.esm"},
                {cell(xcllP, 0x0021, true, {0x01000807, 0x01000808}, false, 1u << 17),
                 record("KYWD", 0x02000800, {zs("EDID", "EarlierOwn")})});
    writePlugin(data / "ModL.esp", {"Fallout4.esm", "Base.esm"},
                {cell(xcllBase, 0x0001, false, {}, true, 0),
                 record("KYWD", 0x02000800, {zs("EDID", "LaterOwn")})});
    writeFile(root / "plugins.txt", "*Base.esm\n*ModA.esp\n*ModB.esp\n*ModC.esp\n*ModP.esp\n*ModL.esp\n");
    auto cfg = configFor(root);
    cfg.analysis.excludedPlugins = {"Base.esm"};
    cfg.compile.mergeCellConfig = merge;
    Pipeline p(cfg);
    p.scan();
    p.analyse();
    CellConfigResult r;
    CHECK(p.compile());
    CHECK_EQ(p.validation()->errors, uint64_t(0));
    const auto& s = p.session();
    const auto* out = p.compiledOutput();
    CHECK(out->isCompiled(s.findPlugin("ModP.esp")->index));
    CHECK(out->isCompiled(s.findPlugin("ModL.esp")->index));
    const PluginIndex base = s.findPlugin("Base.esm")->index;
    for (const auto& i : out->issues)
        r.reported |= i.category == "Cell Configuration";
    for (const auto& e : out->records) {
        if (e.sig != Signature("CELL"))
            continue;
        r.offLimits = (e.fields.flags() & (1u << 17)) != 0;
        bool previsSeen = false;
        for (const auto& f : e.fields.fields) {
            for (const auto& sub : f.subs) {
                if (sub.sig == Signature("XPRI"))
                    previsSeen = true;
                if (previsSeen && (sub.sig == Signature("XCLR") || sub.sig == Signature("XLCN")))
                    r.fieldOrder = false;
            }
            if (previsSeen && f.sig == Signature("XCLR"))
                r.fieldOrder = false;
            for (const auto& sub : f.subs) {
                if (sub.sig == Signature("XCLL") && !sub.bytes.empty())
                    r.lightingFromP = sub.bytes[0] == 0x11;
                if (sub.sig == Signature("XLCN"))
                    r.locationFromP = !sub.refs.empty() && sub.refs[0].second == FormKey{base, 0x806};
                if (sub.sig == Signature("DATA") && sub.bytes.size() >= 2)
                    r.publicArea = (loadLE<uint16_t>(sub.bytes.data()) & 0x20) != 0;
                if (sub.sig == Signature("XPRI") && !sub.refs.empty())
                    r.winnerPrevis = true;
            }
            if (f.sig == Signature("XCLR"))
                r.regions = f.isList() ? f.items.size() : 0;
        }
    }
    auto result = p.exportOutputs();
    CHECK_EQ(p.validation()->errors, uint64_t(0)); // the written-content check agrees with the plan
    (void)result;
    return r;
}
} // namespace

// Cell configuration merge (optional): the winner's previs data stays, each configuration field takes
// its last real change (a version repeating the defining plugin's value is not one), regions are the
// union, flags bit by bit. Off: the winner's version as it is.
TEST(cell_configuration_merge_takes_the_last_real_change)
{
    const auto on = compileCellConfig("cellconfigon", true);
    CHECK(on.lightingFromP);
    CHECK(on.locationFromP);
    CHECK(on.publicArea);
    CHECK(on.offLimits);
    CHECK_EQ(on.regions, size_t(2));
    CHECK(on.winnerPrevis);
    CHECK(on.reported);
    CHECK(on.fieldOrder);

    const auto off = compileCellConfig("cellconfigoff", false);
    CHECK(!off.lightingFromP);
    CHECK(!off.locationFromP);
    CHECK(!off.publicArea);
    CHECK(!off.offLimits);
    CHECK_EQ(off.regions, size_t(0));
    CHECK(off.winnerPrevis);
    CHECK(!off.reported);
}

// The guard: when a previs file holds a FormID the output cannot express (here a record of MastQ, a
// master of ModW that nothing written refers to), the cell would lose that object in game. ModW stays
// in the load order, so the cell keeps today's record and file.
TEST(untranslatable_previs_file_keeps_its_plugin_out)
{
    auto root = buildInstall("previsguard");
    auto data = root / "Game" / "Data";
    writePlugin(data / "MastX.esp", {"Fallout4.esm"}, {record("KYWD", 0x01000800, {zs("EDID", "XRef")})});
    writePlugin(data / "MastQ.esp", {"Fallout4.esm"}, {record("KYWD", 0x01000800, {zs("EDID", "QRef")})});
    std::vector<uint8_t> xpri(4);
    storeLE<uint32_t>(xpri.data(), 0x01000800);
    writePlugin(data / "ModW.esp", {"Fallout4.esm", "MastX.esp", "MastQ.esp"},
                {record("CELL", 0x00000805, {zs("EDID", "VanillaCell"), raw("XPRI", xpri)}),
                 record("KYWD", 0x03000800, {zs("EDID", "OwnRecord")})});
    std::filesystem::create_directories(data / "Vis" / "Fallout4.esm");
    writeFile(data / "Vis" / "Fallout4.esm" / "00000805.uvd", previsBytes({0x01000800, 0x02000800}));
    writeFile(root / "plugins.txt", "*ModA.esp\n*ModB.esp\n*ModC.esp\n*MastX.esp\n*MastQ.esp\n*ModW.esp\n");
    auto cfg = configFor(root);
    cfg.analysis.excludedPlugins = {"MastX.esp", "MastQ.esp"};
    Pipeline p(cfg);
    p.scan();
    p.analyse();
    CHECK(p.compile());
    CHECK_EQ(p.validation()->errors, uint64_t(0));
    const auto& s = p.session();
    CHECK(!p.compiledOutput()->isCompiled(s.findPlugin("ModW.esp")->index));
    CHECK(s.autoRetained.count("modw.esp") == 1 &&
          s.autoRetained.at("modw.esp").find("cannot be expressed") != std::string::npos);
    CHECK(p.compiledOutput()->previsFiles.empty());
}


// World stage W4: a plugin's new interior cell and new worldspace (persistent cell, exterior cell,
// landscape, references) compile with new FormIDs, in their groups; a link between references in
// different cells is rewritten; an output with new cells is never ESL-flagged.
TEST(new_cells_and_worldspaces_compile)
{
    auto root = buildInstall("newcells");
    auto data = root / "Game" / "Data";
    const uint32_t P = RecordFlags::Persistent;
    std::vector<uint8_t> link(8, 0);
    storeLE<uint32_t>(link.data() + 4, 0x01000801); // the vault door
    writePlugin(data / "ModW.esp", {"Fallout4.esm"},
                {record("CELL", 0x01000800, {zs("EDID", "NewVault")}),
                 record("REFR", 0x01000801, {zs("EDID", "VaultDoor"), u32("NAME", 0x800)}, P),
                 record("REFR", 0x01000802, {zs("EDID", "VaultClutter"), u32("NAME", 0x800)}),
                 // OFST: positions of the worldspace's cells in ModW.esp's own file.
                 record("WRLD", 0x01000810, {zs("EDID", "NewWorld"), raw("OFST", {0x97, 0x0D, 0x02, 0x06, 0xC6, 0x0C, 0x02, 0x06})}),
                 record("CELL", 0x01000811, {zs("EDID", "NewWorldPersistent")}, P),
                 record("ACHR", 0x01000812, {zs("EDID", "NewGuard"), u32("NAME", 0x800)}, P),
                 record("CELL", 0x01000813, {zs("EDID", "NewOutside"), raw("XCLC", gridBytes(-2, 5))}),
                 record("LAND", 0x01000814, {raw("DATA", {7, 0, 0, 0})}),
                 record("REFR", 0x01000815, {zs("EDID", "OutsideSign"), u32("NAME", 0x800), raw("XLKR", link)})});
    writeFile(root / "plugins.txt", "*ModA.esp\n*ModB.esp\n*ModC.esp\n*ModW.esp\n");
    auto cfg = configFor(root);
    cfg.compile.lightOutputsWhenPossible = true;
    Pipeline p(cfg);
    p.scan();
    p.analyse();
    CHECK_EQ(p.session().findPlugin("ModW.esp")->eligibility, Eligibility::Eligible);
    CHECK(p.compile());
    CHECK_EQ(p.validation()->errors, uint64_t(0));
    auto result = p.exportOutputs();
    CHECK_EQ(p.validation()->errors, uint64_t(0));

    OutputSet out(result.pluginFiles);
    auto find = [&](const char* edid) -> const OutputSet::Rec* {
        for (const auto& r : out.records)
            if (r.record.editorId() == edid)
                return &r;
        return nullptr;
    };
    const char* names[] = {"NewVault", "VaultDoor", "VaultClutter", "NewWorld", "NewWorldPersistent",
                           "NewGuard", "NewOutside", "OutsideSign"};
    for (const char* n : names) {
        const auto* r = find(n);
        CHECK(r != nullptr);
        if (r)
            CHECK_EQ(out.identity(*r).first, r->plugin); // new FormIDs, defined by the output
    }
    const auto* vault = find("NewVault");
    const auto* door = find("VaultDoor");
    const auto* world = find("NewWorld");
    const auto* persistent = find("NewWorldPersistent");
    const auto* guard = find("NewGuard");
    const auto* outside = find("NewOutside");
    const auto* sign = find("OutsideSign");
    if (!(vault && door && world && persistent && guard && outside && sign))
        return;
    using K = Placement::Kind;
    CHECK(vault->placement.kind == K::InteriorCell);
    CHECK(door->placement.kind == K::CellChild && door->placement.persistent);
    CHECK(out.resolve(*door, door->placement.parent) == out.identity(*vault));
    CHECK(outside->placement.kind == K::WorldCell && out.resolve(*outside, outside->placement.parent) == out.identity(*world));
    CHECK(persistent->placement.kind == K::WorldCell);
    CHECK(out.resolve(*guard, guard->placement.parent) == out.identity(*persistent));
    CHECK(out.resolve(*sign, sign->placement.parent) == out.identity(*outside));
    const auto* xlkr = sign->record.find(Signature("XLKR"));
    CHECK(out.resolve(*sign, loadLE<uint32_t>(xlkr->data.data() + 4)) == out.identity(*door));
    bool land = false;
    for (const auto& r : out.records)
        if (r.record.signature() == Signature("LAND")) {
            land = true;
            CHECK(out.resolve(r, r.placement.parent) == out.identity(*outside));
        }
    CHECK(land);
    // The cell offset table pointed into ModW.esp: in the output it is zeros (no offsets), its length kept.
    const auto* ofst = world->record.find(Signature("OFST"));
    CHECK(ofst != nullptr);
    if (ofst)
        CHECK(ofst->data == std::vector<uint8_t>(8, 0));
    // Never light with new cells, although few enough records for ESL.
    for (const auto& f : result.pluginFiles)
        if (pathToUtf8(f.filename()) == vault->plugin)
            CHECK(!PluginFile::load(f).header().isLightFlagged());
    for (const auto& f : result.pluginFiles)
        CHECK(checkLayout(PluginFile::load(f), true).problems.empty());
}

// More than 20 output plugins (up to CompileOptions::kMaxOutputs): names, the patch after the last
// output, and the load order slot check.
TEST(output_count_above_twenty)
{
    auto root = buildInstall("manyoutputs");
    auto cfg = configFor(root);
    cfg.databasePath.clear();
    cfg.compile.outputCount = 40;
    cfg.compile.buildPatch = true;
    Pipeline p(cfg);
    p.scan();
    p.analyse();
    CHECK(p.compile());
    const auto& outs = p.compiledOutput()->outputs;
    CHECK(outs.size() >= size_t(40));
    CHECK_EQ(outs[39].name, cfg.compile.outputPrefix + "40.esp");
    bool slots = false;
    for (const auto& is : p.validation()->issues)
        slots |= is.category == "Load Order";
    CHECK(!slots); // a few plugins: far from 254
    CHECK_EQ(CompilationEngine::outputFileName(cfg.compile, CompileOptions::kMaxOutputs - 1),
             cfg.compile.outputPrefix + std::to_string(CompileOptions::kMaxOutputs) + ".esp");
}

// Automatic output count: the fewest outputs whose master lists fit (one, for a small load order).
TEST(automatic_output_count)
{
    auto root = buildInstall("autooutputs");
    auto cfg = configFor(root);
    cfg.databasePath.clear();
    cfg.compile.autoOutputs = true;
    cfg.compile.outputCount = 30;
    Pipeline p(cfg);
    p.scan();
    p.analyse();
    CHECK(p.compile());
    const auto* c = p.compiledOutput();
    CHECK_EQ(c->options.outputCount, 1);
    size_t written = 0;
    for (const auto& op : c->outputs)
        written += !op.patch && !op.records.empty();
    CHECK_EQ(written, size_t(1));
    CHECK_EQ(p.validation()->errors, uint64_t(0));
}

// Automatic output count with a starting point: a rebuild starts from the previous build's count and the rounds
// from the last round's, so two tries settle it; a starting count too high or too low still ends at the fewest
// outputs that fit, the count a search from scratch finds.
TEST(automatic_output_count_starts_from_the_previous_count)
{
    auto root = buildInstall("autooutputs_hint");
    auto data = root / "Game" / "Data";
    std::string order = "# test\n*ModA.esp\n*ModB.esp\n*ModC.esp\n";
    auto cfg = configFor(root);
    // Six libraries that stay, each used by one plugin that compiles: each output may name only so many of them.
    for (int k = 0; k < 6; ++k) {
        const std::string lib = "Lib" + std::to_string(k) + ".esp", use = "Use" + std::to_string(k) + ".esp";
        writePlugin(data / lib, {"Fallout4.esm"}, {record("KYWD", 0x01000800, {zs("EDID", "LibKeyword" + std::to_string(k))})});
        // About 2.4 MB of records: outputs take 2 MB at least before the next one starts.
        std::vector<Record> records{
            record("FLST", 0x02000800, {zs("EDID", "UseList" + std::to_string(k)), u32("LNAM", 0x01000800)})};
        for (uint32_t i = 1; i <= 40; ++i)
            records.push_back(record("KYWD", 0x02000800 + i,
                                     {zs("EDID", "UseKeyword" + std::to_string(k) + "_" + std::to_string(i)),
                                      zs("FULL", std::string(60000, 'k'))}));
        writePlugin(data / use, {"Fallout4.esm", lib}, records);
        order += "*" + lib + "\n*" + use + "\n";
        cfg.analysis.excludedPlugins.push_back(lib);
    }
    writeFile(root / "plugins.txt", order);
    cfg.compile.autoOutputs = true;
    cfg.compile.outputMasterLimit = 3; // Fallout4.esm and two libraries
    int fresh = 0;
    {
        Pipeline p(cfg);
        p.scan();
        p.analyse();
        CHECK(p.compile());
        const auto* c = p.compiledOutput();
        fresh = c->options.outputCount;
        CHECK(fresh >= 3); // six libraries, two to an output
        CHECK_EQ(p.validation()->errors, uint64_t(0));

        // Started from a count too high, too low and right: the same fewest outputs.
        for (int hint : {fresh + 7, 1, fresh}) {
            CompileReuse reuse;
            reuse.outputCountHint = hint;
            auto again = CompilationEngine::compile(p.session(), c->options, nullProgress(), &reuse);
            CHECK_EQ(again.options.outputCount, fresh);
            if (hint == fresh)
                CHECK_EQ(again.outputCountTries, 2);
            CHECK_EQ(reuse.outputCountHint, fresh);
        }
        p.exportOutputs();
        installOutputs(p, root);
    }
    // The rebuild starts from the previous build's count (its FormID map): two tries.
    Pipeline q(cfg);
    q.scan();
    q.analyse();
    CHECK(q.compile());
    CHECK_EQ(q.compiledOutput()->options.outputCount, fresh);
    CHECK_EQ(q.compiledOutput()->outputCountTries, 2);
}

// Dialogue stage (D2): topics, responses, scenes and branches compile in their quest and topic
// groups. A response override is written in a copy of its topic and quest when no compiled plugin
// changes them (here the plugin's own copies are identical, so they are only containers). A plugin
// whose voice files are found by its name compiles too (D3): the files are copied into the output's
// voice folder under the responses' new FormIDs.
TEST(dialogue_compiles_in_its_quest_and_topic)
{
    auto root = buildInstall("dialogue");
    auto data = root / "Game" / "Data";
    writePlugin(data / "QBase.esm", {"Fallout4.esm"},
                {record("QUST", 0x01000800, {zs("EDID", "BaseQuest")}),
                 record("DIAL", 0x01000801, {zs("EDID", "BaseTopic")}),
                 record("INFO", 0x01000802, {zs("NAM1", "Hello.")})},
                ESM);
    writePlugin(data / "ModQ.esp", {"Fallout4.esm", "QBase.esm"},
                {record("QUST", 0x01000800, {zs("EDID", "BaseQuest")}),
                 record("DIAL", 0x01000801, {zs("EDID", "BaseTopic")}),
                 record("INFO", 0x01000802, {zs("NAM1", "Hello there.")}),
                 record("QUST", 0x02000810, {zs("EDID", "NewQuest")}),
                 record("DIAL", 0x02000811, {zs("EDID", "NewTopic")}),
                 record("INFO", 0x02000812, {zs("NAM1", "New line.")}),
                 record("SCEN", 0x02000813, {zs("EDID", "NewScene")})});
    writePlugin(data / "ModV.esp", {"Fallout4.esm"},
                {record("QUST", 0x01000800, {zs("EDID", "VoicedQuest")}),
                 record("DIAL", 0x01000801, {zs("EDID", "VoicedTopic")}),
                 record("INFO", 0x01000802, {zs("NAM1", "Spoken.")})});
    writeFile(data / "Sound" / "Voice" / "ModV.esp" / "MaleEvenToned" / "00000802_1.fuz", "fuz");
    writeFile(root / "plugins.txt", "*QBase.esm\n*ModA.esp\n*ModB.esp\n*ModC.esp\n*ModQ.esp\n*ModV.esp\n");
    auto cfg = configFor(root);
    cfg.analysis.excludedPlugins = {"QBase.esm"};
    Pipeline p(cfg);
    p.scan();
    p.analyse();
    CHECK_EQ(p.session().findPlugin("ModQ.esp")->eligibility, Eligibility::Eligible);
    const auto* voiced = p.session().findPlugin("ModV.esp");
    CHECK_EQ(voiced->eligibility, Eligibility::Eligible);
    CHECK(p.compile());
    CHECK_EQ(p.validation()->errors, uint64_t(0));
    auto result = p.exportOutputs();
    CHECK_EQ(p.validation()->errors, uint64_t(0));
    OutputSet out(result.pluginFiles);
    auto bySig = [&](const char* sig, const std::string& text) -> const OutputSet::Rec* {
        for (const auto& r : out.records)
            if (r.record.signature() == Signature::fromString(sig) &&
                (r.record.editorId() == text || (r.record.find(Signature("NAM1")) && ::text(r.record.find(Signature("NAM1"))) == text)))
                return &r;
        return nullptr;
    };
    using K = Placement::Kind;
    const auto* changed = bySig("INFO", "Hello there.");
    const auto* topic = bySig("DIAL", "BaseTopic");
    const auto* quest = bySig("QUST", "BaseQuest");
    CHECK(changed && topic && quest);
    if (changed && topic && quest) {
        CHECK(out.identity(*changed) == std::make_pair(std::string("QBase.esm"), 0x802u)); // an override
        CHECK(changed->placement.kind == K::TopicChild);
        CHECK(out.resolve(*changed, changed->placement.parent) == out.identity(*topic));
        CHECK(topic->placement.kind == K::QuestChild);
        CHECK(out.resolve(*topic, topic->placement.parent) == std::make_pair(std::string("QBase.esm"), 0x800u));
        CHECK(changed->plugin == topic->plugin && topic->plugin == quest->plugin); // one output
    }
    const auto* newQuest = bySig("QUST", "NewQuest");
    const auto* newTopic = bySig("DIAL", "NewTopic");
    const auto* newLine = bySig("INFO", "New line.");
    const auto* scene = bySig("SCEN", "NewScene");
    CHECK(newQuest && newTopic && newLine && scene);
    if (newQuest && newTopic && newLine && scene) {
        CHECK_EQ(out.identity(*newLine).first, newLine->plugin); // new FormIDs in the output
        CHECK(out.resolve(*newLine, newLine->placement.parent) == out.identity(*newTopic));
        CHECK(out.resolve(*newTopic, newTopic->placement.parent) == out.identity(*newQuest));
        CHECK(scene->placement.kind == K::QuestChild && out.resolve(*scene, scene->placement.parent) == out.identity(*newQuest));
    }
    const auto* spoken = bySig("INFO", "Spoken.");
    CHECK(spoken != nullptr);
    if (spoken) {
        const auto [plugin, id] = out.identity(*spoken);
        CHECK_EQ(plugin, spoken->plugin);
        char name[32];
        std::snprintf(name, sizeof(name), "%08x_1.fuz", id);
        const auto voice = result.directory / "sound" / "voice" / toLower(plugin) / "maleeventoned" / name;
        CHECK(std::filesystem::exists(voice));
        std::ifstream vin(voice, std::ios::binary);
        CHECK_EQ(std::string((std::istreambuf_iterator<char>(vin)), std::istreambuf_iterator<char>()), std::string("fuz"));
        CHECK_EQ(result.voiceFiles, size_t(1));
        CHECK(std::filesystem::exists(result.directory / "Multiplexer_Voices.tsv"));
        // The game plays the copy: when the mod updates its recording, Pre-Check says a build is needed.
        CHECK(Pipeline(cfg).checkForChanges().status == BuildStatus::UpToDate);
        writeFile(data / "Sound" / "Voice" / "ModV.esp" / "MaleEvenToned" / "00000802_1.fuz", "recorded again");
        auto updated = Pipeline(cfg).checkForChanges();
        CHECK(updated.status == BuildStatus::RequiresRebuild);
        CHECK(!updated.reasons.empty() && updated.reasons.back().find("the build holds 1 file copied from the version "
                                                                      "before") != std::string::npos);
        Pipeline q(cfg);
        q.scan();
        CHECK(q.changes().status == BuildStatus::RequiresRebuild); // the full comparison too
        q.analyse();
        CHECK(q.compile());
        q.exportOutputs();
        CHECK(Pipeline(cfg).checkForChanges().status == BuildStatus::UpToDate);
    }
    for (const auto& f : result.pluginFiles)
        CHECK(checkLayout(PluginFile::load(f), true).problems.empty());
}

// A response may name its voice file itself (IOVR): the game then looks for that name only, never for the FormID
// (read in the decompiled game, 1.10.163). The export copies those files under the responses' new FormIDs and the
// outputs leave the name out. An override of a plugin that stays keeps its name: its folder does not change.
TEST(voice_files_named_by_the_response_follow_it)
{
    auto root = buildInstall("voicenames");
    auto data = root / "Game" / "Data";
    writePlugin(data / "QBase.esm", {"Fallout4.esm"},
                {record("QUST", 0x01000800, {zs("EDID", "BaseQuest")}), record("DIAL", 0x01000801, {zs("EDID", "BaseTopic")}),
                 record("INFO", 0x01000802, {zs("NAM1", "Base.")})},
                ESM);
    writePlugin(data / "ModV.esp", {"Fallout4.esm", "QBase.esm"},
                {record("QUST", 0x01000800, {zs("EDID", "BaseQuest")}), record("DIAL", 0x01000801, {zs("EDID", "BaseTopic")}),
                 record("INFO", 0x01000802, {zs("IOVR", "0000ABCD"), zs("NAM1", "Base, changed.")}),
                 record("QUST", 0x02000800, {zs("EDID", "VoicedQuest")}), record("DIAL", 0x02000801, {zs("EDID", "VoicedTopic")}),
                 // Its name is another response's FormID, as renumbering a plugin leaves it.
                 record("INFO", 0x02000802, {zs("IOVR", "00000803"), zs("NAM1", "One.")}),
                 record("INFO", 0x02000803, {zs("NAM1", "Two.")}),
                 record("INFO", 0x02000804, {zs("IOVR", "My_Line"), zs("NAM1", "Three.")}),
                 record("INFO", 0x02000805, {zs("IOVR", "my_line"), zs("NAM1", "Four.")}),
                 record("INFO", 0x02000806, {zs("IOVR", "00FFFFFF"), zs("NAM1", "No file.")})});
    const auto voices = data / "Sound" / "Voice" / "ModV.esp" / "MaleEvenToned";
    writeFile(voices / "00000802_1.fuz", "never played"); // the game looks for 00000803_1 for this response
    writeFile(voices / "00000803_1.fuz", "first");
    writeFile(voices / "00000803_2.fuz", "second");
    writeFile(voices / "My_Line_1.fuz", "shared");
    writeFile(data / "Sound" / "Voice" / "QBase.esm" / "MaleEvenToned" / "0000ABCD_1.fuz", "base");
    writeFile(root / "plugins.txt", "*QBase.esm\n*ModA.esp\n*ModB.esp\n*ModC.esp\n*ModV.esp\n");
    auto cfg = configFor(root);
    cfg.analysis.excludedPlugins = {"QBase.esm"};
    Pipeline p(cfg);
    p.scan();
    p.analyse();
    CHECK_EQ(p.session().findPlugin("ModV.esp")->eligibility, Eligibility::Eligible);
    CHECK(p.compile());
    CHECK_EQ(p.validation()->errors, uint64_t(0));
    size_t told = 0;
    for (const auto& i : p.compiledOutput()->issues)
        told += i.category == "Voice File Names" && i.message.find("ModV.esp: 4 dialogue lines") == 0;
    CHECK_EQ(told, size_t(1));
    const auto result = p.exportOutputs();
    CHECK_EQ(p.validation()->errors, uint64_t(0)); // the written files hold what was planned
    OutputSet out(result.pluginFiles);
    auto line = [&](const std::string& said) -> const OutputSet::Rec* {
        for (const auto& r : out.records)
            if (const auto* t = r.record.find(Signature("NAM1")); t && text(t) == said && r.record.signature() == Signature("INFO"))
                return &r;
        return nullptr;
    };
    auto plays = [&](const std::string& said, int response) -> std::string { // what the game finds for it
        const auto* r = line(said);
        if (!r)
            return "no record";
        const auto [plugin, id] = out.identity(*r);
        char name[32];
        std::snprintf(name, sizeof(name), "%08x", id);
        const auto* own = r->record.find(Signature("IOVR"));
        const auto file = "sound/voice/" + toLower(plugin) + "/maleeventoned/" + (own ? toLower(text(own)) : std::string(name)) +
                          "_" + std::to_string(response) + ".fuz";
        for (const auto& f : {result.directory / file, data / "Sound" / "Voice" / plugin / "MaleEvenToned" /
                                                           ((own ? text(own) : std::string(name)) + "_" + std::to_string(response) + ".fuz")})
            if (std::ifstream in{f, std::ios::binary})
                return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        return "silent";
    };
    CHECK_EQ(plays("One.", 1), std::string("first"));
    CHECK_EQ(plays("One.", 2), std::string("second"));
    CHECK_EQ(plays("Two.", 1), std::string("first")); // its FormID's file, which the first one names too
    CHECK_EQ(plays("Three.", 1), std::string("shared"));
    CHECK_EQ(plays("Four.", 1), std::string("shared"));
    CHECK_EQ(plays("No file.", 1), std::string("silent"));
    CHECK_EQ(plays("Base, changed.", 1), std::string("base")); // an override of QBase.esm, which stays
    CHECK(line("Base, changed.")->record.find(Signature("IOVR")) != nullptr);
    CHECK_EQ(result.voiceFiles, size_t(6));
    // The copies are followed like any other: an updated recording asks for an Update Build.
    CHECK(Pipeline(cfg).checkForChanges().status == BuildStatus::UpToDate);
    writeFile(voices / "My_Line_1.fuz", "recorded again");
    CHECK(Pipeline(cfg).checkForChanges().status == BuildStatus::RequiresRebuild);
}

// A topic's TIFC counts the responses written under it in each plugin. The sources count all three
// of their responses; the output writes only the two new ones (the base responses are unchanged), so
// the copied TIFC is wrong for the output; the plan sets it, so
// the written-content check after export (which compares the files with the plan) finds no difference.
TEST(compiled_topic_counts_the_responses_written_under_it)
{
    auto root = buildInstall("topiccount");
    auto data = root / "Game" / "Data";
    writePlugin(data / "QBase.esm", {"Fallout4.esm"},
                {record("QUST", 0x01000800, {zs("EDID", "BaseQuest")}),
                 record("DIAL", 0x01000801, {zs("EDID", "BaseTopic"), u32("TIFC", 2)}),
                 record("INFO", 0x01000802, {zs("NAM1", "Hello.")}),
                 record("INFO", 0x01000803, {zs("NAM1", "Bye.")})},
                ESM);
    writePlugin(data / "ModA.esp", {"Fallout4.esm", "QBase.esm"},
                {record("QUST", 0x01000800, {zs("EDID", "BaseQuest")}),
                 record("DIAL", 0x01000801, {zs("EDID", "BaseTopic"), u32("TIFC", 3)}),
                 record("INFO", 0x01000802, {zs("NAM1", "Hello.")}),
                 record("INFO", 0x01000803, {zs("NAM1", "Bye.")}),
                 record("INFO", 0x02000810, {zs("NAM1", "Line A.")})});
    writePlugin(data / "ModB.esp", {"Fallout4.esm", "QBase.esm"},
                {record("QUST", 0x01000800, {zs("EDID", "BaseQuest")}),
                 record("DIAL", 0x01000801, {zs("EDID", "BaseTopic"), u32("TIFC", 3)}),
                 record("INFO", 0x01000802, {zs("NAM1", "Hello.")}),
                 record("INFO", 0x01000803, {zs("NAM1", "Bye.")}),
                 record("INFO", 0x02000810, {zs("NAM1", "Line B.")})});
    writeFile(root / "plugins.txt", "*QBase.esm\n*ModA.esp\n*ModB.esp\n");
    auto cfg = configFor(root);
    cfg.analysis.excludedPlugins = {"QBase.esm"};
    Pipeline p(cfg);
    p.scan();
    p.analyse();
    CHECK(p.compile());
    CHECK_EQ(p.validation()->errors, uint64_t(0));
    auto result = p.exportOutputs();
    CHECK_EQ(p.validation()->errors, uint64_t(0));
    OutputSet out(result.pluginFiles);
    std::map<std::string, std::vector<const OutputSet::Rec*>> topics; // plugin -> DIALs
    for (const auto& r : out.records)
        if (r.record.signature() == Signature("DIAL"))
            topics[r.plugin].push_back(&r);
    size_t lines = 0;
    for (const auto& r : out.records)
        if (r.record.signature() == Signature("INFO"))
            ++lines;
    CHECK(lines >= 2);
    for (const auto& [plugin, dials] : topics)
        for (const auto* d : dials) {
            uint32_t written = 0;
            for (const auto& r : out.records)
                if (r.plugin == plugin && r.placement.kind == Placement::Kind::TopicChild &&
                    out.resolve(r, r.placement.parent) == out.identity(*d))
                    ++written;
            const auto* tifc = d->record.find(Signature("TIFC"));
            CHECK(tifc != nullptr);
            if (tifc)
                CHECK_EQ(loadLE<uint32_t>(tifc->data.data()), written);
        }
}

// An archive written without a name table (Archive2 -nostrings) is read: its files are matched by
// the game's hashes to the paths other archives and loose files give them.
TEST(archives_without_names_are_matched_by_hash)
{
    auto root = buildInstall("nostrings");
    auto data = root / "Game" / "Data";
    writeGeneralBa2(data / "ModB - Main.ba2", {{"textures\\gun.dds", std::vector<uint8_t>(16, 1)}}, false);
    writeGeneralBa2(data / "ModC - Textures.ba2",
                    {{"textures\\gun.dds", std::vector<uint8_t>(16, 2)}, {"textures\\only.dds", std::vector<uint8_t>(8, 3)}},
                    false, false);
    auto cfg = configFor(root);
    cfg.databasePath.clear();
    Pipeline p(cfg);
    p.scan();
    const auto& idx = p.session().assets;
    const auto* gun = idx.find("textures\\gun.dds");
    CHECK(gun != nullptr);
    if (gun) {
        CHECK_EQ(gun->sources.size(), size_t(2));
        CHECK(idx.archives[gun->winner().archive].name == "ModC - Textures.ba2"); // loaded later, wins
    }
    const auto h = ba2Hash("textures\\only.dds");
    char name[40];
    std::snprintf(name, sizeof(name), "%08x\\%08x.dds", h.dirHash, h.nameHash);
    CHECK(idx.find(name) != nullptr); // named by nothing else: the name xEdit shows
}

// Navmesh stage (M2): navmeshes compile with their cells, and the navmesh info map the game combines
// at load carries the entries of every compiled plugin, a later plugin's entry for the same navmesh
// winning, with their deleted navmeshes.
TEST(navmeshes_compile_with_a_combined_info_map)
{
    const auto* defs = trialDefinitions({{"NAVM", "Winner"}, {"NAVI", "Winner"}});
    auto root = buildInstall("navmeshes");
    auto data = root / "Game" / "Data";
    auto geometry = [](uint32_t cell) {
        std::vector<uint8_t> b(80, 0);
        storeLE<uint32_t>(b.data(), 15);
        storeLE<uint32_t>(b.data() + 12, cell);
        return raw("NVNM", b);
    };
    auto info = [](uint32_t navmesh, uint32_t flags, uint32_t cell) {
        std::vector<uint8_t> b(49, 0);
        storeLE<uint32_t>(b.data(), navmesh);
        storeLE<uint32_t>(b.data() + 4, flags);
        storeLE<uint32_t>(b.data() + 45, cell);
        return raw("NVMI", b);
    };
    writePlugin(data / "NavBase.esm", {"Fallout4.esm"},
                {record("NAVI", 0x01000FF1, {u32("NVER", 12), info(0x01000F00, 0, 0x01000F01)}),
                 record("CELL", 0x01000F01, {zs("EDID", "BaseCell")}),
                 record("NAVM", 0x01000F00, {geometry(0x01000F01)})},
                ESM);
    writePlugin(data / "ModP.esp", {"Fallout4.esm", "NavBase.esm"},
                {record("NAVI", 0x01000FF1,
                        {u32("NVER", 12), info(0x01000F00, 0, 0x01000F01), info(0x02000801, 0, 0x02000800),
                         info(0x01000F77, 0, 0x01000F01)}), // a navmesh that exists nowhere: left out
                 record("CELL", 0x02000800, {zs("EDID", "PCell")}),
                 record("NAVM", 0x02000801, {geometry(0x02000800)})});
    writePlugin(data / "ModQ.esp", {"Fallout4.esm", "NavBase.esm"},
                {record("NAVI", 0x01000FF1,
                        {u32("NVER", 12), info(0x01000F00, 1, 0x01000F01), info(0x02000801, 0, 0x02000800),
                         u32("NVSI", 0x01000F00)}),
                 record("CELL", 0x02000800, {zs("EDID", "QCell")}),
                 record("NAVM", 0x02000801, {geometry(0x02000800)})});
    // A navmesh whose geometry has data past its end keeps its plugin out.
    auto broken = geometry(0x02000800);
    broken.data.insert(broken.data.end(), {1, 2, 3, 4, 5, 6});
    writePlugin(data / "ModR.esp", {"Fallout4.esm"},
                {record("CELL", 0x01000800, {zs("EDID", "RCell")}), record("NAVM", 0x01000801, {broken})});
    writeFile(root / "plugins.txt", "*NavBase.esm\n*ModA.esp\n*ModB.esp\n*ModC.esp\n*ModP.esp\n*ModQ.esp\n*ModR.esp\n");
    auto cfg = configFor(root);
    cfg.definitions = defs;
    cfg.analysis.excludedPlugins = {"NavBase.esm"};
    Pipeline p(cfg);
    p.scan();
    p.analyse();
    CHECK_EQ(p.session().findPlugin("ModP.esp")->eligibility, Eligibility::Eligible);
    CHECK_EQ(p.session().findPlugin("ModQ.esp")->eligibility, Eligibility::Eligible);
    const auto* modR = p.session().findPlugin("ModR.esp");
    CHECK_EQ(modR->eligibility, Eligibility::Ineligible);
    CHECK(std::any_of(modR->reasons.begin(), modR->reasons.end(), [](const std::string& r) {
        return r.find("Navmesh data that does not decode") != std::string::npos && r.find("6 trailing bytes") != std::string::npos;
    }));
    CHECK(p.compile());
    CHECK_EQ(p.validation()->errors, uint64_t(0));
    auto result = p.exportOutputs();
    CHECK_EQ(p.validation()->errors, uint64_t(0));
    OutputSet out(result.pluginFiles);

    std::vector<const OutputSet::Rec*> navmeshes, maps;
    for (const auto& r : out.records) {
        if (r.record.signature() == Signature("NAVM"))
            navmeshes.push_back(&r);
        if (r.record.signature() == Signature("NAVI"))
            maps.push_back(&r);
    }
    CHECK_EQ(navmeshes.size(), size_t(2));
    CHECK_EQ(maps.size(), size_t(1));
    if (navmeshes.size() != 2 || maps.size() != 1)
        return;
    for (const auto* n : navmeshes) {
        CHECK(n->placement.kind == Placement::Kind::CellChild);
        const auto parent = out.resolve(*n, n->placement.parent);
        const auto* nvnm = n->record.find(Signature("NVNM"));
        CHECK(out.resolve(*n, loadLE<uint32_t>(nvnm->data.data() + 12)) == parent); // the pathing cell, rewritten
    }
    const auto& map = *maps[0];
    CHECK(out.identity(map) == std::make_pair(std::string("NavBase.esm"), 0xFF1u));
    std::vector<std::pair<std::string, uint32_t>> navmeshOf;
    std::vector<uint32_t> flags;
    for (const auto& sub : map.record.subrecords)
        if (sub.signature == Signature("NVMI")) {
            navmeshOf.push_back(out.resolve(map, loadLE<uint32_t>(sub.data.data())));
            flags.push_back(loadLE<uint32_t>(sub.data.data() + 4));
        }
    CHECK_EQ(navmeshOf.size(), size_t(3));
    if (navmeshOf.size() != 3)
        return;
    CHECK(navmeshOf[0] == std::make_pair(std::string("NavBase.esm"), 0xF00u));
    CHECK_EQ(flags[0], 1u); // ModQ's entry for the same navmesh replaces ModP's
    std::set<std::pair<std::string, uint32_t>> compiled = {out.identity(*navmeshes[0]), out.identity(*navmeshes[1])};
    CHECK((std::set<std::pair<std::string, uint32_t>>{navmeshOf[1], navmeshOf[2]} == compiled));
    const auto* nvsi = map.record.find(Signature("NVSI"));
    CHECK(nvsi && out.resolve(map, loadLE<uint32_t>(nvsi->data.data())) == std::make_pair(std::string("NavBase.esm"), 0xF00u));
    for (const auto& f : result.pluginFiles)
        CHECK(checkLayout(PluginFile::load(f), true).problems.empty());
}

// A new cell with precombine data keeps its plugin out (the files are found by plugin name and cell
// FormID); two new cells at the same grid of one worldspace keep one plugin out.
TEST(new_cells_with_precombines_or_clashing_grids_stay)
{
    auto root = buildInstall("newcellsguard");
    auto data = root / "Game" / "Data";
    writePlugin(data / "ModPC.esp", {"Fallout4.esm"},
                {record("CELL", 0x01000800, {zs("EDID", "Combined"), raw("PCMB", {1, 2})}),
                 record("REFR", 0x01000801, {zs("EDID", "CombinedRef"), u32("NAME", 0x800)})});
    writePlugin(data / "World.esm", {"Fallout4.esm"}, {record("WRLD", 0x01000800, {zs("EDID", "SharedWorld")})}, ESM);
    for (const char* name : {"ModG1.esp", "ModG2.esp"})
        writePlugin(data / name, {"Fallout4.esm", "World.esm"},
                    {record("WRLD", 0x01000800, {zs("EDID", "SharedWorld")}),
                     record("CELL", 0x02000800, {zs("EDID", std::string(name) + "Cell"), raw("XCLC", gridBytes(3, 3))})});
    // Its precombined meshes: a Safe folder reference, since the cell itself keeps the plugin out.
    writeFile(data / "Meshes" / "Precombined" / "ModPC.esp" / "00000800_0A1B2C3D_OC.nif", "x");
    writeFile(root / "plugins.txt", "*World.esm\n*ModA.esp\n*ModB.esp\n*ModC.esp\n*ModPC.esp\n*ModG1.esp\n*ModG2.esp\n");
    auto cfg = configFor(root);
    cfg.compile.autoMerge = true;
    cfg.analysis.excludedPlugins = {"World.esm"};
    Pipeline p(cfg);
    p.scan();
    p.analyse();
    CHECK(p.compile());
    CHECK_EQ(p.validation()->errors, uint64_t(0));
    const auto& kept = p.session().autoRetained;
    CHECK(kept.count("modpc.esp") == 1);
    CHECK(kept.count("modpc.esp") && kept.at("modpc.esp").find("precombine or previs data") != std::string::npos);
    size_t folders = 0;
    for (const auto& r : p.session().nameReferences)
        if (r.plugin == p.session().findPlugin("ModPC.esp")->index) {
            ++folders;
            CHECK_EQ(r.cls, ReferenceClass::Safe);
        }
    CHECK_EQ(folders, size_t(1));
    CHECK_EQ(kept.count("modg1.esp") + kept.count("modg2.esp"), size_t(1)); // one of the two stays
    const auto* c = p.compiledOutput();
    CHECK(c->isCompiled(p.session().findPlugin("ModG1.esp")->index) !=
          c->isCompiled(p.session().findPlugin("ModG2.esp")->index));
}

// The quest stage: a new quest compiles (QUST promoted in a trial catalogue) with its stages,
// objectives and aliases in their original order (each alias keeps its own keyword list), and every
// FormID in it rewritten, its script data included.
TEST(quest_compiles_with_aliases_in_order)
{
    const auto* defs = trialDefinitions({{"QUST", "Winner"}});
    CHECK(defs->isCompilable(Signature("QUST")));
    auto root = buildInstall("quest");
    auto data = root / "Game" / "Data";
    std::vector<uint8_t> dnam(12, 0);
    dnam[0] = 0x01; // start game enabled
    std::vector<uint8_t> quiet(12, 0);
    std::vector<uint8_t> indx = {10, 0, 0, 0};
    // Quests.esm (kept) defines a quest that starts with the game and one that does not.
    writePlugin(data / "Quests.esm", {"Fallout4.esm"},
                {record("QUST", 0x01000800, {zs("EDID", "AlreadyStarts"), raw("DNAM", dnam)}),
                 record("QUST", 0x01000801, {zs("EDID", "MadeToStart"), raw("DNAM", quiet)})},
                ESM);
    // ModR overrides both, making the second start with the game; it ships its own SEQ file.
    writePlugin(data / "ModR.esp", {"Fallout4.esm", "Quests.esm"},
                {record("QUST", 0x01000800, {zs("EDID", "AlreadyStarts"), raw("DNAM", dnam), zs("FULL", "x")}),
                 record("QUST", 0x01000801, {zs("EDID", "MadeToStart"), raw("DNAM", dnam)})});
    writeBytes(data / "Seq" / "ModR.seq", {0x01, 0x08, 0x00, 0x01});
    writePlugin(data / "ModQ.esp", {"Fallout4.esm"},
                {record("KYWD", 0x01000801, {zs("EDID", "QuestKeywordA")}),
                 record("KYWD", 0x01000802, {zs("EDID", "QuestKeywordB")}),
                 record("QUST", 0x01000800,
                        {zs("EDID", "TestQuest"), raw("VMAD", questVmad(0x01000801, 0x01000800, 0x00000800)),
                         zs("FULL", "Test Quest"), raw("DNAM", dnam), raw("INDX", indx), raw("QSDT", {0}),
                         zs("CNAM", "Started"), raw("ANAM", {2, 0, 0, 0}),
                         u32("ALST", 0), zs("ALID", "First"), u32("KSIZ", 1), formIds("KWDA", {0x01000801}),
                         raw("ALED", {}),
                         u32("ALST", 1), zs("ALID", "Second"), u32("KSIZ", 1), formIds("KWDA", {0x01000802}),
                         raw("ALED", {})})});
    writeFile(root / "plugins.txt", "*Quests.esm\n*ModA.esp\n*ModB.esp\n*ModC.esp\n*ModQ.esp\n*ModR.esp\n");
    auto cfg = configFor(root);
    cfg.definitions = defs;
    cfg.analysis.excludedPlugins = {"Quests.esm"};
    Pipeline p(cfg);
    p.scan();
    p.analyse();
    CHECK_EQ(p.session().findPlugin("ModQ.esp")->eligibility, Eligibility::Eligible);
    CHECK_EQ(p.session().findPlugin("ModR.esp")->eligibility, Eligibility::Eligible); // its SEQ file is safe
    CHECK(p.compile());
    CHECK_EQ(p.validation()->errors, uint64_t(0));
    auto result = p.exportOutputs();
    OutputSet out(result.pluginFiles);
    const auto* quest = out.byEditorId("TestQuest");
    const auto* a = out.byEditorId("QuestKeywordA");
    const auto* b = out.byEditorId("QuestKeywordB");
    CHECK(quest && a && b);
    if (!(quest && a && b))
        return;
    std::vector<std::string> order;
    for (const auto& sr : quest->record.subrecords)
        order.push_back(sr.signature.str());
    CHECK(order == (std::vector<std::string>{"EDID", "VMAD", "FULL", "DNAM", "INDX", "QSDT", "CNAM", "ANAM", "ALST",
                                             "ALID", "KSIZ", "KWDA", "ALED", "ALST", "ALID", "KSIZ", "KWDA", "ALED"}));
    std::vector<std::pair<std::string, uint32_t>> keywords;
    for (const auto& sr : quest->record.subrecords)
        if (sr.signature == Signature("KWDA"))
            keywords.push_back(out.resolve(*quest, loadLE<uint32_t>(sr.data.data())));
    CHECK(keywords.size() == 2 && keywords[0] == out.identity(*a) && keywords[1] == out.identity(*b));
    // Script data: the quest script's property, and the alias's object (the quest itself).
    const auto& vmad = quest->record.find(Signature("VMAD"))->data;
    auto layout = decodeLayout(RecordDefinitions::get(), Signature("QUST"), {quest->record.subrecords[1]});
    CHECK_EQ(layout.formIdSlots.size(), size_t(3));
    if (layout.formIdSlots.size() == 3) {
        CHECK(out.resolve(*quest, loadLE<uint32_t>(vmad.data() + layout.formIdSlots[0].offset)) == out.identity(*a));
        CHECK(out.resolve(*quest, loadLE<uint32_t>(vmad.data() + layout.formIdSlots[1].offset)) == out.identity(*quest));
        CHECK(out.resolve(*quest, loadLE<uint32_t>(vmad.data() + layout.formIdSlots[2].offset)) ==
              std::make_pair(std::string("Fallout4.esm"), 0x800u));
    }

    // SEQ files: the output holding the quests lists the new one and the override that makes a quest
    // start with the game, not the override of one that already does (Quests.esm's SEQ covers it).
    const auto* made = out.byEditorId("MadeToStart");
    CHECK(made != nullptr);
    std::map<std::string, std::vector<uint32_t>> seqs;
    for (const auto& f : result.seqFiles) {
        std::ifstream in(f, std::ios::binary);
        std::string bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        for (size_t k = 0; k + 4 <= bytes.size(); k += 4)
            seqs[pathToUtf8(f.stem()) + ".esp"].push_back(loadLE<uint32_t>(reinterpret_cast<const uint8_t*>(bytes.data() + k)));
    }
    CHECK(seqs.count(quest->plugin) == 1);
    if (made && seqs.count(quest->plugin)) {
        CHECK_EQ(made->plugin, quest->plugin);
        CHECK(seqs[quest->plugin] == (std::vector<uint32_t>{made->record.header.formId, quest->record.header.formId}) ||
              seqs[quest->plugin] == (std::vector<uint32_t>{quest->record.header.formId, made->record.header.formId}));
    }
}

// Every analysis checks the Candidate types against the load order, so the Validation Report says
// whether they are confirmed without a separate definition check.
TEST(analysis_checks_candidate_types)
{
    auto root = buildInstall("candidatecheck");
    writePlugin(root / "Game" / "Data" / "ModT.esp", {"Fallout4.esm"}, {record("DIAL", 0x01000800, {zs("EDID", "ModTTopic")})});
    // A navmesh whose geometry ends early: the check says it was not decoded, and why.
    writePlugin(root / "Game" / "Data" / "ModN.esp", {"Fallout4.esm"},
                {record("CELL", 0x01000800, {zs("EDID", "ModNCell")}),
                 record("NAVM", 0x01000801, {raw("NVNM", {15, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 8, 0, 1, 0xFF, 0xFF, 0, 0})})});
    writeFile(root / "plugins.txt", "*ModA.esp\n*ModB.esp\n*ModC.esp\n*ModT.esp\n*ModN.esp\n");
    auto cfg = configFor(root);
    cfg.definitions = trialDefinitions({{"NAVM", "Candidate"}, {"DIAL", "Candidate"}});
    Pipeline p(cfg);
    p.scan();
    p.analyse();
    CHECK(p.compile());
    p.writeReports(root / "Reports");
    std::ifstream in(root / "Reports" / "Multiplexer Report.txt");
    std::string txt((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    CHECK(txt.find("DIAL (Dialog Topic): candidate confirmed by your load order (1 records)") != std::string::npos);
    CHECK(txt.find("NAVM NVNM: not decoded in 1 of 1 records, scanned instead: version 15: implausible vertex count N") !=
          std::string::npos);
    CHECK(txt.find("NAVM (Navmesh): candidate not confirmed: NVNM could not be decoded in 1 records") != std::string::npos);
}

// While world types are Candidates, a plugin with cell or reference overrides stays as it is.
TEST(world_types_stay_out_while_candidates)
{
    auto reasonHas = [](const PluginInfo& pl, const std::string& t) {
        return std::any_of(pl.reasons.begin(), pl.reasons.end(), [&](const std::string& r) { return r.find(t) != std::string::npos; });
    };
    auto root = buildInstall("worldcandidates");
    auto data = root / "Game" / "Data";
    writePlugin(data / "World.esm", {"Fallout4.esm"},
                {record("CELL", 0x01000803, {zs("EDID", "Vault")}),
                 record("REFR", 0x01000804, {zs("EDID", "Chair"), u32("NAME", 0x800)})},
                ESM);
    writePlugin(data / "ModX.esp", {"Fallout4.esm", "World.esm"},
                {record("CELL", 0x01000803, {zs("EDID", "Vault")}),
                 record("REFR", 0x01000804, {zs("EDID", "Chair2"), u32("NAME", 0x800)})});
    writeFile(root / "plugins.txt", "*World.esm\n*ModA.esp\n*ModB.esp\n*ModC.esp\n*ModX.esp\n");
    auto cfg = configFor(root);
    cfg.definitions = trialDefinitions({{"CELL", "Candidate"}, {"REFR", "Candidate"}});
    Pipeline p(cfg); // world types as Candidates: not compiled
    p.scan();
    p.analyse();
    const auto* modX = p.session().findPlugin("ModX.esp");
    CHECK_EQ(modX->eligibility, Eligibility::Ineligible);
    CHECK(reasonHas(*modX, "Contains record types not yet compiled"));
}

// Every report is also written as plain text with aligned columns.
TEST(text_reports)
{
    auto root = buildInstall("textreports");
    auto cfg = configFor(root);
    Pipeline p(cfg);
    p.scan();
    p.analyse();
    auto files = p.writeReports(root / "Text");
    CHECK(std::find(files.begin(), files.end(), root / "Text" / "Multiplexer Report.txt") != files.end());
    CHECK_EQ(files.size(), size_t(3));
    // Writing again over a folder of per-report files (from an earlier version) removes them.
    std::ofstream(root / "Text" / "ConflictReport.txt") << "old";
    p.writeReports(root / "Text");
    CHECK(!std::filesystem::exists(root / "Text" / "ConflictReport.txt"));
    std::ifstream in(root / "Text" / "Multiplexer Report.txt");
    std::string all((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    const auto at = all.find("Conflict Report\n===============\n");
    CHECK(at != std::string::npos);
    // The Conflict Report's part: up to the separator before the next report.
    const auto next = at == std::string::npos ? at : all.find("\n\n" + std::string(78, '#'), at);
    const std::string txt = at == std::string::npos ? std::string() : all.substr(at, next == std::string::npos ? next : next - at);
    CHECK(txt.find("Pistol10mm [WEAP:00001000]") != std::string::npos);
    CHECK(txt.find('<') == std::string::npos); // no markup
}

// Advanced Users Auto-Merger: a plugin named in a script and an MCM config is compiled when both can
// be relinked; relinked copies point at the output plugin and the record's new FormID. A plugin named
// in a config without a FormID stays out.
TEST(auto_merger_relinks_scripts_and_configs)
{
    auto root = buildInstall("automerger");
    auto data = root / "Game" / "Data";
    writePlugin(data / "ModS.esp", {"Fallout4.esm"}, {record("KYWD", 0x01000812, {zs("EDID", "ModS_Keyword")})});
    writePlugin(data / "ModT.esp", {"Fallout4.esm"}, {record("KYWD", 0x01000800, {zs("EDID", "ModT_Keyword")})});
    writeBytes(data / "Scripts" / "ModSUser.pex", testScript(0x812, "ModS.esp"));
    writeFile(data / "MCM" / "Config" / "ModS" / "config.json",
              "{\"modName\": \"ModS\", \"pluginRequirements\": [\"ModS.esp\"],\n"
              " \"content\": [{\"sourceForm\": \"ModS.esp|812\"}, {\"other\": \"Not ModS.esp|800\"}]}\n");
    writeFile(data / "F4SE" / "Plugins" / "RobCo_Patcher" / "modt.ini", "filterByPlugin=ModT.esp\n");
    writeFile(root / "plugins.txt", "*ModA.esp\n*ModB.esp\n*ModC.esp\n*ModS.esp\n*ModT.esp\n");

    {
        Pipeline off(configFor(root));
        off.scan();
        off.analyse();
        CHECK_EQ(off.session().findPlugin("ModS.esp")->eligibility, Eligibility::Ineligible);
        CHECK(off.autoMerge() == nullptr);
    }

    auto cfg = configFor(root);
    cfg.compile.autoMerge = true;
    Pipeline p(cfg);
    p.scan();
    p.analyse();
    auto& s = p.session();
    const auto* modS = s.findPlugin("ModS.esp");
    const auto* modT = s.findPlugin("ModT.esp");
    CHECK_EQ(modS->eligibility, Eligibility::Eligible);
    CHECK_EQ(modT->eligibility, Eligibility::Ineligible);
    const auto* am = p.autoMerge();
    CHECK(am != nullptr);
    CHECK(am->relinkable.count(modS->index) == 1);
    CHECK(am->relinkable.count(modT->index) == 0);
    bool plain = false;
    for (const auto& f : am->files)
        if (f.path == "f4se\\plugins\\robco_patcher\\modt.ini")
            plain = f.problem.find("without a FormID") != std::string::npos;
    CHECK(plain);

    CHECK(p.compile());
    CHECK_EQ(p.validation()->errors, uint64_t(0));
    auto result = p.exportOutputs();
    CHECK_EQ(p.validation()->errors, uint64_t(0));
    const FormMapping* kw = nullptr;
    for (const auto& m : p.compiledOutput()->mappings)
        if (m.editorId == "ModS_Keyword")
            kw = &m;
    CHECK(kw != nullptr);

    // The script: GetFormFromFile points at the output and the new FormID; IsPluginInstalled at the output.
    // Read whole files and close them: Windows does not delete files that are still open.
    auto slurp = [](const std::filesystem::path& path) {
        std::ifstream in(path, std::ios::binary);
        return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    };
    const std::string pexText = slurp(copyIn(result.directory, "scripts/modsuser.pex"));
    std::vector<uint8_t> bytes(pexText.begin(), pexText.end());
    auto scan = pex::scan(bytes);
    CHECK(scan.ok);
    CHECK_EQ(scan.getFormFromFile.size(), size_t(1));
    CHECK_EQ(scan.getFormFromFile[0].formId, static_cast<int32_t>(kw->objectId));
    CHECK_EQ(scan.strings[scan.getFormFromFile[0].fileString], kw->outputPlugin);
    // Each use points at a string naming the output; the original name is left, unused.
    size_t toOutput = 0;
    for (const auto& u : scan.uses) {
        CHECK(toLower(scan.strings[u.string]) != "mods.esp");
        toOutput += scan.strings[u.string] == kw->outputPlugin;
    }
    CHECK_EQ(toOutput, size_t(2));

    // The MCM config: the pair rewritten, the requirement renamed, the other plugin's name untouched.
    const std::string json = slurp(copyIn(result.directory, "mcm/config/mods/config.json"));
    char id[16];
    std::snprintf(id, sizeof(id), "%03X", kw->objectId);
    CHECK(json.find("\"" + kw->outputPlugin + "|" + id + "\"") != std::string::npos);
    CHECK(json.find("[\"" + kw->outputPlugin + "\"]") != std::string::npos);
    CHECK(json.find("Not ModS.esp|800") != std::string::npos);
    CHECK(std::filesystem::exists(copyIn(result.directory, "Multiplexer_Relinked.tsv")));

    // Turned off, the next export has no relinked copies; the earlier export is left as it is.
    p.config().compile.autoMerge = false;
    auto next = p.exportOutputs();
    CHECK(!std::filesystem::exists(copyIn(next.directory, "scripts/modsuser.pex")));
    CHECK(!std::filesystem::exists(next.directory / "Multiplexer_Relinked.tsv"));
    CHECK(std::filesystem::exists(copyIn(result.directory, "scripts/modsuser.pex")));
}

// The definition check also checks the nested group writer against the load order's plugins with
// cells, worldspaces or dialogue topics.
TEST(definition_check_checks_group_layouts)
{
    auto root = buildInstall("layoutcheck");
    writePlugin(root / "Game" / "Data" / "ModT.esp", {"Fallout4.esm"}, {record("DIAL", 0x01000800, {zs("EDID", "ModTTopic")})});
    writeFile(root / "plugins.txt", "*ModA.esp\n*ModB.esp\n*ModC.esp\n*ModT.esp\n");
    Pipeline p(configFor(root));
    p.scan();
    auto check = p.checkDefinitions({});
    CHECK_EQ(check.layoutPlugins, size_t(1)); // ModT.esp has a dialogue topic
    CHECK_EQ(check.layoutRebuilt, size_t(1));
    CHECK_EQ(check.layoutProblems, size_t(0));
    bool summary = false;
    for (const auto& is : check.report.issues)
        summary |= is.category == "Group Layout" && is.message.find("1 rebuilt by the nested group writer") != std::string::npos;
    CHECK(summary);
    // The exported Validation Report includes the definition check.
    p.writeReports(root / "Reports");
    std::ifstream in(root / "Reports" / "Multiplexer Report.txt");
    std::string txt((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    CHECK(txt.find("Group Layout") != std::string::npos);

    // Also after a new scan (the app starts a fresh pipeline for it), from the database.
    Pipeline fresh(configFor(root));
    fresh.scan();
    fresh.analyse();
    CHECK(fresh.compile());
    fresh.writeReports(root / "Reports2");
    std::ifstream in2(root / "Reports2" / "Multiplexer Report.txt");
    std::string txt2((std::istreambuf_iterator<char>(in2)), std::istreambuf_iterator<char>());
    CHECK(txt2.find("Group Layout") != std::string::npos);
}

// A cell and its placed references the previous build placed stay in their output when the output count grows
// (they went into the last output in use, so a larger count moved them all, changing their FormIDs).
TEST(placed_references_keep_their_output_when_the_output_count_grows)
{
    auto root = buildInstall("worldstays");
    auto data = root / "Game" / "Data";
    const uint32_t P = RecordFlags::Persistent;
    writePlugin(data / "ModW.esp", {"Fallout4.esm"},
                {record("CELL", 0x01000800, {zs("EDID", "StayVault")}),
                 record("REFR", 0x01000801, {zs("EDID", "StayDoor"), u32("NAME", 0x800)}, P),
                 record("REFR", 0x01000802, {zs("EDID", "StayClutter"), u32("NAME", 0x800)})});
    writePlugin(data / "ModK.esp", {"Fallout4.esm"}, {record("KYWD", 0x01000800, {zs("EDID", "ModK_Keyword")})});
    writeFile(root / "plugins.txt", "*ModA.esp\n*ModB.esp\n*ModC.esp\n*ModK.esp\n*ModW.esp\n");
    auto cfg = configFor(root);
    cfg.compile.outputCount = 2;
    auto outputOf = [](const Pipeline& p, const char* edid) {
        const auto* c = p.compiledOutput();
        for (const auto& e : c->records)
            if (p.session().editorIdOf(e.key) == edid)
                return c->outputs[static_cast<size_t>(e.output)].name;
        return std::string();
    };
    std::string before;
    {
        Pipeline p(cfg);
        p.scan();
        p.analyse();
        CHECK(p.compile());
        p.exportOutputs();
        before = outputOf(p, "StayDoor");
        CHECK(!before.empty());
    }
    // More outputs, and a new mod with records of its own.
    std::vector<Record> many; // about 4.8 MB: outputs take 2 MB at least before the next one starts
    for (uint32_t i = 0; i < 80; ++i)
        many.push_back(record("KYWD", 0x01000800 + i,
                              {zs("EDID", "ModN_" + std::to_string(i)), zs("FULL", std::string(60000, 'n'))}));
    writePlugin(data / "ModN.esp", {"Fallout4.esm"}, many);
    writeFile(root / "plugins.txt", "*ModA.esp\n*ModB.esp\n*ModC.esp\n*ModK.esp\n*ModW.esp\n*ModN.esp\n");
    cfg.compile.outputCount = 4;
    Pipeline p(cfg);
    p.scan();
    p.analyse();
    const bool compiled = p.compile();
    for (const auto& is : p.validation()->issues)
        if (is.category == "FormID Stability")
            std::fprintf(stderr, "%s\n", is.message.c_str());
    CHECK(compiled);
    CHECK_EQ(outputOf(p, "StayDoor"), before);
    CHECK_EQ(outputOf(p, "StayClutter"), before);
    CHECK_EQ(outputOf(p, "StayVault"), before);
    for (const auto& e : p.compiledOutput()->records)
        CHECK(!e.formIdChanged);
}
