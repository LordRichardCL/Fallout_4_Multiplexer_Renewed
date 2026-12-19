// The Load Monitor's platform-independent core: file kinds, the observed-state record, read counters and
// the text it logs and shows.

#include "Test.hpp"

#include "../src/loadmonitor/MonitorCore.hpp"
#include "diagnostics/LoadMonitorLog.hpp"
#include "vfs/VirtualFileSystem.hpp"
#include "engine/BuildHistory.hpp"
#include "Fixtures.hpp"

#include <fstream>

using namespace fo4mx::loadmon;

TEST(load_monitor_classifies_the_files_the_game_opens)
{
    const std::string data = "c:\\games\\fallout 4\\data\\";
    CHECK(classify("C:\\Games\\Fallout 4\\Data\\Fallout4.esm", data) == FileKind::Plugin);
    CHECK(classify("Data\\PennsWoods.esp", data) == FileKind::Plugin);
    CHECK(classify("Data\\ccBGSFO4001-PipBoy(Black).esl", data) == FileKind::Plugin);
    CHECK(classify("Data\\Fallout4 - Textures1.BA2", data) == FileKind::Archive);
    CHECK(classify("C:\\Users\\x\\Documents\\My Games\\Fallout4\\Saves\\Save1.ess", data) == FileKind::Save);
    CHECK(classify("Data\\Scripts\\TS_Init.pex", data) == FileKind::Loose);
    CHECK(classify("C:/Games/Fallout 4/Data/Meshes/a.nif", data) == FileKind::Loose);
    CHECK(classify(".\\Data\\Interface\\HUDMenu.swf", data) == FileKind::Loose);
    CHECK(classify("C:\\Users\\x\\Documents\\My Games\\Fallout4\\Fallout4Prefs.ini", data) == FileKind::Other);
    CHECK_EQ(fileName("C:\\Games\\Fallout 4\\Data\\Dummy_Plugin_05.esp"), std::string("Dummy_Plugin_05.esp"));
}

TEST(load_monitor_keeps_the_previous_item_and_the_time_on_the_current_one)
{
    State st;
    st.stage("Opening plugin files", 1000);
    st.current("Opened plugin A.esp", 1000);
    st.current("Reading A.esp (1.0 MB)", 1500);
    st.refresh("Reading A.esp (2.0 MB)", 3000); // same item, newer counters: its time does not restart
    st.current("Reading A.esp (2.0 MB)", 3200); // same text: no new item
    const Snapshot s = st.snapshot();
    CHECK_EQ(s.stage, std::string("Opening plugin files"));
    CHECK_EQ(s.current, std::string("Reading A.esp (2.0 MB)"));
    CHECK_EQ(s.previous, std::string("Opened plugin A.esp"));
    CHECK_EQ(s.currentSince, 1500LL);
    CHECK_EQ(s.lastActivity, 3200LL);

    st.stage("Opening plugin files", 4000); // the same stage again keeps its start time
    CHECK_EQ(st.snapshot().stageSince, 1000LL);
}

TEST(load_monitor_counts_reads_per_file_and_by_handle)
{
    FileTable t;
    TrackedFile* a = t.opened(10, "Data\\A.esp", FileKind::Plugin, 4 * 1024 * 1024);
    TrackedFile* b = t.opened(11, "Data\\Main.ba2", FileKind::Archive, 0);
    CHECK(t.find(10) == a);
    CHECK(t.find(12) == nullptr);
    a->bytes += 3 * 1024 * 1024;
    b->bytes += 1024 * 1024;
    auto first = t.takeInterval();
    CHECK_EQ(first.size(), size_t(2));
    CHECK(first[0].first == a); // most bytes first
    CHECK_EQ(intervalLine(first, 5), std::string("Reads in the last 5 s: A.esp 3.0 MB, Main.ba2 1.0 MB"));
    CHECK(t.takeInterval().empty()); // nothing new since
    CHECK(intervalLine({}, 5).empty());
    CHECK_EQ(readingText(*a), std::string("Reading A.esp (3.0 MB of 4.0 MB read so far)"));

    // A closed handle no longer counts; opening the same path again shares the file's counters.
    t.closed(10);
    CHECK(t.find(10) == nullptr);
    CHECK(t.opened(20, "data\\a.ESP", FileKind::Plugin, 0) == a);
    CHECK_EQ(a->opens.load(), 2u);
    CHECK_EQ(t.totals().files[static_cast<size_t>(FileKind::Plugin)], size_t(1));
}

TEST(load_monitor_counts_one_file_however_the_game_spells_its_path)
{
    // Seen in the owner's log: every plugin and archive was opened under three spellings.
    FileTable t("e:\\steamlibrary\\steamapps\\common\\fallout 4\\data\\");
    TrackedFile* a = t.opened(1, "DATA\\Foo.esp", FileKind::Plugin, 0);
    CHECK(t.opened(2, "E:\\SteamLibrary\\steamapps\\common\\Fallout 4\\DATA\\Foo.esp", FileKind::Plugin, 0) == a);
    CHECK(t.opened(3, "E:/SteamLibrary/steamapps/common/Fallout 4/DATA/foo.ESP", FileKind::Plugin, 0) == a);
    CHECK(t.opened(4, ".\\Data\\Foo.esp", FileKind::Plugin, 0) == a);
    CHECK_EQ(a->opens.load(), 4u);
    CHECK_EQ(t.totals().files[static_cast<size_t>(FileKind::Plugin)], size_t(1));
}

TEST(load_monitor_text_never_presents_the_last_item_as_the_cause)
{
    Snapshot s;
    s.stage = "New game: the engine is loading the world";
    s.stageSince = 0;
    s.current = "F4SE message NewGame";
    s.currentSince = 1000;
    s.lastActivity = 1000;
    s.lastPlugin = "Z.esp";
    const std::string q = quietLine(s, 91000);
    CHECK(q.find("No observed activity for 1 min 30 s") == 0);
    CHECK(q.find("Last plugin: Z.esp") != std::string::npos);
    CHECK(q.find(kNotACause) != std::string::npos);

    const auto lines = overlayLines(s, 7000);
    CHECK_EQ(lines.size(), size_t(6));
    CHECK_EQ(lines[1], std::string("Stage: New game: the engine is loading the world"));
    CHECK_EQ(lines[4], std::string("On current: 6.0 s   No new activity: 6.0 s"));
    CHECK_EQ(lines[5], std::string("Last observed is not a confirmed cause"));
    CHECK_EQ(duration(3723000), std::string("1 h 02 min"));
}

TEST(load_monitor_heartbeat_tells_a_hang_from_a_crash)
{
    Snapshot s;
    s.stage = "Save loaded";
    s.stageSince = 10000;
    s.current = "loose file MESHES\\Weapons\\mine\\fragmine.nif";
    s.lastActivity = 40000;
    const std::string ok = heartbeatLine(s, 100000, 1, 0);
    CHECK(ok.find("Still running. Game window: responding. Stage: Save loaded (for 1 min 30 s)") == 0);
    CHECK(ok.find("Last observed 1 min 00 s ago: loose file") != std::string::npos);
    CHECK(heartbeatLine(s, 100000, 0, 25000).find("NOT RESPONDING for 25.0 s") != std::string::npos);
    CHECK(heartbeatLine(s, 100000, -1, 0).find("not found") != std::string::npos);
    s.lastActivity = -1;
    CHECK(heartbeatLine(s, 100000, 1, 0).find("Last observed") == std::string::npos);

    s.lastActivity = 40000;
    const std::string hung = notRespondingLine(s, 100000, 12000);
    CHECK(hung.find("Game window NOT RESPONDING for 12.0 s") == 0);
    CHECK(hung.find("Last observed 1 min 00 s ago") != std::string::npos);
    CHECK(hung.find(kNotACause) != std::string::npos);
    CHECK_EQ(respondingAgainLine(31000), std::string("Game window responding again after 31.0 s without answering"));
}

// Loose precombined meshes and previs files are logged with LooseFiles=0; other loose files are not. Another
// edition installed shows in the overlay, above its last line.
TEST(load_monitor_logs_loose_precombines_and_shows_the_edition_note)
{
    const std::string data = "e:\\steamlibrary\\steamapps\\common\\fallout 4\\data\\";
    CHECK(isPrecombineOrPrevis("E:\\SteamLibrary\\steamapps\\common\\Fallout 4\\Data\\Meshes\\Precombined\\0000E4CD_135B94FB_OC.nif", data));
    CHECK(isPrecombineOrPrevis("Data\\MESHES\\PRECOMBINED\\SomeMod.esp\\00000F99_0000BEEF_OC.nif", data));
    CHECK(isPrecombineOrPrevis("DATA/Vis/Fallout4.esm/0000E52F.uvd", data));
    CHECK(!isPrecombineOrPrevis("Data\\Meshes\\Weapons\\mine\\fragmine.nif", data));
    CHECK(!isPrecombineOrPrevis("C:\\Other\\Vis\\Fallout4.esm\\0000E52F.uvd", data));

    Snapshot s;
    const auto plain = overlayLines(s, 0);
    const auto noted = overlayLines(s, 0, {}, "Also installed (off): MultiplexerLoadMonitor.dll. Keep one edition");
    CHECK_EQ(noted.size(), plain.size() + 1);
    CHECK_EQ(noted[noted.size() - 2], std::string("Also installed (off): MultiplexerLoadMonitor.dll. Keep one edition"));
    CHECK_EQ(noted.back(), plain.back());
}

TEST(load_monitor_bar_measures_only_the_file_being_read)
{
    const auto none = fileBar("", 0, 0);
    CHECK(!none.measurable);
    CHECK(none.label.find("working in memory") != std::string::npos);
    CHECK(!fileBar("Fallout4.esm", 10, 0).measurable); // size unknown: nothing to measure
    const auto half = fileBar("Dummy_Plugin_05.esp", 50, 200);
    CHECK(half.measurable);
    CHECK_EQ(half.label, std::string("Dummy_Plugin_05.esp: 25% read"));
    const auto over = fileBar("A.esp", 300, 200); // read more than once: full, and said so
    CHECK(over.fraction == 1.0);
    CHECK_EQ(over.label, std::string("A.esp: 100% read (parts read again)"));
}

TEST(load_monitor_reads_the_overlay_toggle_key)
{
    const auto f10 = parseHotKey("F10");
    CHECK_EQ(f10.vk, 0x79);
    CHECK(!f10.ctrl && !f10.shift && !f10.alt);
    const auto cx = parseHotKey("Ctrl+X");
    CHECK_EQ(cx.vk, int('X'));
    CHECK(cx.ctrl && !cx.shift);
    const auto csm = parseHotKey(" ctrl + shift + m ");
    CHECK(csm.ctrl && csm.shift && csm.vk == int('M'));
    CHECK_EQ(parseHotKey("Alt+PageUp").vk, 0x21);
    CHECK_EQ(parseHotKey("none").vk, 0);
    CHECK_EQ(parseHotKey("Ctrl").vk, 0);     // a modifier alone is no key
    CHECK_EQ(parseHotKey("X+Y").vk, 0);      // two keys
    CHECK_EQ(parseHotKey("F25").vk, 0);
    CHECK_EQ(parseHotKey("Banana").vk, 0);
}

TEST(load_monitor_places_the_overlay_where_asked)
{
    CHECK(parseCorner("TopLeft") == Corner::TopLeft);
    CHECK(parseCorner("top middle") == Corner::TopCenter);
    CHECK(parseCorner("Top-Centre") == Corner::TopCenter);
    CHECK(parseCorner("TOP_RIGHT") == Corner::TopRight);
    CHECK(parseCorner("bottom left") == Corner::BottomLeft);
    CHECK(parseCorner("BottomMiddle") == Corner::BottomCenter);
    CHECK(parseCorner("bottom right") == Corner::BottomRight);
    CHECK(parseCorner("somewhere") == Corner::TopLeft);
    // A 400x100 box in a 1920x1080 window, 12 pixels from the edges.
    CHECK(placeBox(Corner::TopLeft, 1920, 1080, 400, 100, 12) == std::make_pair(12, 12));
    CHECK(placeBox(Corner::TopCenter, 1920, 1080, 400, 100, 12) == std::make_pair(760, 12));
    CHECK(placeBox(Corner::TopRight, 1920, 1080, 400, 100, 12) == std::make_pair(1508, 12));
    CHECK(placeBox(Corner::BottomLeft, 1920, 1080, 400, 100, 12) == std::make_pair(12, 968));
    CHECK(placeBox(Corner::BottomCenter, 1920, 1080, 400, 100, 12) == std::make_pair(760, 968));
    CHECK(placeBox(Corner::BottomRight, 1920, 1080, 400, 100, 12) == std::make_pair(1508, 968));
    CHECK(placeBox(Corner::BottomRight, 300, 80, 400, 100, 12) == std::make_pair(0, 0)); // never off screen
}

TEST(load_monitor_in_game_overlay_writes_pixels_in_the_back_buffer_format)
{
    CHECK(pixelLayoutFor(28) == PixelLayout::Rgba8);  // R8G8B8A8_UNORM, Fallout 4's usual back buffer
    CHECK(pixelLayoutFor(29) == PixelLayout::Rgba8);  // its sRGB form
    CHECK(pixelLayoutFor(87) == PixelLayout::Bgra8);  // B8G8R8A8_UNORM
    CHECK(pixelLayoutFor(24) == PixelLayout::Rgb10A2); // R10G10B10A2_UNORM
    CHECK(pixelLayoutFor(10) == PixelLayout::Unsupported); // R16G16B16A16_FLOAT (HDR)
    CHECK(pixelLayoutFor(0) == PixelLayout::Unsupported);

    const std::uint32_t amber = 0x00FFC850; // GDI: R 0xFF, G 0xC8, B 0x50
    CHECK_EQ(convertPixel(amber, PixelLayout::Rgba8), 0xFF50C8FFu); // bytes R, G, B, A
    CHECK_EQ(convertPixel(amber, PixelLayout::Bgra8), 0xFFFFC850u); // bytes B, G, R, A
    // 10 bits: 0xFF -> 0x3FF, 0xC8 -> 0x323, 0x50 -> 0x141; alpha 2 bits set.
    CHECK_EQ(convertPixel(amber, PixelLayout::Rgb10A2), 0xC0000000u | (0x141u << 20) | (0x323u << 10) | 0x3FFu);
    CHECK_EQ(convertPixel(0x00000000, PixelLayout::Rgb10A2), 0xC0000000u);
    CHECK_EQ(convertPixel(amber, PixelLayout::Unsupported), 0u);
}

TEST(load_monitor_in_game_overlay_keeps_each_present_it_wraps)
{
    PresentChain chain;
    int a = 0, b = 0, prevA = 0, prevB = 0;
    CHECK(chain.find(&a) == nullptr);
    CHECK(chain.add(&a, &prevA));
    CHECK(!chain.add(&a, &prevB)); // wrapped once only: the first previous stands
    CHECK(chain.add(&b, &prevB));
    CHECK(chain.find(&a) == &prevA);
    CHECK(chain.find(&b) == &prevB);
    int more[8];
    for (int i = 0; i < 6; ++i)
        CHECK(chain.add(&more[i], &prevA));
    CHECK(!chain.add(&more[6], &prevA)); // full: not wrapped, so nothing is lost
    CHECK(chain.find(&more[6]) == nullptr);
}

namespace {
constexpr std::uint64_t MB = 1024ull * 1024ull;
constexpr std::uint64_t GB = 1024ull * MB;
MemorySample mem(std::uint64_t commit)
{
    MemorySample m;
    m.commit = commit;
    m.peakCommit = commit;
    m.workingSet = commit;
    m.peakWorkingSet = commit;
    m.ramTotal = 32 * GB;
    m.ramFree = 16 * GB;
    m.commitLimit = 48 * GB;
    m.commitUsed = 20 * GB;
    return m;
}
} // namespace

TEST(load_monitor_memory_growth_is_put_against_what_was_being_read)
{
    MemoryTracker t;
    CHECK(t.sample(mem(1 * GB), 0, "", "Starting").empty());
    t.stage("Opening plugin files");
    t.sample(mem(1 * GB + 300 * MB), 1000, "A.esp", "Opening plugin files");
    t.sample(mem(2 * GB + 300 * MB), 3000, "B.esp", "Opening plugin files");
    t.sample(mem(2 * GB + 400 * MB), 4000, "A.esp", "Opening plugin files");
    t.stage("Game data ready");
    t.sample(mem(2 * GB + 200 * MB), 5000, "", "Game data ready");

    const auto top = t.top(10, 1);
    CHECK_EQ(top.size(), size_t(2)); // the drop while nothing was read is not growth
    CHECK_EQ(top[0].what, std::string("B.esp"));
    CHECK_EQ(top[0].bytes, static_cast<long long>(GB));
    CHECK_EQ(top[0].seconds, 2LL);
    CHECK_EQ(top[1].what, std::string("A.esp"));
    CHECK_EQ(top[1].bytes, static_cast<long long>(400 * MB));
    CHECK_EQ(top[1].seconds, 2LL);
    CHECK_EQ(growthLine(t.top(1, 1)),
             std::string("Memory growth since the last report, by the plugin or archive being read at the time "
                         "(time-based, not proof of what used it): B.esp +1.0 GB (2 s)"));
    CHECK(growthLine({}).empty());

    const auto st = t.stages();
    CHECK_EQ(st.size(), size_t(3));
    CHECK_EQ(st[1].stage, std::string("Opening plugin files"));
    CHECK_EQ(st[1].atStart, 1 * GB);
    CHECK_EQ(st[1].peak, 2 * GB + 400 * MB);
    CHECK_EQ(st[2].atStart, 2 * GB + 400 * MB);
    CHECK_EQ(st[2].last, 2 * GB + 200 * MB);
    CHECK(stagesLine(st).find("Opening plugin files 1.0 GB -> 2.4 GB (+1.4 GB, peak 2.4 GB)") != std::string::npos);
}

TEST(load_monitor_memory_warns_once_each_time_a_limit_is_reached)
{
    MemoryTracker t;
    MemorySample m = mem(4 * GB);
    CHECK(t.sample(m, 0, "", "Starting").empty());
    m.commitUsed = 46 * GB; // under 10% of the 48 GB limit left
    auto w = t.sample(m, 1000, "", "Starting");
    CHECK_EQ(w.size(), size_t(1));
    CHECK(w[0].find("commit charge is near its limit (46.0 GB of 48.0 GB)") != std::string::npos);
    CHECK(t.sample(m, 2000, "", "Starting").empty()); // still true: not again
    m.commitUsed = 20 * GB;
    CHECK(t.sample(m, 3000, "", "Starting").empty());
    m.commitUsed = 47 * GB;
    CHECK_EQ(t.sample(m, 4000, "", "Starting").size(), size_t(1)); // true again: warned again

    MemoryTracker v;
    MemorySample g = mem(4 * GB);
    g.vramBudget = 8 * GB;
    g.vramUsed = 7 * GB;
    CHECK(v.sample(g, 0, "", "Starting").empty());
    g.vramUsed = 8 * GB - 100 * MB;
    w = v.sample(g, 1000, "", "Starting");
    CHECK_EQ(w.size(), size_t(1));
    CHECK(w[0].find("video memory use is at its budget") != std::string::npos);
    g.ramFree = 1 * GB; // under 5% of 32 GB
    w = v.sample(g, 2000, "", "Starting");
    CHECK_EQ(w.size(), size_t(1));
    CHECK(w[0].find("free RAM is low (1.0 GB of 32.0 GB)") != std::string::npos);
}

TEST(load_monitor_memory_text)
{
    CHECK_EQ(memoryDelta(350 * MB), std::string("+350 MB"));
    CHECK_EQ(memoryDelta(-static_cast<long long>(1229 * MB)), std::string("-1.2 GB"));
    MemorySample m = mem(6 * GB);
    CHECK_EQ(memoryOverlayLine(m), std::string("Memory: 6.0 GB (peak 6.0 GB)   RAM free 16.0 GB"));
    m.vramBudget = 8 * GB;
    m.vramUsed = 3 * GB;
    CHECK_EQ(memoryOverlayLine(m), std::string("Memory: 6.0 GB (peak 6.0 GB)   RAM free 16.0 GB   VRAM 3.0 GB / 8.0 GB"));
    CHECK(memoryLine(m).find("system RAM 16.0 GB free of 32.0 GB, commit 20.0 GB of 48.0 GB; video memory 3.0 GB of "
                             "8.0 GB budget") != std::string::npos);
    CHECK(memoryDuringSilence(1200 * MB).find("grew +1.2 GB") != std::string::npos);
    CHECK(memoryDuringSilence(4 * MB).find("did not change") != std::string::npos);
    CHECK(memoryDuringSilence(-static_cast<long long>(500 * MB)).find("fell 500 MB") != std::string::npos);

    Snapshot s;
    s.stage = "Opening plugin files";
    const auto lines = overlayLines(s, 1000, "Memory: 6.0 GB");
    CHECK_EQ(lines[lines.size() - 2], std::string("Memory: 6.0 GB"));
    CHECK_EQ(lines.back(), std::string("Last observed is not a confirmed cause"));
}

TEST(load_monitor_memory_reports_cover_the_time_since_the_last_one)
{
    MemoryTracker t;
    t.sample(mem(1 * GB), 0, "", "Opening plugin files");
    t.sample(mem(3 * GB), 1000, "A.esp", "Opening plugin files");
    t.stage("Main menu reached");
    t.sample(mem(3 * GB), 2000, "", "Main menu reached");
    t.mark(); // the start-up report was written
    CHECK(t.top(10, 1).empty());
    CHECK_EQ(t.stages().size(), size_t(1)); // the stage in progress, from now
    t.stage("Loading a save");
    t.sample(mem(5 * GB), 3000, "Big - Textures.ba2", "Loading a save");
    t.sample(mem(5 * GB + 512 * MB), 4000, "", "Loading a save");
    const auto top = t.top(10, 1);
    CHECK_EQ(top.size(), size_t(2));
    CHECK_EQ(top[0].what, std::string("Big - Textures.ba2"));
    CHECK_EQ(top[1].what, std::string("(no plugin or archive being read: Loading a save)"));
    const auto st = t.stages();
    CHECK_EQ(st.size(), size_t(2));
    CHECK_EQ(st[0].stage, std::string("Main menu reached"));
    CHECK_EQ(st[0].atStart, 3 * GB);
    CHECK_EQ(st[1].stage, std::string("Loading a save"));
    CHECK_EQ(st[1].atStart, 3 * GB);
    CHECK_EQ(st[1].last, 5 * GB + 512 * MB);

    // Committed memory at a past time, for a silence note: the first sample at or after it.
    CHECK_EQ(t.commitAt(2500), static_cast<long long>(5 * GB));
    CHECK_EQ(t.commitAt(0), static_cast<long long>(1 * GB));
    CHECK_EQ(t.commitAt(99999), static_cast<long long>(5 * GB + 512 * MB));
    CHECK_EQ(MemoryTracker().commitAt(0), -1LL);
}

TEST(load_monitor_memory_warning_does_not_repeat_while_hovering_at_its_limit)
{
    MemoryTracker t;
    MemorySample m = mem(4 * GB); // 32 GB RAM: the low-RAM limit is 1.6 GB
    m.ramFree = 1 * GB;
    CHECK_EQ(t.sample(m, 0, "", "Loading a save").size(), size_t(1));
    m.ramFree = 2 * GB; // back over the limit, but not well over it
    CHECK(t.sample(m, 1000, "", "Loading a save").empty());
    m.ramFree = 1 * GB;
    CHECK(t.sample(m, 2000, "", "Loading a save").empty()); // the same low spell: no second warning
    m.ramFree = 8 * GB; // well clear
    CHECK(t.sample(m, 3000, "", "Loading a save").empty());
    m.ramFree = 1 * GB;
    CHECK_EQ(t.sample(m, 4000, "", "Loading a save").size(), size_t(1)); // a new low spell
}

// 0.8: the logs of earlier sessions are kept under their time; only the newest are kept, and only files
// named that way are ever removed.
TEST(load_monitor_keeps_the_newest_logs)
{
    CHECK_EQ(fo4mx::loadmon::keptLogName(2026, 12, 9, 4, 5, 6), std::string("MultiplexerLoadMonitor 2026-12-09 04-05-06.log"));
    std::vector<std::string> names = {fo4mx::loadmon::keptLogName(2026, 12, 19, 14, 0, 0), fo4mx::loadmon::keptLogName(2026, 12, 1, 9, 0, 0),
                                      fo4mx::loadmon::keptLogName(2026, 12, 18, 8, 0, 0), "notes.txt",
                                      "MultiplexerLoadMonitor mine.log", fo4mx::loadmon::keptLogName(2026, 11, 30, 23, 0, 0)};
    const auto gone = fo4mx::loadmon::keptLogsToRemove(names, 2);
    CHECK(gone == std::vector<std::string>({fo4mx::loadmon::keptLogName(2026, 11, 30, 23, 0, 0),
                                            fo4mx::loadmon::keptLogName(2026, 12, 1, 9, 0, 0)}));
    CHECK(fo4mx::loadmon::keptLogsToRemove(names, 5).empty());
}

// 0.8: one line per load, read back by the app; damaged and header lines are skipped.
TEST(load_monitor_load_times_round_trip)
{
    fo4mx::loadmon::LoadTime t;
    t.when = "2026-12-19 14:10:05";
    t.kind = "save";
    t.ms = 73250;
    t.detail = "Save 12\tNora.fos";
    t.peakCommit = 12884901888ull;
    t.version = "0.8.0";
    const auto line = fo4mx::loadmon::loadTimeLine(t);
    fo4mx::loadmon::LoadTime back;
    CHECK(fo4mx::loadmon::parseLoadTime(line + "\r", back));
    CHECK_EQ(back.kind, std::string("save"));
    CHECK_EQ(back.ms, 73250LL);
    CHECK_EQ(back.detail, std::string("Save 12 Nora.fos"));
    CHECK_EQ(back.peakCommit, 12884901888ull);
    CHECK_EQ(back.version, std::string("0.8.0"));
    CHECK(!fo4mx::loadmon::parseLoadTime("when\tkind\tms", back));
    CHECK(!fo4mx::loadmon::parseLoadTime("2026-12-19 14:10:05\tsave", back));
    CHECK(!fo4mx::loadmon::parseLoadTime("2026-12-19 14:10:05\tsave\t12x", back));
    CHECK_EQ(fo4mx::loadmon::elapsedLine(false, 72000, 190000),
             std::string("Starting for 1 min 12 s (last time 3 min 10 s to the main menu)"));
    CHECK_EQ(fo4mx::loadmon::elapsedLine(true, 5000, 0), std::string("Loading the save for 5.0 s"));
}

// 0.8: the plain reading of the thread samples during a silence.
TEST(load_monitor_reads_what_the_threads_are_doing)
{
    fo4mx::loadmon::ThreadReading r;
    CHECK(fo4mx::loadmon::silenceVerdict(r).rfind("Waiting: no thread", 0) == 0);
    r.busiestPercent = 98;
    fo4mx::loadmon::readStack(r, "Fallout4.exe+0x1A2B <- Fallout4.exe+0x33 <- KERNEL32.DLL+0x1");
    CHECK_EQ(r.busiestModule, std::string("Fallout4.exe"));
    CHECK(r.busiestModDll.empty());
    CHECK(fo4mx::loadmon::silenceVerdict(r).rfind("Working in memory", 0) == 0);
    fo4mx::loadmon::readStack(r, "ntdll.dll+0x10 <- KERNELBASE.dll+0x20 <- SomeMod.dll+0x30 <- Fallout4.exe+0x40");
    CHECK_EQ(r.busiestModDll, std::string("SomeMod.dll"));
    CHECK(fo4mx::loadmon::silenceVerdict(r).rfind("Busy inside SomeMod.dll (98% CPU)", 0) == 0);
    fo4mx::loadmon::readStack(r, "ntdll.dll+0x10 <- MultiplexerLoadMonitor.dll+0x5 <- Fallout4.exe+0x40");
    CHECK(r.busiestModDll.empty());
    CHECK(fo4mx::loadmon::silenceVerdict(r).rfind("Busy in Windows (ntdll.dll", 0) == 0);
    r.busiestPercent = 12;
    CHECK(fo4mx::loadmon::silenceVerdict(r).rfind("Working slowly", 0) == 0);
    CHECK(fo4mx::loadmon::stackModules("could not be read").empty());
}

// The app reads a monitor log: built here from the monitor's own line functions, so the two stay in step.
TEST(load_monitor_log_is_read_in_plain_words)
{
    namespace lm = fo4mx::loadmon;
    std::string log;
    auto line = [&](double at, const std::string& text) {
        char stamp[48];
        std::snprintf(stamp, sizeof(stamp), "[14:10:05.123 +%4lld.%03llds] ", static_cast<long long>(at),
                      static_cast<long long>(at * 1000) % 1000);
        log += stamp + text + "\r\n";
    };
    line(0, "Fallout 4 Multiplexer Load Monitor 0.8.0 loaded (F4SE 0.6.23, Fallout 4 1.10.163, thread 100). "
            "Observation only: nothing is changed.");
    line(14.2, "Stage: Opening archives (BA2) | First archive opened: Fallout4 - Textures1.ba2");
    line(20.5, "Stage: Opening plugin files | First plugin file opened: Fallout4.esm");
    lm::Snapshot s;
    s.stage = "Opening plugin files";
    s.stageSince = 20500;
    s.current = "Reading Dummy_Plugin_02.esp (10.0 MB of 20.0 MB read so far)";
    s.previous = "Opened plugin Big.esp";
    s.lastPlugin = "Dummy_Plugin_02.esp";
    s.lastArchive = "Fallout4 - Textures1.ba2";
    s.lastActivity = 30000;
    line(45, lm::quietLine(s, 45000));
    line(45.1, lm::memoryDuringSilence(1200ll << 20));
    line(46, "Threads using CPU, measured over 1.0 s (80 threads; 100% = one core): thread 100 (main) 97%, thread 7 3%; "
             "main thread 97%");
    line(46, "  thread 100 (main) is at: Fallout4.exe+0x1A <- Fallout4.exe+0x2B");
    line(75, lm::quietLine(s, 75000));
    line(76, "Threads using CPU, measured over 1.0 s (80 threads; 100% = one core): thread 100 (main) 99%; main thread 99%");
    line(76, "  thread 100 (main) is at: ntdll.dll+0x1 <- SomeMod.dll+0x20 <- Fallout4.exe+0x2B");
    line(90, "Activity observed again after 1 min 00 s: Reading Fallout4.esm");
    line(150, "Stage: Game data ready | F4SE message GameDataReady: the game has loaded its plugins (thread 100)");
    line(200, "Stage: Main menu reached | F4SE message GameLoaded (thread 100)");
    line(200, "Load time: start-up 3 min 25 s (from the game starting to the main menu); last time 2 min 50 s");
    line(210, "Warning: free RAM is low (0.4 GB of 16.0 GB): Windows is moving memory to the page file, which slows loading");
    line(260, lm::heartbeatLine(s, 260000, 1, 0));
    const auto r = fo4mx::diagnostics::readLoadMonitorLog(log);
    CHECK_EQ(r.version, std::string("0.8.0"));
    CHECK_EQ(r.stages.size(), size_t(4));
    CHECK(r.mainMenu && !r.unloaded);
    CHECK_EQ(r.silences.size(), size_t(1)); // two notes about one silence
    CHECK_EQ(r.silences[0].ms, 60000LL);
    CHECK(r.silences[0].ended);
    CHECK(r.silences[0].verdict.rfind("Busy inside SomeMod.dll", 0) == 0); // the newest samples
    CHECK(r.silences[0].memory.find("grew +1.2 GB") != std::string::npos);
    CHECK_EQ(r.heartbeats, size_t(1));
    CHECK(fo4mx::diagnostics::loadMonitorEnding(r).find("crashed") != std::string::npos);
    fo4mx::diagnostics::OutputSources sources;
    sources["dummy_plugin_02.esp"] = {{"TheSewers.esm", 900}, {"Weapons.esp", 100}};
    const auto text = fo4mx::diagnostics::formatLoadMonitorReading(r, &sources);
    CHECK(text.find("Dummy_Plugin_02.esp (an output of this app: 1,000 records, most from TheSewers.esm 900") !=
          std::string::npos);
    CHECK(text.find("+20.5 s  Opening plugin files (2 min 09 s)") != std::string::npos);
    CHECK(text.find("start-up 3 min 25 s") != std::string::npos);
    CHECK(text.find("free RAM is low") != std::string::npos);

    // A hang after the load, and an older edition's line.
    std::string hung = log;
    log.clear();
    line(300, lm::notRespondingLine(s, 300000, 15000));
    line(301, "Threads using CPU, measured over 1.0 s (80 threads; 100% = one core): none (every thread is waiting); main thread 0%");
    line(301, "  thread 100 (main) is at: ntdll.dll+0x1 <- KERNELBASE.dll+0x2");
    hung += log;
    const auto h = fo4mx::diagnostics::readLoadMonitorLog(hung);
    CHECK_EQ(h.hangs.size(), size_t(1));
    CHECK(h.hangs[0].verdict.rfind("Waiting: no thread", 0) == 0);
    CHECK(fo4mx::diagnostics::loadMonitorEnding(h).rfind("The game HUNG", 0) == 0);
    CHECK_EQ(fo4mx::diagnostics::parseDuration("1 h 02 min"), 3720000LL);
    CHECK_EQ(fo4mx::diagnostics::parseDuration("12.3 s"), 12300LL);
    CHECK_EQ(fo4mx::diagnostics::parseDuration("soon"), -1LL);
}

TEST(load_monitor_install_status_package_and_load_times_per_build)
{
    namespace dg = fo4mx::diagnostics;
    const auto dir = fo4mx::fixtures::tempDir("load_monitor_package");
    // Installed: this edition from one mod, an old edition from another.
    fo4mx::VirtualFileSystem vfs;
    const auto a = vfs.addRoot({"Load Monitor", dir / "a", 1});
    const auto b = vfs.addRoot({"Old Monitor", dir / "b", 2});
    vfs.addFile(a, "F4SE\\Plugins\\MultiplexerLoadMonitor.dll", 10);
    vfs.addFile(b, "F4SE\\Plugins\\MultiplexerLoadMonitorMemory.dll", 10);
    const auto installed = dg::installedLoadMonitors(vfs);
    CHECK_EQ(installed.size(), size_t(2));
    CHECK(!installed[0].old && installed[0].source == "Load Monitor" && installed[0].winner);
    CHECK(installed[1].old && installed[1].source == "Old Monitor");
    const auto folders = dg::loadMonitorFolders(nullptr, installed);
    CHECK(std::find(folders.begin(), folders.end(), (dir / "a" / "F4SE" / "Plugins")) != folders.end());

    // The package: the DLL and ini under Data\F4SE\Plugins, a zip and the notes; removed again.
    fo4mx::fixtures::writeFile(dir / "app" / dg::kLoadMonitorDll, "dll");
    fo4mx::fixtures::writeFile(dir / "app" / dg::kLoadMonitorIni, "[Monitor]");
    const auto out = dir / "out";
    const auto lp = dg::writeLoadMonitorPackage(dir / "app" / dg::kLoadMonitorDll, dir / "app" / dg::kLoadMonitorIni, out);
    CHECK(lp.written);
    CHECK(std::filesystem::exists(lp.folder / "Data" / "F4SE" / "Plugins" / dg::kLoadMonitorDll));
    CHECK(std::filesystem::exists(lp.zip));
    dg::removeLoadMonitorPackage(out);
    CHECK(!std::filesystem::exists(out / dg::kLoadMonitorFolderName));
    const auto missing = dg::writeLoadMonitorPackage(dir / "none.dll", dir / "none.ini", out);
    CHECK(!missing.written && !missing.problem.empty());

    // The display mode from Fallout4Prefs.ini.
    fo4mx::fixtures::writeFile(dir / "full.ini", "[Display]\r\nbFull Screen=1\r\nbBorderless=0\r\n");
    fo4mx::fixtures::writeFile(dir / "borderless.ini", "[Display]\nbFull Screen=1\nbBorderless=1\n");
    CHECK_EQ(dg::exclusiveFullScreen(dir / "full.ini"), 1);
    CHECK_EQ(dg::exclusiveFullScreen(dir / "borderless.ini"), 0);
    CHECK_EQ(dg::exclusiveFullScreen(dir / "none.ini"), -1);

    // Load times go to the build exported last before them; the typical (median) time is shown.
    const std::time_t first = dg::loadTimeWhen("2026-12-10 10:00:00"), second = dg::loadTimeWhen("2026-12-12 10:00:00");
    CHECK(first > 0 && second > first);
    std::vector<LoadTime> times;
    auto add = [&](const char* when, const char* kind, long long ms) {
        LoadTime t;
        t.when = when;
        t.kind = kind;
        t.ms = ms;
        times.push_back(t);
    };
    add("2026-12-09 09:00:00", "start-up", 1000); // before any build: not counted
    add("2026-12-10 11:00:00", "start-up", 60000);
    add("2026-12-10 12:00:00", "start-up", 70000);
    add("2026-12-10 13:00:00", "start-up", 80000);
    add("2026-12-11 11:00:00", "save", 20000);
    add("2026-12-12 11:00:00", "start-up", 50000);
    add("2026-12-12 11:05:00", "save failed", 5000);
    const auto per = dg::loadTimesPerBuild({first, second}, times);
    CHECK_EQ(per.size(), size_t(2));
    CHECK_EQ(per[0].startups, size_t(3));
    CHECK_EQ(per[0].startupMs, 70000LL);
    CHECK_EQ(per[0].saves, size_t(1));
    CHECK_EQ(per[0].saveMs, 20000LL);
    CHECK_EQ(per[1].startups, size_t(1));
    CHECK_EQ(per[1].saves, size_t(0));
    CHECK_EQ(dg::loadTimeWhen("not a time"), std::time_t(0));
    std::filesystem::remove_all(dir);
}

TEST(load_monitor_compares_sessions_and_finds_the_slowest_plugins)
{
    namespace lm = fo4mx::loadmon;
    namespace dg = fo4mx::diagnostics;
    auto make = [](double menuAt, bool withSilence) {
        std::string log;
        auto line = [&](double at, const std::string& text) {
            char stamp[48];
            std::snprintf(stamp, sizeof(stamp), "[14:10:05.123 +%4lld.%03llds] ", static_cast<long long>(at),
                          static_cast<long long>(at * 1000) % 1000);
            log += stamp + text + "\n";
        };
        line(0, "Fallout 4 Multiplexer Load Monitor 0.8.0 loaded (F4SE 0.6.23, Fallout 4 1.10.163, thread 1). Observation");
        line(10, "Stage: Opening plugin files | First plugin file opened: Fallout4.esm");
        line(15, "Reads in the last 5 s: Fallout4 - Textures1.ba2 30.0 MB, Big Mod.esp 12.0 MB (+3 more files)");
        line(20, "Reads in the last 5 s: Big Mod.esp 20.0 MB, Small.esm 1.0 MB");
        line(25, "Reads in the last 5 s: Dummy_Plugin_02.esp 9.0 MB");
        if (withSilence) {
            lm::Snapshot s;
            s.stage = "Opening plugin files";
            s.stageSince = 10000;
            s.current = "Reading Dummy_Plugin_02.esp (9.0 MB of 20.0 MB read so far)";
            s.lastPlugin = "Dummy_Plugin_02.esp";
            s.lastActivity = 26000;
            line(41, lm::quietLine(s, 41000));
            line(66, "Activity observed again after 40.0 s: Reading Fallout4.esm");
        }
        line(menuAt - 20, "Stage: Game data ready | F4SE message GameDataReady");
        line(menuAt, "Stage: Main menu reached | F4SE message GameLoaded");
        line(menuAt + 100, "Monitor unloading: the game is closing normally (not a crash)");
        return log;
    };
    const auto a = dg::readLoadMonitorLog(make(100, false));
    const auto b = dg::readLoadMonitorLog(make(160, true));
    CHECK(dg::loadMonitorEndKind(a) == dg::LoadMonitorEnd::ClosedNormally);
    CHECK_EQ(dg::mainMenuAt(b), 160.0);
    // Big Mod.esp read most in two windows; Dummy_Plugin_02.esp one window and the 40 s silence after it.
    CHECK_EQ(b.pluginTimes.size(), size_t(2));
    CHECK_EQ(b.pluginTimes[0].name, std::string("Dummy_Plugin_02.esp"));
    CHECK_EQ(b.pluginTimes[0].total(), 45000LL);
    CHECK_EQ(b.pluginTimes[0].silences, size_t(1));
    CHECK_EQ(b.pluginTimes[1].name, std::string("Big Mod.esp"));
    CHECK_EQ(b.pluginTimes[1].windows, size_t(2));
    CHECK(dg::formatLoadMonitorReading(b).find("Where the loading time went, by plugin") != std::string::npos);

    const auto text = dg::compareLoadMonitorReadings(a, "A.log", b, "B.log");
    CHECK(text.find("To the main menu (since the monitor loaded): A 1 min 40 s, B 2 min 40 s: +1 min 00 s (+60%)") !=
          std::string::npos);
    CHECK(text.find("New in B (A was not quiet there):") != std::string::npos);
    CHECK(text.find("Dummy_Plugin_02.esp: B 45.0 s, A 5.0 s") != std::string::npos);
    CHECK(text.find("Opening plugin files") != std::string::npos);

    // The names file for the overlay, read back the way the monitor reads it.
    dg::OutputSources sources;
    sources["dummy_plugin_02.esp"] = {{"TheSewers.esm", 900}, {"Weapons.esp", 100}, {"A.esp", 3}, {"B.esp", 2},
                                      {"C.esp", 1}};
    const auto names = lm::parseSourceNames(dg::loadMonitorNamesText(sources, "Multiplexer Output 191226"));
    CHECK_EQ(names.size(), size_t(1));
    CHECK_EQ(lm::sourceNamesLine(names, "Reading Dummy_Plugin_02.esp (1.0 MB of 2.0 MB read so far)"),
             std::string("Mods in it: TheSewers.esm, Weapons.esp, A.esp, B.esp (+1 more)"));
    CHECK_EQ(lm::sourceNamesLine(names, "Opened plugin DUMMY_PLUGIN_02.ESP"),
             std::string("Mods in it: TheSewers.esm, Weapons.esp, A.esp, B.esp (+1 more)"));
    CHECK(lm::sourceNamesLine(names, "Reading Other.esp (1.0 MB)").empty());
    CHECK(lm::sourceNamesLine(names, "Opened archive Dummy_Plugin_02 - Main.ba2").empty());
    const auto dir = fo4mx::fixtures::tempDir("load_monitor_names");
    CHECK(dg::writeLoadMonitorNames(sources, "x", dir / "F4SE" / lm::kNamesFile));
    CHECK(std::filesystem::exists(dir / "F4SE" / lm::kNamesFile));
    std::filesystem::remove_all(dir);

    // A build that made start-up slower is named, with the plugins it changed.
    std::vector<fo4mx::BuildHistoryEntry> entries(3);
    entries[0].time = dg::loadTimeWhen("2026-12-10 10:00:00");
    entries[0].outcome = "exported";
    entries[1].time = dg::loadTimeWhen("2026-12-11 10:00:00");
    entries[1].outcome = "stopped";
    entries[2].time = dg::loadTimeWhen("2026-12-12 10:00:00");
    entries[2].outcome = "exported";
    entries[2].pluginsAdded = {"TheSewers.esm"};
    entries[2].pluginsAddedCount = 1;
    entries[2].pluginsUpdated = {"Weapons.esp"};
    entries[2].pluginsUpdatedCount = 1;
    std::vector<lm::LoadTime> times;
    auto add = [&](const char* when, long long ms) {
        lm::LoadTime t;
        t.when = when;
        t.kind = "start-up";
        t.ms = ms;
        times.push_back(t);
    };
    add("2026-12-10 11:00:00", 120000);
    add("2026-12-12 11:00:00", 190000);
    const auto note = dg::slowerBuildNote(entries, times);
    CHECK(note.find("Start-up takes 3 min 10 s, up from 2 min 00 s") != std::string::npos);
    CHECK(note.find("which added or changed TheSewers.esm, Weapons.esp") != std::string::npos);
    times.back().ms = 125000; // within the noise: nothing to say
    CHECK(dg::slowerBuildNote(entries, times).empty());
}

TEST(load_monitor_names_the_cell_of_loose_precombines_and_previs)
{
    namespace dg = fo4mx::diagnostics;
    dg::WorldFileCell c;
    CHECK(dg::worldFileCell("C:\\Games\\Fallout 4\\Data\\Meshes\\Precombined\\SomeMod.esp\\0001a2b3_4F5E6D7C_OC.nif", c));
    CHECK_EQ(c.plugin, std::string("SomeMod.esp"));
    CHECK_EQ(c.cell, std::string("0001A2B3"));
    CHECK(!c.previs);
    CHECK(dg::worldFileCell("D:/MO2/mods/X/Vis/Other Mod.esm/00ABCDEF.uvd", c));
    CHECK_EQ(c.plugin, std::string("Other Mod.esm"));
    CHECK(c.previs);
    CHECK(!dg::worldFileCell("Data\\Meshes\\Precombined\\SomeMod.esp\\readme.txt", c));
    CHECK(!dg::worldFileCell("Data\\Meshes\\Precombined\\0001A2B3_4F5E6D7C_OC.nif", c));
    CHECK(!dg::worldFileCell("Data\\Vis\\SomeMod.esp\\0001A2B3.nif", c));
    CHECK(!dg::worldFileCell("Data\\Textures\\SomeMod.esp\\0001A2B3.uvd", c));

    std::string log;
    auto line = [&](double at, const std::string& text) {
        char stamp[48];
        std::snprintf(stamp, sizeof(stamp), "[14:10:05.123 +%4lld.%03llds] ", static_cast<long long>(at),
                      static_cast<long long>(at * 1000) % 1000);
        log += stamp + text + "\r\n";
    };
    line(0, "Fallout 4 Multiplexer Load Monitor 0.8.0 (F4SE 0.6.23, Fallout 4 1.10.163, thread 100)");
    line(1, "Stage: New game: the engine is loading the world | F4SE message NewGame (thread 100)");
    line(2, "Opened loose file C:\\Data\\Meshes\\Precombined\\SomeMod.esp\\0001A2B3_11111111_OC.nif (0.2 MB, thread 7)");
    line(2.1, "Opened loose file C:\\Data\\Meshes\\Precombined\\SomeMod.esp\\0001A2B3_22222222_OC.nif (0.1 MB, thread 7)");
    line(2.2, "Opened loose file C:\\Data\\Vis\\Other.esp\\00000ABC.uvd (0.0 MB, thread 7)");
    line(2.3, "Opened loose file C:\\Data\\Meshes\\Precombined\\SomeMod.esp\\0001A2B3_33333333_OC.nif (0.1 MB, thread 7)");
    fo4mx::loadmon::Snapshot snap;
    snap.stage = "New game: the engine is loading the world";
    snap.stageSince = 1000;
    snap.current = "Opened loose file 0001A2B3_33333333_OC.nif";
    snap.lastActivity = 2300;
    snap.lastPlugin = "Fallout4.esm";
    line(40, fo4mx::loadmon::quietLine(snap, 40000));
    const auto r = dg::readLoadMonitorLog(log);
    CHECK_EQ(r.cellFiles.size(), size_t(2));
    CHECK_EQ(r.cellFiles[0].meshes, size_t(3));
    CHECK(r.cellFiles[1].previs);
    CHECK_EQ(r.silences.size(), size_t(1));
    CHECK_EQ(r.silences[0].cell, std::string("0001A2B3"));
    CHECK_EQ(r.silences[0].cellPlugin, std::string("SomeMod.esp"));
    const auto text = dg::formatLoadMonitorReading(r);
    CHECK(text.find("Cell: 0001A2B3 of SomeMod.esp (its precombined meshes, loose files)") != std::string::npos);
    CHECK(text.find("2 cells of 2 plugins") != std::string::npos);
    CHECK(text.find("The last one opened: cell 0001A2B3 of SomeMod.esp (3 meshes)") != std::string::npos);
}
