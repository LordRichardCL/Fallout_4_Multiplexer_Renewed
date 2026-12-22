// Pipeline tests: safety checks, file transactions, and switching an install over (Standalone, Vortex, MO2) and back.

#include "PipelineFixtures.hpp"
#include "Test.hpp"

using namespace fo4mx;
using namespace fo4mx::fixtures;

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
            flagged |= i.title == "Update Build recommended" && i.state == Pipeline::ReadinessItem::State::Fail;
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
        // The scan's own change report and a Pre-Check say the same (not only reopening the build).
        CHECK(q.changes().status == BuildStatus::ChangesDetected);
        CHECK(q.checkForChanges().status == BuildStatus::ChangesDetected);
        CHECK(q.rebuildRecommended().empty());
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
        const ChangeReport scanned = q.changes();
        const ChangeReport checked = q.checkForChanges();
        for (const auto* r : {&scanned, &checked}) {
            CHECK(r->status == BuildStatus::RequiresRebuild);
            bool pair = false;
            for (const auto& d : r->reasons)
                pair |= d.find("ModC.esp now loads before ModB.esp") != std::string::npos;
            CHECK(pair);
        }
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

// With Multiplexer Diagnostic Recorder prepared, Apply to Game can copy its zip into the mod manager's downloads
// folder beside the package (one copy: an older one is replaced, backed up), and the guide mentions it.
TEST(apply_copies_the_recorder_to_the_downloads_folder)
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
    CHECK(guide.find("Multiplexer Diagnostic Recorder") != std::string::npos);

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
        CHECK(!db::DatabaseWriter(*p.database()).meta("scan_key_records").value_or("").empty());
    }
    {
        Pipeline p(cfg);
        p.scan();
        CHECK_EQ(count(p), first); // kept as they were
        p.analyse();
        CHECK(p.compile());
    }
    // A marker the scan would not write shows whether the tables were kept or written again.
    auto mark = [&] {
        Pipeline p(cfg);
        p.scan(); // the mod space as it is (kept: the tables already hold it)
        p.database()->exec("UPDATE Records SET editor_id = 'KeptMarker' WHERE rowid = (SELECT MIN(rowid) FROM Records)");
    };
    auto kept = [&](Pipeline& p) {
        return *p.database()->scalar("SELECT COUNT(*) FROM Records WHERE editor_id = 'KeptMarker'") == 1;
    };
    // A plugin saved again with the same records (a new date, as a mod manager's redeploy gives it): the rows
    // are the same, so the tables are kept.
    mark();
    {
        const auto file = root / "Game" / "Data" / "ModC.esp";
        std::filesystem::last_write_time(file, std::filesystem::last_write_time(file) + std::chrono::hours(1));
        Pipeline p(cfg);
        p.scan();
        CHECK(kept(p));
    }
    // ModC gains a record: the tables are written again and hold it.
    writePlugin(root / "Game" / "Data" / "ModC.esp", {"Fallout4.esm"},
                {record("KYWD", 0x01000900, {zs("EDID", "ModC_NewKeyword")})});
    {
        Pipeline p(cfg);
        p.scan();
        CHECK(!kept(p));
        CHECK(*p.database()->scalar("SELECT COUNT(*) FROM Records WHERE editor_id = 'ModC_NewKeyword'") == 1);
    }
    // The same number of records, one renamed: written again.
    mark();
    writePlugin(root / "Game" / "Data" / "ModC.esp", {"Fallout4.esm"},
                {record("KYWD", 0x01000900, {zs("EDID", "ModC_RenamedKeyword")})});
    {
        Pipeline p(cfg);
        p.scan();
        CHECK(!kept(p));
        CHECK(*p.database()->scalar("SELECT COUNT(*) FROM Records WHERE editor_id = 'ModC_RenamedKeyword'") == 1);
    }
    // A new loose file and nothing else: only the asset tables are written again, the records are kept.
    mark();
    writeFile(root / "Game" / "Data" / "textures" / "rescan_new.dds", "DDS ");
    {
        Pipeline p(cfg);
        p.scan();
        CHECK(kept(p));
        CHECK_EQ(*p.database()->scalar("SELECT COUNT(*) FROM Assets WHERE path = 'textures\\rescan_new.dds'"), 1);
        CHECK(*p.database()->scalar("SELECT COUNT(*) FROM Records") > 0);
        CHECK(*p.database()->scalar("SELECT COUNT(*) FROM OverrideChains") > 0 ||
              *p.database()->scalar("SELECT COUNT(*) FROM Forms") > 0);
    }
}

// The analysis's conflicts and dependencies are kept while the rows they would hold are the same, and written
// again (each on its own) when they change.
TEST(reanalysis_keeps_unchanged_conflicts_and_dependencies)
{
    auto root = buildInstall("reanalyse_keep");
    auto cfg = configFor(root);
    auto scalar = [](Pipeline& p, const char* sql) { return *p.database()->scalar(sql); };
    int64_t conflicts = 0, dependencies = 0;
    {
        Pipeline p(cfg);
        p.scan();
        p.analyse();
        conflicts = scalar(p, "SELECT COUNT(*) FROM Conflicts");
        dependencies = scalar(p, "SELECT COUNT(*) FROM Dependencies");
        CHECK(conflicts > 0);
        CHECK(dependencies > 0);
        // Markers the analysis would not write show whether the tables were kept or written again.
        p.database()->exec("UPDATE Conflicts SET summary = 'KeptMarker' WHERE rowid = (SELECT MIN(rowid) FROM Conflicts)");
        p.database()->exec("UPDATE Dependencies SET via = 'MARK' WHERE rowid = (SELECT MIN(rowid) FROM Dependencies)");
    }
    {
        Pipeline p(cfg);
        p.scan();
        p.analyse();
        CHECK_EQ(scalar(p, "SELECT COUNT(*) FROM Conflicts WHERE summary = 'KeptMarker'"), 1);
        CHECK_EQ(scalar(p, "SELECT COUNT(*) FROM Dependencies WHERE via = 'MARK'"), 1);
        CHECK_EQ(scalar(p, "SELECT COUNT(*) FROM Conflicts"), conflicts);
        CHECK(p.compile()); // the kept tables serve a compile as written ones do
    }
    // ModC changes a record ModA also changes: both parts are written again, the markers gone.
    writePlugin(root / "Game" / "Data" / "ModC.esp", {"Fallout4.esm"},
                {record("KYWD", 0x01000900, {zs("EDID", "ModC_NewKeyword")})});
    {
        Pipeline p(cfg);
        p.scan();
        p.analyse();
        CHECK_EQ(scalar(p, "SELECT COUNT(*) FROM Dependencies WHERE via = 'MARK'"), 0);
        CHECK(scalar(p, "SELECT COUNT(*) FROM Dependencies") > 0);
    }
}

// The scan tables' key is a hash of the rows the scan writes: the same scan gives the same hash, and a change to
// any kind of row (here a name reference and an asset) gives another.
TEST(scan_content_hash_follows_every_kind_of_row)
{
    auto root = buildInstall("scan_hash");
    auto cfg = configFor(root);
    Pipeline p(cfg);
    p.scan();
    auto& s = p.session();
    const uint64_t h = db::DatabaseWriter::scanContentHash(s);
    CHECK_EQ(db::DatabaseWriter::scanContentHash(s), h);
    s.nameReferences.push_back({});
    const uint64_t withReference = db::DatabaseWriter::scanContentHash(s);
    CHECK(withReference != h);
    s.nameReferences.back().text = "textures\\changed.dds";
    CHECK(db::DatabaseWriter::scanContentHash(s) != withReference);
    s.nameReferences.pop_back();
    CHECK_EQ(db::DatabaseWriter::scanContentHash(s), h);
    if (!s.groups.empty()) {
        auto& r = s.records[s.groups.front().begin];
        r.dataSize += 1;
        CHECK(db::DatabaseWriter::scanContentHash(s) != h);
        r.dataSize -= 1;
    }
    CHECK(!s.assets.entries.empty());
    s.assets.entries.front().sources.front().size += 1;
    CHECK(db::DatabaseWriter::scanContentHash(s) != h);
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

// ---- Exporting straight into the mod manager (no zip) ----

TEST(exports_go_straight_into_the_mod_managers_folder_when_chosen)
{
    const auto root = buildInstall("into_manager_locate");
    const auto staging = root / "Vortex" / "staging";
    ResolvedInstall in;
    in.gamePath = root / "Game";
    in.dataPath = root / "Game" / "Data";
    // Vortex: its staging folder once it exists; before that, the package as without the choice.
    in.config.kind = InstallKind::Vortex;
    in.vortexStaging = staging;
    CHECK(output::modManagerFolder(in).empty());
    CHECK(output::locate(in, {}, true).layout == output::Layout::Package);
    std::filesystem::create_directories(staging);
    CHECK_EQ(output::modManagerFolder(in), staging);
    auto loc = output::locate(in, {}, true);
    CHECK(loc.layout == output::Layout::ModFolder);
    CHECK_EQ(loc.root, std::filesystem::absolute(staging).lexically_normal());
    CHECK(output::locate(in, {}, false).layout == output::Layout::Package); // the zip stays the default
    CHECK(!output::cleanupRefused(InstallKind::Vortex, loc).empty()); // Vortex removes its own mods
    CHECK(output::cleanupRefused(InstallKind::Vortex, output::locate(in, {}, false)).empty());
    // The export's name as a mod, also while it is still being written ("<name>.tmp").
    CHECK_EQ(output::modManagerModName(in, staging / "Multiplexer Output 151226 101010"),
             std::string("Multiplexer Output 151226 101010"));
    CHECK_EQ(output::modManagerModName(in, staging / "Multiplexer Output 151226 101010.tmp"),
             std::string("Multiplexer Output 151226 101010"));
    CHECK(output::modManagerModName(in, root / "elsewhere" / "Multiplexer Output 151226 101010").empty());
    // Mod Organizer 2: its mods folder. Standalone: there is no mod manager, always the package.
    in.config.kind = InstallKind::ModOrganizer2;
    in.modsPath = root / "MO2" / "mods";
    CHECK(output::locate(in, {}, true).layout == output::Layout::ModFolder);
    CHECK(output::cleanupRefused(InstallKind::ModOrganizer2, output::locate(in, {}, true)).empty());
    in.config.kind = InstallKind::Standalone;
    CHECK(output::locate(in, {}, true).layout == output::Layout::Package);
}

TEST(vortex_export_straight_into_staging_is_a_mod_without_a_zip)
{
    auto b = buildAndExport("vortex_into_staging");
    b.cfg.install.kind = InstallKind::Vortex;
    const auto staging = b.root / "Vortex" / "staging";
    std::filesystem::create_directories(staging);
    writeFile(staging / "__vortex_staging_folder", "");
    b.cfg.install.vortexStaging = staging; // set on the start-up screen
    b.cfg.exportOptions.intoModManager = true;
    Pipeline p(b.cfg);
    p.scan();
    p.analyse();
    CHECK(p.compile());
    p.exportOutputs();
    auto r = resultOf(p);
    CHECK(r.success);
    // A mod folder in the staging folder, its files at the top (no Data folder), and no zip.
    const auto mod = output::modManagerModName(p.session().install, p.exportResult()->packageRoot);
    CHECK(output::isRunName(mod));
    CHECK_EQ(p.exportResult()->packageRoot.parent_path(), std::filesystem::absolute(staging).lexically_normal());
    CHECK(r.zipPath.empty());
    CHECK(!std::filesystem::exists(p.exportResult()->packageRoot / "Multiplexer Output.zip"));
    CHECK(!std::filesystem::exists(p.exportResult()->packageRoot / "Data"));
    CHECK(!r.outputPlugins.empty());
    for (const auto& f : r.outputPlugins)
        CHECK(std::filesystem::exists(p.exportResult()->packageRoot / f.filename()));

    // Not deployed yet: switching waits, and says to enable the mod in Vortex (not to install a zip).
    auto d = PostCompilation::check(p.session(), *p.compiledOutput(), r);
    CHECK(!d.blockers.empty());
    bool namesMod = false;
    for (const auto& bl : d.blockers)
        namesMod |= bl.find("enable the mod \"" + mod + "\" in Vortex") != std::string::npos &&
                    bl.find(".zip") == std::string::npos;
    CHECK(namesMod);
    const auto guide = PostCompilation::instructions(p.session(), r, d);
    CHECK(guide.find("already a mod in Vortex's staging folder: \"" + mod + "\"") != std::string::npos);
    CHECK(guide.find("Refresh") != std::string::npos);
    CHECK(guide.find("Install the package") == std::string::npos);
    // Older exports there are Vortex's mods: this app does not delete them.
    CHECK(!output::cleanupRefused(InstallKind::Vortex, p.outputLocation()).empty());

    // Deployed and Vortex closed: switched over as with the package.
    installOutputs(p, b.root);
    {
        FileTransaction tx("Apply to Game");
        auto plan = PostCompilation::planApply(tx, p.session(), *p.compiledOutput(), r, p.exportResult()->outputRoot,
                                               ApplyOptions{});
        CHECK(plan.check.blockers.empty());
        CHECK(plan.writesLoadOrder);
        CHECK(!plan.copiesZip);
    }

    // Back to the package: the next build still reads this export's records (FormIDs kept).
    auto cfg2 = b.cfg;
    cfg2.exportOptions.intoModManager = false;
    Pipeline p2(cfg2);
    p2.scan();
    CHECK_EQ(p2.session().buildRecordsDirectory, p.exportResult()->packageRoot);
    p2.analyse();
    CHECK(p2.compile());
    p2.exportOutputs();
    CHECK(!resultOf(p2).zipPath.empty()); // the package again, with its zip
    CHECK_EQ(slurp(p2.exportResult()->formMap), slurp(p.exportResult()->formMap));
}

// Exported straight into Vortex's staging folder, the app closed, the mod enabled and deployed in Vortex
// (which also ticks the outputs in plugins.txt): the reopened build switches over without any zip.
TEST(vortex_export_into_staging_applies_after_reopening_and_deploying)
{
    auto b = buildAndExport("vortex_into_staging_reopen");
    b.cfg.install.kind = InstallKind::Vortex;
    const auto staging = b.root / "Vortex" / "staging";
    std::filesystem::create_directories(staging);
    writeFile(staging / "__vortex_staging_folder", "");
    b.cfg.install.vortexStaging = staging;
    b.cfg.exportOptions.intoModManager = true;
    std::filesystem::path exported;
    std::vector<std::string> outputs;
    {
        Pipeline p(b.cfg);
        p.scan();
        p.analyse();
        CHECK(p.compile());
        p.exportOutputs();
        exported = p.exportResult()->packageRoot;
        CHECK(resultOf(p).zipPath.empty());
        installOutputs(p, b.root); // Vortex deploys the mod
        for (const auto& f : p.exportResult()->pluginFiles)
            outputs.push_back(pathToUtf8(f.filename()));
    }
    {
        std::string txt = slurp(b.root / "plugins.txt");
        for (const auto& o : outputs)
            txt += "*" + o + "\n";
        writeFile(b.root / "plugins.txt", txt);
    }
    std::filesystem::remove(b.cfg.databasePath);

    Pipeline q(b.cfg);
    q.scan();
    if (!q.restoredBuild()) {
        std::printf("    %s\n", q.restoreProblem().c_str());
        for (const auto& d : q.restoreDetails())
            std::printf("      %s\n", d.c_str());
    }
    const auto src = q.applySource();
    CHECK(src.restored);
    if (!src)
        return;
    CHECK_EQ(src.exported->packageRoot, exported);
    auto r = makeCompilationResult(q.session(), src.compiled, src.exported, src.validation);
    CHECK(r.zipPath.empty());
    FileTransaction tx("Apply to Game");
    auto plan = PostCompilation::planApply(tx, q.session(), *src.compiled, r, src.exported->outputRoot, ApplyOptions{});
    for (const auto& bl : plan.check.blockers)
        std::printf("    blocker: %s\n", bl.c_str());
    CHECK(plan.check.blockers.empty());
    CHECK(plan.writesLoadOrder);
    CHECK(!plan.copiesZip);
    CHECK(plan.zipProblem.empty());
}

TEST(into_mod_manager_without_its_folder_exports_the_package)
{
    auto b = buildAndExport("vortex_into_unknown");
    b.cfg.install.kind = InstallKind::Vortex; // no deployment and no staging folder set
    b.cfg.exportOptions.intoModManager = true;
    Pipeline p(b.cfg);
    p.scan();
    p.analyse();
    CHECK(p.compile());
    p.exportOutputs();
    CHECK(p.outputLocation().layout == output::Layout::Package);
    CHECK(!resultOf(p).zipPath.empty());
}

// Apply to Game changes plugins.txt only where the build needs it: every other line stays as it was, in its
// place. A plugin Vortex lists under its ghost file name ("ModB.esp.ghost") keeps its place in the next build.
TEST(load_order_files_keep_every_line_and_a_ghosted_plugin_keeps_its_place)
{
    namespace fs = std::filesystem;
    auto root = buildInstall("lo_inplace");
    auto data = root / "Game" / "Data";
    writePlugin(data / "ModI.esp", {"Fallout4.esm"}, {record("KYWD", 0x01000800, {zs("EDID", "ModI_Keyword")})});
    writeFile(root / "plugins.txt", "# Automatically generated by Vortex\r\n*ModA.esp\r\nModI.esp\r\n*ModB.esp\r\n"
                                    "Gone.esp\r\n*ModC.esp\r\n*Missing.esp\r\n");
    auto cfg = configFor(root);
    std::string expected;
    { // closed before ModB is renamed below: Windows cannot rename a file a build has open
        Pipeline p(cfg);
        p.scan();
        p.analyse();
        CHECK(p.compile());
        p.exportOutputs();
        installOutputs(p, root);
        const auto& s = p.session();
        const auto* c = p.compiledOutput();
        auto compiled = [&](const char* name) { return c->isCompiled(s.findPlugin(name)->index); };
        CHECK(compiled("ModB.esp")); // the plugin ghosted below
        std::vector<std::string> outputs;
        for (const auto& f : p.exportResult()->pluginFiles)
            outputs.push_back(pathToUtf8(f.filename()));

        expected = "# Automatically generated by Vortex\r\n";
        expected += std::string(compiled("ModA.esp") ? "" : "*") + "ModA.esp\r\nModI.esp\r\nModB.esp\r\nGone.esp\r\n";
        expected += std::string(compiled("ModC.esp") ? "" : "*") + "ModC.esp\r\n*Missing.esp\r\n";
        for (const auto& o : outputs)
            expected += "*" + o + "\r\n";
        CHECK_EQ(Exporter::proposedPluginsTxt(s, *c), expected);

        auto r = resultOf(p);
        {
            FileTransaction tx("Apply to Game");
            auto plan = PostCompilation::planApply(tx, s, *c, r, p.exportResult()->directory, false);
            CHECK(plan.check.blockers.empty());
            tx.apply();
        }
        CHECK_EQ(slurp(root / "plugins.txt"), expected);
    }

    // Vortex ghosts ModB (or Wrye Bash does) and lists it under the ghost file name, in its place.
    fs::rename(data / "ModB.esp", data / "ModB.esp.ghost");
    std::string ghosted = expected;
    ghosted.replace(ghosted.find("ModB.esp\r\n"), 10, "ModB.esp.ghost\r\n");
    writeFile(root / "plugins.txt", ghosted);
    const auto entries = parsePluginsTxt(ghosted);
    CHECK(std::any_of(entries.begin(), entries.end(),
                      [](const PluginListEntry& e) { return e.name == "ModB.esp" && e.ghostListed && !e.active; }));

    Pipeline q(cfg);
    q.scan();
    const auto& qs = q.session();
    const auto* b = qs.findPlugin("ModB.esp");
    CHECK(b && b->ghosted && b->reactivated);
    auto position = [&](const char* name) {
        const auto* pl = qs.findPlugin(name);
        return std::find(qs.loadOrder.begin(), qs.loadOrder.end(), pl->index) - qs.loadOrder.begin();
    };
    CHECK(position("ModA.esp") < position("ModB.esp")); // in its place: before ModC, which edits the same pistol
    CHECK(position("ModB.esp") < position("ModC.esp"));
    q.analyse();
    CHECK(q.compile());
    q.exportOutputs();
    // Still compiled: the line stays as Vortex wrote it.
    CHECK(Exporter::proposedPluginsTxt(qs, *q.compiledOutput()).find("\r\nModB.esp.ghost\r\nGone.esp\r\n") !=
          std::string::npos);
}

// The load order changed after the scan (a re-sort, a plugin switched on): Apply to Game would write the scanned
// one back, so it waits for a scan instead. Its own changes (compiled plugins off, outputs on) do not count.
TEST(apply_waits_for_a_scan_when_the_load_order_changed_since)
{
    auto root = buildInstall("lo_changed");
    auto data = root / "Game" / "Data";
    writePlugin(data / "ModI.esp", {"Fallout4.esm"}, {record("KYWD", 0x01000800, {zs("EDID", "ModI_Keyword")})});
    writeFile(root / "plugins.txt", "*ModA.esp\n*ModB.esp\n*ModC.esp\nModI.esp\n");
    auto cfg = configFor(root);
    Pipeline p(cfg);
    p.scan();
    p.analyse();
    CHECK(p.compile());
    p.exportOutputs();
    installOutputs(p, root);
    auto r = resultOf(p);
    auto blockers = [&] {
        FileTransaction tx("Apply to Game");
        return PostCompilation::planApply(tx, p.session(), *p.compiledOutput(), r, p.exportResult()->directory, false)
            .check.blockers;
    };
    auto changedSince = [&] {
        for (const auto& b : blockers())
            if (b.find("Your load order changed since the scan") != std::string::npos)
                return b;
        return std::string();
    };
    CHECK(changedSince().empty());
    // The user switches ModI on.
    writeFile(root / "plugins.txt", "*ModA.esp\n*ModB.esp\n*ModC.esp\n*ModI.esp\n");
    auto why = changedSince();
    CHECK(why.find("plugins.txt: modi.esp enabled") != std::string::npos);
    // LOOT moves ModC first.
    writeFile(root / "plugins.txt", "*ModC.esp\n*ModA.esp\n*ModB.esp\nModI.esp\n");
    CHECK(changedSince().find("moved") != std::string::npos);
    // Back as scanned, but switched over by hand (compiled plugins off, the outputs on): Apply's own changes.
    std::string switched;
    for (const char* n : {"ModA.esp", "ModB.esp", "ModC.esp"})
        switched += std::string(p.compiledOutput()->isCompiled(p.session().findPlugin(n)->index) ? "" : "*") + n + "\n";
    switched += "ModI.esp\n";
    for (const auto& f : p.exportResult()->pluginFiles)
        switched += "*" + pathToUtf8(f.filename()) + "\n";
    writeFile(root / "plugins.txt", switched);
    CHECK(changedSince().empty());
    // After a new scan the user's change is the load order Apply keeps.
    writeFile(root / "plugins.txt", "*ModA.esp\n*ModB.esp\n*ModC.esp\n*ModI.esp\n");
    Pipeline q(cfg);
    q.scan();
    q.analyse();
    CHECK(q.compile());
    q.exportOutputs();
    installOutputs(q, root);
    auto rq = resultOf(q);
    FileTransaction tx("Apply to Game");
    auto plan = PostCompilation::planApply(tx, q.session(), *q.compiledOutput(), rq, q.exportResult()->directory, false);
    CHECK(plan.check.blockers.empty());
    tx.apply();
    // ModI, switched on by the user, is in the build now: Apply switches it off like every compiled plugin.
    CHECK(q.compiledOutput()->isCompiled(q.session().findPlugin("ModI.esp")->index));
    CHECK(slurp(root / "plugins.txt").find("*ModC.esp\nModI.esp\n") != std::string::npos);
}

// A plugin a build compiled and switched off is switched back on when a later build no longer compiles it,
// unless the user keeps it switched off.
TEST(a_plugin_kept_switched_off_stays_off_after_a_rebuild)
{
    auto root = buildInstall("lo_keepoff");
    auto data = root / "Game" / "Data";
    writePlugin(data / "ModI.esp", {"Fallout4.esm"}, {record("KYWD", 0x01000800, {zs("EDID", "ModI_Keyword")})});
    writeFile(root / "plugins.txt", "*ModA.esp\n*ModB.esp\n*ModC.esp\n*ModI.esp\n");
    auto cfg = configFor(root);
    // The package's Data folder installed, as the mod manager does: the outputs and the build's own records.
    auto install = [&](const Pipeline& p) {
        for (const auto& e : std::filesystem::directory_iterator(p.exportResult()->directory))
            if (e.is_regular_file())
                std::filesystem::copy_file(e.path(), data / e.path().filename(),
                                           std::filesystem::copy_options::overwrite_existing);
    };
    auto buildAndApply = [&](const PipelineConfig& config, bool expectBlocked = false) {
        Pipeline p(config);
        p.scan();
        p.analyse();
        CHECK(p.compile());
        p.exportOutputs();
        install(p);
        auto r = resultOf(p);
        FileTransaction tx("Apply to Game");
        auto plan = PostCompilation::planApply(tx, p.session(), *p.compiledOutput(), r, p.exportResult()->directory,
                                               false);
        CHECK_EQ(plan.check.blockers.empty(), !expectBlocked);
        if (plan.check.blockers.empty())
            tx.apply();
        return p.compiledOutput()->isCompiled(p.session().findPlugin("ModI.esp")->index);
    };
    CHECK(buildAndApply(cfg)); // ModI compiles and is switched off
    CHECK(slurp(root / "plugins.txt").find("\nModI.esp\n") != std::string::npos);

    // Excluded from the next build: it stays in the load order, so Apply switches it back on.
    auto excluded = cfg;
    excluded.analysis.excludedPlugins = {"ModI.esp"};
    {
        Pipeline p(excluded);
        p.scan();
        CHECK(p.session().findPlugin("ModI.esp")->reactivated);
        // Kept switched off after this scan: the build in hand was made with it, so Apply waits for a rebuild.
        p.session().install.config.keepSwitchedOff = {"ModI.esp"};
        p.analyse();
        CHECK(p.compile());
        p.exportOutputs(); // not installed: the game stays on the build in use
        auto r = resultOf(p);
        FileTransaction tx("Apply to Game");
        auto plan = PostCompilation::planApply(tx, p.session(), *p.compiledOutput(), r, p.exportResult()->directory,
                                               false);
        bool waits = false;
        for (const auto& b : plan.check.blockers)
            waits = waits || b.find("ModI.esp is set to stay switched off") != std::string::npos;
        CHECK(waits);
    }
    CHECK(!buildAndApply(excluded));
    CHECK(slurp(root / "plugins.txt").find("*ModI.esp\n") != std::string::npos);

    // Switch it off again by building with it once more, then keep it off: the next build leaves it off.
    CHECK(buildAndApply(cfg));
    auto keptOff = excluded;
    keptOff.install.keepSwitchedOff = {"ModI.esp"};
    {
        Pipeline p(keptOff);
        p.scan();
        const auto* m = p.session().findPlugin("ModI.esp");
        CHECK(!m->active && !m->reactivated);
    }
    CHECK(!buildAndApply(keptOff));
    const auto txt = slurp(root / "plugins.txt");
    CHECK(txt.find("\nModI.esp\n") != std::string::npos);
    CHECK(txt.find("*ModI.esp") == std::string::npos);
}

TEST(plugin_sources_choose_what_a_build_reads)
{
    auto root = buildInstall("lo_sources");
    auto data = root / "Game" / "Data";
    writePlugin(data / "ModI.esp", {"Fallout4.esm"}, {record("KYWD", 0x01000800, {zs("EDID", "ModI_Keyword")})});
    writePlugin(data / "ModJ.esp", {"Fallout4.esm"}, {record("KYWD", 0x01000800, {zs("EDID", "ModJ_Keyword")})});
    writeFile(root / "plugins.txt", "*ModA.esp\n*ModB.esp\n*ModC.esp\n*ModI.esp\n");
    auto cfg = configFor(root);
    {
        Pipeline p(cfg);
        p.scan();
        p.analyse();
        CHECK(p.compile());
        p.exportOutputs();
        CHECK(p.compiledOutput()->isCompiled(p.session().findPlugin("ModI.esp")->index));
        for (const auto& e : std::filesystem::directory_iterator(p.exportResult()->directory))
            if (e.is_regular_file())
                std::filesystem::copy_file(e.path(), data / e.path().filename(),
                                           std::filesystem::copy_options::overwrite_existing);
        auto r = resultOf(p);
        FileTransaction tx("Apply to Game");
        auto plan = PostCompilation::planApply(tx, p.session(), *p.compiledOutput(), r, p.exportResult()->directory,
                                               false);
        CHECK(plan.check.blockers.empty());
        tx.apply();
    }
    // ModI is switched off by the build; ModJ, a new mod, is listed but not enabled.
    writeFile(root / "plugins.txt", slurp(root / "plugins.txt") + "ModJ.esp\n");
    auto scanWith = [&](PluginSources sources, auto&& check) {
        auto c = cfg;
        c.install.sources = sources;
        Pipeline p(c);
        p.scan();
        check(p.session());
    };
    scanWith(PluginSources::EnabledAndCompiled, [](const Session& s) {
        CHECK(s.findPlugin("ModI.esp")->active && s.findPlugin("ModI.esp")->reactivated);
        CHECK(!s.findPlugin("ModJ.esp")->active);
    });
    scanWith(PluginSources::AllListed, [](const Session& s) {
        CHECK(s.findPlugin("ModI.esp")->active && s.findPlugin("ModI.esp")->reactivated);
        CHECK(s.findPlugin("ModJ.esp")->active && s.findPlugin("ModJ.esp")->includedOff);
    });
    scanWith(PluginSources::EnabledOnly, [](const Session& s) {
        CHECK(!s.findPlugin("ModI.esp")->active && !s.findPlugin("ModJ.esp")->active);
        const auto left = PluginScanner::compiledAndSwitchedOff(s);
        CHECK(std::find(left.begin(), left.end(), "ModI.esp") != left.end());
        CHECK(std::find(left.begin(), left.end(), "ModJ.esp") == left.end());
        for (const auto& name : left)
            CHECK(!s.findPlugin(name)->active);
    });

    // The preview shown before a build counts the same, without scanning.
    {
        Pipeline p(cfg);
        const auto preview = p.previewBuild();
        auto has = [](const std::vector<std::string>& v, const char* n) {
            return std::find(v.begin(), v.end(), n) != v.end();
        };
        CHECK(preview.hasBuild);
        CHECK(has(preview.compiledOff, "ModI.esp"));
        CHECK(has(preview.switchedOff, "ModJ.esp") && has(preview.newSinceBuild, "ModJ.esp"));
        CHECK(!has(preview.enabled, "ModI.esp") && !has(preview.enabled, "ModJ.esp"));
        CHECK(!has(preview.switchedOff, "ModI.esp"));
        CHECK(preview.newestSave.empty()); // the fixture has no saves
        CHECK(!p.scanned());
    }
    // What saves made with the last build lose of each plugin that returns: its records in that build.
    {
        Pipeline p(cfg);
        p.scan();
        const auto& counts = p.previousRecordsBySource();
        CHECK(counts.count("modi.esp") && counts.at("modi.esp") == 1);
        CHECK(!counts.count("modj.esp"));
        CHECK(&p.previousRecordsBySource() == &counts); // read once while the file is unchanged
    }

    // An Update Build keeps the previous FormIDs; a Full Rebuild assigns them anew and empties the cache.
    {
        Pipeline p(cfg);
        p.scan();
        p.analyse();
        CHECK(p.compile());
        CHECK(!p.config().compile.previousFormMap.empty());
    }
    auto full = cfg;
    full.fullRebuild = true;
    Pipeline p(full);
    p.scan();
    p.analyse();
    CHECK(p.compile());
    CHECK(p.config().compile.previousFormMap.empty());
    CHECK(p.session().findPlugin("ModI.esp")->reactivated); // still a source
    CHECK(p.compiledOutput()->isCompiled(p.session().findPlugin("ModI.esp")->index));
}
