// Pipeline tests: filename and FormID references in scripts, INIs and configs.

#include "PipelineFixtures.hpp"
#include "Test.hpp"

using namespace fo4mx;
using namespace fo4mx::fixtures;

// ---- Filename references --------------------------------------------------------------------------
namespace {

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

// 6b2. CellOffsetCache\<plugin>\ (made by Cell Offset Generator for each plugin the game loads) keeps nothing out;
//      a folder of any other tool still does.
TEST(references_cell_offset_cache_is_safe)
{
    auto root = referenceInstall("refcelloffsets");
    auto data = root / "Game" / "Data";
    writeFile(data / "CellOffsetCache" / "ModS.esp" / "Commonwealth.bin", "offsets");
    writeFile(data / "SomeCache" / "ModT.esp" / "Commonwealth.bin", "?");
    Pipeline p(configFor(root));
    p.scan();
    p.analyse();
    const auto& s = p.session();
    auto refs = referencesOf(s, "ModS.esp");
    CHECK_EQ(refs.size(), size_t(1));
    if (!refs.empty())
        CHECK_EQ(refs[0]->cls, ReferenceClass::Safe);
    CHECK_EQ(s.findPlugin("ModS.esp")->eligibility, Eligibility::Eligible);
    CHECK_EQ(s.findPlugin("ModT.esp")->eligibility, Eligibility::Ineligible);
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
    s.add("Medium ESP", "Ineligible");
    s.add("Medium ESM", "Ineligible");
    s.add("ESP", "Inactive");
    s.add("ESP", "Error");
    CHECK_EQ(s.total, size_t(12));
    CHECK_EQ(s.eligible.total + s.ineligible.total, s.total);
    CHECK(s.eligible.esl == 1 && s.eligible.eslFlaggedEsp == 3 && s.eligible.esp == 2 && s.eligible.esm == 0);
    CHECK(s.ineligible.esm == 2 && s.ineligible.eslFlaggedEsm == 1 && s.ineligible.esp == 2);
    CHECK_EQ(s.ineligible.medium, size_t(2));
    CHECK(s.retained == 1 && s.notEligibleIneligible == 3 && s.inactive == 1 && s.error == 1);
    for (const auto* c : {&s.eligible, &s.ineligible}) {
        CHECK_EQ(c->esl + c->eslFlaggedEsp + c->esp + c->esm + c->medium + c->other, c->total);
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
