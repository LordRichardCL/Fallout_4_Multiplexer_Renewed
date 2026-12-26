// Pipeline tests: the whole pipeline end to end, the build cache and change detection.

#include "PipelineFixtures.hpp"
#include "engine/BuildHistory.hpp"
#include "Test.hpp"

using namespace fo4mx;
using namespace fo4mx::fixtures;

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

// Translated text follows the game's language, and English where a plugin has none in it. The text is not in the
// plugin's records, so the build cache and the change check must notice another language or translation themselves.
TEST(translated_text_follows_the_games_language)
{
    auto root = buildInstall("textlanguage");
    const auto data = root / "Game" / "Data";
    // Its own weapon, and an override of a base one (a merged chain: what the cache holds).
    writePlugin(data / "ModL.esp", {"Fallout4.esm"},
                {record("WEAP", 0x01000800,
                        {zs("EDID", "ModL_Gun"), u32("FULL", 1), u32("KSIZ", 1), formIds("KWDA", {0x800}),
                         weaponData(0x900, 0x22)}),
                 record("WEAP", 0x00001000,
                        {zs("EDID", "Pistol10mm"), u32("FULL", 2), u32("KSIZ", 2), formIds("KWDA", {0x800, 0x801}),
                         weaponData(0x900, 0x11)})},
                RecordFlags::Localized);
    writeFile(root / "plugins.txt", "*ModA.esp\n*ModB.esp\n*ModC.esp\n*ModL.esp\n");
    auto table = [&](const char* language, const char* gun, const char* pistol) {
        writeBytes(data / "Strings" / (std::string("ModL_") + language + ".STRINGS"),
                   stringTable({{1, gun}, {2, pistol}}, false));
    };
    auto gameLanguage = [&](const char* language) {
        writeFile(root / "ini" / "Fallout4.ini", std::string("[General]\nsLanguage=") + language + "\n");
    };
    table("en", "Gun", "Pistol");
    table("de", "Gewehr", "Pistole");
    const auto cfg = cacheRun(root, "language");
    auto names = [&] {
        Pipeline p(cfg);
        p.scan();
        p.analyse();
        CHECK(p.compile());
        OutputSet out(p.exportOutputs().pluginFiles);
        const auto* gun = out.byEditorId("ModL_Gun");
        const auto* pistol = out.byEditorId("Pistol10mm");
        CHECK(gun && pistol);
        if (!gun || !pistol)
            return std::string();
        return text(gun->record.find(Signature("FULL"))) + ", " + text(pistol->record.find(Signature("FULL")));
    };
    auto check = [&] {
        Pipeline p(cfg);
        const auto r = p.checkForChanges();
        const bool named = std::any_of(r.items.begin(), r.items.end(), [](const ChangeItem& i) {
            return i.name.rfind("Game language", 0) == 0 && i.affectsBuild;
        });
        return std::pair(r.status, named);
    };
    CHECK_EQ(names(), std::string("Gun, Pistol")); // the INIs name no language: the one in Settings
    gameLanguage("en");
    CHECK(check() == std::pair(BuildStatus::UpToDate, false));

    gameLanguage("de");
    CHECK(check() == std::pair(BuildStatus::RequiresRebuild, true));
    CHECK_EQ(names(), std::string("Gewehr, Pistole")); // with the English build's cache
    CHECK(check() == std::pair(BuildStatus::UpToDate, false));

    table("de", "Flinte", "Colt"); // an updated translation, the plugin itself unchanged
    CHECK_EQ(names(), std::string("Flinte, Colt"));

    gameLanguage("fr"); // no French text: English
    CHECK_EQ(names(), std::string("Gun, Pistol"));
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
        // The cache cannot be written (as with a full disk): the build is made without it, with the same result.
        { BuildCache c(cfg.cachePath); c.clear(); }
        for (const char* table : {"PluginIndex", "edges", "conflicts", "merges"}) {
            const auto blocked = cacheRun(root, std::string("blocked") + table);
            {
                db::Database db(blocked.cachePath);
                db.exec(std::string("CREATE TRIGGER full BEFORE INSERT ON ") + table +
                        " BEGIN SELECT RAISE(ABORT, 'database or disk is full'); END");
            }
            Pipeline p(blocked);
            CHECK(runAndDigest(p) == expected);
            CHECK(p.cache()->failed());
            {
                db::Database db(blocked.cachePath);
                db.exec("DROP TRIGGER full");
            }
            BuildCache c(blocked.cachePath);
            c.clear();
        }
        // Damaged while in use: set aside, so the next scan starts a new one.
        const auto path = root / "broken.cache.sqlite";
        BuildCache c(path);
        const std::vector<std::vector<uint8_t>> blob = {{1, 2}};
        c.fail("reading it", std::runtime_error("step: database disk image is malformed"));
        CHECK(c.failed());
        c.putMany("merges", {7}, blob);
        CHECK(!c.get("merges", 7).has_value());
        c.clear();
        CHECK(!std::filesystem::exists(path));
        CHECK(std::filesystem::exists(path.string() + ".unreadable"));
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

// When an update changes the code of the large parts (references, conflicts, merges), opening the cache starts a
// fresh file rather than deleting their rows one page at a time, keeping the plugin index when its version holds.
// clear() (Full Rebuild) does the same.
TEST(build_cache_starts_a_fresh_file_when_its_large_parts_go)
{
    const auto path = tempDir("cachefresh") / "fresh.cache.sqlite";
    const auto oldThreshold = BuildCache::freshFileThreshold;
    BuildCache::freshFileThreshold = 256 * 1024;
    CacheVersions v = CacheVersions::current();
    const std::vector<uint8_t> big(64 * 1024, 7);
    {
        BuildCache c(path, v);
        std::vector<uint64_t> keys;
        std::vector<std::vector<uint8_t>> blobs;
        for (uint64_t k = 1; k <= 40; ++k) {
            keys.push_back(k);
            blobs.push_back(big);
        }
        c.putMany("merges", keys, blobs);
        c.putMany("edges", keys, blobs);
        c.storePluginIndex("a.esp", 10, 20, 30, CachedPluginIndex{});
        c.put("assets", 9, std::vector<uint8_t>{1, 2});
    }
    const auto before = std::filesystem::file_size(path);
    CHECK(before > BuildCache::freshFileThreshold);
    CacheVersions updated = v;
    updated.edges += "x";
    updated.conflicts += "x";
    updated.merges += "x";
    {
        BuildCache c(path, updated);
        CHECK(c.loadPluginIndex("a.esp", 10, 20, 30).has_value()); // kept: their versions did not change
        CHECK(c.get("assets", 9).has_value());
        CHECK(!c.get("merges", 1).has_value());
        CHECK(!c.get("edges", 2).has_value());
        for (const auto& comp : c.components())
            CHECK(comp.reset == (comp.table != "PluginIndex" && comp.table != "assets"));
        c.put("merges", 5, big);
    }
    CHECK(std::filesystem::file_size(path) < before);
    CHECK(!std::filesystem::exists(path.string() + ".new"));
    {
        // Reopened with the same versions: nothing emptied, the new entry there.
        BuildCache c(path, updated);
        for (const auto& comp : c.components())
            CHECK(!comp.reset);
        CHECK(c.get("merges", 5).has_value());
        std::vector<uint64_t> keys;
        std::vector<std::vector<uint8_t>> blobs;
        for (uint64_t k = 10; k <= 20; ++k) {
            keys.push_back(k);
            blobs.push_back(big);
        }
        c.putMany("conflicts", keys, blobs);
        c.clear();
        CHECK(!c.get("merges", 5).has_value());
        CHECK(!c.loadPluginIndex("a.esp", 10, 20, 30).has_value());
        c.put("merges", 6, big); // usable after the clear
    }
    BuildCache c(path, updated);
    for (const auto& comp : c.components())
        CHECK(!comp.reset); // versions survived the fresh file
    CHECK(c.get("merges", 6).has_value());
    BuildCache::freshFileThreshold = oldThreshold;
}

// Settings → Storage: the space left by replaced entries is counted, and Compact frees it while keeping every entry.
TEST(build_cache_compact_frees_unused_space)
{
    const auto path = tempDir("cachecompact") / "compact.cache.sqlite";
    const CacheVersions v = CacheVersions::current();
    const std::vector<uint8_t> big(64 * 1024, 3);
    {
        BuildCache c(path, v);
        std::vector<uint64_t> keys;
        std::vector<std::vector<uint8_t>> blobs;
        for (uint64_t k = 1; k <= 40; ++k) {
            keys.push_back(k);
            blobs.push_back(big);
        }
        c.putMany("merges", keys, blobs);
        for (auto& b : blobs)
            b = {1, 2, 3};
        c.putMany("merges", keys, blobs); // the large entries' pages are now unused
    }
    CHECK(BuildCache::unusedBytes(path) > 1024 * 1024);
    const auto before = std::filesystem::file_size(path);
    BuildCache::compact(path);
    CHECK(BuildCache::unusedBytes(path) == 0);
    CHECK(std::filesystem::file_size(path) < before);
    BuildCache c(path, v);
    for (const auto& comp : c.components())
        CHECK(!comp.reset);
    const auto kept = c.get("merges", 7);
    CHECK(kept.has_value() && kept->size() == 3);
}

// Every compilation is added to the build history beside the results database: the first build, exported, then
// an update compared with it.
TEST(build_history_records_each_compilation)
{
    auto root = buildInstall("buildhistory");
    const auto cfg = configFor(root);
    const auto file = Pipeline::buildHistoryFile(cfg);
    std::filesystem::remove(file);
    {
        Pipeline p(cfg);
        p.scan();
        p.analyse();
        CHECK(p.compile());
        p.exportOutputs();
    }
    {
        auto c = cfg;
        c.compile.allowReturn = {"Gone.esp", "moda.esp"}; // one no longer installed
        Pipeline p(c);
        CHECK(p.allowedBackNotInstalled().empty()); // not scanned: nothing known yet
        p.scan();
        CHECK(p.allowedBackNotInstalled() == std::vector<std::string>{"Gone.esp"});
        p.analyse();
        CHECK(p.compile());
    }
    const auto h = build_history::read(file);
    CHECK_EQ(h.size(), size_t(2));
    CHECK_EQ(h[0].kind, std::string("First build"));
    CHECK_EQ(h[0].outcome, std::string("exported"));
    CHECK(!h[0].exportName.empty());
    CHECK(h[0].pluginsCompiled > 0 && h[0].records > 0 && h[0].outputs > 0);
    CHECK(!h[0].compared);
    CHECK_EQ(h[1].kind, std::string("Update Build"));
    CHECK_EQ(h[1].outcome, std::string("compiled"));
    CHECK(h[1].compared);
    CHECK(h[1].kept > 0); // the new records the FormID map holds (overrides keep their own FormIDs)
    CHECK_EQ(h[1].added, size_t(0));
    CHECK_EQ(h[1].moved + h[1].renumbered + h[1].removed, size_t(0));
    const auto text = build_history::format(h);
    CHECK(text.find("Update Build, compiled") < text.find("First build, exported")); // newest first
    CHECK(text.find("Against the build before") != std::string::npos);
    // A damaged line is skipped, the rest still read.
    { std::ofstream(file, std::ios::app) << "{\"time\": 12\n"; }
    CHECK_EQ(build_history::read(file).size(), size_t(2));
    // Plugin names: kept (cut to kNamesKept, the count kept whole), read back and shown.
    BuildHistoryEntry named = h[1];
    named.time = h[1].time + 100;
    named.compared = true;
    named.newlyCompiled = 1;
    named.newlyCompiledNames = {"New.esp"};
    named.returned = 1;
    named.returnedNames = {"Back.esp"};
    for (size_t i = 0; i < build_history::kNamesKept + 5; ++i)
        named.pluginsUpdated.push_back("Upd" + std::to_string(i) + ".esp");
    named.pluginsUpdatedCount = named.pluginsUpdated.size();
    named.pluginsAdded = {"Added.esp"};
    named.pluginsAddedCount = 1;
    build_history::append(file, named);
    const auto again = build_history::read(file);
    CHECK_EQ(again.size(), size_t(3));
    CHECK(again[2].newlyCompiledNames == std::vector<std::string>{"New.esp"});
    CHECK(again[2].returnedNames == std::vector<std::string>{"Back.esp"});
    CHECK_EQ(again[2].pluginsUpdated.size(), build_history::kNamesKept);
    CHECK_EQ(again[2].pluginsUpdatedCount, build_history::kNamesKept + 5);
    CHECK(again[2].pluginsAdded == std::vector<std::string>{"Added.esp"});
    CHECK(again[1].pluginsUpdated.empty() && again[1].pluginsUpdatedCount == 0);
    const auto shown = build_history::formatPlugins(again[2]);
    CHECK(shown.find("Compiled for the first time (1): New.esp") != std::string::npos);
    CHECK(shown.find("and 5 more") != std::string::npos);
    CHECK(shown.find("Plugins added since the build before (1): Added.esp") != std::string::npos);
    // The build a crash happened with: the newest made before it.
    CHECK(build_history::lastBefore(again, named.time + 5) == &again[2]);
    CHECK(build_history::lastBefore(again, named.time - 1) == &again[1]);
    CHECK(build_history::lastBefore(again, 5) == nullptr);
    // A crash names the build exported last before it (the compiled one after it is not what the game ran),
    // with what that build changed.
    auto note = build_history::crashNote(again, named.time + 3600 * 3);
    CHECK(note.find("First build of " + build_history::formatTime(again[0].time)) != std::string::npos);
    CHECK(note.find("exported as " + again[0].exportName) != std::string::npos);
    auto exported = again;
    exported[2].outcome = "exported";
    note = build_history::crashNote(exported, named.time + 3600 * 3);
    CHECK(note.find("3 hours before it") != std::string::npos);
    CHECK(note.find("Compiled for the first time (1): New.esp") != std::string::npos);
    CHECK(note.find("look at these first") != std::string::npos);
    CHECK(build_history::crashNote(again, 5).empty());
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
