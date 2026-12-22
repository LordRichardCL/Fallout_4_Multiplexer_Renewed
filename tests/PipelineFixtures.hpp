#pragma once

// Shared by the pipeline tests (test_pipeline_*.cpp): a small complete install, its configuration, and
// compiled outputs read back.

#include "Fixtures.hpp"
#include "Test.hpp"

#include "ba2/Ba2Archive.hpp"
#include "db/Database.hpp"
#include "engine/BuildCache.hpp"
#include "engine/CacheVersions.hpp"
#include "engine/CompilationResult.hpp"
#include "engine/CopiedFiles.hpp"
#include "engine/Exporter.hpp"
#include "engine/Pipeline.hpp"
#include "engine/AutoMerger.hpp"
#include "util/Json.hpp"
#include "util/Version.hpp"
#include "engine/DatabaseRecovery.hpp"
#include "engine/SaveBackup.hpp"
#include "engine/OverwrittenChanges.hpp"
#include "engine/Recommendations.hpp"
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

// A copy of the shipped definitions with some catalogue strategies changed (test_pipeline_compile.cpp).
const fo4mx::RecordDefinitions* trialDefinitions(const std::vector<std::pair<std::string, std::string>>& strategies);

namespace fo4mx::fixtures {

// A relinked copy keeps its original's file name spelling: find it whatever its case.
inline std::filesystem::path copyIn(const std::filesystem::path& dir, std::string_view relative)
{
    auto found = fo4mx::findPathCaseInsensitive(dir, relative);
    return found.empty() ? dir / std::filesystem::path(std::string(relative)) : found;
}

inline constexpr uint32_t ESM = RecordFlags::Master;

// Builds a small but complete install:
//   Fallout4.esm (localized) <- ModA.esp <- ModB.esp, plus ModC.esp (contains a dialogue topic, which is never compiled: ineligible).
inline std::filesystem::path buildInstall(const std::string& name)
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

// Redundant plugins: whether each could really be switched off. Master.esm defines six records; Loses.esp's are all
// replaced by Wins.esp. The others are copies: Copy.esp (and CopyPatch.esp, needing it) are free to go, WithArchive.esp
// loads an archive, Needed.esp is a master of Wins.esp, WithIni.esp has a settings file. CopyOfChange.esp only repeats
// the change Behind.esp makes, so Behind.esp still matters.
inline std::filesystem::path buildRedundantInstall(const std::string& name)
{
    auto root = buildInstall(name);
    auto data = root / "Game" / "Data";
    std::vector<Record> base;
    for (uint32_t i = 0; i < 6; ++i)
        base.push_back(record("FACT", 0x01000900 + i, {zs("EDID", "Fac" + std::to_string(i)), zs("FULL", "Base")}));
    auto changed = [&](uint32_t i, const char* name) {
        return record("FACT", 0x01000900 + i, {zs("EDID", "Fac" + std::to_string(i)), zs("FULL", name)});
    };
    writePlugin(data / "Master.esm", {"Fallout4.esm"}, base, ESM);
    writePlugin(data / "Loses.esp", {"Fallout4.esm", "Master.esm"}, {changed(0, "Old"), base[1]});
    writePlugin(data / "Copy.esp", {"Fallout4.esm", "Master.esm"}, {base[2]});
    writePlugin(data / "CopyPatch.esp", {"Fallout4.esm", "Master.esm", "Copy.esp"}, {base[2]});
    writePlugin(data / "WithArchive.esp", {"Fallout4.esm", "Master.esm"}, {base[3]});
    std::filesystem::copy_file(data / "ModA - Main.ba2", data / "WithArchive - Main.ba2");
    writePlugin(data / "WithIni.esp", {"Fallout4.esm", "Master.esm"}, {base[3]});
    writeFile(data / "WithIni.ini", "[General]\n");
    writePlugin(data / "Needed.esp", {"Fallout4.esm", "Master.esm"}, {base[3]});
    writePlugin(data / "Wins.esp", {"Fallout4.esm", "Master.esm", "Needed.esp"}, {changed(0, "New")});
    writePlugin(data / "Behind.esp", {"Fallout4.esm", "Master.esm"}, {changed(4, "Mine")});
    writePlugin(data / "CopyOfChange.esp", {"Fallout4.esm", "Master.esm", "Behind.esp"}, {changed(4, "Mine")});
    writeFile(root / "plugins.txt", "*Master.esm\n*Loses.esp\n*Copy.esp\n*CopyPatch.esp\n*WithArchive.esp\n"
                                    "*WithIni.esp\n*Needed.esp\n*Wins.esp\n*Behind.esp\n*CopyOfChange.esp\n");
    return root;
}

inline PipelineConfig configFor(const std::filesystem::path& root)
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

inline std::string text(const Subrecord* s)
{
    return s ? s->asZString() : std::string("<none>");
}

inline std::string slurp(const std::filesystem::path& p)
{
    std::ifstream in(p, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

inline std::string slurpFile(const std::filesystem::path& path)
{
    std::ifstream in(path, std::ios::binary);
    return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

inline std::vector<uint8_t> gridBytes(int32_t x, int32_t y)
{
    std::vector<uint8_t> b(12, 0);
    storeLE<int32_t>(b.data(), x);
    storeLE<int32_t>(b.data() + 4, y);
    return b;
}

inline void installOutputs(const Pipeline& p, const std::filesystem::path& root)
{
    for (const auto& f : p.exportResult()->pluginFiles)
        std::filesystem::copy_file(f, root / "Game" / "Data" / f.filename(),
                                   std::filesystem::copy_options::overwrite_existing);
}

inline CompilationResult resultOf(const Pipeline& p)
{
    return makeCompilationResult(p.session(), p.compiledOutput(), &*p.exportResult(), p.validation());
}

inline void writeModB(const std::filesystem::path& data, bool extraLoot)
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

// ModS.esp and ModT.esp each add one keyword (compilable), plus whatever files `files` writes.
inline std::filesystem::path referenceInstall(const std::string& name)
{
    auto root = buildInstall(name);
    auto data = root / "Game" / "Data";
    writePlugin(data / "ModS.esp", {"Fallout4.esm"}, {record("KYWD", 0x01000812, {zs("EDID", "ModS_Keyword")})});
    writePlugin(data / "ModT.esp", {"Fallout4.esm"}, {record("KYWD", 0x01000800, {zs("EDID", "ModT_Keyword")})});
    writeFile(root / "plugins.txt", "*ModA.esp\n*ModB.esp\n*ModC.esp\n*ModS.esp\n*ModT.esp\n");
    return root;
}

inline std::vector<const PluginReference*> referencesOf(const Session& s, const std::string& plugin)
{
    std::vector<const PluginReference*> out;
    const auto* p = s.findPlugin(plugin);
    for (const auto& r : s.nameReferences)
        if (p && r.plugin == p->index)
            out.push_back(&r);
    return out;
}

} // namespace fo4mx::fixtures
