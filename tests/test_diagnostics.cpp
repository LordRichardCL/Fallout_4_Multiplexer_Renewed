// Diagnostic Recorder logs (MultiplexerDiagnosticRecorder.dll): parsing and the recognised patterns.
// The log lines follow the exact format the DLL writes (checked by running it under a simulated F4SE).

#include "Fixtures.hpp"
#include "Test.hpp"

#include <algorithm>
#include <chrono>

#include "diagnostics/DumpDiver.hpp"
#include "diagnostics/HandleLimit.hpp"
#include "diagnostics/CrashBisect.hpp"
#include "diagnostics/TestSession.hpp"
#include "engine/BuildHistory.hpp"
#include "diagnostics/LastSession.hpp"
#include "diagnostics/SaveGame.hpp"
#include "diagnostics/PapyrusLog.hpp"
#include "diagnostics/RecorderLog.hpp"
#include "util/Log.hpp"
#include "diagnostics/StartupCheck.hpp"
#include "diagnostics/StartupRefs.hpp"
#include "diagnostics/XEditCheck.hpp"
#include "engine/CompilationEngine.hpp"
#include "vfs/GameInstall.hpp"
#include "vfs/VirtualFileSystem.hpp"
#include "assets/AssetIndex.hpp"
#include "util/Binary.hpp"

#include <cstdio>

#include <fstream>

using namespace fo4mx::diagnostics;
using namespace fo4mx::fixtures;

namespace {

const std::string kStart =
    R"({"schema":1,"seq":0,"time":"2026-11-04T21:13:09.013Z","ms":4,"event":"session_start","recorder_version":"1.0.0","runtime_version":"1.10.163.0","f4se_version":"0.6.23.0","f4se_release_index":42,"game_folder":"E:\\Fallout 4\\","game_exe_version":"1.10.163.0","process_id":332})"
    "\n";
const std::string kPostLoad = R"({"schema":1,"seq":1,"event":"f4se_message","message":"post_load","type":0})" "\n";
const std::string kLoadOrder =
    R"({"schema":1,"seq":2,"event":"load_order","source":"plugins.txt","entries":4,"active":3,"plugins":[{"name":"Fallout4.esm","active":true},{"name":"ModA.esp","active":true},{"name":"Dummy_Plugin_01.esp","active":false},{"name":"ModB.esp","active":true}]})"
    "\n";
const std::string kF4sePlugins =
    R"({"schema":1,"seq":5,"event":"f4se_plugins","dlls":[{"name":"BrokenPlugin.dll","loaded":false},{"name":"Lonely.dll","loaded":false},{"name":"MultiplexerDiagnosticRecorder.dll","loaded":true}],"address_library_file":"version-1-10-163-0.bin","address_library_present":true})"
    "\n";
const std::string kF4seLog =
    R"j({"schema":1,"seq":6,"event":"f4se_log","plugin_lines":["plugin BrokenPlugin.dll (00000001 Broken 00000001) disabled, incompatible with current version of the game 0 (handle 0)","plugin MultiplexerDiagnosticRecorder.dll (00000001 MultiplexerDiagnosticRecorder 01000000) loaded correctly (handle 1)"]})j"
    "\n";
const std::string kDataReady =
    R"({"schema":1,"seq":7,"event":"f4se_message","message":"game_data_ready","type":10,"ready":false})" "\n"
    R"({"schema":1,"seq":8,"event":"f4se_message","message":"game_data_ready","type":10,"ready":true})" "\n";
const std::string kEnd = R"({"schema":1,"seq":20,"ms":27,"event":"session_end","reason":"process_exit"})" "\n";

const Finding* find(const std::vector<Finding>& f, const std::string& title)
{
    for (const auto& x : f)
        if (x.title.find(title) != std::string::npos)
            return &x;
    return nullptr;
}

} // namespace

TEST(diagnostics_session_parsed_and_plugin_load_failures)
{
    const auto s = parseRecorderLog(kStart + kPostLoad + kLoadOrder + kF4sePlugins + kF4seLog + kDataReady + kEnd, "a.jsonl");
    CHECK(s.started && s.ended);
    CHECK_EQ(s.runtimeVersion, std::string("1.10.163.0"));
    CHECK_EQ(s.plugins.size(), size_t(4));
    CHECK_EQ(s.f4seLines.size(), size_t(2));
    const auto f = analyse(s);
    // A plugin F4SE refused, with F4SE's own reason; a DLL present but not loaded without one.
    const auto* broken = find(f, "F4SE did not load brokenplugin.dll");
    CHECK(broken != nullptr);
    if (broken) {
        CHECK(broken->cause.find("another version of Fallout 4") != std::string::npos);
        CHECK(broken->evidence.front().find("incompatible with current version") != std::string::npos);
    }
    CHECK(find(f, "Lonely.dll is in Data") != nullptr);
    CHECK(find(f, "MultiplexerDiagnosticRecorder") == nullptr); // loaded correctly
    CHECK(find(f, "ended without") == nullptr);                  // a normal exit
    CHECK(!formatReport(s, f).empty());
}

TEST(diagnostics_how_a_session_ended)
{
    // Stopped while loading a save: the save's name is the evidence.
    const std::string preLoad =
        R"({"schema":1,"seq":9,"event":"f4se_message","message":"pre_load_game","type":2,"save":"Save1_Nora.fos"})" "\n";
    auto f = analyse(parseRecorderLog(kStart + kPostLoad + kDataReady + preLoad));
    const auto* loading = find(f, "stopped while loading a save");
    CHECK(loading != nullptr && loading->severity == FindingSeverity::Error);
    if (loading) {
        bool named = false;
        for (const auto& e : loading->evidence)
            named |= e.find("Save1_Nora.fos") != std::string::npos;
        CHECK(named);
    }
    // Stopped while the game read its plugins.
    const std::string dataStart =
        R"({"schema":1,"seq":7,"event":"f4se_message","message":"game_data_ready","type":10,"ready":false})" "\n";
    f = analyse(parseRecorderLog(kStart + kPostLoad + dataStart));
    CHECK(find(f, "stopped while loading the plugins") != nullptr);
    // Stopped before F4SE finished loading plugins.
    f = analyse(parseRecorderLog(kStart));
    CHECK(find(f, "before F4SE finished") != nullptr);
    // In game, no exit recorded: low confidence, a warning.
    f = analyse(parseRecorderLog(kStart + kPostLoad + kDataReady));
    const auto* noExit = find(f, "without a normal exit");
    CHECK(noExit != nullptr && noExit->severity == FindingSeverity::Warning && noExit->confidence == "Low");
    // A save that failed to load, and a last line cut off mid-write.
    const std::string failed =
        preLoad + R"({"schema":1,"seq":10,"event":"f4se_message","message":"post_load_game","type":3,"success":false})" "\n";
    f = analyse(parseRecorderLog(kStart + kPostLoad + kDataReady + failed + R"({"schema":1,"seq":11,"eve)"));
    CHECK(find(f, "A save failed to load") != nullptr);
    CHECK(find(f, "could not be read") != nullptr);
    // Not a recorder log.
    f = analyse(parseRecorderLog("hello\n"));
    CHECK(find(f, "no session start") != nullptr);
}

TEST(diagnostics_compared_with_the_multiplexer_build)
{
    auto root = tempDir("diagpackage");
    std::filesystem::create_directories(root / "Data");
    writeFile(root / "Multiplexer_plugins.txt", "*Fallout4.esm\n*ModB.esp\n*Missing.esp\n*Dummy_Plugin_01.esp\n");
    writeFile(root / "Multiplexer_DisablePlugins.txt", "# Plugins compiled into the output; disable these\nModA.esp\n");
    writeFile(root / "Data" / "Dummy_Plugin_01.esp", "x");
    const auto package = loadPackageContext(root);
    CHECK(package.has_value());
    if (!package)
        return;
    CHECK_EQ(package->outputs.size(), size_t(1));
    const auto s = parseRecorderLog(kStart + kPostLoad + kLoadOrder + kEnd);
    const auto f = analyse(s, &*package);
    const auto* twice = find(f, "compiled into the output are still enabled");
    CHECK(twice != nullptr && twice->severity == FindingSeverity::Error);
    if (twice)
        CHECK(twice->evidence.front().find("moda.esp") != std::string::npos);
    const auto* off = find(f, "An output plugin is not enabled");
    CHECK(off != nullptr && off->evidence.front().find("Dummy_Plugin_01.esp") != std::string::npos);
    const auto* missing = find(f, "differs from the one Multiplexer built for");
    CHECK(missing != nullptr && missing->evidence.front().find("Missing.esp") != std::string::npos);

    // The game version Multiplexer is set up for.
    auto ng = *package;
    ng.expectedProfile = "nextgen";
    CHECK(find(analyse(s, &ng), "game version differs") != nullptr);
    ng.expectedProfile = "oldgen";
    CHECK(find(analyse(s, &ng), "game version differs") == nullptr);

    // The newest session file in a folder.
    auto logs = tempDir("diaglogs");
    writeFile(logs / "session-20261101-100000-1.jsonl", kStart);
    writeFile(logs / "session-20261104-090000-2.jsonl", kStart + kEnd);
    writeFile(logs / "notes.txt", "x");
    CHECK_EQ(newestSession(logs).filename().string(), std::string("session-20261104-090000-2.jsonl"));
    CHECK(loadRecorderLog(newestSession(logs)).ended);
}

// "It captured nothing": the recorder's installation is checked from where it is and what F4SE said.
TEST(diagnostics_recorder_installation)
{
    namespace fs = std::filesystem;
    const auto root = tempDir("recorder_install");
    const auto game = root / "Fallout 4";
    const auto f4se = root / "My Games" / "Fallout4" / "F4SE";
    fs::create_directories(game / "Data");
    fs::create_directories(f4se);
    auto write = [](const fs::path& p, const std::string& text) {
        fs::create_directories(p.parent_path());
        std::ofstream(p, std::ios::binary) << text;
    };

    // Never started through F4SE.
    auto st = checkRecorderInstall(game, f4se);
    CHECK(!st.ok);
    CHECK(st.verdict.find("not been started through F4SE") != std::string::npos);

    // Copied into the game folder: F4SE never reads it there.
    write(game / "MultiplexerDiagnosticRecorder.dll", "MZ");
    write(f4se / "f4se.log", "plugin directory = X\\Data\\F4SE\\Plugins\\\nplugin X\\Data\\F4SE\\Plugins\\\\achievements.dll "
                             "(00000001 ACNT 00000001) loaded correctly\n");
    st = checkRecorderInstall(game, f4se);
    CHECK(!st.ok);
    CHECK(!st.installed);
    CHECK_EQ(st.misplaced.size(), size_t(1));
    CHECK(st.verdict.find("never reads") != std::string::npos);

    // In Data\F4SE\Plugins but F4SE refused it: its own words are the verdict.
    write(game / "Data" / "F4SE" / "Plugins" / "MultiplexerDiagnosticRecorder.dll", "MZ");
    write(f4se / "f4se.log", "plugin X\\MultiplexerDiagnosticRecorder.dll (00000001 MultiplexerDiagnosticRecorder "
                             "01010000) disabled, couldn't load plugin\r\n");
    st = checkRecorderInstall(game, f4se);
    CHECK(st.installed);
    CHECK(!st.ok);
    CHECK(st.verdict.find("couldn't load plugin") != std::string::npos);

    // Loaded: OK, with the status log and the newest session.
    write(f4se / "f4se.log", "plugin X\\MultiplexerDiagnosticRecorder.dll (00000001 MultiplexerDiagnosticRecorder "
                             "01010000) loaded correctly (handle 7)\n");
    write(f4se / "MultiplexerDiagnosticRecorder.log", "[10:00:00] MultiplexerDiagnosticRecorder 1.1.0 loaded\r\n");
    write(f4se / "MultiplexerDiagnosticRecorder" / "session-20261108-100000-1.jsonl", kStart);
    st = checkRecorderInstall(game, f4se);
    CHECK(st.ok);
    CHECK(!st.newestSession.empty());
    const auto text = formatInstallStatus(st);
    CHECK(text.find("OK: F4SE loaded the recorder") != std::string::npos);
    CHECK(text.find("1.1.0 loaded") != std::string::npos);
}

// Archive diagnostics (recorder 1.2.0): the list as written, what the game received, what it opened.
// The event lines follow what the DLL writes (checked by running it under Wine with a host that reads
// the list with a 1,024-byte buffer, as Fallout4.exe does).
TEST(diagnostics_archive_list_cut_and_what_loaded)
{
    const std::string value = "Fallout4 - Animations.ba2, ModA - Main.ba2, ModB - Main.ba2, ModC - Textures.ba2";
    const std::string cut = value.substr(0, 50); // the game received only this much
    auto line = [](const std::string& json) { return json + "\n"; };
    std::string log = kStart + kPostLoad +
        line(R"({"schema":1,"seq":2,"event":"archive_observers","ini_reads":true,"open_a":true,"open_w":true})") +
        line(R"({"schema":1,"seq":3,"event":"archive_ini","file":"Fallout4.ini","key":"SResourceArchiveList2","length":25,"value":"Fallout4 - Animations.ba2"})") +
        line(R"({"schema":1,"seq":4,"event":"archive_ini","file":"Fallout4Custom.ini","key":"SResourceArchiveList2","length":)" +
             std::to_string(value.size()) + R"(,"value":")" + value + R"("})") +
        line(R"({"schema":1,"seq":5,"event":"archive_ini_read","section":"Archive","key":"SResourceArchiveList2","file":"Fallout4Custom.ini","buffer":51,"returned":50,"truncated":true,"value":")" + cut + R"("})") +
        line(R"({"schema":1,"seq":6,"event":"archive_open","path":"E:\\Fallout 4\\Data\\Fallout4 - Animations.ba2","ok":true,"write":false})") +
        line(R"({"schema":1,"seq":7,"event":"archive_open","path":"E:\\Fallout 4\\Data\\ModA - Main.ba2","ok":true,"write":false})") +
        // Written by a tool, not loaded by the game: no evidence.
        line(R"({"schema":1,"seq":8,"event":"archive_open","path":"E:\\Fallout 4\\Data\\ModC - Textures.ba2","ok":true,"write":true})") +
        line(R"({"schema":1,"seq":9,"event":"archive_handles","stage":"main_menu","method":"snapshot","handles":900,"count":2,"ini_reads_seen":2,"opens_seen":3,"archives":["E:\\Fallout 4\\Data\\Fallout4 - Animations.ba2","E:\\Fallout 4\\Data\\ModA - Main.ba2"]})") +
        kEnd;
    const auto s = parseRecorderLog(log, "archives.jsonl");
    CHECK(s.hasArchiveDiagnostics());
    const auto c = checkArchives(s);
    CHECK(c.observable);
    CHECK_EQ(c.iniFile, std::string("Fallout4Custom.ini"));
    CHECK_EQ(c.iniEntries.size(), size_t(4));
    CHECK(c.truncated);
    CHECK_EQ(c.received, uint64_t(50));
    CHECK_EQ(c.loaded.size(), size_t(2));
    CHECK_EQ(c.missing.size(), size_t(2));
    CHECK_EQ(c.firstMissing, std::string("ModB - Main.ba2"));
    CHECK_EQ(c.firstMissingIndex, size_t(2));
    CHECK_EQ(c.firstMissingOffset, value.find("ModB"));
    CHECK(c.verdict.rfind("FAIL: 2 of 4", 0) == 0);
    const auto findings = analyse(s);
    CHECK(find(findings, "The game read only part of the archive list") != nullptr);
    CHECK(find(findings, "Requested archives did not load") != nullptr);
    const auto report = formatReport(s, findings);
    CHECK(report.find("Runtime verified:     2") != std::string::npos);
    CHECK(report.find("String position:    " + std::to_string(value.find("ModB"))) != std::string::npos);

    // The build's own list is what was requested, when a build is given.
    PackageContext pkg;
    pkg.archiveList = {"Fallout4 - Animations.ba2", "ModA - Main.ba2"};
    const auto withBuild = checkArchives(s, &pkg);
    CHECK(withBuild.missing.empty());
    CHECK(withBuild.verdict.rfind("PASS", 0) == 0);

    // Nothing of the game's own seen opening: the method does not work there, so no verdict is given.
    std::string blind = kStart + line(R"({"schema":1,"seq":2,"event":"archive_observers","ini_reads":false,"open_a":false,"open_w":false})") +
                        line(R"({"schema":1,"seq":3,"event":"archive_ini","file":"Fallout4Custom.ini","key":"SResourceArchiveList2","length":15,"value":"ModA - Main.ba2"})");
    const auto b = checkArchives(parseRecorderLog(blind));
    CHECK(!b.observable);
    CHECK(b.missing.size() == 1 && b.firstMissing.empty());
    CHECK(b.verdict.rfind("cannot verify", 0) == 0);
    // A session from an older recorder has no archive section.
    CHECK(!checkArchives(parseRecorderLog(kStart + kEnd)).available);
}

TEST(diagnostics_archive_limit_plugins_detected)
{
    namespace fs = std::filesystem;
    const auto game = tempDir("archive_limit_fix") / "Fallout 4";
    fs::create_directories(game / "Data" / "F4SE" / "Plugins");
    CHECK(!detectArchiveLimitFix(game).addictol);
    CHECK(detectArchiveLimitFix(game).summary.find("256") != std::string::npos);
    std::ofstream(game / "Data" / "F4SE" / "Plugins" / "Addictol.dll") << "MZ";
    auto f = detectArchiveLimitFix(game);
    CHECK(f.addictol && f.addictolArchiveLimits); // on by default
    std::ofstream(game / "Data" / "F4SE" / "Plugins" / "Addictol.toml") << "[Patches]\nbArchiveLimits = false\n";
    f = detectArchiveLimitFix(game);
    CHECK(f.addictol && !f.addictolArchiveLimits);
    CHECK(f.summary.find("off") != std::string::npos);
}

// Listed archives that are not in Data cannot load whatever the list does: they are reported apart, and
// where loading stops is worked out from the archives that are there (also when the INI read was hidden).
TEST(diagnostics_archives_not_in_data_and_where_loading_stops)
{
    auto line = [](const std::string& json) { return json + "\n"; };
    const std::string value = "Fallout4 - Animations.ba2, Gone - Main.ba2, ModA - Main.ba2, ModB - Main.ba2";
    std::string log = kStart +
        line(R"({"schema":1,"seq":1,"event":"archive_ini","file":"Fallout4Custom.ini","key":"SResourceArchiveList2","length":1,"value":")" + value + R"("})") +
        line(R"({"schema":1,"seq":2,"event":"archive_presence","checked":4,"absent":1,"missing":["Gone - Main.ba2"]})") +
        line(R"({"schema":1,"seq":3,"event":"archive_observers","ini_reads":true,"open_a":true,"open_w":true})") +
        line(R"({"schema":1,"seq":4,"event":"archive_open","path":"D:\\Data\\Fallout4 - Animations.ba2","ok":true,"write":false})") +
        line(R"({"schema":1,"seq":5,"event":"archive_open","path":"D:\\Data\\ModA - Main.ba2","ok":true,"write":false})") + kEnd;
    const auto s = parseRecorderLog(log);
    const auto c = checkArchives(s);
    CHECK(!c.absentInferred);
    CHECK_EQ(c.absent.size(), size_t(1));
    CHECK_EQ(c.missing.size(), size_t(1));
    CHECK_EQ(c.firstMissing, std::string("ModB - Main.ba2"));
    CHECK(c.cutInferred);
    CHECK_EQ(c.cutAfter, value.find("ModA") + std::string("ModA - Main.ba2").size());
    CHECK_EQ(c.cutBefore, value.find("ModB"));
    const auto findings = analyse(s);
    CHECK(find(findings, "Listed archives are not installed") != nullptr);
    CHECK(find(findings, "The game stopped loading the archive list part way") != nullptr);
    // Not in order (a loaded archive after one in Data that did not load): no cut is claimed.
    std::string mixed = kStart +
        line(R"({"schema":1,"seq":1,"event":"archive_ini","file":"Fallout4Custom.ini","key":"SResourceArchiveList2","length":1,"value":")" + value + R"("})") +
        line(R"({"schema":1,"seq":2,"event":"archive_presence","checked":4,"absent":0,"missing":[]})") +
        line(R"({"schema":1,"seq":4,"event":"archive_open","path":"D:\\Data\\Fallout4 - Animations.ba2","ok":true,"write":false})") +
        line(R"({"schema":1,"seq":5,"event":"archive_open","path":"D:\\Data\\ModB - Main.ba2","ok":true,"write":false})") + kEnd;
    CHECK(!checkArchives(parseRecorderLog(mixed)).cutInferred);
}

// The archive loader (proof of concept): the game's read is still cut, but the archives past the cut load.
// That is reported as supplied in full, not as truncation.
TEST(diagnostics_cut_list_supplied_by_the_loader)
{
    auto line = [](const std::string& json) { return json + "\n"; };
    const std::string value = "Fallout4 - Animations.ba2, ModA - Main.ba2, ModB - Main.ba2";
    std::string log = kStart +
        line(R"({"schema":1,"seq":1,"event":"archive_ini","file":"Fallout4Custom.ini","key":"SResourceArchiveList2","length":1,"value":")" + value + R"("})") +
        line(R"({"schema":1,"seq":2,"event":"archive_presence","checked":3,"absent":0,"missing":[]})") +
        line(R"({"schema":1,"seq":3,"event":"archive_ini_read","section":"Archive","key":"sResourceArchiveList2","file":"Fallout4Custom.ini","buffer":31,"returned":30,"truncated":true,"value":")" + value.substr(0, 30) + R"("})") +
        line(R"({"schema":1,"seq":4,"event":"f4se_plugins","dlls":[{"name":"MultiplexerArchiveLoader.dll","loaded":true}],"address_library_file":"x","address_library_present":true})") +
        line(R"({"schema":1,"seq":5,"event":"archive_open","path":"D:\\Data\\Fallout4 - Animations.ba2","ok":true,"write":false})") +
        line(R"({"schema":1,"seq":6,"event":"archive_open","path":"D:\\Data\\ModA - Main.ba2","ok":true,"write":false})") +
        line(R"({"schema":1,"seq":7,"event":"archive_open","path":"D:\\Data\\ModB - Main.ba2","ok":true,"write":false})") + kEnd;
    const auto s = parseRecorderLog(log);
    const auto c = checkArchives(s);
    CHECK(c.truncated);
    CHECK(c.cutCompensated);
    CHECK(c.loader);
    CHECK(c.verdict.rfind("PASS", 0) == 0);
    const auto f = analyse(s);
    CHECK(find(f, "The archive list was supplied in full") != nullptr);
    CHECK(find(f, "The game read only part of the archive list") == nullptr);
}

// A build that relies on the archive loader, and a session where the list arrived cut anyway.
TEST(diagnostics_archive_loader_did_not_supply)
{
    auto line = [](const std::string& json) { return json + "\n"; };
    const std::string value = "Fallout4 - Animations.ba2, ModA - Main.ba2, ModB - Main.ba2";
    std::string log = kStart +
        line(R"({"schema":1,"seq":1,"event":"archive_ini","file":"Fallout4Custom.ini","key":"SResourceArchiveList2","length":1,"value":")" + value + R"("})") +
        line(R"({"schema":1,"seq":2,"event":"archive_presence","checked":3,"absent":0,"missing":[]})") +
        line(R"({"schema":1,"seq":3,"event":"archive_ini_read","section":"Archive","key":"sResourceArchiveList2","file":"Fallout4Custom.ini","buffer":31,"returned":30,"truncated":true,"value":")" + value.substr(0, 30) + R"("})") +
        line(R"({"schema":1,"seq":5,"event":"archive_open","path":"D:\\Data\\Fallout4 - Animations.ba2","ok":true,"write":false})") + kEnd;
    PackageContext pkg;
    pkg.usesArchiveLoader = true;
    const auto f = analyse(parseRecorderLog(log), &pkg);
    const auto* x = find(f, "The archive loader did not supply the archive list");
    CHECK(x != nullptr);
    CHECK(x && x->cause.find("was not loaded") != std::string::npos);
    PackageContext plain;
    CHECK(find(analyse(parseRecorderLog(log), &plain), "The archive loader did not supply") == nullptr);
}

// F4SE writes lines like "plugin 2 allocated 32 bytes from branch pool": not a plugin that failed to load.
TEST(diagnostics_f4se_allocation_lines_are_not_load_failures)
{
    const std::string log = kStart + kPostLoad +
        R"j({"schema":1,"seq":6,"event":"f4se_log","plugin_lines":["plugin 2 allocated 32 bytes from branch pool","plugin E:\\Data\\F4SE\\Plugins\\\\A.dll (00000001 A 00000001) loaded correctly"]})j" "\n" + kEnd;
    for (const auto& f : analyse(parseRecorderLog(log)))
        CHECK(f.title.find("F4SE did not load") == std::string::npos);
}

// Quitting to the desktop: an exit save, the previous exit save deleted, then the game ends without the
// shutdown the recorder sees. Not reported as a possible crash; a session that just stops still is.
TEST(diagnostics_quit_after_exit_save_is_not_a_crash)
{
    auto msg = [](int seq, const std::string& name, const std::string& extra = {}) {
        return R"({"schema":1,"seq":)" + std::to_string(seq) + R"(,"event":"f4se_message","message":")" + name + R"(","type":0)" +
               extra + "}\n";
    };
    const std::string base = kStart + kPostLoad + msg(2, "game_loaded") + msg(3, "pre_load_game", R"(,"save":"Quickstart")") +
                             msg(4, "post_load_game", R"(,"success":true)");
    const std::string quit = base + msg(5, "pre_save_game") + msg(6, "post_save_game") +
                             msg(7, "delete_game", R"(,"save":"Exitsave0_00000000_416C6578_Vault111Cryo_000053_1_2")");
    auto s = parseRecorderLog(quit);
    CHECK(quitAfterExitSave(s));
    const auto f = analyse(s);
    CHECK(find(f, "The game was quit after its exit save") != nullptr);
    CHECK(find(f, "The session ended without a normal exit") == nullptr);
    CHECK(formatReport(s, f).find("quit after the exit save") != std::string::npos);
    // An ordinary save (no exit save deleted) followed by nothing: still a possible crash.
    auto stopped = parseRecorderLog(base + msg(5, "pre_save_game") + msg(6, "post_save_game"));
    CHECK(!quitAfterExitSave(stopped));
    CHECK(find(analyse(stopped), "The session ended without a normal exit") != nullptr);
}

// Startup popups and MCM menus: start-game quests of a build against a Papyrus log, MCM.log and the relink list.
TEST(startup_check_reads_quests_popups_and_mcm_menus)
{
    using fo4mx::BinaryWriter;
    auto root = tempDir("startup_check");
    auto data = root / "Data";
    auto wstr = [](BinaryWriter& w, const std::string& s) {
        w.write(static_cast<uint16_t>(s.size()));
        for (char ch : s)
            w.write(static_cast<uint8_t>(ch));
    };
    // VMAD: one script, optionally one object property naming `object` (file FormID).
    auto vmad = [&](const std::string& script, uint32_t object) {
        BinaryWriter w;
        w.write(static_cast<int16_t>(6));
        w.write(static_cast<int16_t>(2));
        w.write(static_cast<uint16_t>(1));
        wstr(w, script);
        w.write(static_cast<uint8_t>(0));
        w.write(static_cast<uint16_t>(object ? 1 : 0));
        if (object) {
            wstr(w, "Popup");
            w.write(static_cast<uint8_t>(1)); // object
            w.write(static_cast<uint8_t>(1)); // status
            w.write(static_cast<uint16_t>(0));
            w.write(static_cast<int16_t>(-1));
            w.write(object);
        }
        return raw("VMAD", w.take());
    };
    auto qdnam = [](uint16_t flags) {
        return raw("DNAM", {static_cast<uint8_t>(flags & 0xFF), static_cast<uint8_t>(flags >> 8), 0, 0});
    };
    writePlugin(data / "Dummy_Plugin_01.esp", {"Fallout4.esm"},
                {record("QUST", 0x01000800, {zs("EDID", "ModA_Start"), qdnam(1), vmad("ModA:StartScript", 0x01000801)}),
                 record("QUST", 0x01000802, {zs("EDID", "ModA_Broken"), qdnam(1), vmad("ModA:MissingScript", 0)}),
                 record("QUST", 0x01000803, {zs("EDID", "ModA_Running"), qdnam(0x101), vmad("ModA:RunScript", 0)}),
                 record("QUST", 0x01000804, {zs("EDID", "ModA_Later"), qdnam(0), vmad("ModA:LaterScript", 0)}),
                 record("MESG", 0x01000801, {zs("EDID", "ModA_Welcome"), zs("FULL", "Welcome"), u32("DNAM", 1)})});
    std::string map = "# Fallout 4 Multiplexer Renewed FormID map v1\n";
    for (uint32_t id = 0x800; id <= 0x804; ++id) {
        char row[96];
        std::snprintf(row, sizeof(row), "ModA.esp\t%06X\tDummy_Plugin_01.esp\t%06X\tQUST\t\n", id, id);
        map += row;
    }
    writeFile(data / "Multiplexer_FormMap.tsv", map);
    writeFile(data / "Multiplexer_Relinked.tsv",
              "# header\n# header\n# file\twritten\toriginal\tplugin\tlocation\tuse\tbefore\tafter\n"
              "MCM\\Config\\ModA\\config.json\ta\tb\tModA.esp\tpluginRequirements[0]\tMCM pluginRequirements\tModA.esp\t"
              "Dummy_Plugin_01.esp\n"
              "MCM\\Config\\ModA\\config.json\ta\tb\tModA.esp\tline 5\tPlugin|FormID pair\tModA.esp|800\t"
              "Dummy_Plugin_01.esp|800\n");

    StartupCheckInputs in;
    in.exportRoot = root;
    in.loadOrder = loadOrderFromF4seLog("save name is x\nSaving plugin list:\n\t[0]\tFallout4.esm\n\t[1]\tModB.esp\n"
                                        "\t[FE:0]\tLight.esl\n\t[2]\tDummy_Plugin_01.esp\nSaving key input event\n");
    CHECK_EQ(in.loadOrder.full.size(), size_t(3));
    CHECK_EQ(in.loadOrder.light.size(), size_t(1));
    in.papyrusLog =
        "[11/23/2026 - 10:00:00PM] Cannot open store for class \"ModA:MissingScript\", missing file?\n"
        "[11/23/2026 - 10:00:00PM] error: Unable to bind script ModA:MissingScript to ModA_Broken (02000802) because "
        "their base types do not match\n"
        "[11/23/2026 - 10:00:01PM] error: Cannot call Show() on a None object, aborting function call\n"
        "stack:\n"
        "\t[ModB_Quest (01000900)].ModB:Script.OnQuestInit() - \"x.psc\" Line 3\n"
        "[11/23/2026 - 10:00:02PM] Dumping stack 1:\n"
        "\t\t[ModA_Running (02000803)].ModA:RunScript.OnQuestInit() - \"y.psc\" Line 9\n"
        "\t\t\t[::temp1]: \"OnMCMSettingChange|ModA\"\n";
    in.mcmLog = "MCM v1.38\nNumber of mod setting files: 2\nRegistered 30 mod settings in 5 ms.\n"
                "WARNING: ModSetting x has an unknown type and cannot be registered.\n";

    const auto c = checkStartup(in);
    CHECK(c.buildFound);
    CHECK(c.outputsActive);
    CHECK_EQ(c.startupQuests, size_t(3)); // not ModA_Later, which does not start with the game
    CHECK_EQ(c.notStarted, size_t(1));
    CHECK_EQ(c.seenRunning, size_t(1));
    CHECK_EQ(c.withMessageBoxes, size_t(1));
    {
        // The list F4SE writes when a save is loaded reads the same: "(<in the save> -> <now>)", decimal,
        // light plugins at 0xFE000 + their index (1040384 = FE:0).
        auto loaded = in;
        loaded.loadOrder = loadOrderFromF4seLog("loading co-save\nLoading plugin list:\n\t(0 -> 0)\tFallout4.esm\n"
                                                "\t(1 -> 1)\tModB.esp\n\t(1040384 -> 1040384)\tLight.esl\n"
                                                "\t(5 -> 2)\tDummy_Plugin_01.esp\nLoading key input event "
                                                "registrations...\n");
        CHECK_EQ(loaded.loadOrder.full.size(), size_t(3));
        CHECK_EQ(loaded.loadOrder.full[2], std::string("Dummy_Plugin_01.esp"));
        CHECK(loaded.loadOrder.light.size() == 1 && loaded.loadOrder.light[0] == "Light.esl");
        const auto l = checkStartup(loaded);
        CHECK(l.outputsActive);
        CHECK_EQ(l.notStarted, size_t(1));
        CHECK_EQ(l.seenRunning, size_t(1));
        // Without any load order the outputs' records cannot be numbered, but the message boxes a quest
        // holds are still told apart (they are not all FormID 0).
        auto none = in;
        none.loadOrder = {};
        const auto n = checkStartup(none);
        CHECK(!n.outputsActive);
        CHECK_EQ(n.withMessageBoxes, size_t(1));
    }
    const StartupQuest* start = nullptr;
    const StartupQuest* broken = nullptr;
    for (const auto& q : c.quests) {
        if (q.editorId == "ModA_Start")
            start = &q;
        if (q.editorId == "ModA_Broken")
            broken = &q;
    }
    CHECK(start && broken);
    if (start && broken) {
        CHECK_EQ(start->formId, uint32_t(0x02000800));
        CHECK_EQ(start->source, std::string("ModA.esp"));
        CHECK_EQ(start->messageBoxes.size(), size_t(1));
        CHECK_EQ(start->messageBoxes.front().formId, uint32_t(0x02000801));
        CHECK_EQ(start->messageBoxes.front().text, std::string("Welcome"));
        CHECK(broken->state == StartupQuest::State::ScriptMissing);
        CHECK_EQ(broken->failedScript, std::string("ModA:MissingScript"));
    }
    CHECK_EQ(c.failedPopups.size(), size_t(1));
    if (!c.failedPopups.empty()) {
        CHECK_EQ(c.failedPopups.front().plugin, std::string("ModB.esp"));
        CHECK(!c.failedPopups.front().inOutput);
    }
    CHECK_EQ(c.mcmMenus.size(), size_t(1));
    if (!c.mcmMenus.empty()) {
        CHECK_EQ(c.mcmMenus.front().config, std::string("ModA"));
        CHECK_EQ(c.mcmMenus.front().now, std::string("Dummy_Plugin_01.esp"));
        CHECK(c.mcmMenus.front().scriptRegistered);
    }
    CHECK_EQ(c.mcmReferences, size_t(1));
    CHECK_EQ(c.mcm.settingFiles, size_t(2));
    CHECK_EQ(c.mcm.settings, size_t(30));
    CHECK_EQ(c.mcm.warnings.size(), size_t(1));

    const auto text = formatStartupCheck(c);
    CHECK(text.find("NOT STARTED: the game did not find its script: ModA:MissingScript") != std::string::npos);
    CHECK(text.find("ModA_Welcome: \"Welcome\"") != std::string::npos);
    CHECK(text.find("ModB.esp, not compiled") != std::string::npos);
    CHECK(text.find("its script registered for setting changes") != std::string::npos);

    // Missing scripts: without a scanned install they are listed but not looked up.
    CHECK_EQ(c.missingScripts.size(), size_t(1));
    CHECK(c.missingScripts[0].found == MissingScript::Found::NotChecked);
    CHECK_EQ(c.missingScripts[0].path, std::string("scripts\\moda\\missingscript.pex"));
    CHECK_EQ(c.missingScripts[0].objects, size_t(1));
    CHECK(c.missingScripts[0].plugins == std::vector<std::string>{"ModA.esp"}); // its source, not the output
    CHECK(text.find("Not looked up: scan the install first") != std::string::npos);
    {
        // With the scanned install: one script in an archive the game opened past 255, one loose, one in an
        // archive the game did not open, one nowhere.
        auto with = in;
        with.papyrusLog += "Cannot open store for class \"LooseScript\", missing file?\n"
                           "Cannot open store for class \"ModC:Unopened\", missing file?\n"
                           "Cannot open store for class \"Nowhere\", missing file?\n"
                           "Cannot open store for class \"Nowhere\", missing file?\n";
        fo4mx::AssetIndex assets;
        assets.archives.resize(2);
        assets.archives[0].name = "ModA - Main.ba2";
        assets.archives[1].name = "ModC - Main.ba2";
        auto add = [&](const std::string& path, uint32_t archive, const std::string& mod) {
            fo4mx::AssetSource src;
            src.archive = archive;
            src.mod = assets.strings.intern(mod);
            assets.getOrAdd(path).sources.push_back(src);
        };
        add("scripts\\moda\\missingscript.pex", 0, "Mod A");
        add("scripts\\loosescript.pex", fo4mx::kLooseFile, "Loose Mod");
        add("scripts\\modc\\unopened.pex", 1, "Mod C");
        with.assets = &assets;
        std::string loader = "[17:56:11.727 +   0.000s] MultiplexerArchiveLoader 1.1.0 loaded\n";
        for (int i = 1; i <= 300; ++i)
            loader += "[17:57:16.206 +  64.478s] BA2 #" + std::to_string(2 * i - 1) + "  filler" + std::to_string(i) +
                      " - main.ba2  thread 24896  [list]\n[17:57:16.206 +  64.478s] BA2 #" + std::to_string(2 * i) +
                      "  filler" + std::to_string(i) + " - textures.ba2  thread 24896  [list]\n";
        loader += "[17:57:20.000 +  70.000s] BA2 #601  moda - main.ba2  thread 24896  [list]\n";
        with.archiveLoaderLog = loader;
        CHECK_EQ(archivesOpened(loader).size(), size_t(601));
        const auto w = checkStartup(with);
        CHECK(w.assetsChecked && w.loaderLogRead);
        CHECK_EQ(w.generalArchivesOpened, size_t(301));
        CHECK_EQ(w.missingScripts.size(), size_t(4)); // Nowhere once
        auto get = [&](const std::string& name) -> const MissingScript& {
            for (const auto& m : w.missingScripts)
                if (m.name == name)
                    return m;
            return w.missingScripts.front();
        };
        const auto& a = get("ModA:MissingScript");
        CHECK(a.found == MissingScript::Found::InArchive);
        CHECK_EQ(a.archive, std::string("ModA - Main.ba2"));
        CHECK_EQ(a.mod, std::string("Mod A"));
        CHECK(a.archiveOpened);
        CHECK_EQ(a.openedAs, size_t(601));
        CHECK_EQ(a.generalNumber, size_t(301));
        CHECK(get("LooseScript").found == MissingScript::Found::Loose);
        CHECK(get("ModC:Unopened").found == MissingScript::Found::InArchive);
        CHECK(!get("ModC:Unopened").archiveOpened);
        CHECK(get("Nowhere").found == MissingScript::Found::NotShipped);
        CHECK(w.missingScripts.front().name == "Nowhere"); // not shipped first
        const auto t = formatStartupCheck(w);
        CHECK(t.find("not shipped by any mod: 1") != std::string::npos);
        CHECK(t.find("NOT SHIPPED by any mod in the load order") != std::string::npos);
        CHECK(t.find("in ModC - Main.ba2 (Mod C): the game DID NOT OPEN this archive") != std::string::npos);
        CHECK(t.find("opened as archive 601, general archive 301 (past 255)") != std::string::npos);
        CHECK(t.find("loose file, from Loose Mod") != std::string::npos);
        CHECK(t.find("attached to 1 object(s) in ModA.esp") != std::string::npos);
    }

    // The console quest check: the batch asks the game about every start-game quest, by source plugin and
    // Editor ID; its output file says which run.
    CHECK_EQ(c.allQuests.size(), size_t(3));
    CHECK(text.find("Console quest check") != std::string::npos);
    CHECK(text.find("bat Multiplexer_QuestCheck\n") != std::string::npos); // not run yet: how to
    CHECK_EQ(questCheckBatch(c.allQuests),
             std::string("GetQuestRunning ModA_Broken\r\nGetStage ModA_Broken\r\nGetQuestRunning ModA_Running\r\n"
                         "GetStage ModA_Running\r\nGetQuestRunning ModA_Start\r\nGetStage ModA_Start\r\n"));
    {
        auto withConsole = in;
        withConsole.consoleResult = "GetQuestRunning >> 0.00\nGetStage >> 0.00\nGetQuestRunning >> 1.00\n"
                                    "GetStage >> 10.00\nGetQuestRunning >> 0.00\nGetStage >> 20.00\n";
        const auto k = checkStartup(withConsole);
        CHECK(k.consoleRead);
        CHECK_EQ(k.consoleResults, size_t(6));
        CHECK_EQ(k.consoleRunning, size_t(1));
        CHECK_EQ(k.consoleRan, size_t(1));
        CHECK_EQ(k.consoleNotRunning, size_t(1));
        CHECK(k.allQuests[0].console == StartupQuest::Console::NotRunning); // ModA_Broken
        CHECK(k.allQuests[1].console == StartupQuest::Console::Running);
        CHECK_EQ(k.allQuests[1].stage, 10);
        CHECK(k.allQuests[2].console == StartupQuest::Console::Ran);
        const auto t = formatStartupCheck(k);
        CHECK(t.find("Not running, by mod (1 mod(s)):\n  ModA.esp\n") != std::string::npos);
        CHECK(t.find("ModA_Broken  not running, no stage (its script could not attach: see below)") !=
              std::string::npos);
        CHECK(t.find("answers were found") == std::string::npos); // all six read
    }
    {
        // Written into the game folder (rewritten only when it changes), and a result older than the build left out.
        const auto game = tempDir("startup_check_game");
        std::string note;
        CHECK(writeQuestCheckBatch(game / kQuestCheckBatch, c, note));
        CHECK(note.find("written") != std::string::npos);
        CHECK(writeQuestCheckBatch(game / kQuestCheckBatch, c, note));
        CHECK(note.find("written") == std::string::npos); // unchanged: left alone
        writeFile(game / kQuestCheckResult, "GetQuestRunning >> 1.00\n");
        std::filesystem::last_write_time(game / kQuestCheckResult,
                                         std::filesystem::last_write_time(data / "Multiplexer_FormMap.tsv") -
                                             std::chrono::hours(1));
        CHECK(loadQuestCheckResult(game / kQuestCheckResult, root, note).empty());
        CHECK(note.find("older than this build") != std::string::npos);
        std::filesystem::last_write_time(game / kQuestCheckResult,
                                         std::filesystem::last_write_time(data / "Multiplexer_FormMap.tsv") +
                                             std::chrono::hours(1));
        CHECK_EQ(loadQuestCheckResult(game / kQuestCheckResult, root, note), std::string("GetQuestRunning >> 1.00\n"));
        CHECK(loadQuestCheckResult(game / "none.txt", root, note).empty());

        // The result is looked for beyond the game folder (the newest wins), and a file picked by hand counts.
        const auto mo2 = tempDir("startup_check_mo2");
        const auto places = questCheckResultPlaces(game, mo2, game / "picked.txt");
        CHECK_EQ(places.front(), game / "picked.txt");
        CHECK(std::find(places.begin(), places.end(), game / "Data" / kQuestCheckResult) != places.end());
        CHECK(std::find(places.begin(), places.end(), mo2 / "overwrite" / kQuestCheckResult) != places.end());
        std::string searched;
        CHECK_EQ(findQuestCheckResult(places, searched), game / kQuestCheckResult);
        CHECK(searched.find(fo4mx::pathToUtf8(mo2 / "overwrite")) != std::string::npos);
        writeFile(mo2 / "overwrite" / kQuestCheckResult, "GetStage >> 10.00\n");
        std::filesystem::last_write_time(mo2 / "overwrite" / kQuestCheckResult,
                                         std::filesystem::last_write_time(game / kQuestCheckResult) +
                                             std::chrono::hours(1));
        CHECK_EQ(findQuestCheckResult(places, searched), mo2 / "overwrite" / kQuestCheckResult);
        writeFile(game / "picked.txt", "GetStage >> 20.00\n");
        std::filesystem::last_write_time(game / "picked.txt",
                                         std::filesystem::last_write_time(game / kQuestCheckResult) +
                                             std::chrono::hours(2));
        CHECK_EQ(findQuestCheckResult(places, searched), game / "picked.txt");
    }

    // Without the outputs in the load order the log cannot name their records, and the check says so.
    in.loadOrder = {};
    const auto noOrder = checkStartup(in);
    CHECK(!noOrder.outputsActive);
    CHECK(formatStartupCheck(noOrder).find("not in the load order") != std::string::npos);
}

// ---- Overwritten changes: a plugin's changes the winning versions do not hold ------------------------------

#include "engine/OverwrittenChanges.hpp"

TEST(overwritten_changes_names_the_later_plugins)
{
    using namespace fo4mx;
    Session s;
    auto add = [&](const std::string& name, std::vector<PluginIndex> masters) {
        PluginInfo p;
        p.index = static_cast<PluginIndex>(s.plugins.size());
        p.name = name;
        p.key = name;
        for (auto& c : p.key)
            c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        p.active = true;
        p.masters = std::move(masters);
        char hex[8];
        std::snprintf(hex, sizeof(hex), "%02X", unsigned(p.index));
        p.loadOrderHex = hex;
        s.loadOrder.push_back(p.index);
        s.plugins.push_back(std::move(p));
    };
    add("Fallout4.esm", {});          // 0
    add("Skills.esp", {0});           // 1: the mod that "doesn't work"
    add("Skills Patch.esp", {0, 1});  // 2: made for it
    add("Perk Tweaks.esp", {0});      // 3: loads later, made without it
    add("Skills - Fix.esp", {0, 1});  // 4: made with it, changes it on purpose

    ConflictReport report;
    auto change = [](PluginIndex source, ChangeStatus status, PluginIndex lostAt, std::vector<PluginIndex> keptBy = {}) {
        TracedChange t;
        t.field = "Record Flags";
        t.before = "0x00000000";
        t.after = "0x00000004";
        t.source = source;
        t.status = status;
        t.lostAt = lostAt;
        t.keptBy = std::move(keptBy);
        return t;
    };
    ConflictEntry perk;
    perk.key = FormKey{0, 0x4A09F};
    perk.sig = Signature("PERK");
    perk.chain = {0, 1, 2, 3};
    perk.winner = 3;
    perk.changes = {change(1, ChangeStatus::OmittedLater, 3, {2}), change(2, ChangeStatus::OmittedLater, 3),
                    change(1, ChangeStatus::Survives, kInvalidPlugin)};
    ConflictEntry perk2 = perk;
    perk2.key = FormKey{0, 0x4A0A9};
    perk2.changes = {change(1, ChangeStatus::OmittedLater, kInvalidPlugin)}; // no lostAt: the winner
    ConflictEntry list = perk; // a list a build merges: the change is in the merged version
    list.key = FormKey{0, 0x9000};
    list.sig = Signature("FLST");
    list.changes = {change(2, ChangeStatus::OmittedLater, 3)};
    list.changes[0].inMerged = true;
    ConflictEntry book;
    book.key = FormKey{0, 0x1234};
    book.sig = Signature("BOOK");
    book.chain = {0, 1, 4};
    book.winner = 4;
    book.changes = {change(1, ChangeStatus::Replaced, 4)};
    ConflictEntry other; // changes by plugins unrelated to it are not counted
    other.chain = {0, 3};
    other.winner = 3;
    other.changes = {change(3, ChangeStatus::Survives, kInvalidPlugin)};
    report.entries = {perk, perk2, list, book, other};

    auto r = findOverwrittenChanges(s, &report, "skills.ESP");
    CHECK(r.found && r.analysed);
    CHECK_EQ(r.madeFor.size(), size_t(2));
    CHECK_EQ(r.records, size_t(4));
    CHECK_EQ(r.changes, size_t(6));
    CHECK_EQ(r.merged, size_t(1));
    CHECK_EQ(r.mergedRecords, size_t(1));
    CHECK_EQ(r.lost, size_t(4));
    CHECK_EQ(r.lostRecords, size_t(3));
    CHECK_EQ(r.overwriters.size(), size_t(2));
    const auto& tweaks = r.overwriters[0];
    CHECK_EQ(tweaks.plugin, PluginIndex(3));
    CHECK_EQ(tweaks.records, size_t(2));
    CHECK_EQ(tweaks.changes, size_t(2));
    CHECK_EQ(tweaks.patchChanges, size_t(1));
    CHECK_EQ(tweaks.deliberate, size_t(0));
    CHECK_EQ(tweaks.keptBefore.at(2), size_t(1));
    CHECK_EQ(tweaks.types.at("PERK"), size_t(2));
    CHECK_EQ(r.overwriters[1].plugin, PluginIndex(4));
    CHECK_EQ(r.overwriters[1].deliberate, size_t(1));

    const auto text = formatOverwrittenChanges(s, r, "Skills.esp");
    CHECK(text.find("Overwritten by plugins made without it") != std::string::npos);
    CHECK(text.find("Perk Tweaks.esp [03]") != std::string::npos);
    CHECK(text.find("Kept until it loads by: Skills Patch.esp") != std::string::npos);
    CHECK(text.find("Changed by plugins made with it as a master") != std::string::npos);
    CHECK(text.find("Load the plugins in the first list before Skills.esp") != std::string::npos);
    CHECK(text.find("1 more change, in 1 record (lists") != std::string::npos);

    // A change the build carried (Compatibility Patch) is counted apart, not as overwritten.
    {
        auto carriedReport = report;
        carriedReport.entries[0].changes[0].changeId = "carried-1";
        const std::unordered_set<std::string> carried{"carried-1"};
        const auto c = findOverwrittenChanges(s, &carriedReport, "Skills.esp", true, &carried);
        CHECK_EQ(c.carried, size_t(1));
        CHECK_EQ(c.lost, size_t(3));
        CHECK(formatOverwrittenChanges(s, c, "Skills.esp").find("the last build carried them") != std::string::npos);
        CHECK(changesCarriedByBuild(nullptr, nullptr, true).empty());
    }
    // Without the patches' changes; a plugin that is not active; no analysis yet.
    CHECK_EQ(findOverwrittenChanges(s, &report, "Skills.esp", false).lost, size_t(3));
    CHECK(!findOverwrittenChanges(s, &report, "Missing.esp").found);
    const auto none = findOverwrittenChanges(s, nullptr, "Skills.esp");
    CHECK(none.found && !none.analysed);
    CHECK(formatOverwrittenChanges(s, none, "Skills.esp").find("has not run yet") != std::string::npos);
}

TEST(startup_refs_counts_placed_references_from_headers_up_to_a_record)
{
    using namespace fo4mx::fixtures;
    const auto dir = tempDir("startup_refs");
    // Own index 01 (one master): a new interior cell with two persistent and one temporary reference,
    // and an override of a master's reference.
    writePlugin(dir / "Refs.esp", {"Fallout4.esm"},
                {record("CELL", 0x01000800, {zs("EDID", "TestCell")}),
                 record("REFR", 0x01000801, {u32("NAME", 0x0000003B)}, fo4mx::RecordFlags::Persistent),
                 record("REFR", 0x01000802, {u32("NAME", 0x0000003B)}, fo4mx::RecordFlags::Persistent),
                 record("REFR", 0x01000803, {u32("NAME", 0x0000003B)}),
                 record("REFR", 0x00012345, {u32("NAME", 0x0000003B)})});
    const auto all = fo4mx::diagnostics::countPluginRefs(dir / "Refs.esp");
    CHECK(all.found);
    CHECK_EQ(all.masters, 1u);
    CHECK_EQ(all.all.records, uint64_t(5));
    CHECK_EQ(all.all.newRecords, uint64_t(4));
    CHECK_EQ(all.all.newRefs, uint64_t(3));
    CHECK_EQ(all.all.newPersistent, uint64_t(2));
    CHECK_EQ(all.all.overrideRefs, uint64_t(1));
    const auto upTo = fo4mx::diagnostics::countPluginRefs(dir / "Refs.esp", 0x000802);
    CHECK(upTo.stopFound);
    CHECK_EQ(upTo.beforeStop.newRefs, uint64_t(1)); // 0801 only: the stop record itself is not counted
    CHECK_EQ(upTo.beforeStop.records, uint64_t(2));
    CHECK(fo4mx::diagnostics::formatRefCounts(std::vector<fo4mx::diagnostics::PluginRefCounts>{all}).find("Refs.esp\t1\t0\t0") != std::string::npos);
}

// The Pointer Handle Limit Fix (FalloutHandleCapRaise): found in Data\F4SE\Plugins; its log says whether the
// pool of reference handles was raised, and how many were in use.
TEST(handle_cap_raise_is_found_and_its_log_read)
{
    const auto game = std::filesystem::temp_directory_path() / "fo4mx_handles" / "Fallout 4";
    std::filesystem::remove_all(game.parent_path());
    CHECK(!fo4mx::diagnostics::detectHandleCapRaise(game).installed);
    std::filesystem::create_directories(game / "Data" / "F4SE" / "Plugins");
    std::ofstream(game / "Data" / "F4SE" / "Plugins" / "FalloutHandleCapRaise.dll") << "MZ";
    const auto found = fo4mx::diagnostics::detectHandleCapRaise(game);
    CHECK(found.installed);
    CHECK_EQ(found.dll.filename().string(), std::string("FalloutHandleCapRaise.dll"));

    const std::string applied =
        "[12:00:01] FalloutHandleCapRaise 1.0.2 loading\r\n"
        "[12:00:01] configuration: VerboseLogging=0 SampleSize=16\r\n"
        "[12:00:01] SUCCESS: reference-handle slots raised 2,097,152 -> 4,194,304 (22 index bits, five age bits / 32 "
        "generations, stock refcount and valid-bit ABI preserved).\r\n"
        "[12:04:10] handle usage: inUse=1830211/4194304 free=2364093 aboveVanilla=0 highest=none playerCompat=ok "
        "(rolling locked snapshot)\r\n"
        "[12:09:10] handle usage: inUse=2151000/4194304 free=2043304 aboveVanilla=53848 highest=20D658 "
        "playerCompat=ok (rolling locked snapshot)\r\n";
    const auto a = fo4mx::diagnostics::parseHandleLog(applied);
    CHECK(a.raised);
    CHECK_EQ(a.version, std::string("1.0.2"));
    CHECK_EQ(a.pool, uint64_t(4194304));
    CHECK_EQ(a.samples.size(), size_t(2));
    CHECK_EQ(a.samples[0].inUse, uint64_t(1830211));
    CHECK_EQ(a.samples[1].aboveVanilla, uint64_t(53848));
    CHECK_EQ(a.samples[1].when, std::string("[12:09:10]"));
    CHECK_EQ(a.peak, uint64_t(2151000));
    const auto text = fo4mx::diagnostics::formatHandleLog(a);
    CHECK(text.find("Applied") != std::string::npos);
    CHECK(text.find("2,151,000 of 4,194,304") != std::string::npos);
    CHECK(text.find("more than the game's own pool") != std::string::npos);

    const auto blocked = fo4mx::diagnostics::parseHandleLog(
        "FalloutHandleCapRaise 1.0.2 loading\n"
        "Addictol's legacy CreateHandle hook prevents the handle-limit increase. Update Addictol to 1.5.0 or newer, "
        "or set [Warnings] bReferenceHandleLimit = false in the active Addictol TOML configuration, then restart the "
        "game.\n");
    CHECK(!blocked.raised);
    CHECK(blocked.addictolBlocks);
    CHECK(fo4mx::diagnostics::formatHandleLog(blocked).find("NOT APPLIED") != std::string::npos);

    const auto aborted = fo4mx::diagnostics::parseHandleLog(
        "FalloutHandleCapRaise 1.0.2 loading\n"
        "ABORT: 3 code or audited object-clear sites do not match stock bytes.\n"
        "The executable differs from the verified build, or another mod patches the same handle-manager code. No "
        "changes made.\n");
    CHECK(!aborted.raised);
    CHECK_EQ(aborted.aborts.size(), size_t(1));
    CHECK(fo4mx::diagnostics::formatHandleLog(aborted).find("NOT APPLIED") != std::string::npos);
    CHECK(fo4mx::diagnostics::formatHandleLog(fo4mx::diagnostics::parseHandleLog("")).find("No usage reports yet") != std::string::npos);
    std::filesystem::remove_all(game.parent_path());
}

// A Papyrus log of many gigabytes is read in part: the last (or first) bytes, on whole lines.
TEST(large_logs_are_read_in_part_on_whole_lines)
{
    const auto f = std::filesystem::temp_directory_path() / "fo4mx_biglog.log";
    {
        std::ofstream o(f, std::ios::binary);
        for (int i = 0; i < 1000; ++i)
            o << "[time] error: line " << i << "\n";
    }
    bool clipped = true;
    const auto whole = fo4mx::diagnostics::readLogPart(f, true, 1 << 20, &clipped);
    CHECK(!clipped);
    CHECK(whole.find("line 0\n") != std::string::npos && whole.find("line 999\n") != std::string::npos);
    const auto tail = fo4mx::diagnostics::readLogPart(f, true, 100, &clipped);
    CHECK(clipped);
    CHECK(tail.size() <= 100);
    CHECK(tail.rfind("line 999\n") != std::string::npos);
    CHECK(tail.rfind("[time]", 0) == 0); // starts on a whole line
    const auto head = fo4mx::diagnostics::readLogPart(f, false, 100, &clipped);
    CHECK(clipped);
    CHECK(head.rfind("[time] error: line 0\n", 0) == 0);
    CHECK(head.back() == '\n'); // ends on a whole line
    std::filesystem::remove(f);
}

// The console's output for a quest check batch: answers in batch order, put back in step by an echoed command
// or an error that names an ID.
TEST(startup_quest_check_reads_the_console_output)
{
    const std::vector<std::string> ids = {"ModA_One", "ModA_Two", "ModA_Three"};
    size_t matched = 0;
    // Plain answers.
    auto a = readQuestCheckOutput(ids, "GetQuestRunning >> 1.00\r\nGetStage >> 5.00\r\nGetQuestRunning >> 0.00\r\n"
                                       "GetStage >> 0.00\r\nGetQuestRunning >> 1.00\r\nGetStage >> 0.00\r\n", matched);
    CHECK_EQ(matched, size_t(6));
    CHECK(a[0].running == 1 && a[0].stage == 5);
    CHECK(a[1].running == 0 && a[1].stage == 0);
    CHECK(a[2].running == 1 && a[2].stage == 0);

    // An unknown ID: the console's error names it and gives no answer for its two commands; the next answers
    // go to the quests after it.
    a = readQuestCheckOutput(ids,
                             "GetQuestRunning >> 1.00\nGetStage >> 5.00\n"
                             "Script command \"GetQuestRunning\" error: 'ModA_Two' not found for parameter Quest.\n"
                             "Script command \"GetStage\" error: 'ModA_Two' not found for parameter Quest.\n"
                             "GetQuestRunning >> 0.00\nGetStage >> 30.00\n",
                             matched);
    CHECK_EQ(matched, size_t(4));
    CHECK(a[1].notFound);
    CHECK(a[1].running == -1);
    CHECK(a[2].running == 0 && a[2].stage == 30);

    // Echoed commands: each answer goes to the quest its command named, whatever came before.
    a = readQuestCheckOutput(ids, "getquestrunning ModA_Three\nGetQuestRunning >> 1.00\nGetStage ModA_Three\n"
                                  "GetStage >> 7.00\n", matched);
    CHECK_EQ(matched, size_t(2));
    CHECK(a[0].running == -1);
    CHECK(a[2].running == 1 && a[2].stage == 7);

    // Other console output in between is ignored; an Editor ID the console cannot take uses the FormID.
    a = readQuestCheckOutput(ids, "Some other line\nGetPos >> 12.00\nGetQuestRunning >> 1.00\n", matched);
    CHECK_EQ(matched, size_t(1));
    CHECK(a[0].running == 1);
    StartupQuest q;
    q.editorId = "Bad Name";
    q.formId = 0x02000801;
    CHECK_EQ(questConsoleId(q), std::string("02000801"));
    q.editorId = "Good_Name";
    CHECK_EQ(questConsoleId(q), std::string("Good_Name"));
}


// xEdit: found in Mod Organizer 2's executables list and beside the game, started through MO2's portable
// instance by its title, and its Check for Errors messages read with the mod behind each output record.
TEST(xedit_found_started_and_its_check_read)
{
    const auto ini = std::string("[General]\ngamePath=@ByteArray(C:\\\\Games\\\\Fallout 4)\n\n[customExecutables]\n"
                                 "1\\arguments=\n1\\binary=C:/Tools/FO4Edit/FO4Edit.exe\n1\\title=FO4Edit\n"
                                 "2\\binary=C:/Games/Fallout 4/f4se_loader.exe\n2\\title=F4SE\nsize=2\n\n[Settings]\n"
                                 "3\\binary=C:/Not/This.exe\n");
    const auto exes = mo2Executables(ini);
    CHECK_EQ(exes.size(), size_t(2));
    CHECK(exes[0].first == "FO4Edit" && fo4mx::pathToUtf8(exes[0].second) == "C:/Tools/FO4Edit/FO4Edit.exe");
    CHECK(isXEditName("C:/x/FO4Edit64.exe") && isXEditName("XEDIT.EXE") && !isXEditName("f4se_loader.exe"));

    // An MO2 portable instance with xEdit in a folder of its own, listed by title.
    auto root = tempDir("xedit_find");
    const auto instance = root / "MO2";
    const auto game = root / "Fallout 4";
    std::filesystem::create_directories(instance / "tools" / "FO4Edit");
    std::filesystem::create_directories(game / "Data");
    writeFile(instance / "ModOrganizer.exe", "");
    writeFile(instance / "tools" / "FO4Edit" / "FO4Edit.exe", "");
    writeFile(game / "xEdit.exe", "");
    writeFile(instance / "ModOrganizer.ini",
              "[customExecutables]\n1\\binary=" + fo4mx::pathToUtf8(instance / "tools" / "FO4Edit" / "FO4Edit.exe") +
                  "\n1\\title=FO4Edit 4.1\nsize=1\n");
    fo4mx::ResolvedInstall install;
    install.config.kind = fo4mx::InstallKind::ModOrganizer2;
    install.config.mo2Path = instance;
    install.gamePath = game;
    const auto found = findXEdit(&install, {});
    CHECK_EQ(found.size(), size_t(2));
    CHECK(found[0].mo2Title == "FO4Edit 4.1" && found[0].from == "Mod Organizer 2");
    CHECK(found[1].exe.filename() == "xEdit.exe");
    auto launch = xEditLaunch(found[0], &install);
    CHECK(launch.program.filename() == "ModOrganizer.exe");
    CHECK(launch.args.size() == 1 && launch.args[0] == "moshortcut://:FO4Edit 4.1");
    launch = xEditLaunch(found[1], &install); // not in MO2's list: cannot see the mods
    CHECK(launch.program.empty() && launch.note.find("executables") != std::string::npos);
    install.config.kind = fo4mx::InstallKind::Vortex;
    launch = xEditLaunch(found[1], &install);
    CHECK(launch.program == found[1].exe && launch.args == std::vector<std::string>{"-fo4"});
    writeFile(instance / "tools" / "FO4Edit" / "FO4Edit_log.txt", "log");
    CHECK(newestXEditLog(found).filename() == "FO4Edit_log.txt");

    // The check: an output with an unresolved reference in its own record and a NULL one in an override, and
    // a light output; a source mod's plugin with one error.
    std::vector<fo4mx::FormMapping> map(2);
    map[0].outputPlugin = "Dummy_Plugin_01.esp";
    map[0].objectId = 0x000801;
    map[0].sourcePlugin = "Guns.esp";
    map[0].sourceObjectId = 0x000ABC;
    map[0].editorId = "GunsRifle";
    map[1].outputPlugin = "Dummy_Plugin_02.esp";
    map[1].objectId = 0x805;
    map[1].sourcePlugin = "Armor.esp";
    map[1].sourceObjectId = 0x000123;
    const std::string log = "[00:00] Background Loader: finished\n"
                            "Checking for Errors in [0A] Dummy_Plugin_01.esp\n"
                            "GunsRifle \"Rifle\" [WEAP:0A000801]\n"
                            "    WEAP \\ KWDA - Keywords \\ #0 -> [0A00ABCD] < Error: Could not be resolved >\n"
                            "ErrorSound [SNDR:0001F669]\n"
                            "    SNDR \\ CNAM - Descriptor -> Found a NULL reference, expected: SNDD\n"
                            "Done: Checking for Errors, Processed Records: 120, Errors found: 2, Elapsed Time: 00:01\n"
                            "Checking for Errors in [FE:003] Dummy_Plugin_02.esp\n"
                            "Vest [ARMO:FE003805]\n"
                            "    ARMO \\ RNAM - Race -> [00013747] < Error: Could not be resolved >\n"
                            "Done: Checking for Errors, Processed Records: 4, Errors found: 1, Elapsed Time: 00:00\n"
                            "Checking for Errors in [0B] Guns.esp\n"
                            "GunsRifle [WEAP:0B000ABC]\n"
                            "    WEAP \\ KWDA - Keywords \\ #0 -> [0B00DDDD] < Error: Could not be resolved >\n"
                            "Done: Checking for Errors, Processed Records: 9, Errors found: 1, Elapsed Time: 00:00\n";
    const auto c = readXEditCheck(log, map);
    CHECK(c.recognised);
    CHECK_EQ(c.plugins.size(), size_t(3));
    CHECK_EQ(c.reportedErrors, size_t(4));
    CHECK_EQ(c.errors.size(), size_t(4));
    CHECK_EQ(c.inOutputs, size_t(3));
    CHECK_EQ(c.translated, size_t(2));
    CHECK(c.errors[0].source == "Guns.esp" && c.errors[0].editorId == "GunsRifle" && c.errors[0].ownRecord);
    CHECK(c.errors[0].field == "KWDA - Keywords \\ #0");
    CHECK(!c.errors[1].ownRecord && c.errors[1].source.empty()); // an override of Fallout4.esm's record
    CHECK(c.errors[2].source == "Armor.esp");                     // the light output, FE:003
    CHECK(!c.errors[3].inOutput);
    CHECK_EQ(c.byKind.at("[…] < Error: Could not be resolved >"), size_t(3));
    CHECK_EQ(c.bySource.at("Guns.esp"), size_t(1));
    const auto text = formatXEditCheck(c);
    CHECK(text.find("4 errors, 3 in the build's output plugins (2 traced") != std::string::npos);
    CHECK(text.find("From Guns.esp [WEAP:000ABC] GunsRifle") != std::string::npos);
    CHECK(text.find("An override the output makes of another plugin's record.") != std::string::npos);
    CHECK(formatXEditCheck(readXEditCheck("nothing here", map)).find("No \"Check for Errors\"") != std::string::npos);
}

// The app never goes online (the mod page's rules): no networking API in the sources or the libraries linked.
TEST(app_has_no_networking_code)
{
    const std::filesystem::path root(FO4MX_SOURCE_DIR);
    std::vector<std::filesystem::path> files{root / "CMakeLists.txt", root / "tests" / "CMakeLists.txt"};
    for (const char* dir : {"src", "cmake"})
        for (const auto& e : std::filesystem::recursive_directory_iterator(root / dir))
            if (e.is_regular_file())
                files.push_back(e.path());
    size_t read = 0;
    for (const auto& file : files) {
        const auto ext = file.extension();
        if (ext != ".cpp" && ext != ".hpp" && ext != ".h" && ext != ".txt" && ext != ".cmake")
            continue;
        std::ifstream in(file, std::ios::binary);
        const auto text = fo4mx::toLower(std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>()));
        ++read;
        for (const char* api : {"winhttp", "wininet", "urlmon", "urldownloadto", "winsock2.h", "curl/curl.h", "libcurl",
                                "qnetwork", "qtcpsocket", "qt6::network", "sys/socket.h"})
            if (text.find(api) != std::string::npos) {
                std::printf("  %s uses %s\n", fo4mx::pathToUtf8(file).c_str(), api);
                CHECK(false);
            }
    }
    CHECK(read > 100);
}

// A path becomes text only through pathToUtf8(): on Windows path::string() converts to the system code page and
// throws for a letter outside it (a user folder with such a name stopped the app at start). The game plug-ins
// are not checked: they have no pathToUtf8 of their own to use.
TEST(paths_become_text_as_utf8_only)
{
    size_t files = 0;
    for (const char* dir : {"core", "gui", "cli"})
        for (const auto& e : std::filesystem::recursive_directory_iterator(std::filesystem::path(FO4MX_SOURCE_DIR) / "src" / dir)) {
            const auto ext = e.path().extension();
            if (!e.is_regular_file() || (ext != ".cpp" && ext != ".hpp"))
                continue;
            ++files;
            std::ifstream in(e.path(), std::ios::binary);
            const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
            for (const char* call : {".string()", ".generic_string()"})
                if (text.find(call) != std::string::npos) {
                    std::printf("  %s uses path%s\n", fo4mx::pathToUtf8(e.path()).c_str(), call);
                    CHECK(false);
                }
        }
    CHECK(files > 100);
}

// The log file: any folder name, older files kept, a full or missing folder never an exception.
TEST(log_file_opens_in_any_folder_and_keeps_older_ones)
{
    const auto dir = fo4mx::fixtures::tempDir("logfile") / fo4mx::utf8ToPath("Пользователь 用户 é");
    const auto file = dir / "logs" / "multiplexer.log";
    {
        auto sink = fo4mx::log::fileSink(file, 200, 2);
        CHECK(sink != nullptr);
        spdlog::logger logger("t", sink);
        logger.set_pattern("%v");
        for (int i = 0; i < 40; ++i)
            logger.info("line {:02}", i); // 8 bytes each (9 on Windows)
        logger.flush();
        // Reset empties the log while it is open (after it was rotated): what follows starts at its beginning.
        std::ofstream(file, std::ios::trunc).close();
        logger.info("line 39");
        logger.flush();
        CHECK(std::filesystem::file_size(file) < 10);
    }
    const auto read = [](const std::filesystem::path& p) {
        std::ifstream in(p, std::ios::binary);
        return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    };
    CHECK(read(file).find("line 39") != std::string::npos);
    CHECK(read(file).size() <= 200);
    CHECK(!read(dir / "logs" / "multiplexer.1.log").empty());
    CHECK(!std::filesystem::exists(dir / "logs" / "multiplexer.3.log"));
    // Opened again: added to, not emptied.
    const auto before = read(file).size();
    {
        auto sink = fo4mx::log::fileSink(file, 100000, 2);
        spdlog::logger logger("t", sink);
        logger.info("again");
    }
    CHECK(read(file).size() > before);
    // A folder that cannot be made (a file is in the way): no log, no exception.
    CHECK(fo4mx::log::fileSink(file / "below" / "x.log", 100, 2) == nullptr);
}

// MSVC refuses a single string literal over 16,380 bytes (C2026), which the Linux build never notices: every
// raw string in the sources stays under it (split a long one into adjacent literals: )" R"( ).
TEST(raw_strings_fit_msvc_limit)
{
    size_t files = 0;
    for (const auto& e : std::filesystem::recursive_directory_iterator(std::filesystem::path(FO4MX_SOURCE_DIR) / "src")) {
        const auto ext = e.path().extension();
        if (!e.is_regular_file() || (ext != ".cpp" && ext != ".hpp" && ext != ".inc"))
            continue;
        ++files;
        std::ifstream in(e.path(), std::ios::binary);
        const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        for (size_t at = text.find("R\"("); at != std::string::npos; at = text.find("R\"(", at + 3)) {
            const auto end = text.find(")\"", at + 3);
            if (end == std::string::npos)
                break;
            const size_t size = end - (at + 3);
            if (size >= 16000)
                std::fprintf(stderr, "%s: a raw string of %zu bytes\n", e.path().string().c_str(), size);
            CHECK(size < 16000);
            at = end;
        }
    }
    CHECK(files > 50);
}

TEST(game_version_matched_with_the_runtime_chosen)
{
    using fo4mx::RuntimeProfile;
    CHECK(fo4mx::runtimeOfGameVersion("1.10.163.0") == RuntimeProfile::OldGen_1_10_163);
    CHECK(fo4mx::runtimeOfGameVersion("1.10.138.0") == RuntimeProfile::OldGen_1_10_163);
    CHECK(fo4mx::runtimeOfGameVersion("1.10.980.0") == RuntimeProfile::NextGen);
    CHECK(fo4mx::runtimeOfGameVersion("1.10.984") == RuntimeProfile::NextGen);
    CHECK(fo4mx::runtimeOfGameVersion("1.11.191.0") == RuntimeProfile::NextGen);
    CHECK(!fo4mx::runtimeOfGameVersion("unknown"));
    CHECK(!fo4mx::runtimeOfGameVersion(""));
    CHECK(!fo4mx::runtimeOfGameVersion("2.0"));
    CHECK(fo4mx::runtimeMismatch(RuntimeProfile::OldGen_1_10_163, "1.10.163.0").empty());
    CHECK(fo4mx::runtimeMismatch(RuntimeProfile::NextGen, "1.11.191.0").empty());
    CHECK(fo4mx::runtimeMismatch(RuntimeProfile::NextGen, "unknown").empty());
    CHECK(fo4mx::runtimeMismatch(RuntimeProfile::OldGen_1_10_163, "1.11.191.0").find("choose Next Gen") !=
          std::string::npos);
    CHECK(fo4mx::runtimeMismatch(RuntimeProfile::NextGen, "1.10.163.0").find("choose Old Gen") != std::string::npos);
    CHECK(fo4mx::runtimeMismatch(RuntimeProfile::OldGen_1_10_163, "1.10.138.0").find("targets 1.10.163") !=
          std::string::npos);
}

// "Unbound native function": a mod's scripts calling a DLL that is not loaded. Grouped by the calling script
// (the first in the stack, also when a warning comes between the error and its stack), with the rate; and a
// script whose errors fill the log is named.
TEST(papyrus_log_names_scripts_whose_dll_is_missing)
{
    std::string log = "[12/20/2026 - 10:12:42PM] Papyrus log opened (PC-64)\n";
    for (int i = 0; i < 20; ++i) {
        const std::string t = "[12/20/2026 - 10:24:" + std::string(i < 10 ? "0" : "") + std::to_string(i) + "PM] ";
        log += t + "error: Unbound native function \"" + (i % 4 ? "ConsumeKeyPresses" : "PopStrike") + "\" called\n";
        log += t + "warning: Assigning None to a non-object variable named \"::temp1\"\n";
        log += "stack:\n\t[VBC_ControllerQuest (FE217800)].vbc_controllerquestscript.PollButtons() - "
               "\"D:/src/VBC_ControllerQuestScript.psc\" Line 10\n"
               "\t[VBC_ControllerQuest (FE217800)].vbc_controllerquestscript.OnTimer() - "
               "\"D:/src/VBC_ControllerQuestScript.psc\" Line 20\n";
    }
    log += "[12/20/2026 - 10:25:00PM] error: Cannot call Value() on a None object, aborting function call\n"
           "stack:\n\t[Other (01000800)].OtherScript.Run() - \"OtherScript.psc\" Line 1\n";
    const auto r = translatePapyrusLog(log, RuntimeLoadOrder{}, {}, {},
                                       [](const std::string& pex) {
                                           return pex == "scripts\\vbc_controllerquestscript.pex"
                                                      ? std::string("Vertibird Combat")
                                                      : std::string();
                                       });
    CHECK_EQ(r.unbound.size(), size_t(1));
    CHECK_EQ(r.unbound[0].script, std::string("vbc_controllerquestscript"));
    CHECK_EQ(r.unbound[0].mod, std::string("Vertibird Combat"));
    CHECK_EQ(r.unbound[0].calls, size_t(20));
    CHECK_EQ(r.unbound[0].functions.front(), std::string("ConsumeKeyPresses")); // most called first
    CHECK(r.unbound[0].perSecond > 1.0 && r.unbound[0].perSecond < 1.2);        // 20 calls over 19 s
    CHECK_EQ(r.noisy.size(), size_t(1));
    CHECK_EQ(r.noisy[0].lines, size_t(100)); // error, warning, stack: and two stack lines, 20 times
    const auto text = formatPapyrusReport(r);
    CHECK(text.find("no loaded F4SE plugin provides") != std::string::npos);
    CHECK(text.find("vbc_controllerquestscript (Vertibird Combat): 20 failed call(s), about 1.1 a second") !=
          std::string::npos);
    CHECK(text.find("% of the log") != std::string::npos);
    CHECK_EQ(papyrusLineTime("[12/20/2026 - 10:24:25PM] x") - papyrusLineTime("[12/20/2026 - 10:24:25AM] x"),
             12LL * 3600);
    CHECK_EQ(papyrusLineTime("[12/21/2026 - 12:00:00AM] x") - papyrusLineTime("[12/20/2026 - 11:59:59PM] x"), 1LL);
    CHECK_EQ(papyrusLineTime("stack:"), -1LL);
}

// Dump Diver's report: a mod's DLL creating a Direct3D device on another thread is named (from the .json's
// every-thread stacks, or the threads the .txt lists), with its mod, the F4SE message it came from and the
// exceptions on it; the report beside a crash log is found by time.
TEST(dump_diver_report_names_a_dll_creating_a_device)
{
    const std::string json =
        "\xEF\xBB\xBF{\"tool\": \"Dump Diver\", \"version\": \"1.0.2\", \"captured\": \"2026-12-20 21:32:18\", "
        "\"reason\": \"crash\", \"crash\": {\"thread\": 30012, \"where\": \"ntdll.dll!RtlRaiseException+0x37d\"}, "
        "\"verdict\": {\"title\": \"The game crashed: access violation\", \"summary\": \"In the graphics driver.\"}, "
        "\"threads\": [{\"tid\": 30012, \"stack\": [\"ntdll.dll!RtlEnterCriticalSection+0xf2\", \"dxgi.dll+0x38251\", "
        "\"Fallout4.exe+0x1d0b47d\"]}, {\"tid\": 17160, \"stack\": [\"ntdll.dll!NtCreateFile+0x14\", "
        "\"d3d11.dll+0x37e9\", \"d3d11.dll!D3D11CreateDeviceAndSwapChain+0x342\", \"VertibirdCombat.dll+0x134e2\", "
        "\"DumpDiver.dll!ListenerWrapper+0xe9\", \"f4se_1_10_163.dll+0xa91e\", \"Fallout4.exe+0x1b1cfed\"]}], "
        "\"recent_exceptions\": [{\"thread\": 17160}, {\"thread\": 17160}, {\"thread\": 1}], "
        "\"modules\": [{\"name\": \"VertibirdCombat.dll\", \"mod\": \"FCOMiC 109692\"}, {\"name\": \"d3d11.dll\", \"mod\": \"\"}]}";
    const auto r = readDumpDiverJson(json);
    CHECK(r.recognised);
    CHECK_EQ(r.crashThread, uint32_t(30012));
    CHECK_EQ(r.deviceCreators.size(), size_t(1));
    const auto& c = r.deviceCreators[0];
    CHECK_EQ(c.module, std::string("VertibirdCombat.dll")); // not d3d11.dll, nor Dump Diver's own wrapper
    CHECK_EQ(c.mod, std::string("FCOMiC 109692"));
    CHECK_EQ(c.call, std::string("D3D11CreateDeviceAndSwapChain"));
    CHECK(c.fromF4seMessage);
    CHECK_EQ(c.exceptions, size_t(2));
    const auto text = formatDumpDiverReport(r);
    CHECK(text.find("VertibirdCombat.dll (FCOMiC 109692): D3D11CreateDeviceAndSwapChain on thread 17160, from an "
                    "F4SE message, 2 exception(s)") != std::string::npos);

    const std::string txt = "\xEF\xBB\xBF" "Dump Diver 1.0.2 - Fallout 4 crash report\r\n"
                            "Captured 2026-12-20 20:53:07 (crash)\r\n"
                            "VERDICT: The game crashed: stack overflow   [confidence: Low]\r\n"
                            "  exception 0xC00000FD at gameoverlayrenderer64.dll+0xafad5 on thread 38488\r\n"
                            "Other busy threads\r\n"
                            "  Thread 8564\r\n"
                            "      #09 d3d11.dll+0x2107d\r\n"
                            "      #10 d3d11.dll!D3D11CreateDeviceAndSwapChain+0x342\r\n"
                            "      #11 VertibirdCombat.dll+0x134e2\r\n"
                            "  Thread 29264\r\n"
                            "      #00 Fallout4.exe+0x355eb1  [main loop]\r\n"
                            "All threads\r\n"
                            "      #00 d3d11.dll!D3D11CreateDevice+0x1\r\n";
    const auto t = readDumpDiverText(txt);
    CHECK(t.recognised);
    CHECK_EQ(t.captured, std::string("2026-12-20 20:53:07"));
    CHECK_EQ(t.reason, std::string("crash"));
    CHECK_EQ(t.verdictTitle, std::string("The game crashed: stack overflow"));
    CHECK_EQ(t.crashThread, uint32_t(38488));
    CHECK_EQ(t.deviceCreators.size(), size_t(1));
    CHECK_EQ(t.deviceCreators[0].thread, uint32_t(8564));
    CHECK_EQ(t.deviceCreators[0].module, std::string("VertibirdCombat.dll"));
    CHECK(!readDumpDiverJson("{\"tool\": \"Other\"}").recognised);
    CHECK(formatDumpDiverReport(readDumpDiverText("Dump Diver 1.0.2 - x\n")).find("No mod's DLL") != std::string::npos);

    // The report beside a crash log: by time, the .json before the .txt.
    const auto dir = tempDir("dumpdiver");
    writeFile(dir / "DumpDiver_Fallout4_20261220_213218_Crash.json", json);
    writeFile(dir / "DumpDiver_Fallout4_20261220_213218_Crash.txt", txt);
    writeFile(dir / "other.json", "{}");
    CHECK(isDumpDiverReport(dir / "DumpDiver_Fallout4_20261220_213218_Crash.txt"));
    CHECK(!isDumpDiverReport(dir / "DumpDiver_Fallout4_20261220_213218_Crash.dmp"));
    const auto found = dumpDiverReportNear(dir, 0);
    CHECK_EQ(found.filename(), std::filesystem::path("DumpDiver_Fallout4_20261220_213218_Crash.json"));
    const auto now = std::time(nullptr);
    CHECK_EQ(dumpDiverReportNear(dir, now), found);           // written just now
    CHECK(dumpDiverReportNear(dir, now - 3600, 300).empty()); // a crash an hour earlier: not this report
    CHECK_EQ(readDumpDiverFile(found).deviceCreators.size(), size_t(1));
}

TEST(f4se_log_lists_the_plugins_it_did_not_load)
{
    const std::string log =
        "checking plugin E:\\Games\\Fallout 4\\Data\\F4SE\\Plugins\\\\Broken.dll\r\n"
        "plugin E:\\Games\\Fallout 4\\Data\\F4SE\\Plugins\\\\Broken.dll (00000001 Broken 00000001) disabled, "
        "incompatible with current version of the game 0 (handle 0)\r\n"
        "plugin E:\\Games\\Fallout 4\\Data\\F4SE\\Plugins\\\\Fine.dll (00000001 Fine 00000001) loaded correctly (handle 2)\n"
        "plugin E:\\Data\\F4SE\\Plugins\\\\Lib.dll (00000000  00000000) does not appear to be an F4SE plugin\n"
        "plugin E:\\Data\\F4SE\\Plugins\\\\Needs.dll (00000001 Needs 01010000) disabled, couldn't load plugin 126 (handle 0)\n"
        "plugin E:\\Data\\F4SE\\Plugins\\\\Later.dll (00000001 Later 01010000) disabled, couldn't load plugin\n"
        "plugin E:\\Data\\F4SE\\Plugins\\\\Later.dll (00000001 Later 01010000) loaded correctly (handle 4)\n"
        "plugin 2 allocated 32 bytes from branch pool\n";
    const auto p = f4sePluginProblems(log, "1.10.163.0");
    CHECK_EQ(p.size(), size_t(3));
    CHECK_EQ(p[0].dll, std::string("Broken.dll"));
    CHECK(p[0].cause.find("1.10.163.0") != std::string::npos);
    CHECK(!p[0].notPlugin);
    CHECK_EQ(p[1].dll, std::string("Lib.dll"));
    CHECK(p[1].notPlugin);
    CHECK_EQ(p[2].dll, std::string("Needs.dll"));
    CHECK(p[2].cause.find("error 126") != std::string::npos);
    CHECK(f4sePluginProblems("", "").empty());
}

TEST(refused_save_is_found_by_the_name_the_game_logs)
{
    const auto dir = tempDir("findsave");
    writeFile(dir / "Save2_Commonwealth.fos", "FO4_SAVEGAME");
    CHECK_EQ(findSave("Save2_Commonwealth", dir).filename(), std::filesystem::path("Save2_Commonwealth.fos"));
    CHECK_EQ(findSave("Save2_Commonwealth.fos", dir).filename(), std::filesystem::path("Save2_Commonwealth.fos"));
    CHECK(findSave("Save3", dir).empty());
    CHECK(findSave("..\\Save2_Commonwealth", dir).empty());
    CHECK(findSave("", dir).empty());
}

TEST(last_session_summary_reads_the_logs_of_the_last_game_start)
{
    namespace fs = std::filesystem;
    const auto dir = tempDir("lastsession");
    // The game started an hour ago (Papyrus writes local time).
    const std::time_t started = std::time(nullptr) - 3600;
    std::tm tm{};
#ifdef _WIN32
    localtime_s(&tm, &started);
#else
    localtime_r(&started, &tm);
#endif
    char stamp[64];
    std::strftime(stamp, sizeof stamp, "[%m/%d/%Y - %I:%M:%S%p]", &tm);
    std::string papyrus = std::string(stamp) + " Papyrus log opened (PC-64)\n";
    for (int i = 0; i < 30; ++i)
        papyrus += std::string(stamp) + " error: Unbound native function \"Poll\" called\n"
                   "stack:\n\t[VBC (FE217800)].VBC:Main.Poll() - \"D:/src/Main.psc\" Line 10\n";
    fs::create_directories(dir / "Logs");
    writeFile(dir / "Logs" / "Papyrus.0.log", papyrus);
    fs::create_directories(dir / "F4SE");
    writeFile(dir / "F4SE" / "f4se.log",
              "plugin E:\\Data\\F4SE\\Plugins\\\\Broken.dll (00000001 Broken 00000001) disabled, couldn't load plugin\n");
    writeFile(dir / "F4SE" / "Crash-2026-12-21-22-00-00.log",
              "Fallout 4 v1.10.163\nBuffout 4 v1.28.6\n\nUnhandled exception \"EXCEPTION_ACCESS_VIOLATION\" at "
              "0x7FF6A1B2C3D4 Fallout4.exe+1B2C3D4\n");
    // A Load Monitor log from two days ago: an earlier session.
    writeFile(dir / "MultiplexerLoadMonitor.log", "Multiplexer Load Monitor 0.9.3 loaded\n");
    fs::last_write_time(dir / "MultiplexerLoadMonitor.log", fs::file_time_type::clock::now() - std::chrono::hours(48));

    LastSessionFiles files;
    files.f4seLog = dir / "F4SE" / "f4se.log";
    files.papyrusLog = dir / "Logs" / "Papyrus.0.log";
    files.crashFolder = dir / "F4SE";
    files.dumpDiverFolder = dir / "F4SE" / "DumpDiver"; // Dump Diver is not installed: nothing is said about it
    files.loadMonitorLog = dir / "MultiplexerLoadMonitor.log";
    const auto text = lastSessionSummary(files);
    CHECK(text.find("It crashed at") != std::string::npos);
    CHECK(text.find("Broken.dll") != std::string::npos);
    CHECK(text.find("VBC:Main") != std::string::npos);
    CHECK(text.find("Load Monitor's newest log") != std::string::npos); // left out: an earlier session
    CHECK(text.find("Dump Diver") == std::string::npos);
    CHECK(text.find("Read Crash Log") != std::string::npos);

    // With Dump Diver installed and a report of this session, its finding is listed.
    fs::create_directories(files.dumpDiverFolder);
    writeFile(files.dumpDiverFolder / "DumpDiver_Fallout4_20261221_220000_Crash.txt",
              "Dump Diver 1.0.2 - Fallout 4 crash report\nCaptured 2026-12-21 22:00:00 (crash)\n"
              "VERDICT: The game crashed: access violation   [confidence: Low]\nOther busy threads\n  Thread 8564\n"
              "      #10 d3d11.dll!D3D11CreateDeviceAndSwapChain+0x342\n      #11 VertibirdCombat.dll+0x134e2\n");
    const auto withDd = lastSessionSummary(files);
    CHECK(withDd.find("Dump Diver: VertibirdCombat.dll called D3D11CreateDeviceAndSwapChain") != std::string::npos);

    // With a history: the session before is compared, and this one is recorded.
    files.historyFile = dir / "history.tsv";
    SessionSnapshot before;
    before.start = 1; // long ago
    before.failedPlugins = {"Broken.dll", "Gone.dll"};
    recordSession(files.historyFile, before);
    const auto withHistory = lastSessionSummary(files);
    CHECK(withHistory.find("Since the session before") != std::string::npos);
    CHECK(withHistory.find("F4SE now loads: Gone.dll") != std::string::npos);
    CHECK_EQ(readSessionHistory(files.historyFile).size(), size_t(2));
    files.recordHistory = false;
    lastSessionSummary(files);
    CHECK_EQ(readSessionHistory(files.historyFile).size(), size_t(2));

    // f4se.log's first line holds the start. A Papyrus log written before it is an earlier session's: its start
    // is not taken for this one's, its findings are left out, and nothing is compared with it.
    const long long unixNow = fo4mx::toUnixTime(fs::file_time_type::clock::now());
    char fileTimeHex[24];
    std::snprintf(fileTimeHex, sizeof fileTimeHex, "%016llX",
                  static_cast<unsigned long long>((unixNow - 600 + 11644473600ll) * 10000000ll));
    const std::string f4seLine =
        "F4SE runtime: initialize (version = 0.6.23 010A0A30 " + std::string(fileTimeHex) + ", os = 6.2 (9200))\n";
    CHECK_EQ(f4seStartTime(f4seLine), unixNow - 600);
    CHECK_EQ(f4seStartTime("plugin directory = E:\\Data\n"), -1ll);
    CHECK_EQ(f4seStartTime("F4SE runtime: initialize (version = 0.6.23 010A0A30, os"), -1ll);
    writeFile(files.f4seLog, f4seLine);
    fs::last_write_time(files.papyrusLog, fs::file_time_type::clock::now() - std::chrono::hours(72));
    fs::last_write_time(dir / "F4SE" / "Crash-2026-12-21-22-00-00.log",
                        fs::file_time_type::clock::now() - std::chrono::hours(48));
    fs::remove_all(files.dumpDiverFolder);
    files.recordHistory = true;
    const auto off = lastSessionSummary(files);
    CHECK(off.find("It crashed at") == std::string::npos);
    CHECK(off.find("No crash log was written in it") != std::string::npos);
    CHECK(off.find("VBC:Main") == std::string::npos);
    CHECK(off.find("Papyrus.0.log") != std::string::npos); // named as left out
    CHECK(off.find("Papyrus errors") == std::string::npos);
    CHECK(!readSessionHistory(files.historyFile).back().papyrusRead);
    CHECK(!readSessionHistory(files.historyFile).back().monitorRead);

    // Nothing found at all: says so, without failing.
    LastSessionFiles none;
    none.f4seLog = dir / "missing.log";
    CHECK(lastSessionSummary(none).find("No log says when") != std::string::npos);
}

TEST(dump_diver_is_suggested_only_for_crashes_no_crash_logger_can_place)
{
    CHECK(dumpDiverHint("dxgi.dll+0x38251", false).find("Dump Diver") != std::string::npos);
    CHECK(dumpDiverHint("nvwgf2umx.dll+003C3B9", false).find("graphics driver") != std::string::npos);
    CHECK(dumpDiverHint("dxgi.dll+0x38251", true).empty());       // installed: nothing to suggest
    CHECK(dumpDiverHint("SomeMod.dll+0x1234", false).empty());    // a mod's DLL: the crash log names it
    CHECK(dumpDiverHint("Fallout4.exe+1B2C3D4", false).empty());
    CHECK(dumpDiverHint("", false).empty());
    const auto dir = tempDir("dumpdiver_installed");
    CHECK(dumpDiverInstalled(dir));
    CHECK(!dumpDiverInstalled(dir / "missing"));
}

TEST(f4se_dlls_installed_but_unseen_and_mods_without_their_dll)
{
    fo4mx::VirtualFileSystem vfs;
    const auto data = vfs.addRoot({"Data", "/x/Data", 0});
    const auto a = vfs.addRoot({"Buffout 4", "/x/a", 1});
    const auto b = vfs.addRoot({"New Mod", "/x/b", 2});
    vfs.addFile(a, "F4SE\\Plugins\\Buffout4.dll", 10);
    vfs.addFile(b, "F4SE\\Plugins\\NewMod.dll", 10);
    vfs.addFile(b, "F4SE\\Plugins\\NewMod\\config.dll", 10); // a subfolder: not an F4SE plugin
    vfs.addFile(data, "F4SE\\Plugins\\readme.txt", 10);
    const auto dlls = installedF4seDlls(vfs);
    CHECK_EQ(dlls.size(), size_t(2));
    CHECK_EQ(dlls[0].dll, std::string("Buffout4.dll"));
    CHECK_EQ(dlls[0].mod, std::string("Buffout 4"));
    const std::string log = "plugin E:\\Data\\F4SE\\Plugins\\\\Buffout4.dll (00000001 Buffout4 01000000) loaded correctly\n";
    const auto unseen = dllsF4seDidNotSee(dlls, log);
    CHECK_EQ(unseen.size(), size_t(1));
    CHECK_EQ(unseen[0].dll, std::string("NewMod.dll"));
    CHECK(dllsF4seDidNotSee(dlls, "").empty()); // a log listing no plugin says nothing

    std::vector<PapyrusUnboundNatives> unbound(2);
    unbound[0].script = "vbc_controllerquestscript";
    unbound[0].mod = "Vertibird Combat";
    unbound[0].calls = 500;
    unbound[1].script = "newmodscript";
    unbound[1].mod = "New Mod"; // has its DLL: f4se.log decides
    const std::map<std::string, std::vector<std::string>> byMod = {{"Vertibird Combat", {"VertibirdCombat.esp"}},
                                                                     {"New Mod", {"NewMod.esp"}}};
    const auto missing = modsMissingTheirDll(unbound, dlls, byMod);
    CHECK_EQ(missing.size(), size_t(1));
    CHECK_EQ(missing[0].mod, std::string("Vertibird Combat"));
    CHECK_EQ(missing[0].plugins.front(), std::string("VertibirdCombat.esp"));
    CHECK_EQ(missing[0].calls, size_t(500));
    CHECK(modsMissingTheirDll(unbound, dlls, {}).empty()); // its plugin is off: nothing to say
}

TEST(session_history_compares_with_the_session_before)
{
    const auto dir = tempDir("sessionhistory");
    const auto file = dir / "history.tsv";
    SessionSnapshot a;
    a.start = 1000000;
    a.crashed = true;
    a.papyrusErrors = 70000;
    a.papyrusMb = 38;
    a.mainMenuSeconds = 95;
    a.failedPlugins = {"Broken.dll"};
    a.unboundScripts = {"vbc_controllerquestscript"};
    recordSession(file, a);
    SessionSnapshot b;
    b.start = 1090000;
    b.papyrusErrors = 120;
    b.papyrusMb = 1;
    b.mainMenuSeconds = 80;
    recordSession(file, b);
    recordSession(file, b); // the same session again: replaced, not added
    const auto h = readSessionHistory(file);
    CHECK_EQ(h.size(), size_t(2));
    CHECK_EQ(h[0].failedPlugins.size(), size_t(1));
    CHECK(h[1].failedPlugins.empty());
    CHECK(h[0].mainMenuSeconds > 94.9 && h[0].mainMenuSeconds < 95.1);
    const auto c = compareSessions(h[0], h[1]);
    const std::string all = fo4mx::join(c, "\n");
    CHECK(all.find("did not crash; the one before did") != std::string::npos);
    CHECK(all.find("F4SE now loads: Broken.dll") != std::string::npos);
    CHECK(all.find("No longer calling missing functions: vbc_controllerquestscript") != std::string::npos);
    CHECK(all.find("Papyrus errors: 70000 -> 120") != std::string::npos);
    CHECK(all.find("95 s -> 80 s") != std::string::npos);
    CHECK(compareSessions(h[1], h[1]).empty());
    for (int i = 0; i < 40; ++i) {
        SessionSnapshot s;
        s.start = 2000000 + i;
        recordSession(file, s);
    }
    CHECK_EQ(readSessionHistory(file).size(), size_t(30)); // the newest 30 kept
}

TEST(crash_search_finds_one_plugin_by_halves)
{
    // The culprit is F.esp among eight: three sessions.
    std::vector<std::string> all = {"A.esp", "B.esp", "C.esp", "D.esp", "E.esp", "F.esp", "G.esp", "H.esp", "a.esp", ""};
    auto b = startCrashBisect(all);
    CHECK_EQ(b.candidates.size(), size_t(8)); // duplicates (any case) and empty names dropped
    int sessions = 0;
    while (!b.found() && sessions < 10) {
        const bool crashed = std::find(b.off.begin(), b.off.end(), "F.esp") == b.off.end(); // F still on: crash
        recordCrashBisect(b, crashed);
        ++sessions;
    }
    CHECK(b.found());
    CHECK_EQ(b.candidates[0], std::string("F.esp"));
    CHECK_EQ(sessions, 3);
    CHECK(formatCrashBisect(b).find("Found: F.esp") != std::string::npos);

    // Every session crashes: the last suspect is not named, one more session switches it off too.
    const auto searchDir = tempDir("crashsearch_none");
    for (const bool behindIt : {true, false}) {
        auto n = startCrashBisect({"A.esp", "B.esp", "C.esp", "D.esp"});
        recordCrashBisect(n, true);
        recordCrashBisect(n, true);
        CHECK_EQ(n.candidates.size(), size_t(1));
        CHECK(!n.found());
        CHECK(n.off == n.candidates);
        CHECK(formatCrashBisect(n).find("One suspect left: D.esp") != std::string::npos);
        CHECK(formatCrashBisect(n).find("Found:") == std::string::npos);
        writeCrashBisect(searchDir / "s.txt", n); // the app restarts meanwhile
        n = readCrashBisect(searchDir / "s.txt");
        recordCrashBisect(n, !behindIt);
        CHECK_EQ(n.found(), behindIt);
        CHECK_EQ(n.ruledOut, !behindIt);
        writeCrashBisect(searchDir / "s.txt", n);
        n = readCrashBisect(searchDir / "s.txt");
        CHECK_EQ(n.found(), behindIt);
        CHECK(formatCrashBisect(n).find(behindIt ? "Found: D.esp" : "None of the suspects") != std::string::npos);
        recordCrashBisect(n, true); // finished: nothing more to record
        CHECK_EQ(n.round, 3);
    }

    // What to switch off, with the plugins that need it; kept in a file between sessions.
    auto c = startCrashBisect({"Master.esm", "Other.esp", "Third.esp"});
    CHECK_EQ(c.off.size(), size_t(1));
    const auto text = formatCrashBisect(c, {{"master.esm", {"Needs.esp"}}});
    CHECK(text.find("Master.esm") != std::string::npos);
    CHECK(text.find("and the plugins that need them: Needs.esp") != std::string::npos);

    // A suspect needing one switched off goes off with it: a session without a crash then still finds it.
    const fo4mx::diagnostics::PluginDependents deps = {{"a.esp", {"Patch.esp"}}, {"patch.esp", {"Deep.esp"}}};
    auto d = startCrashBisect({"A.esp", "B.esp", "Patch.esp", "C.esp"}, deps);
    CHECK(d.off == (std::vector<std::string>{"A.esp", "B.esp", "Patch.esp"}));
    CHECK(crashBisectSwitchOff(d, deps) == (std::vector<std::string>{"A.esp", "B.esp", "Patch.esp", "Deep.esp"}));
    recordCrashBisect(d, false, deps); // Patch.esp is the culprit: no crash with it off
    CHECK(std::find(d.candidates.begin(), d.candidates.end(), "Patch.esp") != d.candidates.end());
    // Everything needing the first half: the second half goes off instead.
    auto e2 = startCrashBisect({"Base.esm", "X.esp"}, {{"base.esm", {"X.esp"}}});
    CHECK(e2.off == (std::vector<std::string>{"X.esp"}));
    const auto dir = tempDir("crashsearch");
    writeCrashBisect(dir / "s.txt", c);
    const auto back = readCrashBisect(dir / "s.txt");
    CHECK(back.candidates == c.candidates);
    CHECK(back.off == c.off);
    writeCrashBisect(dir / "s.txt", {});
    CHECK(!std::filesystem::exists(dir / "s.txt"));

    fo4mx::BuildHistoryEntry e;
    e.pluginsAdded = {"New.esp"};
    e.pluginsUpdated = {"Upd.esp", "New.esp"};
    e.returnedNames = {"Back.esp"};
    CHECK(crashBisectSuspects(e) == (std::vector<std::string>{"New.esp", "Upd.esp", "Back.esp"}));
}

TEST(test_steps_follow_the_testing_guide)
{
    fo4mx::diagnostics::TestSessionFacts f;
    auto steps = fo4mx::diagnostics::testSessionSteps(f);
    CHECK_EQ(steps.size(), size_t(6));
    CHECK(steps[0].current);
    CHECK_EQ(fo4mx::diagnostics::testSessionProgress(steps), std::string("0 of 6 done; next: Compile and export a build"));
    f.exported = f.applied = true; // Ready to Test? not seen: applying counts for it
    steps = fo4mx::diagnostics::testSessionSteps(f);
    CHECK(steps[1].done);
    CHECK(steps[3].current);
    f.played = f.summaryRead = f.decided = f.keptBuild = true;
    steps = fo4mx::diagnostics::testSessionSteps(f);
    CHECK_EQ(fo4mx::diagnostics::testSessionProgress(steps), std::string("All done"));
    CHECK(steps[5].detail.find("Kept") == 0);
}
