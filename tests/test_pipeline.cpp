#include "Fixtures.hpp"
#include "Test.hpp"

#include "ba2/Ba2Archive.hpp"
#include "db/Database.hpp"
#include "engine/BuildCache.hpp"
#include "engine/CacheVersions.hpp"
#include "engine/CompilationResult.hpp"
#include "engine/Exporter.hpp"
#include "engine/Pipeline.hpp"
#include "engine/AutoMerger.hpp"
#include "util/Json.hpp"
#include "util/Version.hpp"
#include "engine/DatabaseRecovery.hpp"
#include "engine/SaveBackup.hpp"
#include "engine/OverwrittenChanges.hpp"
#include "engine/SwitchBack.hpp"
#include "db/DatabaseWriter.hpp"
#include <chrono>
#include <cstdlib>
#include "engine/BuildRecord.hpp"
#include "engine/PostCompilation.hpp"
#include "engine/VortexSupport.hpp"
#include "engine/Mo2Support.hpp"
#include "engine/OutputRuns.hpp"
#include "engine/ReferenceIndex.hpp"
#include "esp/FieldValues.hpp"
#include "reference/FormIdReference.hpp"
#include "engine/WorldCheck.hpp"
#include "diagnostics/CrashLog.hpp"
#include "util/Compression.hpp"
#include "engine/PluginSummary.hpp"
#include "engine/ReferenceScanner.hpp"
#include "esp/LayoutCheck.hpp"
#include "report/ReportGenerator.hpp"
#include "engine/SlotUsage.hpp"
#include "esp/FieldDecoder.hpp"
#include "esp/PluginFile.hpp"
#include "papyrus/Pex.hpp"
#include "util/FileTransaction.hpp"
#include "util/Text.hpp"

#include <algorithm>
#include <bit>
#include <fstream>
#include <functional>
#include <iterator>
#include <map>
#include <memory>
#include <regex>
#include <set>
#include <cctype>
#include <sstream>

using namespace fo4mx;
using namespace fo4mx::fixtures;

namespace {
// A relinked copy keeps its original's file name spelling: find it whatever its case.
std::filesystem::path copyIn(const std::filesystem::path& dir, std::string_view relative)
{
    auto found = fo4mx::findPathCaseInsensitive(dir, relative);
    return found.empty() ? dir / std::filesystem::path(std::string(relative)) : found;
}

constexpr uint32_t ESM = RecordFlags::Master;

// Builds a small but complete install:
//   Fallout4.esm (localized) <- ModA.esp <- ModB.esp, plus ModC.esp (contains a dialogue topic, which is never compiled: ineligible).
std::filesystem::path buildInstall(const std::string& name)
{
    auto root = tempDir(name);
    auto data = root / "Game" / "Data";
    std::filesystem::create_directories(data);

    writePlugin(data / "Fallout4.esm", {},
                {
                    record("KYWD", 0x00000800, {zs("EDID", "BaseKeyword"), u32("FULL", 1)}),
                    record("KYWD", 0x00000801, {zs("EDID", "BaseKeyword2")}),
                    record("AMMO", 0x00000900,
                           {zs("EDID", "Ammo10mm"), u32("FULL", 2), raw("DNAM", std::vector<uint8_t>(16, 0))}),
                    record("WEAP", 0x00001000,
                           {zs("EDID", "Pistol10mm"), u32("FULL", 3), u32("KSIZ", 2), formIds("KWDA", {0x800, 0x801}),
                            weaponData(0x900, 0x11)}),
                    record("FLST", 0x00001100, {zs("EDID", "WeaponList"), formIds("LNAM", {0x1000})}),
                    record("LVLI", 0x00001200,
                           {zs("EDID", "LootPistols"), raw("LLCT", {1}), lvlo(1, 0x1000, 1)}),
                    record("PERK", 0x00001300, {zs("EDID", "Gunsmith"), u32("FULL", 4), raw("DATA", {0, 1, 1, 1, 0})}),
                },
                ESM | RecordFlags::Localized);
    writeBytes(data / "Strings" / "Fallout4_en.STRINGS",
               stringTable({{1, "Base Keyword"}, {2, "10mm Round"}, {3, "10mm Pistol"}, {4, "Gun Nut"}}, false));

    writePlugin(data / "ModA.esp", {"Fallout4.esm"},
                {
                    record("KYWD", 0x01000800, {zs("EDID", "ModA_Keyword")}),
                    record("WEAP", 0x00001000,
                           {zs("EDID", "Pistol10mm"), zs("FULL", "Pistol (Mod A)"), u32("KSIZ", 3),
                            formIds("KWDA", {0x800, 0x801, 0x01000800}), weaponData(0x900, 0x11)}),
                    record("WEAP", 0x01000801,
                           {zs("EDID", "ModA_Gun"), vmad({0x01000800}, {0x00000800, 0x01000800}), zs("FULL", "Mod A Gun"),
                            zs("MODL", "ModA\\Gun.nif"), u32("KSIZ", 1), formIds("KWDA", {0x01000800}),
                            weaponData(0x00000900, 0x22)}),
                    record("COBJ", 0x01000802,
                           {zs("EDID", "co_ModA_Gun"), components({{0x00000900, 5}}), hasPerk(0x00001300),
                            u32("CNAM", 0x01000801), u32("BNAM", 0x00000800), raw("INTV", {1, 0, 0, 0})}),
                });
    // ModA's archive: loads with the plugin and must be registered after compilation.
    writeGeneralBa2(data / "ModA - Main.ba2", {{"meshes\\moda\\gun.nif", std::vector<uint8_t>(64, 7)}}, true);

    writePlugin(data / "ModB.esp", {"Fallout4.esm", "ModA.esp"},
                {
                    record("WEAP", 0x00001000,
                           {zs("EDID", "Pistol10mm"), zs("FULL", "10mm Pistol"), zs("MODL", "Weapons\\Missing.nif"),
                            u32("KSIZ", 1), formIds("KWDA", {0x800}), weaponData(0x900, 0x33)}),
                    record("FLST", 0x00001100, {zs("EDID", "WeaponList"), formIds("LNAM", {0x1000}),
                                                formIds("LNAM", {0x01000801})}),
                    record("LVLI", 0x00001200,
                           {zs("EDID", "LootPistols"), raw("LLCT", {2}), lvlo(1, 0x1000, 1), lvlo(5, 0x01000801, 1)}),
                });

    writePlugin(data / "ModC.esp", {"Fallout4.esm"},
                {
                    record("WEAP", 0x00001000,
                           {zs("EDID", "Pistol10mm"), zs("FULL", "Pistol (Mod C)"), u32("KSIZ", 2),
                            formIds("KWDA", {0x800, 0x801}), weaponData(0x900, 0x11)}),
                    record("NOCM", 0x01000800, {zs("EDID", "ModCTopic")}),
                });

    writeFile(root / "plugins.txt", "# test\n*ModA.esp\n*ModB.esp\n*ModC.esp\n");
    std::filesystem::create_directories(root / "ini");
    return root;
}

PipelineConfig configFor(const std::filesystem::path& root)
{
    PipelineConfig cfg;
    cfg.install.kind = InstallKind::Standalone;
    cfg.install.gamePath = root / "Game";
    cfg.install.pluginsFile = root / "plugins.txt";
    cfg.install.iniDirectory = root / "ini";
    cfg.compile.outputCount = 10;
    cfg.exportOptions.outputDirectory = root / "Output";
    cfg.reportDirectory = root / "Reports";
    cfg.databasePath = root / "test.sqlite";
    cfg.scan.threads = 2;
    return cfg;
}

// Reads compiled output plugins back and resolves FormIDs to (plugin, object id).
struct OutputSet {
    struct Rec {
        std::string plugin;
        Record record;
        std::vector<std::string> masters;
        Placement placement;
    };
    std::vector<Rec> records;

    explicit OutputSet(const std::vector<std::filesystem::path>& files)
    {
        for (const auto& f : files) {
            auto file = PluginFile::load(f);
            std::vector<std::string> masters;
            for (const auto& m : file.header().masters)
                masters.push_back(m.name);
            std::string name = pathToUtf8(f.filename());
            file.forEachRecord([&](const RecordLocation& loc) {
                records.push_back({name, Record::parse(loc.header, loc.rawData), masters, loc.placement()});
                return true;
            });
        }
    }

    const Rec* byEditorId(const std::string& edid) const
    {
        for (const auto& r : records)
            if (r.record.editorId() == edid)
                return &r;
        return nullptr;
    }

    std::pair<std::string, uint32_t> resolve(const Rec& r, uint32_t raw) const
    {
        uint32_t mi = raw >> 24;
        return {mi < r.masters.size() ? r.masters[mi] : r.plugin, raw & 0xFFFFFF};
    }

    std::pair<std::string, uint32_t> identity(const Rec& r) const { return resolve(r, r.record.header.formId); }
};

std::string text(const Subrecord* s)
{
    return s ? s->asZString() : std::string("<none>");
}

} // namespace

// A copy of the shipped definitions with some catalogue strategies changed (defined further down).
const RecordDefinitions* trialDefinitions(const std::vector<std::pair<std::string, std::string>>& strategies);

TEST(pipeline_end_to_end)
{
    auto root = buildInstall("pipeline");
    Pipeline p(configFor(root));
    p.scan();
    auto& s = p.session();

    CHECK_EQ(s.loadOrder.size(), size_t(4));
    CHECK_EQ(s.plugins[s.loadOrder[0]].name, std::string("Fallout4.esm"));
    CHECK_EQ(s.findPlugin("ModA.esp")->eligibility, Eligibility::Eligible);
    CHECK_EQ(s.findPlugin("ModB.esp")->eligibility, Eligibility::Eligible);
    CHECK_EQ(s.findPlugin("ModC.esp")->eligibility, Eligibility::Ineligible);
    CHECK_EQ(s.findPlugin("Fallout4.esm")->eligibility, Eligibility::Retained);
    CHECK(s.assets.find("meshes\\moda\\gun.nif") != nullptr);

    p.analyse();
    const auto* conflicts = p.conflicts();
    FormKey pistol{s.findPlugin("Fallout4.esm")->index, 0x1000};
    const auto* entry = conflicts->find(pistol);
    CHECK(entry != nullptr);
    CHECK_EQ(int(entry->type), int(ConflictType::HardConflict));
    CHECK_EQ(entry->chain.size(), size_t(4));
    bool fullContested = false, localizedResolved = false;
    for (const auto& f : entry->fields) {
        if (f.label == "FULL") {
            fullContested = f.hard;
            // The localized base resolves to text, and ModB's inline copy compares equal to it.
            localizedResolved = f.cells[0].value == "\"10mm Pistol\"" && f.cells[2].value == f.cells[0].value &&
                                f.result == "\"Pistol (Mod C)\"";
        }
    }
    CHECK(fullContested);
    CHECK(localizedResolved);
    for (const auto& f : entry->fields)
        if (f.label == "KWDA")
            // ModB has ModA as a master and drops both ModA's keyword and BaseKeyword2: compared with the
            // version it was made against (ModA's), both are deliberate removals.
            CHECK(f.result.find("ModA_Keyword") == std::string::npos && f.result.find("BaseKeyword2") == std::string::npos);

    CHECK(p.compile());
    const auto* compiled = p.compiledOutput();
    CHECK_EQ(compiled->compiledPlugins.size(), size_t(2));
    CHECK_EQ(compiled->mappings.size(), size_t(3)); // ModA keyword, gun, recipe
    CHECK(std::find(compiled->archivesToRegister.begin(), compiled->archivesToRegister.end(), "ModA - Main.ba2") !=
          compiled->archivesToRegister.end());
    CHECK_EQ(p.validation()->errors, uint64_t(0));

    auto result = p.exportOutputs();
    CHECK(!result.pluginFiles.empty());
    CHECK_EQ(p.validation()->errors, uint64_t(0));
    CHECK(std::filesystem::exists(result.formMap));
    // One file per format holds every report; the per-report files are gone.
    CHECK(std::filesystem::exists(root / "Reports" / "Multiplexer Report.html"));
    CHECK(std::filesystem::exists(root / "Reports" / "Multiplexer Report.txt"));
    CHECK(std::filesystem::exists(root / "Reports" / "Multiplexer Report.json"));
    CHECK(!std::filesystem::exists(root / "Reports" / "ConflictReport.html"));
    {
        auto slurp = [](const std::filesystem::path& f) {
            std::ifstream in(f, std::ios::binary);
            return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        };
        const auto html = slurp(root / "Reports" / "Multiplexer Report.html");
        for (const char* id : {"id=\"validation\"", "id=\"compilation\"", "id=\"conflict\"", "href=\"#dependency\""})
            CHECK(html.find(id) != std::string::npos);
        CHECK(html.find("<header><h1>Validation Report</h1>") != std::string::npos);
        const auto json = slurp(root / "Reports" / "Multiplexer Report.json");
        CHECK(json.rfind("{\"reports\": [", 0) == 0);
        CHECK(json.find("\"report\": \"Validation\"") != std::string::npos ||
              json.find("\"report\":\"Validation\"") != std::string::npos);
    }

    OutputSet out(result.pluginFiles);
    const auto* kw = out.byEditorId("ModA_Keyword");
    const auto* gun = out.byEditorId("ModA_Gun");
    const auto* recipe = out.byEditorId("co_ModA_Gun");
    const auto* list = out.byEditorId("WeaponList");
    const auto* loot = out.byEditorId("LootPistols");
    const auto* pistolOut = out.byEditorId("Pistol10mm");
    CHECK(kw && gun && recipe && list && loot && pistolOut);
    CHECK(out.byEditorId("BaseKeyword") == nullptr); // untouched by compiled plugins

    auto kwId = out.identity(*kw);
    auto gunId = out.identity(*gun);
    CHECK(kwId.first.rfind("Dummy_Plugin_", 0) == 0);

    // References inside the new gun point at the new keyword.
    auto kwda = gun->record.find(Signature("KWDA"));
    CHECK(kwda && kwda->data.size() == 4);
    CHECK(out.resolve(*gun, loadLE<uint32_t>(kwda->data.data())) == kwId);
    auto dnam = gun->record.find(Signature("DNAM"));
    CHECK(out.resolve(*gun, loadLE<uint32_t>(dnam->data.data())) == std::make_pair(std::string("Fallout4.esm"), 0x900u));
    CHECK_EQ(int(dnam->data[10]), 0x22);

    // Script properties were rewritten too.
    auto layout = decodeLayout(RecordDefinitions::get(), Signature("WEAP"), gun->record.subrecords);
    size_t vmadToKeyword = 0, vmadToBase = 0;
    for (const auto& slot : layout.formIdSlots) {
        const auto& sr = gun->record.subrecords[slot.sub];
        if (sr.signature != Signature("VMAD"))
            continue;
        auto target = out.resolve(*gun, loadLE<uint32_t>(sr.data.data() + slot.offset));
        if (target == kwId)
            ++vmadToKeyword;
        if (target == std::make_pair(std::string("Fallout4.esm"), 0x800u))
            ++vmadToBase;
    }
    CHECK_EQ(vmadToKeyword, size_t(2));
    CHECK_EQ(vmadToBase, size_t(1));

    // Recipe: created object, workbench keyword, condition perk.
    CHECK(out.resolve(*recipe, loadLE<uint32_t>(recipe->record.find(Signature("CNAM"))->data.data())) == gunId);
    auto ctda = recipe->record.find(Signature("CTDA"));
    CHECK(out.resolve(*recipe, loadLE<uint32_t>(ctda->data.data() + 12)) ==
          std::make_pair(std::string("Fallout4.esm"), 0x1300u));

    // Form list override keeps the base entry and adds the compiled gun.
    CHECK(out.identity(*list) == std::make_pair(std::string("Fallout4.esm"), 0x1100u));
    std::vector<std::pair<std::string, uint32_t>> entries;
    for (const auto* lnam : list->record.findAll(Signature("LNAM")))
        entries.push_back(out.resolve(*list, loadLE<uint32_t>(lnam->data.data())));
    CHECK_EQ(entries.size(), size_t(2));
    CHECK(entries[1] == gunId);

    // Leveled list: count regenerated, compiled gun entry rewritten.
    CHECK_EQ(int(loot->record.find(Signature("LLCT"))->data[0]), 2);
    auto lvlos = loot->record.findAll(Signature("LVLO"));
    CHECK(out.resolve(*loot, loadLE<uint32_t>(lvlos[1]->data.data() + 4)) == gunId);

    // The contested pistol: merged over the retained ModC winner.
    CHECK(out.identity(*pistolOut) == std::make_pair(std::string("Fallout4.esm"), 0x1000u));
    CHECK_EQ(text(pistolOut->record.find(sig::FULL)), std::string("Pistol (Mod C)")); // last changer of a hard conflict
    auto pk = pistolOut->record.find(Signature("KWDA"));
    CHECK_EQ(pk->data.size(), size_t(4)); // base keyword only; ModB (made against ModA) removed the other two
    CHECK(out.resolve(*pistolOut, loadLE<uint32_t>(pk->data.data())) == std::make_pair(std::string("Fallout4.esm"), 0x800u));
    CHECK_EQ(int(pistolOut->record.find(Signature("KSIZ"))->data[0]), 1);
    CHECK_EQ(int(pistolOut->record.find(Signature("DNAM"))->data[10]), 0x33); // ModB's data edit kept

    // Database contains the analysis.
    auto* db = p.database();
    CHECK(db != nullptr);
    CHECK_EQ(*db->scalar("SELECT COUNT(*) FROM Plugins WHERE eligibility = 'Eligible'"), int64_t(2));
    CHECK(*db->scalar("SELECT COUNT(*) FROM Conflicts WHERE conflict_type = 3") >= 1);
    CHECK_EQ(*db->scalar("SELECT COUNT(*) FROM FormMappings"), int64_t(3));
    CHECK(*db->scalar("SELECT COUNT(*) FROM ConflictFields") > 0);

    // Recompiling reuses the previous FormIDs (save-game stability).
    std::map<std::string, std::pair<std::string, uint32_t>> first;
    for (const auto& m : compiled->mappings)
        first[m.editorId] = {m.outputPlugin, m.objectId};
    Pipeline again(configFor(root));
    again.scan();
    again.analyse();
    CHECK(again.compile());
    for (const auto& m : again.compiledOutput()->mappings)
        CHECK(first[m.editorId] == std::make_pair(m.outputPlugin, m.objectId));
}

// Previewing inactive plugins reads them apart from the load order: the build sees exactly the same records,
// and each inactive plugin gets what it would bring if enabled (conflicts, missing masters, an estimate).
TEST(scan_previews_inactive_plugins_without_touching_the_build)
{
    auto root = buildInstall("inactive_preview");
    auto data = root / "Game" / "Data";
    // Not in plugins.txt: inactive.
    writePlugin(data / "Spare.esp", {"Fallout4.esm"},
                {record("WEAP", 0x00001000, {zs("EDID", "Pistol10mm"), zs("FULL", "Spare Pistol")}),
                 record("KYWD", 0x01000800, {zs("EDID", "SpareKeyword")})});
    writePlugin(data / "Needs.esp", {"Fallout4.esm", "Missing.esm"},
                {record("KYWD", 0x02000800, {zs("EDID", "NeedsKeyword")})});
    writePlugin(data / "Keeps.esp", {"Fallout4.esm"}, {record("NOCM", 0x01000800, {zs("EDID", "KeepsObstacles")})});

    auto cfg = configFor(root);
    Pipeline plain(cfg);
    plain.scan();
    CHECK(plain.inactivePreview().empty());
    const size_t records = plain.session().records.size();
    const size_t active = plain.session().loadOrder.size();

    cfg.scan.previewInactive = true;
    Pipeline p(cfg);
    p.scan();
    CHECK_EQ(p.session().records.size(), records);
    CHECK_EQ(p.session().loadOrder.size(), active);
    CHECK(!p.session().findPlugin("Spare.esp")->active);

    std::map<std::string, InactivePreviewRow> rows;
    for (const auto& r : p.inactivePreview())
        rows[r.name] = r;
    CHECK(rows.count("Spare.esp") && rows.count("Needs.esp") && rows.count("Keeps.esp"));
    const auto& spare = rows["Spare.esp"];
    CHECK_EQ(spare.records, size_t(2));
    CHECK_EQ(spare.newRecords, size_t(1));
    CHECK_EQ(spare.overrides, size_t(1));
    CHECK_EQ(spare.conflicts, size_t(1)); // the pistol ModA, ModB and ModC change too
    CHECK(!spare.conflictsWith.empty() && spare.conflictsWith[0].first == "ModC.esp"); // today's winner
    CHECK(spare.missingMasters.empty());
    CHECK(spare.likelyCompiles);

    const auto& needs = rows["Needs.esp"];
    CHECK(!needs.likelyCompiles);
    CHECK(needs.missingMasters.size() == 1 && needs.missingMasters[0] == "Missing.esm");
    CHECK(needs.reason.find("Missing.esm") != std::string::npos);

    const auto& keeps = rows["Keeps.esp"];
    CHECK(!p.session().defs.isCompilable(Signature::fromString("NOCM")));
    CHECK(!keeps.likelyCompiles);
    CHECK(keeps.reason.find("NOCM") != std::string::npos);

    // Written to the database; a scan without the preview empties the table.
    {
        db::Database db(cfg.databasePath);
        auto st = db.prepare("SELECT likely_compiles, conflicts_with FROM InactivePreview WHERE plugin = 'Spare.esp'");
        CHECK(st.step());
        CHECK_EQ(st.columnInt(0), int64_t(1));
        CHECK(st.columnText(1).find("ModC.esp (1)") != std::string::npos);
    }
    cfg.scan.previewInactive = false;
    Pipeline again(cfg);
    again.scan();
    {
        db::Database db(cfg.databasePath);
        auto st = db.prepare("SELECT COUNT(*) FROM InactivePreview");
        CHECK(st.step());
        CHECK_EQ(st.columnInt(0), int64_t(0));
    }
}

TEST(pipeline_allocation_strategies_respect_dependencies)
{
    auto root = buildInstall("strategies");
    for (auto strategy : {AllocationStrategy::ByRecordType, AllocationStrategy::Balanced, AllocationStrategy::UserDefined}) {
        auto cfg = configFor(root);
        cfg.databasePath.clear();
        cfg.compile.strategy = strategy;
        cfg.compile.lightOutputsWhenPossible = true;
        cfg.compile.rules = {{"KYWD", 10}}; // forces keywords last: dependants must follow
        cfg.exportOptions.outputDirectory = root / ("Out" + std::to_string(int(strategy)));
        Pipeline p(cfg);
        p.scan();
        p.analyse();
        CHECK(p.compile());
        const auto* c = p.compiledOutput();
        for (const auto& e : c->records)
            for (auto d : e.deps)
                CHECK(c->records[d].output <= e.output);
        auto result = p.exportOutputs();
        CHECK_EQ(p.validation()->errors, uint64_t(0));
        for (const auto& op : c->outputs)
            if (!op.records.empty())
                CHECK(op.light);
        if (strategy == AllocationStrategy::UserDefined) {
            OutputSet out(result.pluginFiles);
            CHECK_EQ(out.byEditorId("ModA_Keyword")->plugin, std::string("Dummy_Plugin_10.esp"));
        }
    }
}

TEST(pipeline_skips_overrides_identical_to_retained_state)
{
    auto root = buildInstall("itm");
    // ModD only carries an identical copy of a Fallout4.esm record (an ITM) plus one new record.
    writePlugin(root / "Game" / "Data" / "ModD.esp", {"Fallout4.esm"},
                {record("KYWD", 0x00000801, {zs("EDID", "BaseKeyword2")}),
                 record("KYWD", 0x01000800, {zs("EDID", "ModD_Keyword")})});
    writeFile(root / "plugins.txt", "*ModA.esp\n*ModB.esp\n*ModC.esp\n*ModD.esp\n");
    auto cfg = configFor(root);
    cfg.databasePath.clear();
    Pipeline p(cfg);
    p.scan();
    p.analyse();
    CHECK(p.compile());
    const auto* c = p.compiledOutput();
    FormKey itm{p.session().findPlugin("Fallout4.esm")->index, 0x801};
    CHECK(c->indexByKey.count(itm) == 0); // not carried into the output
    CHECK(c->identicalToRetained >= 1);
    FormKey added{p.session().findPlugin("ModD.esp")->index, 0x800};
    CHECK(c->indexByKey.count(added) == 1);
    CHECK_EQ(p.validation()->errors, uint64_t(0));
}

TEST(pipeline_no_merge_and_exclusions)
{
    auto root = buildInstall("nomerge");
    auto cfg = configFor(root);
    cfg.databasePath.clear();
    cfg.compile.mergeCompatible = false;
    cfg.analysis.excludedPlugins = {"ModB.esp"};
    Pipeline p(cfg);
    p.scan();
    CHECK_EQ(p.session().findPlugin("ModB.esp")->eligibility, Eligibility::Retained);
    // ModB keeps ModA as a master, so ModA must stay too.
    CHECK_EQ(p.session().findPlugin("ModA.esp")->eligibility, Eligibility::Ineligible);
    p.analyse();
    CHECK(p.compile());
    CHECK(p.compiledOutput()->empty());
}

TEST(mo2_instance_and_virtual_file_system)
{
    auto root = tempDir("mo2");
    auto game = root / "Game";
    writePlugin(game / "Data" / "Fallout4.esm", {}, {record("KYWD", 0x800, {zs("EDID", "K")})}, ESM);
    writeFile(game / "Data" / "textures" / "a.dds", "base");
    auto inst = root / "MO2";
    writeFile(inst / "ModOrganizer.ini", "[General]\ngamePath=@ByteArray(" + pathToUtf8(game) +
                                             ")\nselected_profile=@ByteArray(Default)\n[Settings]\n");
    writeFile(inst / "profiles" / "Default" / "modlist.txt",
              "# This file was automatically generated by Mod Organizer.\n+ModHigh\n-Disabled Mod\n+ModLow\n"
              "*DLC: Far Harbor\n+Tools_separator\n");
    writeFile(inst / "profiles" / "Default" / "plugins.txt", "*ModLow.esp\n*ModHigh.esp\nUnused.esp\n");
    writePlugin(inst / "mods" / "ModLow" / "ModLow.esp", {"Fallout4.esm"}, {record("KYWD", 0x01000800, {zs("EDID", "L")})});
    writePlugin(inst / "mods" / "ModHigh" / "ModHigh.esp", {"Fallout4.esm"},
                {record("KYWD", 0x00000800, {zs("EDID", "K2")})});
    writeFile(inst / "mods" / "ModLow" / "textures" / "a.dds", "low");
    writeFile(inst / "mods" / "ModHigh" / "textures" / "a.dds", "high");
    writeFile(inst / "mods" / "Disabled Mod" / "textures" / "a.dds", "disabled");
    writeFile(inst / "overwrite" / "textures" / "b.dds", "ow");
    // A script in ModLow's archive refers to ModHigh.esp by name.
    BinaryWriter pex;
    pex.write<uint32_t>(0xFA57C0DE);
    pex.write<uint16_t>(0x0903);
    pex.write<uint16_t>(2);
    pex.write<uint64_t>(0);
    pex.writeWString("x.psc");
    pex.writeWString("u");
    pex.writeWString("m");
    pex.write<uint16_t>(1);
    pex.writeWString("ModHigh.esp");
    writeGeneralBa2(inst / "mods" / "ModLow" / "ModLow - Main.ba2", {{"scripts\\x.pex", pex.take()}}, false);

    PipelineConfig cfg;
    cfg.install.kind = InstallKind::ModOrganizer2;
    cfg.install.mo2Path = inst;
    cfg.install.iniDirectory = root / "ini";
    Pipeline p(cfg);
    p.scan();
    auto& s = p.session();
    CHECK_EQ(s.install.mods.size(), size_t(3));
    CHECK_EQ(s.install.enabledModCount(), size_t(2));
    const auto* a = s.vfs.find("textures\\a.dds");
    CHECK(a != nullptr);
    CHECK_EQ(a->sources.size(), size_t(3)); // Data, ModLow, ModHigh (disabled mod excluded)
    CHECK_EQ(s.vfs.winnerName(*a), std::string("ModHigh"));
    CHECK(s.vfs.find("textures\\b.dds") != nullptr);
    CHECK_EQ(s.findPlugin("ModLow.esp")->sourceMod, std::string("ModLow"));
    CHECK(s.findPlugin("ModLow.esp")->active);
    CHECK(s.assets.find("textures\\a.dds")->conflicting());
    CHECK(s.assets.find("scripts\\x.pex") != nullptr);
    CHECK_EQ(s.findPlugin("ModHigh.esp")->eligibility, Eligibility::Ineligible);
    CHECK_EQ(s.findPlugin("ModLow.esp")->eligibility, Eligibility::Eligible);
    // ModHigh overrides a Fallout4.esm record; ModLow injects nothing.
    CHECK_EQ(s.findPlugin("ModHigh.esp")->overrides, 1u);
}

namespace {

void writeModB(const std::filesystem::path& data, bool extraLoot)
{
    std::vector<Subrecord> loot = {zs("EDID", "LootPistols"), raw("LLCT", {static_cast<uint8_t>(extraLoot ? 3 : 2)}),
                                   lvlo(1, 0x1000, 1), lvlo(5, 0x01000801, 1)};
    if (extraLoot)
        loot.push_back(lvlo(10, 0x01000801, 2));
    writePlugin(data / "ModB.esp", {"Fallout4.esm", "ModA.esp"},
                {
                    record("WEAP", 0x00001000,
                           {zs("EDID", "Pistol10mm"), zs("FULL", "10mm Pistol"), zs("MODL", "Weapons\\Missing.nif"),
                            u32("KSIZ", 1), formIds("KWDA", {0x800}), weaponData(0x900, 0x33)}),
                    record("FLST", 0x00001100, {zs("EDID", "WeaponList"), formIds("LNAM", {0x1000}),
                                                formIds("LNAM", {0x01000801})}),
                    record("LVLI", 0x00001200, std::move(loot)),
                });
}

} // namespace

// ---- Build cache across app updates ------------------------------------------------------------------------

// Everything a build produces that the cache could affect: scan, conflicts, validation, FormID mappings and the
// exported plugins' bytes.
struct BuildDigest {
    size_t records = 0, groups = 0;
    std::vector<std::string> conflicts, validation, mappings;
    std::map<std::string, std::vector<uint8_t>> plugins;
    bool operator==(const BuildDigest&) const = default;
};

BuildDigest runAndDigest(Pipeline& p)
{
    BuildDigest d;
    p.scan();
    p.analyse();
    const bool ok = p.compile();
    CHECK(ok);
    const auto& s = p.session();
    d.records = s.records.size();
    d.groups = s.groups.size();
    for (const auto& e : p.conflicts()->entries) {
        std::string line = s.pluginName(e.key.origin) + ":" + std::to_string(e.key.objectId) + "|" +
                           std::to_string(int(e.type)) + "|" + s.pluginName(e.winner) + "|" + e.summary + "|" +
                           std::to_string(e.fields.size());
        for (const auto& c : e.changes)
            line += "|" + c.changeId + ":" + std::to_string(int(c.cls)) + ":" + std::to_string(int(c.status));
        d.conflicts.push_back(line);
    }
    for (const auto& is : p.validation()->issues)
        d.validation.push_back(std::to_string(int(is.severity)) + "|" + is.category + "|" + is.message + "|" +
                               is.plugin + "|" + is.formId);
    for (const auto& m : p.compiledOutput()->mappings)
        d.mappings.push_back(m.sourcePlugin + ":" + std::to_string(m.sourceObjectId) + "->" + m.outputPlugin + ":" +
                             std::to_string(m.objectId) + " " + m.editorId);
    for (auto* v : {&d.conflicts, &d.validation, &d.mappings})
        std::sort(v->begin(), v->end());
    for (const auto& f : p.exportOutputs().pluginFiles) {
        std::ifstream in(f, std::ios::binary);
        d.plugins[pathToUtf8(f.filename())] = std::vector<uint8_t>(std::istreambuf_iterator<char>(in), {});
    }
    CHECK(!d.plugins.empty());
    return d;
}

// A configuration with its own results database, cache and output folder (runs do not see each other's builds).
PipelineConfig cacheRun(const std::filesystem::path& root, const std::string& name, bool useCache = true)
{
    auto cfg = configFor(root);
    cfg.databasePath = root / (name + ".sqlite");
    cfg.cachePath = root / "shared.cache.sqlite";
    cfg.exportOptions.outputDirectory = root / ("Output_" + name);
    cfg.reportDirectory = root / ("Reports_" + name);
    cfg.useCache = useCache;
    return cfg;
}

const BuildCache::ComponentState* component(const Pipeline& p, const std::string& table)
{
    for (const auto& c : p.cache()->components())
        if (c.table == table)
            return &c;
    return nullptr;
}

// An app update that leaves a component's code alone keeps that component; one that changes it empties only
// that component; results are the same as with no cache at all.
TEST(build_cache_components_survive_unrelated_updates)
{
    auto root = buildInstall("cache_versions");
    Pipeline cold(cacheRun(root, "nocache", false));
    const BuildDigest expected = runAndDigest(cold);

    {
        Pipeline first(cacheRun(root, "first"));
        CHECK(runAndDigest(first) == expected); // cold cache: everything computed and stored
        for (const auto& c : first.cache()->components())
            CHECK(c.reset); // a new cache file: nothing stored yet
    }
    {
        // Same component versions (any app update that changes none of their code): everything reused.
        Pipeline warm(cacheRun(root, "warm"));
        CHECK(runAndDigest(warm) == expected);
        for (const auto& c : warm.cache()->components()) {
            CHECK(!c.reset);
            CHECK(c.entries > 0);
        }
        for (auto pi : warm.session().loadOrder)
            CHECK(warm.session().plugins[pi].fromCache);
        CHECK_EQ(warm.conflicts()->reusedGroups, warm.conflicts()->analysedGroups);
        CHECK_EQ(warm.compiledOutput()->mergesComputed, size_t(0));
        CHECK(warm.cache()->edges.hits > 0);
        CHECK_EQ(warm.cache()->edges.misses.load(), uint64_t(0));
    }
    {
        // The merge code changed: merges are emptied and computed again; the plugin index, references and
        // conflict analyses are kept.
        auto cfg = cacheRun(root, "mergechange");
        cfg.cacheVersions.merges += "-changed";
        Pipeline p(cfg);
        CHECK(runAndDigest(p) == expected);
        CHECK(component(p, "merges")->reset);
        for (const char* kept : {"PluginIndex", "edges", "conflicts"})
            CHECK(!component(p, kept)->reset);
        for (auto pi : p.session().loadOrder)
            CHECK(p.session().plugins[pi].fromCache);
        CHECK_EQ(p.conflicts()->reusedGroups, p.conflicts()->analysedGroups);
        CHECK_EQ(p.compiledOutput()->mergesReused, size_t(0));
        CHECK(p.compiledOutput()->mergesComputed > 0);
        CHECK_EQ(p.cache()->edges.misses.load(), uint64_t(0));
    }
    {
        // The plugin reading code changed: plugins are parsed again; what is keyed by their content is kept.
        auto cfg = cacheRun(root, "indexchange");
        cfg.cacheVersions = CacheVersions::current();
        cfg.cacheVersions.merges += "-changed"; // as stored by the previous run
        cfg.cacheVersions.pluginIndex += "-changed";
        Pipeline p(cfg);
        CHECK(runAndDigest(p) == expected);
        CHECK(component(p, "PluginIndex")->reset);
        CHECK(!component(p, "conflicts")->reset && !component(p, "merges")->reset);
        for (auto pi : p.session().loadOrder)
            CHECK(!p.session().plugins[pi].fromCache);
        CHECK_EQ(p.conflicts()->reusedGroups, p.conflicts()->analysedGroups);
        CHECK_EQ(p.compiledOutput()->mergesComputed, size_t(0));
    }
    {
        // A cache written before components had versions is emptied once, whole.
        auto cfg = cacheRun(root, "legacy");
        {
            db::Database db(cfg.cachePath);
            db.exec("INSERT OR REPLACE INTO Info(key, value) VALUES('version', '15')");
        }
        Pipeline p(cfg);
        CHECK(runAndDigest(p) == expected);
        for (const auto& c : p.cache()->components())
            CHECK(c.reset);
        db::Database db(cfg.cachePath);
        CHECK_EQ(db.scalar("SELECT COUNT(*) FROM Info WHERE key = 'version'").value_or(-1), int64_t(0));
    }
}

// What a result depends on decides what is computed again: options, load order and record definitions each
// invalidate exactly the results keyed by them.
TEST(build_cache_invalidates_exactly_what_changed)
{
    auto root = buildInstall("cache_inputs");
    {
        Pipeline p(cacheRun(root, "seed"));
        runAndDigest(p);
    }
    {
        // A conflict option: every conflict analysed again, merges and the plugin index kept.
        auto cfg = cacheRun(root, "conflictoption");
        cfg.conflicts.analyseAllRecordTypes = !cfg.conflicts.analyseAllRecordTypes;
        Pipeline p(cfg);
        runAndDigest(p);
        CHECK_EQ(p.conflicts()->reusedGroups, size_t(0));
        CHECK_EQ(p.compiledOutput()->mergesComputed, size_t(0));
        for (auto pi : p.session().loadOrder)
            CHECK(p.session().plugins[pi].fromCache);
    }
    {
        // A merge option: merges computed again, conflicts kept.
        auto cfg = cacheRun(root, "mergeoption");
        cfg.compile.mergeCompatible = false;
        Pipeline p(cfg);
        p.scan();
        p.analyse();
        p.compile();
        CHECK_EQ(p.conflicts()->reusedGroups, p.conflicts()->analysedGroups);
        CHECK_EQ(p.compiledOutput()->mergesReused, size_t(0));
    }
    {
        // Load order: chains where ModB and ModC trade places are analysed again; the others are kept, and no
        // plugin is parsed again.
        writeFile(root / "plugins.txt", "# test\n*ModA.esp\n*ModC.esp\n*ModB.esp\n");
        Pipeline p(cacheRun(root, "order"));
        p.scan();
        p.analyse();
        for (auto pi : p.session().loadOrder)
            CHECK(p.session().plugins[pi].fromCache);
        CHECK(p.conflicts()->reusedGroups > 0);
        CHECK(p.conflicts()->reusedGroups < p.conflicts()->analysedGroups);
        size_t both = 0;
        for (const auto& e : p.conflicts()->entries) {
            const auto has = [&](const char* n) {
                return std::find(e.chain.begin(), e.chain.end(), p.session().findPlugin(n)->index) != e.chain.end();
            };
            both += has("ModB.esp") && has("ModC.esp");
        }
        CHECK_EQ(p.conflicts()->analysedGroups - p.conflicts()->reusedGroups, both);
        writeFile(root / "plugins.txt", "# test\n*ModA.esp\n*ModB.esp\n*ModC.esp\n");
    }
    {
        // Record definitions (another runtime's): every analysis computed again; the plugin index (raw record
        // headers, independent of the definitions) kept.
        auto cfg = cacheRun(root, "definitions");
        cfg.install.runtime = RuntimeProfile::NextGen;
        CHECK(RecordDefinitions::get(RuntimeProfile::NextGen).fingerprint() !=
              RecordDefinitions::get(RuntimeProfile::OldGen_1_10_163).fingerprint());
        Pipeline p(cfg);
        p.scan();
        p.analyse();
        for (auto pi : p.session().loadOrder)
            CHECK(p.session().plugins[pi].fromCache);
        CHECK_EQ(p.conflicts()->reusedGroups, size_t(0));
    }
    {
        // A plugin's content: its index is read again, and every chain holding a record whose bytes changed (here
        // only its leveled list: chains are keyed by each record's bytes, not the whole file) is computed again.
        writeModB(root / "Game" / "Data", true);
        Pipeline p(cacheRun(root, "content"));
        p.scan();
        p.analyse();
        p.compile();
        CHECK(!p.session().findPlugin("ModB.esp")->fromCache);
        CHECK(p.session().findPlugin("ModA.esp")->fromCache);
        CHECK_EQ(p.conflicts()->analysedGroups - p.conflicts()->reusedGroups, size_t(1));
        bool listAnalysed = false;
        for (const auto& e : p.conflicts()->entries)
            listAnalysed |= e.editorId == "LootPistols";
        CHECK(listAnalysed);
        CHECK(p.compiledOutput()->mergesComputed > 0);
        CHECK(p.compiledOutput()->mergesReused > 0);
    }
    {
        // And what the partly reused build produces is what a build without the cache produces.
        Pipeline cold(cacheRun(root, "contentcold", false));
        Pipeline warm(cacheRun(root, "contentwarm"));
        CHECK(runAndDigest(warm) == runAndDigest(cold));
    }
}

// Damaged entries are computed again (never reused, never fatal); a damaged cache file is set aside; a write
// that never committed leaves nothing behind.
TEST(build_cache_survives_damage_and_interrupted_writes)
{
    auto root = buildInstall("cache_damage");
    Pipeline cold(cacheRun(root, "nocache", false));
    const BuildDigest expected = runAndDigest(cold);
    const auto cfg = cacheRun(root, "seed");
    {
        Pipeline p(cfg);
        runAndDigest(p);
    }
    {
        db::Database db(cfg.cachePath);
        db.exec("UPDATE PluginIndex SET data = substr(data, 1, 12)");
        db.exec("UPDATE conflicts SET data = substr(data, 1, length(data) / 2)");
        db.exec("UPDATE merges SET data = randomblob(24)");
        db.exec("UPDATE edges SET data = X'00'");
    }
    {
        Pipeline p(cacheRun(root, "damaged"));
        CHECK(runAndDigest(p) == expected);
        for (auto pi : p.session().loadOrder)
            CHECK(!p.session().plugins[pi].fromCache);
        CHECK_EQ(p.conflicts()->reusedGroups, size_t(0));
        CHECK_EQ(p.compiledOutput()->mergesReused, size_t(0));
        CHECK(p.cache()->plugins.unreadable > 0);
        CHECK(p.cache()->conflicts.unreadable > 0);
        CHECK(p.cache()->edges.unreadable > 0);
    }
    {
        // The damaged entries were replaced: the next run reuses everything.
        Pipeline p(cacheRun(root, "repaired"));
        CHECK(runAndDigest(p) == expected);
        CHECK_EQ(p.conflicts()->reusedGroups, p.conflicts()->analysedGroups);
    }
    {
        // Not a database at all: set aside, started anew, the build is unaffected.
        { std::ofstream(cfg.cachePath, std::ios::binary | std::ios::trunc) << std::string(4096, 'x'); }
        for (const char* suffix : {"-wal", "-shm"})
            std::filesystem::remove(cfg.cachePath.string() + suffix);
        Pipeline p(cacheRun(root, "garbage"));
        CHECK(runAndDigest(p) == expected);
        CHECK(p.cache() != nullptr);
        CHECK(std::filesystem::exists(cfg.cachePath.string() + ".unreadable"));
    }
    {
        // A write that was never committed (the app closed or crashed mid-store) leaves no entry.
        const auto path = root / "interrupted.cache.sqlite";
        const std::vector<uint8_t> blob = {1, 2, 3, 4};
        {
            BuildCache c(path);
            c.begin();
            c.put("merges", 42, blob);
            c.put("conflicts", 43, blob);
        }
        BuildCache c(path);
        CHECK(!c.get("merges", 42).has_value());
        CHECK(!c.get("conflicts", 43).has_value());
        c.put("merges", 44, blob); // a committed one is there
        BuildCache again(path);
        CHECK(again.get("merges", 44).has_value());
    }
}

// Opening the cache reports how many entries each part keeps from a count stored as they are written,
// not by counting the rows (which reads the whole table). Writes and getMany read back in the keys' order.
TEST(build_cache_keeps_entry_counts_and_reads_many)
{
    const auto path = tempDir("cachecounts") / "counts.cache.sqlite";
    const std::vector<uint64_t> keys = {0x8000000000000001ULL, 5, 0x7FFFFFFFFFFFFFFFULL};
    const std::vector<std::vector<uint8_t>> blobs = {{1}, {2, 2}, {3, 3, 3}};
    auto entries = [](const BuildCache& c, const char* table) -> std::optional<uint64_t> {
        for (const auto& comp : c.components())
            if (comp.table == table)
                return comp.entries;
        return std::nullopt;
    };
    {
        BuildCache c(path);
        for (const auto& comp : c.components())
            CHECK(comp.reset); // new: every part starts emptied, its count from 0
        c.putMany("merges", keys, blobs);
        auto got = c.getMany("merges", {5, 0, 0x8000000000000001ULL, 77, 0x7FFFFFFFFFFFFFFFULL});
        CHECK(got[0] == blobs[1]);
        CHECK(!got[1].has_value()); // key 0: not looked up
        CHECK(got[2] == blobs[0]);
        CHECK(!got[3].has_value());
        CHECK(got[4] == blobs[2]);
    }
    {
        BuildCache c(path);
        CHECK(entries(c, "merges") == std::optional<uint64_t>(3));
        CHECK(entries(c, "conflicts") == std::optional<uint64_t>(0));
        c.clear();
    }
    BuildCache c(path);
    CHECK(entries(c, "merges") == std::optional<uint64_t>(0));
}

TEST(incremental_rebuild_reuses_unchanged_work)
{
    auto root = buildInstall("incremental");
    {
        Pipeline p(configFor(root));
        p.scan();
        p.analyse();
        CHECK(p.compile());
        p.exportOutputs();
        CHECK(p.changes().status == BuildStatus::UpToDate);
    }
    size_t candidates = 0;
    {
        // Nothing changed: every stage restores its previous work.
        Pipeline p(configFor(root));
        p.scan();
        CHECK(p.changes().status == BuildStatus::UpToDate);
        for (auto pi : p.session().loadOrder)
            CHECK(p.session().plugins[pi].fromCache);
        p.analyse();
        CHECK_EQ(p.conflicts()->reusedGroups, p.conflicts()->analysedGroups);
        CHECK(p.compile());
        CHECK_EQ(p.compiledOutput()->mergesComputed, size_t(0));
        candidates = p.compiledOutput()->mergesReused;
        CHECK(candidates > 0);
        auto r = p.exportOutputs();
        // Every export writes into a new folder of its own: all written anew.
        CHECK_EQ(r.writtenOutputs.size(), r.pluginFiles.size());
        CHECK(r.unchangedOutputs.empty());
        CHECK(!r.runName.empty());
    }
    // One plugin changes: only the chains it takes part in are rebuilt.
    writeModB(root / "Game" / "Data", true);
    {
        Pipeline p(configFor(root));
        p.scan();
        CHECK(!p.session().findPlugin("ModB.esp")->fromCache);
        CHECK(p.session().findPlugin("ModA.esp")->fromCache);
        const auto& ch = p.changes();
        CHECK(ch.status == BuildStatus::RequiresRebuild);
        CHECK_EQ(ch.updatedPlugins, size_t(1));
        CHECK(std::find(ch.affectedRecordTypes.begin(), ch.affectedRecordTypes.end(), "LVLI") != ch.affectedRecordTypes.end());
        CHECK(std::find(ch.unaffectedRecordTypes.begin(), ch.unaffectedRecordTypes.end(), "COBJ") !=
              ch.unaffectedRecordTypes.end());
        p.analyse();
        CHECK(p.compile());
        const auto* c = p.compiledOutput();
        CHECK(c->mergesComputed > 0);
        CHECK(c->mergesReused > 0); // ModA-only chains were not rebuilt
        CHECK_EQ(c->mergesComputed + c->mergesReused, candidates);
        auto r = p.exportOutputs();
        CHECK_EQ(r.writtenOutputs.size(), size_t(1));
        OutputSet out(r.pluginFiles);
        CHECK_EQ(out.byEditorId("LootPistols")->record.findAll(Signature("LVLO")).size(), size_t(3));
    }
}

// Translate previs files changes what the export writes, so switching it either way requires a rebuild
// (an export with it off removes the translated copies an earlier export wrote).
TEST(change_detection_tracks_previs_translation)
{
    auto root = buildInstall("changesprevis");
    auto on = configFor(root);
    auto off = on;
    off.compile.translatePrevis = false;
    auto build = [&](const PipelineConfig& c) {
        Pipeline p(c);
        p.scan();
        p.analyse();
        CHECK(p.compile());
        p.exportOutputs();
    };
    auto check = [&](const PipelineConfig& c) {
        Pipeline p(c);
        return p.checkForChanges().status;
    };
    build(on);
    CHECK(check(on) == BuildStatus::UpToDate);
    CHECK(check(off) == BuildStatus::RequiresRebuild); // on -> off
    build(off);
    CHECK(check(off) == BuildStatus::UpToDate);
    CHECK(check(on) == BuildStatus::RequiresRebuild); // off -> on
    const std::vector<std::string> none;
    CHECK(ChangeDetector::settingsHash(on.compile, none, "x", {}) != ChangeDetector::settingsHash(off.compile, none, "x", {}));
}

TEST(change_detection_reports_build_status)
{
    auto root = buildInstall("changes");
    auto cfg = configFor(root);
    {
        Pipeline p(cfg);
        p.scan();
        CHECK(p.changes().status == BuildStatus::NotBuilt);
        p.analyse();
        CHECK(p.compile());
        p.exportOutputs();
    }
    auto check = [&](PipelineConfig c) {
        Pipeline p(c);
        return p.checkForChanges();
    };
    CHECK(check(cfg).status == BuildStatus::UpToDate);

    // Asset-only change: the compiled records are still valid.
    writeFile(root / "Game" / "Data" / "textures" / "new" / "decal.dds", "texture");
    auto assetOnly = check(cfg);
    CHECK(assetOnly.status == BuildStatus::ChangesDetected);
    CHECK_EQ(assetOnly.updatedMods, size_t(1)); // the Data folder gained a file

    // Settings change requires a rebuild.
    auto changedSettings = cfg;
    changedSettings.compile.outputCount = 12;
    CHECK(check(changedSettings).status == BuildStatus::RequiresRebuild);

    // A new enabled plugin requires a rebuild.
    writePlugin(root / "Game" / "Data" / "NewWeapons.esp", {"Fallout4.esm"},
                {record("WEAP", 0x01000800, {zs("EDID", "NewGun")})});
    writeFile(root / "plugins.txt", "*ModA.esp\n*ModB.esp\n*ModC.esp\n*NewWeapons.esp\n");
    auto added = check(cfg);
    CHECK(added.status == BuildStatus::RequiresRebuild);
    CHECK_EQ(added.addedPlugins, size_t(1));

    // Deleting a generated plugin is detected too.
    std::filesystem::remove(*output::latestRun(output::Location{root / "Output", output::Layout::Package}) / "Data" /
                            "Dummy_Plugin_01.esp");
    auto missing = check(cfg);
    CHECK(std::any_of(missing.items.begin(), missing.items.end(),
                      [](const ChangeItem& i) { return i.category == "Output" && i.kind == "Missing"; }));
}

TEST(asset_trace_keeps_original_sources)
{
    auto root = buildInstall("assettrace");
    Pipeline p(configFor(root));
    p.scan();
    p.analyse();
    CHECK(p.compile());
    const auto& trace = p.assetTrace();
    const TracedAsset* gun = nullptr;
    const TracedAsset* missing = nullptr;
    for (const auto& a : trace.assets) {
        if (a.path == "meshes\\moda\\gun.nif")
            gun = &a;
        if (a.path == "meshes\\weapons\\missing.nif")
            missing = &a;
    }
    CHECK(gun && gun->found && !gun->loose);
    CHECK_EQ(gun->archive, std::string("ModA - Main.ba2"));
    CHECK_EQ(gun->archiveOwner, std::string("ModA.esp"));
    CHECK(gun->needsRegistration); // ModA is compiled: its archive loads through the generated INI
    CHECK(missing && !missing->found);
    CHECK(std::any_of(p.validation()->issues.begin(), p.validation()->issues.end(),
                      [](const ValidationIssue& i) { return i.category == "Missing Assets"; }));
    CHECK(*p.database()->scalar("SELECT COUNT(*) FROM RecordAssets WHERE archive = 'ModA - Main.ba2'") >= 1);
    // Nothing was copied: the output folder holds plugins and text files only.
    auto r = p.exportOutputs();
    for (const auto& entry : std::filesystem::recursive_directory_iterator(r.directory))
        CHECK(!iendsWith(pathToUtf8(entry.path()), ".nif") && !iendsWith(pathToUtf8(entry.path()), ".ba2"));
}

TEST(conflict_resolution_patch_merges_retained_chains)
{
    auto root = buildInstall("patch");
    auto data = root / "Game" / "Data";
    // Two plugins that stay in the load order (they contain cells) and edit the same records.
    writePlugin(data / "ModE.esp", {"Fallout4.esm"},
                {record("AMMO", 0x00000900, {zs("EDID", "Ammo10mm"), zs("FULL", "10mm Round (E)"),
                                             raw("DNAM", std::vector<uint8_t>(16, 0))}),
                 record("LVLI", 0x00001200,
                        {zs("EDID", "LootPistols"), raw("LLCT", {2}), lvlo(1, 0x1000, 1), lvlo(2, 0x900, 10)}),
                 record("NOCM", 0x01000800, {zs("EDID", "ModETopic")})});
    writePlugin(data / "ModF.esp", {"Fallout4.esm"},
                {record("AMMO", 0x00000900, {zs("EDID", "Ammo10mm"), zs("FULL", "10mm Round"),
                                             raw("DNAM", std::vector<uint8_t>(16, 7))}),
                 record("NOCM", 0x01000800, {zs("EDID", "ModFTopic")})});
    writeFile(root / "plugins.txt", "*ModA.esp\n*ModB.esp\n*ModC.esp\n*ModE.esp\n*ModF.esp\n");

    // Alongside compilation: chains with a compiled plugin go to the Dummy outputs,
    // chains of retained plugins only go to the patch.
    {
        auto cfg = configFor(root);
        cfg.databasePath.clear();
        cfg.compile.buildPatch = true;
        Pipeline p(cfg);
        p.scan();
        p.analyse();
        CHECK(p.compile());
        const auto* c = p.compiledOutput();
        CHECK(!c->compiledPlugins.empty());
        const auto* patch = c->patchOutput();
        CHECK(patch != nullptr);
        CHECK(patch->light);
        CHECK_EQ(patch->newRecords, 0u);
        FormKey ammo{p.session().findPlugin("Fallout4.esm")->index, 0x900};
        FormKey loot{p.session().findPlugin("Fallout4.esm")->index, 0x1200};
        CHECK(c->indexByKey.count(ammo) == 1);
        CHECK(c->records[c->indexByKey.at(ammo)].patch);
        CHECK_EQ(c->records[c->indexByKey.at(ammo)].output, patch->index);
        CHECK(c->indexByKey.count(loot) == 1);
        CHECK(!c->records[c->indexByKey.at(loot)].patch); // ModB is compiled
        CHECK_EQ(p.validation()->errors, uint64_t(0));
    }

    // Patch only: nothing is compiled and every merged chain goes to the patch.
    auto cfg = configFor(root);
    cfg.databasePath.clear();
    cfg.compile.patchOnly = true;
    Pipeline p(cfg);
    p.scan();
    p.analyse();
    CHECK(p.compile());
    const auto* c = p.compiledOutput();
    CHECK(c->compiledPlugins.empty());
    CHECK(c->mappings.empty());
    for (const auto& op : c->outputs)
        CHECK(op.patch || op.records.empty());
    CHECK(c->patchedRecords >= 2);
    CHECK_EQ(p.validation()->errors, uint64_t(0));

    auto result = p.exportOutputs();
    CHECK_EQ(result.pluginFiles.size(), size_t(1));
    CHECK_EQ(pathToUtf8(result.pluginFiles.at(0).filename()), std::string("Multiplexer_Patch.esp"));
    auto header = readPluginHeader(result.pluginFiles.at(0));
    CHECK(header.record.flags & RecordFlags::Light);

    OutputSet out(result.pluginFiles);
    // ModE's ammo name and ModF's ammo data are both kept.
    const auto* a = out.byEditorId("Ammo10mm");
    CHECK(a != nullptr);
    CHECK_EQ(text(a->record.find(Signature("FULL"))), std::string("10mm Round (E)"));
    CHECK_EQ(a->record.find(Signature("DNAM"))->data.at(0), uint8_t(7));
    CHECK(out.identity(*a) == std::make_pair(std::string("Fallout4.esm"), uint32_t(0x900)));
    // ModB's and ModE's leveled list additions are both kept.
    const auto* l = out.byEditorId("LootPistols");
    CHECK(l != nullptr);
    CHECK_EQ(l->record.findAll(Signature("LVLO")).size(), size_t(3));
    // Above the master limit the patch is split; every record still lands in exactly one patch.
    {
        auto small = configFor(root);
        small.databasePath.clear();
        small.compile.patchOnly = true;
        small.compile.patchMasterLimit = 2; // Fallout4.esm + one more
        Pipeline q(small);
        q.scan();
        q.analyse();
        CHECK(q.compile());
        const auto* split = q.compiledOutput();
        std::vector<std::string> names;
        size_t inPatches = 0;
        for (const auto& op : split->outputs)
            if (op.patch) {
                names.push_back(op.name);
                inPatches += op.records.size();
                CHECK(op.masterNames.size() <= 2);
                CHECK(op.light);
            }
        CHECK(names.size() >= 2);
        CHECK_EQ(names.at(0), std::string("Multiplexer_Patch.esp"));
        CHECK_EQ(names.at(1), std::string("Multiplexer_Patch_2.esp"));
        CHECK_EQ(inPatches, split->patchedRecords);
        CHECK_EQ(q.validation()->errors, uint64_t(0));
    }
    // Nothing was compiled, so nothing should be disabled.
    std::ifstream disable(result.disableList);
    std::string listed((std::istreambuf_iterator<char>(disable)), std::istreambuf_iterator<char>());
    CHECK(listed.find(".esp") == std::string::npos);
}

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
        // The Diagnostic Recorder: beside the package in the export's folder, never in its Data folder;
        // an export with it turned off has none.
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
        Pipeline p(cfg);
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

namespace {
std::vector<uint8_t> gridBytes(int32_t x, int32_t y)
{
    std::vector<uint8_t> b(12, 0);
    storeLE<int32_t>(b.data(), x);
    storeLE<int32_t>(b.data() + 4, y);
    return b;
}
} // namespace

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
    }
    for (const auto& f : result.pluginFiles)
        CHECK(checkLayout(PluginFile::load(f), true).problems.empty());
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

// ---- Filename references --------------------------------------------------------------------------
namespace {

// ModS.esp and ModT.esp each add one keyword (compilable), plus whatever files `files` writes.
std::filesystem::path referenceInstall(const std::string& name)
{
    auto root = buildInstall(name);
    auto data = root / "Game" / "Data";
    writePlugin(data / "ModS.esp", {"Fallout4.esm"}, {record("KYWD", 0x01000812, {zs("EDID", "ModS_Keyword")})});
    writePlugin(data / "ModT.esp", {"Fallout4.esm"}, {record("KYWD", 0x01000800, {zs("EDID", "ModT_Keyword")})});
    writeFile(root / "plugins.txt", "*ModA.esp\n*ModB.esp\n*ModC.esp\n*ModS.esp\n*ModT.esp\n");
    return root;
}

std::vector<const PluginReference*> referencesOf(const Session& s, const std::string& plugin)
{
    std::vector<const PluginReference*> out;
    const auto* p = s.findPlugin(plugin);
    for (const auto& r : s.nameReferences)
        if (p && r.plugin == p->index)
            out.push_back(&r);
    return out;
}

bool hasReason(const PluginInfo& p, const std::string& text)
{
    for (const auto& r : p.reasons)
        if (r.find(text) != std::string::npos)
            return true;
    return false;
}

std::vector<uint8_t> bytesOf(const std::string& s)
{
    return std::vector<uint8_t>(s.begin(), s.end());
}

std::string slurpFile(const std::filesystem::path& path)
{
    std::ifstream in(path, std::ios::binary);
    return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

const ReferenceScanner::PluginNames kNames = {{"mods.esp", 1}, {"modt.esp", 2}, {"modm.esm", 3}, {"modl.esl", 4},
                                              {"power mods.esp", 5}};

} // namespace

// 1. A plugin no file names: no references, no decision, eligible.
TEST(references_none)
{
    auto root = referenceInstall("refnone");
    Pipeline p(configFor(root));
    p.scan();
    p.analyse();
    const auto& s = p.session();
    CHECK(referencesOf(s, "ModS.esp").empty());
    CHECK(s.referenceDecisions.count(s.findPlugin("ModS.esp")->index) == 0);
    CHECK_EQ(s.findPlugin("ModS.esp")->eligibility, Eligibility::Eligible);
}

// 2. One reference in a comment line: safe, the plugin stays eligible without the Auto-Merger.
TEST(references_one_safe_text_reference)
{
    auto root = referenceInstall("refonesafe");
    writeFile(root / "Game" / "Data" / "F4SE" / "Plugins" / "RobCo_Patcher" / "keywords.ini",
              "; made for ModS.esp\nfilterByKeyword=Fallout4.esm|800\n");
    Pipeline p(configFor(root));
    p.scan();
    p.analyse();
    const auto& s = p.session();
    auto refs = referencesOf(s, "ModS.esp");
    CHECK_EQ(refs.size(), size_t(1));
    CHECK_EQ(refs[0]->cls, ReferenceClass::Safe);
    CHECK_EQ(refs[0]->context, std::string("comment"));
    CHECK_EQ(refs[0]->location, std::string("line 1"));
    CHECK_EQ(s.findPlugin("ModS.esp")->eligibility, Eligibility::Eligible);
    CHECK(hasReason(*s.findPlugin("ModS.esp"), "1 filename reference: 1 safe"));
}

// 3. Many safe references (comments, a Papyrus source, an unused script string): the number does not
//    matter, the plugin stays eligible.
TEST(references_many_safe)
{
    auto root = referenceInstall("refmanysafe");
    auto data = root / "Game" / "Data";
    std::string ini;
    for (int i = 0; i < 40; ++i)
        ini += "# ModS.esp note " + std::to_string(i) + "\n";
    writeFile(data / "F4SE" / "Plugins" / "RobCo_Patcher" / "notes.ini", ini);
    writeFile(data / "Scripts" / "Source" / "User" / "ModSQuest.psc",
              "Form f = Game.GetFormFromFile(0x812, \"ModS.esp\")\n");
    ScriptOptions unused;
    unused.unused = "ModS.esp";
    writeBytes(data / "Scripts" / "Other.pex", testScript(0x800, "Fallout4.esm", unused));
    Pipeline p(configFor(root));
    p.scan();
    p.analyse();
    const auto& s = p.session();
    auto refs = referencesOf(s, "ModS.esp");
    CHECK_EQ(refs.size(), size_t(42));
    for (const auto* r : refs)
        CHECK_EQ(r->cls, ReferenceClass::Safe);
    CHECK_EQ(s.findPlugin("ModS.esp")->eligibility, Eligibility::Eligible);
    const auto& d = s.referenceDecisions.at(s.findPlugin("ModS.esp")->index);
    CHECK_EQ(d.total, size_t(42));
    CHECK_EQ(d.cls, ReferenceClass::Safe);
}

// 4. Papyrus source: the game runs the compiled script, never the source.
TEST(references_psc_source)
{
    auto refs = ReferenceScanner::inspect(kNames, "scripts\\source\\user\\a.psc",
                                          bytesOf("Scriptname A\nForm f = Game.GetFormFromFile(0x812, \"ModS.esp\")\n"));
    CHECK_EQ(refs.size(), size_t(1));
    CHECK_EQ(refs[0].kind, ReferenceKind::Papyrus);
    CHECK_EQ(refs[0].cls, ReferenceClass::Safe);
    CHECK_EQ(refs[0].format, std::string("PSC"));
    CHECK_EQ(refs[0].location, std::string("line 2"));
}

// 5. Compiled scripts: each use of the name is classified by what the code does with it.
TEST(references_pex_uses)
{
    auto classes = [](const std::vector<PluginReference>& refs) {
        std::multiset<std::string> out;
        for (const auto& r : refs)
            out.insert(std::string(referenceClassName(r.cls)) + ":" + r.context);
        return out;
    };
    // Fixed FormID and a presence check: both rewritable, with the exact places to change.
    auto fixed = ReferenceScanner::inspect(kNames, "scripts\\a.pex", testScript(0x812, "ModS.esp"));
    CHECK(classes(fixed) == (std::multiset<std::string>{"Rewritable:Game.GetFormFromFile(00000812)",
                                                         "Rewritable:Game.IsPluginInstalled"}));
    for (const auto& r : fixed) {
        CHECK(r.pexStringOffset > 0);
        CHECK_EQ(r.location, std::string("TestScript.OnInit"));
    }
    // FormID from a variable: the new FormID cannot be supplied.
    ScriptOptions runtime;
    runtime.runtimeFormId = true;
    auto rt = ReferenceScanner::inspect(kNames, "scripts\\a.pex", testScript(0x812, "ModS.esp", runtime));
    CHECK(classes(rt).count("Unsafe:Game.GetFormFromFile") == 1);
    // The name assigned to a variable: its meaning is unknown.
    ScriptOptions assign;
    assign.assignName = true;
    auto as = ReferenceScanner::inspect(kNames, "scripts\\a.pex", testScript(0x812, "ModS.esp", assign));
    CHECK(classes(as).count("Safe:assignment, never used") == 1); // stored, never used: nothing depends on it
    // A script that does not read back exactly: unknown.
    auto bad = ReferenceScanner::inspect(kNames, "scripts\\a.pex", testScript(0x812, "ModS.esp", 1));
    CHECK_EQ(bad.size(), size_t(1));
    CHECK_EQ(bad[0].cls, ReferenceClass::Unknown);
    CHECK_EQ(bad[0].context, std::string("unreadable script"));
    // In the string table only: safe.
    ScriptOptions unused;
    unused.unused = "ModT.esp";
    auto un = ReferenceScanner::inspect(kNames, "scripts\\a.pex", testScript(0x812, "Fallout4.esm", unused));
    CHECK_EQ(un.size(), size_t(1));
    CHECK_EQ(un[0].cls, ReferenceClass::Safe);
    CHECK_EQ(un[0].context, std::string("string table"));
}

// 6. Folders the game finds by the plugin's name keep it out, with or without the Auto-Merger, unless
//    their files move with their records (voice, FaceGen); other folders and file names are unknown.
TEST(references_folder_and_path)
{
    auto root = referenceInstall("refpaths");
    auto data = root / "Game" / "Data";
    writeFile(data / "Meshes" / "Precombined" / "ModS.esp" / "00000812_0A1B2C3D_OC.nif", "x");
    writeFile(data / "Meshes" / "Precombined" / "ModS.esp" / "00000813_0A1B2C3D_OC.nif", "x");
    writeFile(data / "Meshes" / "Actors" / "Character" / "FaceGenData" / "FaceGeom" / "ModT.esp" / "00000812.nif", "x");
    writeFile(data / "Textures" / "ModT.esp_readme.txt", "x");
    writeFile(data / "Vis" / "ModT.esp" / "0000ABCD.uvd", "x");
    auto cfg = configFor(root);
    cfg.compile.autoMerge = true;
    Pipeline p(cfg);
    p.scan();
    p.analyse();
    const auto& s = p.session();
    auto refs = referencesOf(s, "ModS.esp");
    CHECK_EQ(refs.size(), size_t(1)); // one folder, not one per file
    CHECK_EQ(refs[0]->kind, ReferenceKind::Directory);
    // Read only for the plugin's own cells with precombine data, which the compiler refuses by
    // itself (Precombined Cell): ModS has none, so the folder is used by no cell.
    CHECK_EQ(refs[0]->cls, ReferenceClass::Safe);
    CHECK_EQ(refs[0]->location, std::string("2 files"));
    CHECK_EQ(refs[0]->context, std::string("precombined meshes"));
    CHECK_EQ(s.findPlugin("ModS.esp")->eligibility, Eligibility::Eligible);
    auto t = referencesOf(s, "ModT.esp");
    CHECK_EQ(t.size(), size_t(3));
    if (t.size() != 3)
        return;
    std::map<std::string, ReferenceClass> byContext;
    for (const auto* r : t)
        byContext[r->kind == ReferenceKind::FilePath ? std::string("file") : r->context] = r->cls;
    CHECK(byContext["file"] == ReferenceClass::Unknown);
    CHECK(byContext["previs data"] == ReferenceClass::Safe);
    CHECK(byContext["FaceGen meshes"] == ReferenceClass::Safe); // moved with its NPCs (N2)
    CHECK_EQ(s.findPlugin("ModT.esp")->eligibility, Eligibility::Ineligible);
}

// 6b. A folder named after the plugin under the asset roots (meshes, textures, materials, sound, music)
//     is Safe, other than the engine folders: the game loads those files only by the paths records and
//     meshes name. Elsewhere a folder is Safe when the plugin's records name every file in it by path.
TEST(references_folder_of_record_paths)
{
    auto root = referenceInstall("refrecordpaths");
    auto data = root / "Game" / "Data";
    writePlugin(data / "ModS.esp", {"Fallout4.esm"},
                {record("SCOL", 0x01000812, {zs("EDID", "ModS_Collection"), zs("MODL", "SCOL\\ModS.esp\\CM01000812.NIF")})});
    writePlugin(data / "ModT.esp", {"Fallout4.esm"},
                {record("SCOL", 0x01000800, {zs("EDID", "ModT_Collection"), zs("MODL", "SCOL\\ModT.esp\\CM01000800.NIF")})});
    writeFile(data / "Meshes" / "SCOL" / "ModS.esp" / "CM01000812.NIF", "nif");
    writeFile(data / "Meshes" / "SCOL" / "ModT.esp" / "CM01000800.NIF", "nif");
    writeFile(data / "Meshes" / "SCOL" / "ModT.esp" / "Unlisted.nif", "nif");
    Pipeline p(configFor(root));
    p.scan();
    p.analyse();
    const auto& s = p.session();
    auto refs = referencesOf(s, "ModS.esp");
    CHECK_EQ(refs.size(), size_t(1));
    if (!refs.empty())
        CHECK_EQ(refs[0]->cls, ReferenceClass::Safe);
    CHECK_EQ(s.findPlugin("ModS.esp")->eligibility, Eligibility::Eligible);
    auto t = referencesOf(s, "ModT.esp");
    CHECK_EQ(t.size(), size_t(1)); // a file nothing names in meshes\scol\ModT.esp\: never loaded either way
    if (!t.empty())
        CHECK_EQ(t[0]->cls, ReferenceClass::Safe);
    CHECK_EQ(s.findPlugin("ModT.esp")->eligibility, Eligibility::Eligible);
}

// 6c. A plugin name kept in a named constant (a property returning it, like a mod's table of plugin
//     names) is classified by the scripts reading the property: never read is Safe; read as
//     GetFormFromFile's file name or for a presence check, the reason says where.
TEST(references_named_constants_by_their_readers)
{
    for (const char* how : {"none", "gfff", "presence", "byname"}) {
        auto root = referenceInstall(std::string("refconst_") + how);
        auto data = root / "Game" / "Data";
        writeFile(data / "Scripts" / "Consts.pex", std::string(reinterpret_cast<const char*>(constantsScript("ModS.esp").data()), constantsScript("ModS.esp").size()));
        auto reader = readerScript(how);
        writeFile(data / "Scripts" / "Reader.pex", std::string(reinterpret_cast<const char*>(reader.data()), reader.size()));
        Pipeline p(configFor(root));
        p.scan();
        p.analyse();
        const auto refs = referencesOf(p.session(), "ModS.esp");
        CHECK_EQ(refs.size(), size_t(1));
        if (refs.empty())
            continue;
        const auto* r = refs[0];
        if (std::string(how) == "none") {
            CHECK_EQ(r->cls, ReferenceClass::Safe);
            CHECK(r->reason.find("no script in the load order reads") != std::string::npos);
            CHECK_EQ(p.session().findPlugin("ModS.esp")->eligibility, Eligibility::Eligible);
        } else if (std::string(how) == "gfff") {
            CHECK_EQ(r->cls, ReferenceClass::CompatibilityRequired);
            CHECK(r->reason.find("scripts\\reader.pex") != std::string::npos);
            CHECK(r->reason.find("GetFormFromFile with FormID 00000812") != std::string::npos);
        } else if (std::string(how) == "byname") {
            CHECK_EQ(r->cls, ReferenceClass::Unknown); // read by name at run time: meaning unknown
            CHECK(r->reason.find("GetPropertyValue") != std::string::npos);
        } else {
            // Only presence checks: rewritable. With the Auto-Merger the copy of Consts.pex names the
            // output plugin, and passes its checks.
            CHECK_EQ(r->cls, ReferenceClass::Rewritable);
            CHECK(r->reason.find("presence checks") != std::string::npos);
            auto cfg = configFor(root);
            cfg.compile.autoMerge = true;
            Pipeline q(cfg);
            q.scan();
            q.analyse();
            CHECK(q.compile());
            CHECK(q.compiledOutput()->isCompiled(q.session().findPlugin("ModS.esp")->index));
            auto result = q.exportOutputs();
            const auto copy = copyIn(result.directory, "scripts/consts.pex");
            CHECK(std::filesystem::exists(copy));
            std::ifstream in(copy, std::ios::binary);
            std::string bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
            CHECK(bytes.find(q.compiledOutput()->outputs.front().name) != std::string::npos);
        }
    }
}

// 6c''. A named constant whose readers join it into text: only logged, the constant stays rewritable;
//      passed on to other code, its meaning is unknown. A constant returned by a function
//      (API.GetPluginName()) is decided by that function's callers.
namespace {
std::vector<uint8_t> joinedReader(bool logged)
{
    const std::vector<std::string> strings = {"Joined", "", "OnInit", "None", "sPluginModS", "kConsts", "::temp1",
                                              "String", "::temp2", "Loading ", "Debug", "Trace", "::nonevar",
                                              "Other", "Use"};
    BinaryWriter o;
    o.write<uint16_t>(1); o.write<uint16_t>(1); o.write<uint8_t>(0); o.write<uint32_t>(0); o.write<uint16_t>(1);
    o.write<uint16_t>(0); o.write<uint16_t>(0); o.write<uint16_t>(0); // structs, variables, properties
    o.write<uint16_t>(1); o.write<uint16_t>(1); o.write<uint16_t>(1); // states, default state, functions
    o.write<uint16_t>(2); o.write<uint16_t>(3); o.write<uint16_t>(1); o.write<uint32_t>(0); o.write<uint8_t>(0);
    o.write<uint16_t>(0);                                                     // params
    o.write<uint16_t>(2); o.write<uint16_t>(6); o.write<uint16_t>(7); o.write<uint16_t>(8); o.write<uint16_t>(7);
    o.write<uint16_t>(3);
    auto ident = [&](uint16_t i) { o.write<uint8_t>(1); o.write<uint16_t>(i); };
    o.write<uint8_t>(0x1C); ident(4); ident(5); ident(6);                      // ::temp1 = kConsts.sPluginModS
    o.write<uint8_t>(0x1B); ident(8); o.write<uint8_t>(2); o.write<uint16_t>(9); ident(6); // "Loading " + ...
    o.write<uint8_t>(0x19); ident(logged ? 10 : 13); ident(logged ? 11 : 14); ident(12);
    o.write<uint8_t>(3); o.write<int32_t>(1); ident(8);                       // Debug.Trace / Other.Use
    return pexFile(strings, "Joined", o.take());
}

std::vector<uint8_t> apiScript()
{
    const std::vector<std::string> strings = {"API", "", "GetPluginName", "String", "sPluginModS", "kConsts", "::temp0"};
    BinaryWriter o;
    o.write<uint16_t>(1); o.write<uint16_t>(1); o.write<uint8_t>(0); o.write<uint32_t>(0); o.write<uint16_t>(1);
    o.write<uint16_t>(0); o.write<uint16_t>(0); o.write<uint16_t>(0);
    o.write<uint16_t>(1); o.write<uint16_t>(1); o.write<uint16_t>(1);
    o.write<uint16_t>(2); o.write<uint16_t>(3); o.write<uint16_t>(1); o.write<uint32_t>(0); o.write<uint8_t>(0);
    o.write<uint16_t>(0);
    o.write<uint16_t>(1); o.write<uint16_t>(6); o.write<uint16_t>(3);
    o.write<uint16_t>(2);
    auto ident = [&](uint16_t i) { o.write<uint8_t>(1); o.write<uint16_t>(i); };
    o.write<uint8_t>(0x1C); ident(4); ident(5); ident(6); // ::temp0 = kConsts.sPluginModS
    o.write<uint8_t>(0x1A); ident(6);                     // return ::temp0
    return pexFile(strings, "API", o.take());
}

std::vector<uint8_t> apiCaller()
{
    const std::vector<std::string> strings = {"Caller2", "", "OnInit", "None", "API", "GetPluginName", "::temp0",
                                              "String", "Game", "IsPluginInstalled", "::temp1", "Bool"};
    BinaryWriter o;
    o.write<uint16_t>(1); o.write<uint16_t>(1); o.write<uint8_t>(0); o.write<uint32_t>(0); o.write<uint16_t>(1);
    o.write<uint16_t>(0); o.write<uint16_t>(0); o.write<uint16_t>(0);
    o.write<uint16_t>(1); o.write<uint16_t>(1); o.write<uint16_t>(1);
    o.write<uint16_t>(2); o.write<uint16_t>(3); o.write<uint16_t>(1); o.write<uint32_t>(0); o.write<uint8_t>(0);
    o.write<uint16_t>(0);
    o.write<uint16_t>(2); o.write<uint16_t>(6); o.write<uint16_t>(7); o.write<uint16_t>(10); o.write<uint16_t>(11);
    o.write<uint16_t>(2);
    auto ident = [&](uint16_t i) { o.write<uint8_t>(1); o.write<uint16_t>(i); };
    o.write<uint8_t>(0x19); ident(4); ident(5); ident(6); o.write<uint8_t>(3); o.write<int32_t>(0); // API.GetPluginName()
    o.write<uint8_t>(0x19); ident(8); ident(9); ident(10); o.write<uint8_t>(3); o.write<int32_t>(1); ident(6);
    return pexFile(strings, "Caller2", o.take());
}
} // namespace

TEST(references_named_constants_joined_or_returned)
{
    for (const char* how : {"logged", "joined", "returned"}) {
        auto root = referenceInstall(std::string("refconstj_") + how);
        auto data = root / "Game" / "Data";
        writeBytes(data / "Scripts" / "Consts.pex", constantsScript("ModS.esp"));
        if (std::string(how) == "returned") {
            writeBytes(data / "Scripts" / "API.pex", apiScript());
            writeBytes(data / "Scripts" / "Caller2.pex", apiCaller());
        } else {
            writeBytes(data / "Scripts" / "Joined.pex", joinedReader(std::string(how) == "logged"));
        }
        Pipeline p(configFor(root));
        p.scan();
        p.analyse();
        const auto refs = referencesOf(p.session(), "ModS.esp");
        CHECK_EQ(refs.size(), size_t(1));
        if (refs.empty())
            continue;
        const auto* r = refs[0];
        if (std::string(how) == "joined") {
            CHECK_EQ(r->cls, ReferenceClass::Unknown);
        } else {
            CHECK_EQ(r->cls, ReferenceClass::Rewritable);
            if (std::string(how) == "logged")
                CHECK(r->reason.find("1 in log text") != std::string::npos);
            else
                CHECK(r->reason.find("1 IsPluginInstalled") != std::string::npos);
        }
    }
}

// 6d. The default of an Auto property used for a lookup in its own script: rewritable when no other
//     script reads the property (its own lookup carries the rewrite); read by another script, it stays.
namespace {
std::vector<uint8_t> autoPropertyScript()
{
    const std::vector<std::string> strings = {"AutoProp", "", "::sPluginModS_var", "String", "ModS.esp", "sPluginModS",
                                              "OnInit", "None", "Game", "GetFormFromFile", "::temp0", "Form"};
    BinaryWriter o;
    o.write<uint16_t>(1); o.write<uint16_t>(1); o.write<uint8_t>(0); o.write<uint32_t>(0); o.write<uint16_t>(1);
    o.write<uint16_t>(0); // structs
    o.write<uint16_t>(1); // variables: ::sPluginModS_var = "ModS.esp"
    o.write<uint16_t>(2); o.write<uint16_t>(3); o.write<uint32_t>(0); o.write<uint8_t>(2); o.write<uint16_t>(4);
    o.write<uint8_t>(0);
    o.write<uint16_t>(1); // properties: sPluginModS, Auto
    o.write<uint16_t>(5); o.write<uint16_t>(3); o.write<uint16_t>(1); o.write<uint32_t>(0); o.write<uint8_t>(7);
    o.write<uint16_t>(2);
    o.write<uint16_t>(1); o.write<uint16_t>(1); o.write<uint16_t>(1); // states, default state, functions
    o.write<uint16_t>(6); o.write<uint16_t>(7); o.write<uint16_t>(1); o.write<uint32_t>(0); o.write<uint8_t>(0);
    o.write<uint16_t>(0);
    o.write<uint16_t>(1); o.write<uint16_t>(10); o.write<uint16_t>(11);
    o.write<uint16_t>(1);
    auto ident = [&](uint16_t i) { o.write<uint8_t>(1); o.write<uint16_t>(i); };
    o.write<uint8_t>(0x19); ident(8); ident(9); ident(10); o.write<uint8_t>(3); o.write<int32_t>(2);
    o.write<uint8_t>(3); o.write<int32_t>(0x812); ident(2); // Game.GetFormFromFile(0x812, sPluginModS)
    return pexFile(strings, "AutoProp", o.take());
}
} // namespace

TEST(references_auto_property_defaults_by_their_readers)
{
    for (bool readElsewhere : {false, true}) {
        auto root = referenceInstall(readElsewhere ? "refautoread" : "refautoalone");
        auto data = root / "Game" / "Data";
        writeBytes(data / "Scripts" / "AutoProp.pex", autoPropertyScript());
        if (readElsewhere)
            writeBytes(data / "Scripts" / "Reader.pex", readerScript("presence"));
        auto cfg = configFor(root);
        cfg.compile.autoMerge = true;
        Pipeline p(cfg);
        p.scan();
        p.analyse();
        const PluginReference* marker = nullptr;
        size_t lookups = 0;
        for (const auto* r : referencesOf(p.session(), "ModS.esp")) {
            if (r->context == "Auto property default")
                marker = r;
            if (r->hasFormId && r->cls == ReferenceClass::Rewritable)
                ++lookups;
        }
        CHECK(marker != nullptr);
        if (!marker)
            continue;
        CHECK_EQ(lookups, size_t(1));
        CHECK_EQ(marker->cls, readElsewhere ? ReferenceClass::CompatibilityRequired : ReferenceClass::Safe);
        CHECK_EQ(p.session().findPlugin("ModS.esp")->eligibility == Eligibility::Eligible, !readElsewhere);
    }
}

// 6c'. A function returning a plugin name (a mod naming itself) is a named constant too: its callers
//     decide. Called only for a presence check: rewritable; called by nothing: Safe.
TEST(references_functions_returning_a_plugin_name)
{
    for (bool called : {false, true}) {
        auto root = referenceInstall(called ? "reffncalled" : "reffnunused");
        auto data = root / "Game" / "Data";
        const auto program = nameFunctionScript("ModS.esp");
        writeFile(data / "Scripts" / "Program.pex", std::string(reinterpret_cast<const char*>(program.data()), program.size()));
        if (called) {
            const auto caller = nameCallerScript();
            writeFile(data / "Scripts" / "Caller.pex", std::string(reinterpret_cast<const char*>(caller.data()), caller.size()));
        }
        Pipeline p(configFor(root));
        p.scan();
        p.analyse();
        const auto refs = referencesOf(p.session(), "ModS.esp");
        CHECK_EQ(refs.size(), size_t(1));
        if (!refs.empty())
            CHECK_EQ(refs[0]->cls, called ? ReferenceClass::Rewritable : ReferenceClass::Safe);
    }
    // Every mod has its own Program.GetPluginName(): a call on another script's type does not read
    // this one's (build 78 matched them by the function's name alone).
    {
        auto root = referenceInstall("reffntyped");
        auto data = root / "Game" / "Data";
        const auto mine = nameFunctionScript("ModS.esp", "ModS:Program");
        const auto theirs = nameFunctionScript("ModT.esp", "ModT:Program");
        const auto caller = nameCallerScript("ModT:Program");
        writeFile(data / "Scripts" / "ModS" / "Program.pex", std::string(reinterpret_cast<const char*>(mine.data()), mine.size()));
        writeFile(data / "Scripts" / "ModT" / "Program.pex", std::string(reinterpret_cast<const char*>(theirs.data()), theirs.size()));
        writeFile(data / "Scripts" / "Caller.pex", std::string(reinterpret_cast<const char*>(caller.data()), caller.size()));
        Pipeline p(configFor(root));
        p.scan();
        p.analyse();
        const auto s = referencesOf(p.session(), "ModS.esp");
        const auto t = referencesOf(p.session(), "ModT.esp");
        CHECK(s.size() == 1 && s[0]->cls == ReferenceClass::Safe); // nothing reads ModS:Program's
        CHECK(t.size() == 1 && t[0]->cls == ReferenceClass::Rewritable);
    }
    // Read by a lookup with a constant FormID on ModS:Program itself: the constant names the output
    // and the caller's FormID becomes the record's new one (two files, one change each).
    for (const char* type : {"ModS:Program", ""}) {
        auto root = referenceInstall(std::string("reffnlookup") + (*type ? "typed" : "untyped"));
        auto data = root / "Game" / "Data";
        const auto mine = nameFunctionScript("ModS.esp", "ModS:Program");
        const auto caller = nameCallerScript(type, 0x812);
        writeFile(data / "Scripts" / "ModS" / "Program.pex", std::string(reinterpret_cast<const char*>(mine.data()), mine.size()));
        writeFile(data / "Scripts" / "Caller.pex", std::string(reinterpret_cast<const char*>(caller.data()), caller.size()));
        auto cfg = configFor(root);
        cfg.compile.autoMerge = true;
        Pipeline p(cfg);
        p.scan();
        p.analyse();
        const auto refs = referencesOf(p.session(), "ModS.esp");
        if (!*type) {
            // The caller's receiver type is unknown: it may be another mod's function, so not rewritten.
            CHECK(refs.size() == 1 && refs[0]->cls == ReferenceClass::CompatibilityRequired);
            CHECK_EQ(p.session().findPlugin("ModS.esp")->eligibility, Eligibility::Ineligible);
            continue;
        }
        CHECK_EQ(refs.size(), size_t(2)); // the constant, and the lookup in Caller.pex
        for (const auto* r : refs)
            CHECK_EQ(r->cls, ReferenceClass::Rewritable);
        CHECK_EQ(p.session().findPlugin("ModS.esp")->eligibility, Eligibility::Eligible);
        CHECK(p.compile());
        auto result = p.exportOutputs();
        CHECK_EQ(p.validation()->errors, uint64_t(0));
        uint32_t moved = 0;
        std::string output;
        for (const auto& mp : p.compiledOutput()->mappings)
            if (iequals(mp.sourcePlugin, "ModS.esp") && mp.sourceObjectId == 0x812)
                moved = mp.objectId, output = mp.outputPlugin;
        const auto program = slurpFile(copyIn(result.directory, "scripts/mods/program.pex"));
        CHECK(program.find(output) != std::string::npos);
        const auto copy = slurpFile(copyIn(result.directory, "scripts/caller.pex"));
        CHECK(!copy.empty());
        std::string id(4, '\0');
        storeLE<uint32_t>(reinterpret_cast<uint8_t*>(id.data()), moved);
        CHECK(copy.find(id) != std::string::npos);
        std::string old(4, '\0');
        storeLE<uint32_t>(reinterpret_cast<uint8_t*>(old.data()), 0x812);
        CHECK(copy.find(old) == std::string::npos);
    }
    // Read on a script extending the owner: the owner's member when nothing in between declares one.
    for (bool overrides : {false, true}) {
        auto root = referenceInstall(overrides ? "reffnchildown" : "reffnchild");
        auto data = root / "Game" / "Data";
        const auto mine = nameFunctionScript("ModS.esp", "ModS:Program");
        const auto child = childScript("ModS:Child", "ModS:Program", overrides);
        const auto caller = nameCallerScript("ModS:Child", 0x812);
        writeFile(data / "Scripts" / "ModS" / "Program.pex", std::string(reinterpret_cast<const char*>(mine.data()), mine.size()));
        writeFile(data / "Scripts" / "ModS" / "Child.pex", std::string(reinterpret_cast<const char*>(child.data()), child.size()));
        writeFile(data / "Scripts" / "Caller.pex", std::string(reinterpret_cast<const char*>(caller.data()), caller.size()));
        auto cfg = configFor(root);
        cfg.compile.autoMerge = true;
        Pipeline p(cfg);
        p.scan();
        p.analyse();
        const auto refs = referencesOf(p.session(), "ModS.esp");
        bool constant = false;
        for (const auto* r : refs)
            if (r->assetPath == "scripts\\mods\\program.pex") {
                constant = true;
                CHECK_EQ(r->cls, overrides ? ReferenceClass::CompatibilityRequired : ReferenceClass::Rewritable);
                if (overrides)
                    CHECK(r->reason.find("may not be this one") != std::string::npos);
            }
        CHECK(constant);
    }
}

// 6d. A plugin name kept in a variable is followed to where it goes, through the script's own
//     functions: GetFormFromFile with a constant FormID, IsPluginInstalled and log text are
//     rewritable, one shared constant; returned from a function, its meaning is unknown.
TEST(references_followed_through_variables)
{
    auto refs = ReferenceScanner::inspect(kNames, "scripts\\flow.pex", flowScript("ModS.esp", 0x812));
    std::multiset<std::string> got;
    size_t offset = 0;
    for (const auto& r : refs) {
        got.insert(std::string(referenceClassName(r.cls)) + ":" + r.context);
        if (offset == 0)
            offset = r.pexStringOffset;
        CHECK_EQ(r.pexStringOffset, offset); // one constant, shared
    }
    CHECK((got == std::multiset<std::string>{"Rewritable:Game.GetFormFromFile(00000812) via assignment",
                                             "Rewritable:Game.IsPluginInstalled via assignment"}));
    // End to end: ModS compiles and the Auto-Merger rewrites the shared constant and the FormID.
    {
        auto root = referenceInstall("refflow");
        const auto script = flowScript("ModS.esp", 0x812);
        writeFile(root / "Game" / "Data" / "Scripts" / "Flow.pex", std::string(reinterpret_cast<const char*>(script.data()), script.size()));
        auto cfg = configFor(root);
        cfg.compile.autoMerge = true;
        Pipeline p(cfg);
        p.scan();
        p.analyse();
        CHECK_EQ(p.session().findPlugin("ModS.esp")->eligibility, Eligibility::Eligible);
        CHECK(p.compile());
        auto result = p.exportOutputs();
        CHECK_EQ(p.validation()->errors, uint64_t(0));
        const auto copy = copyIn(result.directory, "scripts/flow.pex");
        CHECK(std::filesystem::exists(copy));
        if (std::filesystem::exists(copy)) {
            std::ifstream in(copy, std::ios::binary);
            std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
            const auto after = ReferenceScanner::inspect(kNames, "scripts\\flow.pex", bytes);
            for (const auto& r : after)
                CHECK(r.plugin != p.session().findPlugin("ModS.esp")->index); // ModS.esp no longer named
        }
    }
    auto leaked = ReferenceScanner::inspect(kNames, "scripts\\flow.pex", flowScript("ModS.esp", 0x812, true));
    CHECK_EQ(leaked.size(), size_t(1));
    if (!leaked.empty()) {
        CHECK_EQ(leaked[0].cls, ReferenceClass::Unknown);
        CHECK(leaked[0].context.find("returned") != std::string::npos);
    }
}

// 6e. Configs written "0x<FormID>:Plugin.esp" (X-Cell) are FormID pairs too; Transfer Settlements
//     blueprints are rewritable: every plugin name written with its FormID (items' plugin_name,
//     cell_plugin, PlotPlanPlugin, PlotPath01Plugin with only a decimal, the workbench), and the
//     plugins_required entries. The workbench moves only when its base object does not (checked
//     against its record: the blueprint stores the base without a plugin name).
namespace {
const char* kBlueprint = R"({
    "header": { "cell_id": "000900", "cell_id_dec": 2304, "cell_plugin": "ModS.esp",
                "plugins_required": [ "Fallout4.esm", "ModS.esp" ], "worldspace_plugin": "Fallout4.esm" },
    "items": [
        { "FormID": "000812", "FormID_dec": 2066, "PlotPath01FormID_dec": 2066, "PlotPath01Plugin": "ModS.esp",
          "PlotPlanFormID": "000812", "PlotPlanFormID_dec": 2066, "PlotPlanPlugin": "ModS.esp",
          "name": "Thing", "plugin_name": "ModS.esp", "posX": 1.0 },
        { "FormID": "0C01C6", "FormID_dec": 786886, "name": "Conduit", "plugin_name": "Fallout4.esm", "posX": 2.0 }
    ],
    "workshop": { "baseid_dec": 31374, "id": "000901", "id_dec": 2305, "plugin": "ModS.esp", "posX": 0.0 }
})";
// ModS with a new interior cell holding the settlement's workbench, whose base is `base`.
std::filesystem::path blueprintInstall(const std::string& name, uint32_t base)
{
    auto root = referenceInstall(name);
    auto data = root / "Game" / "Data";
    writePlugin(data / "ModS.esp", {"Fallout4.esm"},
                {record("KYWD", 0x01000812, {zs("EDID", "ModS_Keyword")}),
                 record("CELL", 0x01000900, {zs("EDID", "ModS_Home")}),
                 record("REFR", 0x01000901, {zs("EDID", "ModS_Workbench"), u32("NAME", base)})});
    writeFile(data / "F4SE" / "Plugins" / "TransferSettlements" / "blueprints" / "Test.json", kBlueprint);
    return root;
}
} // namespace

TEST(references_reverse_pairs_and_settlement_blueprints)
{
    auto pairs = ReferenceScanner::inspect(kNames, "f4se\\plugins\\x-cell-exceptions.ini",
                                           bytesOf("[facegen_exception]\npiper=0x812:ModS.esp\n"));
    CHECK_EQ(pairs.size(), size_t(1));
    if (!pairs.empty()) {
        CHECK_EQ(pairs[0].cls, ReferenceClass::Rewritable);
        CHECK(pairs[0].hasFormId && pairs[0].formId == 0x812u);
    }

    const std::string blueprint = kBlueprint;
    {
        auto refs = ReferenceScanner::inspect(kNames, "f4se\\plugins\\transfersettlements\\blueprints\\a.json",
                                              bytesOf(blueprint));
        std::map<std::string, uint32_t> byContext;
        for (const auto& r : refs) {
            CHECK_EQ(r.cls, ReferenceClass::Rewritable);
            if (r.hasFormId)
                byContext[r.context] = r.formId;
        }
        CHECK(byContext["Transfer Settlements workbench"] == 0x901u);
        CHECK(byContext["Transfer Settlements cell_plugin"] == 0x900u);
        CHECK(byContext["Transfer Settlements PlotPlanPlugin"] == 0x812u);
        CHECK(byContext["Transfer Settlements PlotPath01Plugin"] == 0x812u); // decimal only
        // Hex and decimal disagree: which one the tool reads is unknown.
        std::string other = blueprint;
        other.replace(other.find("\"cell_id_dec\": 2304"), 19, "\"cell_id_dec\": 2305");
        refs = ReferenceScanner::inspect(kNames, "f4se\\plugins\\transfersettlements\\blueprints\\a.json",
                                         bytesOf(other));
        bool unknown = false;
        for (const auto& r : refs)
            unknown |= r.cls == ReferenceClass::Unknown && r.reason.find("cell_plugin") != std::string::npos;
        CHECK(unknown);
    }
    auto root = blueprintInstall("refblueprint", 0x00007A8E); // a Fallout4.esm workbench
    // A reverse pair with more lines after it (the reference's text stops at the name).
    writeFile(root / "Game" / "Data" / "F4SE" / "Plugins" / "x-cell-exceptions.ini",
              "[facegen_exception]\npiper=0x812:ModS.esp\nnick=0x2F1F:Fallout4.esm\n\n[other]\nkey=1\n");
    auto cfg = configFor(root);
    cfg.compile.autoMerge = true;
    Pipeline p(cfg);
    p.scan();
    p.analyse();
    const auto refs = referencesOf(p.session(), "ModS.esp");
    CHECK_EQ(refs.size(), size_t(7));
    for (const auto* r : refs)
        CHECK_EQ(r->cls, ReferenceClass::Rewritable);
    CHECK_EQ(p.session().findPlugin("ModS.esp")->eligibility, Eligibility::Eligible);
    CHECK(p.compile());
    auto result = p.exportOutputs();
    const auto copy = copyIn(result.directory, "f4se/plugins/transfersettlements/blueprints/test.json");
    CHECK(std::filesystem::exists(copy));
    if (std::filesystem::exists(copy)) {
        std::ifstream in(copy);
        std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        CHECK(text.find("ModS.esp") == std::string::npos);
        const auto* m = p.compiledOutput();
        const FormMapping* moved = nullptr;
        for (const auto& mp : m->mappings)
            if (iequals(mp.sourcePlugin, "ModS.esp") && mp.sourceObjectId == 0x812)
                moved = &mp;
        CHECK(moved != nullptr);
        if (moved) {
            char hex[16];
            std::snprintf(hex, sizeof(hex), "\"%06X\"", moved->objectId);
            CHECK(text.find(hex) != std::string::npos);
            CHECK(text.find("\"FormID_dec\": " + std::to_string(moved->objectId)) != std::string::npos);
            CHECK(text.find("\"plugin_name\": \"" + moved->outputPlugin + "\"") != std::string::npos);
            CHECK(text.find("\"PlotPlanFormID_dec\": " + std::to_string(moved->objectId)) != std::string::npos);
            CHECK(text.find("\"PlotPath01FormID_dec\": " + std::to_string(moved->objectId)) != std::string::npos);
            CHECK(text.find("\"PlotPath01Plugin\": \"" + moved->outputPlugin + "\"") != std::string::npos);
        }
        for (const auto& mp : m->mappings) {
            if (!iequals(mp.sourcePlugin, "ModS.esp"))
                continue;
            if (mp.sourceObjectId == 0x901) { // the workbench
                CHECK(text.find("\"plugin\": \"" + mp.outputPlugin + "\"") != std::string::npos);
                CHECK(text.find("\"id_dec\": " + std::to_string(mp.objectId)) != std::string::npos);
            }
            if (mp.sourceObjectId == 0x900) // the settlement's cell
                CHECK(text.find("\"cell_id_dec\": " + std::to_string(mp.objectId) + ", \"cell_plugin\": \"" +
                                mp.outputPlugin + "\"") != std::string::npos);
        }
        CHECK(text.find("\"baseid_dec\": 31374") != std::string::npos); // the base is not changed
        CHECK(text.find("786886") != std::string::npos); // other plugins' items unchanged
    }
    const auto xcell = copyIn(result.directory, "f4se/plugins/x-cell-exceptions.ini");
    CHECK(std::filesystem::exists(xcell));
    if (std::filesystem::exists(xcell)) {
        const auto text = slurpFile(xcell);
        CHECK(text.find("ModS.esp") == std::string::npos);
        CHECK(text.find("nick=0x2F1F:Fallout4.esm") != std::string::npos);
        for (const auto& mp : p.compiledOutput()->mappings)
            if (iequals(mp.sourcePlugin, "ModS.esp") && mp.sourceObjectId == 0x812) {
                char line[96];
                std::snprintf(line, sizeof(line), "piper=0x%X:", mp.objectId);
                CHECK(text.find(std::string(line) + mp.outputPlugin + "\n") != std::string::npos);
            }
    }
    CHECK(p.session().findPlugin("ModS.esp")->eligibility == Eligibility::Eligible);
}

// 6e2. Tool configs outside F4SE\Plugins and MCM: Spell/Perk/Item Distributor (Data\*_DISTR.ini) and
//      Base Object Swapper (Data\*_SWAP.ini) write "0x<FormID>~Plugin.esp", tools such as Pip-Boy Tabs
//      read their own folder. They were not scanned, so a compiled plugin's records named there were
//      looked up in a disabled plugin (True Damage's NPC perk was never given out). A SPID filter
//      after the name ("ModS.esp|ActorTypeNPC") is not a FormID.
TEST(references_tool_configs_in_data_are_rewritten)
{
    auto spid = ReferenceScanner::inspect(kNames, "mods_distr.ini",
                                          bytesOf("; comment\nPerk = 0x812~ModS.esp|ActorTypeNPC|NONE|NONE\n"));
    CHECK_EQ(spid.size(), size_t(1));
    if (!spid.empty()) {
        CHECK_EQ(spid[0].cls, ReferenceClass::Rewritable);
        CHECK(spid[0].hasFormId && spid[0].formId == 0x812u);
    }
    auto filter = ReferenceScanner::inspect(kNames, "other_distr.ini",
                                            bytesOf("Spell = SomeSpell|ModS.esp|ActorTypeNPC\n"));
    CHECK_EQ(filter.size(), size_t(1));
    if (!filter.empty())
        CHECK(!filter[0].hasFormId);

    auto root = referenceInstall("reftoolconfigs");
    auto data = root / "Game" / "Data";
    writePlugin(data / "ModS.esp", {"Fallout4.esm"}, {record("KYWD", 0x01000812, {zs("EDID", "ModS_Keyword")})});
    writeFile(data / "ModS_DISTR.ini", "Perk = 0x812~ModS.esp|NONE|NONE\nSpell = 0x2F1F~Fallout4.esm\n");
    // The second line swaps ModS's record for Fallout4.esm's: "|0x2F1F~" belongs to Fallout4.esm, not to
    // ModS (owner's build: read as ModS.esp|2F1F, the overlap check kept two plugins out).
    writeFile(data / "ModS_SWAP.ini", "[Forms]\n0x2F1F~Fallout4.esm|0x812~ModS.esp\n0x812~ModS.esp|0x2F1F~Fallout4.esm\n");
    writeFile(data / "PipboyTabs" / "ModSTab.ini", "FirstList ModS.esp|812\n");
    auto cfg = configFor(root);
    cfg.compile.autoMerge = true;
    Pipeline p(cfg);
    p.scan();
    p.analyse();
    const auto refs = referencesOf(p.session(), "ModS.esp");
    CHECK_EQ(refs.size(), size_t(4));
    for (const auto* r : refs) {
        CHECK_EQ(r->cls, ReferenceClass::Rewritable);
        CHECK(!r->hasFormId || r->formId == 0x812); // never Fallout4.esm's 2F1F
    }
    CHECK_EQ(p.session().findPlugin("ModS.esp")->eligibility, Eligibility::Eligible);
    CHECK(p.compile());
    auto result = p.exportOutputs();
    const FormMapping* moved = nullptr;
    for (const auto& mp : p.compiledOutput()->mappings)
        if (iequals(mp.sourcePlugin, "ModS.esp") && mp.sourceObjectId == 0x812)
            moved = &mp;
    CHECK(moved != nullptr);
    if (!moved)
        return;
    char hex[16];
    std::snprintf(hex, sizeof(hex), "%X", moved->objectId);
    const std::string id = hex;
    const auto distr = result.directory / "ModS_DISTR.ini"; // spelled as the original: SPID matches "_DISTR" case-sensitively
    CHECK(std::filesystem::exists(distr));
    if (std::filesystem::exists(distr)) {
        const auto text = slurpFile(distr);
        CHECK(text.find("Perk = 0x" + id + "~" + moved->outputPlugin + "|NONE|NONE") != std::string::npos);
        CHECK(text.find("Spell = 0x2F1F~Fallout4.esm") != std::string::npos);
    }
    const auto swap = result.directory / "ModS_SWAP.ini";
    CHECK(std::filesystem::exists(swap));
    if (std::filesystem::exists(swap))
    {
        const auto text = slurpFile(swap);
        CHECK(text.find("0x2F1F~Fallout4.esm|0x" + id + "~" + moved->outputPlugin + "\n") != std::string::npos);
        CHECK(text.find("0x" + id + "~" + moved->outputPlugin + "|0x2F1F~Fallout4.esm\n") != std::string::npos);
    }
    const auto tab = copyIn(result.directory, "pipboytabs/modstab.ini");
    CHECK(std::filesystem::exists(tab));
    if (std::filesystem::exists(tab))
        CHECK(slurpFile(tab).find("FirstList " + moved->outputPlugin + "|" + id) != std::string::npos);
}

// 6f. A workbench whose base object is a record of a compiled plugin: the blueprint stores that base
//     as a bare number, so the copy is not written and the plugin stays.
TEST(references_settlement_workbench_with_a_moving_base)
{
    auto root = blueprintInstall("refworkbenchbase", 0x01000812); // its base is ModS's own record
    auto cfg = configFor(root);
    cfg.compile.autoMerge = true;
    Pipeline p(cfg);
    p.scan();
    p.analyse();
    CHECK_EQ(p.session().findPlugin("ModS.esp")->eligibility, Eligibility::Eligible);
    CHECK(p.compile());
    auto result = p.exportOutputs();
    CHECK(!std::filesystem::exists(result.directory / "f4se" / "plugins" / "transfersettlements" / "blueprints" /
                                   "test.json"));
    const auto* c = p.compiledOutput();
    CHECK(!c || !c->isCompiled(p.session().findPlugin("ModS.esp")->index));
    const auto& kept = p.session().autoRetained;
    CHECK(kept.count("mods.esp") && kept.at("mods.esp").find("workbench has its base object") != std::string::npos);
}

// 6g. Per-plugin FormID INIs (bcr\<plugin>.ini, FormIDs relative to the plugin): written again as
//     bcr\<output>.ini with the new FormIDs, the INIs of plugins compiled into one output merged (a
//     key two of them use gets the plugin's name appended). A line that is not "[section]" or
//     "key=<FormID>" keeps the plugin out.
TEST(references_per_plugin_formid_inis)
{
    {
        const auto ok = ReferenceScanner::parseFormIdIni("[Weapons]\r\nweaponFormId_SPAS12=83528\r\n");
        CHECK(ok.ok && ok.crlf && ok.entries.size() == 1 && ok.entries[0].formId == 0x83528u);
        CHECK(!ReferenceScanner::parseFormIdIni("[Weapons]\nweaponFormId_SPAS12=83528,1\n").ok);
        CHECK(!ReferenceScanner::parseFormIdIni("weaponFormId_SPAS12=83528\n").ok); // outside a section
        CHECK(!ReferenceScanner::parseFormIdIni("[Weapons]\nname=Shotgun\n").ok);
    }
    auto run = [](const std::string& name, const std::string& iniS, const std::string& iniT) {
        auto root = referenceInstall(name);
        auto data = root / "Game" / "Data";
        writeFile(data / "BCR" / "ModS.esp.ini", iniS);
        writeFile(data / "BCR" / "ModT.esp.ini", iniT);
        auto cfg = configFor(root);
        cfg.compile.autoMerge = true;
        auto p = std::make_unique<Pipeline>(cfg);
        p->scan();
        p->analyse();
        return p;
    };
    {
        auto p = run("refbcr", "[Weapons]\nweaponFormId_A=812\n", "[Weapons]\nweaponFormId_B=0x800\n");
        for (const char* n : {"ModS.esp", "ModT.esp"}) {
            const auto refs = referencesOf(p->session(), n);
            CHECK_EQ(refs.size(), size_t(1));
            if (!refs.empty())
                CHECK_EQ(refs[0]->cls, ReferenceClass::Rewritable);
        }
        CHECK(p->compile());
        auto result = p->exportOutputs();
        const auto* c = p->compiledOutput();
        uint32_t s = 0, t = 0;
        std::string output;
        for (const auto& mp : c->mappings) {
            if (iequals(mp.sourcePlugin, "ModS.esp") && mp.sourceObjectId == 0x812)
                s = mp.objectId, output = mp.outputPlugin;
            if (iequals(mp.sourcePlugin, "ModT.esp") && mp.sourceObjectId == 0x800)
                t = mp.objectId;
        }
        CHECK(!output.empty());
        const auto ini = copyIn(result.directory, "bcr") / (output + ".ini");
        CHECK(std::filesystem::exists(ini));
        char expect[128];
        std::snprintf(expect, sizeof(expect), "[Weapons]\nweaponFormId_A=%x\nweaponFormId_B=0x%x\n", s, t);
        CHECK_EQ(slurpFile(ini), std::string(expect));
        CHECK(slurpFile(copyIn(result.directory, "Multiplexer_Relinked.tsv")).find("bcr\\" + output + ".ini") != std::string::npos);
    }
    {
        // A key both INIs use: the later plugin's gets its name appended.
        auto p = run("refbcrdup", "[Weapons]\nweaponFormId_A=812\n", "[weapons]\nWEAPONFORMID_A=800\n");
        CHECK(p->compile());
        auto result = p->exportOutputs();
        CHECK(p->session().autoRetained.empty());
        std::string output;
        for (const auto& mp : p->compiledOutput()->mappings)
            if (iequals(mp.sourcePlugin, "ModT.esp"))
                output = mp.outputPlugin;
        const auto text = slurpFile(copyIn(result.directory, "bcr") / (output + ".ini"));
        CHECK(text.find("weaponFormId_A=") != std::string::npos);
        CHECK(text.find("WEAPONFORMID_A_ModT=") != std::string::npos);
    }
    {
        auto p = run("refbcrodd", "[Weapons]\nweaponFormId_A=812\nmode=fast\n", "[Weapons]\nweaponFormId_B=800\n");
        const auto refs = referencesOf(p->session(), "ModS.esp");
        CHECK(refs.size() == 1 && refs[0]->cls == ReferenceClass::Unknown);
        CHECK(refs.size() == 1 && refs[0]->reason.find("line 3") != std::string::npos);
        CHECK_EQ(p->session().findPlugin("ModS.esp")->eligibility, Eligibility::Ineligible);
        CHECK_EQ(p->session().findPlugin("ModT.esp")->eligibility, Eligibility::Eligible);
    }
}

// 6h. The workbench's base object is its own plugin's record and baseid_dec is that record's ID: the
//     base moves with the workbench, so baseid_dec gets its new ID too.
TEST(references_settlement_workbench_with_its_own_base)
{
    auto root = blueprintInstall("refworkbenchown", 0x01000812);
    std::string bp = kBlueprint;
    bp.replace(bp.find("\"baseid_dec\": 31374"), 19, "\"baseid_dec\": 2066");
    writeFile(root / "Game" / "Data" / "F4SE" / "Plugins" / "TransferSettlements" / "blueprints" / "Test.json", bp);
    auto cfg = configFor(root);
    cfg.compile.autoMerge = true;
    Pipeline p(cfg);
    p.scan();
    p.analyse();
    CHECK(p.compile());
    auto result = p.exportOutputs();
    CHECK(p.compiledOutput()->isCompiled(p.session().findPlugin("ModS.esp")->index));
    const auto copy = copyIn(result.directory, "f4se/plugins/transfersettlements/blueprints/test.json");
    CHECK(std::filesystem::exists(copy));
    if (std::filesystem::exists(copy)) {
        const auto text = slurpFile(copy);
        for (const auto& mp : p.compiledOutput()->mappings)
            if (iequals(mp.sourcePlugin, "ModS.esp") && mp.sourceObjectId == 0x812)
                CHECK(text.find("\"baseid_dec\": " + std::to_string(mp.objectId) + ",") != std::string::npos);
        CHECK(text.find("\"baseid_dec\": 2066") == std::string::npos);
    }
}

// 6i. A lookup of a FormID that is no record of its plugin shares the name with a presence check that
//     is renamed: only that plugin stays out, with the reason.
TEST(references_left_lookup_sharing_a_renamed_name)
{
    auto root = referenceInstall("refleftshared");
    const auto script = flowScript("ModS.esp", 0x999); // ModS has no record 999
    writeFile(root / "Game" / "Data" / "Scripts" / "Flow.pex", std::string(reinterpret_cast<const char*>(script.data()), script.size()));
    auto cfg = configFor(root);
    cfg.compile.autoMerge = true;
    Pipeline p(cfg);
    p.scan();
    p.analyse();
    CHECK(p.compile());
    const auto& kept = p.session().autoRetained;
    CHECK(kept.count("mods.esp") && kept.at("mods.esp").find("shares the plugin's name with a use that is renamed") !=
                                        std::string::npos);
    CHECK(kept.count("modt.esp") == 0);

    // In one script with another plugin's lookup (build 78): only ModS stays out; ModT's lookup is
    // rewritten in the next round, the file is not left marked as failed, and nothing is an error.
    auto two = referenceInstall("refleftsharedtwo");
    const auto both = twoPluginScript("ModS.esp", 0x999, "ModT.esp", 0x800);
    writeFile(two / "Game" / "Data" / "Scripts" / "Two.pex", std::string(reinterpret_cast<const char*>(both.data()), both.size()));
    auto cfg2 = configFor(two);
    cfg2.compile.autoMerge = true;
    Pipeline q(cfg2);
    q.scan();
    q.analyse();
    CHECK(q.compile());
    CHECK(q.session().autoRetained.count("mods.esp") == 1);
    CHECK(q.compiledOutput()->isCompiled(q.session().findPlugin("ModT.esp")->index));
    auto result = q.exportOutputs();
    CHECK_EQ(q.validation()->errors, uint64_t(0));
    CHECK(std::filesystem::exists(copyIn(result.directory, "scripts/two.pex")));
}

// 6k. A plugin name passed to another script's function is followed into that function: a lookup there with
//     the FormID passed beside the name (Paired.AddItem(name, id)) is rewritable at the call site; a presence
//     check there (Flow.Check(name)) is rewritable; a callee that is not in the load order, or uses the name
//     another way, leaves it unknown. A global function of the script itself called by its script name is
//     followed like a call on self.
namespace {
// "Caller": OnInit calls <object>.<function>(args...) statically; a string argument is the plugin name.
std::vector<uint8_t> staticCaller(const std::string& object, const std::string& function, const std::string& plugin,
                                  std::optional<int32_t> formId, bool callSelfObject = false)
{
    std::vector<std::string> strings = {callSelfObject ? object : std::string("Caller"), "", "OnInit", "None",
                                        object, function, "::nonevar", plugin};
    BinaryWriter o;
    o.write<uint16_t>(1); o.write<uint16_t>(1); o.write<uint8_t>(0); o.write<uint32_t>(0); o.write<uint16_t>(1);
    o.write<uint16_t>(0); o.write<uint16_t>(0); o.write<uint16_t>(0);
    o.write<uint16_t>(1); o.write<uint16_t>(1); o.write<uint16_t>(1);
    o.write<uint16_t>(2); o.write<uint16_t>(3); o.write<uint16_t>(1); o.write<uint32_t>(0); o.write<uint8_t>(0);
    o.write<uint16_t>(0); o.write<uint16_t>(0); // params, locals
    o.write<uint16_t>(1);
    auto ident = [&](uint16_t i) { o.write<uint8_t>(1); o.write<uint16_t>(i); };
    o.write<uint8_t>(0x19); ident(4); ident(5); ident(6);
    o.write<uint8_t>(3); o.write<int32_t>(formId ? 2 : 1);
    o.write<uint8_t>(2); o.write<uint16_t>(7);
    if (formId) {
        o.write<uint8_t>(3); o.write<int32_t>(*formId);
    }
    return pexFile(strings, strings[0], o.take());
}
} // namespace

TEST(references_followed_into_other_scripts_functions)
{
    auto run = [](const std::string& name, const std::vector<std::pair<std::string, std::vector<uint8_t>>>& scripts) {
        auto root = referenceInstall(name);
        for (const auto& [file, bytes] : scripts)
            writeBytes(root / "Game" / "Data" / "Scripts" / file, bytes);
        auto p = std::make_unique<Pipeline>(configFor(root));
        p->scan();
        return p;
    };
    auto refsIn = [](const Pipeline& p, const std::string& script) {
        std::vector<const PluginReference*> out;
        for (const auto* r : referencesOf(p.session(), "ModS.esp"))
            if (r->assetPath == script)
                out.push_back(r);
        return out;
    };
    {
        // Paired.AddItem(asPlugin, aiFormID) calls GetFormFromFile(aiFormID, asPlugin).
        auto p = run("refx_lookup", {{"Paired.pex", pairedLookupScript("Other.esp", 0x800)},
                                     {"Caller.pex", staticCaller("Paired", "AddItem", "ModS.esp", 0x812)}});
        const auto refs = refsIn(*p, "scripts\\caller.pex");
        CHECK_EQ(refs.size(), size_t(1));
        if (!refs.empty()) {
            CHECK_EQ(refs[0]->cls, ReferenceClass::Rewritable);
            CHECK(refs[0]->hasFormId && refs[0]->formId == 0x812u && refs[0]->pexFormIdOffset != 0);
            CHECK(refs[0]->context.find("via paired.additem") != std::string::npos);
        }
        // Compiled with the Auto-Merger: the caller's copy names the output and the record's new FormID.
        auto cfg = p->config();
        cfg.compile.autoMerge = true;
        Pipeline q(cfg);
        q.scan();
        q.analyse();
        CHECK(q.compile());
        const auto& s = q.session();
        CHECK(q.compiledOutput()->isCompiled(s.findPlugin("ModS.esp")->index));
        auto result = q.exportOutputs();
        CHECK_EQ(q.validation()->errors, uint64_t(0));
        const auto copy = copyIn(result.directory, "scripts/caller.pex");
        CHECK(std::filesystem::exists(copy));
        std::ifstream in(copy, std::ios::binary);
        std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        auto sc = pex::scan(bytes);
        CHECK(sc.ok);
        const FormMapping* kw = nullptr;
        for (const auto& m : q.compiledOutput()->mappings)
            if (m.editorId == "ModS_Keyword")
                kw = &m;
        CHECK(kw != nullptr);
        if (kw) {
            CHECK(std::find(sc.strings.begin(), sc.strings.end(), kw->outputPlugin) != sc.strings.end());
            bool found = false;
            for (const auto& u : sc.uses)
                if (u.use == pex::StringUse::CallArgument && sc.strings[u.string] == kw->outputPlugin)
                    found = true;
            CHECK(found);
            // The FormID passed beside the name is the record's new one.
            bool newId = false;
            for (const auto& fl : sc.flows)
                for (const auto& sk : fl.sinks)
                    if (sk.kind == pex::ValueSink::Kind::Call && sk.literals.size() == 2 &&
                        static_cast<uint32_t>(sk.literals[1].first) == kw->objectId)
                        newId = true;
            CHECK(newId);
        }
    }
    {
        // Flow.Check(asName): IsPluginInstalled(asName), and the name in a log line.
        auto p = run("refx_presence", {{"Flow.pex", flowScript("Other.esp", 0x800)},
                                       {"Caller.pex", staticCaller("Flow", "Check", "ModS.esp", std::nullopt)}});
        const auto refs = refsIn(*p, "scripts\\caller.pex");
        CHECK_EQ(refs.size(), size_t(1));
        if (!refs.empty()) {
            CHECK_EQ(refs[0]->cls, ReferenceClass::Rewritable);
            CHECK(refs[0]->context.find("IsPluginInstalled via flow.check") != std::string::npos);
        }
    }
    {
        // Flow.Check with `leak`: it also returns the name (another use): unknown.
        auto p = run("refx_other", {{"Flow.pex", flowScript("Other.esp", 0x800, true)},
                                    {"Caller.pex", staticCaller("Flow", "Check", "ModS.esp", std::nullopt)}});
        const auto refs = refsIn(*p, "scripts\\caller.pex");
        CHECK(refs.size() == 1 && refs[0]->cls == ReferenceClass::Unknown &&
              refs[0]->reason.find("flow.check") != std::string::npos);
    }
    {
        // A native callee (no code: the game implements it) never counts as harmless.
        const std::vector<std::string> strings = {"Nat", "", "Use", "None", "asName", "String"};
        BinaryWriter o;
        o.write<uint16_t>(1); o.write<uint16_t>(1); o.write<uint8_t>(0); o.write<uint32_t>(0); o.write<uint16_t>(1);
        o.write<uint16_t>(0); o.write<uint16_t>(0); o.write<uint16_t>(0);
        o.write<uint16_t>(1); o.write<uint16_t>(1); o.write<uint16_t>(1);
        o.write<uint16_t>(2); o.write<uint16_t>(3); o.write<uint16_t>(1); o.write<uint32_t>(0);
        o.write<uint8_t>(3); // global | native
        o.write<uint16_t>(1); o.write<uint16_t>(4); o.write<uint16_t>(5); // asName : String
        o.write<uint16_t>(0); o.write<uint16_t>(0);                     // locals, instructions
        auto p = run("refx_native", {{"Nat.pex", pexFile(strings, "Nat", o.take())},
                                     {"Caller.pex", staticCaller("Nat", "Use", "ModS.esp", std::nullopt)}});
        const auto refs = refsIn(*p, "scripts\\caller.pex");
        CHECK(refs.size() == 1 && refs[0]->cls == ReferenceClass::Unknown &&
              refs[0]->reason.find("native function") != std::string::npos);
    }
    {
        // A callee that is not in the load order.
        auto p = run("refx_missing", {{"Caller.pex", staticCaller("Nowhere", "Use", "ModS.esp", std::nullopt)}});
        const auto refs = refsIn(*p, "scripts\\caller.pex");
        CHECK(refs.size() == 1 && refs[0]->cls == ReferenceClass::Unknown &&
              refs[0]->reason.find("not a script in the load order") != std::string::npos);
    }
    {
        // Paired calls its own AddItem by its script name (Paired.AddItem(...)), not through self.
        auto bytes = staticCaller("Paired", "AddItem", "ModS.esp", 0x812, true);
        // One script holding both: reuse Paired's lookup function by calling it from a second script is
        // covered above; here the own-name call is checked on the paired script itself.
        auto refs = ReferenceScanner::inspect(kNames, "scripts\\paired.pex", pairedLookupScript("ModS.esp", 0x812, false, true));
        CHECK_EQ(refs.size(), size_t(1));
        if (!refs.empty()) {
            CHECK_EQ(refs[0].cls, ReferenceClass::Rewritable);
            CHECK(refs[0].hasFormId && refs[0].formId == 0x812u);
        }
        (void)bytes;
    }
}

// 6j. A lookup through the script's own function (AddItem(asPlugin, aiFormID) calling
//     GetFormFromFile(aiFormID, asPlugin)): the FormID is the constant at the call site, so the
//     lookup is rewritable there. Read anywhere else in the function, it is not.
TEST(references_lookup_through_own_function)
{
    auto refs = ReferenceScanner::inspect(kNames, "scripts\\paired.pex", pairedLookupScript("ModS.esp", 0x812));
    CHECK_EQ(refs.size(), size_t(1));
    if (!refs.empty()) {
        CHECK_EQ(refs[0].cls, ReferenceClass::Rewritable);
        CHECK(refs[0].hasFormId && refs[0].formId == 0x812u && refs[0].pexFormIdOffset != 0);
    }
    auto traced = ReferenceScanner::inspect(kNames, "scripts\\paired.pex", pairedLookupScript("ModS.esp", 0x812, true));
    CHECK(traced.size() == 1 && traced[0].cls == ReferenceClass::Unsafe);

    auto root = referenceInstall("refpaired");
    const auto script = pairedLookupScript("ModS.esp", 0x812);
    writeFile(root / "Game" / "Data" / "Scripts" / "Paired.pex", std::string(reinterpret_cast<const char*>(script.data()), script.size()));
    auto cfg = configFor(root);
    cfg.compile.autoMerge = true;
    Pipeline p(cfg);
    p.scan();
    p.analyse();
    CHECK_EQ(p.session().findPlugin("ModS.esp")->eligibility, Eligibility::Eligible);
    CHECK(p.compile());
    auto result = p.exportOutputs();
    const auto copy = copyIn(result.directory, "scripts/paired.pex");
    CHECK(std::filesystem::exists(copy));
    if (std::filesystem::exists(copy)) {
        std::ifstream in(copy, std::ios::binary);
        std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        auto names = kNames;
        uint32_t moved = 0;
        std::string output;
        for (const auto& mp : p.compiledOutput()->mappings)
            if (iequals(mp.sourcePlugin, "ModS.esp") && mp.sourceObjectId == 0x812)
                moved = mp.objectId, output = mp.outputPlugin;
        names[toLower(output)] = 99;
        const auto after = ReferenceScanner::inspect(names, "scripts\\paired.pex", bytes);
        size_t lookups = 0; // the old name stays unused in the string table (Safe)
        for (const auto& r : after)
            if (r.cls != ReferenceClass::Safe) {
                ++lookups;
                CHECK(r.plugin == 99 && r.hasFormId && r.formId == moved);
            }
        CHECK_EQ(lookups, size_t(1));
    }
}

// 7. Safe and unsafe references together: the most restrictive decides.
TEST(references_mixed_safe_and_unsafe)
{
    auto root = referenceInstall("refmixed");
    auto data = root / "Game" / "Data";
    writeFile(data / "F4SE" / "Plugins" / "RobCo_Patcher" / "notes.ini", "; ModS.esp\n");
    std::string dll = std::string("MZ\0\0", 4) + std::string("ModS.esp", 8) + std::string("\0\0", 2);
    writeFile(data / "F4SE" / "Plugins" / "ModSHelper.dll", dll);
    auto cfg = configFor(root);
    cfg.compile.autoMerge = true;
    Pipeline p(cfg);
    p.scan();
    p.analyse();
    const auto& s = p.session();
    const auto* modS = s.findPlugin("ModS.esp");
    const auto& d = s.referenceDecisions.at(modS->index);
    CHECK_EQ(d.total, size_t(2));
    CHECK_EQ(d.cls, ReferenceClass::Unsafe);
    CHECK_EQ(d.summary, std::string("2 filename references: 1 unsafe, 1 safe"));
    CHECK_EQ(modS->eligibility, Eligibility::Ineligible);
    CHECK(hasReason(*modS, "f4se\\plugins\\modshelper.dll"));
    CHECK(!d.action.empty());

    // The per-plugin block in the dependency report.
    p.writeReports(root / "Text");
    const auto txt = slurpFile(root / "Text" / "Multiplexer Report.txt");
    const auto block = txt.find("Plugin: ModS.esp\nFilename references: 2\n");
    CHECK(block != std::string::npos);
    CHECK(txt.find("Overall classification: Unsafe\nReason: Unsafe: f4se\\plugins\\modshelper.dll", block) != std::string::npos);
    CHECK(txt.find("Recommended action: Leave it in the load order", block) != std::string::npos);
    const auto json = slurpFile(root / "Text" / "Multiplexer Report.json");
    CHECK(json.find("\"filenameReferences\"") != std::string::npos);
    CHECK(json.find("\"recommendedAction\"") != std::string::npos);
}

// 8. Binary files: names in compiled code (ASCII or UTF-16) cannot be changed.
TEST(references_unknown_binary)
{
    std::string utf16;
    for (char c : std::string("ModT.esp"))
        utf16 += std::string(1, c) + std::string(1, '\0');
    auto refs = ReferenceScanner::inspect(kNames, "f4se\\plugins\\x.dll", bytesOf(std::string("\0\0", 2) + utf16 + std::string("\0\0", 2)));
    CHECK_EQ(refs.size(), size_t(1));
    CHECK_EQ(refs[0].kind, ReferenceKind::Binary);
    CHECK_EQ(refs[0].cls, ReferenceClass::Unsafe);
    CHECK_EQ(refs[0].text, std::string("modt.esp"));
}

// 9. A rewrite that cannot be done safely (a script whose string table is full) keeps its plugin
//    out, and nothing is written for it (fail closed).
TEST(references_failed_transformation_fails_closed)
{
    auto root = referenceInstall("reffail");
    ScriptOptions full;
    full.filler = 0xFFFF - 17; // 65535 strings: no room for the output's name
    writeBytes(root / "Game" / "Data" / "Scripts" / "Full.pex", testScript(0x812, "ModS.esp", full));
    auto cfg = configFor(root);
    cfg.compile.autoMerge = true;
    Pipeline p(cfg);
    p.scan();
    p.analyse();
    const auto* modS = p.session().findPlugin("ModS.esp");
    CHECK_EQ(modS->eligibility, Eligibility::Eligible); // rewritable
    CHECK(p.compile());
    CHECK(!p.compiledOutput()->isCompiled(modS->index));
    CHECK(hasReason(*modS, "string table is full"));
    CHECK(p.autoMerge()->keptOut.count(modS->index) == 1);
    bool warned = false;
    for (const auto& is : p.validation()->issues)
        warned |= is.category == "Kept Out Automatically" && is.message.find("ModS.esp") != std::string::npos;
    CHECK(warned);
    auto result = p.exportOutputs();
    CHECK(!std::filesystem::exists(copyIn(result.directory, "scripts/full.pex")));
    CHECK(!std::filesystem::exists(result.directory / AutoMerger::kManifest));
}

// 10. A successful rewrite: the copy is scanned again and depends on no compiled plugin; the manifest
//     records every change with its old and new value; the original file is unchanged.
TEST(references_successful_transformation_rescans_clean)
{
    auto root = referenceInstall("refok");
    auto data = root / "Game" / "Data";
    writeBytes(data / "Scripts" / "ModSUser.pex", testScript(0x812, "ModS.esp"));
    writeFile(data / "F4SE" / "Plugins" / "RobCo_Patcher" / "mods.ini",
              "; ModS.esp keyword\nfilterByKeyword=ModS.esp|812:Fallout4.esm|800\n");
    const auto originalScript = slurpFile(data / "Scripts" / "ModSUser.pex");
    auto cfg = configFor(root);
    cfg.compile.autoMerge = true;
    Pipeline p(cfg);
    p.scan();
    p.analyse();
    CHECK(p.compile());
    CHECK_EQ(p.validation()->errors, uint64_t(0));
    auto result = p.exportOutputs();
    CHECK_EQ(p.validation()->errors, uint64_t(0));
    const auto& s = p.session();
    const FormMapping* kw = nullptr;
    for (const auto& m : p.compiledOutput()->mappings)
        if (m.editorId == "ModS_Keyword")
            kw = &m;
    CHECK(kw != nullptr);

    auto names = ReferenceScanner::pluginNames(s);
    for (const char* file : {"scripts/modsuser.pex", "f4se/plugins/robco_patcher/mods.ini"}) {
        std::string relative = file;
        std::replace(relative.begin(), relative.end(), '/', '\\');
        auto copy = bytesOf(slurpFile(copyIn(result.directory, file)));
        CHECK(!copy.empty());
        for (const auto& r : ReferenceScanner::inspect(names, relative, copy))
            if (r.plugin == s.findPlugin("ModS.esp")->index)
                CHECK_EQ(r.cls, ReferenceClass::Safe); // the comment and the unused string only
    }
    const auto ini = slurpFile(copyIn(result.directory, "f4se/plugins/robco_patcher/mods.ini"));
    char id[16];
    std::snprintf(id, sizeof(id), "%03X", kw->objectId);
    CHECK_EQ(ini, "; ModS.esp keyword\nfilterByKeyword=" + kw->outputPlugin + "|" + id + ":Fallout4.esm|800\n");
    CHECK(slurpFile(data / "Scripts" / "ModSUser.pex") == originalScript); // the user's mod is not changed

    const auto manifest = slurpFile(result.directory / AutoMerger::kManifest);
    CHECK(manifest.find("f4se\\plugins\\robco_patcher\\mods.ini\t") != std::string::npos);
    CHECK(manifest.find("\tModS.esp|812\t" + kw->outputPlugin + "|" + id + "\n") != std::string::npos);
    CHECK(toLower(manifest).find("scripts\\modsuser.pex\t") != std::string::npos);
    CHECK(manifest.find("Game.IsPluginInstalled\tModS.esp\t" + kw->outputPlugin + "\n") != std::string::npos);
}

// RobCo Patcher applies a config named <plugin>.ini only while that plugin is loaded (its log: "<plugin>
// not found ... skipping config file"). With the plugin compiled, the Auto-Merger writes the config again
// as <output>.ini in a folder of its own (also when no line needs rewriting); the original stays and is
// skipped. Without the Auto-Merger the plugin stays in the load order.
TEST(robco_config_named_after_a_compiled_plugin_follows_the_output)
{
    auto root = referenceInstall("refrobcogate");
    auto data = root / "Game" / "Data";
    writeFile(data / "F4SE" / "Plugins" / "RobCo_Patcher" / "kcd" / "ModS.esp.ini",
              "filterByKeyword=ModS.esp|812:Fallout4.esm|800\n");
    writeFile(data / "F4SE" / "Plugins" / "RobCo_Patcher" / "plain" / "ModS.esp.ini",
              "filterByKeyword=Fallout4.esm|800\n");
    {
        Pipeline p(configFor(root)); // Auto-Merger off
        p.scan();
        p.analyse();
        const auto& s = p.session();
        bool gate = false;
        for (const auto* r : referencesOf(s, "ModS.esp"))
            gate |= r->context == ReferenceScanner::kRobCoGate && r->cls == ReferenceClass::Rewritable;
        CHECK(gate);
        CHECK(s.findPlugin("ModS.esp")->eligibility != Eligibility::Eligible);
    }
    auto cfg = configFor(root);
    cfg.compile.autoMerge = true;
    Pipeline p(cfg);
    p.scan();
    p.analyse();
    CHECK(p.compile());
    CHECK_EQ(p.validation()->errors, uint64_t(0));
    const auto& s = p.session();
    CHECK(p.compiledOutput()->isCompiled(s.findPlugin("ModS.esp")->index));
    auto result = p.exportOutputs();
    CHECK_EQ(p.validation()->errors, uint64_t(0));
    const FormMapping* kw = nullptr;
    for (const auto& m : p.compiledOutput()->mappings)
        if (m.editorId == "ModS_Keyword")
            kw = &m;
    CHECK(kw != nullptr);
    if (!kw)
        return;
    const auto base = copyIn(result.directory, "f4se/plugins/robco_patcher");
    char id[16];
    std::snprintf(id, sizeof(id), "%03X", kw->objectId);
    const auto rewritten = base / "kcd" / "Multiplexer - mods" / (kw->outputPlugin + ".ini");
    const auto copied = base / "plain" / "Multiplexer - mods" / (kw->outputPlugin + ".ini");
    CHECK(std::filesystem::exists(rewritten));
    CHECK(std::filesystem::exists(copied));
    CHECK_EQ(slurpFile(rewritten), "filterByKeyword=" + kw->outputPlugin + "|" + id + ":Fallout4.esm|800\n");
    CHECK_EQ(slurpFile(copied), std::string("filterByKeyword=Fallout4.esm|800\n"));
    // Not written under the original name (RobCo would skip it: ModS.esp is not loaded).
    CHECK(!std::filesystem::exists(base / "kcd" / "mods.esp.ini"));
    CHECK(!std::filesystem::exists(base / "plain" / "mods.esp.ini"));
    const auto manifest = slurpFile(result.directory / AutoMerger::kManifest);
    CHECK(manifest.find("Multiplexer - mods\\" + kw->outputPlugin + ".ini") != std::string::npos);
}

// A plugin whose name has an apostrophe: its RobCo config <plugin>.ini is still a gate (owner's
// build: "Tina's Candy Land.esp.ini" was missed, the plugin was compiled and RobCo skipped the config).
TEST(robco_gate_for_a_plugin_name_with_an_apostrophe)
{
    auto root = referenceInstall("refrobcoapos");
    auto data = root / "Game" / "Data";
    writePlugin(data / "Tina's Mod.esp", {"Fallout4.esm"},
                {record("KYWD", 0x01000812, {zs("EDID", "Tina_Keyword")})});
    writeFile(root / "plugins.txt", "*ModA.esp\n*ModB.esp\n*ModC.esp\n*ModS.esp\n*ModT.esp\n*Tina's Mod.esp\n");
    writeFile(data / "F4SE" / "Plugins" / "RobCo_Patcher" / "kcd" / "Tina's Mod.esp.ini",
              "filterByKeyword=Tina's Mod.esp|812:Fallout4.esm|800\n");
    auto cfg = configFor(root);
    cfg.compile.autoMerge = true;
    Pipeline p(cfg);
    p.scan();
    p.analyse();
    const auto& s = p.session();
    bool gate = false;
    for (const auto* r : referencesOf(s, "Tina's Mod.esp"))
        gate |= r->context == ReferenceScanner::kRobCoGate;
    CHECK(gate);
    CHECK(p.compile());
    if (!p.compiledOutput()->isCompiled(s.findPlugin("Tina's Mod.esp")->index))
        return; // kept out: nothing is lost either
    auto result = p.exportOutputs();
    CHECK_EQ(p.validation()->errors, uint64_t(0));
    const FormMapping* kw = nullptr;
    for (const auto& m : p.compiledOutput()->mappings)
        if (m.editorId == "Tina_Keyword")
            kw = &m;
    CHECK(kw != nullptr);
    if (!kw)
        return;
    const auto base = copyIn(result.directory, "f4se/plugins/robco_patcher");
    CHECK(std::filesystem::exists(base / "kcd" / "Multiplexer - tina's mod" / (kw->outputPlugin + ".ini")));
    CHECK(!std::filesystem::exists(base / "kcd" / "tina's mod.esp.ini"));
}

// A light plugin's FormID with bits above its own 12: the game keeps the low 12 (owner's build:
// RobCo found Ketaros_World.esp|D646, record 646, before compiling). It names that record, so the
// config follows it into the output instead of being left naming a plugin that is no longer loaded.
TEST(light_plugin_formid_names_the_record_its_low_bits_name)
{
    auto root = referenceInstall("reflightmask");
    auto data = root / "Game" / "Data";
    writePlugin(data / "ModL.esl", {"Fallout4.esm"}, {record("KYWD", 0x01000812, {zs("EDID", "ModL_Keyword")})});
    writeFile(root / "plugins.txt", "*ModA.esp\n*ModB.esp\n*ModC.esp\n*ModS.esp\n*ModT.esp\n*ModL.esl\n");
    writeFile(data / "F4SE" / "Plugins" / "RobCo_Patcher" / "kcd" / "keywords.ini",
              "filterByKeyword=ModL.esl|D812:Fallout4.esm|800\n");
    auto cfg = configFor(root);
    cfg.compile.autoMerge = true;
    Pipeline p(cfg);
    p.scan();
    p.analyse();
    CHECK(p.compile());
    const auto& s = p.session();
    if (!p.compiledOutput()->isCompiled(s.findPlugin("ModL.esl")->index))
        return; // kept out: nothing is lost either
    auto result = p.exportOutputs();
    CHECK_EQ(p.validation()->errors, uint64_t(0));
    const FormMapping* kw = nullptr;
    for (const auto& m : p.compiledOutput()->mappings)
        if (m.editorId == "ModL_Keyword")
            kw = &m;
    CHECK(kw != nullptr);
    if (!kw)
        return;
    char id[16];
    std::snprintf(id, sizeof(id), "%04X", kw->objectId); // the original's width (D812) is kept
    const auto written = copyIn(result.directory, "f4se/plugins/robco_patcher/kcd/keywords.ini");
    CHECK_EQ(slurpFile(written), "filterByKeyword=" + kw->outputPlugin + "|" + id + ":Fallout4.esm|800\n");
}

// Windows limits paths to 259 characters. A RobCo config named after a plugin with a long name gets a
// short folder name when "Multiplexer - <plugin>" would not fit under the output folder; when even that
// does not fit, its plugin stays in the load order (planned, not failed at export: owner's build, a
// Dr. Phibbs plugin's config made the whole relink fail).
TEST(robco_config_with_a_long_path_gets_a_short_folder_or_keeps_its_plugin)
{
    namespace fs = std::filesystem;
    const std::string plugin = "Dr Phibbs Neuro-Atomic Limbs - Institute Expeditionary Suit.esp";
    const std::string stem = "dr phibbs neuro-atomic limbs - institute expeditionary suit";
    const std::string dir = "f4se\\plugins\\robco_patcher\\constructibleobject\\exo\\outfitworkbench\\";
    const std::string out = "Dummy_Plugin_01.esp.ini";
    const size_t longRel = dir.size() + 14 + stem.size() + 1 + out.size();
    const size_t shortRel = dir.size() + 14 + 8 + 1 + out.size();
    // An output folder leaving `room` characters for Data-relative paths (see AutoMerger::plan).
    auto outputFor = [&](const fs::path& root, size_t room) {
        const size_t pending = 259 - 17 - room; // run name slack and temporary suffix
        const fs::path base = fs::absolute(root / "O");
        const size_t fixed = pathToUtf8(base).size() + 1 + std::string("Multiplexer Output (newest export)/Data").size() + 1;
        if (fixed + 1 > pending)
            return fs::path(); // the temporary folder is too deep for this room (Windows runners)
        return base / std::string(pending - fixed, 'p');
    };
    auto run = [&](const char* name, size_t room, bool expectShort) {
        auto root = referenceInstall(name);
        auto data = root / "Game" / "Data";
        writePlugin(data / plugin, {"Fallout4.esm"}, {record("KYWD", 0x01000812, {zs("EDID", "Phibbs_Keyword")})});
        writeFile(root / "plugins.txt", "*ModA.esp\n*ModB.esp\n*ModC.esp\n*" + plugin + "\n");
        writeFile(data / "F4SE" / "Plugins" / "RobCo_Patcher" / "constructibleObject" / "eXo" / "OutfitWorkbench" /
                      (plugin + ".ini"),
                  "filterByKeyword=" + plugin + "|812:Fallout4.esm|800\n");
        auto cfg = configFor(root);
        cfg.compile.autoMerge = true;
        cfg.exportOptions.outputDirectory = outputFor(root, room);
        if (cfg.exportOptions.outputDirectory.empty()) {
            std::printf("  skipped (room %zu): the temporary folder is too deep\n", room);
            return;
        }
        Pipeline p(cfg);
        p.scan();
        p.analyse();
        CHECK(p.compile());
        const auto& s = p.session();
        const bool compiled = p.compiledOutput()->isCompiled(s.findPlugin(plugin)->index);
        if (!expectShort) {
            CHECK(!compiled);
            const auto it = s.autoRetained.find(toLower(plugin));
            CHECK(it != s.autoRetained.end() && it->second.find("the path is") != std::string::npos);
            return;
        }
        CHECK(compiled);
        auto result = p.exportOutputs();
        CHECK_EQ(p.validation()->errors, uint64_t(0));
        const auto manifest = slurpFile(result.directory / AutoMerger::kManifest);
        CHECK(manifest.find("Multiplexer - " + stem) == std::string::npos);
        CHECK(manifest.find("Multiplexer - ") != std::string::npos);
    };
    run("robcolongshort", (shortRel + longRel) / 2, true);
    run("robcolongout", shortRel - 5, false);
}

// 11. Export is a transaction: when a copy cannot be written, the export fails and is never the
//     latest; rollback removes every copy. Every export writes into a folder of its own, so a file in
//     an earlier export never stands in the way of a new one, and is never changed by it.
TEST(references_rollback)
{
    auto root = referenceInstall("refrollback");
    auto data = root / "Game" / "Data";
    writeBytes(data / "Scripts" / "ModSUser.pex", testScript(0x812, "ModS.esp"));
    writeFile(data / "MCM" / "Config" / "ModS" / "config.json", "{\"pluginRequirements\": [\"ModS.esp\"]}\n");
    auto cfg = configFor(root);
    cfg.compile.autoMerge = true;
    Pipeline p(cfg);
    p.scan();
    p.analyse();
    CHECK(p.compile());
    auto result = p.exportOutputs();
    const auto dir = result.directory;
    const auto script = slurpFile(copyIn(dir, "scripts/modsuser.pex"));
    const auto json = slurpFile(copyIn(dir, "mcm/config/mods/config.json"));
    CHECK(!script.empty());
    CHECK(json.find("ModS.esp") == std::string::npos);

    // Rollback removes every copy of an export.
    CHECK_EQ(AutoMerger::rollback(dir), size_t(2));
    CHECK(!std::filesystem::exists(copyIn(dir, "scripts/modsuser.pex")));
    CHECK(!std::filesystem::exists(dir / AutoMerger::kManifest));
    // A new export writes them again, in a folder of its own; the earlier one is left as it is.
    auto again = p.exportOutputs();
    CHECK(again.directory != dir);
    CHECK(slurpFile(copyIn(again.directory, "scripts/modsuser.pex")) == script);
    CHECK(!std::filesystem::exists(copyIn(dir, "scripts/modsuser.pex")));

    // Block one temporary file: the relink fails, so the whole build is withdrawn. No half-written
    // copy is left, the copies are rolled back, the output plugins and the zip are removed, and a note
    // says the build failed. The failed export stays "<name>.tmp": never the latest.
    p.config().beforeExportWrite = [](const std::filesystem::path& out) {
        std::filesystem::create_directories(out / "scripts" / "ModSUser.pex.fo4mx-new" / "blocked");
    };
    auto failed = p.exportOutputs();
    p.config().beforeExportWrite = nullptr;
    CHECK(p.validation()->errors > 0);
    CHECK(!p.autoMerge()->errors.empty());
    const auto fdir = failed.directory;
    CHECK(iendsWith(pathToUtf8(failed.packageRoot.filename()), ".tmp"));
    CHECK(!std::filesystem::exists(copyIn(fdir, "mcm/config/mods/config.json.fo4mx-new")));
    CHECK(!std::filesystem::exists(copyIn(fdir, "scripts/modsuser.pex")));
    CHECK(!std::filesystem::exists(copyIn(fdir, "mcm/config/mods/config.json")));
    for (const auto& f : failed.pluginFiles)
        CHECK(!std::filesystem::exists(f));
    CHECK(!std::filesystem::exists(failed.packageRoot / "Multiplexer Output.zip"));
    CHECK(std::filesystem::exists(failed.packageRoot / Pipeline::kBuildFailedMarker));
    // The latest export is still the last one that finished, here and on disk.
    CHECK(p.exportResult() && p.exportResult()->directory == again.directory);
    auto latest = output::latestRun(output::Location{again.outputRoot, output::Layout::Package});
    CHECK(latest && *latest == again.packageRoot);
    CHECK(slurpFile(copyIn(again.directory, "scripts/modsuser.pex")) == script); // untouched
    // The next successful build writes a new export; the failed one keeps its note.
    CHECK(p.compile());
    auto next = p.exportOutputs();
    CHECK(!std::filesystem::exists(next.packageRoot / Pipeline::kBuildFailedMarker));
    CHECK(std::filesystem::exists(failed.packageRoot / Pipeline::kBuildFailedMarker));
    CHECK(slurpFile(copyIn(next.directory, "scripts/modsuser.pex")) == script);

    // A file of the user's in an earlier export does not stand in the way of a new one, and is kept.
    writeFile(copyIn(next.directory, "scripts/modsuser.pex"), "user file");
    Pipeline q(cfg);
    q.scan();
    q.analyse();
    CHECK(q.compile());
    CHECK(q.compiledOutput()->isCompiled(q.session().findPlugin("ModS.esp")->index));
    auto fresh = q.exportOutputs();
    CHECK(slurpFile(copyIn(fresh.directory, "scripts/modsuser.pex")) == script);
    CHECK_EQ(slurpFile(copyIn(next.directory, "scripts/modsuser.pex")), std::string("user file"));
}

// 12. One file naming two plugins: only the compiled plugin's references change.
TEST(references_two_plugins_in_one_file)
{
    auto root = referenceInstall("reftwo");
    writeFile(root / "Game" / "Data" / "F4SE" / "Plugins" / "RobCo_Patcher" / "both.ini",
              "filterByKeyword=ModS.esp|812\nfilterByKeyword=ModT.esp|800\n");
    auto cfg = configFor(root);
    cfg.compile.autoMerge = true;
    cfg.analysis.excludedPlugins = {"ModT.esp"};
    Pipeline p(cfg);
    p.scan();
    p.analyse();
    CHECK(p.compile());
    const auto& s = p.session();
    CHECK(p.compiledOutput()->isCompiled(s.findPlugin("ModS.esp")->index));
    CHECK(!p.compiledOutput()->isCompiled(s.findPlugin("ModT.esp")->index));
    auto result = p.exportOutputs();
    CHECK_EQ(p.validation()->errors, uint64_t(0));
    const auto ini = slurpFile(copyIn(result.directory, "f4se/plugins/robco_patcher/both.ini"));
    CHECK(ini.find("ModS.esp") == std::string::npos);
    CHECK(ini.find("\nfilterByKeyword=ModT.esp|800\n") != std::string::npos);
}

// 13. Letter case: names are found whatever their case, and only as whole names (the longest active
//     plugin name wins: "Power ModS.esp" is that plugin, not ModS.esp).
TEST(references_case_variations)
{
    auto all = ReferenceScanner::inspect(
        kNames, "f4se\\plugins\\robco_patcher\\a.ini",
        bytesOf("a=MODS.ESP|0x812\nb=mods.esp|812\nc=Power ModS.esp\nd=ModS.esp2\ne=ModS.Esp\nf=MyModS.esp\n"));
    std::vector<PluginReference> refs;
    size_t power = 0;
    for (const auto& r : all)
        if (r.plugin == 1)
            refs.push_back(r);
        else if (r.plugin == 5)
            ++power;
    CHECK_EQ(power, size_t(1));
    CHECK_EQ(refs.size(), size_t(3));
    CHECK(refs[0].hasFormId && refs[0].formId == 0x812u && refs[0].text == "MODS.ESP|0x812");
    CHECK(refs[1].hasFormId && refs[1].formId == 0x812u);
    CHECK(!refs[2].hasFormId);
    CHECK_EQ(refs[2].cls, ReferenceClass::Unknown);
    CHECK_EQ(refs[2].location, std::string("line 5"));
    auto pex = ReferenceScanner::inspect(kNames, "scripts\\a.pex", testScript(0x812, "MODS.ESP"));
    CHECK_EQ(pex.size(), size_t(2));
}

// 14. .esp, .esm and .esl names are all recognised.
TEST(references_esp_esm_esl)
{
    auto refs = ReferenceScanner::inspect(kNames, "mcm\\config\\x\\config.json",
                                          bytesOf("{\"pluginRequirements\": [\"ModM.esm\", \"ModL.esl\"],\n"
                                                  " \"form\": \"ModS.esp|800\"}\n"));
    std::set<std::pair<PluginIndex, std::string>> found;
    for (const auto& r : refs)
        found.insert({r.plugin, r.context});
    CHECK(found == (std::set<std::pair<PluginIndex, std::string>>{
                       {3, "MCM pluginRequirements"}, {4, "MCM pluginRequirements"}, {1, "Plugin|FormID pair"}}));
    for (const auto& r : refs)
        CHECK_EQ(r.cls, ReferenceClass::Rewritable);
    std::string dll = std::string("\0", 1) + "ModL.esl" + std::string("\0", 1) + "ModM.esm" + std::string("\0", 1);
    CHECK_EQ(ReferenceScanner::inspect(kNames, "f4se\\plugins\\x.dll", bytesOf(dll)).size(), size_t(2));
}

// The Plugins tab summary: every plugin is Eligible or not (Ineligible, Retained, Inactive, Error),
// counted by file type; an ESL-flagged ESP is its own row, an ESL-flagged ESM counts as an ESM.
TEST(plugin_summary_counts_every_plugin_once)
{
    PluginSummary s;
    s.add("ESL", "Eligible");
    s.add("ESL Flagged ESP", "Eligible", 3);
    s.add("ESP", "Eligible", 2);
    s.add("ESM", "Retained");
    s.add("ESL Flagged ESM", "Ineligible");
    s.add("ESP", "Inactive");
    s.add("ESP", "Error");
    CHECK_EQ(s.total, size_t(10));
    CHECK_EQ(s.eligible.total + s.ineligible.total, s.total);
    CHECK(s.eligible.esl == 1 && s.eligible.eslFlaggedEsp == 3 && s.eligible.esp == 2 && s.eligible.esm == 0);
    CHECK(s.ineligible.esm == 2 && s.ineligible.eslFlaggedEsm == 1 && s.ineligible.esp == 2);
    CHECK(s.retained == 1 && s.notEligibleIneligible == 1 && s.inactive == 1 && s.error == 1);
    for (const auto* c : {&s.eligible, &s.ineligible}) {
        CHECK_EQ(c->esl + c->eslFlaggedEsp + c->esp + c->esm + c->other, c->total);
        CHECK_EQ(c->other, size_t(0));
    }
    // From a real analysis: the same names the database stores.
    auto root = referenceInstall("pluginsummary");
    writeFile(root / "Game" / "Data" / "F4SE" / "Plugins" / "Helper.dll", std::string("MZ\0\0ModT.esp\0", 14));
    Pipeline p(configFor(root));
    p.scan();
    p.analyse();
    const auto sum = summarisePlugins(p.session());
    CHECK_EQ(sum.total, p.session().plugins.size());
    CHECK_EQ(sum.eligible.total + sum.ineligible.total, sum.total);
    size_t eligible = 0;
    for (const auto& pl : p.session().plugins)
        eligible += pl.eligibility == Eligibility::Eligible;
    CHECK_EQ(sum.eligible.total, eligible);
    CHECK(sum.eligible.total > 0 && sum.ineligible.total > 0); // ModT is named by a DLL
    CHECK_EQ(sum.eligible.other + sum.ineligible.other, size_t(0));
}

// ---- Safety: undescribed data, preservation and what was written ----------------------------

// Unknown subrecords (signatures the definitions do not list), repeated and interleaved with
// described ones, are kept in their order and byte for byte. When their bytes are provably the same
// in the output (zero, or naming Fallout4.esm at the same master position) the record compiles and
// nothing in them is rewritten.
TEST(safety_unknown_subrecords_round_trip_unchanged)
{
    auto root = buildInstall("safetyroundtrip");
    auto data = root / "Game" / "Data";
    writePlugin(data / "ModZ.esp", {"Fallout4.esm"},
                {record("KYWD", 0x01000800,
                        {zs("EDID", "ModZ_Keyword"), u32("ZZZ1", 0x00000800), raw("ZZZ2", {0, 0, 0, 0, 0, 0, 0, 0}),
                         zs("FULL", "Kept"), u32("ZZZ1", 0x00000801), raw("ZZZ3", {1, 2, 3})})});
    writeFile(root / "plugins.txt", "*ModA.esp\n*ModB.esp\n*ModC.esp\n*ModZ.esp\n");
    auto cfg = configFor(root);
    cfg.databasePath.clear();
    Pipeline p(cfg);
    p.scan();
    p.analyse();
    CHECK(p.compile());
    CHECK(p.session().autoRetained.count("modz.esp") == 0);
    auto result = p.exportOutputs();
    CHECK_EQ(p.validation()->errors, uint64_t(0));
    OutputSet out(result.pluginFiles);
    const auto* kw = out.byEditorId("ModZ_Keyword");
    CHECK(kw != nullptr);
    if (!kw)
        return;
    std::vector<std::string> sigs;
    for (const auto& s : kw->record.subrecords)
        sigs.push_back(s.signature.str());
    CHECK((sigs == std::vector<std::string>{"EDID", "ZZZ1", "ZZZ2", "FULL", "ZZZ1", "ZZZ3"}));
    const auto& subs = kw->record.subrecords;
    CHECK(loadLE<uint32_t>(subs[1].data.data()) == 0x00000800u); // Fallout4.esm: master 0 in both
    CHECK(subs[2].data == std::vector<uint8_t>(8, 0));
    CHECK(loadLE<uint32_t>(subs[4].data.data()) == 0x00000801u);
    CHECK((subs[5].data == std::vector<uint8_t>{1, 2, 3})); // too short to hold a FormID
}

// A placed reference is moved whole, but the bytes nobody describes in it are not proof of safety:
// a value whose load order index would name another plugin in the output keeps its plugin out, with
// a diagnostic naming the plugin, the record, the subrecord and the value. A described reference
// (NAME) in another plugin's placed reference is rewritten.
TEST(safety_whole_placed_reference_with_unprovable_bytes_is_blocked)
{
    auto root = buildInstall("safetyrefr");
    auto data = root / "Game" / "Data";
    writePlugin(data / "World.esm", {"Fallout4.esm"},
                {record("CELL", 0x01000803, {zs("EDID", "Vault")}),
                 record("REFR", 0x01000804, {zs("EDID", "Chair"), u32("NAME", 0x800)})},
                ESM);
    // ModR overrides the chair; XUNK is not described and holds 02000123, ModR's own index.
    writePlugin(data / "ModR.esp", {"Fallout4.esm", "World.esm"},
                {record("CELL", 0x01000803, {zs("EDID", "Vault")}),
                 record("REFR", 0x01000804, {zs("EDID", "Chair"), u32("NAME", 0x800), u32("XUNK", 0x02000123)})});
    // ModN adds a static and a new reference placing it: NAME is described and must follow the static.
    writePlugin(data / "ModN.esp", {"Fallout4.esm", "World.esm"},
                {record("STAT", 0x02000800, {zs("EDID", "ModN_Statue")}),
                 record("CELL", 0x01000803, {zs("EDID", "Vault")}),
                 record("REFR", 0x02000801, {zs("EDID", "ModN_Placed"), u32("NAME", 0x02000800)})});
    writeFile(root / "plugins.txt", "*World.esm\n*ModA.esp\n*ModB.esp\n*ModC.esp\n*ModR.esp\n*ModN.esp\n");
    auto cfg = configFor(root);
    cfg.databasePath.clear();
    Pipeline p(cfg);
    p.scan();
    p.analyse();
    CHECK(p.compile());
    const auto& kept = p.session().autoRetained;
    CHECK(kept.count("modr.esp") == 1);
    if (kept.count("modr.esp")) {
        const auto& why = kept.at("modr.esp");
        for (const char* part : {"REFR", "XUNK", "02000123", "ModR.esp", "bytes the record definitions do not describe"})
            CHECK(why.find(part) != std::string::npos);
    }
    CHECK(kept.count("modn.esp") == 0);
    auto result = p.exportOutputs();
    CHECK_EQ(p.validation()->errors, uint64_t(0));
    OutputSet out(result.pluginFiles);
    CHECK(out.byEditorId("Chair") == nullptr || out.byEditorId("Chair")->record.find(Signature("XUNK")) == nullptr);
    const auto* placed = out.byEditorId("ModN_Placed");
    const auto* statue = out.byEditorId("ModN_Statue");
    CHECK(placed != nullptr && statue != nullptr);
    if (placed && statue) {
        CHECK(placed->placement.kind == Placement::Kind::CellChild);
        CHECK(out.resolve(*placed, loadLE<uint32_t>(placed->record.find(Signature("NAME"))->data.data())) ==
              out.identity(*statue));
    }
    // With automatic isolation off, the same finding blocks export instead.
    auto strict = configFor(root);
    strict.databasePath.clear();
    strict.autoIsolate = false;
    Pipeline q(strict);
    q.scan();
    q.analyse();
    CHECK(!q.compile());
    bool found = false;
    for (const auto& is : q.validation()->issues)
        found |= is.severity == Severity::Error && is.category == "Undescribed Data";
    CHECK(found);
}

// What was written is read back and compared with the plan, payload included: a changed byte in
// an output plugin is caught.
TEST(safety_written_output_compared_with_the_plan)
{
    auto root = buildInstall("safetywritten");
    auto cfg = configFor(root);
    cfg.databasePath.clear();
    Pipeline p(cfg);
    p.scan();
    p.analyse();
    CHECK(p.compile());
    auto result = p.exportOutputs();
    CHECK_EQ(ValidationEngine::validateWrittenFiles(*p.compiledOutput(), result.pluginFiles).errors, uint64_t(0));
    // Change one character of a compiled record's Editor ID in the file.
    bool changed = false;
    for (const auto& f : result.pluginFiles) {
        std::ifstream in(f, std::ios::binary);
        std::string bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        in.close();
        const auto at = bytes.find("ModA_Gun");
        if (at == std::string::npos)
            continue;
        bytes[at + 5] = 'X';
        writeFile(f, bytes);
        changed = true;
    }
    CHECK(changed);
    const auto v = ValidationEngine::validateWrittenFiles(*p.compiledOutput(), result.pluginFiles);
    CHECK(v.errors > 0);
    bool named = false;
    for (const auto& is : v.issues)
        named |= is.message.find("does not match what was compiled") != std::string::npos;
    CHECK(named);
}

// ---- Post-compilation foundation: backups, atomic writes, transactions, ghosted plugins ----

namespace {

std::string slurp(const std::filesystem::path& p)
{
    std::ifstream in(p, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

size_t countBackups(const std::filesystem::path& dir, const std::string& prefix)
{
    size_t n = 0;
    for (const auto& e : std::filesystem::directory_iterator(dir))
        if (pathToUtf8(e.path().filename()).rfind(prefix + ".multiplexer-backup-", 0) == 0)
            ++n;
    return n;
}

} // namespace

TEST(backups_never_overwrite_an_existing_backup)
{
    auto dir = tempDir("backupnames");
    writeFile(dir / "plugins.txt", "*A.esp\n");
    const std::string stamp = "20261105-120000";
    auto first = uniqueBackupPath(dir / "plugins.txt", stamp);
    CHECK_EQ(pathToUtf8(first.filename()), std::string("plugins.txt.multiplexer-backup-20261105-120000"));
    writeFile(first, "older backup");
    auto second = uniqueBackupPath(dir / "plugins.txt", stamp);
    CHECK_EQ(pathToUtf8(second.filename()), std::string("plugins.txt.multiplexer-backup-20261105-120000-2"));
    writeFile(second, "another");
    CHECK_EQ(pathToUtf8(uniqueBackupPath(dir / "plugins.txt", stamp).filename()),
             std::string("plugins.txt.multiplexer-backup-20261105-120000-3"));
    CHECK_EQ(slurp(first), std::string("older backup"));

    // Two transactions in the same second each keep their own backup.
    FileTransaction a("first");
    a.write(dir / "plugins.txt", "*B.esp\n", "test");
    a.apply();
    FileTransaction b("second");
    b.write(dir / "plugins.txt", "*C.esp\n", "test");
    b.apply();
    CHECK_EQ(a.backups().size(), size_t(1));
    CHECK_EQ(b.backups().size(), size_t(1));
    CHECK(a.backups()[0] != b.backups()[0]);
    CHECK_EQ(slurp(a.backups()[0]), std::string("*A.esp\n"));
    CHECK_EQ(slurp(b.backups()[0]), std::string("*B.esp\n"));
}

TEST(atomic_write_replaces_the_whole_file_and_leaves_no_temporary)
{
    auto dir = tempDir("atomicwrite");
    writeFile(dir / "f.txt", "a much longer original content\n");
    atomicWriteText(dir / "f.txt", "new\n");
    CHECK_EQ(slurp(dir / "f.txt"), std::string("new\n"));
    CHECK(!std::filesystem::exists(dir / "f.txt.multiplexer-tmp"));
    // A file that cannot be written (its folder is missing) throws and leaves nothing behind.
    bool threw = false;
    try {
        atomicWriteText(dir / "missing" / "f.txt", "x");
    } catch (const std::exception&) {
        threw = true;
    }
    CHECK(threw);
    CHECK(!std::filesystem::exists(dir / "missing"));
}

// The replace behind every write and copy: over an existing file and where there is none, leaving only the
// new file; a missing source throws and changes nothing.
TEST(replace_file_overwrites_or_creates_the_target)
{
    auto dir = tempDir("replacefile");
    writeFile(dir / "new1", "first");
    writeFile(dir / "target.ini", "old content that is longer");
    replaceFile(dir / "new1", dir / "target.ini");
    CHECK_EQ(slurp(dir / "target.ini"), std::string("first"));
    CHECK(!std::filesystem::exists(dir / "new1"));
    writeFile(dir / "new2", "second");
    replaceFile(dir / "new2", dir / "fresh.ini");
    CHECK_EQ(slurp(dir / "fresh.ini"), std::string("second"));
    bool threw = false;
    try {
        replaceFile(dir / "not-there", dir / "target.ini");
    } catch (const std::exception&) {
        threw = true;
    }
    CHECK(threw);
    CHECK_EQ(slurp(dir / "target.ini"), std::string("first"));
}

// The version the README names is the one the programs are built as (CMakeLists.txt).
TEST(readme_names_the_built_version)
{
    std::ifstream in(std::string(FO4MX_SOURCE_DIR) + "/README.md", std::ios::binary);
    const std::string readme{std::istreambuf_iterator<char>(in), {}};
    const std::string v = versionString();
    const std::string number = v.substr(0, v.find(' ')); // "0.5.3"
    CHECK(readme.find("**Version " + number + " alpha**") != std::string::npos);
}

TEST(file_transaction_applies_and_rolls_back_everything)
{
    auto dir = tempDir("transaction");
    std::filesystem::create_directories(dir / "Data");
    std::filesystem::create_directories(dir / "Downloads");
    writeFile(dir / "plugins.txt", "*A.esp\n*B.esp\n");
    writeFile(dir / "Data" / "B.esp", "plugin B");
    writeFile(dir / "out.zip", "zip");

    FileTransaction tx("test");
    tx.write(dir / "plugins.txt", "*A.esp\nB.esp\n", "disable B");
    tx.write(dir / "new.txt", "created", "a new file");
    tx.rename(dir / "Data" / "B.esp", dir / "Data" / "B.esp.ghost", "ghost B");
    tx.copy(dir / "out.zip", dir / "Downloads" / "out.zip", "zip to downloads");
    CHECK_EQ(tx.summary().size(), size_t(4));
    CHECK(tx.check().empty());
    tx.apply();
    CHECK_EQ(slurp(dir / "plugins.txt"), std::string("*A.esp\nB.esp\n"));
    CHECK(std::filesystem::exists(dir / "Data" / "B.esp.ghost"));
    CHECK(!std::filesystem::exists(dir / "Data" / "B.esp"));
    CHECK_EQ(slurp(dir / "Downloads" / "out.zip"), std::string("zip"));
    CHECK_EQ(tx.changedFiles().size(), size_t(4));
    CHECK_EQ(countBackups(dir, "plugins.txt"), size_t(1));

    tx.rollback();
    CHECK_EQ(slurp(dir / "plugins.txt"), std::string("*A.esp\n*B.esp\n"));
    CHECK(!std::filesystem::exists(dir / "new.txt"));
    CHECK_EQ(slurp(dir / "Data" / "B.esp"), std::string("plugin B"));
    CHECK(!std::filesystem::exists(dir / "Data" / "B.esp.ghost"));
    CHECK(!std::filesystem::exists(dir / "Downloads" / "out.zip"));
    CHECK_EQ(countBackups(dir, "plugins.txt"), size_t(1)); // backups stay
}

TEST(file_transaction_refuses_or_undoes_a_failing_plan)
{
    auto dir = tempDir("transactionfail");
    writeFile(dir / "plugins.txt", "*A.esp\n");
    writeFile(dir / "A.esp", "a");
    writeFile(dir / "A.esp.ghost", "an older ghost");
    writeFile(dir / "dest.zip", "existing");

    // Checked before anything changes: a taken destination, a missing source, a collision.
    {
        FileTransaction tx("refused");
        tx.write(dir / "plugins.txt", "A.esp\n", "disable A");
        tx.rename(dir / "A.esp", dir / "A.esp.ghost", "ghost A");
        tx.copy(dir / "missing.zip", dir / "x.zip", "copy");
        tx.copy(dir / "plugins.txt", dir / "dest.zip", "copy without replacing");
        CHECK_EQ(tx.check().size(), size_t(3));
        bool threw = false;
        try {
            tx.apply();
        } catch (const std::exception&) {
            threw = true;
        }
        CHECK(threw);
        CHECK_EQ(slurp(dir / "plugins.txt"), std::string("*A.esp\n"));
        CHECK_EQ(countBackups(dir, "plugins.txt"), size_t(0));
        CHECK_EQ(slurp(dir / "dest.zip"), std::string("existing"));
    }
    // A failure part-way (the second step's destination is created by the first) undoes the first.
    std::filesystem::remove(dir / "A.esp.ghost");
    {
        FileTransaction tx("part-way");
        tx.write(dir / "plugins.txt", "A.esp\n", "disable A");
        tx.write(dir / "B.esp", "made by step 2", "a file");
        tx.rename(dir / "A.esp", dir / "B.esp", "collides with step 2");
        CHECK(tx.check().empty());
        bool threw = false;
        try {
            tx.apply();
        } catch (const std::exception&) {
            threw = true;
        }
        CHECK(threw);
        CHECK(!tx.applied());
        CHECK_EQ(slurp(dir / "plugins.txt"), std::string("*A.esp\n"));
        CHECK(!std::filesystem::exists(dir / "B.esp"));
        CHECK_EQ(slurp(dir / "A.esp"), std::string("a"));
    }
    // Replacing an existing copy is allowed when asked, with a backup; identical content is skipped.
    {
        const size_t pluginsBackups = countBackups(dir, "plugins.txt"); // the undone step 1 kept its backup
        FileTransaction tx("replace");
        tx.copy(dir / "A.esp", dir / "dest.zip", "replace", true);
        tx.write(dir / "plugins.txt", "*A.esp\n", "unchanged");
        tx.apply();
        CHECK_EQ(slurp(dir / "dest.zip"), std::string("a"));
        CHECK_EQ(countBackups(dir, "dest.zip"), size_t(1));
        CHECK_EQ(countBackups(dir, "plugins.txt"), pluginsBackups);
        CHECK_EQ(tx.changedFiles().size(), size_t(1));
        tx.rollback();
        CHECK_EQ(slurp(dir / "dest.zip"), std::string("existing"));
    }
}

TEST(compilation_result_lists_every_plugin_once)
{
    auto root = buildInstall("compresult");
    writePlugin(root / "Game" / "Data" / "ModOff.esp", {"Fallout4.esm"},
                {record("KYWD", 0x01000800, {zs("EDID", "OffKeyword")})});
    auto cfg = configFor(root);
    Pipeline p(cfg);
    p.scan();
    p.analyse();
    CHECK(p.compile());
    p.exportOutputs();
    auto r = makeCompilationResult(p.session(), p.compiledOutput(), p.exportResult() ? &*p.exportResult() : nullptr,
                                   p.validation());
    CHECK(r.success);
    CHECK(!r.outputPlugins.empty());
    CHECK(r.compiledSuccessfully("moda.esp"));
    CHECK(r.compiledSuccessfully("ModB.esp"));
    CHECK(!r.compiledSuccessfully("ModC.esp")); // a dialogue topic: ineligible
    CHECK(!r.compiledSuccessfully("ModOff.esp"));
    CHECK(!r.compiledSuccessfully("Fallout4.esm"));
    CHECK_EQ(r.selected.size(), r.included.size() + r.excluded.size() + r.failed.size());
    bool offSkipped = false, cExcluded = false;
    for (const auto& s : r.skipped)
        offSkipped |= s.name == "ModOff.esp";
    for (const auto& e : r.excluded)
        cExcluded |= e.name == "ModC.esp" && !e.reason.empty();
    CHECK(offSkipped);
    CHECK(cExcluded);

    // Without an export nothing counts as compiled successfully.
    auto none = makeCompilationResult(p.session(), p.compiledOutput(), nullptr, p.validation());
    CHECK(!none.success);
    CHECK(!none.compiledSuccessfully("ModA.esp"));
}

TEST(ghosted_plugins_are_seen_and_stay_sources_after_a_build)
{
    auto root = buildInstall("ghosted");
    auto cfg = configFor(root);
    cfg.exportOptions.outputDirectory = root / "Game" / "Data";
    std::vector<std::string> compiled;
    {
        Pipeline p(cfg);
        p.scan();
        p.analyse();
        CHECK(p.compile());
        for (auto pi : p.compiledOutput()->compiledPlugins)
            compiled.push_back(p.session().plugins[pi].name);
        auto result = p.exportOutputs();
        std::filesystem::copy_file(result.pluginsTxt, root / "plugins.txt", std::filesystem::copy_options::overwrite_existing);
    }
    CHECK(!compiled.empty());
    auto data = root / "Game" / "Data";
    for (const auto& name : compiled)
        std::filesystem::rename(data / name, data / (name + ".ghost"));
    Pipeline p(cfg);
    p.scan();
    for (const auto& name : compiled) {
        const auto* pl = p.session().findPlugin(name); // found by its name without ".ghost"
        CHECK(pl != nullptr);
        if (!pl)
            continue;
        CHECK(pl->ghosted);
        CHECK(pl->error.empty());
        CHECK(pl->active); // still a source of the build, in its recorded position
        CHECK(pl->reactivated);
        CHECK(p.session().findPlugin(name + ".ghost") == nullptr);
    }
    p.analyse();
    CHECK(p.compile());
    for (const auto& name : compiled)
        CHECK(p.compiledOutput()->isCompiled(p.session().findPlugin(name)->index));
}

TEST(ghosted_plugin_not_compiled_before_is_inactive)
{
    auto root = buildInstall("ghostinactive");
    auto data = root / "Game" / "Data";
    std::filesystem::rename(data / "ModC.esp", data / "ModC.esp.ghost");
    // A plain copy beside a ghost wins: the game loads the plain file.
    std::filesystem::copy_file(data / "ModB.esp", data / "ModB.esp.ghost");
    auto cfg = configFor(root);
    Pipeline p(cfg);
    p.scan();
    const auto* c = p.session().findPlugin("ModC.esp");
    CHECK(c != nullptr);
    CHECK(c && c->ghosted);
    CHECK(c && !c->active); // enabled in plugins.txt, but the game cannot load a ghosted file
    const auto* b = p.session().findPlugin("ModB.esp");
    CHECK(b && !b->ghosted && b->active);
}

// ---- Stage 2: switching a Standalone install over (summary, plugins.txt, instructions, ghosting) ----

namespace {

struct Built {
    std::filesystem::path root;
    PipelineConfig cfg;
};

// buildInstall() set up to export into "<root>\Multiplexer Output\Data", outside the game's Data
// folder (installOutputs() then does what installing the zip does).
Built buildAndExport(const std::string& name, const std::function<void(const std::filesystem::path&)>& extra = {})
{
    Built b{buildInstall(name), {}};
    if (extra)
        extra(b.root);
    b.cfg = configFor(b.root);
    b.cfg.exportOptions.outputDirectory = b.root / "Multiplexer Output" / "Data";
    return b;
}

void installOutputs(const Pipeline& p, const std::filesystem::path& root)
{
    for (const auto& f : p.exportResult()->pluginFiles)
        std::filesystem::copy_file(f, root / "Game" / "Data" / f.filename(),
                                   std::filesystem::copy_options::overwrite_existing);
}

CompilationResult resultOf(const Pipeline& p)
{
    return makeCompilationResult(p.session(), p.compiledOutput(), &*p.exportResult(), p.validation());
}

bool activeIn(const std::string& pluginsTxt, const std::string& name)
{
    for (const auto& e : parsePluginsTxt(pluginsTxt))
        if (iequals(e.name, name))
            return e.active;
    return false;
}

size_t listed(const std::string& pluginsTxt, const std::string& name)
{
    size_t n = 0;
    for (const auto& e : parsePluginsTxt(pluginsTxt))
        n += iequals(e.name, name) ? 1 : 0;
    return n;
}

} // namespace

// After a restart (a new session, its results database cleared, as when the app itself is updated) a
// scan reopens the latest export when its files and the load order still match it, and Apply to Game
// works on it without compiling again. It is reopened after switching over too. An output changed on
// disk, or a changed source plugin, keeps it closed and says why.
TEST(last_build_reopens_after_a_restart_and_applies)
{
    auto b = buildAndExport("restore_build");
    std::filesystem::path exported;
    {
        Pipeline p(b.cfg);
        p.scan();
        CHECK(!p.restoredBuild()); // never exported
        p.analyse();
        CHECK(p.compile());
        p.exportOutputs();
        exported = p.exportResult()->packageRoot;
        CHECK(std::filesystem::exists(exported / buildrecord::kFile));
        installOutputs(p, b.root);
    }
    std::filesystem::remove(b.cfg.databasePath);

    Pipeline q(b.cfg);
    q.scan();
    CHECK(!q.compiledOutput());
    const auto* rb = q.restoredBuild();
    CHECK(q.rebuildRecommended().empty()); // nothing changed
    CHECK(rb != nullptr);
    if (!rb) {
        std::printf("    %s\n", q.restoreProblem().c_str());
        for (const auto& d : q.restoreDetails())
            std::printf("      %s\n", d.c_str());
        return;
    }
    CHECK(rb->compiled.restored);
    CHECK(!rb->compiled.compiledPlugins.empty());
    const auto src = q.applySource();
    CHECK(src.restored);
    CHECK(src.exported->packageRoot == exported);
    auto r = makeCompilationResult(q.session(), src.compiled, src.exported, src.validation);
    CHECK(r.success);
    CHECK(!r.included.empty());
    {
        FileTransaction tx("test");
        auto plan = PostCompilation::planApply(tx, q.session(), *src.compiled, r, src.exported->outputRoot, false);
        for (const auto& bl : plan.check.blockers)
            std::printf("    blocker: %s\n", bl.c_str());
        CHECK(plan.check.blockers.empty());
        CHECK(!tx.empty());
        tx.apply();
    }
    const std::string txt = slurp(b.root / "plugins.txt");
    CHECK(activeIn(txt, src.compiled->outputs.front().name));
    for (const auto& inc : r.included)
        CHECK(!activeIn(txt, inc.name));

    // Switched over: still reopened (the compiled plugins count as the build's sources).
    {
        Pipeline q2(b.cfg);
        q2.scan();
        CHECK(q2.restoredBuild() != nullptr);
        if (!q2.restoredBuild())
            std::printf("    %s\n", q2.restoreProblem().c_str());
    }

    // An output changed after export: not reopened.
    const auto output = exported / src.exported->directory.lexically_relative(exported) /
                        src.compiled->outputs.front().name;
    const std::string original = slurp(output);
    writeFile(output, original + "x");
    {
        Pipeline q3(b.cfg);
        q3.scan();
        CHECK(!q3.restoredBuild());
        CHECK(q3.restoreProblem().find("changed") != std::string::npos);
        CHECK(!q3.applySource());
    }
    writeFile(output, original);

    // A compiled plugin changed since: still reopened (to open, check and apply at the user's choice), with
    // the reason, and Pre-Check's rebuild recommendation in Ready to Test.
    const auto modA = b.root / "Game" / "Data" / "ModA.esp";
    std::string modBytes = slurp(modA);
    modBytes.push_back('\0');
    writeFile(modA, modBytes);
    {
        Pipeline q4(b.cfg);
        q4.scan();
        CHECK(q4.restoredBuild() && q4.applySource());
        CHECK(q4.restoreProblem().empty());
        const auto why = q4.rebuildRecommended();
        bool namesModA = false;
        for (const auto& w : why)
            namesModA |= w.find("ModA.esp") != std::string::npos;
        CHECK(namesModA);
        bool flagged = false;
        for (const auto& i : q4.readiness({}).items)
            flagged |= i.title == "Rebuild recommended" && i.state == Pipeline::ReadinessItem::State::Fail;
        CHECK(flagged);
    }
}

// A FormID whose master index is past its plugin's master list names the plugin itself (xEdit:
// TwbFile.FileFileIDtoLoadOrderFileID). Modelled on just59_Wasteland-Architect-Add03.esp: 4 masters, own
// records at 04, and INAM written as 050026F5 (its own STAT 0026F5). Own.esp here has 1 master, so its own
// records are 01xxxxxx and 02000800 is past the list. The reference resolves to its own record and the
// output points to that record's copy (never 0, never another master); the note names the plugin that
// stores it, what it reads as, and keeps the source's value. A past-the-list FormID whose own record does
// not exist keeps its raw value in the Broken in Source report. Valid references are unchanged.
TEST(formid_past_the_master_list_names_the_plugin_itself)
{
    auto b = buildAndExport("past_masters", [](const std::filesystem::path& root) {
        writePlugin(root / "Game" / "Data" / "Own.esp", {"Fallout4.esm"},
                    {record("KYWD", 0x01000800, {zs("EDID", "OwnKeyword")}),
                     record("FLST", 0x01000801,
                            {zs("EDID", "OwnList"), u32("LNAM", 0x02000800), u32("LNAM", 0x01000800),
                             u32("LNAM", 0x00000800)}),
                     record("FLST", 0x01000802, {zs("EDID", "BrokenList"), u32("LNAM", 0x02000900)})});
        writeFile(root / "plugins.txt", "# test\n*ModA.esp\n*ModB.esp\n*ModC.esp\n*Own.esp\n");
    });
    {
        // Default: BrokenList's 02000900 names Own.esp's own record 000900, which does not exist, so
        // Own.esp stays in the load order (fail closed), with the stored value in the reason.
        Pipeline d(b.cfg);
        d.scan();
        d.analyse();
        CHECK(d.compile());
        const auto* own = d.session().findPlugin("Own.esp");
        CHECK(!d.compiledOutput()->isCompiled(own->index));
        auto it = d.session().autoRetained.find(own->key);
        CHECK(it != d.session().autoRetained.end() && it->second.find("Own.esp stores 02000900") != std::string::npos);
    }
    b.cfg.compile.brokenReferencesAsNull = true; // compile it, to check the valid past-the-list reference
    Pipeline p(b.cfg);
    p.scan();
    p.analyse();
    CHECK(p.compile());
    CHECK(p.compiledOutput()->isCompiled(p.session().findPlugin("Own.esp")->index));
    auto result = p.exportOutputs();
    OutputSet out(result.pluginFiles);
    const auto* kw = out.byEditorId("OwnKeyword");
    const auto* list = out.byEditorId("OwnList");
    CHECK(kw && list);
    if (!kw || !list)
        return;
    std::vector<uint32_t> lnam;
    for (const auto& sr : list->record.subrecords)
        if (sr.signature == Signature("LNAM"))
            lnam.push_back(*sr.as<uint32_t>());
    CHECK_EQ(lnam.size(), size_t(3));
    if (lnam.size() == 3) {
        CHECK(lnam[0] != 0);                                      // not written as none
        CHECK(out.resolve(*list, lnam[0]) == out.identity(*kw)); // its own record's copy
        CHECK(out.resolve(*list, lnam[1]) == out.identity(*kw)); // the ordinary own reference: unchanged
        CHECK(out.resolve(*list, lnam[2]) == std::make_pair(std::string("Fallout4.esm"), uint32_t(0x800)));
    }

    // The source's value survives resolution (diagnostics).
    bool keptRaw = false;
    const auto own = p.session().findPlugin("Own.esp")->index;
    auto scan = [&](const NormSub& sub) {
        for (const auto& r : sub.rawRefs)
            keptRaw |= r.value == 0x02000800 && r.plugin == own;
    };
    for (const auto& e : p.compiledOutput()->records)
        for (const auto& f : e.fields.fields) {
            for (const auto& sub : f.subs)
                scan(sub);
            for (const auto& item : f.items)
                for (const auto& sub : item.subs)
                    scan(sub);
        }
    CHECK(keptRaw);

    // The notes: what the plugin stores, what it reads as, and no "none".
    bool note = false, broken = false;
    for (const auto& is : p.validation()->issues) {
        if (is.category == "Record Decoding" && is.message.find("02000800 in Own.esp uses master index 02") != std::string::npos) {
            note = is.message.find("past its master list (1 masters)") != std::string::npos &&
                   is.message.find("that record exists") != std::string::npos &&
                   is.message.find("none") == std::string::npos;
        }
        if (is.category == "Broken in Source" && is.message.find("Own.esp stores 02000900") != std::string::npos)
            broken = true;
    }
    CHECK(note);
    CHECK(broken);
}

// A re-sort after the build (LOOT, the mod manager): a plugin that moves past plugins it shares no record
// with changes nothing the build decided, so the build still reopens; two plugins that edit the same
// record swapping places keeps it closed and names them.
TEST(last_build_reopens_after_a_resort_unless_record_editors_swap)
{
    auto b = buildAndExport("restore_moves", [](const std::filesystem::path& root) {
        writePlugin(root / "Game" / "Data" / "ModD.esp", {"Fallout4.esm"},
                    {record("KYWD", 0x01000800, {zs("EDID", "ModD_Keyword")})});
        writeFile(root / "plugins.txt", "# test\n*ModD.esp\n*ModA.esp\n*ModB.esp\n*ModC.esp\n");
    });
    {
        Pipeline p(b.cfg);
        p.scan();
        p.analyse();
        CHECK(p.compile());
        p.exportOutputs();
        installOutputs(p, b.root);
    }
    // ModD moves to the end: it shares no record with the plugins it passes.
    writeFile(b.root / "plugins.txt", "# test\n*ModA.esp\n*ModB.esp\n*ModC.esp\n*ModD.esp\n");
    {
        Pipeline q(b.cfg);
        q.scan();
        CHECK(q.restoredBuild() != nullptr);
        CHECK(q.rebuildRecommended().empty()); // moves between plugins sharing no record: the build holds
        if (!q.restoredBuild()) {
            std::printf("    %s\n", q.restoreProblem().c_str());
            for (const auto& d : q.restoreDetails())
                std::printf("      %s\n", d.c_str());
        }
    }
    // ModB and ModC both edit Pistol10mm: swapping them changes which version wins.
    writeFile(b.root / "plugins.txt", "# test\n*ModD.esp\n*ModA.esp\n*ModC.esp\n*ModB.esp\n");
    {
        Pipeline q(b.cfg);
        q.scan();
        CHECK(q.restoredBuild()); // reopened, but a rebuild is recommended
        bool named = false;
        for (const auto& d : q.rebuildRecommended())
            named |= d.find("ModC.esp now loads before ModB.esp") != std::string::npos;
        CHECK(named);
        if (!named)
            for (const auto& d : q.rebuildRecommended())
                std::printf("      %s\n", d.c_str());
    }
}

TEST(standalone_apply_refuses_until_the_outputs_are_installed)
{
    auto b = buildAndExport("deploy_notinstalled");
    Pipeline p(b.cfg);
    p.scan();
    p.analyse();
    CHECK(p.compile());
    p.exportOutputs();
    auto r = resultOf(p);
    CHECK(r.success);
    // The guide is written beside the package at export.
    CHECK(std::filesystem::exists(p.exportResult()->packageRoot / PostCompilation::kInstructionsFile));

    const std::string before = slurp(b.root / "plugins.txt");
    FileTransaction tx("test");
    auto plan = PostCompilation::planApply(tx, p.session(), *p.compiledOutput(), r, p.exportResult()->directory, true);
    CHECK(!plan.check.missingOutputs.empty());
    CHECK(!plan.check.blockers.empty());
    CHECK(tx.empty()); // nothing planned
    CHECK_EQ(plan.check.stillEnabled.size(), r.included.size()); // plugins.txt not switched yet
    for (const auto& g : plan.ghosts)
        CHECK(!g.ok());
    CHECK_EQ(slurp(b.root / "plugins.txt"), before);
}

// The outputs load after every other plugin (the build decided each record's winner that way). Apply
// to Game puts them at the end and leaves the rest in its order; a later re-sort that moves an output
// earlier is reported, and Apply to Game puts it back. The guide numbers its steps in one sequence and
// says where the outputs belong.
TEST(outputs_load_last_and_a_resort_that_moves_them_is_reported)
{
    auto b = buildAndExport("deploy_loadorder");
    Pipeline p(b.cfg);
    p.scan();
    p.analyse();
    CHECK(p.compile());
    p.exportOutputs();
    installOutputs(p, b.root);
    auto r = resultOf(p);
    std::vector<std::string> outputs;
    for (const auto& f : p.exportResult()->pluginFiles)
        outputs.push_back(pathToUtf8(f.filename()));
    CHECK(!outputs.empty());

    auto apply = [&] {
        FileTransaction tx("Apply to Game");
        auto plan = PostCompilation::planApply(tx, p.session(), *p.compiledOutput(), r, p.exportResult()->directory,
                                               false);
        CHECK(plan.check.blockers.empty());
        tx.apply();
    };
    apply();
    auto entries = parsePluginsTxt(slurp(b.root / "plugins.txt"));
    CHECK(entries.size() >= outputs.size());
    for (size_t k = 0; k < outputs.size(); ++k) // the outputs, last, in their order
        CHECK(iequals(entries[entries.size() - outputs.size() + k].name, outputs[k]));
    auto d = PostCompilation::check(p.session(), *p.compiledOutput(), r);
    CHECK(d.loadAfterOutputs.empty());
    CHECK(!d.outputsOutOfOrder);

    // A re-sort moves the outputs before a kept plugin.
    {
        std::string moved = "# sorted\n";
        for (const auto& o : outputs)
            moved += "*" + o + "\n";
        for (const auto& e : entries) {
            bool isOutput = false;
            for (const auto& o : outputs)
                isOutput = isOutput || iequals(e.name, o);
            if (!isOutput)
                moved += (e.active ? "*" : "") + e.name + "\n";
        }
        writeFile(b.root / "plugins.txt", moved);
    }
    d = PostCompilation::check(p.session(), *p.compiledOutput(), r);
    CHECK(!d.loadAfterOutputs.empty());
    CHECK(std::find(d.loadAfterOutputs.begin(), d.loadAfterOutputs.end(), std::string("ModC.esp")) !=
          d.loadAfterOutputs.end());
    bool warned = false;
    for (const auto& w : d.warnings)
        warned = warned || w.find("load after") != std::string::npos;
    CHECK(warned);
    // Apply to Game puts them back at the end.
    apply();
    entries = parsePluginsTxt(slurp(b.root / "plugins.txt"));
    for (size_t k = 0; k < outputs.size(); ++k)
        CHECK(iequals(entries[entries.size() - outputs.size() + k].name, outputs[k]));
    CHECK(PostCompilation::check(p.session(), *p.compiledOutput(), r).loadAfterOutputs.empty());

    // The guide: steps numbered 1, 2, 3, ... once, and a Load order section naming the outputs.
    const auto guide = PostCompilation::instructions(p.session(), r, d);
    CHECK(guide.find("Load order\n----------") != std::string::npos);
    for (const auto& o : outputs)
        CHECK(guide.find("  " + o + "\n") != std::string::npos);
    const auto steps = guide.substr(guide.find("Steps\n"), guide.find("Load order\n") - guide.find("Steps\n"));
    int expected = 1;
    std::istringstream lines(steps);
    for (std::string line; std::getline(lines, line);)
        if (!line.empty() && std::isdigit(static_cast<unsigned char>(line[0]))) {
            CHECK_EQ(std::stoi(line), expected);
            ++expected;
        }
    CHECK(expected > 3);
}

// With the Diagnostic Recorder prepared, Apply to Game can copy its zip into the mod manager's downloads
// folder beside the package (one copy: an older one is replaced, backed up), and the guide mentions it.
TEST(apply_copies_the_diagnostic_recorder_to_the_downloads_folder)
{
    auto b = buildAndExport("deploy_recorder");
    writeFile(b.root / "app" / "MultiplexerDiagnosticRecorder.dll", "MZ dll");
    b.cfg.diagnosticRecorder = true;
    b.cfg.diagnosticRecorderDll = b.root / "app" / "MultiplexerDiagnosticRecorder.dll";
    Pipeline p(b.cfg);
    p.scan();
    p.analyse();
    CHECK(p.compile());
    p.exportOutputs();
    auto r = resultOf(p);
    CHECK(!r.recorderZip.empty());
    CHECK(std::filesystem::is_regular_file(r.recorderZip));
    const auto downloads = b.root / "downloads";
    std::filesystem::create_directories(downloads);
    writeFile(downloads / "Multiplexer Diagnostic Recorder.zip", "older");

    ApplyOptions o;
    o.switchLoadOrder = false;
    o.recorderZipTo = downloads / "Multiplexer Diagnostic Recorder.zip";
    FileTransaction tx("Apply to Game");
    auto plan = PostCompilation::planApply(tx, p.session(), *p.compiledOutput(), r, p.exportResult()->directory, o);
    CHECK(plan.copiesRecorderZip);
    CHECK(plan.recorderZipProblem.empty());
    tx.apply();
    CHECK(slurp(downloads / "Multiplexer Diagnostic Recorder.zip") == slurp(r.recorderZip));
    CHECK_EQ(countBackups(downloads, "Multiplexer Diagnostic Recorder.zip"), size_t(1));
    const auto guide = PostCompilation::instructions(p.session(), r, plan.check);
    CHECK(guide.find("Diagnostic Recorder") != std::string::npos);

    // Without the recorder prepared, asking for it changes nothing and says why.
    auto none = r;
    none.recorderZip.clear();
    FileTransaction tx2("Apply to Game");
    plan = PostCompilation::planApply(tx2, p.session(), *p.compiledOutput(), none, p.exportResult()->directory, o);
    CHECK(!plan.copiesRecorderZip);
    CHECK(!plan.recorderZipProblem.empty());
}

TEST(standalone_apply_switches_plugins_txt_and_ghosts_on_request)
{
    auto b = buildAndExport("deploy_apply");
    std::vector<std::string> compiled;
    {
        Pipeline p(b.cfg);
        p.scan();
        p.analyse();
        CHECK(p.compile());
        p.exportOutputs();
        installOutputs(p, b.root);
        auto r = resultOf(p);
        for (const auto& i : r.included)
            compiled.push_back(i.name);
        CHECK(!compiled.empty());

        FileTransaction tx("Apply to Game");
        auto plan =
            PostCompilation::planApply(tx, p.session(), *p.compiledOutput(), r, p.exportResult()->directory, true);
        CHECK(plan.check.blockers.empty());
        CHECK(plan.check.missingOutputs.empty());
        CHECK(plan.writesLoadOrder);
        CHECK_EQ(plan.ghosted, compiled.size());
        CHECK(plan.check.fullPluginsAfter <= PostCompilation::kMaxFullPlugins);
        p.session().releaseFiles(); // as Apply to Game does: Windows cannot rename an open file
        tx.apply();

        const auto txt = slurp(b.root / "plugins.txt");
        for (const auto& name : compiled) {
            CHECK(!activeIn(txt, name));
            CHECK(std::filesystem::exists(b.root / "Game" / "Data" / (name + ".ghost")));
            CHECK(!std::filesystem::exists(b.root / "Game" / "Data" / name));
            CHECK(txt.find(".ghost") == std::string::npos); // never written into a load order file
        }
        CHECK(activeIn(txt, "ModC.esp")); // kept in the load order
        for (const auto& f : p.exportResult()->pluginFiles)
            CHECK(activeIn(txt, pathToUtf8(f.filename())));
        CHECK_EQ(countBackups(b.root, "plugins.txt"), size_t(1));
        CHECK(std::filesystem::exists(p.exportResult()->packageRoot / PostCompilation::kInstructionsFile));

        // A second look finds nothing left to switch.
        auto again = PostCompilation::check(p.session(), *p.compiledOutput(), r);
        CHECK(again.stillEnabled.empty());
    }
    // The next scan still reads the ghosted plugins as sources of the build.
    Pipeline p(b.cfg);
    p.scan();
    for (const auto& name : compiled) {
        const auto* pl = p.session().findPlugin(name);
        CHECK(pl && pl->ghosted && pl->reactivated);
    }
    p.analyse();
    CHECK(p.compile());
    for (const auto& name : compiled)
        CHECK(p.compiledOutput()->isCompiled(p.session().findPlugin(name)->index));
}

TEST(standalone_apply_can_be_undone_as_a_whole)
{
    auto b = buildAndExport("deploy_undo");
    Pipeline p(b.cfg);
    p.scan();
    p.analyse();
    CHECK(p.compile());
    p.exportOutputs();
    installOutputs(p, b.root);
    const std::string before = slurp(b.root / "plugins.txt");
    auto r = resultOf(p);
    FileTransaction tx("Apply to Game");
    PostCompilation::planApply(tx, p.session(), *p.compiledOutput(), r, p.exportResult()->directory, true);
    p.session().releaseFiles();
    tx.apply();
    tx.rollback();
    CHECK_EQ(slurp(b.root / "plugins.txt"), before);
    for (const auto& i : r.included) {
        CHECK(std::filesystem::exists(b.root / "Game" / "Data" / i.name));
        CHECK(!std::filesystem::exists(b.root / "Game" / "Data" / (i.name + ".ghost")));
    }
}

TEST(ghosting_refuses_unsafe_plugins)
{
    // ModD stays in the load order (excluded by the user) and needs ModA: the compiler keeps ModA too.
    auto b = buildAndExport("deploy_ghostrules", [](const std::filesystem::path& root) {
        writePlugin(root / "Game" / "Data" / "ModD.esp", {"Fallout4.esm", "ModA.esp"},
                    {record("KYWD", 0x02000800, {zs("EDID", "ModDKeyword")})});
        writeFile(root / "plugins.txt", "# test\n*ModA.esp\n*ModB.esp\n*ModC.esp\n*ModD.esp\n");
    });
    b.cfg.analysis.excludedPlugins = {"ModD.esp"};
    Pipeline p(b.cfg);
    p.scan();
    p.analyse();
    CHECK(p.compile());
    p.exportOutputs();
    installOutputs(p, b.root);
    auto r = resultOf(p);
    CHECK(!r.compiledSuccessfully("ModA.esp"));
    CHECK(r.compiledSuccessfully("ModB.esp"));
    // A leftover ghost of ModB from somewhere else.
    writeFile(b.root / "Game" / "Data" / "ModB.esp.ghost", "old");
    auto d = PostCompilation::check(p.session(), *p.compiledOutput(), r);
    CHECK(d.blockers.empty());
    auto problemOf = [&](const std::string& plugin) {
        for (const auto& g : PostCompilation::ghostChecks(p.session(), *p.compiledOutput(), r, d))
            if (g.plugin == plugin)
                return g.ok() ? std::string("ok") : g.problem;
        return std::string("not a candidate");
    };
    CHECK_EQ(problemOf("ModA.esp"), std::string("not a candidate")); // not compiled
    CHECK_EQ(problemOf("ModC.esp"), std::string("not a candidate"));
    CHECK(problemOf("ModB.esp").find("already exists") != std::string::npos);
    {
        FileTransaction tx("ghost");
        PostCompilation::planGhosting(tx, PostCompilation::ghostChecks(p.session(), *p.compiledOutput(), r, d));
        CHECK(tx.empty()); // nothing unsafe is planned
    }
    std::filesystem::remove(b.root / "Game" / "Data" / "ModB.esp.ghost");
    CHECK_EQ(problemOf("ModB.esp"), std::string("ok"));

    auto& session = p.session();
    auto* modC = session.findPlugin("ModC.esp");
    // A plugin that stays in the load order and names ModB as a master keeps ModB loadable.
    auto savedMasters = modC->header.masters;
    MasterEntry m;
    m.name = "ModB.esp";
    modC->header.masters.push_back(m);
    CHECK(problemOf("ModB.esp").find("master of ModC.esp") != std::string::npos);
    modC->header.masters = savedMasters;
    // A file changed since the scan is refused.
    {
        std::ofstream(b.root / "Game" / "Data" / "ModB.esp", std::ios::binary | std::ios::app) << "x";
        CHECK(problemOf("ModB.esp").find("changed since the scan") != std::string::npos);
    }
    // Under Vortex a deployed plugin is refused; under Mod Organizer 2 ghosting is never offered.
    session.install.config.kind = InstallKind::Vortex;
    session.install.vortexOwners["modb.esp"] = "Mod B";
    CHECK(problemOf("ModB.esp").find("deployed by Vortex") != std::string::npos);
    session.install.config.kind = InstallKind::ModOrganizer2;
    CHECK(problemOf("ModB.esp").find("Mod Organizer 2") != std::string::npos);
    session.install.config.kind = InstallKind::Standalone;
}

TEST(too_many_full_plugins_block_switching_over)
{
    auto b = buildAndExport("deploy_toomany");
    Pipeline p(b.cfg);
    p.scan();
    p.analyse();
    CHECK(p.compile());
    p.exportOutputs();
    installOutputs(p, b.root);
    auto r = resultOf(p);
    // 260 more full plugins that stay in the load order (beyond what a scan accepts, so added here).
    for (int i = 0; i < 260; ++i) {
        PluginInfo extra;
        extra.name = "Keep" + std::to_string(i) + ".esp";
        extra.key = toLower(extra.name);
        extra.active = true;
        extra.kind = PluginKind::ESP;
        p.session().addPlugin(std::move(extra));
    }
    const std::string before = slurp(b.root / "plugins.txt");
    FileTransaction tx("Apply to Game");
    auto plan = PostCompilation::planApply(tx, p.session(), *p.compiledOutput(), r, p.exportResult()->directory, false);
    CHECK(plan.check.fullPluginsAfter > PostCompilation::kMaxFullPlugins);
    CHECK(!plan.check.blockers.empty());
    CHECK(tx.empty());
    CHECK_EQ(slurp(b.root / "plugins.txt"), before);
    const auto guide = PostCompilation::instructions(p.session(), r, plan.check);
    CHECK(guide.find("DO NOT SWITCH OVER YET") != std::string::npos);
}

TEST(proposed_plugins_txt_lists_each_output_once)
{
    auto root = buildInstall("deploy_onceonly");
    auto cfg = configFor(root);
    cfg.exportOptions.outputDirectory = root / "Game" / "Data"; // outputs visible to the next scan
    for (int round = 0; round < 2; ++round) {
        Pipeline p(cfg);
        p.scan();
        p.analyse();
        CHECK(p.compile());
        auto result = p.exportOutputs();
        const auto txt = Exporter::proposedPluginsTxt(p.session(), *p.compiledOutput());
        for (const auto& f : result.pluginFiles)
            CHECK_EQ(listed(txt, pathToUtf8(f.filename())), size_t(1));
    }
}

// ---- Stage 4: the package zip for any output folder; Vortex downloads and switch-over ----

TEST(zip_is_written_for_an_output_folder_not_named_data)
{
    auto root = buildInstall("zip_customfolder");
    auto cfg = configFor(root);
    cfg.exportOptions.outputDirectory = root / "My Outputs";
    cfg.reportDirectory.clear(); // reports next to the outputs, as by default
    ExportResult result;
    for (int round = 0; round < 2; ++round) {
        Pipeline p(cfg);
        p.scan();
        p.analyse();
        CHECK(p.compile());
        result = p.exportOutputs();
        // The folder picked holds the exports: each in "<folder>\Multiplexer Output DDMMYY HHMMSS".
        CHECK_EQ(result.outputRoot, root / "My Outputs");
        CHECK_EQ(result.packageRoot.parent_path(), root / "My Outputs");
        CHECK_EQ(result.directory, result.packageRoot / "Data");
        CHECK(std::filesystem::exists(result.zipPath));
    }
    const std::string zip = slurp(result.zipPath);
    CHECK(zip.find("Data/Dummy_Plugin_01.esp") != std::string::npos);
    CHECK(zip.find("Data/Multiplexer_FormMap.tsv") != std::string::npos); // the build's own records travel along
    // Notes and reports for the user stay out, and the zip never contains itself.
    CHECK(std::filesystem::exists(result.packageRoot / "Multiplexer_DisablePlugins.txt"));
    CHECK(zip.find("Multiplexer_DisablePlugins.txt") == std::string::npos);
    CHECK(zip.find("Multiplexer_Instructions.txt") == std::string::npos);
    CHECK(std::filesystem::exists(result.packageRoot / "Multiplexer Reports"));
    CHECK(zip.find("Multiplexer Reports/") == std::string::npos);
    CHECK(zip.find("Multiplexer Output.zip") == std::string::npos);
    CHECK(zip.find(output::kRunMarker) == std::string::npos);
}

TEST(vortex_downloads_folder_is_checked)
{
    auto dir = tempDir("vortexdl");
    CHECK(!vortex::checkDownloadsFolder({}).ok());
    CHECK(!vortex::checkDownloadsFolder(dir / "missing").ok());
    writeFile(dir / "afile", "x");
    CHECK(!vortex::checkDownloadsFolder(dir / "afile").ok());
    std::filesystem::create_directories(dir / "downloads" / "fallout4");
    auto good = vortex::checkDownloadsFolder(dir / "downloads" / "fallout4");
    CHECK(good.ok());
    CHECK(good.notes.empty());
    CHECK(!std::filesystem::exists(dir / "downloads" / "fallout4" / ".multiplexer-write-test"));
    auto other = vortex::checkDownloadsFolder(dir / "downloads");
    CHECK(other.ok());
    CHECK(!other.notes.empty()); // not the per-game folder
    // Unique names never overwrite.
    const auto folder = dir / "downloads" / "fallout4";
    CHECK_EQ(pathToUtf8(vortex::uniqueName(folder, "Multiplexer Output.zip").filename()),
             std::string("Multiplexer Output.zip"));
    writeFile(folder / "Multiplexer Output.zip", "old");
    CHECK_EQ(pathToUtf8(vortex::uniqueName(folder, "Multiplexer Output.zip").filename()),
             std::string("Multiplexer Output (2).zip"));
    writeFile(folder / "Multiplexer Output (2).zip", "old");
    CHECK_EQ(pathToUtf8(vortex::uniqueName(folder, "Multiplexer Output.zip").filename()),
             std::string("Multiplexer Output (3).zip"));
}

TEST(vortex_apply_copies_the_package_then_switches_once_deployed_and_closed)
{
    auto b = buildAndExport("vortex_apply");
    b.cfg.install.kind = InstallKind::Vortex;
    const auto downloads = b.root / "Vortex" / "downloads" / "fallout4";
    std::filesystem::create_directories(downloads);
    b.cfg.install.vortexDownloads = downloads;
    Pipeline p(b.cfg);
    p.scan();
    p.analyse();
    CHECK(p.compile());
    p.exportOutputs();
    auto r = resultOf(p);
    CHECK(!r.zipPath.empty());
    const std::string before = slurp(b.root / "plugins.txt");

    // 1. Not deployed yet: only the package is copied; the load order is left alone.
    {
        ApplyOptions o;
        o.zipTo = vortex::uniqueName(downloads, "Multiplexer Output.zip");
        FileTransaction tx("Apply to Game");
        auto plan = PostCompilation::planApply(tx, p.session(), *p.compiledOutput(), r, p.exportResult()->directory, o);
        CHECK(!plan.check.blockers.empty());
        CHECK(plan.copiesZip);
        CHECK(!plan.writesLoadOrder);
        CHECK_EQ(tx.operations().size(), size_t(1));
        tx.apply();
        CHECK_EQ(slurp(downloads / "Multiplexer Output.zip"), slurp(r.zipPath));
        CHECK_EQ(slurp(b.root / "plugins.txt"), before);
    }
    // The same name again is refused unless replacing was chosen; replacing backs the old one up.
    {
        ApplyOptions o;
        o.zipTo = downloads / "Multiplexer Output.zip";
        FileTransaction tx("Apply to Game");
        auto plan = PostCompilation::planApply(tx, p.session(), *p.compiledOutput(), r, p.exportResult()->directory, o);
        CHECK(!plan.copiesZip);
        CHECK(plan.zipProblem.find("already") != std::string::npos);
        o.replaceZip = true;
        FileTransaction tx2("Apply to Game");
        plan = PostCompilation::planApply(tx2, p.session(), *p.compiledOutput(), r, p.exportResult()->directory, o);
        CHECK(plan.copiesZip);
        tx2.apply();
        CHECK_EQ(countBackups(downloads, "Multiplexer Output.zip"), size_t(1));
    }
    // 2. Deployed (the outputs are in Data), but Vortex is running: nothing is switched.
    installOutputs(p, b.root);
    {
        ApplyOptions o;
        o.managerRunning = true;
        FileTransaction tx("Apply to Game");
        auto plan = PostCompilation::planApply(tx, p.session(), *p.compiledOutput(), r, p.exportResult()->directory, o);
        bool mentionsVortex = false;
        for (const auto& bl : plan.check.blockers)
            mentionsVortex |= bl.find("Vortex is running") != std::string::npos;
        CHECK(mentionsVortex);
        CHECK(tx.empty());
    }
    // 3. Deployed and Vortex closed: plugins.txt is switched over (backed up), Vortex reads it back.
    {
        ApplyOptions o;
        FileTransaction tx("Apply to Game");
        auto plan = PostCompilation::planApply(tx, p.session(), *p.compiledOutput(), r, p.exportResult()->directory, o);
        CHECK(plan.check.blockers.empty());
        CHECK(plan.writesLoadOrder);
        tx.apply();
        const auto txt = slurp(b.root / "plugins.txt");
        for (const auto& i : r.included)
            CHECK(!activeIn(txt, i.name));
        for (const auto& f : r.outputPlugins)
            CHECK(activeIn(txt, pathToUtf8(f.filename())));
        CHECK(activeIn(txt, "ModC.esp"));
        CHECK_EQ(countBackups(b.root, "plugins.txt"), size_t(1));
        auto after = PostCompilation::check(p.session(), *p.compiledOutput(), r);
        CHECK(after.stillEnabled.empty());
    }
}

// ---- Stage 3: Mod Organizer 2 ----

namespace {

// buildInstall() with ModA, ModB and ModC moved into MO2 mods ("Mod A", ...), one profile.
struct Mo2Setup {
    std::filesystem::path root, inst, profile;
    PipelineConfig cfg;
};

Mo2Setup buildMo2Install(const std::string& name, const std::string& modlist = "+Mod C\n+Mod B\n+Mod A\n")
{
    Mo2Setup m;
    m.root = buildInstall(name);
    m.inst = m.root / "MO2";
    m.profile = m.inst / "profiles" / "Default";
    auto data = m.root / "Game" / "Data";
    writeFile(m.inst / "ModOrganizer.ini", "[General]\ngamePath=@ByteArray(" + pathToUtf8(m.root / "Game") +
                                               ")\nselected_profile=@ByteArray(Default)\n[Settings]\n");
    writeFile(m.profile / "modlist.txt", "# This file was automatically generated by Mod Organizer.\n" + modlist);
    writeFile(m.profile / "plugins.txt", "# test\n*ModA.esp\n*ModB.esp\n*ModC.esp\n");
    for (const auto& [file, mod] : std::vector<std::pair<std::string, std::string>>{
             {"ModA.esp", "Mod A"}, {"ModA - Main.ba2", "Mod A"}, {"ModB.esp", "Mod B"}, {"ModC.esp", "Mod C"}}) {
        std::filesystem::create_directories(m.inst / "mods" / mod);
        std::filesystem::rename(data / file, m.inst / "mods" / mod / file);
    }
    std::filesystem::create_directories(m.inst / "overwrite");
    std::filesystem::create_directories(m.inst / "downloads");
    m.cfg = configFor(m.root);
    m.cfg.install.kind = InstallKind::ModOrganizer2;
    m.cfg.install.mo2Path = m.inst;
    m.cfg.install.pluginsFile.clear();
    m.cfg.exportOptions.outputDirectory = m.inst / "mods" / "Multiplexer Output"; // the output is an MO2 mod
    return m;
}

} // namespace

// A crash in a cell's precombined meshes (an Addictol node name), against an MO2 load order: the cell whose
// winning record lists the mesh, the plugins that change it, the mod the mesh file comes from, and what that
// points to. Previs Pack makes the mesh for its version of the cell; Settlement, loading later, wins the cell.
TEST(precombine_crash_names_the_cell_winner_and_mesh_mod)
{
    auto root = tempDir("precombinecrash");
    auto data = root / "Game" / "Data";
    auto inst = root / "MO2";
    auto profile = inst / "profiles" / "Default";
    std::filesystem::create_directories(data);
    std::filesystem::create_directories(root / "ini");
    auto xcri = [](uint32_t mesh, std::vector<uint32_t> refs = {}) {
        std::vector<uint8_t> b;
        auto put = [&](uint32_t v) { for (int i = 0; i < 4; ++i) b.push_back(uint8_t(v >> (8 * i))); };
        put(1);
        put(uint32_t(refs.size()));
        put(mesh);
        for (auto r : refs) {
            put(r);
            put(mesh);
        }
        return raw("XCRI", b);
    };
    // A second cell: Previs Pack's mesh pairs two references, Settlement's winning record one (and Settlement
    // ships no mesh for it).
    writePlugin(data / "Fallout4.esm", {},
                {record("CELL", 0x0000E4CD, {zs("EDID", "BigCell"), xcri(0x11110000)}),
                 record("CELL", 0x0000E500, {zs("EDID", "ListCell"), xcri(0x22220000, {0x0000E501, 0x0000E502})})},
                ESM);
    auto mod = [&](const std::string& name) {
        std::filesystem::create_directories(inst / "mods" / name);
        return inst / "mods" / name;
    };
    writePlugin(mod("Previs Pack") / "PrevisPack.esp", {"Fallout4.esm"},
                {record("CELL", 0x0000E4CD, {zs("EDID", "BigCell"), xcri(0x135B94FB)}),
                 record("CELL", 0x0000E500, {zs("EDID", "ListCell"), xcri(0x2222, {0x0000E501, 0x0000E502})})});
    writeFile(mod("Previs Pack") / "Meshes" / "Precombined" / "0000E500_00002222_OC.nif", "nif");
    writeFile(mod("Previs Pack") / "Meshes" / "Precombined" / "0000E4CD_135B94FB_OC.nif", "nif");
    writePlugin(mod("Settlement") / "Settlement.esp", {"Fallout4.esm"},
                {record("CELL", 0x0000E4CD, {zs("EDID", "BigCell"), xcri(0x135B94FB)}),
                 record("CELL", 0x0000E500, {zs("EDID", "ListCell"), xcri(0x2222, {0x0000E501})})});
    writeFile(mod("Settlement") / "Meshes" / "Precombined" / "0000E4CD_135B94FB_OC.nif", "nif");
    writeFile(inst / "ModOrganizer.ini", "[General]\ngamePath=@ByteArray(" + pathToUtf8(root / "Game") +
                                             ")\nselected_profile=@ByteArray(Default)\n[Settings]\n");
    // MO2: the first line wins, so Previs Pack's mesh overwrites Settlement's.
    writeFile(profile / "modlist.txt", "+Previs Pack\n+Settlement\n");
    writeFile(profile / "plugins.txt", "*PrevisPack.esp\n*Settlement.esp\n");
    std::filesystem::create_directories(inst / "overwrite");
    auto cfg = configFor(root);
    cfg.install.kind = InstallKind::ModOrganizer2;
    cfg.install.mo2Path = inst;
    cfg.install.pluginsFile.clear();
    Pipeline p(cfg);
    p.scan();

    diagnostics::CrashReport crash;
    crash.precombines.push_back({"0000E4CD_135B94FB_OC", 0xE4CD, 0x135B94FB, {}});
    const auto text = precombineCrashCheck(p.session(), crash);
    CHECK(text.find("BigCell") != std::string::npos);
    CHECK(text.find("winning record is from Settlement.esp (mod: Settlement)") != std::string::npos);
    CHECK(text.find("Fallout4.esm") != std::string::npos && text.find("other meshes (1)") != std::string::npos);
    CHECK(text.find("PrevisPack.esp [Previs Pack]: lists this mesh") != std::string::npos);
    CHECK(text.find("comes from Previs Pack (loose); it overwrites the copies in Settlement (loose)") != std::string::npos);
    CHECK(text.find("The mesh comes from Previs Pack, made for its own version of the cell, but Settlement.esp wins") !=
          std::string::npos);
    CHECK(text.find("Run Diagnostics -> Check Cells") != std::string::npos);

    // Check Cells over the whole load order: Settlement ships BigCell's mesh but Previs Pack's copy wins, and
    // Settlement's ListCell record pairs the installed mesh with other references than Previs Pack's.
    const auto world = checkWorld(p.session());
    auto ofKind = [&](const WorldCheckResult& w, WorldFinding::Kind k) {
        std::vector<const WorldFinding*> v;
        for (const auto& f : w.findings)
            if (f.kind == k)
                v.push_back(&f);
        return v;
    };
    const auto over = ofKind(world, WorldFinding::Kind::PrecombineMeshOverwritten);
    CHECK_EQ(over.size(), size_t(1));
    if (!over.empty()) {
        CHECK(over[0]->risk == WorldFinding::Risk::Crash);
        CHECK_EQ(over[0]->plugin, std::string("Settlement.esp"));
        CHECK(over[0]->cellLabel.find("BigCell") != std::string::npos);
        CHECK(over[0]->problem.find("but Previs Pack's copies win 1 of the 1") != std::string::npos);
        CHECK(over[0]->fix.find("let Settlement's precombined meshes win over Previs Pack's") != std::string::npos);
    }
    const auto list = ofKind(world, WorldFinding::Kind::PrecombineListMismatch);
    CHECK_EQ(list.size(), size_t(1));
    if (!list.empty()) {
        CHECK(list[0]->risk == WorldFinding::Risk::Crash);
        CHECK_EQ(list[0]->plugin, std::string("Settlement.esp"));
        CHECK_EQ(list[0]->maker, std::string("PrevisPack.esp"));
        CHECK(list[0]->cellLabel.find("ListCell") != std::string::npos);
        CHECK(list[0]->problem.find("pairs 1 of its 1 meshes with other references than PrevisPack.esp (from Previs Pack)") !=
              std::string::npos);
        CHECK(list[0]->problem.find("1 reference(s) in Settlement.esp's list, 2 in PrevisPack.esp's") != std::string::npos);
        CHECK(list[0]->fix.find("Load PrevisPack.esp after Settlement.esp") != std::string::npos);
    }
    CHECK_EQ(world.crashRisks(), size_t(2));
    // The crash reading adds the cell's findings.
    CHECK(precombineCrashCheck(p.session(), crash, &world).find("[Crash risk] Precombined mesh from another mod") !=
          std::string::npos);

    // The mesh in a mod with no plugin for the cell, overwriting the winner's.
    writeFile(profile / "modlist.txt", "+Meshes Only\n+Previs Pack\n+Settlement\n");
    writeFile(mod("Meshes Only") / "Meshes" / "Precombined" / "0000E4CD_135B94FB_OC.nif", "nif");
    Pipeline p2(cfg);
    p2.scan();
    const auto text2 = precombineCrashCheck(p2.session(), crash, nullptr);
    CHECK(text2.find("The mesh comes from Meshes Only, which has no plugin that changes this cell") != std::string::npos);

    // A mesh no record lists, and a cell ID that is nowhere.
    diagnostics::CrashReport other;
    other.precombines.push_back({"0000E4CD_DEADBEEF_OC", 0xE4CD, 0xDEADBEEF, {}});
    other.precombines.push_back({"00ABCDEF_00000001_OC", 0xABCDEF, 1, {}});
    const auto text3 = precombineCrashCheck(p2.session(), other);
    CHECK(text3.find("No cell's winning record in the scanned load order lists this mesh (cells with its object ID: ") !=
          std::string::npos);
    CHECK(text3.find("no cell has object ID ABCDEF") != std::string::npos);
    CHECK(precombineCrashCheck(p2.session(), diagnostics::CrashReport{}).empty());
}

// What plugins that stay hold back. R (excluded) lists M1, which lists M2: R alone keeps both. R and R2
// both list M3: shared. Y (excluded) lists X (excluded), which lists M4: X would stay anyway, so it holds
// back nothing and is kept by Y; Y holds back nothing either (X stays for its own reason).
TEST(plugins_that_stay_report_what_they_hold_back)
{
    auto root = buildInstall("holdback");
    auto data = root / "Game" / "Data";
    auto kw = [](uint32_t id, const char* edid) { return record("KYWD", id, {zs("EDID", edid)}); };
    writePlugin(data / "M2.esp", {"Fallout4.esm"}, {kw(0x01000800, "M2Kw")});
    writePlugin(data / "M1.esp", {"Fallout4.esm", "M2.esp"}, {kw(0x02000800, "M1Kw")});
    writePlugin(data / "M3.esp", {"Fallout4.esm"}, {kw(0x01000800, "M3Kw")});
    writePlugin(data / "M4.esp", {"Fallout4.esm"}, {kw(0x01000800, "M4Kw")});
    writePlugin(data / "R.esp", {"Fallout4.esm", "M1.esp", "M3.esp"}, {kw(0x03000800, "RKw")});
    writePlugin(data / "R2.esp", {"Fallout4.esm", "M3.esp"}, {kw(0x02000800, "R2Kw")});
    writePlugin(data / "X.esp", {"Fallout4.esm", "M4.esp"}, {kw(0x02000800, "XKw")});
    writePlugin(data / "Y.esp", {"Fallout4.esm", "X.esp"}, {kw(0x02000800, "YKw")});
    writeFile(root / "plugins.txt",
              "*ModA.esp\n*ModB.esp\n*ModC.esp\n*M2.esp\n*M1.esp\n*M3.esp\n*M4.esp\n*R.esp\n*R2.esp\n*X.esp\n*Y.esp\n");
    auto cfg = configFor(root);
    cfg.analysis.excludedPlugins = {"R.esp", "R2.esp", "X.esp", "Y.esp"};
    Pipeline p(cfg);
    p.scan();
    p.analyse();
    const auto& s = p.session();
    auto names = [&](const std::string& plugin) {
        std::set<std::string> out;
        for (auto h : s.findPlugin(plugin)->holdsBack)
            out.insert(s.plugins[h].name);
        return out;
    };
    CHECK(names("R.esp") == (std::set<std::string>{"M1.esp", "M2.esp"}));
    CHECK_EQ(s.findPlugin("R.esp")->sharedHold, size_t(1));
    CHECK(names("R2.esp").empty());
    CHECK_EQ(s.findPlugin("R2.esp")->sharedHold, size_t(1));
    CHECK(names("X.esp").empty());
    CHECK_EQ(s.findPlugin("X.esp")->heldBy, s.findPlugin("Y.esp")->index);
    CHECK(names("Y.esp").empty());
    CHECK_EQ(s.findPlugin("Y.esp")->heldBy, kInvalidPlugin);
    for (const char* m : {"M1.esp", "M2.esp", "M3.esp", "M4.esp"})
        CHECK(s.findPlugin(m)->eligibility != Eligibility::Eligible);
    ReportContext ctx;
    ctx.session = &s;
    ctx.dependencies = p.dependencies();
    const std::string text = ReportGenerator::text(ReportKind::Dependency, ctx);
    CHECK(text.find("What plugins that stay hold back") != std::string::npos);
    const std::string json = ReportGenerator::json(ReportKind::Dependency, ctx);
    CHECK(json.find("\"holdsBack\"") != std::string::npos);
    CHECK(json.find("\"heldBy\":\"Y.esp\"") != std::string::npos || json.find("\"heldBy\": \"Y.esp\"") != std::string::npos);
}

// A master that plugins staying in the load order list but use none of the records of. ModP lists ModM and
// adds a keyword of its own; ModQ overrides ModM's keyword; ModR has undescribed data with a byte equal to
// ModM's index. All three stay (excluded). Off: ModM stays with ModP, reported as an unused master. On
// (Mod Organizer 2, output in the mods folder): ModM compiles and an empty light plugin with its name keeps
// ModP loading. ModQ or ModR listing it keeps ModM in the load order either way.
TEST(unused_masters_reported_and_given_placeholders)
{
    struct Case {
        std::string name;
        bool placeholders;
        bool package; // the output is the installable package, not an MO2 mod
        std::string other; // "", "ModQ.esp", "ModR.esp"
    };
    for (const auto& c : std::vector<Case>{{"um_off", false, false, ""},
                                           {"um_on", true, false, ""},
                                           {"um_package", true, true, ""},
                                           {"um_used", true, false, "ModQ.esp"},
                                           {"um_loose", true, false, "ModR.esp"}}) {
        auto m = buildMo2Install(c.name, "+Mod R\n+Mod Q\n+Mod P\n+Mod M\n+Mod C\n+Mod B\n+Mod A\n");
        writePlugin(m.inst / "mods" / "Mod M" / "ModM.esp", {"Fallout4.esm"},
                    {record("KYWD", 0x01000800, {zs("EDID", "ModM_Keyword")})});
        writePlugin(m.inst / "mods" / "Mod P" / "ModP.esp", {"Fallout4.esm", "ModM.esp"},
                    {record("KYWD", 0x02000800, {zs("EDID", "ModP_Keyword")})});
        writePlugin(m.inst / "mods" / "Mod Q" / "ModQ.esp", {"Fallout4.esm", "ModM.esp"},
                    {record("KYWD", 0x01000800, {zs("EDID", "ModM_Keyword_Q")})});
        writePlugin(m.inst / "mods" / "Mod R" / "ModR.esp", {"Fallout4.esm", "ModM.esp"},
                    {record("KYWD", 0x02000800, {zs("EDID", "ModR_Keyword"), raw("XZZZ", {0x00, 0x01, 0x02, 0x03})})});
        std::string plugins = "# test\n*ModA.esp\n*ModB.esp\n*ModC.esp\n*ModM.esp\n*ModP.esp\n";
        if (!c.other.empty())
            plugins += "*" + c.other + "\n";
        writeFile(m.profile / "plugins.txt", plugins);
        auto cfg = m.cfg;
        cfg.compile.unusedMasterPlaceholders = c.placeholders;
        cfg.analysis.excludedPlugins = {"ModP.esp", "ModQ.esp", "ModR.esp"};
        if (c.package)
            cfg.exportOptions.outputDirectory.clear();
        Pipeline p(cfg);
        p.scan();
        p.analyse();
        const auto& s = p.session();
        const auto* modM = s.findPlugin("ModM.esp");
        const auto* modP = s.findPlugin("ModP.esp");
        CHECK(modM && modP);
        if (!modM || !modP)
            continue;
        CHECK_EQ(s.unusedMasters.count({modP->index, modM->index}), size_t(1));
        if (!c.other.empty()) // the other plugin uses ModM
            CHECK_EQ(s.unusedMasters.count({s.findPlugin(c.other)->index, modM->index}), size_t(0));
        bool reported = false;
        for (const auto& is : p.dependencies()->issues)
            reported |= is.category == "Unused Master" && is.plugin == modP->index &&
                        is.message.find("ModM.esp") != std::string::npos;
        CHECK(reported);
        const bool compiles = c.placeholders && !c.package && c.other.empty();
        CHECK_EQ(modM->eligibility == Eligibility::Eligible, compiles);
        if (!compiles) {
            bool why = false;
            for (const auto& r : modM->reasons)
                why |= r.find("Required as a master by") != std::string::npos &&
                       (r.find("uses none of its records") != std::string::npos) == c.other.empty();
            CHECK(why);
            if (c.package) {
                bool notHere = false;
                for (const auto& r : modM->reasons)
                    notHere |= r.find("not possible here") != std::string::npos;
                CHECK(notHere);
            }
            continue;
        }
        CHECK_EQ(s.masterPlaceholders.count(modM->index), size_t(1));
        CHECK(p.compile());
        const auto* out = p.compiledOutput();
        CHECK(out->isCompiled(modM->index));
        CHECK(out->hasArchiveLoader(modM->index));
        CHECK_EQ(out->masterPlaceholders.size(), size_t(1));
        bool noted = false;
        for (const auto& f : p.validation()->issues)
            noted |= f.category == "Master Placeholders" && f.message.find("ModP.esp") != std::string::npos;
        CHECK(noted);
        auto result = p.exportOutputs();
        CHECK_EQ(p.validation()->errors, uint64_t(0));
        bool found = false;
        for (const auto& path : result.archiveLoaders)
            if (path.filename() == "ModM.esp") {
                found = true;
                const auto h = readPluginHeader(path);
                CHECK(h.record.flags & RecordFlags::Light);
                CHECK(h.masters.empty());
                CHECK(h.description.find("for plugins that list it as a master") != std::string::npos);
                CHECK(OutputSet({path}).records.empty());
            }
        CHECK(found);
        // ModM stays enabled (its placeholder loads in its place); ModP still loads after it.
        const std::string txt = Exporter::proposedPluginsTxt(s, *out);
        CHECK(txt.find("*ModM.esp") != std::string::npos);
        CHECK(txt.find("*ModP.esp") != std::string::npos);
        CHECK(txt.find("*ModM.esp") < txt.find("*ModP.esp"));
    }
}

// Master Redirection. ModP stays (not chosen) and uses ModM's keyword (a form list names it), and overrides
// ModM's keyword's name. Off: ModM stays with ModP. On (Mod Organizer 2, output in the mods folder): ModM
// compiles; a copy of ModP in the output lists the outputs instead of ModM, its list names the keyword's new
// FormID, its own records keep their object IDs, and its override of the compiled keyword is left to the
// outputs (which hold ModP's version, as the game shows it today). The copy loads after the outputs; a
// rescan reads the original underneath it, in its old place.
TEST(master_redirection_lets_masters_of_plugins_that_stay_compile)
{
    for (const bool on : {false, true}) {
        auto m = buildMo2Install(on ? "redirect_on" : "redirect_off", "+Mod P\n+Mod M\n+Mod C\n+Mod B\n+Mod A\n");
        writePlugin(m.inst / "mods" / "Mod M" / "ModM.esp", {"Fallout4.esm"},
                    {record("KYWD", 0x01000800, {zs("EDID", "ModM_Keyword")})});
        writePlugin(m.inst / "mods" / "Mod P" / "ModP.esp", {"Fallout4.esm", "ModM.esp"},
                    {record("FLST", 0x02000800, {zs("EDID", "ModP_List"), u32("LNAM", 0x01000800)}),
                     record("KYWD", 0x01000800, {zs("EDID", "ModM_Keyword_FromP")})});
        writeFile(m.profile / "plugins.txt", "# test\n*ModA.esp\n*ModB.esp\n*ModC.esp\n*ModM.esp\n*ModP.esp\n");
        auto cfg = m.cfg;
        cfg.compile.redirectMasters = on;
        cfg.analysis.onlySelected = true;
        cfg.analysis.selectedPlugins = {"ModA.esp", "ModB.esp", "ModC.esp", "ModM.esp"};
        Pipeline p(cfg);
        p.scan();
        p.analyse();
        const auto& s = p.session();
        const auto* modM = s.findPlugin("ModM.esp");
        const auto* modP = s.findPlugin("ModP.esp");
        CHECK(modM && modP);
        if (!modM || !modP)
            continue;
        CHECK(modP->eligibility != Eligibility::Eligible);
        CHECK_EQ(modM->eligibility == Eligibility::Eligible, on);
        CHECK_EQ(s.redirected.count(modP->index), size_t(on ? 1 : 0));
        if (!on) { // Holding Back says what turning it on would do
            CHECK_EQ(modP->redirectNote, std::string("Would free them: turn on Master Redirection"));
            continue;
        }
        CHECK(p.compile());
        const auto* out = p.compiledOutput();
        for (const auto& [k, why] : s.redirectFailed)
            std::printf("not redirected %s: %s\n", k.c_str(), why.c_str());
        for (const auto& [k, why] : s.autoRetained)
            std::printf("kept %s: %s\n", k.c_str(), why.c_str());
        CHECK(out->isCompiled(modM->index));
        CHECK_EQ(out->redirected.size(), size_t(1));
        const auto& rp = out->redirected.front();
        CHECK(rp.failure.empty());
        CHECK_EQ(rp.after, std::string("ModM.esp"));
        CHECK(rp.replacedMasters == std::vector<std::string>{"ModM.esp"});
        CHECK_EQ(rp.dropped, size_t(1)); // its override of the compiled keyword: the outputs hold it
        CHECK_EQ(rp.ownVersions, size_t(1));
        auto result = p.exportOutputs();
        for (const auto& is : p.validation()->issues)
            if (is.severity == Severity::Error)
                std::printf("ERR %s: %s\n", is.category.c_str(), is.message.c_str());
        CHECK_EQ(p.validation()->errors, uint64_t(0));
        CHECK_EQ(result.redirectedCopies.size(), size_t(1));
        if (result.redirectedCopies.empty())
            continue;
        const auto copy = result.redirectedCopies.front();
        CHECK_EQ(copy.filename(), std::filesystem::path("ModP.esp"));
        const auto h = readPluginHeader(copy);
        CHECK(h.description.rfind(kRedirectTag, 0) == 0);
        bool listsM = false, listsOutput = false;
        for (const auto& mm : h.masters) {
            listsM |= mm.name == "ModM.esp";
            listsOutput |= mm.name.rfind("Dummy_Plugin_", 0) == 0;
        }
        CHECK(!listsM);
        CHECK(listsOutput);
        std::vector<std::filesystem::path> files = result.pluginFiles;
        files.push_back(copy);
        OutputSet set(files);
        const auto* list = set.byEditorId("ModP_List");
        const auto* kw = set.byEditorId("ModM_Keyword_FromP"); // the outputs hold ModP's version
        CHECK(list && kw);
        if (list && kw) {
            CHECK_EQ(list->plugin, std::string("ModP.esp"));
            CHECK(set.identity(*list) == std::make_pair(std::string("ModP.esp"), uint32_t(0x800)));
            const auto* lnam = list->record.find(Signature("LNAM"));
            CHECK(lnam != nullptr);
            if (lnam)
                CHECK(set.resolve(*list, loadLE<uint32_t>(lnam->data.data())) == set.identity(*kw));
            CHECK(kw->plugin.rfind("Dummy_Plugin_", 0) == 0);
        }
        CHECK(set.byEditorId("ModM_Keyword") == nullptr); // the copy does not override the keyword back
        {
            ReportContext ctx;
            ctx.session = &s;
            ctx.dependencies = p.dependencies();
            ctx.compiled = out;
            const std::string text = ReportGenerator::text(ReportKind::Dependency, ctx);
            CHECK(text.find("Master Redirection") != std::string::npos);
            CHECK(text.find("redirected") != std::string::npos);
            bool noted = false;
            for (const auto& is : p.validation()->issues)
                noted |= is.category == "Master Redirection" && is.severity == Severity::Info &&
                         is.message.find("instead of ModM.esp") != std::string::npos;
            CHECK(noted);
        }
        // Loads after the outputs.
        const std::string txt = Exporter::proposedPluginsTxt(s, *out);
        CHECK(txt.find("*ModP.esp") != std::string::npos);
        CHECK(txt.find("*ModP.esp") > txt.find("*Dummy_Plugin_"));
        CHECK(txt.find("*ModP.esp") == txt.rfind("ModP.esp") - 1); // listed once
        // Switched over: the output mod wins, plugins.txt as proposed. A rescan reads the original ModP in its
        // old place, after ModM.
        const std::string mod = pathToUtf8(result.packageRoot.filename());
        // Apply refuses while the original ModP wins over the copy (it would load after the outputs with its
        // compiled master switched off).
        writeFile(m.profile / "modlist.txt", "# MO2\n+Mod P\n+" + mod + "\n+Mod M\n+Mod C\n+Mod B\n+Mod A\n");
        {
            const auto check = PostCompilation::check(s, *out, resultOf(p));
            CHECK_EQ(check.redirectedNotLoaded.size(), size_t(1));
            bool blocked = false;
            for (const auto& b : check.blockers)
                blocked |= b.find("redirected plugin copy") != std::string::npos;
            CHECK(blocked);
        }
        writeFile(m.profile / "modlist.txt", "# MO2\n+" + mod + "\n+Mod P\n+Mod M\n+Mod C\n+Mod B\n+Mod A\n");
        CHECK(PostCompilation::check(s, *out, resultOf(p)).redirectedNotLoaded.empty());
        writeFile(m.profile / "plugins.txt", txt);
        Pipeline again(cfg);
        again.scan();
        const auto& s2 = again.session();
        const auto* p2 = s2.findPlugin("ModP.esp");
        const auto* m2 = s2.findPlugin("ModM.esp");
        CHECK(p2 && m2);
        if (p2 && m2) {
            CHECK(p2->behindRedirect);
            CHECK(p2->active);
            CHECK(!p2->generated);
            CHECK_EQ(p2->sourceMod, std::string("Mod P"));
            CHECK(p2->header.description.rfind(kRedirectTag, 0) != 0);
            CHECK(m2->active); // compiled and switched off: still a source
            CHECK_EQ(p2->loadOrder, m2->loadOrder + 1);
            CHECK(p2->missingMasters.empty());
        }
    }
}

// Master Redirection with cells, and the plugins it must leave alone. ModP places a reference to ModM's
// object in ModV's interior cell; ModQ, later and staying, also changes that cell. The copy keeps the
// reference (now naming the output's object) and holds the cell as the game shows it today (ModQ's
// version), not ModP's. Not redirected: a plugin with undescribed data, one another plugin lists as a
// master, and any plugin when the output is not a Mod Organizer 2 mod; then ModM stays and says why.
TEST(master_redirection_writes_cells_as_today_and_leaves_unsafe_plugins_alone)
{
    enum class Case { Cells, Undescribed, Listed, Package };
    for (const auto c : {Case::Cells, Case::Undescribed, Case::Listed, Case::Package}) {
        const std::string name = "redirect_case" + std::to_string(int(c));
        auto m = buildMo2Install(name, "+Mod Z\n+Mod Q\n+Mod P\n+Mod V\n+Mod M\n+Mod C\n+Mod B\n+Mod A\n");
        const auto mods = m.inst / "mods";
        writePlugin(mods / "Mod M" / "ModM.esp", {"Fallout4.esm"},
                    {record("MISC", 0x01000801, {zs("EDID", "ModM_Thing")})});
        writePlugin(mods / "Mod V" / "ModV.esp", {"Fallout4.esm"},
                    {record("CELL", 0x01000800, {zs("EDID", "VaultCell")})});
        std::vector<Record> pRecords = {record("CELL", 0x02000800, {zs("EDID", "VaultCell_P")}),
                                        record("REFR", 0x03000801, {zs("EDID", "P_Thing"), u32("NAME", 0x01000801)})};
        if (c == Case::Undescribed)
            pRecords.push_back(record("KYWD", 0x03000802, {zs("EDID", "P_Odd"), raw("XZZZ", {1, 2, 3, 4})}));
        writePlugin(mods / "Mod P" / "ModP.esp", {"Fallout4.esm", "ModM.esp", "ModV.esp"}, pRecords);
        writePlugin(mods / "Mod Q" / "ModQ.esp", {"Fallout4.esm", "ModV.esp"},
                    {record("CELL", 0x01000800, {zs("EDID", "VaultCell_Q")})});
        std::string plugins = "# test\n*ModA.esp\n*ModB.esp\n*ModC.esp\n*ModM.esp\n*ModV.esp\n*ModP.esp\n*ModQ.esp\n";
        if (c == Case::Listed) {
            writePlugin(mods / "Mod Z" / "ModZ.esp", {"Fallout4.esm", "ModP.esp"},
                        {record("KYWD", 0x02000800, {zs("EDID", "Z_Keyword")})});
            plugins += "*ModZ.esp\n";
        }
        writeFile(m.profile / "plugins.txt", plugins);
        auto cfg = m.cfg;
        cfg.compile.redirectMasters = true;
        cfg.analysis.onlySelected = true;
        cfg.analysis.selectedPlugins = {"ModA.esp", "ModB.esp", "ModC.esp", "ModM.esp"};
        if (c == Case::Package)
            cfg.exportOptions.outputDirectory.clear();
        Pipeline p(cfg);
        p.scan();
        p.analyse();
        const auto& s = p.session();
        const auto* modM = s.findPlugin("ModM.esp");
        const auto* modP = s.findPlugin("ModP.esp");
        CHECK(modM && modP);
        if (!modM || !modP)
            continue;
        if (c != Case::Cells) {
            CHECK(modM->eligibility != Eligibility::Eligible);
            CHECK(s.redirected.empty());
            const char* expect = c == Case::Undescribed ? "data the app cannot place"
                                 : c == Case::Listed    ? "ModZ.esp lists it as a master"
                                                        : "not possible here";
            bool why = false;
            for (const auto& r : modM->reasons)
                why |= r.find("Master Redirection cannot redirect ModP.esp") != std::string::npos &&
                       r.find(expect) != std::string::npos;
            CHECK(why);
            if (c != Case::Listed) // listed by ModZ: ModZ keeps it, so it holds nothing back itself
                CHECK(modP->redirectNote.rfind(c == Case::Package ? "Possible, but needs Mod Organizer 2" : "Not possible: ", 0) == 0);
            continue;
        }
        CHECK_EQ(modM->eligibility, Eligibility::Eligible);
        CHECK(p.compile());
        const auto* out = p.compiledOutput();
        for (const auto& [k, why] : s.redirectFailed)
            std::printf("not redirected %s: %s\n", k.c_str(), why.c_str());
        CHECK(out->isCompiled(modM->index));
        CHECK_EQ(out->redirected.size(), size_t(1));
        if (out->redirected.empty())
            continue;
        const auto& rp = out->redirected.front();
        CHECK(rp.failure.empty());
        CHECK_EQ(rp.winnerCopies, size_t(1)); // the cell, as ModQ has it
        CHECK_EQ(rp.ownVersions, size_t(1));  // the reference
        CHECK_EQ(rp.dropped, size_t(0));
        auto result = p.exportOutputs();
        for (const auto& is : p.validation()->issues)
            if (is.severity == Severity::Error)
                std::printf("ERR %s: %s\n", is.category.c_str(), is.message.c_str());
        CHECK_EQ(p.validation()->errors, uint64_t(0));
        CHECK_EQ(result.redirectedCopies.size(), size_t(1));
        if (result.redirectedCopies.empty())
            continue;
        auto files = result.pluginFiles;
        files.push_back(result.redirectedCopies.front());
        OutputSet set(files);
        const auto* cell = set.byEditorId("VaultCell_Q");
        const auto* ref = set.byEditorId("P_Thing");
        const auto* thing = set.byEditorId("ModM_Thing");
        CHECK(cell && ref && thing);
        CHECK(set.byEditorId("VaultCell_P") == nullptr);
        if (cell && ref && thing) {
            CHECK_EQ(cell->plugin, std::string("ModP.esp"));
            CHECK(set.identity(*cell) == std::make_pair(std::string("ModV.esp"), uint32_t(0x800)));
            CHECK(set.identity(*ref) == std::make_pair(std::string("ModP.esp"), uint32_t(0x801)));
            const auto* nameSub = ref->record.find(Signature("NAME"));
            CHECK(nameSub != nullptr);
            if (nameSub)
                CHECK(set.resolve(*ref, loadLE<uint32_t>(nameSub->data.data())) == set.identity(*thing));
            CHECK(thing->plugin.rfind("Dummy_Plugin_", 0) == 0);
        }
    }
}

// Master Redirection, harder cases. ModP is light-flagged and its list names records of two compiled
// plugins that go to different outputs: the copy lists both outputs and keeps the light flag and its own
// object IDs. ModP also overrides a base game keyword that ModL (compiled, later) overrides the same way:
// the outputs hold no override identical to ModP's, so the copy keeps ModP's (the game shows that version
// today); leaving it out would let the base game's version win.
TEST(master_redirection_light_plugin_several_outputs_and_identical_later_override)
{
    auto m = buildMo2Install("redirect_hard", "+Mod L\n+Mod P\n+Mod N\n+Mod M\n+Mod C\n+Mod B\n+Mod A\n");
    const auto mods = m.inst / "mods";
    writePlugin(mods / "Mod M" / "ModM.esp", {"Fallout4.esm"}, {record("KYWD", 0x01000800, {zs("EDID", "M_Keyword")})});
    writePlugin(mods / "Mod N" / "ModN.esp", {"Fallout4.esm"}, {record("MISC", 0x01000800, {zs("EDID", "N_Thing")})});
    writePlugin(mods / "Mod P" / "ModP.esp", {"Fallout4.esm", "ModM.esp", "ModN.esp"},
                {record("FLST", 0x03000800, {zs("EDID", "P_List"), u32("LNAM", 0x01000800), u32("LNAM", 0x02000800)}),
                 record("KYWD", 0x00000801, {zs("EDID", "BaseKeyword2_Changed")})},
                RecordFlags::Light);
    writePlugin(mods / "Mod L" / "ModL.esp", {"Fallout4.esm"},
                {record("KYWD", 0x00000801, {zs("EDID", "BaseKeyword2_Changed")})});
    writeFile(m.profile / "plugins.txt", "# test\n*ModA.esp\n*ModB.esp\n*ModC.esp\n*ModM.esp\n*ModN.esp\n*ModP.esp\n*ModL.esp\n");
    auto cfg = m.cfg;
    cfg.compile.redirectMasters = true;
    cfg.compile.outputCount = 3;
    cfg.compile.strategy = AllocationStrategy::UserDefined;
    cfg.compile.rules = {{"KYWD", 1}, {"MISC", 2}};
    cfg.analysis.onlySelected = true;
    cfg.analysis.selectedPlugins = {"ModA.esp", "ModB.esp", "ModC.esp", "ModM.esp", "ModN.esp", "ModL.esp"};
    Pipeline p(cfg);
    p.scan();
    p.analyse();
    const auto& s = p.session();
    const auto* modP = s.findPlugin("ModP.esp");
    CHECK(modP && s.redirected.count(modP->index));
    CHECK(p.compile());
    const auto* out = p.compiledOutput();
    for (const auto& [k, why] : s.redirectFailed)
        std::printf("not redirected %s: %s\n", k.c_str(), why.c_str());
    CHECK(out->isCompiled(s.findPlugin("ModM.esp")->index));
    CHECK(out->isCompiled(s.findPlugin("ModN.esp")->index));
    CHECK(out->isCompiled(s.findPlugin("ModL.esp")->index));
    CHECK_EQ(out->redirected.size(), size_t(1));
    if (out->redirected.empty())
        return;
    const auto& rp = out->redirected.front();
    CHECK(rp.failure.empty());
    CHECK_EQ(rp.ownVersions, size_t(2)); // the list and the keyword override
    CHECK_EQ(rp.dropped, size_t(0));
    size_t outputMasters = 0;
    for (const auto& n : rp.masterNames)
        outputMasters += n.rfind("Dummy_Plugin_", 0) == 0;
    CHECK_EQ(outputMasters, size_t(2));
    auto result = p.exportOutputs();
    for (const auto& is : p.validation()->issues)
        if (is.severity == Severity::Error)
            std::printf("ERR %s: %s\n", is.category.c_str(), is.message.c_str());
    CHECK_EQ(p.validation()->errors, uint64_t(0));
    CHECK_EQ(result.redirectedCopies.size(), size_t(1));
    if (result.redirectedCopies.empty())
        return;
    CHECK(readPluginHeader(result.redirectedCopies.front()).record.flags & RecordFlags::Light);
    auto files = result.pluginFiles;
    files.push_back(result.redirectedCopies.front());
    OutputSet set(files);
    const auto* list = set.byEditorId("P_List");
    const auto* mk = set.byEditorId("M_Keyword");
    const auto* nt = set.byEditorId("N_Thing");
    CHECK(list && mk && nt);
    if (list && mk && nt) {
        CHECK(mk->plugin != nt->plugin);
        CHECK(set.identity(*list) == std::make_pair(std::string("ModP.esp"), uint32_t(0x800)));
        std::vector<std::pair<std::string, uint32_t>> named;
        for (const auto& sr : list->record.subrecords)
            if (sr.signature == Signature("LNAM"))
                named.push_back(set.resolve(*list, loadLE<uint32_t>(sr.data.data())));
        CHECK(named == (std::vector<std::pair<std::string, uint32_t>>{set.identity(*mk), set.identity(*nt)}));
    }
    // The keyword override: in the copy (last), as ModP and ModL have it.
    const auto* kw = set.byEditorId("BaseKeyword2_Changed");
    CHECK(kw != nullptr);
    if (kw) {
        CHECK_EQ(kw->plugin, std::string("ModP.esp"));
        CHECK(set.identity(*kw) == std::make_pair(std::string("Fallout4.esm"), uint32_t(0x801)));
    }
}

// Master Redirection with a previs file. ModP's own interior cell has a previs file naming ModP's reference
// and ModM's object in ModP's numbering (ModP lists Fallout4.esm, ModM and ModN). The copy lists fewer
// masters, so the game would read the file in another numbering: it is translated into the copy's and
// written loose, naming the same records.
TEST(master_redirection_translates_previs_files_of_its_cells)
{
    auto m = buildMo2Install("redirect_previs", "+Mod P\n+Mod N\n+Mod M\n+Mod C\n+Mod B\n+Mod A\n");
    const auto mods = m.inst / "mods";
    writePlugin(mods / "Mod M" / "ModM.esp", {"Fallout4.esm"}, {record("MISC", 0x01000801, {zs("EDID", "M_Thing")})});
    writePlugin(mods / "Mod N" / "ModN.esp", {"Fallout4.esm"}, {record("KYWD", 0x01000800, {zs("EDID", "N_Keyword")})});
    writePlugin(mods / "Mod P" / "ModP.esp", {"Fallout4.esm", "ModM.esp", "ModN.esp"},
                {record("CELL", 0x03000800, {zs("EDID", "P_Cell")}),
                 record("REFR", 0x03000801, {zs("EDID", "P_Ref"), u32("NAME", 0x01000801)})});
    std::vector<uint8_t> uvd(0x150 + 12, 0);
    storeLE<uint32_t>(uvd.data(), 0xD6000012);
    storeLE<uint32_t>(uvd.data() + 0x08, uint32_t(uvd.size()));
    storeLE<uint32_t>(uvd.data() + 0x40, 3);
    storeLE<uint32_t>(uvd.data() + 0x50, 0x150);
    storeLE<uint32_t>(uvd.data() + 0x150, 0xFD000000); // a combined object: not a FormID
    storeLE<uint32_t>(uvd.data() + 0x154, 0x03000801); // ModP's reference, in ModP's numbering
    storeLE<uint32_t>(uvd.data() + 0x158, 0x01000801); // ModM's object
    writeFile(mods / "Mod P" / "Vis" / "ModP.esp" / "00000800.uvd", std::string(uvd.begin(), uvd.end()));
    writeFile(m.profile / "plugins.txt", "# test\n*ModA.esp\n*ModB.esp\n*ModC.esp\n*ModM.esp\n*ModN.esp\n*ModP.esp\n");
    auto cfg = m.cfg;
    cfg.compile.redirectMasters = true;
    cfg.compile.outputCount = 1;
    cfg.analysis.onlySelected = true;
    cfg.analysis.selectedPlugins = {"ModA.esp", "ModB.esp", "ModC.esp", "ModM.esp", "ModN.esp"};
    Pipeline p(cfg);
    p.scan();
    p.analyse();
    const auto& s = p.session();
    CHECK(s.redirected.count(s.findPlugin("ModP.esp")->index));
    CHECK(p.compile());
    const auto* out = p.compiledOutput();
    for (const auto& [k, why] : s.redirectFailed)
        std::printf("not redirected %s: %s\n", k.c_str(), why.c_str());
    CHECK_EQ(out->redirected.size(), size_t(1));
    if (out->redirected.empty() || !out->redirected.front().failure.empty())
        return;
    const auto& rp = out->redirected.front();
    CHECK_EQ(rp.previsFiles.size(), size_t(1));
    if (!rp.previsFiles.empty()) {
        CHECK_EQ(rp.previsFiles.front().formIds, size_t(2));
        CHECK_EQ(rp.previsFiles.front().changed, size_t(2));
        CHECK_EQ(rp.previsFiles.front().output, std::string("ModP.esp"));
    }
    auto result = p.exportOutputs();
    CHECK_EQ(p.validation()->errors, uint64_t(0));
    if (result.redirectedCopies.empty())
        return;
    const auto written = slurp(result.directory / "vis" / "modp.esp" / "00000800.uvd");
    CHECK_EQ(written.size(), uvd.size());
    if (written.size() != uvd.size())
        return;
    auto files = result.pluginFiles;
    files.push_back(result.redirectedCopies.front());
    OutputSet set(files);
    const auto* cell = set.byEditorId("P_Cell");
    const auto* ref = set.byEditorId("P_Ref");
    const auto* thing = set.byEditorId("M_Thing");
    CHECK(cell && ref && thing);
    if (cell && ref && thing) {
        auto id = [&](size_t at) { return loadLE<uint32_t>(reinterpret_cast<const uint8_t*>(written.data()) + at); };
        CHECK_EQ(id(0x150), 0xFD000000u);
        CHECK(set.resolve(*cell, id(0x154)) == set.identity(*ref)); // read in the copy's numbering
        CHECK(set.resolve(*cell, id(0x158)) == set.identity(*thing));
        CHECK(id(0x154) != 0x03000801u);
    }
}

// Switch back: undoes the last Apply to Game from its backups. Profile files return to exactly what they held
// before; a file changed after Apply is reported (switching back replaces that change too); a second switch
// back finds nothing to do; switching back is itself backed up.
TEST(switch_back_restores_the_setup_before_apply)
{
    auto m = buildMo2Install("switch_back");
    Pipeline p(m.cfg);
    p.scan();
    p.analyse();
    CHECK(p.compile());
    p.exportOutputs();
    auto r = resultOf(p);
    const auto modName = mo2::outputModName(p.session(), p.exportResult()->packageRoot);
    const auto records = p.exportResult()->outputRoot;
    const std::string modlistBefore = slurp(m.profile / "modlist.txt");
    const std::string pluginsBefore = slurp(m.profile / "plugins.txt");
    {
        FileTransaction tx("Switch back");
        const auto plan = switch_back::plan(tx, records);
        CHECK(!plan.possible);
        CHECK(!plan.nothing.empty()); // nothing applied yet
    }
    {
        ApplyOptions o;
        o.enableOutputMod = modName;
        FileTransaction tx("Apply to Game");
        auto plan = PostCompilation::planApply(tx, p.session(), *p.compiledOutput(), r, records, o);
        CHECK(plan.check.blockers.empty());
        tx.apply();
        switch_back::record(tx, records, p.exportResult()->runName);
    }
    CHECK(slurp(m.profile / "plugins.txt") != pluginsBefore);
    CHECK(slurp(m.profile / "modlist.txt") != modlistBefore);
    const auto last = switch_back::latest(records);
    CHECK(last.has_value());
    if (!last)
        return;
    CHECK_EQ(last->build, p.exportResult()->runName);
    CHECK(!last->files.empty());
    // A change after Apply (as the mod manager would make one).
    writeFile(m.profile / "plugins.txt", slurp(m.profile / "plugins.txt") + "*Extra.esp\n");
    {
        FileTransaction tx("Switch back");
        const auto plan = switch_back::plan(tx, records);
        CHECK(plan.possible);
        CHECK(plan.problems.empty());
        CHECK_EQ(plan.changedSince.size(), size_t(1));
        tx.apply();
        switch_back::markSwitchedBack(records);
        bool backedUp = false;
        for (const auto& b : tx.backups())
            backedUp |= b.filename().string().rfind("plugins.txt.multiplexer-backup-", 0) == 0;
        CHECK(backedUp); // the switch back can be undone too
    }
    CHECK_EQ(slurp(m.profile / "plugins.txt"), pluginsBefore);
    CHECK_EQ(slurp(m.profile / "modlist.txt"), modlistBefore);
    {
        FileTransaction tx("Switch back");
        const auto plan = switch_back::plan(tx, records);
        CHECK(!plan.possible);
        CHECK(plan.nothing.find("already switched back") != std::string::npos);
        CHECK(tx.empty());
    }
}

// A rescan of an unchanged mod space keeps the scan tables (they hold exactly that scan); any change to a
// plugin writes them again.
TEST(rescan_keeps_unchanged_scan_results_and_rewrites_changed_ones)
{
    auto root = buildInstall("rescan_keep");
    auto cfg = configFor(root);
    auto count = [&](Pipeline& p) { return *p.database()->scalar("SELECT COUNT(*) FROM Records"); };
    int64_t first = 0;
    {
        Pipeline p(cfg);
        p.scan();
        first = count(p);
        CHECK(first > 0);
        CHECK(!db::DatabaseWriter(*p.database()).meta("scan_key").value_or("").empty());
    }
    {
        Pipeline p(cfg);
        p.scan();
        CHECK_EQ(count(p), first); // kept as they were
        p.analyse();
        CHECK(p.compile());
    }
    // ModC gains a record: the tables are written again and hold it.
    writePlugin(root / "Game" / "Data" / "ModC.esp", {"Fallout4.esm"},
                {record("KYWD", 0x01000900, {zs("EDID", "ModC_NewKeyword")})});
    {
        Pipeline p(cfg);
        p.scan();
        CHECK(*p.database()->scalar("SELECT COUNT(*) FROM Records WHERE editor_id = 'ModC_NewKeyword'") == 1);
    }
}

// Benchmark (runs only with FO4MX_BENCH=1; FO4MX_BENCH_PLUGINS sets the count, default 1400): a generated
// load order the size of a large real one, timed stage by stage.
TEST(benchmark_large_load_order)
{
    const char* on = std::getenv("FO4MX_BENCH");
    if (!on || std::string(on) != "1")
        return;
    const char* countEnv = std::getenv("FO4MX_BENCH_PLUGINS");
    const int plugins = countEnv ? std::atoi(countEnv) : 1400;
    const char* scaleEnv = std::getenv("FO4MX_BENCH_SCALE"); // multiplies the base game's records
    const uint32_t scale = scaleEnv ? static_cast<uint32_t>(std::max(1, std::atoi(scaleEnv))) : 1;
    auto root = tempDir("bench");
    auto data = root / "Game" / "Data";
    std::filesystem::create_directories(data);
    using Clock = std::chrono::steady_clock;
    auto t0 = Clock::now();
    {
        std::vector<Record> base;
        for (uint32_t i = 0; i < 10000; ++i)
            base.push_back(record("KYWD", 0x00001000 + i, {zs("EDID", "BaseKw" + std::to_string(i))}));
        for (uint32_t i = 0; i < 10000; ++i)
            base.push_back(record("MISC", 0x00004000 + i, {zs("EDID", "BaseMisc" + std::to_string(i)), u32("FULL", i)}));
        for (uint32_t i = 0; i < 100000 * (scale - 1); ++i) // bulk: records nothing overrides
            base.push_back(record("STAT", 0x00100000 + i, {zs("EDID", "BaseStat" + std::to_string(i))}));
        for (uint32_t i = 0; i < 2000; ++i)
            base.push_back(record("FLST", 0x00008000 + i,
                                  {zs("EDID", "BaseList" + std::to_string(i)), u32("LNAM", 0x00001000 + i)}));
        for (uint32_t c = 0; c < 200; ++c) {
            base.push_back(record("CELL", 0x00009000 + c * 32, {zs("EDID", "BaseCell" + std::to_string(c))}));
            for (uint32_t r = 1; r <= 20; ++r)
                base.push_back(record("REFR", 0x00009000 + c * 32 + r, {u32("NAME", 0x00004000 + r)}));
        }
        writePlugin(data / "Fallout4.esm", {}, base, RecordFlags::Master);
    }
    std::string list;
    for (int p = 0; p < plugins; ++p) {
        const std::string name = "Bench" + std::to_string(p) + ".esp";
        std::vector<std::string> masters = {"Fallout4.esm"};
        const bool chained = p % 10 == 9;
        if (chained)
            masters.push_back("Bench" + std::to_string(p - 1) + ".esp");
        const uint32_t self = static_cast<uint32_t>(masters.size()) << 24;
        std::vector<Record> recs;
        for (uint32_t i = 0; i < 40; ++i)
            recs.push_back(record(i % 2 ? "KYWD" : "MISC", self | (0x800 + i),
                                  {zs("EDID", "B" + std::to_string(p) + "_" + std::to_string(i))}));
        for (uint32_t i = 0; i < 20; ++i) {
            const uint32_t target = 0x00004000 + (uint32_t(p) * 7 + i * 13) % 10000;
            recs.push_back(record("MISC", target, {zs("EDID", "BaseMisc" + std::to_string(target - 0x4000)), u32("FULL", uint32_t(p))}));
        }
        for (uint32_t i = 0; i < 10; ++i) {
            const uint32_t list = 0x00008000 + (uint32_t(p) * 3 + i) % 2000;
            recs.push_back(record("FLST", list, {zs("EDID", "BaseList" + std::to_string(list - 0x8000)),
                                                 u32("LNAM", 0x00001000 + (list - 0x8000)), u32("LNAM", self | 0x801)}));
        }
        const uint32_t cell = 0x00009000 + (uint32_t(p) % 200) * 32;
        recs.push_back(record("CELL", cell, {zs("EDID", "BaseCell" + std::to_string((cell - 0x9000) / 32))}));
        for (uint32_t r = 0; r < 10; ++r)
            recs.push_back(record("REFR", self | (0x900 + r), {u32("NAME", self | 0x800)}));
        writePlugin(data / name, masters, recs);
        list += "*" + name + "\n";
    }
    writeFile(root / "plugins.txt", list);
    // With FO4MX_BENCH_ASSETS=1: archives, loose files and scripts as a real install has them (base game
    // archives of 150,000 files; per mod an archive of 40 files, a script naming the mod, 10 loose files).
    if (const char* assets = std::getenv("FO4MX_BENCH_ASSETS"); assets && std::string(assets) == "1") {
        std::vector<std::pair<std::string, std::vector<uint8_t>>> base;
        for (int i = 0; i < 150000; ++i)
            base.push_back({"meshes\\base\\dir" + std::to_string(i % 500) + "\\m" + std::to_string(i) + ".nif",
                            std::vector<uint8_t>(64, uint8_t(i))});
        writeGeneralBa2(data / "Fallout4 - Meshes.ba2", base, false);
        for (int p = 0; p < plugins; ++p) {
            const std::string stem = "Bench" + std::to_string(p);
            std::vector<std::pair<std::string, std::vector<uint8_t>>> files;
            for (int i = 0; i < 40; ++i)
                files.push_back({"meshes\\" + stem + "\\m" + std::to_string(i) + ".nif", std::vector<uint8_t>(128, 1)});
            files.push_back({"scripts\\" + stem + "_quest.pex", testScript(0x800, stem + ".esp", {})});
            writeGeneralBa2(data / (stem + " - Main.ba2"), files, p % 2 == 0);
            for (int i = 0; i < 10; ++i)
                writeFile(data / "textures" / stem / ("t" + std::to_string(i) + ".dds"), std::string(256, 'x'));
        }
        std::printf("assets generated in %.1fs\n", std::chrono::duration<double>(Clock::now() - t0).count());
    }
    auto secs = [](Clock::time_point a) { return std::chrono::duration<double>(Clock::now() - a).count(); };
    std::printf("generated %d plugins in %.1fs\n", plugins, secs(t0));
    auto cfg = configFor(root);
    cfg.compile.autoOutputs = true;
    cfg.compile.autoMerge = true; // the generated scripts name their plugins: relinked
    // 1,400 archives do not fit the INI's archive list: as a real setup that size, use the F4SE archive loader.
    cfg.f4seArchiveLoader = true;
    cfg.archiveLoaderDll = root / "MultiplexerArchiveLoader.dll";
    writeFile(cfg.archiveLoaderDll, "dll");
    Pipeline p(cfg);
    auto t = Clock::now();
    p.scan();
    std::printf("scan     %.1fs\n", secs(t));
    t = Clock::now();
    p.analyse();
    std::printf("analyse  %.1fs\n", secs(t));
    t = Clock::now();
    const bool ok = p.compile();
    std::printf("compile  %.1fs (%s, %zu records)\n", secs(t), ok ? "ok" : "failed",
                p.compiledOutput() ? p.compiledOutput()->records.size() : size_t(0));
    t = Clock::now();
    if (ok)
        p.exportOutputs();
    std::printf("export   %.1fs\n", secs(t));
    t = Clock::now();
    Pipeline again(cfg);
    again.scan();
    again.analyse();
    std::printf("rescan + analyse (cache) %.1fs\n", secs(t));
    CHECK(ok);
}

TEST(mo2_apply_enables_the_output_mod_and_switches_once_mo2_is_closed)
{
    auto m = buildMo2Install("mo2_apply");
    Pipeline p(m.cfg);
    p.scan();
    p.analyse();
    CHECK(p.compile());
    p.exportOutputs();
    auto r = resultOf(p);
    CHECK(r.success);
    // Every export is a mod of its own in the mods folder: "Multiplexer Output DDMMYY HHMMSS".
    const auto modName = mo2::outputModName(p.session(), p.exportResult()->packageRoot);
    CHECK(output::isRunName(modName));
    CHECK_EQ(p.exportResult()->packageRoot.parent_path(), m.inst / "mods");
    const std::string modlistBefore = slurp(m.profile / "modlist.txt");
    const std::string pluginsBefore = slurp(m.profile / "plugins.txt");

    // The output mod is not enabled yet: the game would not see the outputs.
    auto d = PostCompilation::check(p.session(), *p.compiledOutput(), r);
    CHECK(!d.missingOutputs.empty());
    CHECK(!d.blockers.empty());
    CHECK(PostCompilation::check(p.session(), *p.compiledOutput(), r, modName).missingOutputs.empty());

    // MO2 running: nothing in the profile is touched.
    {
        ApplyOptions o;
        o.enableOutputMod = modName;
        o.managerRunning = true;
        FileTransaction tx("Apply to Game");
        auto plan = PostCompilation::planApply(tx, p.session(), *p.compiledOutput(), r, p.exportResult()->directory, o);
        bool mentions = false;
        for (const auto& b : plan.check.blockers)
            mentions |= b.find("Mod Organizer 2 is running") != std::string::npos;
        CHECK(mentions);
        CHECK(tx.empty());
    }
    // MO2 closed: the output mod is enabled at the top, the plugins switched, every mod kept.
    {
        ApplyOptions o;
        o.enableOutputMod = modName;
        FileTransaction tx("Apply to Game");
        auto plan = PostCompilation::planApply(tx, p.session(), *p.compiledOutput(), r, p.exportResult()->directory, o);
        CHECK(plan.check.blockers.empty());
        CHECK(plan.enablesMod);
        CHECK(plan.writesLoadOrder);
        for (const auto& g : plan.ghosts)
            CHECK(!g.ok()); // never ghosting under MO2
        tx.apply();
    }
    const auto lines = mo2::readModList(m.profile);
    CHECK(lines.size() == 4);
    CHECK(lines[0].flag == '+' && lines[0].name == modName);
    CHECK(lines[1].flag == '+' && lines[1].name == "Mod C"); // order and state preserved
    CHECK(lines[2].flag == '+' && lines[2].name == "Mod B");
    CHECK(lines[3].flag == '+' && lines[3].name == "Mod A");
    CHECK(slurp(m.profile / "modlist.txt").rfind("# This file was automatically generated", 0) == 0);
    const auto txt = slurp(m.profile / "plugins.txt");
    for (const auto& i : r.included) {
        // A plugin replaced by an archive loader of the same name (in the output mod) stays enabled.
        const bool loader = p.compiledOutput()->hasArchiveLoader(p.session().findPlugin(i.name)->index);
        CHECK_EQ(activeIn(txt, i.name), loader);
    }
    for (const auto& f : r.outputPlugins)
        CHECK(activeIn(txt, pathToUtf8(f.filename())));
    CHECK(activeIn(txt, "ModC.esp"));
    CHECK_EQ(countBackups(m.profile, "modlist.txt"), size_t(1));
    CHECK_EQ(countBackups(m.profile, "plugins.txt"), size_t(1));
    CHECK(slurp(m.profile / "modlist.txt") != modlistBefore);
    CHECK(slurp(m.profile / "plugins.txt") != pluginsBefore);
    auto after = PostCompilation::check(p.session(), *p.compiledOutput(), r);
    CHECK(after.missingOutputs.empty());
    CHECK(after.stillEnabled.empty());

    // Which mods the compiled plugins come from.
    std::vector<std::string> names;
    for (const auto& i : r.included)
        names.push_back(i.name);
    auto own = mo2::ownership(p.session(), names);
    CHECK_EQ(own.plugins, names.size());
    CHECK(own.mods >= 1);
    bool listsModA = false;
    for (const auto& l : own.lines)
        listsModA |= l.rfind("Mod A: ", 0) == 0;
    CHECK(listsModA);
}

TEST(mo2_a_new_export_mod_switches_the_earlier_one_off)
{
    auto m = buildMo2Install("mo2_twoexports", "+Multiplexer Output 010126 120000\n+Mod C\n+Mod B\n+Mod A\n");
    FileTransaction tx("enable");
    mo2::planEnableMod(tx, m.profile, "Multiplexer Output 020126 120000", [](const std::string& mod) {
        return output::isRunName(mod) && mod != "Multiplexer Output 020126 120000";
    });
    tx.apply();
    const auto lines = mo2::readModList(m.profile);
    CHECK(lines.size() == 5);
    CHECK(lines[0].flag == '+' && lines[0].name == "Multiplexer Output 020126 120000");
    CHECK(lines[1].flag == '-' && lines[1].name == "Multiplexer Output 010126 120000"); // off, folder untouched
    CHECK(lines[2].flag == '+' && lines[2].name == "Mod C");
}

TEST(mo2_disabled_output_mod_is_enabled_in_place)
{
    auto m = buildMo2Install("mo2_inplace", "+Mod C\n-Multiplexer Output\n+Mod B\n+Mod A\n");
    Pipeline p(m.cfg);
    p.scan();
    p.analyse();
    CHECK(p.compile());
    p.exportOutputs();
    FileTransaction tx("enable");
    mo2::planEnableMod(tx, m.profile, "Multiplexer Output");
    tx.apply();
    const auto lines = mo2::readModList(m.profile);
    CHECK(lines.size() == 4);
    CHECK(lines[1].flag == '+' && lines[1].name == "Multiplexer Output"); // where it was
    CHECK(lines[0].name == "Mod C" && lines[2].name == "Mod B" && lines[3].name == "Mod A");
    CHECK(mo2::modEnabled(m.profile, "Multiplexer Output"));
}

TEST(mo2_zip_goes_to_the_downloads_folder_while_switching_waits)
{
    auto m = buildMo2Install("mo2_zip");
    m.cfg.exportOptions.outputDirectory = m.root / "Multiplexer Output" / "Data"; // not a mod: install the zip
    Pipeline p(m.cfg);
    p.scan();
    p.analyse();
    CHECK(p.compile());
    p.exportOutputs();
    auto r = resultOf(p);
    CHECK_EQ(p.session().install.downloadsPath, m.inst / "downloads");
    CHECK(mo2::outputModName(p.session(), m.cfg.exportOptions.outputDirectory).empty());
    const std::string pluginsBefore = slurp(m.profile / "plugins.txt");
    ApplyOptions o;
    o.zipTo = vortex::uniqueName(p.session().install.downloadsPath, "Multiplexer Output.zip");
    o.managerRunning = true; // copying into the downloads folder is fine while MO2 runs
    FileTransaction tx("Apply to Game");
    auto plan = PostCompilation::planApply(tx, p.session(), *p.compiledOutput(), r, p.exportResult()->directory, o);
    CHECK(plan.copiesZip);
    CHECK(!plan.check.blockers.empty());
    CHECK_EQ(tx.operations().size(), size_t(1));
    tx.apply();
    CHECK(std::filesystem::exists(m.inst / "downloads" / "Multiplexer Output.zip"));
    CHECK_EQ(slurp(m.profile / "plugins.txt"), pluginsBefore);

    // Installed by hand as a mod with another name, enabled at the bottom: visible, so switching may go ahead.
    std::filesystem::create_directories(m.inst / "mods" / "Compiled");
    for (const auto& f : r.outputPlugins)
        std::filesystem::copy_file(f, m.inst / "mods" / "Compiled" / f.filename());
    writeFile(m.profile / "modlist.txt", "# header\n+Compiled\n+Mod C\n+Mod B\n+Mod A\n");
    CHECK(PostCompilation::check(p.session(), *p.compiledOutput(), r).missingOutputs.empty());
    // A different copy of an output winning in a higher-priority mod counts as not installed.
    std::filesystem::create_directories(m.inst / "mods" / "Stale");
    writeFile(m.inst / "mods" / "Stale" / r.outputPlugins.front().filename(), "old build");
    writeFile(m.profile / "modlist.txt", "# header\n+Stale\n+Compiled\n+Mod C\n+Mod B\n+Mod A\n");
    CHECK(!PostCompilation::check(p.session(), *p.compiledOutput(), r).missingOutputs.empty());
}

TEST(mo2_instances_are_listed_never_chosen)
{
    auto dir = tempDir("mo2instances");
    writeFile(dir / "ModOrganizer" / "Fallout 4" / "ModOrganizer.ini", "[General]\ngameName=Fallout 4\n");
    writeFile(dir / "ModOrganizer" / "Second FO4" / "ModOrganizer.ini", "[General]\ngameName=Fallout 4\n");
    writeFile(dir / "ModOrganizer" / "Skyrim" / "ModOrganizer.ini", "[General]\ngameName=Skyrim Special Edition\n");
    writeFile(dir / "ModOrganizer" / "VR" / "ModOrganizer.ini", "[General]\ngameName=Fallout 4 VR\n");
    const char* old = std::getenv("LOCALAPPDATA");
    const std::string saved = old ? old : "";
#ifdef _WIN32
    _putenv_s("LOCALAPPDATA", pathToUtf8(dir).c_str());
#else
    setenv("LOCALAPPDATA", pathToUtf8(dir).c_str(), 1);
#endif
    auto found = findMo2Instances();
#ifdef _WIN32
    _putenv_s("LOCALAPPDATA", saved.c_str());
#else
    if (old)
        setenv("LOCALAPPDATA", saved.c_str(), 1);
    else
        unsetenv("LOCALAPPDATA");
#endif
    CHECK_EQ(found.size(), size_t(2));
    for (const auto& f : found) {
        const auto name = pathToUtf8(f.filename());
        CHECK(name == "Fallout 4" || name == "Second FO4");
    }
}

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

// Change provenance through the pipeline (milestone 1, test 10): Base.esm defines an armor with one
// keyword. ModB.esp adds a second keyword; ModC.esp, made from Base.esm alone, changes the armor's data and
// wins. The conflict entry traces ModB's keyword as omitted from ModC (not made with ModB as a master), the
// Conflict Report says so in those terms, and a second run restores the same trace from the build cache.
TEST(conflict_report_traces_changes_not_in_the_winner)
{
    auto root = buildInstall("provenance");
    auto data = root / "Game" / "Data";
    auto armor = [](std::vector<uint32_t> keywords, uint8_t value) {
        return record("ARMO", 0x01000800,
                      {zs("EDID", "Hat"), raw("DATA", {value, 0, 0, 0, 0, 0, 0, 0}),
                       u32("KSIZ", static_cast<uint32_t>(keywords.size())), formIds("KWDA", keywords)});
    };
    writePlugin(data / "Base.esm", {"Fallout4.esm"},
                {armor({0x01000801}, 10), record("KYWD", 0x01000801, {zs("EDID", "Plain")}),
                 record("KYWD", 0x01000802, {zs("EDID", "LaserSlot")})},
                ESM);
    writePlugin(data / "ModB.esp", {"Fallout4.esm", "Base.esm"}, {armor({0x01000801, 0x01000802}, 10)});
    writePlugin(data / "ModC.esp", {"Fallout4.esm", "Base.esm"}, {armor({0x01000801}, 99)});
    writeFile(root / "plugins.txt", "*Base.esm\n*ModA.esp\n*ModB.esp\n*ModC.esp\n");
    auto check = [&](bool cached) {
        Pipeline p(configFor(root));
        p.scan();
        p.analyse();
        const auto& s = p.session();
        if (cached)
            CHECK(p.conflicts()->reusedGroups > 0);
        const auto* e = p.conflicts()->find({s.findPlugin("Base.esm")->index, 0x800});
        CHECK(e != nullptr);
        if (!e)
            return;
        CHECK_EQ(e->lostChanges, size_t(1));
        const TracedChange* lost = nullptr;
        for (const auto& t : e->changes)
            if (isLost(t.status))
                lost = &t;
        CHECK(lost != nullptr);
        if (!lost)
            return;
        CHECK(lost->status == ChangeStatus::OmittedLater);
        CHECK(lost->op == ChangeOp::Add);
        CHECK_EQ(s.pluginName(lost->source), std::string("ModB.esp"));
        CHECK_EQ(s.pluginName(lost->lostAt), std::string("ModC.esp"));
        CHECK(lost->item.find("LaserSlot") != std::string::npos);
        // An element of a sorted set, from Base.esm (a master of the winner): low risk.
        CHECK(lost->cls == CompatClass::Green);
        CHECK(lost->requiredMasters.empty());
        CHECK_EQ(p.conflicts()->lostByClass[0], size_t(1));
        ReportContext ctx;
        ctx.session = &s;
        ctx.conflicts = p.conflicts();
        const std::string text = ReportGenerator::text(ReportKind::Conflict, ctx);
        CHECK(text.find("Changes not in the winning version") != std::string::npos);
        CHECK(text.find("not in ModC.esp, which was not made with ModB.esp as a master") != std::string::npos);
        // The keywords merge: the merged version a build writes holds ModB's keyword (kept through the cache).
        CHECK(lost->inMerged);
        // Diagnostics, "a mod doesn't seem to work": not overwritten with a build, only without one.
        const auto ow = findOverwrittenChanges(s, p.conflicts(), "ModB.esp");
        CHECK_EQ(ow.lost, size_t(0));
        CHECK_EQ(ow.merged, size_t(1));
        CHECK(ow.overwriters.empty());
        const auto owText = formatOverwrittenChanges(s, ow, "ModB.esp");
        CHECK(owText.find("merged version a Multiplexer build writes") != std::string::npos);
        CHECK_EQ(findOverwrittenChanges(s, p.conflicts(), "ModC.esp").lost, size_t(0));
    };
    check(false);
    check(true);
}

// The compatibility patch plan (phase 7). Base.esm defines an armor; ModB.esp adds a keyword (Green: carried
// by default); ModD.esp and ModE.esp set its data to different values (Yellow, competing: wait for a
// decision); ModC.esp wins and holds neither. Carrying both competing values blocks the record; keeping one
// makes it ready. Choices are saved and apply again in a new run.
TEST(patch_plan_defaults_decisions_and_validation)
{
    auto root = buildInstall("patchplan");
    auto data = root / "Game" / "Data";
    auto armor = [](std::vector<uint32_t> keywords, uint8_t value, const char* name) {
        return record("ARMO", 0x01000800,
                      {zs("EDID", "Hat"), zs("FULL", name), raw("DATA", {value, 0, 0, 0, 0, 0, 0, 0}),
                       u32("KSIZ", static_cast<uint32_t>(keywords.size())), formIds("KWDA", keywords)});
    };
    writePlugin(data / "Base.esm", {"Fallout4.esm"},
                {armor({0x01000801}, 10, "Hat"), record("KYWD", 0x01000801, {zs("EDID", "Plain")}),
                 record("KYWD", 0x01000802, {zs("EDID", "LaserSlot")})},
                ESM);
    writePlugin(data / "ModB.esp", {"Fallout4.esm", "Base.esm"}, {armor({0x01000801, 0x01000802}, 10, "Hat")});
    writePlugin(data / "ModD.esp", {"Fallout4.esm", "Base.esm"}, {armor({0x01000801}, 20, "Hat")});
    writePlugin(data / "ModE.esp", {"Fallout4.esm", "Base.esm"}, {armor({0x01000801}, 30, "Hat")});
    writePlugin(data / "ModC.esp", {"Fallout4.esm", "Base.esm"}, {armor({0x01000801}, 10, "Better Hat")});
    writeFile(root / "plugins.txt", "*Base.esm\n*ModA.esp\n*ModB.esp\n*ModD.esp\n*ModE.esp\n*ModC.esp\n");
    auto cfg = configFor(root);
    cfg.patchPlanDecisions = root / "decisions.json";

    auto planFor = [](const Pipeline& p) -> const PlanRecord* {
        const auto& s = p.session();
        const FormKey hat{s.findPlugin("Base.esm")->index, 0x800};
        for (const auto& r : p.patchPlan()->records)
            if (r.conflict->key == hat)
                return &r;
        return nullptr;
    };
    auto changeBy = [](const Pipeline& p, const PlanRecord& r, const char* plugin) -> const TracedChange* {
        for (const auto& pe : r.entries) {
            const auto& t = r.conflict->changes[pe.change];
            if (p.session().pluginName(t.source) == plugin)
                return &t;
        }
        return nullptr;
    };
    FormKey hat;
    std::string dataD, dataE;
    {
        Pipeline p(cfg);
        p.scan();
        p.analyse();
        CHECK(p.patchPlan() != nullptr);
        const auto* r = planFor(p);
        CHECK(r != nullptr);
        if (!r)
            return;
        hat = r->conflict->key;
        CHECK(r->status == PlanStatus::NeedsDecision);
        size_t carried = 0, pending = 0;
        for (const auto& pe : r->entries) {
            const auto& t = r->conflict->changes[pe.change];
            if (t.cls == CompatClass::Green) {
                CHECK(pe.action == PlanAction::CarryForward && pe.decision == PlanDecision::Auto);
                ++carried;
            }
            if (t.cls == CompatClass::Yellow) {
                CHECK(pe.action == PlanAction::KeepWinner && pe.decision == PlanDecision::Pending);
                ++pending;
            }
        }
        CHECK_EQ(carried, size_t(1)); // ModB's keyword
        CHECK_EQ(pending, size_t(2)); // ModD's and ModE's data
        // The list shows it as waiting for the user.
        CHECK(p.database() &&
              p.database()->scalar("SELECT COUNT(*) FROM ConflictReview WHERE state = 'waiting'").value_or(0) == 1);
        const auto* d = changeBy(p, *r, "ModD.esp");
        const auto* e = changeBy(p, *r, "ModE.esp");
        CHECK(d && e);
        if (!(d && e))
            return;
        dataD = d->changeId;
        dataE = e->changeId;

        // Carrying both competing values contradicts itself.
        p.setPlanDecision(hat, dataD, PlanAction::CarryForward);
        p.setPlanDecision(hat, dataE, PlanAction::CarryForward);
        r = planFor(p);
        CHECK(r && r->status == PlanStatus::Blocked && !r->problems.empty());
        // Keep ModE's out: ready, two changes carried.
        p.setPlanDecision(hat, dataE, PlanAction::KeepWinner);
        r = planFor(p);
        CHECK(r && r->status == PlanStatus::Ready);
        CHECK_EQ(p.patchPlan()->carried, size_t(2));

        ReportContext ctx;
        ctx.session = &p.session();
        ctx.conflicts = p.conflicts();
        ctx.plan = p.patchPlan();
        const std::string text = ReportGenerator::text(ReportKind::Conflict, ctx);
        CHECK(text.find("Compatibility patch plan") != std::string::npos);
        CHECK(text.find("Your choice") != std::string::npos);
    }
    CHECK(std::filesystem::exists(root / "decisions.json"));
    {
        // A new run (from the cache) applies the saved choices.
        Pipeline p(cfg);
        p.scan();
        p.analyse();
        const auto* r = planFor(p);
        CHECK(r && r->status == PlanStatus::Ready);
        if (r) {
            CHECK_EQ(changeBy(p, *r, "ModD.esp")->changeId, dataD);
            CHECK_EQ(p.patchPlan()->carried, size_t(2));
        }
    }
    {
        // Accept automatic: the waiting changes keep the winner's values (as compiling does undecided), the record
        // no longer waits, and nothing more is carried.
        std::filesystem::remove(root / "decisions.json");
        Pipeline p(cfg);
        p.scan();
        p.analyse();
        CHECK_EQ(p.patchPlan()->pending, size_t(2));
        const size_t carriedBefore = p.patchPlan()->carried;
        CHECK_EQ(p.acceptAutomatic(hat), size_t(2));
        CHECK_EQ(p.patchPlan()->pending, size_t(0));
        CHECK_EQ(p.patchPlan()->carried, carriedBefore);
        CHECK(p.database()->scalar("SELECT COUNT(*) FROM ConflictReview WHERE state = 'user'").value_or(0) == 1);
        CHECK_EQ(p.acceptAutomatic(), size_t(0)); // nothing left waiting
        CHECK(std::filesystem::exists(root / "decisions.json"));
    }
}

// Writing the plan (phases 8 and 9): the same chain as above with every mod staying in the load order, so the
// record goes to the patch. ModB's keyword (Green) and ModD's data (chosen) are carried into ModC's version;
// ModE's data is kept out. The exported patch is read back: the record holds exactly the planned values, the
// winner's own name, references that resolve, and its masters; the written-content check agrees.
namespace {
void writePlannedHat(bool compiled)
{
    auto root = buildInstall(compiled ? "patchwritec" : "patchwrite");
    auto data = root / "Game" / "Data";
    auto armor = [](std::vector<uint32_t> keywords, uint8_t value, const char* name) {
        return record("ARMO", 0x01000800,
                      {zs("EDID", "Hat"), zs("FULL", name), raw("DATA", {value, 0, 0, 0, 0, 0, 0, 0}),
                       u32("KSIZ", static_cast<uint32_t>(keywords.size())), formIds("KWDA", keywords)});
    };
    writePlugin(data / "Base.esm", {"Fallout4.esm"},
                {armor({0x01000801}, 10, "Hat"), record("KYWD", 0x01000801, {zs("EDID", "Plain")}),
                 record("KYWD", 0x01000802, {zs("EDID", "LaserSlot")})},
                ESM);
    writePlugin(data / "ModB.esp", {"Fallout4.esm", "Base.esm"}, {armor({0x01000801, 0x01000802}, 10, "Hat")});
    writePlugin(data / "ModD.esp", {"Fallout4.esm", "Base.esm"}, {armor({0x01000801}, 20, "Hat")});
    writePlugin(data / "ModE.esp", {"Fallout4.esm", "Base.esm"}, {armor({0x01000801}, 30, "Hat")});
    writePlugin(data / "ModC.esp", {"Fallout4.esm", "Base.esm"}, {armor({0x01000801}, 10, "Better Hat")});
    writeFile(root / "plugins.txt", "*Base.esm\n*ModA.esp\n*ModB.esp\n*ModD.esp\n*ModE.esp\n*ModC.esp\n");
    auto cfg = configFor(root);
    cfg.patchPlanDecisions = root / "decisions.json";
    cfg.analysis.excludedPlugins = {"Base.esm", "ModB.esp", "ModD.esp", "ModE.esp", "ModC.esp"};
    if (compiled)
        cfg.analysis.excludedPlugins = {"Base.esm"}; // the mods compile: the record goes to an output
    cfg.compile.applyPatchPlan = true;

    Pipeline p(cfg);
    p.scan();
    p.analyse();
    const auto& s = p.session();
    const FormKey hat{s.findPlugin("Base.esm")->index, 0x800};
    std::string idD, idE; // collected first: each decision rebuilds the plan
    for (const auto& pr : p.patchPlan()->records)
        if (pr.conflict->key == hat)
            for (const auto& pe : pr.entries) {
                const auto& t = pr.conflict->changes[pe.change];
                if (s.pluginName(t.source) == "ModD.esp")
                    idD = t.changeId;
                if (s.pluginName(t.source) == "ModE.esp")
                    idE = t.changeId;
            }
    CHECK(!idD.empty() && !idE.empty());
    p.setPlanDecision(hat, idD, PlanAction::CarryForward);
    p.setPlanDecision(hat, idE, PlanAction::KeepWinner);
    CHECK(p.compile());
    CHECK_EQ(p.validation()->errors, uint64_t(0));
    bool reported = false;
    for (const auto& is : p.compiledOutput()->issues)
        reported |= is.category == "Compatibility Patch" && is.severity == Severity::Info;
    CHECK(reported);
    auto result = p.exportOutputs();
    CHECK_EQ(p.validation()->errors, uint64_t(0)); // written-content check: the file holds the plan

    OutputSet out(result.pluginFiles);
    const auto* r = out.byEditorId("Hat");
    CHECK(r != nullptr);
    if (!r)
        return;
    if (compiled)
        CHECK(r->plugin.rfind("Dummy_Plugin_", 0) == 0);
    else
        CHECK_EQ(r->plugin, std::string("Multiplexer_Patch.esp"));
    CHECK((out.identity(*r) == std::pair<std::string, uint32_t>{"Base.esm", 0x800}));
    CHECK_EQ(text(r->record.find(Signature("FULL"))), std::string("Better Hat")); // the winner's own change
    const auto* d = r->record.find(Signature("DATA"));
    CHECK(d && d->data.size() == 8 && d->data[0] == 20); // ModD's, not ModE's
    const auto* k = r->record.find(Signature("KWDA"));
    CHECK(k && k->data.size() == 8);
    if (k && k->data.size() == 8) {
        std::set<std::pair<std::string, uint32_t>> kws{out.resolve(*r, loadLE<uint32_t>(k->data.data())),
                                                       out.resolve(*r, loadLE<uint32_t>(k->data.data() + 4))};
        CHECK(kws.count({"Base.esm", 0x801}) == 1);
        CHECK(kws.count({"Base.esm", 0x802}) == 1);
    }
    const auto* ksiz = r->record.find(Signature("KSIZ"));
    CHECK(ksiz && loadLE<uint32_t>(ksiz->data.data()) == 2);
    CHECK(std::find(r->masters.begin(), r->masters.end(), "Base.esm") != r->masters.end());
}
} // namespace

TEST(patch_plan_is_written_and_read_back)
{
    writePlannedHat(false); // only plugins that stay hold it: Multiplexer_Patch.esp
    writePlannedHat(true);  // compiled plugins hold it: an output
}

// Weapon data (WEAP DNAM, 132 bytes, described from xEdit's complete layout): ModD changes the speed, ModC
// (the winner) the base damage. Both reach the patch.
TEST(patch_plan_carries_one_weapon_stat)
{
    auto root = buildInstall("patchweapon");
    auto data = root / "Game" / "Data";
    const auto& def = RecordDefinitions::get().field(Signature("WEAP"), Signature("DNAM"));
    auto at = [&](const char* name) {
        for (const auto& m : def.values)
            if (m.name == name)
                return m.offset;
        CHECK(false);
        return uint16_t(0);
    };
    auto weapon = [&](float speed, uint16_t damage) {
        std::vector<uint8_t> d(def.valueSize, 0);
        std::memcpy(d.data() + at("Speed"), &speed, 4);
        storeLE<uint16_t>(d.data() + at("Damage - Base"), damage);
        return record("WEAP", 0x01000800, {zs("EDID", "Pistol"), raw("DNAM", d)});
    };
    writePlugin(data / "Base.esm", {"Fallout4.esm"}, {weapon(1.0f, 18)}, ESM);
    writePlugin(data / "ModD.esp", {"Fallout4.esm", "Base.esm"}, {weapon(1.25f, 18)});
    writePlugin(data / "ModC.esp", {"Fallout4.esm", "Base.esm"}, {weapon(1.0f, 24)});
    writeFile(root / "plugins.txt", "*Base.esm\n*ModA.esp\n*ModD.esp\n*ModC.esp\n");
    auto cfg = configFor(root);
    cfg.patchPlanDecisions = root / "decisions.json";
    cfg.analysis.excludedPlugins = {"Base.esm", "ModD.esp", "ModC.esp"};
    cfg.compile.applyPatchPlan = true;
    Pipeline p(cfg);
    p.scan();
    p.analyse();
    CHECK(p.compile());
    CHECK_EQ(p.validation()->errors, uint64_t(0));
    auto result = p.exportOutputs();
    CHECK_EQ(p.validation()->errors, uint64_t(0));
    OutputSet out(result.pluginFiles);
    const auto* r = out.byEditorId("Pistol");
    CHECK(r != nullptr);
    if (!r)
        return;
    CHECK_EQ(r->plugin, std::string("Multiplexer_Patch.esp"));
    const auto* d = r->record.find(Signature("DNAM"));
    CHECK(d && d->data.size() == def.valueSize);
    if (!d || d->data.size() != def.valueSize)
        return;
    float speed = 0;
    std::memcpy(&speed, d->data.data() + at("Speed"), 4);
    CHECK_EQ(speed, 1.25f);                                              // ModD's
    CHECK_EQ(loadLE<uint16_t>(d->data.data() + at("Damage - Base")), uint16_t(24)); // ModC's
}

// Phase 10: one member of a struct. Armour data (ARMO DATA: value, weight, health, xEdit's complete layout):
// ModD changes the value, ModC (the winner) the weight. Member by member they are independent, so ModD's value
// is Green and carried by default; the patch holds ModD's value with ModC's weight and the base health, and
// the written-content check agrees.
TEST(patch_plan_carries_one_struct_member)
{
    auto root = buildInstall("patchmember");
    auto data = root / "Game" / "Data";
    auto armor = [](uint32_t value, float weight, uint32_t health) {
        std::vector<uint8_t> d(12);
        storeLE<uint32_t>(d.data(), value);
        std::memcpy(d.data() + 4, &weight, 4);
        storeLE<uint32_t>(d.data() + 8, health);
        return record("ARMO", 0x01000800, {zs("EDID", "Coat"), raw("DATA", d)});
    };
    writePlugin(data / "Base.esm", {"Fallout4.esm"}, {armor(10, 1.0f, 50)}, ESM);
    writePlugin(data / "ModD.esp", {"Fallout4.esm", "Base.esm"}, {armor(20, 1.0f, 50)});
    writePlugin(data / "ModC.esp", {"Fallout4.esm", "Base.esm"}, {armor(10, 2.0f, 50)});
    writeFile(root / "plugins.txt", "*Base.esm\n*ModA.esp\n*ModD.esp\n*ModC.esp\n");
    auto cfg = configFor(root);
    cfg.patchPlanDecisions = root / "decisions.json";
    cfg.analysis.excludedPlugins = {"Base.esm", "ModD.esp", "ModC.esp"};
    cfg.compile.applyPatchPlan = true;
    Pipeline p(cfg);
    p.scan();
    p.analyse();
    const auto& s = p.session();
    const FormKey coat{s.findPlugin("Base.esm")->index, 0x800};
    bool green = false;
    for (const auto& pr : p.patchPlan()->records)
        if (pr.conflict->key == coat)
            for (const auto& pe : pr.entries) {
                const auto& t = pr.conflict->changes[pe.change];
                if (s.pluginName(t.source) == "ModD.esp") {
                    CHECK_EQ(t.item, std::string("Value"));
                    green = t.cls == CompatClass::Green && pe.action == PlanAction::CarryForward;
                }
            }
    CHECK(green);
    CHECK(p.compile());
    CHECK_EQ(p.validation()->errors, uint64_t(0));
    auto result = p.exportOutputs();
    CHECK_EQ(p.validation()->errors, uint64_t(0)); // written-content check
    OutputSet out(result.pluginFiles);
    const auto* r = out.byEditorId("Coat");
    CHECK(r != nullptr);
    if (!r)
        return;
    CHECK_EQ(r->plugin, std::string("Multiplexer_Patch.esp"));
    const auto* d = r->record.find(Signature("DATA"));
    CHECK(d && d->data.size() == 12);
    if (!d || d->data.size() != 12)
        return;
    float weight = 0;
    std::memcpy(&weight, d->data.data() + 4, 4);
    CHECK_EQ(loadLE<uint32_t>(d->data.data()), 20u);     // ModD's value
    CHECK_EQ(weight, 2.0f);                             // ModC's weight
    CHECK_EQ(loadLE<uint32_t>(d->data.data() + 8), 50u); // the base health
}

// LOD billboards (textures\terrain\lodgen\<plugin>\) named by a record the plugin defines move with the
// record: copied under the output's folder and the new FormID, and the plugin compiles. A billboard that
// names no record of the plugin keeps it out (the game would look for it by the plugin's name).
TEST(lod_billboards_move_with_their_records)
{
    auto root = buildInstall("billboards");
    auto data = root / "Game" / "Data";
    writePlugin(data / "ModT.esp", {"Fallout4.esm"}, {record("STAT", 0x01000800, {zs("EDID", "ModT_Tree")})});
    writePlugin(data / "ModU.esp", {"Fallout4.esm"}, {record("STAT", 0x01000800, {zs("EDID", "ModU_Tree")})});
    writeFile(data / "textures" / "terrain" / "lodgen" / "ModT.esp" / "modt_tree_00000800.dds", "tree");
    writeFile(data / "textures" / "terrain" / "lodgen" / "ModT.esp" / "modt_tree_00000800_n.dds", "normal");
    writeFile(data / "textures" / "terrain" / "lodgen" / "ModU.esp" / "other_00000900.dds", "x");
    writeFile(root / "plugins.txt", "*ModA.esp\n*ModB.esp\n*ModC.esp\n*ModT.esp\n*ModU.esp\n");
    auto cfg = configFor(root);
    Pipeline p(cfg);
    p.scan();
    p.analyse();
    CHECK_EQ(p.session().findPlugin("ModT.esp")->eligibility, Eligibility::Eligible);
    CHECK(p.session().findPlugin("ModU.esp")->eligibility != Eligibility::Eligible);
    CHECK(p.compile());
    auto result = p.exportOutputs();
    CHECK_EQ(p.validation()->errors, uint64_t(0));
    const FormMapping* tree = nullptr;
    for (const auto& m : p.compiledOutput()->mappings)
        if (m.editorId == "ModT_Tree")
            tree = &m;
    CHECK(tree != nullptr);
    if (tree) {
        char id[16];
        std::snprintf(id, sizeof(id), "%08x", tree->objectId & 0xFFFFFF);
        const auto dir = result.directory / "textures" / "terrain" / "lodgen" / toLower(tree->outputPlugin);
        CHECK(std::filesystem::exists(dir / ("modt_tree_" + std::string(id) + ".dds")));
        CHECK(std::filesystem::exists(dir / ("modt_tree_" + std::string(id) + "_n.dds")));
        CHECK_EQ(result.lodBillboardFiles, size_t(2));
        CHECK(std::filesystem::exists(result.directory / "Multiplexer_LODBillboards.tsv"));
    }
}

// Plugin slots: now (the active load order) and after the build (compiled plugins gone, outputs in).
TEST(slot_usage_now_and_after_the_build)
{
    auto root = buildInstall("slots");
    auto cfg = configFor(root);
    Pipeline p(cfg);
    p.scan();
    p.analyse();
    CHECK(p.compile());
    const auto& s = p.session();
    const auto& c = *p.compiledOutput();
    const auto now = slotsNow(s);
    CHECK_EQ(now.full + now.light, s.loadOrder.size());
    size_t compiledFull = 0, compiledLight = 0, outFull = 0, outLight = 0;
    for (auto pi : c.compiledPlugins)
        ++(s.plugins[pi].isLight() ? compiledLight : compiledFull);
    for (const auto& op : c.outputs)
        if (!op.records.empty())
            ++(op.light ? outLight : outFull);
    CHECK(compiledFull + compiledLight > 0);
    const auto after = slotsAfter(s, c);
    CHECK_EQ(after.full, now.full - compiledFull + outFull);
    CHECK_EQ(after.light, now.light - compiledLight + outLight + c.archiveLoaders.size());
}

// A save made before compiling: the build compiles plugins it holds, so it would lose them.
TEST(save_check_against_the_next_build)
{
    auto root = buildInstall("savecheck");
    auto cfg = configFor(root);
    Pipeline p(cfg);
    p.scan();
    diagnostics::SaveGameInfo save;
    for (auto pi : p.session().loadOrder)
        (p.session().plugins[pi].isLight() ? save.lightPlugins : save.plugins).push_back(p.session().plugins[pi].name);
    auto in = p.saveCheckInput();
    CHECK(!in.nextBuild);
    CHECK(diagnostics::checkSave(save, in).safe);
    p.analyse();
    CHECK(p.compile());
    in = p.saveCheckInput();
    CHECK(in.nextBuild);
    const auto c = diagnostics::checkSave(save, in);
    CHECK(!c.safe);
    CHECK_EQ(c.compiledAway.size(), p.compiledOutput()->compiledPlugins.size());
    CHECK(c.missing.empty());
}

namespace {
// A minimal Fallout 4 NIF whose string table holds `strings` (one NiNode block).
std::vector<uint8_t> nifNaming(const std::vector<std::string>& strings)
{
    std::vector<uint8_t> out;
    auto u8 = [&](uint8_t v) { out.push_back(v); };
    auto u16 = [&](uint16_t v) { for (int i = 0; i < 2; ++i) out.push_back(static_cast<uint8_t>(v >> (8 * i))); };
    auto u32 = [&](uint32_t v) { for (int i = 0; i < 4; ++i) out.push_back(static_cast<uint8_t>(v >> (8 * i))); };
    auto bstr = [&](const std::string& s) { u8(static_cast<uint8_t>(s.size() + 1)); out.insert(out.end(), s.begin(), s.end()); u8(0); };
    const std::string line = "Gamebryo File Format, Version 20.2.0.7\n";
    out.insert(out.end(), line.begin(), line.end());
    u32(0x14020007);
    u8(1);
    u32(12);
    u32(1);
    u32(130);
    bstr("author");
    bstr("process");
    bstr("export");
    bstr("C:\\max\\file.max");
    u16(1);
    u32(6);
    for (char ch : std::string("NiNode"))
        out.push_back(static_cast<uint8_t>(ch));
    u16(0);
    u32(8);
    u32(static_cast<uint32_t>(strings.size()));
    u32(64);
    for (const auto& s : strings) {
        u32(static_cast<uint32_t>(s.size()));
        out.insert(out.end(), s.begin(), s.end());
    }
    u32(0);
    out.insert(out.end(), 8, 0);
    return out;
}
} // namespace

// Stage PC1 (read only): new cells kept out for their precombine data say whether their files could move.
// ModN's interior cell has its mesh, which names the cell: movable. ModQ's mesh is not installed: stays.
// (A plugin with "clean" precombine geometry, - Geometry.csg, is kept out before compiling, by its filename
// reference.) Both plugins stay in the load order either way.
TEST(new_cells_with_precombines_are_assessed)
{
    auto root = buildInstall("pc1");
    auto data = root / "Game" / "Data";
    std::vector<uint8_t> xcri(8 + 4, 0);
    storeLE<uint32_t>(xcri.data(), 1);
    storeLE<uint32_t>(xcri.data() + 8, 0x1234ABCD);
    for (const char* name : {"ModN", "ModQ"})
        writePlugin(data / (std::string(name) + ".esp"), {"Fallout4.esm"},
                    {record("CELL", 0x01000801, {zs("EDID", std::string(name) + "Cell"), raw("XCRI", xcri)})});
    const auto dir = data / "Meshes" / "Precombined" / "ModN.esp";
    std::filesystem::create_directories(dir);
    writeBytes(dir / "00000801_1234ABCD_OC.nif", nifNaming({"00000801_1234ABCD_OC", "Materials\\Rock.bgsm"}));
    writeFile(root / "plugins.txt", "*ModA.esp\n*ModB.esp\n*ModC.esp\n*ModN.esp\n*ModQ.esp\n");
    Pipeline p(configFor(root));
    p.scan();
    p.analyse();
    CHECK(p.compile());
    CHECK(p.session().autoRetained.count("modn.esp") == 1); // nothing moves yet
    CHECK(p.session().autoRetained.count("modq.esp") == 1);
    const auto& checks = p.session().newCellChecks;
    CHECK_EQ(checks.size(), size_t(2));
    bool n = false, q = false;
    for (const auto& [cell, a] : checks) {
        const std::string plugin = p.session().pluginName(cell.origin);
        if (plugin == "ModN.esp") {
            n = a.movable && a.text.find("interior") != std::string::npos &&
                a.text.find("1 of 1 meshes found (0 with a physics mesh), 1 of 1 read name the cell's FormID") !=
                    std::string::npos;
            if (!n)
                std::printf("ModN: %s\n", a.text.c_str());
        }
        if (plugin == "ModQ.esp")
            q = !a.movable && a.text.find("1 mesh(es) XCRI names are not installed") != std::string::npos;
    }
    CHECK(n);
    CHECK(q);
    bool summary = false;
    for (const auto& i : p.validation()->issues)
        summary |= i.category == "Precombined Cell Check" &&
                   i.message.find("1 of 2 new cells") != std::string::npos &&
                   i.message.find("1 of 2 plugins would then no longer be kept out") != std::string::npos;
    CHECK(summary);
}

// "Ready to test?": not before Export, ready after; a missing crash logger is a note, not a failure.
TEST(readiness_before_apply)
{
    auto root = buildInstall("ready");
    auto cfg = configFor(root);
    {
        Pipeline p(cfg);
        p.scan();
        p.analyse();
        CHECK(p.compile());
        auto r = p.readiness({});
        CHECK(!r.ready());
        CHECK(r.format().find("FAIL  Export") != std::string::npos);
        CHECK(r.format().find("OK    Validation: 0 errors") != std::string::npos);
        p.exportOutputs();
        r = p.readiness({});
        CHECK(r.ready());
        CHECK(r.format().find("OK    Plugin slots") != std::string::npos);
        CHECK(r.format().find("NOTE  Crash logger") != std::string::npos);
        CHECK(r.format().find("OK    Your newest save: No save found") != std::string::npos);
    }
    writeFile(root / "Game" / "Data" / "F4SE" / "Plugins" / "Buffout4.dll", "dll");
    Pipeline p(cfg);
    p.scan();
    p.analyse();
    CHECK(p.compile());
    CHECK(p.readiness({}).format().find("OK    Crash logger") != std::string::npos);
}

// Switching over to a build (its outputs installed and enabled, its compiled plugins disabled) is not a change
// that needs a rebuild; a real change after it still is.
TEST(switching_over_is_not_a_change)
{
    auto root = buildInstall("switchover");
    auto data = root / "Game" / "Data";
    auto cfg = configFor(root);
    cfg.exportOptions.outputDirectory = data; // installed: the outputs are in the game's Data folder
    {
        Pipeline p(cfg);
        p.scan();
        p.analyse();
        CHECK(p.compile());
        auto result = p.exportOutputs();
        std::filesystem::copy_file(result.pluginsTxt, root / "plugins.txt",
                                   std::filesystem::copy_options::overwrite_existing); // as Apply to Game does
    }
    Pipeline p(cfg);
    auto r = p.checkForChanges();
    for (const auto& i : r.items)
        if (i.affectsBuild)
            std::printf("affects: %s %s %s\n", i.category.c_str(), i.kind.c_str(), i.name.c_str());
    CHECK(r.status != BuildStatus::RequiresRebuild);
    writePlugin(data / "NewWeapons.esp", {"Fallout4.esm"}, {record("WEAP", 0x01000800, {zs("EDID", "NewGun")})});
    std::ofstream(root / "plugins.txt", std::ios::app) << "*NewWeapons.esp\n";
    Pipeline p2(cfg);
    CHECK(p2.checkForChanges().status == BuildStatus::RequiresRebuild);
}

// The same with a mod manager (Vortex): the output package arrives as a mod, the outputs are enabled, the compiled
// plugins disabled, and the mod manager re-sorts plugins that play no part in the build. None needs a rebuild.
TEST(switch_over_through_a_mod_manager_is_not_a_change)
{
    InstallSnapshot ref;
    ref.isBuild = true;
    ref.created = 1;
    ref.compiledPlugins = {"A.esp"};
    ref.participants = {"A.esp", "K.esp"};
    auto plugin = [](const char* n, bool active) {
        FileFingerprint f;
        f.name = n;
        f.active = active;
        f.hash = 7;
        f.size = 10;
        return f;
    };
    ref.plugins = {plugin("A.esp", true), plugin("K.esp", true), plugin("Other1.esp", true), plugin("Other2.esp", true)};
    ref.loadOrder = {"A.esp", "K.esp", "Other1.esp", "Other2.esp"};
    FileFingerprint out = plugin("Dummy_Plugin_01.esp", true);
    ref.outputs = {out};
    ModFingerprint mod;
    mod.name = "Weapons";
    mod.enabled = true;
    mod.hash = 1;
    ref.mods = {mod};
    InstallSnapshot now = ref;
    now.isBuild = false;
    now.created = 2;
    now.plugins = {plugin("A.esp", false), plugin("K.esp", true), plugin("Other1.esp", true), plugin("Other2.esp", true),
                   plugin("Dummy_Plugin_01.esp", true)};
    now.loadOrder = {"K.esp", "Other2.esp", "Other1.esp", "Dummy_Plugin_01.esp"}; // re-sorted by the mod manager
    ModFingerprint pkg;
    pkg.name = "Multiplexer Output 221126 204221";
    pkg.enabled = true;
    pkg.hash = 2;
    now.mods = {mod, pkg};
    auto r = ChangeDetector::compare(&ref, now);
    for (const auto& i : r.items)
        std::printf("  %s %s %s %d\n", i.category.c_str(), i.kind.c_str(), i.name.c_str(), int(i.affectsBuild));
    CHECK(r.status != BuildStatus::RequiresRebuild);
    CHECK_EQ(r.switchedOver, size_t(3)); // the package, the output enabled, the compiled plugin disabled
    // A plugin of the build that moves still needs a rebuild.
    now.plugins.push_back(plugin("K2.esp", true));
    ref.participants.push_back("Other1.esp");
    CHECK(ChangeDetector::compare(&ref, now).status == BuildStatus::RequiresRebuild);
}

// Load tiers: records that need no plain ESP go into an ESM-flagged output (the game creates its temporary
// references only when their cell loads); a reference that needs a plain ESP stays in a plain ESP output.
// The vanilla cell holding both is written in both outputs (the copy in the plain ESP, loading last, wins),
// and an interior temporary reference another record names is made persistent in the ESM-flagged output.
// Previs and precombine check, step 1: deleted references and navmeshes of another plugin (crash risk when a
// precombine or previs list still names them, or for a navmesh), and precombined meshes and previs files
// that are not installed. Records that are not deleted, a plugin's own deleted record, and files that are
// there give nothing.
TEST(world_check_finds_deleted_records_and_missing_precombine_files)
{
    auto root = tempDir("worldcheck");
    auto data = root / "Game" / "Data";
    std::filesystem::create_directories(data);
    std::filesystem::create_directories(root / "ini");
    // XCRI: mesh count, reference count, mesh IDs, then (reference, mesh) pairs.
    auto xcri = [](std::vector<uint32_t> meshes, std::vector<std::pair<uint32_t, uint32_t>> refs) {
        std::vector<uint8_t> b;
        auto put = [&](uint32_t v) { for (int i = 0; i < 4; ++i) b.push_back(uint8_t(v >> (8 * i))); };
        put(uint32_t(meshes.size()));
        put(uint32_t(refs.size()));
        for (auto m : meshes)
            put(m);
        for (auto [r, m] : refs) {
            put(r);
            put(m);
        }
        return raw("XCRI", b);
    };
    const auto cellSubs = [&] {
        return std::vector<Subrecord>{zs("EDID", "TestCell"),
                                      xcri({0xAAAA0001, 0xAAAA0002}, {{0x0000E001, 0xAAAA0001}, {0x0000E002, 0xAAAA0002}}),
                                      formIds("XPRI", {0x0000E003})};
    };
    writePlugin(data / "Fallout4.esm", {},
                {record("STAT", 0x00000900, {zs("EDID", "Rock")}),
                 record("CELL", 0x0000E000, cellSubs()),
                 record("REFR", 0x0000E001, {zs("EDID", "InPrecombine"), u32("NAME", 0x900)}),
                 record("REFR", 0x0000E002, {zs("EDID", "AlsoInPrecombine"), u32("NAME", 0x900)}),
                 record("REFR", 0x0000E003, {zs("EDID", "InPrevis"), u32("NAME", 0x900)}),
                 record("REFR", 0x0000E004, {zs("EDID", "Plain"), u32("NAME", 0x900)}),
                 record("NAVM", 0x0000E005, {}),
                 // A door whose navmesh link (XNDP: navmesh, triangle) still names the navmesh ModDel deletes.
                 record("REFR", 0x0000E006, {zs("EDID", "Door"), u32("NAME", 0x900), formIds("XNDP", {0x0000E005, 0})}),
                 record("CELL", 0x0000E100, {zs("EDID", "PrevisCell"), formIds("XPRI", {0x0000E101})}),
                 record("REFR", 0x0000E101, {zs("EDID", "Lamp"), u32("NAME", 0x900)})},
                ESM);
    const uint32_t D = RecordFlags::Deleted;
    writePlugin(data / "ModDel.esp", {"Fallout4.esm"},
                {record("CELL", 0x0000E000, cellSubs()),
                 record("REFR", 0x0000E001, {zs("EDID", "InPrecombine")}, D),
                 record("REFR", 0x0000E004, {zs("EDID", "Plain")}, D),
                 record("REFR", 0x0000E002, {zs("EDID", "AlsoInPrecombine")}, D), // grouped with InPrecombine
                 record("NAVM", 0x0000E005, {}, D),
                 record("REFR", 0x01000800, {zs("EDID", "OwnNewDeleted")}, D),
                 // ModDel's own version of PrevisCell, with previs data but no previs file installed. (The base game's
                 // own cells as shipped are not reported.)
                 record("CELL", 0x0000E100, {zs("EDID", "PrevisCell"), formIds("XPRI", {0x0000E101})})});
    // An official DLC deleting a reference of the game (in the precombine list, too): by design, not reported.
    writePlugin(data / "DLCRobot.esm", {"Fallout4.esm"},
                {record("CELL", 0x0000E000, cellSubs()), record("REFR", 0x0000E002, {zs("EDID", "AlsoInPrecombine")}, D)},
                ESM);
    // One of the two precombined meshes, and the first cell's previs file; the second cell's is missing.
    writeFile(data / "Meshes" / "Precombined" / "0000E000_AAAA0001_OC.nif", "nif");
    writeFile(data / "Vis" / "Fallout4.esm" / "0000E000.uvd", "uvd");
    writeFile(root / "plugins.txt", "*ModDel.esp\n");
    Pipeline p(configFor(root));
    p.scan();
    const auto r = checkWorld(p.session());
    const auto* dlc = p.session().findPlugin("DLCRobot.esm");
    CHECK(dlc && dlc->active && dlc->baseGame); // loaded, as the game loads it
    CHECK(r.assetsChecked);
    CHECK_EQ(r.cellsChecked, size_t(2));
    CHECK_EQ(r.precombinedCells, size_t(1));
    CHECK_EQ(r.meshesChecked, size_t(2));
    auto find = [&](WorldFinding::Kind k) -> const WorldFinding* {
        for (const auto& f : r.findings)
            if (f.kind == k)
                return &f;
        return nullptr;
    };
    CHECK_EQ(r.findings.size(), size_t(5));
    const auto* mesh = find(WorldFinding::Kind::MissingPrecombinedMesh);
    CHECK(mesh && mesh->risk == WorldFinding::Risk::Crash && mesh->problem.find("1 of the 2") != std::string::npos &&
          mesh->problem.find("0000e000_aaaa0002_oc.nif") != std::string::npos);
    const auto* vis = find(WorldFinding::Kind::MissingPrevisFile);
    CHECK(vis && vis->risk == WorldFinding::Risk::Visual && vis->cellLabel.find("PrevisCell") != std::string::npos &&
          vis->plugin == "ModDel.esp");
    const auto* inPre = find(WorldFinding::Kind::DeletedReferenceInPrecombine);
    CHECK(inPre && inPre->risk == WorldFinding::Risk::Crash && inPre->recordLabel.find("InPrecombine") != std::string::npos &&
          inPre->plugin == "ModDel.esp" && inPre->cellLabel.find("TestCell") != std::string::npos);
    // One finding for both references ModDel deletes in that cell's precombine.
    CHECK(inPre && inPre->recordLabel.rfind("2 references", 0) == 0 &&
          inPre->problem.find("deletes 2 references") != std::string::npos);
    const auto* nav = find(WorldFinding::Kind::DeletedNavmesh);
    CHECK(nav && nav->risk == WorldFinding::Risk::Crash);
    CHECK(nav && nav->problem.find("Still named by 1: reference Door") != std::string::npos &&
          nav->problem.find("XNDP") != std::string::npos);
    const auto* plain = find(WorldFinding::Kind::DeletedReference);
    CHECK(plain && plain->risk == WorldFinding::Risk::Note && plain->recordLabel.find("Plain") != std::string::npos);
    CHECK_EQ(r.crashRisks(), size_t(3));
    CHECK(r.findings.front().risk == WorldFinding::Risk::Crash); // crash risks first
    const auto text = formatWorldCheck(r);
    CHECK(text.find("3 crash risk(s), 5 finding(s)") != std::string::npos);
    const auto tsv = worldCheckTsv(r);
    CHECK_EQ(size_t(std::count(tsv.begin(), tsv.end(), '\n')), size_t(6)); // header and five rows

    // By mod: ModDel.esp first (three crash risks), with what to do.
    CHECK(!r.byPlugin.empty());
    if (!r.byPlugin.empty()) {
        CHECK_EQ(r.byPlugin.front().plugin, std::string("ModDel.esp"));
        CHECK_EQ(r.byPlugin.front().crash, size_t(3));
        CHECK_EQ(r.byPlugin.front().note, size_t(1));
        CHECK(r.byPlugin.front().action.find("Undelete and Disable References") != std::string::npos);
        CHECK(r.byPlugin.front().action.find("restore the navmesh") != std::string::npos);
    }
    CHECK(text.find("By plugin") != std::string::npos);
    CHECK(worldCheckSummaryTsv(r).find("ModDel.esp\t3\t") != std::string::npos);

    // A crash log naming TestCell (as Buffout 4 lists a TESObjectCELL on the stack): its findings.
    diagnostics::CrashReport crash;
    diagnostics::CrashFormRef cellRef;
    cellRef.plugin = "Fallout4.esm";
    cellRef.objectId = 0xE000;
    cellRef.where = "[RSP+4C0 ] 0x246642AF500      (TESObjectCELL*)";
    crash.refs.push_back(cellRef);
    const auto forCrash = worldCheckForCrash(r, p.session(), crash);
    CHECK(forCrash.find("TestCell") != std::string::npos);
    CHECK(forCrash.find("3 crash risk(s)") != std::string::npos);
    CHECK(worldCheckForCrash(r, p.session(), diagnostics::CrashReport{}).empty()); // no cell named

    // Ready to Test? shows the last check of the session.
    bool cellsItem = false;
    for (const auto& it : p.readiness({}).items)
        if (it.title == "Cells")
            cellsItem = it.detail.find("Not checked yet") != std::string::npos;
    CHECK(cellsItem);
    p.checkWorld();
    for (const auto& it : p.readiness({}).items)
        if (it.title == "Cells")
            cellsItem = it.state == Pipeline::ReadinessItem::State::Warn && it.detail.find("crash risk(s) in cells") != std::string::npos &&
                        it.detail.find("ModDel.esp") != std::string::npos;
    CHECK(cellsItem);
}

// Previs and precombine check, step 2. A previs file made for one plugin's master list, read by the game with
// the winning plugin's (another master at the same index): named, with the plugin it was made for. A plugin
// loading after the precombine maker moves a reference baked into the meshes (a renamed one is not a change
// the meshes show). A full cell record without the precombines and previs an earlier plugin gave the cell.
TEST(world_check_finds_wrong_previs_numbering_stale_and_dropped_precombines)
{
    auto root = tempDir("worldcheck2");
    auto data = root / "Game" / "Data";
    std::filesystem::create_directories(data);
    std::filesystem::create_directories(root / "ini");
    auto le = [](std::vector<uint8_t>& b, uint32_t v) { for (int i = 0; i < 4; ++i) b.push_back(uint8_t(v >> (8 * i))); };
    auto xcri = [&](uint32_t mesh, std::vector<uint32_t> refs) {
        std::vector<uint8_t> b;
        le(b, 1);
        le(b, uint32_t(refs.size()));
        le(b, mesh);
        for (auto r : refs) {
            le(b, r);
            le(b, mesh);
        }
        return raw("XCRI", b);
    };
    auto pos = [&](float x) {
        std::vector<uint8_t> b(24, 0);
        std::memcpy(b.data(), &x, 4);
        return raw("DATA", b);
    };
    writePlugin(data / "Fallout4.esm", {},
                {record("STAT", 0x00000900, {zs("EDID", "Rock")}),
                 record("CELL", 0x0000F000, {zs("EDID", "WrongCell"), formIds("XPRI", {0x0000F001})}),
                 record("REFR", 0x0000F001, {u32("NAME", 0x900), pos(1)}),
                 record("CELL", 0x0000F100, {zs("EDID", "StaleCell"), xcri(0xBB01, {0x0000F101, 0x0000F102})}),
                 record("REFR", 0x0000F101, {zs("EDID", "Baked1"), u32("NAME", 0x900), pos(1)}),
                 record("REFR", 0x0000F102, {zs("EDID", "Baked2"), u32("NAME", 0x900), pos(2)}),
                 record("CELL", 0x0000F200,
                        {zs("EDID", "DroppedCell"), xcri(0xDD01, {0x0000F201}), formIds("XPRI", {0x0000F201})}),
                 record("REFR", 0x0000F201, {u32("NAME", 0x900), pos(3)})},
                ESM);
    writePlugin(data / "MasterA.esm", {"Fallout4.esm"},
                {record("CELL", 0x01000801, {zs("EDID", "MasterACell")}), record("REFR", 0x01000800, {u32("NAME", 0x900)})},
                ESM);
    writePlugin(data / "MasterB.esm", {"Fallout4.esm"}, {record("STAT", 0x01000900, {zs("EDID", "Other")})}, ESM);
    // The previs maker (masters Fallout4, MasterA) and the winner (Fallout4, MasterB): index 01 differs.
    writePlugin(data / "Prp.esp", {"Fallout4.esm", "MasterA.esm"},
                {record("CELL", 0x0000F000, {zs("EDID", "WrongCell"), formIds("XPRI", {0x0000F001})})});
    writePlugin(data / "Zps.esp", {"Fallout4.esm", "MasterB.esm"},
                {record("CELL", 0x0000F000, {zs("EDID", "WrongCell"), formIds("XPRI", {0x0000F001})})});
    // The previs file, made for Prp.esp: the game's reference, and MasterA's (01000800 in Prp's numbering).
    {
        std::vector<uint8_t> uvd(0x150, 0);
        le(uvd, 0x0000F001);
        le(uvd, 0x01000800);
        le(uvd, 0xFD000003); // a combined object: not a FormID
        storeLE<uint32_t>(uvd.data(), 0xD6000012);
        storeLE<uint32_t>(uvd.data() + 0x08, uint32_t(uvd.size()));
        storeLE<uint32_t>(uvd.data() + 0x40, 3);
        storeLE<uint32_t>(uvd.data() + 0x50, 0x150);
        writeBytes(data / "Vis" / "Fallout4.esm" / "0000F000.uvd", uvd);
    }
    // Precombines remade by PrecombineMod; Mover moves one baked reference and only renames another.
    writePlugin(data / "PrecombineMod.esp", {"Fallout4.esm"},
                {record("CELL", 0x0000F100, {zs("EDID", "StaleCell"), xcri(0xCC01, {0x0000F101, 0x0000F102})})});
    writeFile(data / "Meshes" / "Precombined" / "0000F100_0000CC01_OC.nif", "nif");
    writePlugin(data / "Mover.esp", {"Fallout4.esm"},
                {record("CELL", 0x0000F100, {zs("EDID", "StaleCell"), xcri(0xCC01, {0x0000F101, 0x0000F102})}),
                 record("REFR", 0x0000F101, {zs("EDID", "Baked1"), u32("NAME", 0x900), pos(50)}),
                 record("REFR", 0x0000F102, {zs("EDID", "Baked2Renamed"), u32("NAME", 0x900), pos(2)})});
    // A full cell record with no precombines or previs.
    writePlugin(data / "Dropper.esp", {"Fallout4.esm"}, {record("CELL", 0x0000F200, {zs("EDID", "DroppedCell")})});
    writeFile(root / "plugins.txt",
              "*MasterA.esm\n*MasterB.esm\n*Prp.esp\n*Zps.esp\n*PrecombineMod.esp\n*Mover.esp\n*Dropper.esp\n");
    Pipeline p(configFor(root));
    p.scan();
    const auto r = checkWorld(p.session());
    auto all = [&](WorldFinding::Kind k) {
        std::vector<const WorldFinding*> v;
        for (const auto& f : r.findings)
            if (f.kind == k)
                v.push_back(&f);
        return v;
    };
    const auto wrong = all(WorldFinding::Kind::PrevisWrongMasters);
    CHECK_EQ(wrong.size(), size_t(1));
    if (!wrong.empty()) {
        CHECK_EQ(wrong[0]->plugin, std::string("Zps.esp"));
        CHECK(wrong[0]->problem.find("was made for Prp.esp") != std::string::npos);
        CHECK(wrong[0]->problem.find("1 of its 2 FormIDs") != std::string::npos);
        CHECK(wrong[0]->fix.find("Load Prp.esp after Zps.esp") != std::string::npos);
    }
    const auto stale = all(WorldFinding::Kind::StalePrecombine);
    CHECK_EQ(stale.size(), size_t(1));
    if (!stale.empty()) {
        CHECK_EQ(stale[0]->plugin, std::string("Mover.esp"));
        CHECK(stale[0]->problem.find("after PrecombineMod.esp") != std::string::npos);
        CHECK(stale[0]->problem.find("changes 1 reference(s)") != std::string::npos); // the renamed one is not counted
        CHECK(stale[0]->problem.find("moved") != std::string::npos);
    }
    CHECK_EQ(all(WorldFinding::Kind::PrecombinesDropped).size(), size_t(1));
    CHECK_EQ(all(WorldFinding::Kind::PrevisDropped).size(), size_t(1));
    if (!all(WorldFinding::Kind::PrevisDropped).empty())
        CHECK_EQ(all(WorldFinding::Kind::PrevisDropped)[0]->plugin, std::string("Dropper.esp"));
    CHECK_EQ(r.findings.size(), size_t(4));
    // By mod: the plugin to load after it where the load order allows; never the base game, which loads first.
    for (const auto& m : r.byPlugin) {
        if (m.plugin == "Zps.esp")
            CHECK(m.action.find("load Prp.esp after it") != std::string::npos);
        if (m.plugin == "Mover.esp")
            CHECK(m.action.find("load PrecombineMod.esp after it") != std::string::npos);
        if (m.plugin == "Dropper.esp") {
            CHECK(m.action.find("load Fallout4.esm after") == std::string::npos);
            CHECK(m.action.find("which load before it by design") != std::string::npos);
            CHECK(m.fixedMakers == std::vector<std::string>{"Fallout4.esm"});
        }
    }
    for (const auto* f : all(WorldFinding::Kind::PrevisDropped)) {
        CHECK(!f->makerCanLoadAfter);
        CHECK(f->fix.find("is the base game, which always loads first") != std::string::npos);
        CHECK(f->fix.find("Load Fallout4.esm after") == std::string::npos);
    }
    for (const auto* f : all(WorldFinding::Kind::PrevisWrongMasters))
        CHECK(f->makerCanLoadAfter && f->fix.rfind("Load Prp.esp after Zps.esp", 0) == 0);
}

// A previs pack (PRP: ppf.esm) fixes a vanilla reference baked into precombines and ships the rebuilt meshes under
// the same names: the meshes come from its mod, so they are its own (not stale). Another mod moving a baked
// reference after it is reported, with the pack as the precombine maker.
TEST(world_check_takes_a_previs_packs_rebuilt_meshes_as_its_own)
{
    auto root = tempDir("worldcheck_prp");
    auto game = root / "Game";
    auto le = [](std::vector<uint8_t>& b, uint32_t v) { for (int i = 0; i < 4; ++i) b.push_back(uint8_t(v >> (8 * i))); };
    auto xcri = [&](uint32_t mesh, std::vector<uint32_t> refs) {
        std::vector<uint8_t> b;
        le(b, 1);
        le(b, uint32_t(refs.size()));
        le(b, mesh);
        for (auto r : refs) {
            le(b, r);
            le(b, mesh);
        }
        return raw("XCRI", b);
    };
    auto pos = [&](float x) {
        std::vector<uint8_t> b(24, 0);
        std::memcpy(b.data(), &x, 4);
        return raw("DATA", b);
    };
    const auto cell = [&] { return record("CELL", 0x0000E52A, {zs("EDID", "Playground"), xcri(0xAB01, {0xF001, 0xF002})}); };
    writePlugin(game / "Data" / "Fallout4.esm", {},
                {record("STAT", 0x00000900, {zs("EDID", "Rock")}), cell(),
                 record("REFR", 0x0000F001, {zs("EDID", "FixedByPack"), u32("NAME", 0x900), pos(1)}),
                 record("REFR", 0x0000F002, {zs("EDID", "MovedLater"), u32("NAME", 0x900), pos(2)})},
                ESM);
    auto inst = root / "MO2";
    writeFile(inst / "ModOrganizer.ini", "[General]\ngamePath=@ByteArray(" + pathToUtf8(game) +
                                             ")\nselected_profile=@ByteArray(Default)\n[Settings]\n");
    writeFile(inst / "profiles" / "Default" / "modlist.txt", "+Mover\n+PRP\n");
    writeFile(inst / "profiles" / "Default" / "plugins.txt", "*Ppf.esm\n*Mover.esp\n");
    writePlugin(inst / "mods" / "PRP" / "Ppf.esm", {"Fallout4.esm"},
                {cell(), record("REFR", 0x0000F001, {zs("EDID", "FixedByPack"), u32("NAME", 0x900), pos(5)})}, ESM);
    writeFile(inst / "mods" / "PRP" / "Meshes" / "Precombined" / "0000E52A_0000AB01_OC.nif", "rebuilt");
    writePlugin(inst / "mods" / "Mover" / "Mover.esp", {"Fallout4.esm"},
                {cell(), record("REFR", 0x0000F002, {zs("EDID", "MovedLater"), u32("NAME", 0x900), pos(9)})});
    PipelineConfig cfg;
    cfg.install.kind = InstallKind::ModOrganizer2;
    cfg.install.mo2Path = inst;
    cfg.install.iniDirectory = root / "ini";
    cfg.databasePath = root / "db.sqlite";
    Pipeline p(cfg);
    p.scan();
    const auto r = checkWorld(p.session());
    std::vector<const WorldFinding*> stale;
    for (const auto& f : r.findings)
        if (f.kind == WorldFinding::Kind::StalePrecombine)
            stale.push_back(&f);
    CHECK_EQ(stale.size(), size_t(1));
    if (!stale.empty()) {
        CHECK_EQ(stale[0]->plugin, std::string("Mover.esp"));
        CHECK_EQ(stale[0]->maker, std::string("Ppf.esm"));
        CHECK(stale[0]->problem.find("MovedLater") != std::string::npos);
        CHECK(stale[0]->problem.find("FixedByPack") == std::string::npos);
        CHECK(!stale[0]->makerCanLoadAfter); // an ESM loads before a plain plugin: a patch, not a reorder
    }
}

// Exterior previs clusters: a cell keeps its visibility in its 3x3 block's file (RVIS to the block's cell). A
// later plugin removing that link, and a block file that is not installed (once, naming the cells needing it).
TEST(world_check_follows_exterior_previs_clusters)
{
    auto root = tempDir("worldcheck3");
    auto data = root / "Game" / "Data";
    std::filesystem::create_directories(data);
    std::filesystem::create_directories(root / "ini");
    writePlugin(data / "Fallout4.esm", {},
                {record("STAT", 0x00000900, {zs("EDID", "Rock")}),
                 record("WRLD", 0x0000003C, {zs("EDID", "Commonwealth")}),
                 record("CELL", 0x0000A000, {zs("EDID", "BlockA"), raw("XCLC", gridBytes(0, 0)), formIds("XPRI", {0x0000A0F0})}),
                 record("REFR", 0x0000A0F0, {u32("NAME", 0x900)}),
                 record("CELL", 0x0000A001, {zs("EDID", "InBlockA"), raw("XCLC", gridBytes(1, 0)), u32("RVIS", 0x0000A000)}),
                 record("CELL", 0x0000A002, {zs("EDID", "InBlockB1"), raw("XCLC", gridBytes(5, 0)), u32("RVIS", 0x0000B000)}),
                 record("CELL", 0x0000A003, {zs("EDID", "InBlockB2"), raw("XCLC", gridBytes(6, 0)), u32("RVIS", 0x0000B000)}),
                 record("CELL", 0x0000A004, {zs("EDID", "InBlockA2"), raw("XCLC", gridBytes(2, 0)), u32("RVIS", 0x0000A000)})},
                ESM);
    std::vector<uint8_t> uvd(0x150, 0);
    storeLE<uint32_t>(uvd.data(), 0xD6000012);
    storeLE<uint32_t>(uvd.data() + 0x08, uint32_t(uvd.size()));
    writeBytes(data / "Vis" / "Fallout4.esm" / "0000A000.uvd", uvd); // block A's file; block B's is missing
    writePlugin(data / "Linker.esp", {"Fallout4.esm"},
                {record("WRLD", 0x0000003C, {zs("EDID", "Commonwealth")}),
                 record("CELL", 0x0000A001, {zs("EDID", "InBlockA"), raw("XCLC", gridBytes(1, 0))}),
                 // Its versions of block B's cells keep the game's own link to block B's file, which is not
                 // installed: as Bethesda shipped it, not reported.
                 record("CELL", 0x0000A002, {zs("EDID", "InBlockB1"), raw("XCLC", gridBytes(5, 0)), u32("RVIS", 0x0000B000)}),
                 record("CELL", 0x0000A003, {zs("EDID", "InBlockB2"), raw("XCLC", gridBytes(6, 0)), u32("RVIS", 0x0000B000)}),
                 // It moves this cell to block B: the missing file is its doing.
                 record("CELL", 0x0000A004, {zs("EDID", "InBlockA2"), raw("XCLC", gridBytes(2, 0)), u32("RVIS", 0x0000B000)}),
                 // Its own cell, linked to its own block with no file: as its maker made it (a note).
                 record("CELL", 0x0100A010, {zs("EDID", "LinkerOwn"), raw("XCLC", gridBytes(9, 0)), u32("RVIS", 0x0100A011)})});
    writeFile(root / "plugins.txt", "*Linker.esp\n");
    Pipeline p(configFor(root));
    p.scan();
    const auto r = checkWorld(p.session());
    size_t changed = 0, missing = 0;
    for (const auto& f : r.findings) {
        if (f.kind == WorldFinding::Kind::PrevisClusterChanged) {
            ++changed;
            CHECK_EQ(f.plugin, std::string("Linker.esp"));
            CHECK(f.cellLabel.find("InBlockA") != std::string::npos);
        }
        if (f.kind == WorldFinding::Kind::MissingPrevisFile) {
            ++missing;
            if (f.problem.find("0000b000.uvd") != std::string::npos) {
                CHECK(f.problem.find("1 exterior cell(s)") != std::string::npos);
                CHECK(f.problem.find("InBlockA2") != std::string::npos);
                CHECK(f.risk == WorldFinding::Risk::Visual);
            } else {
                CHECK(f.problem.find("vis\\linker.esp\\0000a011.uvd") != std::string::npos);
                CHECK(f.risk == WorldFinding::Risk::Note);
                CHECK(f.problem.find("likely as intended") != std::string::npos);
            }
        }
    }
    CHECK_EQ(changed, size_t(2));
    CHECK_EQ(missing, size_t(2));
    CHECK_EQ(r.findings.size(), size_t(4));
}

// Decisions files: the user's choices exported, imported into another install (added or replacing), with
// plugins the load order does not have kept and named, and damaged files refused.
TEST(decisions_export_and_import)
{
    auto root = buildInstall("decisions");
    Pipeline p(configFor(root));
    p.scan();
    const auto file = root / "in.json";
    writeFile(file, R"({"format": 1, "app": "test",
        "resolutions": [{"plugin": "Fallout4.esm", "objectId": "000800", "winner": "ModA.esp"},
                        {"plugin": "Elsewhere.esp", "objectId": "000801", "winner": "Elsewhere.esp"}],
        "plan": [{"record": "Fallout4.esm:000800", "change": "DATA", "action": "carry"}],
        "excludedPlugins": ["Big.esp"]})");
    auto r = p.importDecisions(file);
    CHECK_EQ(r.resolutionsAdded, size_t(2));
    CHECK_EQ(r.planAdded, size_t(1));
    CHECK_EQ(r.unknownPlugins.size(), size_t(1));
    CHECK(r.summary().find("Elsewhere.esp") != std::string::npos);
    // Again: nothing new.
    r = p.importDecisions(file);
    CHECK_EQ(r.resolutionsSame, size_t(2));
    CHECK_EQ(r.planSame, size_t(1));
    CHECK_EQ(r.resolutionsAdded + r.resolutionsChanged + r.planAdded + r.planChanged, size_t(0));

    // Exported: the same choices, with the app version; the plan choices are saved for the next session too.
    const auto out = root / "out.json";
    p.exportDecisions(out);
    const auto d = DecisionsFile::fromJson(slurpFile(out));
    CHECK_EQ(d.app, versionString());
    CHECK_EQ(d.resolutions.size(), size_t(2));
    CHECK(std::find(d.resolutions.begin(), d.resolutions.end(),
                    ResolutionChoice{"Fallout4.esm", 0x800, "ModA.esp"}) != d.resolutions.end());
    CHECK(d.plan.find("Fallout4.esm:000800", "DATA") == PlanAction::CarryForward);
    // Object IDs are written as 6 digits (no load order index); files with 8 (written by 0.5.0 before this) read.
    const std::string written = slurpFile(out);
    CHECK(written.find("\"000800\"") != std::string::npos);
    CHECK(written.find("\"00000800\"") == std::string::npos);
    CHECK_EQ(DecisionsFile::fromJson(R"({"format": 1, "resolutions": [{"plugin": "A.esp", "objectId": "00000626",
        "winner": "B.esp"}]})").resolutions.at(0).objectId, 0x626u);
    CHECK(PlanDecisions::load(p.planDecisionsPath()).find("Fallout4.esm:000800", "DATA") == PlanAction::CarryForward);

    // Into another install, replacing its own choices.
    auto root2 = buildInstall("decisions2");
    Pipeline q(configFor(root2));
    q.scan();
    writeFile(root2 / "mine.json", R"({"format": 1, "resolutions": [{"plugin": "Fallout4.esm", "objectId": "000900",
        "winner": "ModA.esp"}], "plan": []})");
    q.importDecisions(root2 / "mine.json");
    r = q.importDecisions(out, true);
    CHECK_EQ(r.resolutionsAdded, size_t(2));
    const auto after = q.decisions();
    CHECK_EQ(after.resolutions.size(), size_t(2)); // its own 000900 choice was cleared
    CHECK_EQ(after.plan.choices.size(), size_t(1));
    // A changed winner is counted as changed.
    writeFile(root2 / "change.json", R"({"format": 1, "resolutions": [{"plugin": "Fallout4.esm", "objectId": "000800",
        "winner": "Fallout4.esm"}]})");
    r = q.importDecisions(root2 / "change.json");
    CHECK_EQ(r.resolutionsChanged, size_t(1));

    // Damaged or foreign files are refused, and nothing is changed.
    for (const char* bad : {"{}", "not json", R"({"format": 2, "resolutions": []})",
                            R"({"format": 1, "resolutions": [{"plugin": "A.esp", "objectId": "zz", "winner": "A.esp"}]})",
                            R"({"format": 1, "resolutions": [], "plan": [{"record": "A.esp:000800", "change": "X",
                                "action": "maybe"}]})"}) {
        writeFile(root2 / "bad.json", bad);
        bool threw = false;
        try {
            q.importDecisions(root2 / "bad.json");
        } catch (const std::exception&) {
            threw = true;
        }
        CHECK(threw);
    }
    CHECK_EQ(q.decisions().resolutions.size(), size_t(2));
}

// A damaged results database is set aside and made anew at the next open, with the user's conflict winner
// choices put back from the decisions backup; a sound one is left alone.
// The results database's large tables are written with their indexes dropped and built again at the end:
// after each step (and after doing it again) every index is there and the rows are readable through them.
TEST(results_database_indexes_are_rebuilt_after_bulk_writes)
{
    auto root = buildInstall("dbbulk");
    const auto dbFile = root / "test.sqlite";
    const char* expected[] = {"idx_assets_path", "idx_assets_type", "idx_asset_sources", "idx_conflicts_type",
                              "idx_conflicts_key", "idx_conflict_fields", "idx_conflict_plugins", "idx_dep_from",
                              "idx_dep_to", "idx_mappings_src", "idx_mappings_plugin", "idx_generated_output",
                              "idx_generated_key", "idx_record_assets", "idx_record_assets_path"};
    for (int round = 0; round < 2; ++round) {
        Pipeline p(configFor(root));
        p.scan();
        p.analyse();
        p.compile();
        db::Database d(dbFile);
        for (const char* name : expected)
            CHECK_EQ(d.scalar(std::string("SELECT COUNT(*) FROM sqlite_master WHERE type = 'index' AND name = '") +
                              name + "'")
                         .value_or(0),
                     int64_t(1));
        CHECK(d.scalar("SELECT COUNT(*) FROM Conflicts").value_or(0) > 0);
        CHECK(d.scalar("SELECT COUNT(*) FROM FormMappings").value_or(0) > 0);
        CHECK(d.scalar("SELECT COUNT(*) FROM Conflicts INDEXED BY idx_conflicts_key WHERE origin_plugin_id >= 0")
                  .value_or(0) > 0);
    }
}

TEST(damaged_results_database_is_recreated_with_the_choices)
{
    auto root = buildInstall("dbrecovery");
    const auto dbFile = root / "test.sqlite";
    writeFile(root / "in.json", R"({"format": 1, "resolutions": [
        {"plugin": "Fallout4.esm", "objectId": "000800", "winner": "ModA.esp"},
        {"plugin": "Fallout4.esm", "objectId": "000801", "winner": "ModA.esp"}]})");
    {
        Pipeline p(configFor(root));
        p.scan();
        p.importDecisions(root / "in.json");
        CHECK(p.databaseNotice().empty());
    }
    CHECK(std::filesystem::is_regular_file(decisionsBackupPath(dbFile)));
    // A sound database: nothing happens.
    CHECK(!checkResultsDatabase(dbFile).recovered);
    CHECK(!checkResultsDatabase(root / "none.sqlite").recovered);

    // Damage the file's header (as a crash while writing can).
    {
        std::fstream f(dbFile, std::ios::in | std::ios::out | std::ios::binary);
        const std::string junk(100, 'x');
        f.write(junk.data(), std::streamsize(junk.size()));
    }
    {
        Pipeline p(configFor(root));
        p.scan();
        CHECK(p.databaseNotice().find("damaged") != std::string::npos);
        CHECK(p.databaseNotice().find("2 conflict winner choice(s)") != std::string::npos);
        CHECK(p.databaseNotice().find("decisions backup") != std::string::npos);
        const auto d = p.decisions();
        CHECK_EQ(d.resolutions.size(), size_t(2));
        auto aside = dbFile;
        aside += ".unreadable";
        CHECK(std::filesystem::is_regular_file(aside)); // kept, never deleted
        p.analyse(); // the new database works
    }

    // Damage deep in the file, which opening and the check do not reach: only a task's query finds it. The
    // choices are still readable, so they are salvaged from the damaged file itself (no backup needed).
    std::filesystem::remove(decisionsBackupPath(dbFile));
    {
        db::Database d(dbFile);
        d.exec("CREATE TABLE Filler (x TEXT)");
        d.exec("WITH RECURSIVE n(i) AS (SELECT 1 UNION ALL SELECT i + 1 FROM n WHERE i < 2000) "
               "INSERT INTO Filler SELECT printf('%0200d', i) FROM n");
    }
    {
        const auto size = std::filesystem::file_size(dbFile);
        std::fstream f(dbFile, std::ios::in | std::ios::out | std::ios::binary);
        f.seekp(std::streamoff(size - 16384));
        const std::string junk(8192, '\xA5');
        f.write(junk.data(), std::streamsize(junk.size()));
    }
    CHECK(!checkResultsDatabase(dbFile).recovered); // not seen at open
    {
        Pipeline p(configFor(root));
        p.scan();
        CHECK(p.recoverDatabase("step failed: database is locked").empty()); // not damage: left alone
        const std::string notice = p.recoverDatabase("step failed: database disk image is malformed");
        CHECK(notice.find("2 conflict winner choice(s)") != std::string::npos);
        CHECK(notice.find("the damaged database") != std::string::npos);
        CHECK_EQ(p.decisions().resolutions.size(), size_t(2));
        p.analyse(); // reopened and working
    }
    {
        db::Database d(dbFile);
        CHECK(!d.scalar("SELECT COUNT(*) FROM sqlite_master WHERE name = 'Filler'").value_or(1)); // a new file
    }

    CHECK(isDatabaseDamage("step failed: database disk image is malformed"));
    CHECK(isDatabaseDamage("cannot open database x: file is not a database"));
    CHECK(!isDatabaseDamage("step failed: database is locked"));
}

// Apply to Game backs up the newest saves (with their co-saves) before switching the load order, once per
// change, keeping the newest backups only.
TEST(apply_backs_up_the_newest_saves)
{
    namespace sb = save_backup;
    auto root = tempDir("savebackup");
    const auto saves = root / "My Games" / "Saves";
    const auto backups = root / "My Games" / sb::kRootName;
    std::filesystem::create_directories(saves);
    const auto base = std::filesystem::file_time_type::clock::now() - std::chrono::hours(24);
    for (int i = 1; i <= 7; ++i) {
        const auto save = saves / ("Save" + std::to_string(i) + "_Player.fos");
        writeFile(save, std::string(100 + i, 's'));
        std::filesystem::last_write_time(save, base + std::chrono::minutes(i));
        if (i % 2) {
            auto co = save;
            co.replace_extension(".f4se");
            writeFile(co, "co");
        }
    }
    writeFile(saves / "notes.txt", "not a save");

    auto plan = sb::plan(saves, backups);
    CHECK_EQ(plan.saves, size_t(5)); // the newest five: 7..3
    CHECK_EQ(plan.files.size(), size_t(8)); // and the co-saves of 7, 5, 3
    CHECK(plan.files.front().filename() == "Save7_Player.fos");
    CHECK(plan.summary().find("5 newest save(s)") != std::string::npos);
    auto r = sb::run(plan, backups, sb::kKept, 1700000000);
    CHECK(std::filesystem::is_directory(r.folder));
    CHECK(pathToUtf8(r.folder.filename()).rfind(sb::kPrefix, 0) == 0);
    CHECK(std::filesystem::is_regular_file(r.folder / "Save7_Player.f4se"));
    CHECK(!std::filesystem::exists(r.folder / "Save2_Player.fos"));
    CHECK(std::filesystem::last_write_time(r.folder / "Save7_Player.fos") ==
          std::filesystem::last_write_time(saves / "Save7_Player.fos"));

    // Apply pressed again with nothing saved since: nothing copied.
    plan = sb::plan(saves, backups);
    CHECK(plan.alreadyIn == r.folder);
    CHECK(sb::run(plan, backups, sb::kKept, 1700000100).folder.empty());

    // A new save each time: a new backup each time, the oldest removed beyond the kept number.
    for (int i = 8; i <= 13; ++i) {
        const auto save = saves / ("Save" + std::to_string(i) + "_Player.fos");
        writeFile(save, "new");
        std::filesystem::last_write_time(save, base + std::chrono::minutes(i));
        r = sb::run(sb::plan(saves, backups), backups, 3, 1700000000 + 100 * i);
        CHECK(!r.folder.empty());
    }
    size_t kept = 0;
    for (const auto& e : std::filesystem::directory_iterator(backups))
        kept += e.is_directory() ? 1 : 0;
    CHECK_EQ(kept, size_t(3));
    CHECK(std::filesystem::is_regular_file(r.folder / "Save13_Player.fos"));

    // Switch Back makes "Before Switch Back <date>" backups, kept and ordered by date with Apply's.
    {
        const auto save = saves / "Save14_Player.fos";
        writeFile(save, "newer");
        std::filesystem::last_write_time(save, base + std::chrono::minutes(14));
    }
    const auto back = sb::run(sb::plan(saves, backups), backups, 3, 1700000000 + 100 * 14, "Switch Back");
    CHECK(pathToUtf8(back.folder.filename()).rfind("Before Switch Back ", 0) == 0);
    CHECK(std::filesystem::exists(r.folder)); // the newest Apply backup is kept; the oldest went
    CHECK_EQ(back.removed.size(), size_t(1));
    CHECK(sb::plan(saves, backups).alreadyIn == back.folder); // the newest backup, whatever its kind

    // No saves: nothing to do.
    CHECK_EQ(sb::plan(root / "none", backups).saves, size_t(0));
    CHECK(sb::run(sb::plan(root / "none", backups), backups).folder.empty());

    // Where the saves are: the INI's SLocalSavePath under My Games, or an MO2 profile's own saves.
    ResolvedInstall in;
    in.config.iniDirectory = root / "My Games";
    in.ini.loadFromString("[General]\nSLocalSavePath=Saves\\Test\\\n");
    CHECK(sb::savesFolder(in) == root / "My Games" / "Saves" / "Test");
    CHECK(sb::backupRoot(in) == backups);
    in.ini = IniFile{};
    CHECK(sb::savesFolder(in) == root / "My Games" / "Saves");
    in.config.kind = InstallKind::ModOrganizer2;
    in.profilePath = root / "profile";
    writeFile(in.profilePath / "settings.ini", "[General]\nLocalSaves=false\n");
    CHECK(sb::savesFolder(in) == root / "My Games" / "Saves");
    writeFile(in.profilePath / "settings.ini", "[General]\nLocalSaves=true\n");
    CHECK(sb::savesFolder(in) == in.profilePath / "saves");
}

// Dialogue under load tiers: a quest's scenes and topics are found through their quest's group, so each is
// written in its quest's output, whatever tier needs it, and a record naming a scene finds it there.
TEST(load_tiers_keep_scenes_and_topics_with_their_quest)
{
    auto root = buildInstall("loadtiers_dialogue");
    auto data = root / "Game" / "Data";
    writePlugin(data / "Keeper.esp", {"Fallout4.esm"}, {record("STAT", 0x01000800, {zs("EDID", "KeeperStatic")})});
    writePlugin(data / "ModD.esp", {"Fallout4.esm", "Keeper.esp"},
                {// A quest needing nothing of a plain ESP: ESM tier with its dialogue.
                 record("QUST", 0x02000810, {zs("EDID", "CalmQuest")}),
                 record("DIAL", 0x02000811, {zs("EDID", "CalmTopic")}),
                 record("INFO", 0x02000812, {zs("NAM1", "Calm line.")}),
                 record("SCEN", 0x02000813, {zs("EDID", "CalmScene")}),
                 // A quest whose scene names the plain ESP's record: the scene, and so its quest, plain ESP.
                 record("QUST", 0x02000820, {zs("EDID", "BusyQuest")}),
                 record("DIAL", 0x02000821, {zs("EDID", "BusyTopic")}),
                 record("INFO", 0x02000822, {zs("NAM1", "Busy line.")}),
                 record("SCEN", 0x02000823, {zs("EDID", "BusyScene"), u32("PNAM", 0x01000800)}),
                 // Lists naming the scenes and topics (as script properties do).
                 record("FLST", 0x02000830, {zs("EDID", "SceneList"), u32("LNAM", 0x02000813), u32("LNAM", 0x02000823),
                                             u32("LNAM", 0x02000811), u32("LNAM", 0x02000821)})});
    writeFile(root / "plugins.txt", "*Keeper.esp\n*ModD.esp\n");
    auto cfg = configFor(root);
    cfg.compile.esmOutputsAbove = 0;
    cfg.analysis.excludedPlugins = {"Keeper.esp"}; // stays: a plain ESP
    Pipeline p(cfg);
    p.scan();
    p.analyse();
    CHECK_EQ(p.session().findPlugin("ModD.esp")->eligibility, Eligibility::Eligible);
    CHECK(p.compile());
    auto result = p.exportOutputs();
    for (const auto& is : p.validation()->issues)
        if (is.severity == Severity::Error)
            std::printf("ISSUE %s: %s\n", is.category.c_str(), is.message.c_str());
    CHECK_EQ(p.validation()->errors, uint64_t(0));
    OutputSet out(result.pluginFiles);
    using K = Placement::Kind;
    auto find = [&](const char* sig, const std::string& text) -> const OutputSet::Rec* {
        for (const auto& r : out.records)
            if (r.record.signature() == Signature::fromString(sig) &&
                (r.record.editorId() == text || (r.record.find(Signature("NAM1")) && ::text(r.record.find(Signature("NAM1"))) == text)))
                return &r;
        return nullptr;
    };
    for (const char* q : {"Calm", "Busy"}) {
        const std::string n = q;
        const auto* quest = find("QUST", n + "Quest");
        const auto* topic = find("DIAL", n + "Topic");
        const auto* line = find("INFO", n + " line.");
        const auto* scene = find("SCEN", n + "Scene");
        CHECK(quest && topic && line && scene);
        if (!(quest && topic && line && scene))
            continue;
        CHECK_EQ(topic->plugin, quest->plugin);
        CHECK_EQ(scene->plugin, quest->plugin);
        CHECK_EQ(line->plugin, quest->plugin);
        CHECK(topic->placement.kind == K::QuestChild && out.resolve(*topic, topic->placement.parent) == out.identity(*quest));
        CHECK(scene->placement.kind == K::QuestChild && out.resolve(*scene, scene->placement.parent) == out.identity(*quest));
        CHECK(out.resolve(*line, line->placement.parent) == out.identity(*topic));
    }
    // The list finds every scene and topic by the FormID it was written with.
    const auto* list = find("FLST", "SceneList");
    CHECK(list != nullptr);
    if (list) {
        std::vector<std::pair<std::string, uint32_t>> named;
        for (const auto& sub : list->record.subrecords)
            if (sub.signature == Signature("LNAM"))
                named.push_back(out.resolve(*list, loadLE<uint32_t>(sub.data.data())));
        for (const char* e : {"CalmScene", "BusyScene", "CalmTopic", "BusyTopic"}) {
            const auto* r = find(std::string(e).find("Scene") != std::string::npos ? "SCEN" : "DIAL", e);
            CHECK(r != nullptr);
            if (r)
                CHECK(std::find(named.begin(), named.end(), out.identity(*r)) != named.end());
        }
    }
    const auto* calm = find("QUST", "CalmQuest");
    const auto* busy = find("QUST", "BusyQuest");
    if (calm && busy) {
        auto flagged = [&](const std::string& plugin) {
            for (const auto& f : result.pluginFiles)
                if (pathToUtf8(f.filename()) == plugin)
                    return PluginFile::load(f).header().isMasterFlagged();
            return false;
        };
        CHECK(flagged(calm->plugin));  // needs no plain ESP
        CHECK(!flagged(busy->plugin)); // its scene needs the plain ESP
    }
}

TEST(load_tiers_put_esm_only_records_in_esm_flagged_outputs)
{
    auto root = tempDir("loadtiers");
    auto data = root / "Game" / "Data";
    std::filesystem::create_directories(data);
    std::filesystem::create_directories(root / "ini");
    const uint32_t P = RecordFlags::Persistent;
    writePlugin(data / "Fallout4.esm", {},
                {record("STAT", 0x00000800, {zs("EDID", "BaseStatic")}),
                 record("WRLD", 0x0000003C, {zs("EDID", "Commonwealth")}),
                 record("CELL", 0x0000E000, {zs("EDID", "VanillaExterior"), raw("XCLC", gridBytes(0, 0))}),
                 record("REFR", 0x0000E001, {zs("EDID", "VanillaRock"), u32("NAME", 0x00000800)})},
                ESM);
    // A plain ESP that stays (its dialogue topic is never compiled).
    writePlugin(data / "Keeper.esp", {"Fallout4.esm"},
                {record("STAT", 0x01000800, {zs("EDID", "KeeperStatic")}), record("NOCM", 0x01000801, {zs("EDID", "KeeperTopic")})});
    writePlugin(data / "ModT.esp", {"Fallout4.esm", "Keeper.esp"},
                {record("WRLD", 0x0000003C, {zs("EDID", "Commonwealth")}),
                 record("CELL", 0x0000E000, {zs("EDID", "VanillaExterior"), raw("XCLC", gridBytes(0, 0))}),
                 record("REFR", 0x02000801, {zs("EDID", "EsmRef"), u32("NAME", 0x00000800)}),
                 record("REFR", 0x02000802, {zs("EDID", "EspRef"), u32("NAME", 0x01000800)}),
                 // An override of the master's temporary reference (moved: a DATA of its own).
                 record("REFR", 0x0000E001, {zs("EDID", "VanillaRock"), u32("NAME", 0x00000800),
                                             raw("DATA", std::vector<uint8_t>(24, 1))}),
                 record("CELL", 0x02000810, {zs("EDID", "NewRoom")}),
                 record("REFR", 0x02000811, {zs("EDID", "RoomMarker"), u32("NAME", 0x00000800)}),
                 record("FLST", 0x02000820, {zs("EDID", "RoomList"), u32("LNAM", 0x02000811)})});
    writeFile(root / "plugins.txt", "*Keeper.esp\n*ModT.esp\n");
    auto cfg = configFor(root);
    cfg.compile.esmOutputsAbove = 0; // always, for the test
    Pipeline p(cfg);
    p.scan();
    p.analyse();
    CHECK_EQ(p.session().findPlugin("ModT.esp")->eligibility, Eligibility::Eligible);
    CHECK(p.compile());
    const auto* c = p.compiledOutput();
    CHECK(c->esmTierRecords > 0);
    CHECK_EQ(c->madePersistent, size_t(1));
    auto result = p.exportOutputs();
    CHECK_EQ(p.validation()->errors, uint64_t(0));
    for (const auto& is : p.validation()->issues)
        if (is.severity == Severity::Error)
            std::printf("ISSUE %s: %s\n", is.category.c_str(), is.message.c_str());

    OutputSet out(result.pluginFiles);
    auto headerOf = [&](const std::string& plugin) {
        for (const auto& f : result.pluginFiles)
            if (pathToUtf8(f.filename()) == plugin)
                return PluginFile::load(f).header();
        return PluginHeader{};
    };
    const auto* esmRef = out.byEditorId("EsmRef");
    const auto* espRef = out.byEditorId("EspRef");
    const auto* marker = out.byEditorId("RoomMarker");
    const auto* room = out.byEditorId("NewRoom");
    CHECK(esmRef && espRef && marker && room);
    if (!(esmRef && espRef && marker && room))
        return;
    CHECK(headerOf(esmRef->plugin).isMasterFlagged());
    // ONAM: the ESM-flagged output lists the master's reference it overrides (the game loads it up front).
    const auto* rock = out.byEditorId("VanillaRock");
    CHECK(rock != nullptr);
    if (rock) {
        CHECK_EQ(rock->plugin, esmRef->plugin);
        const auto onam = headerOf(rock->plugin).overriddenForms;
        CHECK(std::find(onam.begin(), onam.end(), rock->record.header.formId) != onam.end());
        CHECK(headerOf(espRef->plugin).overriddenForms.empty()); // a plain ESP lists none
    }
    CHECK(!headerOf(espRef->plugin).isMasterFlagged());
    CHECK(esmRef->plugin != espRef->plugin);
    for (const auto& m : esmRef->masters)
        CHECK(m != "Keeper.esp"); // an ESM-flagged output masters no plain ESP
    // The vanilla exterior cell: in both outputs, each holding its own reference.
    size_t cells = 0;
    for (const auto& r : out.records)
        if (r.record.editorId() == "VanillaExterior" && r.record.signature() == sig::CELL)
            ++cells;
    CHECK_EQ(cells, size_t(2));
    CHECK(out.resolve(*esmRef, esmRef->placement.parent) == std::make_pair(std::string("Fallout4.esm"), uint32_t(0xE000)));
    CHECK(out.resolve(*espRef, espRef->placement.parent) == std::make_pair(std::string("Fallout4.esm"), uint32_t(0xE000)));
    // The new room and its marker: ESM-flagged, the marker persistent (the list names it).
    CHECK_EQ(room->plugin, esmRef->plugin);
    CHECK_EQ(marker->plugin, esmRef->plugin);
    CHECK(marker->placement.persistent);
    CHECK((marker->record.header.flags & RecordFlags::Persistent) != 0);
    bool reported = false;
    for (const auto& is : c->issues)
        reported |= is.category == "Load Tiers" && is.message.find("ESM-flagged output") != std::string::npos;
    CHECK(reported);
}

// Load tiers stay faithful to conflicts: a record a plain ESP that stays also changes is written in a plain
// ESP output (an ESM-flagged one would load before that plugin and lose to it), and a new cell is written
// whole in the tier its contents need (one reference with a plain ESP base keeps the cell in a plain ESP).
TEST(load_tiers_keep_contested_records_and_whole_cells_in_plain_esp_outputs)
{
    auto root = tempDir("loadtiers2");
    auto data = root / "Game" / "Data";
    std::filesystem::create_directories(data);
    std::filesystem::create_directories(root / "ini");
    writePlugin(data / "Fallout4.esm", {},
                {record("STAT", 0x00000800, {zs("EDID", "BaseStatic")}),
                 record("KYWD", 0x00000801, {zs("EDID", "BaseKeyword")})},
                ESM);
    writePlugin(data / "ModT.esp", {"Fallout4.esm"},
                {record("KYWD", 0x00000801, {zs("EDID", "BaseKeyword"), zs("FULL", "Mod T")}),
                 record("KYWD", 0x01000802, {zs("EDID", "FreeKeyword")})});
    // Loads after ModT, stays (dialogue), and changes the same keyword: it wins today.
    writePlugin(data / "Keeper.esp", {"Fallout4.esm"},
                {record("KYWD", 0x00000801, {zs("EDID", "BaseKeyword"), zs("FULL", "Keeper")}),
                 record("STAT", 0x01000800, {zs("EDID", "KeeperStatic")}), record("NOCM", 0x01000801, {zs("EDID", "KeeperTopic")})});
    writePlugin(data / "ModR.esp", {"Fallout4.esm", "Keeper.esp"},
                {record("CELL", 0x02000800, {zs("EDID", "MixedRoom")}),
                 record("REFR", 0x02000801, {zs("EDID", "PlainRef"), u32("NAME", 0x00000800)}),
                 record("REFR", 0x02000802, {zs("EDID", "KeeperRef"), u32("NAME", 0x01000800)})});
    writeFile(root / "plugins.txt", "*ModT.esp\n*Keeper.esp\n*ModR.esp\n");
    auto cfg = configFor(root);
    cfg.compile.esmOutputsAbove = 0;
    Pipeline p(cfg);
    p.scan();
    p.analyse();
    CHECK(p.compile());
    auto result = p.exportOutputs();
    CHECK_EQ(p.validation()->errors, uint64_t(0));
    OutputSet out(result.pluginFiles);
    auto esmFlagged = [&](const OutputSet::Rec* r) {
        for (const auto& f : result.pluginFiles)
            if (r && pathToUtf8(f.filename()) == r->plugin)
                return PluginFile::load(f).header().isMasterFlagged();
        return false;
    };
    const auto* free = out.byEditorId("FreeKeyword");
    const auto* room = out.byEditorId("MixedRoom");
    const auto* plain = out.byEditorId("PlainRef");
    const auto* keeper = out.byEditorId("KeeperRef");
    CHECK(free && room && plain && keeper);
    CHECK(esmFlagged(free));
    CHECK(!esmFlagged(room) && !esmFlagged(plain) && !esmFlagged(keeper));
    if (room && plain)
        CHECK_EQ(plain->plugin, room->plugin);
    // The contested keyword: if an output writes it, a plain ESP one.
    for (const auto& r : out.records)
        if (r.record.editorId() == "BaseKeyword")
            CHECK(!esmFlagged(&r));
}

// Reopening: a new session (no scan in memory) checks the earlier session's results against the install. They
// hold while nothing they were made from changed; a changed exclusion makes the analysis out of date (the scan
// still holds); a changed plugin makes both out of date.
TEST(earlier_results_are_checked_against_the_install_when_reopened)
{
    auto root = buildInstall("workspace");
    {
        Pipeline p(configFor(root));
        p.scan();
        p.analyse();
    }
    {
        Pipeline p(configFor(root));
        p.checkForChanges();
        const auto& ws = p.workspace();
        CHECK(ws.checked && ws.hasScan && ws.hasAnalysis);
        CHECK(ws.scannedAt > 0 && ws.analysedAt > 0);
        CHECK(ws.recordsCurrent);
        CHECK(ws.assetsCurrent);
        CHECK(ws.analysisCurrent);
        CHECK(ws.sinceScan.empty());
    }
    {
        auto cfg = configFor(root);
        cfg.analysis.excludedPlugins = {"ModB.esp"};
        Pipeline p(cfg);
        p.checkForChanges();
        const auto& ws = p.workspace();
        CHECK(ws.recordsCurrent);
        CHECK(!ws.analysisCurrent);
        CHECK(ws.analysisNote.find("exclusions") != std::string::npos);
    }
    writeModB(root / "Game" / "Data", true); // ModB.esp changes on disk (later, as a real edit is)
    {
        const auto file = root / "Game" / "Data" / "ModB.esp";
        std::filesystem::last_write_time(file, std::filesystem::last_write_time(file) + std::chrono::seconds(10));
    }
    {
        Pipeline p(configFor(root));
        p.checkForChanges();
        const auto& ws = p.workspace();
        CHECK(!ws.recordsCurrent);
        CHECK(!ws.analysisCurrent);
        bool named = false;
        for (const auto& item : ws.sinceScan)
            named |= item.category == "Plugin" && item.name == "ModB.esp";
        CHECK(named);
    }
}
