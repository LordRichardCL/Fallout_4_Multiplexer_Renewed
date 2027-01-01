// Pipeline tests: compiling records: references rewritten, earlier builds, output tiers, classification and winners.

#include "PipelineFixtures.hpp"
#include "Test.hpp"

#include <random>

using namespace fo4mx;
using namespace fo4mx::fixtures;

namespace {

// A subrecord of `size` zero bytes with FormIDs written at the given offsets.
Subrecord structWith(const char* sig, size_t size, const std::vector<std::pair<size_t, uint32_t>>& ids)
{
    std::vector<uint8_t> d(size, 0);
    for (auto [off, id] : ids)
        storeLE<uint32_t>(d.data() + off, id);
    return raw(sig, std::move(d));
}

} // namespace

TEST(tier1_records_compile_with_references_rewritten)
{
    auto root = buildInstall("tier1");
    auto data = root / "Game" / "Data";
    // A typical armour + effect mod: everything it needs is a tier 1 type.
    writePlugin(data / "ModT.esp", {"Fallout4.esm"},
                {
                    record("MSWP", 0x01000800,
                           {zs("EDID", "SuitSwap"), zs("BNAM", "Armor\\Suit.bgsm"), zs("SNAM", "Armor\\SuitRed.bgsm")}),
                    record("ARMA", 0x01000801,
                           {zs("EDID", "SuitAA"), raw("BOD2", {0, 0, 0, 0}), zs("MOD2", "Armor\\Suit_M.nif"),
                            u32("MO2S", 0x01000800), u32("MODL", 0x00000800)}),
                    record("ARMO", 0x01000802,
                           {zs("EDID", "Suit"), zs("FULL", "Suit"), raw("INDX", {0, 0}), u32("MODL", 0x01000801),
                            u32("KSIZ", 1), formIds("KWDA", {0x00000800})}),
                    record("OTFT", 0x01000803, {zs("EDID", "SuitOutfit"), formIds("INAM", {0x01000802, 0x00001000})}),
                    record("MGEF", 0x01000804,
                           {zs("EDID", "SuitEffect"), structWith("DATA", 152, {{8, 0x01000802}, {136, 0x00001300}})}),
                    record("ENCH", 0x01000805,
                           {zs("EDID", "SuitEnchant"), structWith("ENIT", 36, {{32, 0x01000808}}), u32("EFID", 0x01000804),
                            raw("EFIT", std::vector<uint8_t>(12, 0))}),
                    record("CONT", 0x01000806,
                           {zs("EDID", "SuitCrate"), u32("COCT", 1), components({{0x01000802, 2}}, "CNTO")}),
                    record("GLOB", 0x01000807, {zs("EDID", "SuitCount"), raw("FNAM", {'s'}), u32("FLTV", 0)}),
                    record("FLST", 0x01000808, {zs("EDID", "SuitRestrictions"), u32("LNAM", 0x00001000)}),
                });
    writeFile(root / "plugins.txt", "*ModA.esp\n*ModB.esp\n*ModC.esp\n*ModT.esp\n");
    auto cfg = configFor(root);
    cfg.databasePath.clear();
    Pipeline p(cfg);
    p.scan();
    CHECK_EQ(p.session().findPlugin("ModT.esp")->eligibility, Eligibility::Eligible);
    p.analyse();
    CHECK(p.compile());
    CHECK_EQ(p.validation()->errors, uint64_t(0));
    auto result = p.exportOutputs();
    OutputSet out(result.pluginFiles);

    auto rec = [&](const char* edid) {
        const auto* r = out.byEditorId(edid);
        CHECK(r != nullptr);
        return r;
    };
    auto refAt = [&](const OutputSet::Rec* r, const char* sig, size_t offset) {
        const auto* s = r->record.find(Signature::fromString(sig));
        CHECK(s != nullptr);
        return out.resolve(*r, loadLE<uint32_t>(s->data.data() + offset));
    };
    const auto* swap = rec("SuitSwap");
    const auto* addon = rec("SuitAA");
    const auto* armor = rec("Suit");
    const auto* effect = rec("SuitEffect");
    const auto* list = rec("SuitRestrictions");
    // Armour -> armour addon -> material swap, all moved to the outputs.
    CHECK(refAt(armor, "MODL", 0) == out.identity(*addon));
    CHECK(refAt(addon, "MO2S", 0) == out.identity(*swap));
    CHECK(refAt(addon, "MODL", 0) == std::make_pair(std::string("Fallout4.esm"), uint32_t(0x800)));
    CHECK(refAt(rec("SuitOutfit"), "INAM", 0) == out.identity(*armor));
    CHECK(refAt(rec("SuitOutfit"), "INAM", 4) == std::make_pair(std::string("Fallout4.esm"), uint32_t(0x1000)));
    // Magic effect DATA slots: associated item (new) and perk (base game).
    CHECK(refAt(effect, "DATA", 8) == out.identity(*armor));
    CHECK(refAt(effect, "DATA", 136) == std::make_pair(std::string("Fallout4.esm"), uint32_t(0x1300)));
    // Enchantment: worn restrictions in ENIT and its effect.
    CHECK(refAt(rec("SuitEnchant"), "ENIT", 32) == out.identity(*list));
    CHECK(refAt(rec("SuitEnchant"), "EFID", 0) == out.identity(*effect));
    // Container item and regenerated count.
    CHECK(refAt(rec("SuitCrate"), "CNTO", 0) == out.identity(*armor));
    CHECK_EQ(loadLE<uint32_t>(rec("SuitCrate")->record.find(Signature("COCT"))->data.data()), uint32_t(1));
    // Paths stay as they were: the assets are not copied.
    CHECK_EQ(text(swap->record.find(Signature("SNAM"))), std::string("Armor\\SuitRed.bgsm"));
}

TEST(undescribed_formid_with_shifted_master_is_isolated)
{
    auto root = buildInstall("softref");
    auto data = root / "Game" / "Data";
    writePlugin(data / "ModE.esp", {"Fallout4.esm"}, {record("NOCM", 0x01000800, {zs("EDID", "ModETopic")})});
    // ModG keeps ModE and ModC (both retained) as masters 1 and 2, and refers to ModC's cell
    // from a subrecord the definitions do not describe.
    writePlugin(data / "ModG.esp", {"Fallout4.esm", "ModE.esp", "ModC.esp"},
                {record("GLOB", 0x03000800,
                        {zs("EDID", "ModG_Global"), raw("FNAM", {'f'}), u32("FLTV", 0), u32("UNKN", 0x02000800)})});
    writeFile(root / "plugins.txt", "*ModA.esp\n*ModB.esp\n*ModC.esp\n*ModE.esp\n*ModG.esp\n");
    auto cfg = configFor(root);
    cfg.databasePath.clear();
    Pipeline p(cfg);
    p.scan();
    CHECK_EQ(p.session().findPlugin("ModG.esp")->eligibility, Eligibility::Eligible);
    p.analyse();
    // Blocker report: NOCM is the only thing keeping ModC and ModE out.
    const auto& blockers = p.dependencies()->blockers;
    CHECK(!blockers.empty());
    CHECK_EQ(blockers.front().sig.str(), std::string("NOCM"));
    CHECK_EQ(blockers.front().plugins, size_t(2));
    CHECK_EQ(blockers.front().soleBlocker, size_t(2));
    CHECK_EQ(blockers.front().unlocks, size_t(2));
    CHECK_EQ(p.dependencies()->unlockedByAll, size_t(2));
    // In the output ModC is no longer master 2, so ModG's copied bytes would name another plugin.
    // ModG is kept out of compilation automatically and everything else still compiles.
    CHECK(p.compile());
    CHECK(!p.validation()->critical());
    CHECK_EQ(p.session().findPlugin("ModG.esp")->eligibility, Eligibility::Retained);
    CHECK(p.session().autoRetained.count("modg.esp") == 1);
    // The reason names the subrecord, the value, and why it cannot be shown to be safe.
    const auto& why = p.session().autoRetained.at("modg.esp");
    CHECK(why.find("UNKN") != std::string::npos);
    CHECK(why.find("bytes the record definitions do not describe") != std::string::npos);
    CHECK(why.find("02000800") != std::string::npos);
    CHECK(why.find("ModC.esp") != std::string::npos);
    CHECK(!p.compiledOutput()->isCompiled(p.session().findPlugin("ModG.esp")->index));
    CHECK(p.compiledOutput()->isCompiled(p.session().findPlugin("ModA.esp")->index));
    bool reported = false;
    for (const auto& is : p.validation()->issues)
        reported |= is.category == "Kept Out Automatically" && is.plugin == "ModG.esp";
    CHECK(reported);
    p.exportOutputs(); // not blocked

    // With automatic isolation off, the same finding blocks export.
    auto strict = configFor(root);
    strict.databasePath.clear();
    strict.autoIsolate = false;
    Pipeline q(strict);
    q.scan();
    q.analyse();
    CHECK(!q.compile());
    CHECK(q.validation()->critical());
}

TEST(definition_check_flags_suspect_layouts)
{
    auto root = buildInstall("defcheck");
    std::vector<Record> records;
    for (uint32_t i = 0; i < 12; ++i)
        // Values at the described ENIT offsets that name no record, and an undescribed
        // subrecord that always holds a real FormID.
        records.push_back(record("ENCH", 0x01000800 + i,
                                 {zs("EDID", "Ench" + std::to_string(i)), structWith("ENIT", 36, {{28, 0x00ABC000 + i}}),
                                  u32("UNKN", 0x00001000)}));
    writePlugin(root / "Game" / "Data" / "ModD.esp", {"Fallout4.esm"}, std::move(records));
    writeFile(root / "plugins.txt", "*ModA.esp\n*ModB.esp\n*ModC.esp\n*ModD.esp\n");
    auto cfg = configFor(root);
    cfg.databasePath.clear();
    Pipeline p(cfg);
    auto check = p.checkDefinitions({Signature("ENCH")});
    CHECK_EQ(check.recordsByType[Signature("ENCH")], uint64_t(12));
    bool wrongLayout = false, undescribed = false;
    for (const auto& is : check.report.issues) {
        wrongLayout |= is.message.find("ENCH ENIT: only 0.0%") != std::string::npos;
        undescribed |= is.message.find("ENCH UNKN (not described)") != std::string::npos;
    }
    CHECK(wrongLayout);
    CHECK(undescribed);
    CHECK(!check.report.critical()); // findings never block export
}

namespace {

// CTDA with any function: param 1, run on "reference" (2) with the given reference.
Subrecord condition(uint16_t function, uint32_t param1, uint32_t reference)
{
    BinaryWriter w;
    w.write<uint8_t>(0);
    w.writeZeros(3);
    w.write<float>(1.0f);
    w.write<uint16_t>(function);
    w.write<uint16_t>(0);
    w.write<uint32_t>(param1);
    w.write<uint32_t>(0);
    w.write<uint32_t>(reference ? 2u : 0u);
    w.write<uint32_t>(reference);
    w.write<int32_t>(-1);
    return Subrecord(Signature("CTDA"), w.take());
}

} // namespace

// Conditions are decoded from xEdit's table of condition functions: a known function's FormID
// parameters are rewritten; a function index xEdit does not know leaves its parameters undescribed,
// so the record is not compiled (no value is taken for a FormID because it looks like one).
TEST(conditions_decoded_from_the_function_table)
{
    auto root = buildInstall("conditions");
    auto data = root / "Game" / "Data";
    writePlugin(data / "ModE.esp", {"Fallout4.esm"}, {record("NOCM", 0x01000800, {zs("EDID", "ModETopic")})});
    // ModC is master 2 here but master 1 in the output. GetIsID (72) takes a FormID; the condition
    // runs on PlayerRef (hard-coded, not in Fallout4.esm).
    writePlugin(data / "ModH.esp", {"Fallout4.esm", "ModE.esp", "ModC.esp"},
                {record("COBJ", 0x03000800,
                        {zs("EDID", "ModH_Recipe"), condition(72, 0x02000800, 0x00000014), u32("CNAM", 0x00001000),
                         u32("BNAM", 0x00000800)})});
    // ModU uses a function index xEdit does not know (9999).
    writePlugin(data / "ModU.esp", {"Fallout4.esm", "ModE.esp", "ModC.esp"},
                {record("COBJ", 0x03000800,
                        {zs("EDID", "ModU_Recipe"), condition(9999, 0x02000800, 0x00000014), u32("CNAM", 0x00001000),
                         u32("BNAM", 0x00000800)})});
    writeFile(root / "plugins.txt", "*ModA.esp\n*ModB.esp\n*ModC.esp\n*ModE.esp\n*ModH.esp\n*ModU.esp\n");
    auto cfg = configFor(root);
    cfg.databasePath.clear();
    Pipeline p(cfg);
    p.scan();
    p.analyse();
    CHECK(p.compile());
    const auto& kept = p.session().autoRetained;
    CHECK(kept.count("modh.esp") == 0);
    CHECK(kept.count("modu.esp") == 1);
    if (kept.count("modu.esp")) {
        const auto& why = kept.at("modu.esp");
        CHECK(why.find("CTDA") != std::string::npos);
        CHECK(why.find("COBJ") != std::string::npos);
        CHECK(why.find("bytes the record definitions do not describe") != std::string::npos);
    }
    auto result = p.exportOutputs();
    OutputSet out(result.pluginFiles);
    CHECK(out.byEditorId("ModU_Recipe") == nullptr);
    const auto* recipe = out.byEditorId("ModH_Recipe");
    CHECK(recipe != nullptr);
    if (!recipe)
        return;
    const auto* ctda = recipe->record.find(Signature("CTDA"));
    // The parameter (described by the table) was renumbered for the output's masters.
    CHECK(out.resolve(*recipe, loadLE<uint32_t>(ctda->data.data() + 12)) == std::make_pair(std::string("ModC.esp"), 0x800u));
    CHECK(out.resolve(*recipe, loadLE<uint32_t>(ctda->data.data() + 24)) == std::make_pair(std::string("Fallout4.esm"), 0x14u));
}

TEST(tier1_second_batch_references_rewritten)
{
    auto root = buildInstall("tier1b");
    auto data = root / "Game" / "Data";
    writePlugin(data / "ModS.esp", {"Fallout4.esm"},
                {
                    record("MATO", 0x01000800, {zs("EDID", "SnowMat"), zs("MODL", "Materials\\Snow.nif")}),
                    record("STAT", 0x01000801,
                           {zs("EDID", "Crate"), zs("MODL", "Props\\Crate.nif"), structWith("DNAM", 16, {{4, 0x01000800}})}),
                    record("SCOL", 0x01000802,
                           {zs("EDID", "CrateStack"), u32("ONAM", 0x01000801), raw("DATA", std::vector<uint8_t>(28, 0))}),
                    record("SNDR", 0x01000803, {zs("EDID", "CrateSound"), zs("ANAM", "FX\\Crate.wav")}),
                    record("SOUN", 0x01000804, {zs("EDID", "CrateSoundMarker"), u32("SDSC", 0x01000803)}),
                    record("ACTI", 0x01000805,
                           {zs("EDID", "CrateButton"), zs("MODL", "Props\\Button.nif"), u32("SNAM", 0x01000803),
                            u32("KNAM", 0x00000800)}),
                    // Projectile and explosion refer to each other.
                    record("PROJ", 0x01000806,
                           {zs("EDID", "CrateShot"), structWith("DNAM", 92, {{32, 0x01000807}, {36, 0x01000803}})}),
                    record("EXPL", 0x01000807,
                           {zs("EDID", "CrateBoom"), structWith("DATA", 72, {{4, 0x01000803}, {20, 0x01000806}})}),
                    record("LSCR", 0x01000808, {zs("EDID", "CrateLoading"), u32("NNAM", 0x01000801)}),
                    record("EQUP", 0x01000809, {zs("EDID", "CrateHand"), formIds("PNAM", {0x01000809}), u32("DATA", 0)}),
                    record("ARTO", 0x0100080A, {zs("EDID", "CrateArt"), zs("MODL", "Art\\Crate.nif"), u32("DNAM", 0)}),
                    record("EFSH", 0x0100080B, {zs("EDID", "CrateShader")}),
                    record("RFCT", 0x0100080C, {zs("EDID", "CrateVisual"), structWith("DATA", 12, {{0, 0x0100080A}, {4, 0x0100080B}})}),
                });
    writeFile(root / "plugins.txt", "*ModA.esp\n*ModB.esp\n*ModC.esp\n*ModS.esp\n");
    auto cfg = configFor(root);
    cfg.databasePath.clear();
    Pipeline p(cfg);
    p.scan();
    CHECK_EQ(p.session().findPlugin("ModS.esp")->eligibility, Eligibility::Eligible);
    p.analyse();
    CHECK(p.compile());
    CHECK_EQ(p.validation()->errors, uint64_t(0));
    OutputSet out(p.exportOutputs().pluginFiles);
    auto rec = [&](const char* edid) {
        const auto* r = out.byEditorId(edid);
        CHECK(r != nullptr);
        return r;
    };
    auto refAt = [&](const OutputSet::Rec* r, const char* sig, size_t offset) {
        const auto* s = r->record.find(Signature::fromString(sig));
        CHECK(s != nullptr);
        return out.resolve(*r, loadLE<uint32_t>(s->data.data() + offset));
    };
    CHECK(refAt(rec("Crate"), "DNAM", 4) == out.identity(*rec("SnowMat")));
    CHECK(refAt(rec("CrateStack"), "ONAM", 0) == out.identity(*rec("Crate")));
    CHECK(refAt(rec("CrateSoundMarker"), "SDSC", 0) == out.identity(*rec("CrateSound")));
    CHECK(refAt(rec("CrateButton"), "SNAM", 0) == out.identity(*rec("CrateSound")));
    CHECK(refAt(rec("CrateButton"), "KNAM", 0) == std::make_pair(std::string("Fallout4.esm"), 0x800u));
    CHECK(refAt(rec("CrateShot"), "DNAM", 32) == out.identity(*rec("CrateBoom")));
    CHECK(refAt(rec("CrateShot"), "DNAM", 36) == out.identity(*rec("CrateSound")));
    CHECK(refAt(rec("CrateBoom"), "DATA", 20) == out.identity(*rec("CrateShot")));
    CHECK(refAt(rec("CrateLoading"), "NNAM", 0) == out.identity(*rec("Crate")));
    CHECK(refAt(rec("CrateHand"), "PNAM", 0) == out.identity(*rec("CrateHand")));
    CHECK(refAt(rec("CrateVisual"), "DATA", 0) == out.identity(*rec("CrateArt")));
    CHECK(refAt(rec("CrateVisual"), "DATA", 4) == out.identity(*rec("CrateShader")));
    CHECK_EQ(text(rec("CrateSound")->record.find(Signature("ANAM"))), std::string("FX\\Crate.wav"));
}

TEST(ini_editing_keeps_everything_else)
{
    // Replace in place, case-insensitive, keeping CRLF, comments and other keys.
    std::string a = "[Display]\r\niSize W=1920\r\n\r\n[archive]\r\n; mods\r\nsresourcearchivelist2 = Old.ba2\r\nbInvalidateOlderFiles=1\r\n";
    std::string ra = Exporter::setIniValue(a, "Archive", "SResourceArchiveList2", "A.ba2, B.ba2");
    CHECK_EQ(ra, std::string("[Display]\r\niSize W=1920\r\n\r\n[archive]\r\n; mods\r\nSResourceArchiveList2=A.ba2, B.ba2\r\n"
                             "bInvalidateOlderFiles=1\r\n"));
    // Section present, key missing: added after the section's last entry.
    std::string b = "[Archive]\nbInvalidateOlderFiles=1\n\n[General]\nsLanguage=en\n";
    CHECK_EQ(Exporter::setIniValue(b, "Archive", "SResourceArchiveList2", "A.ba2"),
             std::string("[Archive]\nbInvalidateOlderFiles=1\nSResourceArchiveList2=A.ba2\n\n[General]\nsLanguage=en\n"));
    // No section: appended. Empty file: created.
    CHECK_EQ(Exporter::setIniValue("[General]\nsLanguage=en\n", "Archive", "SResourceArchiveList2", "A.ba2"),
             std::string("[General]\nsLanguage=en\n\n[Archive]\nSResourceArchiveList2=A.ba2\n"));
    CHECK_EQ(Exporter::setIniValue("", "Archive", "SResourceArchiveList2", "A.ba2"),
             std::string("[Archive]\nSResourceArchiveList2=A.ba2\n"));
}

TEST(apply_registers_and_unregisters_archives_in_the_ini)
{
    auto root = buildInstall("applyini");
    writeFile(root / "ini" / "Fallout4Custom.ini", "[Display]\niSize W=1920\n");
    auto cfg = configFor(root);
    cfg.databasePath.clear();
    {
        Pipeline p(cfg);
        p.scan();
        p.analyse();
        CHECK(p.compile());
        auto result = p.exportOutputs();
        auto written = Exporter::applyArchiveIni(p.session(), *p.compiledOutput(), result.directory);
        CHECK_EQ(written.size(), size_t(1));
        std::ifstream in(root / "ini" / "Fallout4Custom.ini");
        std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        CHECK(text.find("iSize W=1920") != std::string::npos);
        CHECK(text.find("SResourceArchiveList2=Fallout4 - Animations.ba2, ModA - Main.ba2") != std::string::npos);
        bool backup = false;
        for (const auto& e : std::filesystem::directory_iterator(root / "ini"))
            backup |= pathToUtf8(e.path().filename()).find("multiplexer-backup") != std::string::npos;
        CHECK(backup);
    }
    // A later build that no longer compiles ModA removes its archive again.
    cfg.analysis.excludedPlugins = {"ModA.esp"};
    Pipeline p(cfg);
    p.scan();
    p.analyse();
    CHECK(p.compile());
    auto result = p.exportOutputs();
    Exporter::applyArchiveIni(p.session(), *p.compiledOutput(), result.directory);
    std::ifstream in(root / "ini" / "Fallout4Custom.ini");
    std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    CHECK(text.find("ModA - Main.ba2") == std::string::npos);
    CHECK(text.find("SResourceArchiveList2=Fallout4 - Animations.ba2") != std::string::npos);
}

TEST(archive_priority_change_is_reported)
{
    auto root = buildInstall("archprio");
    auto data = root / "Game" / "Data";
    // ModE stays in the load order (it has a dialogue topic), loads before ModA and ships the same mesh.
    writePlugin(data / "ModE.esp", {"Fallout4.esm"}, {record("NOCM", 0x01000800, {zs("EDID", "ModETopic")})});
    writeGeneralBa2(data / "ModE - Main.ba2", {{"meshes\\moda\\gun.nif", std::vector<uint8_t>(64, 9)}}, true);
    writeFile(root / "plugins.txt", "*ModE.esp\n*ModA.esp\n*ModB.esp\n*ModC.esp\n");
    auto cfg = configFor(root);
    cfg.databasePath.clear();
    {
        // By default ModA compiles and the mesh its archive wins today is written loose into the
        // output folder, so the same version wins; a new scan does not take the copy for a source.
        auto copies = cfg;
        copies.exportOptions.outputDirectory = root / "copies";
        Pipeline q(copies);
        q.scan();
        q.analyse();
        CHECK(q.compile());
        CHECK(q.compiledOutput()->isCompiled(q.session().findPlugin("ModA.esp")->index));
        auto out = q.exportOutputs();
        CHECK_EQ(out.archiveWinnerFiles, size_t(1));
        const auto copy = out.directory / "meshes" / "moda" / "gun.nif";
        CHECK(std::filesystem::exists(copy));
        CHECK_EQ(std::filesystem::file_size(copy), uintmax_t(64));
        CHECK(std::filesystem::exists(out.directory / "Multiplexer_ArchiveWinners.tsv"));
        CHECK_EQ(Exporter::archiveWinnerCopies(out.directory).size(), size_t(1));
        // An updated archive the build holds a copy from needs a build; any other archive does not.
        const auto files = readCopiedFiles(out.directory);
        CHECK(files.size() == 1 && files[0].source == "meshes\\moda\\gun.nif" && files[0].archive == "ModA - Main.ba2");
        auto check = [&](const char* archive) {
            ChangeReport r;
            r.status = BuildStatus::ChangesDetected;
            r.items.push_back({"Archive", "Updated", archive, "", false});
            addCopiedChanges(r, out.directory, {});
            CHECK_EQ(r.items[0].affectsBuild, r.status == BuildStatus::RequiresRebuild);
            return r.status;
        };
        CHECK(check("moda - main.ba2") == BuildStatus::RequiresRebuild);
        CHECK(check("ModE - Main.ba2") == BuildStatus::ChangesDetected);
        // A list of an older build does not say where its files came from: left out, not guessed.
        writeFile(root / "older" / "Multiplexer_Voices.tsv", "# v1\n#output_file\tsource_file\na.fuz\tb.fuz\n");
        CHECK(readCopiedFiles(root / "older").empty());
        // Voices copied from an archive: a loose file a mod adds over one makes the copy out of date.
        writeFile(root / "voices" / "Multiplexer_Voices.tsv",
                  "sound\\voice\\out.esp\\m\\1.fuz\tsound\\voice\\a.esp\\m\\2.fuz\tA - Main.ba2\n");
        VirtualFileSystem vfs;
        FileSourceRoot mod;
        mod.name = "New Voices";
        const auto at = vfs.addRoot(mod);
        CHECK(changedLooseSources(root / "voices", vfs).empty());
        vfs.addFile(at, "Sound\\Voice\\A.esp\\M\\2.fuz", 10);
        const auto over = changedLooseSources(root / "voices", vfs);
        CHECK(over.size() == 1 && over[0].mod == "New Voices" && over[0].files == 1);
    }
    cfg.archiveWinnerCopies = false;
    {
        // Without copies ModA stays: compiled, its archive would lose the mesh to ModE's.
        Pipeline q(cfg);
        q.scan();
        q.analyse();
        CHECK(q.compile());
        const auto* modA = q.session().findPlugin("ModA.esp");
        CHECK(!q.compiledOutput()->isCompiled(modA->index));
        CHECK(q.session().autoRetained.count("moda.esp") == 1);
        CHECK(q.session().autoRetained.at("moda.esp").find("Archive priority: 1 files") == 0);
        CHECK(q.archivePriorityChanges().empty());
    }
    cfg.keepArchivePriority = false; // compiled anyway: the change is reported
    cfg.databasePath = root / "archprio.sqlite"; // the build is remembered
    Pipeline p(cfg);
    p.scan();
    p.analyse();
    CHECK(p.compile());
    const auto& changes = p.archivePriorityChanges();
    CHECK_EQ(changes.size(), size_t(1));
    CHECK_EQ(changes.at(0).path, std::string("meshes\\moda\\gun.nif"));
    CHECK_EQ(changes.at(0).before, std::string("ModA - Main.ba2"));
    CHECK_EQ(changes.at(0).after, std::string("ModE - Main.ba2"));
    bool warned = false;
    for (const auto& is : p.validation()->issues)
        warned |= is.category == "Archive Priority";
    CHECK(warned);
    auto result = p.exportOutputs();
    CHECK(std::filesystem::exists(result.packageRoot / "Multiplexer_ArchivePriority.txt"));

    // That build's INI change is applied (ModA's archive is now in the INI list). A new build still
    // compares with the load order as it was: ModA's archive is ModA's, and ModA stays out.
    Exporter::applyArchiveIni(p.session(), *p.compiledOutput(), result.directory);
    {
        std::ifstream in(root / "ini" / "Fallout4Custom.ini");
        std::string ini((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        CHECK(ini.find("ModA - Main.ba2") != std::string::npos);
    }
    cfg.keepArchivePriority = true;
    // Even without the list in the output folder (a mod manager may remove it), the last build in the
    // database says ModA was compiled, so its archive in the INI list was put there by that build.
    std::filesystem::remove(result.directory / "Multiplexer_RegisteredArchives.txt");
    Pipeline again(cfg);
    again.scan();
    bool owned = false;
    for (const auto& ar : again.session().assets.archives)
        if (ar.name == "ModA - Main.ba2")
            owned = ar.owner == again.session().findPlugin("ModA.esp")->index;
    CHECK(owned);
    again.analyse();
    CHECK(again.compile());
    CHECK(!again.compiledOutput()->isCompiled(again.session().findPlugin("ModA.esp")->index));
    CHECK(again.session().autoRetained.count("moda.esp") == 1);
    bool baseline = false;
    for (const auto& is : again.validation()->issues)
        baseline |= is.category == "Archive Priority" && is.message.find("1 archives in the INI list were added") == 0;
    CHECK(baseline);

    // Every generated file deleted and a fresh database: the oldest backup of Fallout4Custom.ini (made
    // before the first change) still shows that ModA's archive was added since.
    auto fresh = cfg;
    fresh.databasePath = root / "fresh.sqlite";
    Pipeline clean(fresh);
    clean.scan();
    bool restored = false;
    for (const auto& ar : clean.session().assets.archives)
        if (ar.name == "ModA - Main.ba2")
            restored = ar.owner == clean.session().findPlugin("ModA.esp")->index;
    CHECK(restored);
    clean.analyse();
    CHECK(clean.compile());
    CHECK(!clean.compiledOutput()->isCompiled(clean.session().findPlugin("ModA.esp")->index));
}

TEST(weapon_sounds_at_unaligned_offsets_are_rewritten)
{
    auto root = buildInstall("weaponsounds");
    std::vector<uint8_t> dnam(136, 0);
    storeLE<uint32_t>(dnam.data(), 0x00000900);       // ammo (base game)
    storeLE<uint32_t>(dnam.data() + 73, 0x01000800);  // attack sound: this mod's own descriptor
    storeLE<uint32_t>(dnam.data() + 93, 0x01000800);  // equip sound
    writePlugin(root / "Game" / "Data" / "ModW.esp", {"Fallout4.esm"},
                {record("SNDR", 0x01000800, {zs("EDID", "ModW_Fire"), zs("ANAM", "Weapons\\ModW\\Fire.wav")}),
                 record("WEAP", 0x01000801, {zs("EDID", "ModW_Rifle"), raw("DNAM", dnam)})});
    writeFile(root / "plugins.txt", "*ModA.esp\n*ModB.esp\n*ModC.esp\n*ModW.esp\n");
    auto cfg = configFor(root);
    cfg.databasePath.clear();
    Pipeline p(cfg);
    p.scan();
    p.analyse();
    CHECK(p.compile());
    CHECK_EQ(p.validation()->errors, uint64_t(0));
    OutputSet out(p.exportOutputs().pluginFiles);
    const auto* rifle = out.byEditorId("ModW_Rifle");
    const auto* sound = out.byEditorId("ModW_Fire");
    CHECK(rifle != nullptr && sound != nullptr);
    const auto& d = rifle->record.find(Signature("DNAM"))->data;
    CHECK(out.resolve(*rifle, loadLE<uint32_t>(d.data() + 73)) == out.identity(*sound));
    CHECK(out.resolve(*rifle, loadLE<uint32_t>(d.data() + 93)) == out.identity(*sound));
    CHECK(out.resolve(*rifle, loadLE<uint32_t>(d.data())) == std::make_pair(std::string("Fallout4.esm"), 0x900u));
}

TEST(unaligned_undescribed_formid_is_caught)
{
    auto root = buildInstall("unaligned");
    auto data = root / "Game" / "Data";
    writePlugin(data / "ModE.esp", {"Fallout4.esm"}, {record("NOCM", 0x01000800, {zs("EDID", "ModETopic")})});
    // ModC's cell at an odd offset of a subrecord the definitions do not describe.
    std::vector<uint8_t> bytes(10, 0);
    storeLE<uint32_t>(bytes.data() + 3, 0x02000800);
    writePlugin(data / "ModG.esp", {"Fallout4.esm", "ModE.esp", "ModC.esp"},
                {record("GLOB", 0x03000800, {zs("EDID", "ModG_Global"), raw("FNAM", {'f'}), u32("FLTV", 0),
                                              raw("UNKN", bytes)})});
    writeFile(root / "plugins.txt", "*ModA.esp\n*ModB.esp\n*ModC.esp\n*ModE.esp\n*ModG.esp\n");
    auto cfg = configFor(root);
    cfg.databasePath.clear();
    Pipeline p(cfg);
    p.scan();
    p.analyse();
    CHECK(p.compile());
    // Copying the bytes unchanged would point at the wrong plugin, so ModG stays out.
    CHECK(p.session().autoRetained.count("modg.esp") == 1);
    auto check = p.checkDefinitions({Signature("GLOB")});
    bool reported = false;
    for (const auto& is : check.report.issues)
        reported |= is.message.find("GLOB UNKN") != std::string::npos && is.message.find("+3") != std::string::npos;
    CHECK(reported);
}

TEST(archive_loaders_keep_archive_priority_in_mo2)
{
    auto root = tempDir("loaders");
    auto game = root / "Game";
    writePlugin(game / "Data" / "Fallout4.esm", {}, {record("KYWD", 0x800, {zs("EDID", "K")})}, ESM);
    auto inst = root / "MO2";
    writeFile(inst / "ModOrganizer.ini", "[General]\ngamePath=@ByteArray(" + pathToUtf8(game) +
                                             ")\nselected_profile=@ByteArray(Default)\n[Settings]\n");
    // ModStay (a cell: stays) loads first and ships the same texture as ModWeap (compiled).
    writeFile(inst / "profiles" / "Default" / "modlist.txt", "+ModWeap\n+ModStay\n");
    writeFile(inst / "profiles" / "Default" / "plugins.txt", "*ModStay.esp\n*ModWeap.esp\n");
    writePlugin(inst / "mods" / "ModStay" / "ModStay.esp", {"Fallout4.esm"},
                {record("NOCM", 0x01000800, {zs("EDID", "StayTopic")})});
    writeGeneralBa2(inst / "mods" / "ModStay" / "ModStay - Main.ba2", {{"textures\\gun.dds", std::vector<uint8_t>(32, 1)}},
                    false);
    writePlugin(inst / "mods" / "ModWeap" / "ModWeap.esp", {"Fallout4.esm"},
                {record("KYWD", 0x01000800, {zs("EDID", "WeapKeyword")})});
    writeGeneralBa2(inst / "mods" / "ModWeap" / "ModWeap - Main.ba2", {{"textures\\gun.dds", std::vector<uint8_t>(32, 2)}},
                    false);

    PipelineConfig cfg;
    cfg.install.kind = InstallKind::ModOrganizer2;
    cfg.install.mo2Path = inst;
    cfg.install.iniDirectory = root / "ini";
    cfg.databasePath = root / "db.sqlite";
    cfg.compile.outputCount = 10;
    {
        // The default output is the installable package, the same for MO2 as for Vortex: no archive
        // loaders; ModWeap's texture keeps winning as a loose copy instead.
        auto package = cfg;
        package.databasePath = root / "db0.sqlite";
        Pipeline p(package);
        p.scan();
        p.analyse();
        CHECK(p.compile());
        CHECK(p.compiledOutput()->archiveLoaders.empty());
        CHECK(p.compiledOutput()->isCompiled(p.session().findPlugin("ModWeap.esp")->index));
        auto result = p.exportOutputs();
        CHECK(result.directory.parent_path().parent_path() == game / "Multiplexer Output"); // <root>\<export>\Data
        CHECK_EQ(result.archiveWinnerFiles, size_t(1));
        CHECK(std::filesystem::exists(result.packageRoot / "Multiplexer Output.zip"));
        CHECK(std::filesystem::exists(result.packageRoot / "Multiplexer_DisablePlugins.txt"));
        CHECK(!std::filesystem::exists(result.directory / "Multiplexer_DisablePlugins.txt"));
        CHECK(result.recorderFolder.empty()); // the Diagnostic Recorder is off by default
        CHECK(!std::filesystem::exists(result.packageRoot / "Diagnostic Recorder"));
    }
    {
        // The Diagnostic Recorder: beside the package in the export's
        // folder, never in its Data folder; an export with it turned off has none.
        writeFile(root / "app" / "MultiplexerDiagnosticRecorder.dll", "MZ dll");
        auto recorder = cfg;
        recorder.databasePath = root / "db1.sqlite";
        recorder.diagnosticRecorder = true;
        recorder.diagnosticRecorderDll = root / "app" / "MultiplexerDiagnosticRecorder.dll";
        std::filesystem::path folder;
        {
            Pipeline p(recorder);
            p.scan();
            p.analyse();
            CHECK(p.compile());
            auto result = p.exportOutputs();
            folder = result.packageRoot / "Diagnostic Recorder";
            CHECK(result.recorderFolder == folder);
            CHECK(result.recorderProblem.empty());
            CHECK(std::filesystem::exists(folder / "Data" / "F4SE" / "Plugins" / "MultiplexerDiagnosticRecorder.dll"));
            CHECK(!std::filesystem::exists(folder / "Data" / "F4SE" / "Plugins" / "MultiplexerLoadMonitor.dll"));
            CHECK(std::filesystem::exists(folder / "Multiplexer Diagnostic Recorder.zip"));
            CHECK(std::filesystem::exists(folder / "Multiplexer Diagnostic Recorder - Install.txt"));
            CHECK(!std::filesystem::exists(result.directory / "F4SE"));
        }
        {
            auto missing = recorder;
            missing.diagnosticRecorderDll = root / "app" / "absent.dll";
            Pipeline p(missing);
            p.scan();
            p.analyse();
            CHECK(p.compile());
            auto result = p.exportOutputs();
            CHECK(result.recorderFolder.empty());
            CHECK(!result.recorderProblem.empty());
        }
        {
            auto off = recorder;
            off.diagnosticRecorder = false;
            Pipeline p(off);
            p.scan();
            p.analyse();
            CHECK(p.compile());
            auto result = p.exportOutputs();
            CHECK(!std::filesystem::exists(result.packageRoot / "Diagnostic Recorder"));
            CHECK(std::filesystem::exists(folder)); // an earlier export is never changed
        }
    }
    // Archive loaders: only with the output folder set to a mod inside MO2's mods folder (every export
    // is then a mod of its own there).
    cfg.exportOptions.outputDirectory = inst / "mods" / "Fallout 4 Multiplexer Output";
    std::string exportMod;
    {
        // The Diagnostic Recorder is still a zip, outside MO2's mods folder (the game folder's Multiplexer
        // Output here), while the archive loader stays in the exported mod. The Load Monitor beside the
        // application is never packaged: it is a mod of its own.
        writeFile(root / "app" / "MultiplexerLoadMonitor.dll", "MZ dll");
        auto helpers = cfg;
        helpers.diagnosticRecorder = true;
        helpers.diagnosticRecorderDll = root / "app" / "MultiplexerDiagnosticRecorder.dll";
        Pipeline p(helpers);
        p.scan();
        p.analyse();
        CHECK(p.compile());
        const auto* c = p.compiledOutput();
        auto weap = p.session().findPlugin("ModWeap.esp")->index;
        CHECK(c->isCompiled(weap));
        CHECK(c->hasArchiveLoader(weap));
        CHECK(c->archivesToRegister.empty());          // nothing for the INI
        CHECK(p.archivePriorityChanges().empty());     // ModWeap's texture keeps winning
        auto result = p.exportOutputs();
        exportMod = pathToUtf8(result.packageRoot.filename());
        CHECK(output::isRunName(exportMod));
        CHECK_EQ(result.packageRoot.parent_path(), inst / "mods");
        CHECK_EQ(result.archiveLoaders.size(), size_t(1));
        auto header = readPluginHeader(result.archiveLoaders.at(0));
        CHECK(header.record.flags & RecordFlags::Light);
        CHECK_EQ(header.author, std::string(kGeneratorAuthor));
        CHECK(header.masters.empty());
        std::ifstream proposed(result.pluginsTxt);
        std::string text((std::istreambuf_iterator<char>(proposed)), std::istreambuf_iterator<char>());
        CHECK(text.find("*ModWeap.esp") != std::string::npos); // stays enabled: it is the loader now
        const auto helpersFolder = game / "Multiplexer Output" / "Diagnostic Recorder";
        CHECK_EQ(result.recorderFolder, helpersFolder);
        CHECK(std::filesystem::exists(helpersFolder / "Multiplexer Diagnostic Recorder.zip"));
        CHECK(!std::filesystem::exists(helpersFolder / "Data" / "F4SE" / "Plugins" / "MultiplexerLoadMonitor.dll"));
        for (const char* name : {"Diagnostic Recorder", "Load Monitor"})
            CHECK(!std::filesystem::exists(result.packageRoot / name));
        CHECK(!std::filesystem::exists(result.directory / "F4SE" / "Plugins" / "MultiplexerLoadMonitor.dll"));
        CHECK(!std::filesystem::exists(result.directory / "F4SE" / "Plugins" / "MultiplexerDiagnosticRecorder.dll"));
        CHECK(std::filesystem::exists(result.archiveLoaders.at(0))); // part of the build: in the mod
        CHECK(result.archiveLoaders.at(0).parent_path() == result.directory);
    }

    // An output folder typed by hand with different letter case still counts as an MO2 mod.
    {
        auto typed = cfg;
        typed.databasePath = root / "db2.sqlite";
        typed.exportOptions.outputDirectory = inst / "MODS" / "Fallout 4 Multiplexer Output";
        Pipeline q(typed);
        q.scan();
        q.analyse();
        CHECK(q.compile());
        CHECK(q.compiledOutput()->hasArchiveLoader(q.session().findPlugin("ModWeap.esp")->index));
    }
    // Outside the mods folder: no loaders, and validation says why.
    {
        auto outside = cfg;
        outside.databasePath = root / "db3.sqlite";
        outside.exportOptions.outputDirectory = root / "Elsewhere";
        outside.keepArchivePriority = false; // compile it, to see why no loader is used
        Pipeline q(outside);
        q.scan();
        q.analyse();
        CHECK(q.compile());
        CHECK(q.compiledOutput()->archiveLoaders.empty());
        bool explained = false;
        for (const auto& is : q.validation()->issues)
            explained |= is.category == "Archive Loaders" &&
                         is.message.find("archive loaders are only written when the output folder is a mod inside") !=
                             std::string::npos;
        CHECK(explained);
    }

    // After switching over: the output mod wins in MO2 and ModWeap.esp is the loader. A rescan
    // still reads the original underneath and does not treat the outputs as sources.
    writeFile(inst / "profiles" / "Default" / "modlist.txt", "+" + exportMod + "\n+ModWeap\n+ModStay\n");
    writeFile(inst / "profiles" / "Default" / "plugins.txt", "*ModStay.esp\n*ModWeap.esp\n*Dummy_Plugin_01.esp\n");
    Pipeline p(cfg);
    p.scan();
    const auto* weap = p.session().findPlugin("ModWeap.esp");
    CHECK(weap->behindLoader);
    CHECK_EQ(weap->sourceMod, std::string("ModWeap"));
    CHECK(weap->active);
    CHECK_EQ(weap->recordCount, 1u); // the original's record, not the empty loader
    CHECK(p.session().findPlugin("Dummy_Plugin_01.esp")->generated);
    CHECK(!p.session().findPlugin("Dummy_Plugin_01.esp")->active);
    p.analyse();
    CHECK(p.compile());
    CHECK(p.compiledOutput()->isCompiled(weap->index));
}

TEST(rescan_after_switching_over_reads_the_original_load_order)
{
    auto root = buildInstall("switched");
    auto cfg = configFor(root);
    cfg.exportOptions.outputDirectory = root / "Game" / "Data"; // outputs visible to later scans
    std::vector<std::string> compiled;
    {
        Pipeline p(cfg);
        p.scan();
        p.analyse();
        CHECK(p.compile());
        for (auto pi : p.compiledOutput()->compiledPlugins)
            compiled.push_back(p.session().plugins[pi].name);
        auto result = p.exportOutputs();
        // Switch over: the proposed plugins.txt disables compiled plugins and enables the outputs.
        std::filesystem::copy_file(result.pluginsTxt, root / "plugins.txt", std::filesystem::copy_options::overwrite_existing);
    }
    CHECK(!compiled.empty());
    Pipeline p(cfg);
    p.scan();
    for (const auto& name : compiled) {
        const auto* pl = p.session().findPlugin(name);
        CHECK(pl->active);      // still a source, in its recorded position
        CHECK(pl->reactivated);
    }
    for (const auto& pl : p.session().plugins)
        if (pl.name.rfind("Dummy_Plugin_", 0) == 0) {
            CHECK(pl.generated);
            CHECK(!pl.active);
        }
    // Nothing changed since the build, so nothing needs rebuilding.
    CHECK(p.changes().status != BuildStatus::RequiresRebuild);
}

// The database is not the only record of what a build compiled: an earlier build's outputs in the load
// order are matched with the list installed with them (Multiplexer_CompiledPlugins.txt), the export
// folders (also those written before that list existed), and an output nothing accounts for stops the
// compilation instead of leaving its switched-off plugins out.
TEST(earlier_builds_switched_off_plugins_stay_sources_without_the_database)
{
    namespace fs = std::filesystem;
    auto root = buildInstall("earlierbuilds");
    auto cfg = configFor(root);
    std::vector<std::string> compiled;
    fs::path runData;
    {
        Pipeline p(cfg);
        p.scan();
        p.analyse();
        CHECK(p.compile());
        for (auto pi : p.compiledOutput()->compiledPlugins)
            compiled.push_back(p.session().plugins[pi].name);
        auto result = p.exportOutputs();
        runData = result.directory;
        CHECK(fs::exists(runData / earlier::kCompiledListFile));
        auto list = earlier::readCompiledList(runData / earlier::kCompiledListFile);
        CHECK(list.has_value());
        CHECK_EQ(list->compiled.size(), compiled.size());
        CHECK(!list->outputs.empty());
        // Installed by hand (the package's Data folder copied into the game's), switched over.
        for (const auto& e : fs::directory_iterator(runData))
            if (e.is_regular_file())
                fs::copy_file(e.path(), root / "Game" / "Data" / e.path().filename(), fs::copy_options::overwrite_existing);
        fs::copy_file(result.pluginsTxt, root / "plugins.txt", fs::copy_options::overwrite_existing);
    }
    CHECK(!compiled.empty());
    auto checkSources = [&](Pipeline& p, const std::string& from) {
        p.scan();
        for (const auto& name : compiled) {
            const auto* pl = p.session().findPlugin(name);
            CHECK(pl && pl->active && pl->reactivated);
        }
        CHECK_EQ(p.session().earlierBuilds.size(), size_t(1));
        const auto& b = p.session().earlierBuilds.front();
        CHECK(b.active);
        CHECK(b.known());
        CHECK(b.source.find(from) != std::string::npos);
        CHECK_EQ(b.switchedOff.size(), compiled.size());
        p.analyse();
        CHECK(p.compile());
        bool reported = false;
        for (const auto& is : p.validation()->issues)
            reported |= is.category == "Earlier Build" && is.severity == Severity::Info &&
                        is.message.find("are read as sources") != std::string::npos;
        CHECK(reported);
    };
    // The database is gone: the list installed with the outputs says what they compiled.
    {
        auto c = cfg;
        c.databasePath = root / "fresh1.sqlite";
        Pipeline p(c);
        checkSources(p, earlier::kCompiledListFile);
    }
    // An export written before the list existed: its Multiplexer_DisablePlugins.txt and Data folder.
    fs::remove(root / "Game" / "Data" / earlier::kCompiledListFile);
    fs::remove(runData / earlier::kCompiledListFile);
    {
        auto c = cfg;
        c.databasePath = root / "fresh2.sqlite";
        Pipeline p(c);
        checkSources(p, "Multiplexer_DisablePlugins.txt");
    }
    // Nothing records what the installed output compiled: compiling stops instead of leaving them out.
    fs::remove_all(root / "Output");
    {
        auto c = cfg;
        c.databasePath = root / "fresh3.sqlite";
        Pipeline p(c);
        p.scan();
        CHECK_EQ(p.session().earlierBuilds.size(), size_t(1));
        CHECK(!p.session().earlierBuilds.front().known());
        p.analyse();
        CHECK(!p.compile());
        bool blocked = false;
        for (const auto& is : p.validation()->issues)
            blocked |= is.category == "Earlier Build" && is.severity == Severity::Error &&
                       is.message.find("list of plugins it compiled was not found") != std::string::npos;
        CHECK(blocked);
        // A stopped build is not exported: its reports go beside the results database instead.
        const auto stopped = Pipeline::stoppedReportsDirectory(c);
        CHECK_EQ(stopped, root / "Stopped Build Reports");
        CHECK(fs::exists(stopped / "Multiplexer Report.txt"));
    }
}

// Data\<plugin>.ini of a compiled plugin: its settings go into the last output's INI. ModA's INI sets
// [Display] fFoo=1. Alone, or with a later plugin that stays (ModC, excluded) setting the same value, ModA
// compiles and the output's INI carries it; with ModC setting another value, ModA stays (its setting
// would end with another value, as the outputs load last).
TEST(plugin_inis_are_carried_into_the_output)
{
    for (const char* other : {"", "1", "2"}) {
        auto root = buildInstall(std::string("pluginini") + (*other ? other : "none"));
        auto data = root / "Game" / "Data";
        writeFile(data / "ModA.ini", "[Display]\nfFoo=1\n; comment\n[General]\nbBar=0\n");
        auto cfg = configFor(root);
        if (*other) {
            writeFile(data / "ModC.ini", std::string("[display]\nFFOO=") + other + "\n");
            cfg.analysis.excludedPlugins = {"ModC.esp"};
        }
        Pipeline p(cfg);
        p.scan();
        p.analyse();
        CHECK(p.compile());
        const auto& s = p.session();
        const auto* a = s.findPlugin("ModA.esp");
        const bool compiles = std::string(other) != "2";
        CHECK_EQ(p.compiledOutput()->isCompiled(a->index), compiles);
        if (!compiles) {
            bool why = false;
            for (const auto& r : a->reasons)
                why |= r.find("Plugin INI") != std::string::npos && r.find("ModC.esp") != std::string::npos;
            CHECK(why);
            continue;
        }
        auto result = p.exportOutputs();
        std::string last;
        for (const auto& op : p.compiledOutput()->outputs)
            if (!op.records.empty() && !op.patch)
                last = op.name.substr(0, op.name.size() - 4);
        std::ifstream in(result.directory / (last + ".ini"), std::ios::binary);
        const std::string ini((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        CHECK(ini.find("[Display]\nfFoo=1") != std::string::npos);
        CHECK(ini.find("[General]\nbBar=0") != std::string::npos);
        CHECK(ini.find("From ModA.ini") != std::string::npos);
    }
}

// The advanced switch for new quests, dialogue and NPCs. ModQ adds a quest; ModQ2 overrides it. On (the
// default) both compile. Off: ModQ stays in the load order with the reason; ModQ2 (an override) still
// compiles; the setting is part of what a build is checked against.
TEST(new_quests_and_npcs_follow_their_switch)
{
    auto root = buildInstall("newquests");
    auto data = root / "Game" / "Data";
    writePlugin(data / "ModQ.esp", {"Fallout4.esm"}, {record("QUST", 0x01000800, {zs("EDID", "ModQ_Quest")})});
    writePlugin(data / "ModQ2.esp", {"Fallout4.esm", "ModQ.esp"},
                {record("QUST", 0x01000800, {zs("EDID", "ModQ_QuestChanged")})});
    writeFile(root / "plugins.txt", "*ModA.esp\n*ModB.esp\n*ModC.esp\n*ModQ.esp\n*ModQ2.esp\n");
    auto cfg = configFor(root);
    CHECK(cfg.compile.compileNewQuestsAndNpcs); // on by default
    const auto on = ChangeDetector::settingsHash(cfg.compile, {}, "x", {});
    for (bool enabled : {true, false}) {
        cfg.compile.compileNewQuestsAndNpcs = enabled;
        Pipeline p(cfg);
        p.scan();
        p.analyse();
        CHECK(p.compile());
        const auto& s = p.session();
        const auto* q = s.findPlugin("ModQ.esp");
        CHECK_EQ(p.compiledOutput()->isCompiled(q->index), enabled);
        CHECK(p.compiledOutput()->isCompiled(s.findPlugin("ModQ2.esp")->index));
        bool why = false;
        for (const auto& r : q->reasons)
            why |= r.find("Adds new quests, dialogue or NPCs: QUST (1)") != std::string::npos;
        CHECK_EQ(why, !enabled);
    }
    CHECK(ChangeDetector::settingsHash(cfg.compile, {}, "x", {}) != on);
}

// Compiling only the plugins the user chooses. Only ModA: it stays anyway, because ModB (not chosen, so in
// the load order) lists it as a master. ModA and ModB: both compile, ModC (not chosen) stays, with its
// reason. The choice is part of the settings a build is checked against.
TEST(only_chosen_plugins_are_compiled)
{
    auto root = buildInstall("onlychosen");
    auto cfg = configFor(root);
    cfg.analysis.onlySelected = true;
    auto hashOf = [&](const PipelineConfig& c) {
        return ChangeDetector::settingsHash(c.compile, c.analysis.selectionKey(), "x", {});
    };
    {
        cfg.analysis.selectedPlugins = {"ModA.esp"};
        Pipeline p(cfg);
        p.scan();
        p.analyse();
        const auto& s = p.session();
        const auto* a = s.findPlugin("ModA.esp");
        CHECK(a->eligibility != Eligibility::Eligible);
        bool why = false;
        for (const auto& r : a->reasons)
            why |= r.find("Required as a master by ModB.esp") != std::string::npos;
        CHECK(why);
        CHECK(s.findPlugin("ModB.esp")->eligibility == Eligibility::Retained);
    }
    const auto onlyA = hashOf(cfg);
    cfg.analysis.selectedPlugins = {"ModA.esp", "ModB.esp"};
    CHECK(hashOf(cfg) != onlyA);
    Pipeline p(cfg);
    p.scan();
    p.analyse();
    const auto& s = p.session();
    CHECK(p.compile());
    CHECK(p.compiledOutput()->isCompiled(s.findPlugin("ModA.esp")->index));
    CHECK(p.compiledOutput()->isCompiled(s.findPlugin("ModB.esp")->index));
    const auto* c = s.findPlugin("ModC.esp");
    CHECK(!p.compiledOutput()->isCompiled(c->index));
    bool notChosen = false;
    for (const auto& r : c->reasons)
        notChosen |= r.find("Not chosen for compilation") != std::string::npos;
    CHECK(notChosen || c->eligibility != Eligibility::Retained);
}

// Save-safe rebuilds. Build 1 (light outputs, form lists in output 1, keywords in output 3) is switched
// over. ModG's form list then gains a new keyword of its own: the keyword goes beside the list (output 1)
// instead of moving the list to output 3, and the outputs stay light although the setting is now off.
// Build 3 has fewer outputs, so records of the build in use would get other FormIDs: it stops, until
// accepted for that build.
// A new output is made light only with room to grow: it keeps its light or full state on rebuilds, so one
// made light while nearly full would have to go full (new FormIDs) when a mod update adds a few records.
TEST(new_light_outputs_leave_room_to_grow)
{
    auto root = buildInstall("lightroom");
    auto data = root / "Game" / "Data";
    auto keywords = [](uint32_t n) {
        std::vector<Record> out;
        for (uint32_t i = 0; i < n; ++i)
            out.push_back(record("KYWD", 0x01000800 + i, {zs("EDID", "ModK_Keyword" + std::to_string(i))}));
        return out;
    };
    writePlugin(data / "ModK.esp", {"Fallout4.esm"}, keywords(1900)); // fits 2,048, but with fewer than 200 free
    writeFile(root / "plugins.txt", "*ModK.esp\n");
    auto cfg = configFor(root);
    cfg.databasePath.clear();
    cfg.compile.outputCount = 1;
    cfg.compile.lightOutputsWhenPossible = true;
    auto lightOf = [&](const PipelineConfig& c, bool* noted) {
        Pipeline p(c);
        p.scan();
        p.analyse();
        CHECK(p.compile());
        bool light = false;
        for (const auto& op : p.compiledOutput()->outputs)
            if (!op.records.empty() && !op.patch)
                light = op.light;
        if (noted) {
            *noted = false;
            for (const auto& is : p.validation()->issues)
                *noted = *noted || is.category == "Light Outputs";
        }
        return light;
    };
    bool noted = false;
    CHECK(!lightOf(cfg, &noted));
    CHECK(noted); // said why
    auto none = cfg;
    none.compile.lightHeadroom = 0;
    CHECK(lightOf(none, &noted));
    CHECK(!noted);
    writePlugin(data / "ModK.esp", {"Fallout4.esm"}, keywords(1800)); // 248 free
    CHECK(lightOf(cfg, &noted));
    CHECK(!noted);
}

// Records one plugin name in a script finds (a constant such as GetPluginName(), or one name kept in a
// variable) must be in one output: the rewritten name points at one plugin. The owner's ghoulification,
// MUTATION and REPUTATION stayed out because their lookups landed in Dummy_Plugin_02 and Dummy_Plugin_04.
// Here allocation rules would split ModK's keyword and form list; grouped, both go to the later output.
TEST(lookups_through_one_name_share_an_output)
{
    auto root = buildInstall("sameoutput");
    auto data = root / "Game" / "Data";
    writePlugin(data / "ModK.esp", {"Fallout4.esm"},
                {record("KYWD", 0x01000800, {zs("EDID", "ModK_Keyword")}),
                 record("FLST", 0x01000801, {zs("EDID", "ModK_Item"), u32("LNAM", 0x00000800)})});
    writeFile(root / "plugins.txt", "*ModA.esp\n*ModB.esp\n*ModC.esp\n*ModK.esp\n");
    auto cfg = configFor(root);
    cfg.compile.outputCount = 3;
    cfg.compile.strategy = AllocationStrategy::UserDefined;
    cfg.compile.rules = {{"KYWD", 1}, {"FLST", 2}};
    auto outputsOf = [&](bool grouped) {
        Pipeline p(cfg);
        p.scan();
        auto& s = p.session();
        const auto k = s.findPlugin("ModK.esp")->index;
        // What the reference scan records for two lookups through one constant (GetPluginName()).
        for (uint32_t id : {0x800u, 0x801u}) {
            PluginReference r;
            r.plugin = k;
            r.assetPath = "scripts\\modk\\program.pex";
            r.format = "PEX";
            r.cls = ReferenceClass::Rewritable;
            r.hasFormId = true;
            r.formId = id;
            r.text = "ModK:Program.GetPluginName";
            r.context = "Game.GetFormFromFile(" + formatFormId(id) + ") through the constant";
            s.nameReferences.push_back(r);
        }
        const auto groups = AutoMerger::sameOutputGroups(s);
        CHECK_EQ(groups.size(), size_t(1));
        CHECK(!groups.empty() && groups[0].size() == 2);
        // Only the grouping is under test: without a script to rewrite, the references go again (they would
        // keep ModK out with the Auto-Merger off) and the groups are given as the pipeline gives them.
        s.nameReferences.resize(s.nameReferences.size() - 2);
        p.analyse();
        if (grouped)
            for (const auto& g : groups) {
                auto& keys = p.config().compile.sameOutputGroups.emplace_back();
                for (const auto& key : g)
                    keys.push_back(key.packed());
            }
        CHECK(p.compile());
        std::map<std::string, std::string> where;
        for (const auto& m : p.compiledOutput()->mappings)
            where[m.editorId] = m.outputPlugin;
        return where;
    };
    // Without the Auto-Merger's groups the rules split them; with them both are in the later output.
    auto split = outputsOf(false);
    CHECK(split["ModK_Keyword"] != split["ModK_Item"]);
    auto together = outputsOf(true);
    CHECK_EQ(together["ModK_Keyword"], together["ModK_Item"]);
    CHECK_EQ(together["ModK_Item"], split["ModK_Item"]);
}

// A save can hold the FormID of a record whose mod has left the build: no other record gets it, in any later build,
// and the record gets it back when its mod returns.
TEST(formids_of_removed_records_are_not_given_to_others)
{
    namespace fs = std::filesystem;
    auto root = buildInstall("freedids");
    auto data = root / "Game" / "Data";
    std::map<std::string, uint32_t> keywords = {{"ModX", 1}, {"ModY", 1}, {"ModZ", 1}}; // how many each mod has
    auto install = [&](const std::string& mod, uint32_t count) {
        std::vector<Record> records;
        for (uint32_t i = 0; i < count; ++i)
            records.push_back(record("KYWD", 0x01000800 + i, {zs("EDID", mod + "_Keyword" + std::to_string(i))}));
        writePlugin(data / (mod + ".esp"), {"Fallout4.esm"}, records);
    };
    auto cfg = configFor(root);
    cfg.exportOptions.outputDirectory = data; // installed: the next build reads its FormID map
    cfg.compile.outputCount = 1;
    std::string map;
    size_t reused = 0;
    auto build = [&](const std::vector<std::string>& mods) { // editor ID -> object ID
        std::string list = "*ModA.esp\n*ModB.esp\n*ModC.esp\n";
        for (const auto& [m, count] : keywords)
            fs::remove(data / (m + ".esp")); // a compiled plugin only switched off is still read
        for (const auto& m : mods) {
            install(m, keywords.at(m));
            list += "*" + m + ".esp\n";
        }
        writeFile(root / "plugins.txt", list);
        Pipeline p(cfg);
        p.scan();
        p.analyse();
        CHECK(p.compile());
        const auto& c = *p.compiledOutput();
        std::map<std::string, uint32_t> ids;
        for (const auto& m : c.mappings)
            ids[m.editorId] = m.objectId;
        std::set<uint32_t> distinct;
        for (const auto& [name, id] : ids)
            distinct.insert(id);
        CHECK_EQ(distinct.size(), ids.size());
        reused = 0;
        for (const auto& is : c.issues)
            reused += is.category == "FormID Stability" && is.message.find("few FormIDs left") != std::string::npos;
        map = slurp(p.exportOutputs().formMap);
        return ids;
    };
    const auto first = build({"ModX"});
    const uint32_t x = first.at("ModX_Keyword0");
    CHECK(map.find("#kept") == std::string::npos);

    const auto second = build({"ModY"});
    const uint32_t y = second.at("ModY_Keyword0");
    CHECK(y != x);
    CHECK_EQ(second.at("ModA_Gun"), first.at("ModA_Gun"));
    CHECK(map.find("#kept\tModX.esp\t000800\t") != std::string::npos);
    // Only the next build reads those lines.
    writeFile(root / "map.tsv", map);
    for (const auto& m : CompilationEngine::readFormMap(root / "map.tsv"))
        CHECK(m.sourcePlugin != "ModX.esp");

    // Still so two builds later, and a build with nothing changed writes the same map.
    const std::string before = map;
    CHECK(build({"ModY"}) == second);
    CHECK_EQ(map, before);
    const uint32_t z = build({"ModY", "ModZ"}).at("ModZ_Keyword0");
    CHECK(z != x && z != y);

    const auto back = build({"ModX", "ModY", "ModZ"});
    CHECK_EQ(back.at("ModX_Keyword0"), x);
    CHECK_EQ(back.at("ModY_Keyword0"), y);
    CHECK_EQ(back.at("ModZ_Keyword0"), z);
    CHECK(map.find("#kept") == std::string::npos);

    // A light output has 2,048: when no others are left, they are given out again, and the report says so.
    for (const auto& entry : fs::directory_iterator(data))
        if (entry.path().filename().string().rfind("Dummy_Plugin_", 0) == 0 ||
            entry.path().filename().string().rfind("Multiplexer_", 0) == 0)
            fs::remove_all(entry.path());
    cfg.compile.lightOutputsWhenPossible = true;
    cfg.compile.lightHeadroom = 0;
    keywords = {{"ModX", 2000}, {"ModY", 100}};
    build({"ModX"});
    CHECK_EQ(reused, size_t(0));
    const auto full = build({"ModY"});
    CHECK_EQ(reused, size_t(1));
    for (const auto& [name, id] : full)
        CHECK(id >= 0x800 && id <= 0xFFF);
}

// Mods added, removed, updated and moved between outputs at random, build after build: a FormID never changes the
// record it names, and every reference in the written plugins is to the record it was made for.
TEST(random_builds_never_give_a_formid_to_another_record)
{
    namespace fs = std::filesystem;
    using Place = std::pair<std::string, uint32_t>; // plugin, object ID
    for (unsigned seed = 1; seed <= 6; ++seed) {
        std::mt19937 rng(seed);
        auto pick = [&](unsigned n) { return static_cast<unsigned>(rng() % n); };
        auto root = buildInstall("randombuilds" + std::to_string(seed));
        auto data = root / "Game" / "Data";
        auto cfg = configFor(root);
        cfg.exportOptions.outputDirectory = data; // installed
        cfg.exportOptions.writeZip = false;
        cfg.compile.acceptFormIdChanges = true;
        cfg.compile.outputCount = 1 + static_cast<int>(pick(4));
        cfg.compile.lightOutputsWhenPossible = pick(2) == 0;
        cfg.compile.esmOutputs = pick(2) == 0;
        cfg.compile.strategy = AllocationStrategy::UserDefined;
        struct Mod {
            std::string file;
            bool esm = false, installed = true;
            std::map<uint32_t, bool> records; // object ID -> a form list of the keywords and lists before it
        };
        std::vector<Mod> mods(7);
        for (size_t m = 0; m < mods.size(); ++m) {
            mods[m].esm = pick(3) == 0;
            mods[m].installed = pick(3) != 0;
            mods[m].file = "Rnd" + std::to_string(m) + (mods[m].esm ? ".esm" : ".esp");
            for (uint32_t i = 0, n = 3 + pick(20); i < n; ++i)
                mods[m].records[0x800 + i] = i && pick(2);
            cfg.compile.rules.push_back({mods[m].file, 1 + static_cast<int>(pick(4))});
        }
        auto editorId = [](const Mod& mod, uint32_t id) { return mod.file + "_" + std::to_string(id); };
        auto listed = [](const Mod& mod, uint32_t id) { // the record a form list names
            const auto at = static_cast<size_t>(std::distance(mod.records.begin(), mod.records.find(id)));
            return std::next(mod.records.begin(), static_cast<std::ptrdiff_t>(id * 7 % at))->first;
        };
        std::map<Place, Place> owner; // in an output -> in its mod
        for (int round = 0; round < 6; ++round) {
            std::string masters, others;
            for (const auto& mod : mods) {
                fs::remove(data / mod.file);
                if (!mod.installed)
                    continue;
                std::vector<Record> records;
                for (const auto& [id, list] : mod.records) {
                    std::vector<Subrecord> subs{zs("EDID", editorId(mod, id))};
                    if (list)
                        subs.push_back(u32("LNAM", 0x01000000 | listed(mod, id)));
                    records.push_back(record(list ? "FLST" : "KYWD", 0x01000000 | id, subs));
                }
                writePlugin(data / mod.file, {"Fallout4.esm"}, records, mod.esm ? ESM : 0);
                (mod.esm ? masters : others) += "*" + mod.file + "\n";
            }
            writeFile(root / "plugins.txt", masters + others + "*ModA.esp\n*ModB.esp\n*ModC.esp\n");
            Pipeline p(cfg);
            p.scan();
            p.analyse();
            CHECK(p.compile());
            std::map<Place, Place> now; // in its mod -> in an output
            for (const auto& m : p.compiledOutput()->mappings) {
                const Place at{m.outputPlugin, m.objectId}, source{m.sourcePlugin, m.sourceObjectId};
                CHECK(owner.emplace(at, source).first->second == source);
                now[source] = at;
            }
            OutputSet out(p.exportOutputs().pluginFiles);
            CHECK_EQ(p.validation()->errors, uint64_t(0));
            for (const auto& mod : mods)
                for (const auto& [id, list] : mod.records) {
                    if (!mod.installed)
                        continue;
                    const auto* written = out.byEditorId(editorId(mod, id));
                    CHECK(written != nullptr);
                    CHECK(out.identity(*written) == now.at({mod.file, id}));
                    if (list)
                        CHECK(out.resolve(*written, loadLE<uint32_t>(written->record.find(Signature("LNAM"))->data.data())) ==
                              now.at({mod.file, listed(mod, id)}));
                }
            for (auto& mod : mods) { // the next round's changes
                if (pick(4) == 0)
                    mod.installed = !mod.installed;
                if (pick(3) == 0)
                    mod.records[mod.records.rbegin()->first + 1] = pick(2);
                if (pick(4) == 0)
                    mod.records.erase(std::prev(mod.records.end()));
            }
            if (pick(4) == 0)
                cfg.compile.outputCount = 1 + static_cast<int>(pick(4));
        }
    }
}

TEST(rebuilds_keep_the_formids_of_the_build_in_use)
{
    namespace fs = std::filesystem;
    auto root = buildInstall("saferebuild");
    auto data = root / "Game" / "Data";
    writePlugin(data / "ModG.esp", {"Fallout4.esm"},
                {record("FLST", 0x01000800, {zs("EDID", "ModG_List"), u32("LNAM", 0x00000800)})});
    writeFile(root / "plugins.txt", "*ModA.esp\n*ModB.esp\n*ModC.esp\n*ModG.esp\n");
    auto cfg = configFor(root);
    cfg.exportOptions.outputDirectory = data; // installed: the next scans see the outputs
    cfg.compile.outputCount = 3;
    cfg.compile.strategy = AllocationStrategy::UserDefined;
    cfg.compile.rules = {{"FLST", 1}, {"KYWD", 3}};
    cfg.compile.lightOutputsWhenPossible = true;
    std::string listOutput;
    {
        Pipeline p(cfg);
        p.scan();
        p.analyse();
        const bool ok1 = p.compile();
        if (!ok1)
            for (const auto& is : p.validation()->issues)
                if (is.severity == Severity::Error)
                    std::printf("ERR %s: %s\n", is.category.c_str(), is.message.c_str());
        CHECK(ok1);
        for (const auto& m : p.compiledOutput()->mappings)
            if (m.editorId == "ModG_List")
                listOutput = m.outputPlugin;
        CHECK(!listOutput.empty());
        auto result = p.exportOutputs();
        fs::copy_file(result.pluginsTxt, root / "plugins.txt", fs::copy_options::overwrite_existing);
    }
    // ModG updated: its list now names a new keyword of its own.
    writePlugin(data / "ModG.esp", {"Fallout4.esm"},
                {record("FLST", 0x01000800, {zs("EDID", "ModG_List"), u32("LNAM", 0x00000800), u32("LNAM", 0x01000801)}),
                 record("KYWD", 0x01000801, {zs("EDID", "ModG_NewKeyword")})});
    auto second = cfg;
    second.compile.lightOutputsWhenPossible = false;
    {
        Pipeline p(second);
        p.scan();
        p.analyse();
        const bool ok2 = p.compile();
        if (!ok2)
            for (const auto& is : p.validation()->issues)
                if (is.severity != Severity::Info)
                    std::printf("ISSUE %s: %s\n", is.category.c_str(), is.message.c_str());
        CHECK(ok2); // nothing the build in use placed changes FormID
        std::string list, keyword;
        for (const auto& m : p.compiledOutput()->mappings) {
            if (m.editorId == "ModG_List")
                list = m.outputPlugin;
            if (m.editorId == "ModG_NewKeyword")
                keyword = m.outputPlugin;
        }
        CHECK_EQ(list, listOutput);
        CHECK_EQ(keyword, listOutput); // beside the list, not in output 3
        for (const auto& op : p.compiledOutput()->outputs)
            if (!op.records.empty() && !op.patch)
                CHECK(op.light); // as in build 1
        bool kept = false;
        for (const auto& is : p.compiledOutput()->issues)
            kept |= is.category == "FormID Stability" && is.severity == Severity::Info &&
                    is.message.find("stays light") != std::string::npos;
        CHECK(kept);
        for (const auto& e : p.compiledOutput()->records)
            CHECK(!e.formIdChanged);
        // Compared with build 1: the list keeps its FormID, the new keyword is new, nothing moves.
        const auto* cmp = p.comparison();
        CHECK(cmp != nullptr);
        if (cmp) {
            CHECK(cmp->kept >= 1);
            CHECK_EQ(cmp->added.size(), size_t(1));
            CHECK_EQ(cmp->added[0].editorId, std::string("ModG_NewKeyword"));
            CHECK(cmp->moved.empty() && cmp->renumbered.empty() && cmp->removed.empty());
            CHECK(cmp->newlyCompiled.empty() && cmp->returned.empty());
        }
        ReportContext ctx;
        ctx.session = &p.session();
        ctx.compiled = p.compiledOutput();
        ctx.comparison = cmp;
        CHECK(ReportGenerator::text(ReportKind::Compilation, ctx).find("Changes since the previous build") !=
              std::string::npos);
    }
    for (bool accept : {false, true}) {
        auto third = second;
        third.compile.outputCount = 1;
        third.compile.acceptFormIdChanges = accept;
        Pipeline p(third);
        p.scan();
        p.analyse();
        CHECK_EQ(p.compile(), accept);
        bool stopped = false;
        for (const auto& is : p.validation()->issues)
            stopped |= is.category == "FormID Stability" &&
                       is.severity == (accept ? Severity::Warning : Severity::Error) &&
                       is.message.find("previous build placed would get other FormIDs") != std::string::npos;
        CHECK(stopped);
        CHECK(!p.reusedCompile());
    }

    // Accepting after the compilation stopped keeps that compilation: the same result and findings as
    // compiling again with the acceptance, without compiling again.
    {
        auto third = second;
        third.compile.outputCount = 1;
        third.compile.acceptFormIdChanges = true;
        Pipeline fresh(third);
        fresh.scan();
        fresh.analyse();
        CHECK(fresh.compile());

        third.compile.acceptFormIdChanges = false;
        Pipeline p(third);
        p.scan();
        p.analyse();
        CHECK(!p.compile());
        const auto* before = &*p.compiledOutput();
        p.config().compile.acceptFormIdChanges = true;
        CHECK(p.compile());
        CHECK(p.reusedCompile());
        CHECK(&*p.compiledOutput() == before);
        const auto* a = p.validation();
        const auto* b = fresh.validation();
        CHECK_EQ(a->errors, b->errors);
        CHECK_EQ(a->warnings, b->warnings);
        CHECK_EQ(a->checks, b->checks);
        CHECK_EQ(a->passed, b->passed);
        auto findings = [](const ValidationReport* v) {
            std::vector<std::string> out;
            for (const auto& is : v->issues)
                out.push_back(std::to_string(int(is.severity)) + "|" + is.category + "|" + is.message);
            std::sort(out.begin(), out.end());
            return out;
        };
        CHECK(findings(a) == findings(b));
        CHECK_EQ(p.compiledOutput()->records.size(), fresh.compiledOutput()->records.size());
        CHECK_EQ(p.compiledOutput()->mappings.size(), fresh.compiledOutput()->mappings.size());
        // Anything else that shapes a compilation changed since: compiled again.
        Pipeline q(third);
        q.scan();
        q.analyse();
        CHECK(!q.compile());
        q.config().compile.acceptFormIdChanges = true;
        q.config().compile.lightOutputsWhenPossible = !q.config().compile.lightOutputsWhenPossible;
        q.compile();
        CHECK(!q.reusedCompile());
        // A patch plan choice too (the plan shapes what is compiled).
        Pipeline r(third);
        r.scan();
        r.analyse();
        CHECK(!r.compile());
        r.acceptAutomatic();
        r.config().compile.acceptFormIdChanges = true;
        r.compile();
        CHECK(!r.reusedCompile());
        // The kept compilation exports like any other (last: this install exports into its Data folder).
        CHECK(!p.exportOutputs().pluginFiles.empty());
    }
}

// Pin-back protection: after switching over, a new plugin that stays (excluded) needs a compiled plugin as a
// master. The build would return that plugin to the load order, which costs saves made with the last
// build its records: compiling stops and names it, until the user allows it back.
TEST(compiled_plugins_do_not_return_to_the_load_order_unasked)
{
    namespace fs = std::filesystem;
    auto root = buildInstall("pinback");
    auto cfg = configFor(root);
    cfg.exportOptions.outputDirectory = root / "Game" / "Data";
    std::string kept;
    {
        Pipeline p(cfg);
        p.scan();
        p.analyse();
        CHECK(p.compile());
        CHECK(!p.compiledOutput()->compiledPlugins.empty());
        kept = p.session().plugins[p.compiledOutput()->compiledPlugins.front()].name;
        auto result = p.exportOutputs();
        fs::copy_file(result.pluginsTxt, root / "plugins.txt", fs::copy_options::overwrite_existing);
    }
    writePlugin(root / "Game" / "Data" / "NewPatch.esp", {"Fallout4.esm", kept},
                {record("KYWD", 0x02000800, {zs("EDID", "NewPatchKeyword")})});
    {
        std::ifstream in(root / "plugins.txt");
        std::string txt((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        writeFile(root / "plugins.txt", txt + "*NewPatch.esp\n");
    }
    auto c = cfg;
    c.analysis.excludedPlugins = {"NewPatch.esp"};
    for (bool allow : {false, true}) {
        if (allow)
            c.compile.allowReturn = {kept};
        Pipeline p(c);
        p.scan();
        CHECK(p.session().findPlugin(kept)->reactivated);
        p.analyse();
        CHECK_EQ(p.compile(), allow);
        bool named = false;
        for (const auto& is : p.validation()->issues)
            if (is.category == "Returning Plugins" && is.plugin == kept) {
                named = true;
                CHECK(is.severity == (allow ? Severity::Warning : Severity::Error));
                CHECK(is.message.find("NewPatch.esp") != std::string::npos); // why: it needs it as a master
            }
        CHECK(named);
        CHECK(!p.compiledOutput()->isCompiled(p.session().findPlugin(kept)->index));
    }
}

TEST(plugins_an_earlier_build_compiled_and_this_one_keeps_must_be_enabled)
{
    namespace fs = std::filesystem;
    auto root = buildInstall("earlierkept");
    auto cfg = configFor(root);
    cfg.exportOptions.outputDirectory = root / "Game" / "Data";
    std::string kept;
    {
        Pipeline p(cfg);
        p.scan();
        p.analyse();
        CHECK(p.compile());
        CHECK(!p.compiledOutput()->compiledPlugins.empty());
        kept = p.session().plugins[p.compiledOutput()->compiledPlugins.front()].name;
        auto result = p.exportOutputs();
        fs::copy_file(result.pluginsTxt, root / "plugins.txt", fs::copy_options::overwrite_existing);
    }
    // A compiled plugin is kept in the load order by the next build (the user excludes it); it is still
    // switched off.
    auto c = cfg;
    c.analysis.excludedPlugins = {kept};
    Pipeline p(c);
    p.scan();
    CHECK(p.session().findPlugin(kept)->reactivated);
    p.analyse();
    CHECK(p.compile());
    auto result = p.exportOutputs();
    std::ifstream in(result.disableList);
    std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    CHECK(text.find("# Enable these") != std::string::npos);
    CHECK(text.find("# " + kept) != std::string::npos);
    // The proposed plugins.txt enables it.
    std::ifstream pin(result.pluginsTxt);
    std::string proposed((std::istreambuf_iterator<char>(pin)), std::istreambuf_iterator<char>());
    CHECK(proposed.find("*" + kept) != std::string::npos);
}

// References that cannot be written faithfully. Default (fail closed): the plugin that stores them stays in
// the load order, with the stored value in the reason, and nothing is written for it. Opt-in
// (brokenReferencesAsNull): written as null, the plugin compiles, each reported under Broken in Source.
TEST(references_broken_in_the_source_keep_their_plugin_out_unless_written_as_null)
{
    auto root = buildInstall("brokensource");
    // ModX refers to its own record 0x900, which it does not contain (deleted in an update), and
    // carries a FormID whose master index is past its master list.
    writePlugin(root / "Game" / "Data" / "ModX.esp", {"Fallout4.esm"},
                {record("FLST", 0x01000800, {zs("EDID", "ModX_List"), u32("LNAM", 0x01000900), u32("LNAM", 0xFE001234),
                                              u32("LNAM", 0x00001000)})});
    writeFile(root / "plugins.txt", "*ModA.esp\n*ModB.esp\n*ModC.esp\n*ModX.esp\n");
    auto cfg = configFor(root);
    cfg.databasePath.clear();
    {
        Pipeline d(cfg);
        d.scan();
        d.analyse();
        CHECK(d.compile());
        const auto* modX = d.session().findPlugin("ModX.esp");
        CHECK(!d.compiledOutput()->isCompiled(modX->index)); // stays in the load order
        auto it = d.session().autoRetained.find(modX->key);
        CHECK(it != d.session().autoRetained.end());
        if (it != d.session().autoRetained.end()) {
            CHECK(it->second.rfind("Broken reference: ", 0) == 0);
            CHECK(it->second.find("ModX.esp stores 01000900") != std::string::npos); // the stored value
        }
        CHECK(d.compiledOutput()->isCompiled(d.session().findPlugin("ModA.esp")->index)); // others still compile
        OutputSet out(d.exportOutputs().pluginFiles);
        CHECK(out.byEditorId("ModX_List") == nullptr); // nothing written for it
    }
    cfg.compile.brokenReferencesAsNull = true;
    Pipeline p(cfg);
    p.scan();
    p.analyse();
    CHECK(p.compile());
    CHECK(p.session().autoRetained.empty()); // compiled, not kept out
    CHECK(p.compiledOutput()->isCompiled(p.session().findPlugin("ModX.esp")->index));
    size_t warned = 0;
    for (const auto& is : p.validation()->issues)
        warned += is.category == "Broken in Source";
    CHECK_EQ(warned, size_t(2));
    OutputSet out(p.exportOutputs().pluginFiles);
    const auto* list = out.byEditorId("ModX_List");
    CHECK(list != nullptr);
    auto items = list->record.findAll(Signature("LNAM"));
    CHECK_EQ(items.size(), size_t(3));
    CHECK_EQ(loadLE<uint32_t>(items[0]->data.data()), 0u);
    CHECK_EQ(loadLE<uint32_t>(items[1]->data.data()), 0u);
    CHECK(out.resolve(*list, loadLE<uint32_t>(items[2]->data.data())) == std::make_pair(std::string("Fallout4.esm"), 0x1000u));
}

TEST(missing_references_get_a_likely_cause)
{
    auto root = buildInstall("causes");
    auto data = root / "Game" / "Data";
    // A patch made for another version of ModA: three records it expects are not in ModA.
    writePlugin(data / "ModA - Patch.esp", {"Fallout4.esm", "ModA.esp"},
                {record("FLST", 0x00001100, {zs("EDID", "WeaponList"), u32("LNAM", 0x01000990), u32("LNAM", 0x01000991),
                                              u32("LNAM", 0x01000992)})});
    // A mod that refers to its own record, which an update removed.
    writePlugin(data / "ModR.esp", {"Fallout4.esm"},
                {record("FLST", 0x01000800, {zs("EDID", "ModR_List"), u32("LNAM", 0x01000F00)})});
    // An ESL-flagged mod referring to its own pre-compaction record, and a FFFFFF placeholder.
    writePlugin(data / "ModEsl.esp", {"Fallout4.esm"},
                {record("FLST", 0x01000800, {zs("EDID", "ModEsl_List"), u32("LNAM", 0x01007A13), u32("LNAM", 0x01FFFFFF)})},
                RecordFlags::Light);
    writeFile(root / "plugins.txt", "*ModA.esp\n*ModB.esp\n*ModC.esp\n*ModA - Patch.esp\n*ModR.esp\n*ModEsl.esp\n");
    auto cfg = configFor(root);
    cfg.databasePath.clear();
    Pipeline p(cfg);
    p.scan();
    p.analyse();
    bool summary = false, version = false, own = false;
    for (const auto& is : p.dependencies()->issues) {
        if (is.category == "Missing References (summary)" && is.message.find("ModA - Patch.esp -> ModA.esp: 3") == 0)
            summary = is.cause.find("made for a different version of ModA.esp") != std::string::npos;
        if (is.category == "Missing Reference" && is.plugin == p.session().findPlugin("ModA - Patch.esp")->index)
            version |= is.cause.find("different version of ModA.esp") != std::string::npos;
        if (is.category == "Missing Reference" && is.plugin == p.session().findPlugin("ModR.esp")->index)
            own |= is.cause.find("refers to its own record") != std::string::npos;
    }
    CHECK(summary);
    CHECK(version);
    CHECK(own);
    bool eslOwn = false, placeholder = false;
    for (const auto& is : p.dependencies()->issues)
        if (is.category == "Missing Reference" && is.plugin == p.session().findPlugin("ModEsl.esp")->index) {
            eslOwn |= is.cause.find("refers to its own record 007A13, but it is ESL-flagged") != std::string::npos;
            placeholder |= is.cause.find("placeholder") != std::string::npos;
            CHECK(is.cause.find("made for your version of ModEsl.esp") == std::string::npos);
        }
    CHECK(eslOwn);
    CHECK(placeholder);
    for (const auto& is : p.dependencies()->issues)
        CHECK(!is.cause.empty());
}

// The catalogue names every type, compressed records of any type show their Editor ID, and record
// types that are not Fallout 4 types are reported as such.
TEST(catalogue_types_editor_ids_and_unknown_signatures)
{
    auto root = buildInstall("catalogue");
    auto data = root / "Game" / "Data";
    // A large (compressed) record of a type the compiler does not describe.
    writePlugin(data / "ModL.esp", {"Fallout4.esm"},
                {record("CELL", 0x01000802, {zs("EDID", "ModLCell")}),
                 record("LAND", 0x01000800, {raw("DATA", std::vector<uint8_t>(20000, 1))}),
                 record("NOCM", 0x01000801, {zs("EDID", "ModLeveledSpell"), raw("LVLD", std::vector<uint8_t>(20000, 2))})},
                0, true);
    // A record type that does not exist in Fallout 4 (an Oblivion creature).
    writePlugin(data / "ModU.esp", {"Fallout4.esm"}, {record("CREA", 0x01000800, {zs("EDID", "OldCreature")})});
    writeFile(root / "plugins.txt", "*ModA.esp\n*ModB.esp\n*ModC.esp\n*ModL.esp\n*ModU.esp\n");
    auto cfg = configFor(root);
    cfg.databasePath.clear();
    Pipeline p(cfg);
    p.scan();
    auto& s = p.session();

    bool compressedEdid = false;
    for (const auto& r : s.records)
        if (r.plugin == s.findPlugin("ModL.esp")->index && r.signature == Signature("NOCM"))
            compressedEdid = r.editorId && s.strings.get(r.editorId) == "ModLeveledSpell";
    CHECK(compressedEdid);

    const auto* modU = s.findPlugin("ModU.esp");
    CHECK_EQ(modU->eligibility, Eligibility::Ineligible);
    bool unknownReason = false;
    for (const auto& r : modU->reasons)
        unknownReason |= r.find("not Fallout 4 record types: CREA (1)") != std::string::npos;
    CHECK(unknownReason);

    p.analyse();
    bool crea = false, pack = false;
    for (const auto& b : p.dependencies()->blockers) {
        if (b.sig == Signature("CREA"))
            crea = !b.known && b.category == "Unknown" && b.support.find("Unknown record type") == 0;
        if (b.sig == Signature("NOCM"))
            pack = b.known && b.name == "Navmesh Obstacle Manager" && b.category == "World";
    }
    CHECK(crea);
    CHECK(pack);
}

// Record types without a layout are classified record by record and never shown as merged.
TEST(types_that_are_not_merged_are_classified_record_by_record)
{
    auto root = buildInstall("notmerged");
    auto data = root / "Game" / "Data";
    auto gmst = [](uint32_t id, const char* edid, uint8_t v) { // leveled spells: not compiled
        return record("NOCM", id, {zs("EDID", edid), raw("LVLD", {v, 0, 0, 0})});
    };
    writePlugin(data / "ModG.esm", {"Fallout4.esm"},
                {gmst(0x01000800, "fA", 1), gmst(0x01000801, "fB", 1), gmst(0x01000802, "fC", 1)}, ESM);
    writePlugin(data / "ModX.esp", {"Fallout4.esm", "ModG.esm"}, {gmst(0x01000800, "fA", 2), gmst(0x01000801, "fB", 2)});
    writePlugin(data / "ModY.esp", {"Fallout4.esm", "ModG.esm"}, {gmst(0x01000800, "fA", 3), gmst(0x01000802, "fC", 1)});
    // ModZ is made against ModX's version and changes it further.
    writePlugin(data / "ModZ.esp", {"Fallout4.esm", "ModG.esm", "ModX.esp"}, {gmst(0x01000801, "fB", 3)});
    writeFile(root / "plugins.txt", "*ModG.esm\n*ModA.esp\n*ModB.esp\n*ModC.esp\n*ModX.esp\n*ModY.esp\n*ModZ.esp\n");

    for (bool allTypes : {true, false}) {
        auto cfg = configFor(root);
        cfg.databasePath.clear();
        cfg.conflicts.analyseAllRecordTypes = allTypes;
        Pipeline p(cfg);
        p.scan();
        p.analyse();
        auto& s = p.session();
        const auto origin = s.findPlugin("ModG.esm")->index;
        const auto* a = p.conflicts()->find({origin, 0x800});
        const auto* b = p.conflicts()->find({origin, 0x801});
        const auto* c = p.conflicts()->find({origin, 0x802});
        CHECK(a && b);
        CHECK(c == nullptr); // identical-to-master chains are counted, not listed

        // Two plugins changed it independently: the winner drops ModX's change. Not merged.
        CHECK(a->handling == MergeHandling::NotCompiled);
        CHECK_EQ(int(a->type), int(ConflictType::RecordConflict));
        CHECK(a->summary.find("drops the changes of ModX.esp") != std::string::npos);
        CHECK(a->summary.find("Not merged") != std::string::npos);
        for (const auto& f : a->fields) {
            CHECK_EQ(f.result, f.cells.back().value); // the game uses the winner's version
            for (const auto& cell : f.cells)
                CHECK(cell.status != CellStatus::Merged);
        }
        CHECK_EQ(a->fields.empty(), !allTypes);

        // ModZ builds on ModX's version: an override, nothing lost.
        CHECK_EQ(int(b->type), int(ConflictType::SimpleOverride));
        CHECK(b->summary.find("builds on") != std::string::npos);

        // ModY repeats the master's version of fC: identical to master.
        CHECK_EQ(s.findPlugin("ModY.esp")->itmCount, size_t(1));
        CHECK(p.conflicts()->byType[4] >= 1);
    }
}

// Cleaning report: ITMs that undo changes, deleted references, navmeshes and records, injected
// records and circular leveled lists. Reporting only.
TEST(cleaning_report_findings)
{
    auto root = buildInstall("cleaning");
    auto data = root / "Game" / "Data";
    writePlugin(data / "ModW.esm", {"Fallout4.esm"},
                {record("CELL", 0x01000805, {zs("EDID", "ModWCell")}),
                 record("REFR", 0x01000800, {raw("NAME", {0, 0, 0, 0})}),
                 record("NAVM", 0x01000801, {raw("NVNM", std::vector<uint8_t>(8, 0))}),
                 record("KYWD", 0x01000802, {zs("EDID", "ModW_Keyword")}),
                 record("LVLI", 0x01000803, {zs("EDID", "ListA"), raw("LLCT", {1}), lvlo(1, 0x01000804, 1)}),
                 record("LVLI", 0x01000804, {zs("EDID", "ListB"), raw("LLCT", {1}), lvlo(1, 0x01000803, 1)})},
                ESM);
    writePlugin(data / "ModD.esp", {"Fallout4.esm", "ModW.esm"},
                {record("CELL", 0x01000805, {zs("EDID", "ModWCell")}), // a reference's cell is always copied with it
                 record("REFR", 0x01000800, {}, RecordFlags::Deleted),
                 record("NAVM", 0x01000801, {}, RecordFlags::Deleted),
                 record("KYWD", 0x01000802, {}, RecordFlags::Deleted),
                 // A new record in ModW's FormID range that ModW does not have.
                 record("KYWD", 0x01000900, {zs("EDID", "Injected_Keyword")})});
    // Repeats Fallout4.esm's form list unchanged but loads after ModB, which added to it.
    writePlugin(data / "ModI.esp", {"Fallout4.esm"},
                {record("FLST", 0x00001100, {zs("EDID", "WeaponList"), formIds("LNAM", {0x1000})})});
    writeFile(root / "plugins.txt", "*ModW.esm\n*ModA.esp\n*ModB.esp\n*ModC.esp\n*ModD.esp\n*ModI.esp\n");
    auto cfg = configFor(root);
    cfg.databasePath.clear();
    Pipeline p(cfg);
    p.scan();
    p.analyse();
    auto& s = p.session();

    std::map<std::string, std::vector<const DependencyIssue*>> found;
    for (const auto& is : p.dependencies()->issues)
        if (is.cleaning) {
            found[is.category].push_back(&is);
            CHECK(!is.cause.empty());
        }
    auto one = [&](const char* category, const char* plugin) -> const DependencyIssue* {
        for (const auto* is : found[category])
            if (is->plugin == s.findPlugin(plugin)->index)
                return is;
        return nullptr;
    };
    const auto* undo = one("Identical to Master (undoes changes)", "ModI.esp");
    CHECK(undo && undo->severity == Severity::Warning);
    CHECK(one("Identical to Master (summary)", "ModI.esp") != nullptr);
    const auto* ref = one("Deleted Reference", "ModD.esp");
    CHECK(ref && ref->severity == Severity::Warning);
    CHECK(ref->cause.find("Undelete and Disable") != std::string::npos);
    CHECK(one("Deleted Navmesh", "ModD.esp") != nullptr);
    CHECK(one("Deleted Record", "ModD.esp") != nullptr);
    const auto* injected = one("Injected Record", "ModD.esp");
    CHECK(injected && injected->message.find("belongs to ModW.esm") != std::string::npos);
    CHECK_EQ(found["Circular Leveled List"].size(), size_t(1));
    const auto* cycle = found["Circular Leveled List"].front();
    CHECK(cycle->severity == Severity::Error);
    CHECK(cycle->message.find("ListA") != std::string::npos && cycle->message.find("ListB") != std::string::npos);
    // Nothing else is flagged: the unmodified fixture plugins have no deleted or injected records.
    CHECK(one("Deleted Reference", "ModA.esp") == nullptr);
    CHECK(one("Injected Record", "ModA.esp") == nullptr);
}

namespace {

// Layers: LayerB's parent is LayerA. ModL2 renames LayerB; ModL3 (not made against ModL2) gives it a
// new parent, LayerC. Both are made against ModL1.
std::filesystem::path buildLayerInstall(const std::string& name)
{
    auto root = buildInstall(name);
    auto data = root / "Game" / "Data";
    writePlugin(data / "ModL1.esp", {"Fallout4.esm"},
                {record("LAYR", 0x01000800, {zs("EDID", "LayerA")}),
                 record("LAYR", 0x01000801, {zs("EDID", "LayerB"), u32("PNAM", 0x01000800)})});
    writePlugin(data / "ModL2.esp", {"Fallout4.esm", "ModL1.esp"},
                {record("LAYR", 0x01000801, {zs("EDID", "LayerB_Renamed"), u32("PNAM", 0x01000800)})});
    writePlugin(data / "ModL3.esp", {"Fallout4.esm", "ModL1.esp"},
                {record("LAYR", 0x02000800, {zs("EDID", "LayerC")}),
                 record("LAYR", 0x01000801, {zs("EDID", "LayerB"), u32("PNAM", 0x02000800)})});
    writeFile(root / "plugins.txt", "*ModA.esp\n*ModB.esp\n*ModC.esp\n*ModL1.esp\n*ModL2.esp\n*ModL3.esp\n");
    return root;
}

} // namespace

// Definitions with some catalogue strategies changed (a trial catalogue), kept alive for the run.
const RecordDefinitions* trialDefinitions(const std::vector<std::pair<std::string, std::string>>& strategies)
{
    static std::vector<std::unique_ptr<RecordCatalogue>> catalogues;
    static std::vector<std::unique_ptr<RecordDefinitions>> definitions;
    std::ifstream in(std::string(FO4MX_SOURCE_DIR) + "/resources/record_catalogue.csv", std::ios::binary);
    std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    for (const auto& [sig, strategy] : strategies) {
        size_t start = text.find("\n" + sig + ",") + 1;
        size_t field = start;
        for (int i = 0; i < 4; ++i) // the strategy is the fifth column
            field = text.find(',', field) + 1;
        text.replace(field, text.find(',', field) - field, strategy);
    }
    catalogues.push_back(std::make_unique<RecordCatalogue>(RecordCatalogue::parse(text)));
    auto d = std::make_unique<RecordDefinitions>(RecordDefinitions::get());
    d->applyCatalogue(*catalogues.back());
    d->computeFingerprint();
    definitions.push_back(std::move(d));
    return definitions.back().get();
}

// Candidate types have a layout and are checked, but are not compiled until confirmed.
TEST(candidate_types_are_checked_but_not_compiled)
{
    const auto* defs = trialDefinitions({{"LAYR", "Candidate"}, {"SNCT", "Candidate"}});
    CHECK(defs->strategy(Signature("LAYR")) == MergeStrategy::Candidate);
    CHECK(!defs->isCompilable(Signature("LAYR")));
    CHECK(defs->hasLayout(Signature("LAYR")));
    CHECK(defs->supportSummary(Signature("LAYR")).find("Candidate") == 0);

    auto root = buildLayerInstall("candidates");
    // A candidate record carrying an undescribed subrecord that holds a FormID keeps the type unconfirmed.
    auto data = root / "Game" / "Data";
    writePlugin(data / "ModS.esp", {"Fallout4.esm"},
                {record("SNCT", 0x01000800, {zs("EDID", "Cat"), u32("PNAM", 0x01000801)}),
                 record("SNCT", 0x01000801, {zs("EDID", "Parent"), u32("ZZZZ", 0x01000800)})});
    writeFile(root / "plugins.txt", "*ModA.esp\n*ModB.esp\n*ModC.esp\n*ModL1.esp\n*ModL2.esp\n*ModL3.esp\n*ModS.esp\n");
    auto cfg = configFor(root);
    cfg.databasePath.clear();
    cfg.definitions = defs;
    Pipeline p(cfg);
    p.scan();
    p.analyse();
    CHECK_EQ(p.session().findPlugin("ModL1.esp")->eligibility, Eligibility::Ineligible);

    auto check = p.checkDefinitions();
    CHECK(std::find(check.readyCandidates.begin(), check.readyCandidates.end(), Signature("LAYR")) !=
          check.readyCandidates.end());
    CHECK(std::find(check.readyCandidates.begin(), check.readyCandidates.end(), Signature("SNCT")) ==
          check.readyCandidates.end());
    bool confirmed = false, rejected = false;
    for (const auto& is : check.report.issues) {
        confirmed |= is.message.find("LAYR (Layer): candidate confirmed") == 0;
        rejected |= is.message.find("SNCT (Sound Category): candidate not confirmed: ZZZZ (not described)") == 0;
    }
    CHECK(confirmed);
    CHECK(rejected);
}

// PBAR, PBEA, PCON and PFLA are the last Candidates: xEdit gives them the same layout as the placed
// types that compile (its ReferenceRecord), but marks it a guess, and no real load order has had one.
// A plugin that places one stays in the load order; the definition check reports the types it finds
// and says explicitly which ones are in no plugin at all.
TEST(placed_barrier_beam_cone_flame_stay_candidates)
{
    const auto& d = RecordDefinitions::get();
    for (const char* t : {"PBAR", "PBEA", "PCON", "PFLA"}) {
        CHECK(d.strategy(Signature::fromString(t)) == MergeStrategy::Candidate);
        CHECK(!d.isCompilable(Signature::fromString(t)));
        CHECK(d.hasLayout(Signature::fromString(t)));
    }
    auto root = buildInstall("placedcandidates");
    auto data = root / "Game" / "Data";
    writePlugin(data / "World.esm", {"Fallout4.esm"}, {record("CELL", 0x01000803, {zs("EDID", "Vault")})}, ESM);
    writePlugin(data / "ModP.esp", {"Fallout4.esm", "World.esm"},
                {record("CELL", 0x01000803, {zs("EDID", "Vault")}),
                 record("PBAR", 0x02000800, {u32("NAME", 0x800), raw("DATA", std::vector<uint8_t>(24, 0))})});
    writeFile(root / "plugins.txt", "*World.esm\n*ModA.esp\n*ModB.esp\n*ModC.esp\n*ModP.esp\n");
    auto cfg = configFor(root);
    cfg.databasePath.clear();
    Pipeline p(cfg);
    p.scan();
    p.analyse();
    const auto* modP = p.session().findPlugin("ModP.esp");
    CHECK_EQ(modP->eligibility, Eligibility::Ineligible);
    CHECK(std::any_of(modP->reasons.begin(), modP->reasons.end(), [](const std::string& r) {
        return r.find("not yet compiled") != std::string::npos;
    }));

    auto check = p.checkDefinitions();
    bool pbarFound = false;
    std::set<std::string> absent;
    for (const auto& is : check.report.issues) {
        pbarFound |= is.message.find("PBAR (Placed Barrier): candidate confirmed") == 0;
        for (const char* t : {"PBAR", "PBEA", "PCON", "PFLA"})
            if (is.message.rfind(t, 0) == 0 && is.message.find("candidate not present in your load order") !=
                                                   std::string::npos)
                absent.insert(t);
    }
    CHECK(pbarFound); // found and decoded, so reported (confirmation alone does not compile it)
    CHECK(absent == std::set<std::string>({"PBEA", "PCON", "PFLA"}));
    CHECK(!d.isCompilable(Signature("PBAR")));
}

// Winner strategy: compiled, every FormID rewritten, the winning version taken whole.
TEST(winner_types_compile_the_winning_version_whole)
{
    const auto& defs = RecordDefinitions::get(); // LAYR is Winner since a real load order confirmed it
    CHECK(defs.isCompilable(Signature("LAYR")));
    CHECK(!defs.mergesFields(Signature("LAYR")));

    auto root = buildLayerInstall("winneronly");
    auto cfg = configFor(root);
    Pipeline p(cfg);
    p.scan();
    p.analyse();
    auto& s = p.session();
    for (const char* n : {"ModL1.esp", "ModL2.esp", "ModL3.esp"})
        CHECK_EQ(s.findPlugin(n)->eligibility, Eligibility::Eligible);

    // Two independent changes: classified record by record, the winner drops ModL2's rename.
    const auto* e = p.conflicts()->find({s.findPlugin("ModL1.esp")->index, 0x801});
    CHECK(e != nullptr);
    CHECK(e->handling == MergeHandling::WinnerOnly);
    CHECK_EQ(int(e->type), int(ConflictType::RecordConflict));
    CHECK(e->summary.find("Winner only") != std::string::npos);

    CHECK(p.compile());
    CHECK_EQ(p.validation()->errors, uint64_t(0));
    auto result = p.exportOutputs();
    OutputSet out(result.pluginFiles);
    // Field merging would have produced "LayerB_Renamed" with LayerC as parent; winner-only keeps ModL3's record.
    CHECK(out.byEditorId("LayerB_Renamed") == nullptr);
    const auto* b = out.byEditorId("LayerB");
    const auto* c = out.byEditorId("LayerC");
    CHECK(b && c);
    CHECK(out.resolve(*b, loadLE<uint32_t>(b->record.find(Signature("PNAM"))->data.data())) == out.identity(*c));
}

// BPTD node data holds FormIDs at unaligned offsets; the definition check confirms the layout when
// every described slot names a real record.
TEST(body_part_data_candidate_is_confirmed_by_the_definition_check)
{
    auto root = buildInstall("bptd");
    auto data = root / "Game" / "Data";
    std::vector<uint8_t> bpnd(101, 0);
    for (uint16_t off : {4, 8, 16, 20, 52, 56, 67, 79, 83, 87, 91})
        storeLE<uint32_t>(bpnd.data() + off, 0x01000801); // the keyword below: any existing record resolves
    writePlugin(data / "ModP.esp", {"Fallout4.esm"},
                {record("BPTD", 0x01000800, {zs("EDID", "Bodies"), zs("BPNN", "Head"), zs("BPNT", "Head"),
                                             raw("BPND", bpnd), zs("NAM1", ""), zs("NAM4", "")}),
                 record("KYWD", 0x01000801, {zs("EDID", "Target")})});
    writeFile(root / "plugins.txt", "*ModA.esp\n*ModB.esp\n*ModC.esp\n*ModP.esp\n");
    auto cfg = configFor(root);
    cfg.databasePath.clear();
    cfg.definitions = trialDefinitions({{"BPTD", "Candidate"}});
    Pipeline p(cfg);
    auto check = p.checkDefinitions({Signature("BPTD")});
    CHECK(std::find(check.readyCandidates.begin(), check.readyCandidates.end(), Signature("BPTD")) !=
          check.readyCandidates.end());
    uint64_t formIds = 0, resolved = 0;
    for (const auto& st : check.stats)
        if (st.record == Signature("BPTD") && st.sub == Signature("BPND")) {
            formIds = st.formIds;
            resolved = st.resolved;
        }
    CHECK_EQ(formIds, uint64_t(11));
    CHECK_EQ(resolved, uint64_t(11));
}

// NPCs (stage N1): overrides and new NPCs compile. A new NPC without FaceGen looks the same compiled
// (there was no face file to find before either); a plugin that ships FaceGen for its NPCs (found by
// its name and the NPC's FormID) keeps them through its FaceGen folder.
TEST(npcs_compile_with_their_facegen)
{
    CHECK(!RecordDefinitions::get().overridesOnly(Signature("NPC_")));
    auto root = buildInstall("npcs");
    auto data = root / "Game" / "Data";
    auto item = [](uint32_t form, uint32_t count) {
        std::vector<uint8_t> b(8);
        storeLE<uint32_t>(b.data(), form);
        storeLE<uint32_t>(b.data() + 4, count);
        return raw("CNTO", b);
    };
    writePlugin(data / "ModN.esm", {"Fallout4.esm"},
                {record("NPC_", 0x01000800, {zs("EDID", "Raider"), zs("FULL", "Raider"), u32("COCT", 1), item(0x1000, 1)})},
                ESM);
    writePlugin(data / "ModNO.esp", {"Fallout4.esm", "ModN.esm"},
                {record("NPC_", 0x01000800, {zs("EDID", "Raider"), zs("FULL", "Raider Boss"), u32("COCT", 1), item(0x1000, 2)})});
    writePlugin(data / "ModNF.esp", {"Fallout4.esm"}, {record("NPC_", 0x01000800, {zs("EDID", "FacedGuy")})});
    writeFile(data / "Meshes" / "Actors" / "Character" / "FaceGenData" / "FaceGeom" / "ModNF.esp" / "00000800.nif", "nif");
    writeFile(data / "Textures" / "Actors" / "Character" / "FaceCustomization" / "ModNF.esp" / "00000800_d.dds", "dds");
    writeFile(root / "plugins.txt", "*ModN.esm\n*ModA.esp\n*ModB.esp\n*ModC.esp\n*ModNO.esp\n*ModNF.esp\n");
    Pipeline p(configFor(root));
    p.scan();
    p.analyse();
    auto& s = p.session();
    CHECK_EQ(s.findPlugin("ModN.esm")->eligibility, Eligibility::Eligible);
    CHECK_EQ(s.findPlugin("ModNO.esp")->eligibility, Eligibility::Eligible);
    // FaceGen moves with the NPC (N2): the plugin compiles.
    CHECK_EQ(s.findPlugin("ModNF.esp")->eligibility, Eligibility::Eligible);

    CHECK(p.compile());
    CHECK_EQ(p.validation()->errors, uint64_t(0));
    OutputSet out(p.exportOutputs().pluginFiles);
    const OutputSet::Rec* boss = out.byEditorId("Raider");
    CHECK(boss != nullptr);
    if (!boss)
        return;
    CHECK_EQ(out.identity(*boss).first, boss->plugin); // a new NPC: new FormID in the output
    CHECK_EQ(text(boss->record.find(sig::FULL)), std::string("Raider Boss")); // ModNO's version wins
    auto cnto = boss->record.find(Signature("CNTO"));
    CHECK(out.resolve(*boss, loadLE<uint32_t>(cnto->data.data())) == std::make_pair(std::string("Fallout4.esm"), 0x1000u));
    // Its FaceGen mesh and face texture are copied under the output's name and the NPC's new FormID.
    const OutputSet::Rec* faced = out.byEditorId("FacedGuy");
    CHECK(faced != nullptr);
    if (faced) {
        const auto [plugin, id] = out.identity(*faced);
        char nif[32], dds[32];
        std::snprintf(nif, sizeof(nif), "%08x.nif", id);
        std::snprintf(dds, sizeof(dds), "%08x_d.dds", id);
        const auto dir = p.exportResult()->directory;
        CHECK(std::filesystem::exists(dir / "meshes" / "actors" / "character" / "facegendata" / "facegeom" / toLower(plugin) / nif));
        CHECK(std::filesystem::exists(dir / "textures" / "actors" / "character" / "facecustomization" / toLower(plugin) / dds));
        CHECK(std::filesystem::exists(dir / "Multiplexer_FaceGen.tsv"));
    }
}

// World stages W2 and W3: overrides of placed references, landscape, cells and worldspaces, and new
// references in existing cells, compile, written with their cell and worldspace. A cell no compiled
// plugin wins is copied as the game loads it now (here a retained plugin's version).
TEST(world_overrides_compile_with_their_cell)
{
    auto reasonHas = [](const PluginInfo& pl, const std::string& t) {
        return std::any_of(pl.reasons.begin(), pl.reasons.end(), [&](const std::string& r) { return r.find(t) != std::string::npos; });
    };
    const auto* defs = trialDefinitions({{"CELL", "Winner"}, {"WRLD", "Winner"}, {"REFR", "Winner"},
                                         {"ACHR", "Winner"}, {"LAND", "Winner"}});
    for (const char* t : {"CELL", "WRLD", "REFR", "ACHR", "LAND"})
        CHECK(defs->isCompilable(Signature::fromString(t)));

    auto root = buildInstall("worldoverrides");
    auto data = root / "Game" / "Data";
    auto position = [](float x) {
        std::vector<uint8_t> b(24, 0);
        storeLE<uint32_t>(b.data(), std::bit_cast<uint32_t>(x));
        return raw("DATA", b);
    };
    auto grid = [](int32_t x, int32_t y) {
        std::vector<uint8_t> b(12, 0);
        storeLE<int32_t>(b.data(), x);
        storeLE<int32_t>(b.data() + 4, y);
        return raw("XCLC", b);
    };
    auto lighting = [](uint8_t v) { return raw("XCLL", std::vector<uint8_t>(92, v)); };
    const uint32_t P = RecordFlags::Persistent;
    // World.esm defines the worldspace, its cells and references (like a DLC).
    writePlugin(data / "World.esm", {"Fallout4.esm"},
                {record("WRLD", 0x01000800, {zs("EDID", "TestWorld")}),
                 record("CELL", 0x01000801, {zs("EDID", "WorldPersistent")}, P),
                 record("ACHR", 0x01000806, {zs("EDID", "Guard"), u32("NAME", 0x800), position(1)}, P),
                 record("CELL", 0x01000802, {zs("EDID", "Outside"), grid(2, -3), lighting(1)}),
                 record("REFR", 0x01000805, {zs("EDID", "Rock"), u32("NAME", 0x800), position(1)}),
                 record("LAND", 0x01000807, {raw("DATA", {1, 0, 0, 0})}),
                 record("CELL", 0x01000803, {zs("EDID", "Vault"), lighting(1)}),
                 record("REFR", 0x01000804, {zs("EDID", "Chair"), u32("NAME", 0x800), position(1)})},
                ESM);
    // ModX moves the chair in the interior cell.
    writePlugin(data / "ModX.esp", {"Fallout4.esm", "World.esm"},
                {record("CELL", 0x01000803, {zs("EDID", "Vault"), lighting(1)}),
                 record("REFR", 0x01000804, {zs("EDID", "Chair"), u32("NAME", 0x800), position(5)})});
    // ModY moves the rock and edits the landscape outside.
    writePlugin(data / "ModY.esp", {"Fallout4.esm", "World.esm"},
                {record("WRLD", 0x01000800, {zs("EDID", "TestWorld")}),
                 record("CELL", 0x01000802, {zs("EDID", "Outside"), grid(2, -3), lighting(2)}),
                 record("REFR", 0x01000805, {zs("EDID", "Rock"), u32("NAME", 0x800), position(6)}),
                 record("LAND", 0x01000807, {raw("DATA", {2, 0, 0, 0})})});
    // ModZ (kept by the user) changes the outside cell's lighting after ModY: its version must stay.
    writePlugin(data / "ModZ.esp", {"Fallout4.esm", "World.esm"},
                {record("WRLD", 0x01000800, {zs("EDID", "TestWorld")}),
                 record("CELL", 0x01000802, {zs("EDID", "Outside"), grid(2, -3), lighting(3)})});
    // ModP moves the guard in the worldspace's persistent cell.
    writePlugin(data / "ModP.esp", {"Fallout4.esm", "World.esm"},
                {record("WRLD", 0x01000800, {zs("EDID", "TestWorld")}),
                 record("CELL", 0x01000801, {zs("EDID", "WorldPersistent")}, P),
                 record("ACHR", 0x01000806, {zs("EDID", "Guard"), u32("NAME", 0x800), position(7)}, P)});
    // ModN adds a new reference in the vault, and a lamp linked to it (XLKR: keyword, reference).
    std::vector<uint8_t> link(8, 0);
    storeLE<uint32_t>(link.data() + 4, 0x02000800);
    writePlugin(data / "ModN.esp", {"Fallout4.esm", "World.esm"},
                {record("CELL", 0x01000803, {zs("EDID", "Vault"), lighting(1)}),
                 record("REFR", 0x02000800, {zs("EDID", "NewThing"), u32("NAME", 0x800), position(9)}),
                 record("REFR", 0x02000801, {zs("EDID", "NewLamp"), u32("NAME", 0x800), raw("XLKR", link), position(8)})});
    writeFile(root / "plugins.txt",
              "*World.esm\n*ModA.esp\n*ModB.esp\n*ModC.esp\n*ModX.esp\n*ModY.esp\n*ModZ.esp\n*ModP.esp\n*ModN.esp\n");
    auto cfg = configFor(root);
    cfg.definitions = defs;
    cfg.analysis.excludedPlugins = {"ModZ.esp"};
    Pipeline p(cfg);
    p.scan();
    p.analyse();
    const auto& s = p.session();
    for (const char* name : {"ModX.esp", "ModY.esp", "ModP.esp"})
        CHECK_EQ(s.findPlugin(name)->eligibility, Eligibility::Eligible);
    CHECK_EQ(s.findPlugin("ModN.esp")->eligibility, Eligibility::Eligible); // new references (W3)
    const auto* worldEsm = s.findPlugin("World.esm");
    CHECK_EQ(worldEsm->eligibility, Eligibility::Ineligible); // the retained ModZ needs it as a master
    CHECK(reasonHas(*worldEsm, "Required as a master by ModZ.esp"));

    CHECK(p.compile());
    CHECK_EQ(p.validation()->errors, uint64_t(0));
    CHECK(p.compiledOutput()->containers >= 1); // the outside cell (ModZ wins it)
    auto result = p.exportOutputs();
    CHECK_EQ(p.validation()->errors, uint64_t(0));

    OutputSet out(result.pluginFiles);
    auto find = [&](const char* edid, const char* sig) -> const OutputSet::Rec* {
        for (const auto& r : out.records)
            if (r.record.editorId() == edid && r.record.signature() == Signature::fromString(sig))
                return &r;
        return nullptr;
    };
    auto x = [](const OutputSet::Rec* r) { return loadLE<float>(r->record.find(Signature("DATA"))->data.data()); };
    const auto* chair = find("Chair", "REFR");
    const auto* rock = find("Rock", "REFR");
    const auto* guard = find("Guard", "ACHR");
    const auto* vault = find("Vault", "CELL");
    const auto* outside = find("Outside", "CELL");
    const auto* persistent = find("WorldPersistent", "CELL");
    const auto* world = find("TestWorld", "WRLD");
    CHECK(chair && rock && guard && vault && outside && persistent && world);
    if (!(chair && rock && guard && vault && outside && persistent && world))
        return;
    // All world records in one output plugin, still overrides of World.esm's records.
    for (const auto* r : {chair, rock, guard, vault, outside, persistent, world}) {
        CHECK_EQ(r->plugin, chair->plugin);
        CHECK_EQ(out.identity(*r).first, std::string("World.esm"));
    }
    CHECK(x(chair) == 5.0f && x(rock) == 6.0f && x(guard) == 7.0f);
    // In their cells, as the source plugins had them.
    using K = Placement::Kind;
    CHECK(chair->placement.kind == K::CellChild && !chair->placement.persistent);
    CHECK(out.resolve(*chair, chair->placement.parent) == out.identity(*vault));
    CHECK(rock->placement.kind == K::CellChild && out.resolve(*rock, rock->placement.parent) == out.identity(*outside));
    CHECK(guard->placement.kind == K::CellChild && guard->placement.persistent);
    CHECK(out.resolve(*guard, guard->placement.parent) == out.identity(*persistent));
    CHECK(vault->placement.kind == K::InteriorCell);
    CHECK(outside->placement.kind == K::WorldCell && out.resolve(*outside, outside->placement.parent) == out.identity(*world));
    CHECK(persistent->placement.kind == K::WorldCell);
    // The outside cell is the retained ModZ's version (what the game loads today), not ModY's.
    CHECK_EQ(int(outside->record.find(Signature("XCLL"))->data[0]), 3);
    bool land = false;
    for (const auto& r : out.records)
        if (r.record.signature() == Signature("LAND")) {
            land = true;
            CHECK_EQ(int(r.record.find(Signature("DATA"))->data[0]), 2);
            CHECK(out.resolve(r, r.placement.parent) == out.identity(*outside));
        }
    CHECK(land);
    // ModN's new references: new FormIDs in the output, in the vault (a copy of World.esm's cell), the
    // lamp's link pointing at the new FormID.
    const auto* thing = find("NewThing", "REFR");
    const auto* lamp = find("NewLamp", "REFR");
    CHECK(thing && lamp);
    if (thing && lamp) {
        CHECK_EQ(out.identity(*thing).first, thing->plugin); // defined by the output
        CHECK(thing->placement.kind == K::CellChild);
        CHECK(out.resolve(*thing, thing->placement.parent) == out.identity(*vault));
        CHECK_EQ(lamp->plugin, thing->plugin);
        const auto* xlkr = lamp->record.find(Signature("XLKR"));
        CHECK(out.resolve(*lamp, loadLE<uint32_t>(xlkr->data.data() + 4)) == out.identity(*thing));
    }
    // The written plugin passes the group layout check.
    for (const auto& f : result.pluginFiles) {
        auto check = checkLayout(PluginFile::load(f), true);
        CHECK(check.problems.empty());
    }
}

// The validation rounds hand each compile the merges and the previous build's FormID map the one before read or
// made (CompileReuse): what it writes is exactly what a compile reading them afresh writes, and a FormID map that
// changed since is read again.
TEST(compile_rounds_reuse_merges_and_the_formid_map_without_changing_the_output)
{
    namespace fs = std::filesystem;
    auto root = buildInstall("compile_reuse");
    auto cfg = configFor(root);
    fs::path formMap;
    {
        Pipeline p(cfg);
        p.scan();
        p.analyse();
        CHECK(p.compile());
        auto result = p.exportOutputs();
        for (const auto& f : fs::recursive_directory_iterator(result.packageRoot))
            if (f.path().filename() == "Multiplexer_FormMap.tsv")
                formMap = f.path();
    }
    CHECK(!formMap.empty());
    Pipeline p(cfg);
    p.scan();
    p.analyse();
    CHECK(p.compile());
    auto& s = p.session();
    CompileOptions opts = p.compiledOutput()->options;
    opts.previousFormMap = formMap;
    auto fingerprint = [&](const CompiledOutput& c) {
        std::string out;
        for (const auto& e : c.records) {
            CachedMerge m;
            m.fields = e.fields;
            const auto bytes = serializeMerge(s, m);
            out += s.formLabel(e.key) + " " + std::to_string(e.output) + " " + std::to_string(e.objectId) + " " +
                   std::to_string(e.merged) + " " + std::to_string(fnv1a64(bytes.data(), bytes.size())) + "\n";
        }
        for (const auto& m : c.mappings)
            out += m.sourcePlugin + " " + std::to_string(m.sourceObjectId) + " -> " + m.outputPlugin + " " +
                   std::to_string(m.objectId) + "\n";
        return out;
    };
    const auto fresh = CompilationEngine::compile(s, opts);
    CHECK(fresh.mergesReused + fresh.mergesComputed > 0);
    CompileReuse reuse;
    const auto first = CompilationEngine::compile(s, opts, nullProgress(), &reuse);
    CHECK(!reuse.merges.empty());
    CHECK(reuse.formMap != nullptr);
    const auto map = reuse.formMap;
    const auto second = CompilationEngine::compile(s, opts, nullProgress(), &reuse);
    CHECK(reuse.formMap == map); // not read again
    CHECK_EQ(second.mergesComputed, size_t(0));
    CHECK_EQ(fingerprint(first), fingerprint(fresh));
    CHECK_EQ(fingerprint(second), fingerprint(fresh));
    // Without the build cache the rounds still hand their merges on.
    auto* cache = s.cache;
    s.cache = nullptr;
    CompileReuse uncached;
    CompilationEngine::compile(s, opts, nullProgress(), &uncached);
    const auto again = CompilationEngine::compile(s, opts, nullProgress(), &uncached);
    s.cache = cache;
    CHECK_EQ(again.mergesComputed, size_t(0));
    CHECK_EQ(fingerprint(again), fingerprint(fresh));
    // The FormID map changed since (a line fewer): read again.
    std::ifstream in(formMap);
    std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    in.close();
    text.erase(text.find_last_of('\n', text.size() - 2) + 1);
    writeFile(formMap, text);
    CompilationEngine::compile(s, opts, nullProgress(), &reuse);
    CHECK(reuse.formMap != map);
}

// New records of the build in use that a rebuild no longer writes are named, by plugin and why, since saves made
// with that build lose them: a mod removed, and a mod whose update dropped a record.
TEST(rebuild_names_records_of_the_build_in_use_it_no_longer_writes)
{
    namespace fs = std::filesystem;
    auto root = buildInstall("save_impact");
    auto data = root / "Game" / "Data";
    writePlugin(data / "ModD.esp", {"Fallout4.esm"}, {record("KYWD", 0x01000800, {zs("EDID", "ModD_Keyword")})});
    writePlugin(data / "ModE.esp", {"Fallout4.esm"},
                {record("KYWD", 0x01000800, {zs("EDID", "ModE_Keyword")}),
                 record("KYWD", 0x01000801, {zs("EDID", "ModE_Other")})});
    writeFile(root / "plugins.txt", "*ModA.esp\n*ModB.esp\n*ModC.esp\n*ModD.esp\n*ModE.esp\n");
    auto cfg = configFor(root);
    cfg.exportOptions.outputDirectory = data; // installed: the build is in use once plugins.txt switches over
    {
        Pipeline p(cfg);
        p.scan();
        p.analyse();
        CHECK(p.compile());
        auto result = p.exportOutputs();
        fs::copy_file(result.pluginsTxt, root / "plugins.txt", fs::copy_options::overwrite_existing);
    }
    // ModD is uninstalled; ModE's update drops ModE_Other.
    fs::remove(data / "ModD.esp");
    writePlugin(data / "ModE.esp", {"Fallout4.esm"}, {record("KYWD", 0x01000800, {zs("EDID", "ModE_Keyword")})});
    Pipeline p(cfg);
    p.scan();
    p.analyse();
    p.compile();
    std::vector<std::string> impact;
    for (const auto& is : p.validation()->issues)
        if (is.category == "Save Impact")
            impact.push_back(is.message);
    CHECK_EQ(impact.size(), size_t(2));
    auto has = [&](const std::string& a, const std::string& b) {
        for (const auto& m : impact)
            if (m.find(a) != std::string::npos && m.find(b) != std::string::npos)
                return true;
        return false;
    };
    CHECK(has("ModD.esp is no longer in the load order", "ModD_Keyword"));
    CHECK(has("ModE.esp no longer has 1 new record", "ModE_Other"));
    CHECK(has("ModD.esp", "Saves made with the build in use lose it "));
}

TEST(pre_check_warns_about_saves_when_compiled_mods_of_the_build_in_use_go)
{
    namespace fs = std::filesystem;
    auto root = buildInstall("pre_check_saves");
    auto data = root / "Game" / "Data";
    writePlugin(data / "ModD.esp", {"Fallout4.esm"}, {record("KYWD", 0x01000800, {zs("EDID", "ModD_Keyword")})});
    writePlugin(data / "ModE.esp", {"Fallout4.esm"},
                {record("KYWD", 0x01000800, {zs("EDID", "ModE_Keyword")}),
                 record("KYWD", 0x01000801, {zs("EDID", "ModE_Other")})});
    writeFile(root / "plugins.txt", "*ModA.esp\n*ModB.esp\n*ModC.esp\n*ModD.esp\n*ModE.esp\n");
    auto cfg = configFor(root);
    cfg.exportOptions.outputDirectory = data;
    fs::path switched;
    std::string output; // one of the build's output plugins
    {
        Pipeline p(cfg);
        p.scan();
        p.analyse();
        CHECK(p.compile());
        const auto result = p.exportOutputs();
        switched = result.pluginsTxt;
        CHECK(!result.pluginFiles.empty());
        output = pathToUtf8(result.pluginFiles.front().filename());
        // The build records how much memory it took, for the next rebuild's memory check.
        CHECK(db::DatabaseWriter(*p.database()).loadSnapshot("build")->peakMemory > 0);
    }
    fs::remove(data / "ModD.esp");
    writePlugin(data / "ModE.esp", {"Fallout4.esm"}, {record("KYWD", 0x01000800, {zs("EDID", "ModE_Keyword")})});
    // Built but not played with (the outputs are not enabled): nothing to warn about.
    {
        Pipeline p(cfg);
        CHECK(p.checkForChanges().saveWarnings.empty());
    }
    // Switched over: the outputs are enabled, so saves are made with the build.
    fs::copy_file(switched, root / "plugins.txt", fs::copy_options::overwrite_existing);
    Pipeline p(cfg);
    const auto r = p.checkForChanges();
    CHECK_EQ(r.saveWarnings.size(), size_t(2));
    auto has = [&](const std::string& a, const std::string& b) {
        for (const auto& m : r.saveWarnings)
            if (m.find(a) != std::string::npos && m.find(b) != std::string::npos)
                return true;
        return false;
    };
    CHECK(has("ModD.esp was compiled into the build you are playing with and has been removed", "lose 1 record of it"));
    CHECK(has("ModE.esp was compiled into the build you are playing with and has been updated", "any of 2 records of it"));
    CHECK(has("ModD.esp", "saves made with that build lose"));

    // The newest save was made with the build (it lists its outputs): it is named.
    const auto saves = save_backup::savesFolder(resolveInstall(cfg.install));
    writeBytes(saves / "Save1.fos", fakeSave({"Fallout4.esm", "ModA.esp", output}, {}));
    const auto named = Pipeline(cfg).checkForChanges();
    CHECK_EQ(named.saveWarnings.size(), size_t(2));
    for (const auto& w : named.saveWarnings)
        CHECK(w.find("your latest save (Nora, level 23, Sanctuary Hills) and other saves made with that build") !=
              std::string::npos);
    // A newer save made without the build: one line, saying that save is not affected.
    writeBytes(saves / "Save2.fos", fakeSave({"Fallout4.esm", "ModA.esp", "ModD.esp", "ModE.esp"}, {}));
    fs::last_write_time(saves / "Save2.fos", fs::last_write_time(saves / "Save1.fos") + std::chrono::hours(1));
    const auto other = Pipeline(cfg).checkForChanges();
    CHECK_EQ(other.saveWarnings.size(), size_t(1));
    CHECK(other.saveWarnings.front().find("ModD.esp, ModE.esp were compiled into the build in your load order") !=
          std::string::npos);
    CHECK(other.saveWarnings.front().find("was not made with that build, so it is not affected") != std::string::npos);

    // The preview before an Update Build or Full Rebuild names the same newest save, and whether it uses the build.
    auto preview = Pipeline(cfg).previewBuild();
    CHECK(preview.newestSave.filename() == "Save2.fos");
    CHECK(!preview.saveUsesBuild);
    CHECK(preview.saveDescription.find("your latest save (Nora, level 23, Sanctuary Hills") == 0);
    CHECK(preview.saveBackupRoot.filename() == save_backup::kRootName);
    fs::last_write_time(saves / "Save1.fos", fs::last_write_time(saves / "Save2.fos") + std::chrono::hours(1));
    preview = Pipeline(cfg).previewBuild();
    CHECK(preview.newestSave.filename() == "Save1.fos");
    CHECK(preview.saveUsesBuild);
}

// "Merge compatible changes in whole-record types": an NPC two plugins change in different ways keeps both
// changes in the patch, its appearance coming whole from the last plugin that changed any of it. Off: an
// NPC is a winner-only type, so a chain only plugins that stay hold is left to the game.
TEST(whole_record_types_merge_when_asked)
{
    auto root = buildInstall("wholetypes");
    auto data = root / "Game" / "Data";
    auto le = [](uint32_t v) {
        return std::vector<uint8_t>{uint8_t(v), uint8_t(v >> 8), uint8_t(v >> 16), uint8_t(v >> 24)};
    };
    auto faction = [&](uint32_t id) {
        auto b = le(id);
        b.push_back(0); // rank
        return raw("SNAM", b);
    };
    auto morph = [](uint8_t v) { return raw("FMRS", std::vector<uint8_t>(36, v)); };
    writePlugin(data / "BaseNpc.esm", {"Fallout4.esm"},
                {record("FACT", 0x01000900, {zs("EDID", "SettlerFaction")}),
                 record("FACT", 0x01000901, {zs("EDID", "TraderFaction")}),
                 record("HDPT", 0x01000A00, {zs("EDID", "HairShort")}),
                 record("HDPT", 0x01000A01, {zs("EDID", "HairLong")}),
                 record("NPC_", 0x01000800,
                        {zs("EDID", "Settler"), zs("FULL", "Settler"), faction(0x01000900), u32("PNAM", 0x01000A00),
                         u32("FMRI", 1), morph(1)})},
                ESM);
    // X adds a faction and changes the hair; Y renames the NPC and changes a face morph (after X).
    writePlugin(data / "NpcX.esp", {"Fallout4.esm", "BaseNpc.esm"},
                {record("NPC_", 0x01000800,
                        {zs("EDID", "Settler"), zs("FULL", "Settler"), faction(0x01000900), faction(0x01000901),
                         u32("PNAM", 0x01000A01), u32("FMRI", 1), morph(1)})});
    writePlugin(data / "NpcY.esp", {"Fallout4.esm", "BaseNpc.esm"},
                {record("NPC_", 0x01000800,
                        {zs("EDID", "Settler"), zs("FULL", "Settler of Y"), faction(0x01000900),
                         u32("PNAM", 0x01000A00), u32("FMRI", 1), morph(9)})});
    writeFile(root / "plugins.txt", "*ModA.esp\n*ModB.esp\n*ModC.esp\n*BaseNpc.esm\n*NpcX.esp\n*NpcY.esp\n");

    auto build = [&](bool whole) {
        auto cfg = configFor(root);
        cfg.databasePath.clear();
        cfg.compile.patchOnly = true;
        cfg.compile.mergeWholeRecordTypes = whole;
        auto p = std::make_unique<Pipeline>(cfg);
        p->scan();
        p->analyse();
        CHECK(p->compile());
        CHECK_EQ(p->validation()->errors, uint64_t(0));
        return p;
    };
    {
        auto p = build(false);
        const FormKey npc{p->session().findPlugin("BaseNpc.esm")->index, 0x800};
        CHECK(p->compiledOutput()->indexByKey.count(npc) == 0); // winner only: nothing to patch
    }
    auto p = build(true);
    const auto* c = p->compiledOutput();
    const FormKey npc{p->session().findPlugin("BaseNpc.esm")->index, 0x800};
    CHECK(c->indexByKey.count(npc) == 1);
    const auto& e = c->records[c->indexByKey.at(npc)];
    CHECK(e.patch);
    size_t factions = 0;
    uint32_t hair = 0;
    std::string name;
    std::vector<uint8_t> morphs;
    for (const auto& s : joinFields(e.fields)) {
        if (s.sig == Signature("SNAM"))
            ++factions;
        if (s.sig == Signature("PNAM") && !s.refs.empty())
            hair = s.refs[0].second.objectId;
        if (s.sig == Signature("FULL"))
            name.assign(s.bytes.begin(), std::find(s.bytes.begin(), s.bytes.end(), uint8_t(0)));
        if (s.sig == Signature("FMRS"))
            morphs = s.bytes;
    }
    CHECK_EQ(factions, size_t(2));                  // X's faction kept
    CHECK_EQ(name, std::string("Settler of Y"));    // Y's name
    CHECK(!morphs.empty() && morphs[0] == 9);       // Y's face
    CHECK_EQ(hair, uint32_t(0xA00));                // the appearance is Y's whole: X's hair is not mixed in
    // The conflict analysis shows the type as merged.
    bool merged = false;
    for (const auto& ce : p->conflicts()->entries)
        if (ce.key == npc)
            merged = ce.fieldsMerged();
    CHECK(merged);
}
