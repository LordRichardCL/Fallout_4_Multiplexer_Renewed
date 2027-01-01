// Pipeline tests: provenance, conflict reports, patch plans, cell checks, decisions and load tiers.

#include "PipelineFixtures.hpp"

#include "diagnostics/PapyrusLog.hpp"
#include "engine/MediumPlugins.hpp"
#include "Test.hpp"
#include <algorithm>
#include "assets/AssetPreview.hpp"
#include "engine/PrevisCheck.hpp"
#include "engine/RedundantPlugins.hpp"
#include "engine/PluginSwitch.hpp"
#include "engine/MovedCells.hpp"
#include "diagnostics/SaveGame.hpp"
#include "engine/ValidationActions.hpp"

using namespace fo4mx;
using namespace fo4mx::fixtures;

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

// Medium plugins (MediumMasters.dll, an optional mod for 1.10.163): they share the last full slot, so a load order
// of more than 254 full and medium plugins fits, and the full plugins after them get lower numbers.
TEST(medium_plugins_are_counted_and_numbered_as_the_game_does)
{
    auto root = buildInstall("mediumslots");
    auto data = root / "Game" / "Data";
    auto cfg = configFor(root);
    std::string list = "*ModA.esp\n*ModB.esp\n*ModC.esp\n";
    auto add = [&](const std::string& name, uint32_t flags, uint32_t id = 0x01000800) {
        writePlugin(data / name, {"Fallout4.esm"}, {record("KYWD", id, {zs("EDID", name + "W")})}, flags);
        list += "*" + name + "\n";
        cfg.analysis.excludedPlugins.push_back(name);
    };
    add("Med00.esp", 0x400, 0x0100ABCD);
    add("Med01.esp", 0x400);
    add("LightMed.esp", 0x600); // both flags: light
    for (int i = 0; i < 245; ++i)
        add("Full" + std::to_string(i) + ".esp", 0);
    for (int i = 2; i < 12; ++i)
        add("Med" + std::string(i < 10 ? "0" : "") + std::to_string(i) + ".esp", 0x400);
    add("Last.esp", 0);
    writeFile(root / "plugins.txt", list);
    const auto dll = data / "F4SE" / "Plugins" / "MediumMasters.dll";
    auto loadOrderIssue = [](const Pipeline& p) -> std::string {
        std::string all;
        for (const auto& i : p.validation()->issues)
            if (i.category == "Load Order")
                all += (i.severity == Severity::Error ? "E:" : "W:") + i.message + "\n";
        return all;
    };
    { // Without the DLL they are ordinary full plugins, as before, and the app says so.
        Pipeline p(cfg);
        p.scan();
        const auto& s = p.session();
        CHECK(!s.medium.installed && s.mediumAsFull.size() == 12);
        CHECK_EQ(s.findPlugin("Med00.esp")->kind, PluginKind::ESP);
        CHECK_EQ(slotsNow(s).medium, size_t(0));
        p.analyse();
        p.compile();
        const auto issue = loadOrderIssue(p);
        CHECK(issue.find("E:") != std::string::npos && issue.find("at most 254") != std::string::npos);
        CHECK(issue.find("12 plugins are marked medium but load as full plugins: MediumMasters.dll is not installed") !=
              std::string::npos);
    }
    writeFile(dll, "MZ");
    Pipeline p(cfg);
    p.scan();
    const auto& s = p.session();
    CHECK(s.medium.installed && s.medium.works && s.mediumAsFull.empty());
    CHECK_EQ(s.findPlugin("Med00.esp")->loadOrderHex, std::string("FD 00"));
    CHECK_EQ(s.findPlugin("Med11.esp")->loadOrderHex, std::string("FD 0B"));
    CHECK_EQ(s.findPlugin("Med01.esp")->kind, PluginKind::MediumESP);
    CHECK_EQ(s.findPlugin("LightMed.esp")->kind, PluginKind::LightESP);
    CHECK_EQ(s.loadOrderFormId({s.findPlugin("Med00.esp")->index, 0xABCD}), std::string("FD00ABCD"));
    const auto now = slotsNow(s);
    CHECK_EQ(now.medium, size_t(12));
    CHECK_EQ(now.full + now.light + now.medium, s.loadOrder.size());
    CHECK_EQ(now.fullLimit(), size_t(253));
    // The plugin after the medium ones: its number leaves them out.
    const auto lo = diagnostics::runtimeLoadOrder(s);
    const auto& last = *s.findPlugin("Last.esp");
    CHECK(lo.medium.size() == 12 && lo.full.size() == now.full && lo.full.back() == "Last.esp");
    CHECK_EQ(s.loadOrderFormId({last.index, 0x800}).substr(0, 2), last.loadOrderHex);
    CHECK_EQ(lo.resolve(0xFD0B0800).first, std::string("Med11.esp"));
    CHECK_EQ(lo.resolve(0xFD00ABCD).second, 0xABCDu);
    CHECK(lo.resolve(0xFD0C0800).first.empty());
    CHECK_EQ(lo.resolve(static_cast<uint32_t>((now.full - 1) << 24) | 0x800).first, std::string("Last.esp"));
    const auto sum = summarisePlugins(s);
    CHECK(sum.ineligible.medium + sum.eligible.medium == 12 && sum.ineligible.other == 0);
    p.analyse();
    CHECK(p.compile());
    const auto after = slotsAfter(s, *p.compiledOutput());
    CHECK(after.medium == 12 && after.full <= 253 && !after.overLimit());
    CHECK(loadOrderIssue(p).find("E:") == std::string::npos); // 261 full and medium together: fits
    CHECK_EQ(p.validation()->errors, uint64_t(0));
    const auto result = p.exportOutputs();
    CHECK(!result.pluginFiles.empty());
    const auto d = PostCompilation::check(
        s, *p.compiledOutput(),
        makeCompilationResult(s, p.compiledOutput(), p.exportResult() ? &*p.exportResult() : nullptr, p.validation()));
    CHECK(d.mediumPluginsAfter == 12 && d.fullPluginsAfter == after.full && d.fullLimit() == 253);
    // For another game version the DLL does nothing, and a plugin whose records go past FFFF is not medium.
    Session other(s.defs);
    other.install = s.install;
    other.vfs = s.vfs;
    other.plugins = s.plugins;
    other.loadOrder = s.loadOrder;
    other.plugins[s.findPlugin("Med01.esp")->index].header.nextObjectId = 0x10001;
    markMediumPlugins(other);
    CHECK_EQ(other.mediumAsFull.size(), size_t(1));
    CHECK(mediumWarning(other).find("next object ID is above 010000") != std::string::npos);
    other.install.gameVersion = "1.11.240.0";
    markMediumPlugins(other);
    CHECK(other.medium.installed && !other.medium.works && other.mediumAsFull.size() == 12);
    CHECK(mediumWarning(other).find("1.10.163 only, and the game is 1.11.240.0") != std::string::npos);
}

// A medium plugin compiles like any other: its records get new FormIDs, also those below 0800, which the mod's
// script makes possible; a plugin that stays and is medium is named by its own FormIDs.
TEST(medium_plugins_compile_and_serve_as_masters)
{
    auto root = buildInstall("mediumcompile");
    auto data = root / "Game" / "Data";
    writeFile(data / "F4SE" / "Plugins" / "MediumMasters.dll", "MZ");
    writePlugin(data / "MedStays.esm", {"Fallout4.esm"}, {record("KYWD", 0x0100FFFE, {zs("EDID", "StaysWord")})}, ESM | 0x400);
    writePlugin(data / "Med.esp", {"Fallout4.esm", "MedStays.esm"},
                {record("KYWD", 0x02000005, {zs("EDID", "LowWord")}),
                 record("FLST", 0x0200FFFF, {zs("EDID", "MedList"), u32("LNAM", 0x02000005), u32("LNAM", 0x0100FFFE)})}, 0x400);
    writeFile(root / "plugins.txt", "*MedStays.esm\n*ModA.esp\n*ModB.esp\n*ModC.esp\n*Med.esp\n");
    auto cfg = configFor(root);
    cfg.analysis.excludedPlugins = {"MedStays.esm"};
    Pipeline p(cfg);
    p.scan();
    CHECK_EQ(p.session().findPlugin("MedStays.esm")->kind, PluginKind::MediumESM);
    p.analyse();
    CHECK_EQ(p.session().findPlugin("Med.esp")->eligibility, Eligibility::Eligible);
    CHECK(p.compile());
    CHECK_EQ(p.validation()->errors, uint64_t(0));
    const auto result = p.exportOutputs();
    OutputSet out(result.pluginFiles);
    const OutputSet::Rec* listRec = nullptr;
    for (const auto& r : out.records)
        if (r.record.editorId() == "MedList")
            listRec = &r;
    CHECK(listRec != nullptr);
    if (listRec) {
        std::vector<std::pair<std::string, uint32_t>> named;
        for (const auto& sr : listRec->record.subrecords)
            if (sr.signature == Signature("LNAM"))
                named.push_back(out.resolve(*listRec, *sr.as<uint32_t>()));
        CHECK_EQ(named.size(), size_t(2));
        CHECK_EQ(named[0].first, listRec->plugin); // the low word, in the output under a new FormID
        CHECK(named[0].second >= 0x800);
        CHECK(named[1] == std::make_pair(std::string("MedStays.esm"), 0xFFFEu));
    }
    for (const auto& f : result.pluginFiles) // the outputs are ordinary plugins
        CHECK(!PluginFile::load(f).header().isMediumFlagged());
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

// What meshes name inside them comes back from the build cache while the mesh file is unchanged, and the asset
// trace's table is kept while its rows are; a changed mesh is read again and the table written again.
TEST(asset_trace_reuses_mesh_contents_and_keeps_its_table)
{
    auto root = buildInstall("assetcontents");
    const auto mesh = root / "Game" / "Data" / "meshes" / "weapons" / "missing.nif";
    writeBytes(mesh, nifNaming({"Materials\\Weapons\\Gun.bgsm", "Textures\\Weapons\\Gun_d.dds"}));
    auto traced = [](const Pipeline& p, const std::string& path) {
        return std::any_of(p.assetTrace().assets.begin(), p.assetTrace().assets.end(),
                           [&](const TracedAsset& a) { return a.path == path; });
    };
    const auto cfg = configFor(root);
    // Reports of an earlier stopped build: a compilation that passes removes them.
    const auto stopped = Pipeline::stoppedReportsDirectory(cfg);
    writeFile(stopped / "Multiplexer Report.txt", "old");
    {
        Pipeline p(cfg);
        p.scan();
        p.analyse();
        CHECK(p.compile());
        CHECK(!std::filesystem::exists(stopped));
        CHECK(traced(p, "materials\\weapons\\gun.bgsm"));
        CHECK(traced(p, "textures\\weapons\\gun_d.dds"));
        CHECK(p.cache() && p.cache()->assets.misses.load() >= 1);
        CHECK_EQ(p.cache()->assets.hits.load(), uint64_t(0));
        // A row the writer would not write: it survives only while the table is kept.
        p.database()->exec("INSERT INTO RecordAssets(output_plugin, form_id, asset_path, role, found, needs_registration) "
                           "VALUES('marker', '0', 'marker', 'Mesh', 0, 0)");
    }
    auto markers = [](Pipeline& p) {
        return *p.database()->scalar("SELECT COUNT(*) FROM RecordAssets WHERE output_plugin = 'marker'");
    };
    {
        Pipeline p(cfg);
        p.scan();
        p.analyse();
        CHECK(p.compile());
        CHECK(traced(p, "textures\\weapons\\gun_d.dds"));
        CHECK(p.cache()->assets.hits.load() >= 1);
        CHECK_EQ(p.cache()->assets.misses.load(), uint64_t(0));
        CHECK_EQ(markers(p), int64_t(1)); // table kept
    }
    writeBytes(mesh, nifNaming({"Materials\\Weapons\\Gun.bgsm", "Textures\\Weapons\\Gun_new_d.dds"}));
    {
        Pipeline p(cfg);
        p.scan();
        p.analyse();
        CHECK(p.compile());
        CHECK(traced(p, "textures\\weapons\\gun_new_d.dds"));
        CHECK(!traced(p, "textures\\weapons\\gun_d.dds"));
        CHECK(p.cache()->assets.misses.load() >= 1);
        CHECK_EQ(markers(p), int64_t(0)); // written again
    }
    // A mesh that cannot be read this time is not remembered as naming nothing.
    writeBytes(mesh, nifNaming({"Materials\\Weapons\\Gun.bgsm", "Textures\\Weapons\\Gun_third_d.dds"}));
    auto kept = [&] { return *db::Database(BuildCache::defaultPathFor(cfg.databasePath)).scalar("SELECT COUNT(*) FROM assets"); };
    const auto before = kept();
    {
        Pipeline p(cfg);
        p.scan();
        std::filesystem::remove(mesh);
        p.analyse();
        CHECK(p.compile());
        CHECK(!traced(p, "textures\\weapons\\gun_third_d.dds"));
        CHECK(p.cache()->assets.misses.load() >= 1);
    }
    CHECK_EQ(kept(), before);
}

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
                a.text.find("1 of 1 meshes found, 1 of 1 read name the cell's FormID") !=
                    std::string::npos;
            if (!n)
                std::printf("ModN: %s\n", a.text.c_str());
        }
        if (plugin == "ModQ.esp")
            q = !a.movable && a.text.find("1 of the meshes XCRI names is not installed") != std::string::npos;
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

// Stage PC2 (Move precombined new cells): ModN's interior cell compiles; its mesh is copied under the output's
// name and the cell's new FormID with the FormID inside renamed, and its previs file translated next to it.
// ModQ's mesh is not installed, so ModQ stays as before. Exported, the copies are listed with their hash.
TEST(new_interior_cells_move_their_precombines_when_asked)
{
    auto teleport = [](uint32_t door) {
        std::vector<uint8_t> x(36, 0);
        storeLE<uint32_t>(x.data(), door);
        return x;
    };
    auto root = buildInstall("pc2");
    auto data = root / "Game" / "Data";
    std::vector<uint8_t> xcri(8 + 4, 0);
    storeLE<uint32_t>(xcri.data(), 1);
    storeLE<uint32_t>(xcri.data() + 8, 0x1234ABCD);
    writePlugin(data / "ModN.esp", {"Fallout4.esm"},
                {record("CELL", 0x01000801, {zs("EDID", "ModNCell"), raw("XCRI", xcri)}),
                 record("REFR", 0x01000803, {zs("EDID", "DoorInside"), u32("NAME", 0x800), raw("XTEL", teleport(0x01000805))}),
                 record("CELL", 0x01000804, {zs("EDID", "ModNPorch")}),
                 record("REFR", 0x01000805, {zs("EDID", "DoorOutside"), u32("NAME", 0x800), raw("XTEL", teleport(0x01000803))}),
                 record("KYWD", 0x01000802, {zs("EDID", "ModNWord")})});
    writePlugin(data / "ModQ.esp", {"Fallout4.esm"}, {record("CELL", 0x01000801, {zs("EDID", "ModQCell"), raw("XCRI", xcri)})});
    // ModR's cell has precombine data but names no mesh and has no previs file: nothing to copy, and it compiles.
    writePlugin(data / "ModR.esp", {"Fallout4.esm"},
                {record("CELL", 0x01000801, {zs("EDID", "ModRCell"), raw("PCMB", {1, 2, 0, 0})})});
    // ModS's mesh names the cell only in a material's path, which keeps its name: not understood, so it stays, and
    // the check says so before anything is moved.
    writePlugin(data / "ModS.esp", {"Fallout4.esm"}, {record("CELL", 0x01000801, {zs("EDID", "ModSCell"), raw("XCRI", xcri)})});
    std::filesystem::create_directories(data / "Meshes" / "Precombined" / "ModS.esp");
    writeBytes(data / "Meshes" / "Precombined" / "ModS.esp" / "00000801_1234ABCD_OC.nif",
               nifNaming({"Root", "Materials\\00000801.bgsm"}));
    const auto dir = data / "Meshes" / "Precombined" / "ModN.esp";
    std::filesystem::create_directories(dir);
    writeBytes(dir / "00000801_1234ABCD_OC.nif", nifNaming({"00000801_1234ABCD_OC", "Materials\\Rock.bgsm"}));
    writeBytes(dir / "00000801_Physics.nif", nifNaming({"00000801_Physics"})); // one per cell, not per mesh
    std::vector<uint8_t> uvd(0x150 + 4, 0);
    storeLE<uint32_t>(uvd.data(), 0xD6000012);
    storeLE<uint32_t>(uvd.data() + 0x08, uint32_t(uvd.size()));
    storeLE<uint32_t>(uvd.data() + 0x40, 1);
    storeLE<uint32_t>(uvd.data() + 0x50, 0x150);
    storeLE<uint32_t>(uvd.data() + 0x150, 0x01000802);
    std::filesystem::create_directories(data / "Vis" / "ModN.esp");
    writeBytes(data / "Vis" / "ModN.esp" / "00000801.uvd", uvd);
    writeFile(root / "plugins.txt", "*ModA.esp\n*ModB.esp\n*ModC.esp\n*ModN.esp\n*ModQ.esp\n*ModR.esp\n*ModS.esp\n");
    auto cfg = configFor(root);
    cfg.compile.movePrecombinedCells = true;
    Pipeline p(cfg);
    p.scan();
    p.analyse();
    CHECK(p.compile());
    const auto& s = p.session();
    CHECK(s.autoRetained.count("modn.esp") == 0);
    CHECK(s.autoRetained.count("modq.esp") == 1);
    const auto* out = p.compiledOutput();
    CHECK(out->isCompiled(s.findPlugin("ModN.esp")->index));
    CHECK(out->isCompiled(s.findPlugin("ModR.esp")->index));
    CHECK(!out->isCompiled(s.findPlugin("ModS.esp")->index));
    const auto checkedS = s.newCellChecks.find(FormKey{s.findPlugin("ModS.esp")->index, 0x801});
    CHECK(checkedS != s.newCellChecks.end() && !checkedS->second.movable);
    CHECK_EQ(out->precombinedFiles.size(), size_t(3));
    if (out->precombinedFiles.size() != 3)
        return;
    const auto cellIt = out->indexByKey.find(FormKey{s.findPlugin("ModN.esp")->index, 0x801});
    CHECK(cellIt != out->indexByKey.end());
    if (cellIt == out->indexByKey.end())
        return;
    const auto& cell = out->records[cellIt->second];
    char id[16];
    std::snprintf(id, sizeof id, "%08x", cell.objectId & 0xFFFFFFu);
    const std::string outName = toLower(out->outputName(cell.output));
    const auto& mesh = out->precombinedFiles[0];
    CHECK_EQ(mesh.kind, std::string("mesh"));
    CHECK_EQ(mesh.path, "meshes\\precombined\\" + outName + "\\" + std::string(id) + "_1234abcd_oc.nif");
    CHECK(mesh.bytes.empty()); // made again when written: the meshes of many cells do not fit in memory
    const auto meshBytes = fo4mx::precombinedCopyBytes(s, mesh);
    CHECK_EQ(uint64_t(meshBytes.size()), mesh.size);
    const auto info = preview::readNifInfo(meshBytes);
    CHECK(info && !info->strings.empty() && toLower(info->strings[0]) == std::string(id) + "_1234abcd_oc");
    // The physics mesh, under the name the game asks for: <cell>_Physics.nif. Without it nothing combined in the
    // cell has collision.
    const auto& physics = out->precombinedFiles[1];
    CHECK_EQ(physics.kind, std::string("physics"));
    CHECK_EQ(physics.path, "meshes\\precombined\\" + outName + "\\" + std::string(id) + "_physics.nif");
    const auto physicsInfo = preview::readNifInfo(fo4mx::precombinedCopyBytes(s, physics));
    CHECK(physicsInfo && !physicsInfo->strings.empty() && toLower(physicsInfo->strings[0]) == std::string(id) + "_physics");
    const auto& vis = out->precombinedFiles[2];
    CHECK_EQ(vis.kind, std::string("previs"));
    CHECK_EQ(vis.path, "vis\\" + outName + "\\" + std::string(id) + ".uvd");
    bool ok = true;
    const uint32_t word = out->translate(s, FormKey{s.findPlugin("ModN.esp")->index, 0x802}, cell.output, &ok);
    CHECK(ok);
    CHECK_EQ(loadLE<uint32_t>(vis.bytes.data() + 0x150), word);
    bool moved = false;
    for (const auto& i : out->issues)
        moved |= i.category == "Precombined Cell Moved" && i.message.find("ModNCell") != std::string::npos;
    CHECK(moved);

    auto result = p.exportOutputs();
    CHECK_EQ(result.precombinedFiles, size_t(3));
    std::string relMesh = mesh.path;
    std::replace(relMesh.begin(), relMesh.end(), '\\', '/');
    CHECK(std::filesystem::exists(result.directory / relMesh));
    CHECK(std::filesystem::exists(result.directory / "Multiplexer_Precombined.tsv"));
    // The list to walk through: read back from the export, with the way in.
    const auto walk = fo4mx::readMovedCells(result.directory);
    CHECK_EQ(walk.size(), size_t(2)); // ModR's too, with no files
    if (!walk.empty()) {
        CHECK_EQ(walk[0].command(), std::string("coc ModNCell"));
        CHECK_EQ(walk[0].plugin, std::string("ModN.esp"));
        CHECK_EQ(walk[0].meshes, size_t(1));
        CHECK(walk[0].previs);
        CHECK(walk[0].doorsIn == std::vector<std::string>{"ModNPorch"});
        const auto text = fo4mx::formatMovedCells(walk, {{fo4mx::cellKey(walk[0]), "problem"}});
        CHECK(text.find("2 cells moved: 0 looked right, 1 had a problem") != std::string::npos);
    }
}

// A precombined mesh's FormID renamed in its string table only, keeping its case; a mesh not naming it refused.
TEST(precombined_mesh_rename_keeps_size_and_case)
{
    auto nif = nifNaming({"0001ABCD_1234ABCD_OC", "Materials\\0001abcd.bgsm"});
    const auto size = nif.size();
    std::string problem;
    CHECK(renameNifCellId(nif, "0001abcd", "00000f2a", problem));
    CHECK_EQ(nif.size(), size);
    const auto info = preview::readNifInfo(nif);
    CHECK(info && info->strings[0] == "00000F2A_1234ABCD_OC");
    CHECK(info && info->strings[1] == "Materials\\0001abcd.bgsm"); // a file: keeps its name
    auto other = nifNaming({"Something"});
    CHECK(!renameNifCellId(other, "0001abcd", "00000f2a", problem));
    CHECK(problem.find("no string") != std::string::npos);
    std::vector<uint8_t> junk(64, 1);
    CHECK(!renameNifCellId(junk, "0001abcd", "00000f2a", problem));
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
    // A 0.7 Load Monitor edition runs instead of the current one: a note.
    writeFile(root / "Game" / "Data" / "F4SE" / "Plugins" / "MultiplexerLoadMonitorMemory.dll", "dll");
    Pipeline p(cfg);
    p.scan();
    p.analyse();
    CHECK(p.compile());
    const auto text = p.readiness({}).format();
    CHECK(text.find("OK    Crash logger") != std::string::npos);
    CHECK(text.find("NOTE  Load Monitor: An old edition is installed: MultiplexerLoadMonitorMemory.dll") !=
          std::string::npos);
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
        if (i == 6) // made with medium plugins: their list is beside it
            writeFile(saves / "Save6_Player.fos.mm", "MediumMasters 2");
    }
    writeFile(saves / "notes.txt", "not a save");

    auto plan = sb::plan(saves, backups);
    CHECK_EQ(plan.saves, size_t(5)); // the newest five: 7..3
    CHECK_EQ(plan.files.size(), size_t(9)); // and the co-saves of 7, 5, 3, and the medium plugins of 6
    CHECK(plan.files.front().filename() == "Save7_Player.fos");
    CHECK(plan.summary().find("5 newest save(s)") != std::string::npos);
    auto r = sb::run(plan, backups, sb::kKept, 1700000000);
    CHECK(std::filesystem::is_directory(r.folder));
    CHECK(pathToUtf8(r.folder.filename()).rfind(sb::kPrefix, 0) == 0);
    CHECK(std::filesystem::is_regular_file(r.folder / "Save7_Player.f4se"));
    CHECK(std::filesystem::is_regular_file(r.folder / "Save6_Player.fos.mm"));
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

// A mod's cell without a precombine date: the game drops the cell's precombined meshes, so that the mod's changes
// show, only when the last plugin holding the cell is a plain ESP. With load tiers its references may go to an
// ESM-flagged output, but the cell is written in a plain ESP output too, which loads last.
TEST(load_tiers_keep_undated_cells_last_in_a_plain_esp_output)
{
    auto root = tempDir("loadtiers3");
    auto data = root / "Game" / "Data";
    std::filesystem::create_directories(data);
    std::filesystem::create_directories(root / "ini");
    std::vector<uint8_t> xcri(8 + 4, 0);
    storeLE<uint32_t>(xcri.data(), 1);
    storeLE<uint32_t>(xcri.data() + 8, 0x1234ABCD);
    auto cell = [&](uint32_t id, const char* edid, bool combined, bool dated) {
        std::vector<Subrecord> subs{zs("EDID", edid)};
        if (combined)
            subs.push_back(raw("XCRI", xcri));
        if (dated)
            subs.push_back(raw("PCMB", {0x21, 0x43, 0, 0}));
        return record("CELL", id, subs);
    };
    writePlugin(data / "Fallout4.esm", {},
                {record("STAT", 0x00000800, {zs("EDID", "BaseStatic")}),
                 cell(0x0000E000, "UndatedRoom", true, true), cell(0x0000E100, "DatedRoom", true, true),
                 cell(0x0000E200, "PlainRoom", false, false), cell(0x0000E300, "EsmRoom", true, true)},
                ESM);
    writePlugin(data / "ModT.esp", {"Fallout4.esm"},
                {cell(0x0000E000, "UndatedRoom", false, false),
                 record("REFR", 0x01000801, {zs("EDID", "InUndated"), u32("NAME", 0x00000800)}),
                 cell(0x0000E100, "DatedRoom", true, true),
                 record("REFR", 0x01000802, {zs("EDID", "InDated"), u32("NAME", 0x00000800)}),
                 cell(0x0000E200, "PlainRoom", false, false),
                 record("REFR", 0x01000803, {zs("EDID", "InPlain"), u32("NAME", 0x00000800)})});
    // An ESM-flagged mod's version without a date: the game keeps the precombined meshes today.
    writePlugin(data / "ModE.esp", {"Fallout4.esm"},
                {cell(0x0000E300, "EsmRoom", false, false),
                 record("REFR", 0x01000801, {zs("EDID", "InEsm"), u32("NAME", 0x00000800)})},
                ESM);
    writeFile(root / "plugins.txt", "*ModE.esp\n*ModT.esp\n");
    auto build = [&](uint64_t esmOutputsAbove) {
        auto cfg = configFor(root);
        cfg.compile.esmOutputsAbove = esmOutputsAbove;
        Pipeline p(cfg);
        p.scan();
        p.analyse();
        CHECK(p.compile());
        auto result = p.exportOutputs();
        CHECK_EQ(p.validation()->errors, uint64_t(0));
        std::map<std::string, std::vector<bool>> flags; // a cell's outputs in load order: ESM-flagged or not
        for (const bool master : {true, false})
            for (const auto& f : result.pluginFiles) {
                const auto file = PluginFile::load(f);
                if (file.header().isMasterFlagged() != master)
                    continue;
                OutputSet one({f});
                for (const auto& r : one.records)
                    if (r.record.signature() == sig::CELL)
                        flags[r.record.editorId()].push_back(master);
            }
        std::string dates, tiers;
        for (const auto& i : p.compiledOutput()->issues) {
            if (i.category == "Precombine Dates")
                dates = i.message;
            if (i.category == "Load Tiers")
                tiers = i.message;
        }
        return std::make_tuple(flags, dates, tiers);
    };
    const auto [flags, dates, tiers] = build(0);
    CHECK(flags.at("UndatedRoom").back() == false); // the last output holding it: a plain ESP
    CHECK(flags.at("DatedRoom") == std::vector<bool>{true});
    CHECK(flags.at("PlainRoom") == std::vector<bool>{true});
    CHECK(flags.at("EsmRoom") == std::vector<bool>{true});
    CHECK(dates.empty());
    CHECK(tiers.find("1 cell") != std::string::npos && tiers.find("precombined meshes") != std::string::npos);

    // Without load tiers every output is a plain ESP: the ESM-flagged mod's cell loses its meshes, and is named.
    const auto [plainFlags, plainDates, plainTiers] = build(100000000);
    CHECK(plainFlags.at("EsmRoom") == std::vector<bool>{false});
    CHECK(plainDates.find("ModE.esp (1)") != std::string::npos);
    CHECK(plainDates.find("ModT.esp") == std::string::npos);
    CHECK(plainTiers.empty());
}

namespace {

// "BigList" of Lists.esm (100 entries), to which ListA, ListB and ListC add 90, 80 and 70: 340 in all. Other.esp
// has nothing to do with it.
std::filesystem::path buildBigList(const std::string& name, const char* type = "LVLI")
{
    auto root = buildInstall(name);
    auto data = root / "Game" / "Data";
    auto entries = [](uint8_t count) {
        std::vector<Subrecord> subs{zs("EDID", "BigList"), raw("LVLF", {1}), raw("LLCT", {count})};
        for (int i = 0; i < 100; ++i)
            subs.push_back(lvlo(1, 0x1000, uint16_t(1 + i)));
        return subs;
    };
    writePlugin(data / "Lists.esm", {"Fallout4.esm"}, {record(type, 0x01000900, entries(100))}, ESM);
    for (const auto& [plugin, own] : {std::pair<const char*, int>{"ListA.esp", 90}, {"ListB.esp", 80}, {"ListC.esp", 70}}) {
        auto subs = entries(uint8_t(100 + own));
        for (int i = 0; i < own; ++i)
            subs.push_back(lvlo(9, 0x02000801, uint16_t(1 + i)));
        writePlugin(data / plugin, {"Fallout4.esm", "Lists.esm"},
                    {record(type, 0x01000900, subs), record("KYWD", 0x02000801, {zs("EDID", std::string(plugin) + "Word")})});
    }
    writePlugin(data / "Other.esp", {"Fallout4.esm"}, {record("KYWD", 0x01000801, {zs("EDID", "OtherWord")})});
    writeFile(root / "plugins.txt", "*Lists.esm\n*ListA.esp\n*ListB.esp\n*ListC.esp\n*Other.esp\n");
    return root;
}

// The entries the game finds in the written "BigList", looking through its sub-lists: (level in the main list,
// the item's plugin and object ID, count).
struct WrittenList {
    std::multiset<std::tuple<int, std::string, uint32_t, int>> entries;
    size_t slots = 0;
    std::set<std::string> subLists; // Editor IDs
    std::string plugin;
};

WrittenList readBigList(const OutputSet& out)
{
    WrittenList w;
    const auto* list = out.byEditorId("BigList");
    CHECK(list != nullptr);
    if (!list)
        return w;
    w.plugin = list->plugin;
    const auto own = list->record.findAll(Signature("LVLO"));
    w.slots = own.size();
    CHECK_EQ(size_t(list->record.find(Signature("LLCT"))->data[0]), own.size());
    std::set<std::string> seen;
    for (const auto* e : own) {
        const auto target = out.resolve(*list, loadLE<uint32_t>(e->data.data() + 4));
        const int level = loadLE<uint16_t>(e->data.data());
        const OutputSet::Rec* sub = nullptr;
        for (const auto& r : out.records)
            if (r.record.signature() == list->record.signature() && out.identity(r) == target)
                sub = &r;
        if (!sub) {
            w.entries.insert({level, target.first, target.second, loadLE<uint16_t>(e->data.data() + 8)});
            continue;
        }
        if (!w.subLists.insert(sub->record.editorId()).second)
            continue;
        const auto inner = sub->record.findAll(Signature("LVLO"));
        CHECK_EQ(size_t(sub->record.find(Signature("LLCT"))->data[0]), inner.size());
        for (const auto* s : inner) {
            const auto item = out.resolve(*sub, loadLE<uint32_t>(s->data.data() + 4));
            w.entries.insert({level, item.first, item.second, loadLE<uint16_t>(s->data.data() + 8)});
        }
    }
    return w;
}

std::string issueText(const Pipeline& p, const std::string& category)
{
    for (const auto& i : p.compiledOutput()->issues)
        if (i.category == category)
            return i.message;
    return {};
}

} // namespace

// Three mods together put more entries in a leveled list than the game can read: the build splits it into
// sub-lists, with every mod's entries in, and does the same from the build cache. The sub-lists are records of no
// plugin: the FormID map does not list them, and the records it lists keep their FormIDs.
TEST(leveled_list_over_the_games_limit_is_split)
{
    for (const char* type : {"LVLI", "LVLN"}) {
        auto root = buildBigList(std::string("lvsplit") + type, type);
        std::map<std::string, std::pair<std::string, uint32_t>> words;
        for (const bool again : {false, true}) {
            Pipeline p(configFor(root));
            p.scan();
            p.analyse();
            CHECK(p.compile());
            if (again)
                CHECK_EQ(p.compiledOutput()->mergesComputed, size_t(0)); // from the build cache
            CHECK(issueText(p, "Leveled List Limit").empty());
            const auto text = issueText(p, "Leveled Sub-lists");
            CHECK(text.find("340 entries") != std::string::npos && text.find("2 sub-lists") != std::string::npos);
            CHECK(issueText(p, "FormID Stability").empty());
            CHECK_EQ(p.compiledOutput()->subLists, size_t(2));
            CHECK(p.compiledOutput()->lostFromPrevious.empty());
            auto result = p.exportOutputs();
            CHECK_EQ(p.validation()->errors, uint64_t(0));
            CHECK_EQ(p.validation()->warnings, uint64_t(0));
            OutputSet out(result.pluginFiles);
            const auto list = readBigList(out);
            CHECK(list.slots <= size_t(200));
            CHECK(list.subLists == std::set<std::string>({"BigList_MXSub_L1", "BigList_MXSub_L9"}));
            CHECK_EQ(list.entries.size(), size_t(340));
            CHECK_EQ(size_t(std::count_if(list.entries.begin(), list.entries.end(),
                                          [](const auto& e) { return std::get<0>(e) == 9; })), size_t(240));
            for (const char* word : {"ListA.espWord", "ListB.espWord", "ListC.espWord"}) {
                const auto id = out.identity(*out.byEditorId(word));
                if (again)
                    CHECK(words[word] == id);
                words[word] = id;
                CHECK(std::any_of(list.entries.begin(), list.entries.end(), [&](const auto& e) {
                    return std::get<1>(e) == id.first && std::get<2>(e) == id.second;
                }));
            }
            size_t rows = 0;
            for (const auto& m : CompilationEngine::readFormMap(result.formMap)) {
                ++rows;
                CHECK(m.editorId.find("_MXSub") == std::string::npos);
            }
            CHECK(rows >= size_t(4));
        }
    }
}

// A sub-list keeps its FormID when mods come and go: a save can hold it, and no new record gets it.
TEST(sub_lists_keep_their_formids)
{
    auto root = buildBigList("lvsplitids", "LVLI");
    auto cfg = configFor(root);
    cfg.exportOptions.outputDirectory = root / "Game" / "Data"; // installed
    auto build = [&] {
        Pipeline p(cfg);
        p.scan();
        p.analyse();
        CHECK(p.compile());
        std::vector<FormMapping> made;
        const auto records = CompilationEngine::readFormMap(p.exportOutputs().formMap, nullptr, &made);
        std::map<std::string, std::pair<std::string, uint32_t>> ids; // the sub-lists'
        for (const auto& m : made) {
            CHECK(m.sig == Signature("LVLI"));
            ids.emplace(m.editorId, std::pair(m.outputPlugin, m.objectId)); // this build's come before earlier ones
            for (const auto& r : records)
                CHECK(!(r.outputPlugin == m.outputPlugin && r.objectId == m.objectId));
        }
        return ids;
    };
    const auto first = build();
    CHECK_EQ(first.size(), size_t(2));
    std::vector<Record> words;
    for (uint32_t i = 0; i < 40; ++i)
        words.push_back(record("KYWD", 0x01000800 + i, {zs("EDID", "New" + std::to_string(i))}));
    // Before the list in the load order, so its records are numbered first.
    writePlugin(root / "Game" / "Data" / "AddedMod.esm", {"Fallout4.esm"}, words, ESM);
    writeFile(root / "plugins.txt", "*AddedMod.esm\n" + slurp(root / "plugins.txt"));
    CHECK(build() == first);
}

// A mod whose entry names a record that does not exist is kept out for it, whether the entry is in the list or in a
// sub-list, and the finding names the list; without that mod the list fits.
TEST(broken_entry_in_a_split_leveled_list_keeps_only_its_mod_out)
{
    auto root = buildBigList("lvsplitbroken");
    auto data = root / "Game" / "Data";
    auto own = record("LVLI", 0x01000900, {zs("EDID", "BigList"), raw("LVLF", {1}), raw("LLCT", {190})});
    for (int i = 0; i < 100; ++i)
        own.subrecords.push_back(lvlo(1, 0x1000, uint16_t(1 + i)));
    for (int i = 0; i < 90; ++i)
        own.subrecords.push_back(lvlo(9, i == 40 ? 0x02000999u : 0x02000801u, uint16_t(1 + i)));
    writePlugin(data / "ListA.esp", {"Fallout4.esm", "Lists.esm"}, {own, record("KYWD", 0x02000801, {zs("EDID", "ListA.espWord")})});
    Pipeline p(configFor(root));
    p.scan();
    p.analyse();
    CHECK(p.compile());
    CHECK_EQ(p.validation()->errors, uint64_t(0));
    std::string kept;
    for (const auto& i : p.validation()->issues) {
        CHECK(i.message.find("????") == std::string::npos);
        if (i.category == "Kept Out Automatically")
            kept += i.message + "\n";
    }
    CHECK(kept.find("ListA.esp stays in the load order") != std::string::npos);
    CHECK(kept.find("BigList [LVLI:") != std::string::npos);
    CHECK_EQ(p.compiledOutput()->isCompiled(p.session().findPlugin("ListB.esp")->index), true);
}

// Mods that stay, merged by the conflict resolution patch: the patch holds the list and the sub-lists are in an
// output, which it has as a master.
TEST(conflict_patch_splits_a_long_leveled_list_into_an_output)
{
    auto root = buildBigList("lvsplitpatch");
    auto cfg = configFor(root);
    cfg.compile.buildPatch = true;
    cfg.analysis.excludedPlugins = {"Lists.esm", "ListA.esp", "ListB.esp", "ListC.esp"};
    Pipeline p(cfg);
    p.scan();
    p.analyse();
    CHECK(p.compile());
    CHECK(issueText(p, "Leveled List Limit").empty());
    auto result = p.exportOutputs();
    CHECK_EQ(p.validation()->errors, uint64_t(0));
    OutputSet out(result.pluginFiles);
    const auto list = readBigList(out);
    CHECK(list.plugin == "Multiplexer_Patch.esp");
    CHECK_EQ(list.entries.size(), size_t(340));
    CHECK_EQ(list.subLists.size(), size_t(2));
    const auto* sub = out.byEditorId("BigList_MXSub_L9");
    CHECK(sub && sub->plugin != "Multiplexer_Patch.esp");
}

// Where the list cannot be split (spell lists; a build of nothing but the patch, which adds no records), one mod's
// changes are left out, and it is named.
TEST(leveled_list_over_the_games_limit_names_what_is_left_out)
{
    for (const bool patchOnly : {false, true}) {
        auto root = buildBigList(patchOnly ? "lvlimitpatch" : "lvlimit", patchOnly ? "LVLI" : "LVSP");
        auto cfg = configFor(root);
        cfg.compile.mergeWholeRecordTypes = true; // spell lists merge only with this on
        if (patchOnly) {
            cfg.compile.buildPatch = true;
            cfg.analysis.excludedPlugins = {"Lists.esm", "ListA.esp", "ListB.esp", "ListC.esp", "Other.esp"};
        }
        for (const bool again : {false, true}) {
            Pipeline p(cfg);
            p.scan();
            p.analyse();
            CHECK(p.compile());
            if (again)
                CHECK_EQ(p.compiledOutput()->mergesComputed, size_t(0)); // from the build cache
            CHECK(issueText(p, "Leveled Sub-lists").empty());
            // 100 + 70 + 80 = 250 fit; ListA's 90 do not.
            const auto text = issueText(p, "Leveled List Limit");
            CHECK(text.find("340 entries") != std::string::npos);
            CHECK(text.find("the changes of ListA.esp") != std::string::npos);
            CHECK(text.find("ListB.esp") == std::string::npos);
            auto result = p.exportOutputs();
            CHECK_EQ(p.validation()->errors, uint64_t(0));
            const auto list = readBigList(OutputSet(result.pluginFiles));
            CHECK_EQ(list.slots, size_t(250));
            CHECK_EQ(list.entries.size(), size_t(250));
        }
    }
}

// The same list with every change planned for the compatibility patch: written with them all as sub-lists, or,
// where it cannot be split, without the plan.
TEST(planned_changes_keep_a_leveled_list_within_the_games_limit)
{
    for (const bool split : {true, false}) {
        auto root = buildBigList(split ? "lvplans" : "lvplan");
        auto cfg = configFor(root);
        cfg.compile.applyPatchPlan = true;
        cfg.compile.buildPatch = true;
        cfg.analysis.excludedPlugins = {"Lists.esm", "ListA.esp", "ListB.esp", "ListC.esp"};
        if (!split)
            cfg.analysis.excludedPlugins.push_back("Other.esp");
        Pipeline p(cfg);
        p.scan();
        p.analyse();
        CHECK(p.compile());
        bool told = false, planned = false;
        for (const auto& i : p.compiledOutput()->issues)
            if (i.category == "Compatibility Patch") {
                told |= i.severity == Severity::Warning && i.message.find("255") != std::string::npos;
                planned |= i.severity == Severity::Info && i.message.find("with the planned changes") != std::string::npos;
            }
        CHECK_EQ(told, !split);
        CHECK_EQ(planned, split);
        CHECK_EQ(issueText(p, "Leveled List Limit").find("ListA.esp") != std::string::npos, !split);
        auto result = p.exportOutputs();
        CHECK_EQ(p.validation()->errors, uint64_t(0));
        CHECK_EQ(readBigList(OutputSet(result.pluginFiles)).entries.size(), size_t(split ? 340 : 250));
    }
}

// The game names a cell's precombine and previs files by its FormID in the running game, which holds the light
// slot for a light plugin: found only for the first one. Check Cells says so instead of looking for the files.
TEST(check_cells_names_light_plugins_with_precombined_cells)
{
    auto root = buildInstall("lightcells");
    auto data = root / "Game" / "Data";
    std::vector<uint8_t> xcri(8 + 4, 0);
    storeLE<uint32_t>(xcri.data(), 1);
    storeLE<uint32_t>(xcri.data() + 8, 0x1234ABCD);
    for (const char* name : {"LightA.esp", "LightB.esp"}) {
        writePlugin(data / name, {"Fallout4.esm"},
                    {record("CELL", 0x01000801, {zs("EDID", std::string(name).substr(0, 6)), raw("XCRI", xcri)})},
                    RecordFlags::Light);
        std::filesystem::create_directories(data / "Meshes" / "Precombined" / name);
        writeFile(data / "Meshes" / "Precombined" / name / "00000801_1234ABCD_OC.nif", "nif");
    }
    writeFile(root / "plugins.txt", "*LightA.esp\n*LightB.esp\n");
    Pipeline p(configFor(root));
    p.scan();
    const auto r = checkWorld(p.session());
    CHECK_EQ(r.findings.size(), size_t(1)); // LightA.esp has slot 0: its files are found
    if (r.findings.size() == 1) {
        const auto& f = r.findings.front();
        CHECK(f.kind == WorldFinding::Kind::LightPluginCell);
        CHECK(f.risk == WorldFinding::Risk::Visual);
        CHECK_EQ(f.plugin, std::string("LightB.esp"));
        CHECK(f.problem.find("light slot") != std::string::npos);
    }
    CHECK_EQ(r.byPlugin.size(), size_t(1));
    if (!r.byPlugin.empty())
        CHECK(r.byPlugin.front().action.find("not ESL-flagged") != std::string::npos);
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

// The Recommendations step: each rule on a small load order. Base.esm defines six factions; Early.esp and
// Late.esp (both made for Base.esm alone) rename all six differently, so Late overwrites Early, none of
// Early's changes reach the game, and the two look like patches for the same mod. Same.esp copies two
// factions nobody changes; Undo.esp, last, copies one Late renamed, undoing it. Needs.esp loads before its master Later.esp; Orphan.esp needs a plugin that is not there.
TEST(recommendations_name_load_order_problems_and_overwrites)
{
    auto root = buildInstall("recommend");
    auto data = root / "Game" / "Data";
    std::vector<Record> base, early, late;
    for (uint32_t i = 0; i < 8; ++i) {
        const uint32_t id = 0x01000900 + i;
        const auto ed = "Faction" + std::to_string(i);
        base.push_back(record("FACT", id, {zs("EDID", ed), zs("FULL", "Faction " + std::to_string(i))}));
        if (i >= 6)
            continue;
        early.push_back(record("FACT", id, {zs("EDID", ed), zs("FULL", "Early " + std::to_string(i))}));
        late.push_back(record("FACT", id, {zs("EDID", ed), zs("FULL", "Late " + std::to_string(i))}));
    }
    writePlugin(data / "Base.esm", {"Fallout4.esm"}, base, ESM);
    writePlugin(data / "Early.esp", {"Fallout4.esm", "Base.esm"}, early);
    writePlugin(data / "Late.esp", {"Fallout4.esm", "Base.esm"}, late);
    writePlugin(data / "Same.esp", {"Fallout4.esm", "Base.esm"}, {base[6], base[7]});
    writePlugin(data / "Undo.esp", {"Fallout4.esm", "Base.esm"}, {base[5]});
    writePlugin(data / "Later.esp", {"Fallout4.esm"}, {record("KYWD", 0x01000800, {zs("EDID", "LaterKeyword")})});
    writePlugin(data / "Needs.esp", {"Fallout4.esm", "Later.esp"}, {record("KYWD", 0x01000800, {zs("EDID", "NeedsKw")})});
    writePlugin(data / "Orphan.esp", {"Fallout4.esm", "Gone.esp"}, {record("KYWD", 0x01000800, {zs("EDID", "OrphanKw")})});
    writePlugin(data / "Off (1).esp", {"Fallout4.esm"}, {record("KYWD", 0x01000800, {zs("EDID", "OffKw")})});
    writePlugin(data / "Brackets.esp", {"Fallout4.esm", "Off (1).esp", "Gone (2).esp"},
                {record("KYWD", 0x01000800, {zs("EDID", "BracketsKw")})});
    writeFile(root / "plugins.txt",
              "*ModA.esp\n*ModB.esp\n*ModC.esp\n*Base.esm\n*Early.esp\n*Late.esp\n*Same.esp\n*Needs.esp\n*Later.esp\n"
              "*Orphan.esp\n*Undo.esp\n*Brackets.esp\n");
    auto cfg = configFor(root);
    cfg.databasePath.clear();
    Pipeline p(cfg);
    p.scan();
    p.analyse();
    const auto list = recommend(p.session(), p.conflicts());
    auto has = [&](RecommendationKind k, std::string_view inTitle) {
        for (const auto& r : list)
            if (r.kind == k && r.title.find(inTitle) != std::string::npos)
                return true;
        return false;
    };
    CHECK(has(RecommendationKind::MasterLoadsLater, "Later.esp loads after Needs.esp"));
    CHECK(has(RecommendationKind::MissingMaster, "Orphan.esp needs Gone.esp, which is not installed"));
    CHECK(has(RecommendationKind::MissingMaster, "Brackets.esp needs Off (1).esp, which is switched off"));
    CHECK(has(RecommendationKind::MissingMaster, "Brackets.esp needs Gone (2).esp, which is not installed"));
    CHECK(has(RecommendationKind::OnlyIdentical, "Same.esp changes nothing"));
    CHECK(has(RecommendationKind::NothingWins, "None of Early.esp's changes"));
    CHECK(has(RecommendationKind::OverlappingPatches, "Early.esp and Late.esp"));
    CHECK(has(RecommendationKind::OnlyIdentical, "Undo.esp undoes other mods' changes in 1 record"));
    CHECK(has(RecommendationKind::Overwrites, "Late.esp overwrites Early.esp in 5 records"));
    CHECK(!has(RecommendationKind::NothingWins, "Late.esp")); // the winner
    CHECK(!has(RecommendationKind::NothingWins, "Same.esp")); // named once, as changing nothing
    // Most serious first: the load order problems lead.
    CHECK(!list.empty() && list.front().severity == 3);
    const auto text = formatRecommendations(list);
    CHECK(text.find("[FIX] Later.esp loads after Needs.esp") != std::string::npos);
    CHECK(text.find("What to do: Move Later.esp above Needs.esp") != std::string::npos);
    CHECK(formatRecommendations({}).find("No recommendations") != std::string::npos);
}

TEST(validation_findings_group_by_what_to_do)
{
    const auto groups = fo4mx::groupValidationByAction({{"Error", "Missing Masters", 2},
                                                        {"Warning", "Cell Configuration", 1},
                                                        {"Warning", "Missing References", 5},
                                                        {"Info", "Identical", 9},
                                                        {"Error", "Missing Masters", 1}});
    CHECK_EQ(groups.size(), size_t(3));
    CHECK_EQ(std::string(fo4mx::validationActionName(groups[0].action)), std::string("Fix before playing"));
    CHECK_EQ(groups[0].findings, size_t(3));
    CHECK_EQ(groups[0].categories.size(), size_t(1));
    CHECK_EQ(groups[1].findings, size_t(6));
    CHECK_EQ(groups[1].categories[0].name, std::string("Missing References")); // the most findings first
    CHECK(groups[1].categories[0].hint.find("Visit") == 0);
    CHECK(groups[1].categories[1].hint.find("lighting") != std::string::npos);
    CHECK_EQ(groups[2].findings, size_t(9));
    CHECK(fo4mx::validationActionHint("Warning", "Something New").find("watch for it in game") != std::string::npos);
}

// See buildRedundantInstall: whether each plugin could really be switched off.
TEST(redundant_plugins_name_what_needs_them)
{
    auto root = buildRedundantInstall("redundant");
    auto cfg = configFor(root);
    cfg.databasePath.clear();
    Pipeline p(cfg);
    p.scan();
    CHECK(fo4mx::redundantPlugins(p.session(), nullptr).empty()); // nothing claimed without the analysis
    p.analyse();
    const auto list = fo4mx::redundantPlugins(p.session(), p.conflicts());
    auto get = [&](const char* name) -> const fo4mx::RedundantPlugin* {
        for (const auto& r : list)
            if (p.session().pluginName(r.plugin) == name)
                return &r;
        return nullptr;
    };
    auto action = [&](const char* name) {
        const auto* r = get(name);
        return r ? fo4mx::redundantAction(p.session(), *r) : std::string("not listed");
    };
    CHECK(get("Loses.esp") && get("Loses.esp")->canSwitchOff());
    CHECK(get("Loses.esp") && get("Loses.esp")->overridden == 1 && get("Loses.esp")->identical == 1);
    CHECK(get("Copy.esp") && get("Copy.esp")->canSwitchOff());
    CHECK(action("Copy.esp").find("Switch off with it: CopyPatch.esp") != std::string::npos);
    CHECK(action("WithArchive.esp").find("Leave it on: it loads WithArchive - Main.ba2") != std::string::npos);
    CHECK(action("WithIni.esp").find("WithIni.ini") != std::string::npos);
    CHECK(action("Needed.esp").find("Wins.esp has it as a master") != std::string::npos);
    CHECK(!get("Wins.esp") && !get("Master.esm") && !get("Behind.esp"));
    const auto total = fo4mx::redundantTotal(p.session(), list);
    CHECK(total.find("4 plugins can be switched off, freeing 4 full slots.") == 0); // Loses, Copy, CopyPatch, CopyOfChange
    if (total.find("4 plugins") != 0)
        for (const auto& r : list)
            std::printf("  %s: %s %s\n", p.session().pluginName(r.plugin).c_str(),
                        fo4mx::describeRedundant(r).c_str(), fo4mx::redundantAction(p.session(), r).c_str());
}

// Switching plugins off and back on in plugins.txt: only the "*" changes, checked against the file as it is now.
TEST(plugins_are_switched_off_and_back_on)
{
    const std::string text = "# header\r\n*A.esp\r\n B.esp\r\n*C.esp.ghost\r\n\r\n*Last.esp"; // no final line break
    std::vector<std::string> changed;
    const auto off = fo4mx::setPluginsEnabled(text, {"a.ESP", "B.esp", "Last.esp", "None.esp"}, false, &changed);
    CHECK_EQ(off, std::string("# header\r\nA.esp\r\n B.esp\r\n*C.esp.ghost\r\n\r\nLast.esp"));
    CHECK(changed == std::vector<std::string>({"A.esp", "Last.esp"})); // B.esp was off already
    CHECK_EQ(fo4mx::setPluginsEnabled(off, changed, true), text);
    CHECK_EQ(fo4mx::setPluginsEnabled("", {"A.esp"}, true), std::string());

    auto root = buildRedundantInstall("switchoff");
    auto data = root / "Game" / "Data";
    const auto file = root / "plugins.txt";
    auto read = [&] {
        std::ifstream in(file, std::ios::binary);
        return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    };
    const std::string before = read();
    auto cfg = configFor(root);
    cfg.databasePath.clear();
    Pipeline p(cfg);
    p.scan();
    auto attempt = [&](const std::vector<std::string>& names, bool on) {
        FileTransaction tx("test");
        auto plan = fo4mx::planPluginSwitch(tx, p.session(), names, on);
        CHECK_EQ(tx.empty(), !plan.problems.empty() || plan.changed.empty());
        if (!tx.empty())
            tx.apply();
        return plan;
    };
    // Copy.esp is a master of CopyPatch.esp: alone it is refused, together they go.
    auto plan = attempt({"Copy.esp"}, false);
    CHECK_EQ(plan.problems.size(), size_t(1));
    CHECK(!plan.problems.empty() && plan.problems[0].find("CopyPatch.esp stays on") != std::string::npos);
    CHECK_EQ(read(), before);
    plan = attempt({"Copy.esp", "CopyPatch.esp"}, false);
    CHECK_EQ(plan.changed.size(), size_t(2));
    CHECK(read().find("\nCopy.esp\nCopyPatch.esp\n") != std::string::npos);
    CHECK(attempt({"Copy.esp"}, false).changed.empty()); // off already
    // Back on: not without its master, then as it was, byte for byte.
    CHECK_EQ(attempt({"CopyPatch.esp"}, true).problems.size(), size_t(1));
    CHECK(attempt({"CopyPatch.esp", "Copy.esp"}, true).problems.empty());
    CHECK_EQ(read(), before);
    // A plugin enabled since the scan could need anything: scan first.
    writeFile(file, before + "*New.esp\n");
    plan = attempt({"Loses.esp"}, false);
    CHECK(!plan.problems.empty() && plan.problems[0].find("Scan again") != std::string::npos);
    std::filesystem::remove(file);
    CHECK(!attempt({"Loses.esp"}, false).problems.empty());

    // The save: whether it was made with any of them.
    const auto save = diagnostics::parseSaveGame(fakeSave({"Fallout4.esm", "Copy.esp"}, {"Small.esl"}));
    CHECK(fo4mx::saveSwitchNote(save, {"Loses.esp"}).find("was not made with it") != std::string::npos);
    const auto note = fo4mx::saveSwitchNote(save, {"copy.esp", "SMALL.esl", "Loses.esp"});
    CHECK(note.find("Nora, level 23") != std::string::npos);
    CHECK(note.find("made with Copy.esp, Small.esl. They add") != std::string::npos);
}

// A build in the load order keeps its masters: one of them is never called free to switch off, and switching it off
// is refused. A plugin only read as a source (switched off already) is not offered.
TEST(redundant_plugins_respect_the_build_in_the_game)
{
    auto root = buildRedundantInstall("redundantbuild");
    auto data = root / "Game" / "Data";
    PluginWriter w;
    PluginHeader h;
    h.record.signature = sig::TES4;
    h.record.formVersion = 131;
    h.author = fo4mx::kGeneratorAuthor;
    h.masters = {{"Fallout4.esm", 0}, {"Loses.esp", 0}};
    w.setHeader(h);
    w.write(data / "Built.esp");
    writeFile(root / "plugins.txt", "*Master.esm\n*Loses.esp\nCopy.esp\n*Wins.esp\n*Needed.esp\n*Built.esp\n");
    auto cfg = configFor(root);
    cfg.databasePath.clear();
    cfg.install.sources = fo4mx::PluginSources::AllListed;
    Pipeline p(cfg);
    p.scan();
    p.analyse();
    bool loses = false;
    for (const auto& r : fo4mx::redundantPlugins(p.session(), p.conflicts())) {
        CHECK(p.session().pluginName(r.plugin) != "Copy.esp"); // a source here, but it takes no slot
        if (p.session().pluginName(r.plugin) == "Loses.esp") {
            loses = true;
            CHECK(!r.canSwitchOff());
            CHECK(fo4mx::redundantAction(p.session(), r).find("Built.esp has it as a master") != std::string::npos);
        }
    }
    CHECK(loses);
    FileTransaction tx("test");
    CHECK_EQ(fo4mx::planPluginSwitch(tx, p.session(), {"Loses.esp"}, false).problems.size(), size_t(1));
}
