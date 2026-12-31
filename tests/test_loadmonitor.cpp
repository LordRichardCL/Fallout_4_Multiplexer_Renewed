// The Load Monitor's platform-independent core: file kinds, the observed-state record, read counters and
// the text it logs and shows.

#include "Test.hpp"

#include "../src/loadmonitor/MonitorCore.hpp"
#include "diagnostics/LoadMonitorLog.hpp"
#include "diagnostics/RecorderPackage.hpp"
#include "vfs/VirtualFileSystem.hpp"
#include "engine/BuildHistory.hpp"
#include "assets/AssetIndex.hpp"
#include "ba2/Ba2Archive.hpp"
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
    // Streamed sound: its reads are not loading, and a window of only that says so.
    CHECK(isStreamedSound("MUS_MainTheme.xwm") && isStreamedSound("00174778_1.FUZ") && isStreamedSound("a.wav"));
    CHECK(!isStreamedSound("A.esp") && !isStreamedSound("Main.ba2") && !isStreamedSound("x.xwm.txt"));
    CHECK(!a->streamed && !b->streamed);
    TrackedFile* music = t.opened(20, "Data\\Music\\MUS_MainTheme.xwm", FileKind::Loose, 0);
    CHECK(music->streamed);
    music->bytes += 900 * 1024;
    CHECK_EQ(intervalLine(t.takeInterval(), 5),
             std::string("Reads in the last 5 s: MUS_MainTheme.xwm 0.9 MB (streamed sound only: not counted as loading)"));
    music->bytes += 900 * 1024;
    b->bytes += 1024 * 1024;
    CHECK_EQ(intervalLine(t.takeInterval(), 5), std::string("Reads in the last 5 s: Main.ba2 1.0 MB, MUS_MainTheme.xwm 0.9 MB"));
    t.closed(20);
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

// F4SE sends no message when a new game's world is there: it counts as loaded after a while with little reading.
TEST(load_monitor_a_new_game_settles)
{
    constexpr std::uint64_t MB = 1ull << 20;
    NewGameWatch w(20000, 10000, 4 * MB);
    CHECK(!w.settled(500000)); // none begun
    w.start(100000);
    CHECK(!w.settled(119000)); // too soon, however quiet
    CHECK(w.settled(120000));
    w.window(115000, 60 * MB); // still reading the world
    CHECK(!w.settled(124000));
    w.window(120000, 1 * MB); // a sound now and then is not loading
    CHECK(w.settled(125000));
    w.start(100000); // the same one: nothing starts over
    CHECK(w.settled(125000));
    w.start(300000); // another
    CHECK(!w.settled(305000));
}

TEST(load_monitor_plugin_names_keep_their_brackets)
{
    CHECK_EQ(observedPluginName("Reading Patch (1).esp (1.0 MB of 2.0 MB read so far)"), std::string("Patch (1).esp"));
    CHECK_EQ(observedPluginName("Opened plugin Patch (1).ESP"), std::string("Patch (1).ESP"));
    CHECK_EQ(observedPluginName("Reading Big.esm (1.0 MB)"), std::string("Big.esm"));
    CHECK(observedPluginName("Reading A (1) - Main.ba2 (1.0 MB)").empty());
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
    CHECK_EQ(parseHotKey("F24").vk, 0x87);
    CHECK_EQ(parseHotKey("F99999999999999999999").vk, 0); // not understood, never an error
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

namespace {
// A save load that never ends: the main thread draws the loading screen (an overlay in its window loop, two
// mods the game runs through), and the thread loading the save goes round inside SomeMod.dll.
const char* const kDrawing =
    "win32u.dll+0x1064 <- USER32.dll+0xA333 <- gameoverlayrenderer64.dll+0x9F976 <- Fallout4.exe+0xD38E1B <- "
    "HookA.dll+0x208184 <- HookB.dll+0xA2C75 <- Fallout4.exe+0xD36E10 <- KERNEL32.DLL+0x17374";
const char* const kLoadingInMod =
    "ntdll.dll+0x12C70 <- Addictol.dll+0x297637 <- f4se_1_10_163.dll+0x5FED1 <- SomeMod.dll+0x46F42 <- "
    "SomeMod.dll+0x465B2 <- Addictol.dll+0x1D6A18 <- f4se_1_10_163.dll+0x5CE5F <- Fallout4.exe+0x1376E6E";
} // namespace

// 0.9.5: the thread that loads the save is judged, not the one drawing the loading screen, and the DLL named is
// a mod's own, not an overlay's or one its work passes through.
TEST(load_monitor_names_the_mod_on_the_loading_thread)
{
    namespace lm = fo4mx::loadmon;
    lm::ThreadUse main{2060, 100, true, false, kDrawing}, loader{19832, 98, false, true, kLoadingInMod};
    auto r = lm::judgeThreads({main, loader, {6104, 1, false, false, {}}});
    CHECK_EQ(r.busiestModDll, std::string("SomeMod.dll"));
    CHECK(r.loadingSave && r.busiestPercent == 98);
    CHECK(lm::silenceVerdict(r).rfind("Busy inside SomeMod.dll (98% CPU) on the thread loading the save, a DLL", 0) == 0);

    // The same DLL in sample after sample; another silence, or another DLL, starts the count again.
    lm::SameDllCounter same;
    same.add(r, 5, 0);
    CHECK_EQ(r.samples, 1);
    same.add(r, 5, 30000);
    CHECK(lm::silenceVerdict(r).find("the same in 2 samples over 30.0 s, a DLL") != std::string::npos);
    same.add(r, 5, 60000);
    CHECK(lm::silenceVerdict(r).find("the same in 3 samples over 1 min 00 s: it may be stuck there") != std::string::npos);
    same.add(r, 6, 90000);
    CHECK_EQ(r.samples, 1);

    // The loading thread waits: the busy main thread is still only the loading screen.
    loader.percent = 0;
    r = lm::judgeThreads({main, loader});
    CHECK(lm::silenceVerdict(r).rfind("Waiting: the thread loading the save is not using the CPU, and it is inside SomeMod.dll", 0) == 0);
    // ... unless another thread does the work.
    r = lm::judgeThreads({main, loader, {7, 80, false, false, "Worker.dll+0x1 <- KERNEL32.DLL+0x2"}});
    CHECK_EQ(r.busiestModDll, std::string("Worker.dll"));
    CHECK(!r.loadingSave);

    // A save loaded on the main thread itself.
    r = lm::judgeThreads({{1, 99, true, true, kLoadingInMod}, {2, 99, false, false, "Other.dll+0x1"}});
    CHECK_EQ(r.busiestModDll, std::string("SomeMod.dll"));

    // No save loading: of two threads about equally busy, the one in a mod's DLL. A far less busy one is not blamed.
    loader = {19832, 95, false, false, kLoadingInMod};
    CHECK_EQ(lm::judgeThreads({main, loader}).busiestModDll, std::string("SomeMod.dll"));
    loader.percent = 40;
    r = lm::judgeThreads({main, loader});
    CHECK(r.busiestModDll.empty());
    CHECK(lm::silenceVerdict(r).rfind("The main thread is only running the game's window (100% CPU). gameoverlayrenderer64.dll", 0) == 0);
    CHECK(lm::silenceVerdict(lm::judgeThreads({})).rfind("Waiting: no thread", 0) == 0);

    // The game's own code is innermost: a DLL further out is only a hook, unless F4SE called it.
    lm::readStack(r, "Fallout4.exe+0x1 <- HookA.dll+0x2 <- Fallout4.exe+0x3 <- f4se_1_10_163.dll+0x4 <- Fallout4.exe+0x5");
    CHECK(r.busiestModDll.empty());
    CHECK_EQ(r.callerDll, std::string("HookA.dll"));
    CHECK(lm::silenceVerdict(r).rfind("Working in memory", 0) == 0);
    CHECK(lm::silenceVerdict(r).find("HookA.dll, often only a hook") != std::string::npos);
    lm::readStack(r, "Fallout4.exe+0x1 <- SomeMod.dll+0x2 <- Addictol.dll+0x3 <- f4se_1_10_163.dll+0x4 <- Fallout4.exe+0x5");
    CHECK_EQ(r.busiestModDll, std::string("SomeMod.dll"));
    // Nothing else there: the DLL work usually passes through is named after all.
    lm::readStack(r, "ntdll.dll+0x1 <- Addictol.dll+0x2 <- Fallout4.exe+0x3");
    CHECK_EQ(r.busiestModDll, std::string("Addictol.dll"));
}

// 0.9.5: a stack that ended early is read again, and when the caller stays unknown the reading says so.
TEST(load_monitor_reads_a_short_stack_again)
{
    namespace lm = fo4mx::loadmon;
    const std::string full = std::string(kLoadingInMod) + " <- KERNEL32.DLL+0x17374 <- ntdll.dll+0x4CC91";
    CHECK(lm::stackComplete(full));
    CHECK(!lm::stackComplete("Addictol.dll+0x226CA4"));
    CHECK(!lm::stackComplete("ntdll.dll+0x9DC44"));
    CHECK(!lm::stackComplete("could not be read"));
    CHECK_EQ(lm::stackFrames("could not be read"), 0);
    CHECK_EQ(lm::stackFrames("ntdll.dll+0x1 <- 0x7FFE40010C09 (no module)"), 2);
    std::string deep = "A.dll+0x1";
    for (int i = 1; i < lm::kStackFrames; ++i)
        deep += " <- A.dll+0x1";
    CHECK(lm::stackComplete(deep));

    auto readAll = [](std::vector<std::string> stacks, int tries, int& reads) {
        reads = 0;
        return lm::readStackWithRetries([&] { return stacks[static_cast<size_t>(reads++)]; }, [] {}, tries);
    };
    int reads = 0;
    CHECK_EQ(readAll({full}, 6, reads), full); // complete at once: read once
    CHECK_EQ(reads, 1);
    CHECK_EQ(readAll({"Addictol.dll+0x1", "could not be read", full, "Addictol.dll+0x1"}, 4, reads), full);
    CHECK_EQ(reads, 3);
    CHECK_EQ(readAll({"Addictol.dll+0x1", "Addictol.dll+0x1 <- SomeMod.dll+0x2", "Addictol.dll+0x3"}, 3, reads),
             std::string("Addictol.dll+0x1 <- SomeMod.dll+0x2")); // never complete: the longest
    CHECK_EQ(reads, 3);

    // Only the DLL others' work passes through, and the stack ends there.
    auto unknown = lm::judgeThreads({{1, 100, true, false, kDrawing}, {2, 98, false, true, "Addictol.dll+0x226CA4"}});
    CHECK(unknown.callerUnknown);
    const auto text = lm::silenceVerdict(unknown);
    CHECK(text.rfind("Busy inside Addictol.dll (98% CPU) on the thread loading the save. Other mods' work", 0) == 0);
    CHECK(text.find("may be another mod") != std::string::npos && text.find("test without") == std::string::npos);
    // The game called it, as far as the stack shows: the DLL itself is named.
    lm::ThreadReading r;
    lm::readStack(r, "Addictol.dll+0x1 <- Fallout4.exe+0x2 <- KERNEL32.DLL+0x3 <- ntdll.dll+0x4");
    CHECK(!r.callerUnknown && r.busiestModDll == "Addictol.dll");
    lm::readStack(r, "Addictol.dll+0x1 <- SomeMod.dll+0x2");
    CHECK(!r.callerUnknown && r.busiestModDll == "SomeMod.dll");

    // A sample with an unknown caller does not break a mod's run of samples.
    lm::SameDllCounter same;
    auto mod = lm::judgeThreads({{2, 98, false, true, full}});
    same.add(mod, 1, 0);
    same.add(unknown, 1, 30000);
    CHECK_EQ(unknown.samples, 0);
    same.add(mod, 1, 60000);
    CHECK_EQ(mod.samples, 2);
}

// 0.9.5: memory that climbs and falls back again and again is told from ordinary growth.
TEST(load_monitor_tells_repeated_memory_climbs_from_growth)
{
    namespace lm = fo4mx::loadmon;
    auto gb = [](std::initializer_list<double> v) {
        std::vector<std::uint64_t> out;
        for (const double x : v)
            out.push_back(static_cast<std::uint64_t>(x * 1024) << 20);
        return out;
    };
    const auto once = lm::memorySwings(gb({20.5, 24.1, 29.9, 26, 34.7, 28.9, 42, 33.3, 25, 20.8}));
    CHECK_EQ(once.falls, 1); // 25 and then 20.8 are one fall
    CHECK(!once.repeating());
    const auto again = lm::memorySwings(gb({20.5, 26, 42, 33.3, 20.8, 22, 22.8}));
    CHECK(again.repeating());
    const auto text = lm::memoryDuringSilence(2ll << 30, again);
    CHECK(text.rfind("Committed memory climbed to 42.0 GB and fell back to 20.8 GB and is climbing again", 0) == 0);
    const auto twice = lm::memorySwings(gb({20.5, 42, 20.8, 33.3, 42, 21.4}));
    CHECK_EQ(twice.falls, 2);
    CHECK(lm::memoryDuringSilence(0, twice).find("2 times so far") != std::string::npos);
    // Growth, a list moved as it grows, small changes and freeing are none of these.
    CHECK(!lm::memorySwings(gb({4, 8, 12, 16, 20})).repeating());
    CHECK_EQ(lm::memorySwings(gb({4, 20, 15, 28, 22, 40, 31})).falls, 0);
    CHECK_EQ(lm::memorySwings(gb({4, 6, 4, 6, 4})).falls, 0);
    CHECK_EQ(lm::memorySwings(gb({20, 12, 4})).falls, 0);
    CHECK_EQ(lm::memorySwings({}).falls, 0);
    CHECK(lm::memoryDuringSilence(1200ll << 20, lm::memorySwings(gb({4, 5.2}))).find("grew +1.2 GB") != std::string::npos);
}

// An older monitor's log of a save load that never ends: its own reading blamed the overlay; the app reads the
// samples again, names the mod, and does not call it a crash.
TEST(load_monitor_log_of_an_endless_save_load_names_the_mod)
{
    std::string log;
    auto line = [&](double at, const std::string& text) {
        char stamp[48];
        std::snprintf(stamp, sizeof(stamp), "[14:10:05.123 +%4lld.%03llds] ", static_cast<long long>(at), 0LL);
        log += stamp + text + "\r\n";
    };
    auto build = [&](const std::string& version, const std::string& reading) {
        log.clear();
        line(0, "Fallout 4 Multiplexer Load Monitor " + version + " loaded (F4SE 0.6.23, Fallout 4 1.10.163, thread 2060). "
                "Observation only: nothing is changed.");
        line(400, "Stage: Main menu reached | F4SE message GameLoaded (thread 2060)");
        line(500, "Stage: Loading a save | F4SE message PreLoadGame: Save100 (thread 19832)");
        fo4mx::loadmon::Snapshot s;
        s.stage = "Loading a save";
        s.stageSince = 500000;
        s.current = "Reading a.dds (0.1 MB of 0.1 MB read so far)";
        s.lastActivity = 530000;
        const double memory[] = {20.5, 42, 20.8, 30, 42, 21};
        for (int i = 0; i < 3; ++i) {
            const double at = 545 + i * 30;
            line(at, fo4mx::loadmon::quietLine(s, static_cast<long long>(at) * 1000));
            line(at, "Threads using CPU, measured over 1.0 s (164 threads; 100% = one core): thread 2060 (main) 100%, "
                     "thread 19832 98%, thread 6104 1%; main thread 100%");
            line(at, std::string("  thread 2060 (main) is at: ") + kDrawing);
            line(at, std::string("  thread 19832 is at: ") + kLoadingInMod);
            line(at, "Reading: " + reading + " (a guess from where the threads are, not a confirmed cause)");
            for (int k = 0; k < 2; ++k) {
                char m[96];
                std::snprintf(m, sizeof(m), "Memory: game %.1f GB committed (peak 42.0 GB), 14.4 GB in RAM", memory[i * 2 + k]);
                line(at + 5 + k * 5, m);
            }
        }
        return fo4mx::diagnostics::readLoadMonitorLog(log);
    };
    const auto r = build("0.9.4", "Busy inside gameoverlayrenderer64.dll (100% CPU), a DLL that is neither");
    CHECK_EQ(r.silences.size(), size_t(1));
    CHECK(r.silences[0].verdict.rfind("Busy inside SomeMod.dll (98% CPU) on the thread loading the save, the same in 3 "
                                      "samples over 1 min 00 s", 0) == 0);
    CHECK(r.silences[0].memory.find("2 times so far") != std::string::npos);
    const auto ending = fo4mx::diagnostics::loadMonitorEnding(r);
    CHECK(ending.rfind("The log ends during a save load, which had not finished", 0) == 0);
    CHECK(ending.find("SomeMod.dll") != std::string::npos && ending.find("crash") == std::string::npos);
    // From 0.9.5 the monitor's own reading is taken as written.
    CHECK_EQ(build("0.9.5", "Busy inside Written.dll").silences[0].verdict, std::string("Busy inside Written.dll"));
}

// 0.9.6: a save's name without the character's, and with the place: the game uses a save's number again.
TEST(load_monitor_save_names_are_short_and_told_apart)
{
    namespace lm = fo4mx::loadmon;
    CHECK_EQ(lm::shortSaveName("Save126_D01073D9_4E415445_QASmoke_031013_20261229013218_50_2"), std::string("Save126 (QASmoke, level 50)"));
    CHECK_EQ(lm::shortSaveName("Save126_D01073D9_4E415445_GoodneighborTheMemoryDen_031034_20261229184431_50_2"),
             std::string("Save126 (GoodneighborTheMemoryDen, level 50)"));
    CHECK_EQ(lm::shortSaveName("Save100_D2867276S4E6F7261_Commonwealth_000724_20261228210129_14_2"),
             std::string("Save100 (Commonwealth, level 14)"));
    CHECK_EQ(lm::shortSaveName("Autosave3_D01073D9_4E415445_My_Own_Cell_031012_20261228213525_50_2"),
             std::string("Autosave3 (My_Own_Cell, level 50)"));
    CHECK_EQ(lm::shortSaveName("Quicksave0_4E415445"), std::string("Quicksave0"));
    CHECK_EQ(lm::shortSaveName("MySave"), std::string("MySave"));
    CHECK_EQ(lm::shortSaveName(""), std::string());
}

// 0.9.6: the order saves are loaded in, and a load that never finished, known in the next session.
TEST(load_monitor_knows_the_order_of_saves_and_loads_that_never_finished)
{
    namespace lm = fo4mx::loadmon;
    const std::string bad = "Save126_D01073D9_4E415445_QASmoke_031013_20261229013218_50_2";
    const std::string good = "Save110_D01073D9_4E415445_Commonwealth_030717_20261226054127_48_2";
    lm::SaveOrder order;
    const auto first = order.start(bad);
    CHECK_EQ(first, std::string("first save loaded since the game started"));
    order.finished(good, false);
    CHECK_EQ(order.start(good), first + " (tried again after the game refused it)");
    CHECK_EQ(order.start(bad), first + " (the game had refused Save110 (Commonwealth, level 48) just before)");
    order.finished(good, true);
    const auto after = order.start(bad);
    CHECK_EQ(after, std::string("loaded after Save110 (Commonwealth, level 48)"));
    order.newGame();
    CHECK_EQ(order.start(bad), std::string("loaded after a new game"));

    auto entry = [](const char* when, const char* kind, const std::string& save, const std::string& how) {
        lm::LoadTime t, back;
        t.when = when;
        t.kind = kind;
        t.detail = save;
        t.version = "0.9.6";
        t.order = how;
        CHECK(lm::parseLoadTime(lm::loadTimeLine(t), back));
        CHECK_EQ(back.order, how);
        return back;
    };
    const std::vector<lm::LoadTime> file = {entry("2026-12-28 20:00:00", "start-up", {}, {}),
                                            entry("2026-12-28 20:01:00", "save started", good, first),
                                            entry("2026-12-28 20:01:20", "save", good, first),
                                            entry("2026-12-29 10:50:01", "start-up", {}, {}),
                                            entry("2026-12-29 10:50:11", "save started", bad, first)};
    lm::SaveHistory h;
    for (const auto& t : file)
        h.add(t);
    h.endOfFile();
    CHECK(h.lastSessionLine().rfind("Last time, the load of Save126 (QASmoke, level 50) never finished (2026-12-29 10:50:11, first", 0) == 0);
    CHECK(h.noteAtStart(good).empty());
    CHECK(h.noteAtStart(bad).find("never finished loading the last time") != std::string::npos);
    CHECK(h.noteWhenLoaded(bad, after).find("The order the saves are loaded in may matter") != std::string::npos);
    CHECK(h.noteWhenLoaded(bad, first).find("order the saves") == std::string::npos);
    h.add(entry("2026-12-29 12:00:00", "save", bad, after));
    CHECK(h.noteAtStart(bad).empty());

    // An unfinished load two sessions ago is still known for that save, but is not the last session's.
    lm::SaveHistory older;
    for (const auto& t : file)
        older.add(t);
    older.add(entry("2026-12-29 11:00:00", "start-up", {}, {}));
    older.endOfFile();
    CHECK(older.lastSessionLine().empty() && !older.noteAtStart(bad).empty());

    // The app lists the load that never ended, not the start of each one that did.
    CHECK_EQ(lm::settledLoadTimes(file).size(), size_t(4));
    const auto text = fo4mx::diagnostics::formatLoadTimes(file);
    CHECK(text.find("2026-12-29 10:50:11  save not finished (" + bad + "), first save") != std::string::npos);
    CHECK(text.find("save started") == std::string::npos);
}

// 0.9.6: which loaded modules are F4SE mods, their versions, and the lines the app reads back.
TEST(load_monitor_lists_f4se_mods_with_versions)
{
    namespace lm = fo4mx::loadmon;
    CHECK(lm::f4sePluginPath("D:\\Games\\Fallout 4\\Data\\F4SE\\Plugins\\Addictol.dll"));
    CHECK(lm::f4sePluginPath("E:/MO2/mods/Addictol/f4se/plugins/addictol.DLL"));
    CHECK(!lm::f4sePluginPath("D:\\Games\\Fallout 4\\f4se_1_11_240.dll"));
    CHECK(!lm::f4sePluginPath("D:\\Data\\F4SE\\Plugins\\Sub\\helper.dll"));
    CHECK(!lm::f4sePluginPath("addictol.dll"));

    auto resource = [](std::uint32_t high, std::uint32_t low) {
        std::string s(40, 'x'); // the block's header and key come first
        for (const std::uint32_t v : {0xFEEF04BDu, 0x00010000u, high, low, high, low})
            for (int i = 0; i < 4; ++i)
                s += static_cast<char>((v >> (8 * i)) & 0xFF);
        return s;
    };
    CHECK_EQ(lm::fixedFileVersion(resource((1u << 16) | 9, 0)), std::string("1.9.0"));
    CHECK_EQ(lm::fixedFileVersion(resource((1u << 16) | 9, (3u << 16) | 2)), std::string("1.9.3.2"));
    CHECK(lm::fixedFileVersion(resource(0, 0)).empty());
    CHECK(lm::fixedFileVersion(resource(1u << 16, 0).substr(0, 48)).empty()); // cut short
    CHECK(lm::fixedFileVersion("").empty());
    CHECK_EQ(lm::packedPluginVersion((1u << 24) | (2u << 16) | (3u << 4)), std::string("1.2.3"));
    CHECK_EQ(lm::packedPluginVersion(7), std::string("7"));
    CHECK(lm::packedPluginVersion(0).empty());

    lm::F4seMod m;
    CHECK(lm::parseF4seModLine(lm::f4seModLine({"My Mod 2.dll", "1.2.3"}), m));
    CHECK(m.dll == "My Mod 2.dll" && m.version == "1.2.3");
    CHECK(lm::parseF4seModLine(lm::f4seModLine({"Old.dll", ""}), m) && m.version.empty());
    CHECK(!lm::parseF4seModLine("F4SE mods loaded: 3 (the DLLs)", m));
}

// 0.9.6: the short report has what a helper needs, and no folder path or character name.
TEST(load_monitor_short_report)
{
    namespace lm = fo4mx::loadmon;
    CHECK_EQ(lm::withoutPaths("Opened loose file C:\\Users\\Some One\\Data\\a b.dds (0.1 MB)"), std::string("Opened loose file a b.dds (0.1 MB)"));
    CHECK_EQ(lm::withoutPaths("C:\\Program Files (x86)\\X\\a.esp; D:\\Y\\b.esp"), std::string("a.esp; b.esp"));
    CHECK_EQ(lm::withoutPaths("at 10:50:11, 3/4 done"), std::string("at 10:50:11, 3/4 done"));

    CHECK(lm::waitLine(15000).find("about 2 more minutes") != std::string::npos);
    CHECK(lm::waitLine(75000).find("about 1 more minute ") != std::string::npos);
    CHECK(lm::waitLine(119999).find("a little longer") != std::string::npos);
    CHECK(lm::waitLine(120000).find("you can close the game") != std::string::npos);

    lm::ReportData d;
    d.version = "0.9.6";
    d.started = "2026-12-29 10:49:06";
    d.game = "F4SE 0.7.9, Fallout 4 1.11.240";
    d.now = 91000;
    d.stage = "Loading a save";
    d.startup = "59.9 s to the main menu";
    d.saves.push_back({"10:50:11", lm::shortSaveName("Save126_D01073D9_4E415445_QASmoke_031013_20261229013218_50_2"),
                       "first save loaded since the game started", {}, 66000});
    d.quiet.ms = 11000;
    d.quiet.stage = d.stage;
    d.quiet.lastSeen = "Opened loose file C:\\Users\\Someone\\Data\\x.dds";
    d.quiet.sampled = true;
    d.quiet.reading = lm::judgeThreads({{2, 98, false, true, kLoadingInMod}});
    lm::SameDllCounter same;
    for (const long long at : {5000, 8000, 11000})
        same.add(d.quiet.reading, 1, at);
    auto text = lm::reportText(d);
    CHECK(text.find("Save126 (QASmoke, level 50): NOT FINISHED after 25.0 s (first save loaded") != std::string::npos);
    // Three quick looks in six seconds are no proof of being stuck.
    CHECK(text.find("it may be stuck there") == std::string::npos);
    CHECK(text.find("How sure: low, only 3 looks in a short time") != std::string::npos);
    CHECK(text.find("too early to tell") != std::string::npos && text.find("Load another save first") != std::string::npos);
    CHECK(text.find("Test without the mod SomeMod.dll comes from") != std::string::npos);
    CHECK(text.find("Users") == std::string::npos && text.find("4E415445") == std::string::npos);
    CHECK(text.find("F4SE mods in use: not listed yet") != std::string::npos);
    CHECK(text.find("For the mod author") == std::string::npos); // no look was kept

    same.add(d.quiet.reading, 1, 125000);
    d.quiet.ms = 125000;
    d.mods = {{"Addictol.dll", "1.9.0"}, {"Old.dll", ""}};
    d.modsKnown = true;
    text = lm::reportText(d);
    CHECK(text.find("How sure: medium, the same in 4 looks over 2 min 00 s") != std::string::npos);
    CHECK(text.find("too early to tell") == std::string::npos);
    CHECK(text.find("F4SE mods in use (2):\n  Addictol.dll 1.9.0\n  Old.dll\n") != std::string::npos);

    // What called a memory DLL is not known: that mod is not to be tested away.
    d.quiet.reading = lm::judgeThreads({{2, 98, false, true, "Addictol.dll+0x226CA4"}});
    text = lm::reportText(d);
    CHECK(text.find("How sure: low, because what called Addictol.dll") != std::string::npos);
    CHECK(text.find("Test without") == std::string::npos);

    // It went on, and loaded: nothing to try.
    d.quiet.ended = true;
    d.saves.back().result = "loaded in 40.0 s";
    text = lm::reportText(d);
    CHECK(text.find("(then it went on)") != std::string::npos && text.find("Worth trying") == std::string::npos);
}

// 0.9.6: the app reads the quick checks, the order of the saves and the F4SE mods; a log cut short is not called
// a crash, and two sessions' mods are compared.
TEST(load_monitor_log_cut_short_says_so)
{
    namespace lm = fo4mx::loadmon;
    namespace dg = fo4mx::diagnostics;
    auto build = [](bool goesOn, const std::string& version, const std::string& extraMod) {
        std::string log;
        auto line = [&](double at, const std::string& text) {
            char stamp[48];
            std::snprintf(stamp, sizeof(stamp), "[10:50:05.123 +%4lld.000s] ", static_cast<long long>(at));
            log += stamp + text + "\r\n";
        };
        line(0, "Fallout 4 Multiplexer Load Monitor 0.9.6 loaded (F4SE 0.7.9, Fallout 4 1.11.240, thread 1). Observation only: nothing is changed.");
        line(1, lm::f4seModLine({"Addictol.dll", version}));
        if (!extraMod.empty())
            line(1, lm::f4seModLine({extraMod, ""}));
        line(60, "Stage: Main menu reached | F4SE message GameLoaded (thread 1)");
        line(66, "Stage: Loading a save | F4SE message PreLoadGame: Save126 (thread 2)");
        line(66, "Save order: Save126, first save loaded since the game started");
        lm::Snapshot s;
        s.stage = "Loading a save";
        s.stageSince = 66000;
        s.current = "Reading Fallout4 - Animations.ba2 (17.6 MB of 343.1 MB read so far)";
        s.lastActivity = 70000;
        for (const double at : {75, 78, 81}) {
            line(at, lm::quickCheckLine(s, static_cast<long long>(at) * 1000));
            line(at + 1, "Reading: Busy inside SomeMod.dll (98% CPU) (a guess from where the threads are, not a confirmed cause)");
        }
        if (goesOn) {
            line(83, "Activity observed again after 13.0 s: Reading a.dds");
            line(90, "Stage: Save loaded | F4SE message PostLoadGame: loaded (thread 2)");
        } else {
            line(84, "Memory: game 7.8 GB committed (peak 7.8 GB), 6.9 GB in RAM");
        }
        return dg::readLoadMonitorLog(log);
    };
    const auto cut = build(false, "1.9.0", "New.dll");
    CHECK_EQ(cut.silences.size(), size_t(1));
    CHECK(cut.silences[0].quickOnly && cut.silences[0].ms == 11000);
    CHECK_EQ(dg::quietAtEnd(cut), 14000LL);
    const auto ending = dg::loadMonitorEnding(cut);
    CHECK(ending.rfind("The log ends too early to be sure", 0) == 0);
    CHECK(ending.find("only 14.0 s") != std::string::npos && ending.find("SomeMod.dll") != std::string::npos);
    const auto text = dg::formatLoadMonitorReading(cut);
    CHECK(text.find("Saves, in the order they were loaded:\n  +66.0 s  Save126, first save") != std::string::npos);
    CHECK(text.find("F4SE mods in use, 2 (their DLLs):\n  Addictol.dll 1.9.0, New.dll\n") != std::string::npos);

    const auto fine = build(true, "1.8.0", {});
    CHECK(fine.silences.empty()); // a few quiet seconds in a load that went on
    CHECK_EQ(dg::quietAtEnd(fine), 0LL);
    const auto both = dg::compareLoadMonitorReadings(fine, "a.log", cut, "b.log");
    CHECK(both.find("another version: Addictol.dll, A 1.8.0, B 1.9.0") != std::string::npos);
    CHECK(both.find("only in B: New.dll (no version)") != std::string::npos);
    auto old = fine;
    old.f4seMods.clear();
    CHECK(dg::compareLoadMonitorReadings(old, "a", cut, "b").find("only B lists them") != std::string::npos);
}

// 0.9.7 (Detail=1): the plugins the game loads, and what a plugin or a save needs that is not among them.
TEST(load_monitor_finds_plugins_that_are_needed_but_not_loaded)
{
    namespace lm = fo4mx::loadmon;
    const auto active = lm::activePlugins("\xEF\xBB\xBF# comment\r\n*ModA.esp\r\n\r\nOld.esp\r\n  *Small.esl  \r\n*Last.esp", "ccA.esl\r\nccB.esl\r\n");
    CHECK(active.known);
    CHECK(active.names == std::vector<std::string>({"ModA.esp", "Small.esl", "Last.esp"}));
    CHECK(active.on.count("ccb.esl") && active.on.count("dlccoast.esm") && !active.on.count("old.esp"));
    CHECK(!lm::activePlugins("", "ccA.esl").known);
    CHECK(!lm::activePlugins("Old.esp\nModA.esp", "").known); // nothing marked: not the format known

    const std::set<std::string> data = {"Fallout4.esm", "MODA.esp", "Old.esp", "ccA.esl"};
    const auto inData = [&](const std::string& n) { return data.count(n) != 0; };
    const std::vector<std::string> needed = {"Fallout4.esm", "MODA.esp", "ammo.esl", "Old.esp", "ccA.esl"};
    const auto missing = lm::notLoaded(needed, active, inData);
    CHECK_EQ(lm::neededText(missing), std::string("ammo.esl (not in Data), Old.esp (in Data, but switched off)"));
    CHECK_EQ(lm::neededText(missing, 1), std::string("ammo.esl (not in Data) and 1 more"));
    // Without a load order only the files in Data are known.
    CHECK_EQ(lm::notLoaded(needed, {}, inData).size(), size_t(1));
    CHECK_EQ(lm::pluginNeedsLine("B.esp", missing), "Plugin needs: B.esp needs " + lm::neededText(missing));
    CHECK_EQ(lm::saveNeedsLine("Save1", 5, {}), std::string("Save needs: Save1: all 5 plugins it was made with are loaded"));
    CHECK(lm::saveNeedsLine("Save1", 5, missing).find("2 of the 5 plugins it was made with not loaded: ammo.esl") != std::string::npos);
}

TEST(load_monitor_reads_the_masters_of_a_plugin)
{
    namespace lm = fo4mx::loadmon;
    auto field = [](const std::string& type, const std::string& data) {
        return type + std::string{static_cast<char>(data.size() & 0xFF), static_cast<char>(data.size() >> 8)} + data;
    };
    const std::string body = field("HEDR", std::string(12, '\1')) + field("CNAM", std::string("Me\0", 3)) +
                             field("MAST", std::string("Fallout4.esm\0", 13)) + field("DATA", std::string(8, '\0')) +
                             field("MAST", std::string("ammo.esl\0", 9)) + field("DATA", std::string(8, '\0')) +
                             field("ONAM", std::string(600, '\7'));
    std::string bytes = "TES4";
    for (int i = 0; i < 4; ++i)
        bytes += static_cast<char>((body.size() >> (8 * i)) & 0xFF);
    bytes += std::string(16, '\0') + body;
    std::vector<std::string> masters;
    std::uint64_t more = 0;
    CHECK(lm::pluginMasters(bytes + "GRUP....", masters, more));
    CHECK(more == 0 && masters == std::vector<std::string>({"Fallout4.esm", "ammo.esl"}));
    // Only the start was read: how much is needed is told, and nothing past it is touched.
    for (size_t n = 0; n < bytes.size(); ++n) {
        const bool plugin = lm::pluginMasters(std::string_view(bytes).substr(0, n), masters, more);
        CHECK_EQ(plugin, n >= 24);
        CHECK(!plugin || more == bytes.size());
        CHECK(masters.size() <= 2);
    }
    CHECK(!lm::pluginMasters("not a plugin at all, just some text", masters, more));
}

// The monitor's own reader of a save's plugin list agrees with the app's, and refuses a damaged one.
TEST(load_monitor_reads_the_plugins_of_a_save)
{
    namespace lm = fo4mx::loadmon;
    const auto raw = fo4mx::fixtures::fakeSave({"Fallout4.esm", "ModA.esp"}, {"Small.esl"});
    const std::string save(raw.begin(), raw.end());
    size_t length = save.size();
    const auto fetch = [&](std::uint64_t at, size_t n) {
        return at >= length ? std::string() : save.substr(static_cast<size_t>(at), std::min(n, length - static_cast<size_t>(at)));
    };
    std::vector<std::string> plugins;
    CHECK(lm::savePlugins(fetch, plugins));
    CHECK(plugins == std::vector<std::string>({"Fallout4.esm", "ModA.esp", "Small.esl"}));
    for (length = 0; length < save.size() - 40; ++length)
        CHECK(!lm::savePlugins(fetch, plugins) && plugins.empty());
}

// 0.9.8 (Detail=1): what each F4SE mod stored beside a save, and a file that is damaged.
TEST(load_monitor_reads_what_mods_stored_beside_a_save)
{
    namespace lm = fo4mx::loadmon;
    const auto u32 = [](std::uint32_t v) {
        std::string s;
        for (int i = 0; i < 4; ++i)
            s += static_cast<char>((v >> (8 * i)) & 0xFF);
        return s;
    };
    const auto mod = [&](std::uint32_t code, const std::vector<size_t>& parts) {
        std::string data;
        for (const size_t n : parts)
            data += u32(1) + u32(1) + u32(static_cast<std::uint32_t>(n)) + std::string(n, 'x');
        return u32(code) + u32(static_cast<std::uint32_t>(parts.size())) + u32(static_cast<std::uint32_t>(data.size())) + data;
    };
    const auto read = [](const std::string& file, lm::CoSave& c) {
        return lm::readCoSave([&](std::uint64_t at, size_t n) { return at < file.size() ? file.substr(static_cast<size_t>(at), n) : std::string(); },
                              file.size(), c);
    };
    // As F4SE writes them: the file begins with the letters, a mod's code is its letters as a number.
    const std::string head = "F4SE" + u32(1) + u32(0x00070090) + u32(0x010B0F00);
    const std::string good = head + u32(4) + mod(0, {40, 50}) + mod(0x46344545, {30000, 30000, 7}) + mod(0x00000007, {5}) +
                             mod(0x4D534657, {11u << 20});
    lm::CoSave c;
    CHECK(read(good, c));
    CHECK(!c.damaged);
    CHECK_EQ(c.mods.size(), size_t(4));
    CHECK(c.mods[0].code == "MSFW" && c.mods[1].code == "F4EE" && c.mods[1].parts == 3);
    CHECK_EQ(lm::coSaveLine("Save1", c),
             std::string("Mod data in the save: Save1: 11.1 MB from 4 F4SE mods: MSFW 11.0 MB in 1 part (LARGE), F4EE 59 KB in 3 parts, "
                         "F4SE itself 1 KB in 2 parts, 0x00000007 1 KB in 1 part"));

    // Cut off anywhere, or a length that does not add up: told, and never read past the end.
    const std::string small = head + u32(2) + mod(0x46344545, {30, 7}) + mod(0x41424344, {9});
    CHECK(read(small, c) && !c.damaged);
    for (size_t n = 0; n < small.size(); ++n)
        CHECK_EQ(read(small.substr(0, n), c), n >= 20);
    for (size_t n = 20; n < small.size(); ++n)
        CHECK(read(small.substr(0, n), c) && c.damaged);
    std::string bad = small;
    bad[20 + 12 + 8] = 31; // the first part's length
    CHECK(read(bad, c) && c.damaged && c.mods[0].broken && !c.mods[1].broken);
    CHECK(lm::coSaveLine("Save1", c).find("It looks DAMAGED: the data of F4EE does not add up") != std::string::npos);
    bad = small;
    bad[20 + 4] = bad[20 + 5] = bad[20 + 6] = bad[20 + 7] = '\xFF'; // four billion parts
    CHECK(read(bad, c));
    CHECK(!read("F4SE" + u32(2) + std::string(40, '\0'), c)); // a newer form
    CHECK(!read(std::string(100, '\0'), c));
}

// 0.9.8: Fallout 4's saves, reads that another mod hides, and what the short report adds.
TEST(load_monitor_tells_hidden_reads_and_suggests_detail)
{
    namespace lm = fo4mx::loadmon;
    namespace dg = fo4mx::diagnostics;
    CHECK(lm::classify("C:\\Users\\x\\Documents\\My Games\\Fallout4\\Saves\\Save1.fos", "c:\\g\\data\\") == lm::FileKind::Save);
    lm::FileTable files;
    auto* f = files.opened(5, "C:\\Saves\\Save1 (Commonwealth, level 5)", lm::FileKind::Save, 100);
    CHECK_EQ(f->name, std::string("Save1 (Commonwealth, level 5)"));
    CHECK(files.closed(5) == f && files.closed(5) == nullptr);

    const auto busy = lm::silenceReadsLine(300u << 20, 15000), idle = lm::silenceReadsLine(3u << 20, 15000);
    CHECK(busy.find("300.0 MB. The game is still reading files") != std::string::npos);
    CHECK(idle.find("3.0 MB. Next to nothing") != std::string::npos);
    CHECK(lm::silenceReadsLine(30u << 20, 600000).find("Next to nothing") != std::string::npos); // music and the like
    CHECK(lm::silenceReadsLine(0, 0).find("Next to nothing") != std::string::npos);

    std::string log;
    auto line = [&](double at, const std::string& text) {
        char stamp[48];
        std::snprintf(stamp, sizeof(stamp), "[14:10:05.123 +%4lld.000s] ", static_cast<long long>(at));
        log += stamp + text + "\r\n";
    };
    line(0, "Fallout 4 Multiplexer Load Monitor 0.9.8 loaded (F4SE 0.7.9, Fallout 4 1.11.240, thread 1). Observation only: nothing is changed.");
    line(50, "At game data ready: 842 archives and 753 plugin files opened; reads seen: plugins 0 (0.0 MB), archives 0 (0.0 MB); loose files opened: 5");
    CHECK(dg::readLoadMonitorLog(log).hiddenReads.find("another mod seems to read the files") != std::string::npos); // an older log
    line(50, "File reads: " + lm::hiddenReadsText("Other.dll"));
    line(60, "Stage: Loading a save | F4SE message PreLoadGame: Save1 (thread 2)");
    line(61, "Mod data in the save: Save1: 11.1 MB from 1 F4SE mods: MSFW 11.0 MB in 1 part (LARGE)");
    lm::Snapshot s;
    s.stage = "Loading a save";
    s.stageSince = 60000;
    s.current = "Reading Save1 (0.1 MB read so far)";
    s.lastActivity = 62000;
    line(77, lm::quietLine(s, 77000));
    line(77, busy);
    const auto r = dg::readLoadMonitorLog(log);
    const auto text = dg::formatLoadMonitorReading(r);
    CHECK(text.find("Note: the game's file reads can't be seen in this session: Other.dll has taken them over") != std::string::npos);
    CHECK(text.find("MSFW 11.0 MB in 1 part (LARGE)") != std::string::npos);
    CHECK(text.find("     Read by any route during this silence: 300.0 MB") != std::string::npos);
    std::string seen = log;
    seen.replace(seen.find("plugins 0 (0.0 MB)"), 18, "plugins 9 (0.5 MB)");
    seen.erase(seen.find("File reads: "), 12);
    CHECK(dg::readLoadMonitorLog(seen).hiddenReads.empty());

    // The suggestion: only with Detail=0, for a load that never finished, until a save loads.
    lm::ReportData d;
    const auto suggests = [&] { return lm::reportText(d).find("Detail is switched off") != std::string::npos; };
    CHECK(!suggests());
    d.lastSession = "Last time, the load of Save1 never finished";
    CHECK(suggests());
    d.detail = true;
    CHECK(!suggests());
    d.detail = false;
    d.saves.push_back({"14:10:05", "Save1", "first save loaded since the game started", "loaded in 20.0 s", 0});
    CHECK(!suggests());
    d.saves.push_back({"14:12:05", "Save2", "loaded after Save1", "", 0});
    CHECK(!suggests()); // loading, not stuck
    d.quiet.ms = 20000;
    d.quiet.reads = busy;
    CHECK(suggests());
    d.modData = r.modData[0];
    d.hiddenReads = r.hiddenReads;
    const auto report = lm::reportText(d);
    CHECK(report.find("300.0 MB") != std::string::npos && report.find("MSFW 11.0 MB") != std::string::npos);
    CHECK(report.find("Note: the game's file reads can't be seen") != std::string::npos);
}

// 0.9.9: what a mod's author needs to look up the place, and nothing that names the player.
TEST(load_monitor_report_has_a_part_for_the_mod_author)
{
    namespace lm = fo4mx::loadmon;
    const auto look = [](lm::ReportQuiet& q, const std::string& stack) { q.look(lm::judgeThreads({{2, 98, false, true, stack}})); };
    lm::ReportData d;
    d.game = "F4SE 0.7.9, Fallout 4 1.11.240";
    d.mods = {{"SomeMod.dll", "1.2.3"}, {"Hook.dll", "2.0"}, {"Addictol.dll", "1.9.0"}, {"Mod.dll", "9"}};
    d.modsKnown = true;
    d.saves.push_back({"10:50:11", "Save1 (Commonwealth, level 5)", "first save loaded since the game started", "", 0});
    d.quiet.ms = 65000;
    d.quiet.stage = "Loading a save";
    look(d.quiet, "SomeMod.dll+0x10 <- Fallout4.exe+0x20");
    look(d.quiet, "SomeMod.dll+0x10 <- Fallout4.exe+0x20 <- Hook.dll+0x30 <- Fallout4.exe+0x40");
    look(d.quiet, "SomeMod.dll+0x99 <- Fallout4.exe+0x20");
    CHECK_EQ(d.quiet.places.size(), size_t(2)); // the same place once, with the longer stack
    look(d.quiet, "Addictol.dll+0x226CA4");      // its caller unknown: says nothing against SomeMod
    CHECK_EQ(d.quiet.reading.busiestModDll, std::string("SomeMod.dll"));
    auto text = lm::reportText(d);
    CHECK(text.find("  DLL: SomeMod.dll 1.2.3\n  Game: F4SE 0.7.9, Fallout 4 1.11.240\n"
                    "  When: Loading a save, first save loaded since the game started, 1 min 05 s without file activity\n"
                    "  Thread: the one loading the save, 98% of a core\n") != std::string::npos);
    CHECK(text.find("    SomeMod.dll+0x10 <- Fallout4.exe+0x20 <- Hook.dll+0x30 <- Fallout4.exe+0x40\n    SomeMod.dll+0x99 <- ") != std::string::npos);
    CHECK(text.find("  Other mods on the way there: Hook.dll 2.0\n") != std::string::npos); // not Mod.dll
    CHECK(text.find("could not be read") == std::string::npos);

    // Only a DLL others' work passes through was seen: said, with its place all the same.
    d.quiet = {};
    d.quiet.ms = 20000;
    look(d.quiet, "Addictol.dll+0x226CA4");
    look(d.quiet, "Addictol.dll+0x225A28");
    text = lm::reportText(d);
    CHECK(text.find("  DLL: Addictol.dll 1.9.0\n") != std::string::npos);
    CHECK(text.find("    Addictol.dll+0x226CA4\n    Addictol.dll+0x225A28\n  What called the DLL could not be read.\n") != std::string::npos);
    // Another mod found later starts its own list; the game's own work gives no part.
    look(d.quiet, "SomeMod.dll+0x10 <- Fallout4.exe+0x20");
    CHECK(d.quiet.places == std::vector<std::string>{"SomeMod.dll+0x10 <- Fallout4.exe+0x20"});
    look(d.quiet, "Fallout4.exe+0x20 <- KERNEL32.DLL+0x1 <- ntdll.dll+0x2");
    CHECK(d.quiet.places.empty() && lm::authorPart(d).empty());
    for (int i = 0; i < 20; ++i)
        look(d.quiet, "SomeMod.dll+0x1" + std::to_string(i) + " <- Fallout4.exe+0x20");
    CHECK_EQ(d.quiet.places.size(), size_t(5));
}

// 0.10.0 (Compact=1): files are counted, and the last ones opened are always at the log's end.
TEST(load_monitor_compact_log)
{
    namespace lm = fo4mx::loadmon;
    // The file as Windows would have it after each write.
    std::string file;
    const auto apply = [&](const lm::CompactLog::Write& w) {
        CHECK(w.at <= file.size());
        file.replace(static_cast<size_t>(w.at), std::min(file.size() - static_cast<size_t>(w.at), w.bytes.size()), w.bytes);
        CHECK_EQ(w.cut, file.size() > w.at + w.bytes.size());
        if (w.cut)
            file.resize(static_cast<size_t>(w.at) + w.bytes.size());
    };
    const std::string head = "-- The last files opened (a compact log does not list the others):\r\n";
    lm::CompactLog log;
    apply(log.keep("A\r\n"));
    CHECK_EQ(file, std::string("A\r\n"));
    std::string last;
    for (int i = 0; i < 50; ++i) {
        const std::string line = "file " + std::to_string(i) + (i % 7 ? "" : " with a longer name") + "\r\n";
        apply(log.file(line));
        if (i >= 30)
            last += line;
    }
    CHECK_EQ(file, "A\r\n" + head + last);
    apply(log.keep("B\r\n")); // before them: they stay at the end
    CHECK_EQ(file, "A\r\nB\r\n" + head + last);
    apply(log.status("running 1, all is well\r\n"));
    apply(log.status("running 2\r\n"));
    CHECK_EQ(file, "A\r\nB\r\n" + head + last + "running 2\r\n");
    log.settle(); // a silence: they stay where they are, and what follows comes after
    apply(log.keep("quiet\r\n"));
    CHECK_EQ(file, "A\r\nB\r\n" + head + last + "quiet\r\n");
    log.settle();
    apply(log.file("one\r\n"));
    apply(log.keep("end\r\n"));
    CHECK_EQ(file, "A\r\nB\r\n" + head + last + "quiet\r\nend\r\n" + head + "one\r\n");

    for (const char* yes : {"1", "true", "TRUE", " Yes", "on ; a comment", "1            ; x", "10"})
        CHECK(lm::settingOn(yes, false));
    for (const char* no : {"0", "false", "No", "off", "0;x"})
        CHECK(!lm::settingOn(no, true));
    CHECK(lm::settingOn("", true) && !lm::settingOn("", false) && lm::settingOn("maybe", true) && !lm::settingOn("-1", false));

    lm::Tally t;
    CHECK(t.changes(5).empty());
    for (const char* p : {"Textures\\Shared\\a.dds", "textures\\shared\\Cubemaps\\b.dds", "Meshes\\x.nif", "Fallout4 - Geometry.csg"})
        t.add(lm::topFolder(p));
    CHECK_EQ(t.changes(5), std::string("Textures\\Shared 2, (Data) 1, Meshes 1"));
    CHECK(t.changes(5).empty()); // nothing new
    t.add("z");
    CHECK_EQ(t.changes(1), std::string("Textures\\Shared 2 and 3 more (3)"));
    CHECK(lm::extensionOf("A - Main.BA2") == ".ba2" && lm::extensionOf("x") == "(no extension)");
    CHECK(lm::missingMatters("Meshes\\Gone\\x.NIF") && !lm::missingMatters("X - Main.ba2") && !lm::missingMatters("X.ini"));
    CHECK(!lm::missingMatters("Strings\\x_en.dds") && !lm::missingMatters(""));

    // Memory readings that stay: every 30 s, or when much changed.
    lm::MemorySample was, is;
    was.commit = is.commit = 10ull << 30;
    was.vramBudget = is.vramBudget = 5ull << 30;
    was.vramUsed = is.vramUsed = 4ull << 30;
    CHECK(!lm::memoryWorthALine(was, is, 5000) && lm::memoryWorthALine(was, is, 30000));
    is.commit = 9ull << 30; // it fell
    CHECK(lm::memoryWorthALine(was, is, 5000));
    is.commit = was.commit + (900ull << 20);
    CHECK(!lm::memoryWorthALine(was, is, 5000));
    is.vramUsed += 260ull << 20;
    CHECK(lm::memoryWorthALine(was, is, 5000));

    std::vector<std::string> names;
    for (int i = 0; i < 300; ++i)
        names.push_back("Some Plugin, number " + std::to_string(i) + ".esp");
    const auto lines = lm::nameLines("Plugins switched on", names);
    CHECK(lines.size() == 3 && lines[0].rfind("Plugins switched on, 1 to ", 0) == 0 && lines[0].size() < 3100);
    CHECK(lines[2].find(" to 300 of 300: ") != std::string::npos && lines[2].find("number 299.esp") != std::string::npos);
    CHECK(lm::nameLines("x", {}).empty());

    // Of the archive reads only the last ones are kept, and given once.
    lm::TrackedFile a;
    a.name = "A - Main.ba2";
    lm::ArchiveReads reads;
    reads.onlyLast(3);
    for (std::uint64_t i = 0; i < 10; ++i)
        reads.add(&a, i * 0x20000, 0x10000);
    CHECK(reads.lines() == std::vector<std::string>{"Archive reads: A - Main.ba2 | E0000+10000 100000+10000 120000+10000"});
    CHECK(reads.lines().empty());
    reads.add(&a, 0x40000, 0x10000);
    CHECK(reads.lines() == std::vector<std::string>{"Archive reads: A - Main.ba2 | 40000+10000"});
    for (std::uint64_t i = 0; i < 5; ++i)
        reads.add(&a, i * 0x20000, 0x10000);
    reads.forgetLast(); // another save
    CHECK(reads.lines().empty());
    lm::ArchiveReads all; // a full log keeps them all
    all.add(&a, 0, 0x10000);
    all.forgetLast();
    CHECK_EQ(all.lines().size(), size_t{1});
}

// The app reads a compact log: it says what one leaves out, and its last lines are older than those before.
TEST(load_monitor_app_reads_a_compact_log)
{
    namespace lm = fo4mx::loadmon;
    namespace dg = fo4mx::diagnostics;
    std::string log;
    auto line = [&](double at, const std::string& text) {
        char stamp[48];
        std::snprintf(stamp, sizeof(stamp), "[14:10:05.123 +%4lld.000s] ", static_cast<long long>(at));
        log += stamp + text + "\r\n";
    };
    line(0, "Fallout 4 Multiplexer Load Monitor 0.10.0 loaded (F4SE 0.7.9, Fallout 4 1.11.240, thread 1). Observation only: nothing is changed.");
    line(0, "Settings: overlay auto, loose files tracked, detail on, compact log on, toggle key F10");
    line(50, "Loose files by folder: Textures\\Shared 44, Meshes\\Precombined 2");
    line(50, "Not found and not listed: .ini 739, .ba2 688");
    line(60, "Stage: Loading a save | F4SE message PreLoadGame: Save1 (thread 2)");
    line(60, "Save order: Save1, first save loaded since the game started");
    line(70, "Loading during play: 4.0 s, 40.0 MB read (from +66.0 s); most from A.ba2 40.0 MB");
    log += "-- The last files opened (a compact log does not list the others):\r\n";
    line(65, "Opened loose file C:\\G\\Data\\Textures\\Shared\\x.dds (0.1 MB, thread 2)");
    line(66, "Opened archive C:\\G\\Data\\A.ba2 (0.1 MB, thread 2)");
    const auto r = dg::readLoadMonitorLog(log);
    CHECK(r.compact);
    CHECK_EQ(r.lastLineAt, 70.0);
    const auto text = dg::formatLoadMonitorReading(r);
    CHECK(text.find("A compact log (Compact=1)") != std::string::npos);
    CHECK(text.find("by folder: Textures\\Shared 44, Meshes\\Precombined 2") != std::string::npos);
    CHECK(text.find("only counted (this is usual): .ini 739, .ba2 688") != std::string::npos);
    CHECK(text.find("Loose files the game opened: 1") == std::string::npos); // it opened 46
    log.replace(log.find("compact log on"), 14, "compact log off");
    CHECK(!dg::readLoadMonitorLog(log).compact);
}

// The archive reads of a load: joined per archive, read back by the app, and a line cut short is harmless.
TEST(load_monitor_archive_reads_round_trip)
{
    namespace lm = fo4mx::loadmon;
    lm::TrackedFile a, b;
    a.name = "B - Main.ba2";
    b.name = "A - Textures.ba2";
    lm::ArchiveReads reads;
    CHECK(reads.lines().empty());
    reads.add(&a, 0x20000, 0x10000);
    reads.add(&b, 0, 0x10000);
    reads.add(&a, 0x10000, 0x10000); // out of order, beside the first
    reads.add(&a, 0x20000, 0x10000); // again
    reads.add(&a, 0x90000, 0x10000);
    reads.add(&a, 0x90000, 0);
    const auto lines = reads.lines();
    CHECK(lines == std::vector<std::string>({"Archive reads: A - Textures.ba2 | 0+10000",
                                             "Archive reads: B - Main.ba2 | 10000+20000 90000+10000"}));
    CHECK(reads.lines().empty());

    std::string name;
    std::vector<lm::ArchiveRange> ranges;
    CHECK(lm::parseArchiveReads(lines[1], name, ranges));
    CHECK_EQ(name, std::string("B - Main.ba2"));
    CHECK(ranges.size() == 2 && ranges[0].from == 0x10000 && ranges[0].size == 0x20000 && ranges[1].from == 0x90000);
    CHECK(lm::parseArchiveReads("Archive reads: X.ba2 | 10000+20000 9000", name, ranges) && ranges.size() == 1);
    CHECK(lm::parseArchiveReads("Archive reads: X.ba2 | 10000+ +5 zz FFFFFFFFFFFFFFFFFFFF+1 1+FFFFFFFFFFFFFFF", name, ranges));
    CHECK(ranges.size() <= 1);
    CHECK(!lm::parseArchiveReads("Archive reads: too many to list, no more are written this session", name, ranges));

    // Long lists go on in another line, and nothing is lost.
    for (std::uint64_t i = 0; i < 2000; ++i)
        reads.add(&a, i * 0x20000, 0x10000);
    size_t total = 0;
    for (const auto& l : reads.lines()) {
        CHECK(l.size() < 3100);
        CHECK(lm::parseArchiveReads(l, name, ranges));
        total += ranges.size();
    }
    CHECK_EQ(total, size_t(2000));
}

// The app names the files in what was read. The game reads 64 KB at a time, so small files stored together cannot
// be told apart, and the one the block begins with is not singled out.
TEST(load_monitor_detail_names_the_files_a_save_load_read)
{
    namespace lm = fo4mx::loadmon;
    namespace dg = fo4mx::diagnostics;
    const auto dir = fo4mx::fixtures::tempDir("load_monitor_detail");
    const auto ba2 = dir / "SomeMod - Main.ba2";
    fo4mx::writeGeneralBa2(ba2,
                           {{"meshes\\actors\\character\\skeleton.nif", std::vector<uint8_t>(3000, 1)},
                            {"meshes\\somemod\\small.nif", std::vector<uint8_t>(3000, 2)},
                            {"meshes\\somemod\\big.nif", std::vector<uint8_t>(300000, 3)},
                            {"meshes\\somemod\\never.nif", std::vector<uint8_t>(200000, 4)}},
                           false);
    fo4mx::AssetIndex assets;
    fo4mx::ArchiveInfo info;
    info.name = "SomeMod - Main.ba2";
    info.modName = "SomeMod";
    info.archive = fo4mx::Ba2Archive::open(ba2);
    const auto big = info.archive->entries()[2];
    CHECK_EQ(dg::ba2EntriesIn(*info.archive, 0, 65536).size(), size_t(3));
    CHECK(dg::ba2EntriesIn(*info.archive, big.offset + 5, 1) == std::vector<size_t>{2});
    CHECK(dg::ba2EntriesIn(*info.archive, 1ull << 40, 65536).empty());
    assets.archives.push_back(std::move(info));

    std::string log;
    auto line = [&](double at, const std::string& text) {
        char stamp[48];
        std::snprintf(stamp, sizeof(stamp), "[14:10:05.123 +%4lld.000s] ", static_cast<long long>(at));
        log += stamp + text + "\r\n";
    };
    line(0, "Fallout 4 Multiplexer Load Monitor 0.9.7 loaded (F4SE 0.7.9, Fallout 4 1.11.240, thread 1). Observation only: nothing is changed.");
    line(1, "Plugin needs: B.esp needs ammo.esl (not in Data)");
    line(60, "Stage: Loading a save | F4SE message PreLoadGame: Save1 (thread 2)");
    line(60, "Save order: Save1 (Commonwealth, level 5), first save loaded since the game started");
    line(61, "Save needs: Save1 (Commonwealth, level 5): 1 of the 9 plugins it was made with not loaded: ammo.esl (not in Data)");
    line(61, "Archive reads: SomeMod - Main.ba2 | 0+20000");
    line(62, "Archive reads: Other - Main.ba2 | 0+10000");
    lm::Snapshot s;
    s.stage = "Loading a save";
    s.stageSince = 60000;
    s.current = "Reading SomeMod - Main.ba2 (0.1 MB read so far)";
    s.lastActivity = 62000;
    line(77, lm::quietLine(s, 77000));
    line(77, lm::archivePositionLine("SomeMod - Main.ba2", 0));
    const auto r = dg::readLoadMonitorLog(log);
    CHECK_EQ(r.saveLoads.size(), size_t(1));
    CHECK_EQ(r.saveLoads[0], std::string("Save1 (Commonwealth, level 5)"));
    CHECK_EQ(r.archiveReads.size(), size_t(2));

    const auto res = dg::resolveLoadMonitorAssets(r, assets);
    CHECK_EQ(res.filesRead.size(), size_t(3));
    for (const auto& f : res.filesRead)
        CHECK_EQ(f.sure, f.path == "meshes\\somemod\\big.nif"); // the second block holds nothing else
    CHECK(res.silenceFiles[0].rfind("one of meshes\\actors\\character\\skeleton.nif, meshes\\somemod\\small.nif, ", 0) == 0);
    CHECK(res.unknownArchives.count("Other - Main.ba2") == 1);

    const auto text = dg::formatLoadMonitorReading(r, nullptr, &res);
    CHECK(text.find("B.esp needs ammo.esl (not in Data)") != std::string::npos);
    CHECK(text.find("1 of the 9 plugins it was made with not loaded: ammo.esl") != std::string::npos);
    CHECK(text.find("Save1 (Commonwealth, level 5): 1 read for certain, and 2 more that may only be stored beside one that was") != std::string::npos);
    CHECK(text.find("Skeletons, 1:") != std::string::npos);
    CHECK(text.find("skeleton.nif (or a file beside it) (in SomeMod - Main.ba2, from SomeMod)") != std::string::npos);
    CHECK(text.find("never.nif") == std::string::npos);
    CHECK(dg::formatLoadMonitorReading(r).find("Scan the load order in the app to name the files") != std::string::npos);
    const auto table = dg::loadMonitorFilesTable(r, res);
    CHECK_EQ(std::count(table.begin(), table.end(), '\n'), 4);
    CHECK(table.find("61.0\tSave1 (Commonwealth, level 5)\tyes\tmeshes\\somemod\\big.nif\tSomeMod - Main.ba2\tSomeMod\r\n") != std::string::npos);

    // The short report carries what is missing.
    lm::ReportData d;
    d.saveNeeds = r.saveNeeds[0];
    d.pluginNeeds.assign(17, r.pluginNeeds[0]);
    const auto report = lm::reportText(d);
    CHECK(report.find("Plugins that are needed but not loaded:\n  Save1") != std::string::npos);
    CHECK(report.find("and 2 more plugins (in the full log)") != std::string::npos);
    CHECK(lm::reportText({}).find("needed but not loaded") == std::string::npos);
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

// What the game itself was doing in a silence or a hang: its functions on the judged thread's call stack, by name,
// for 1.10.163 only.
TEST(load_monitor_reading_names_the_games_functions)
{
    namespace dg = fo4mx::diagnostics;
    namespace lm = fo4mx::loadmon;
    auto make = [](const std::string& game) {
        std::string log;
        auto line = [&](double at, const std::string& text) {
            char stamp[48];
            std::snprintf(stamp, sizeof(stamp), "[14:10:05.123 +%4d.%03ds] ", int(at), int(at * 1000) % 1000);
            log += stamp + text + "\r\n";
        };
        line(0, "Fallout 4 Multiplexer Load Monitor 0.10.0 loaded (F4SE 0.6.23, Fallout 4 " + game +
                    ", thread 100). Observation only: nothing is changed.");
        line(20, "Stage: Opening plugin files | First plugin file opened: Fallout4.esm");
        lm::Snapshot s;
        s.stage = "Opening plugin files";
        s.stageSince = 20000;
        s.current = "Opened plugin Big.esp";
        s.lastPlugin = "Big.esp";
        s.lastActivity = 30000;
        const std::string threads = "Threads using CPU, measured over 1.0 s (80 threads; 100% = one core): thread 100 "
                                    "(main) 97%; main thread 97%";
        line(45, lm::quietLine(s, 45000));
        line(46, threads);
        line(46, "  thread 100 (main) is at: Fallout4.exe+0x359E28 <- Fallout4.exe+0x117075 <- KERNEL32.DLL+0x1");
        line(75, lm::quietLine(s, 75000));
        line(76, threads);
        line(76, "  thread 100 (main) is at: ntdll.dll+0x1 <- KERNEL32.DLL+0x1"); // no name: the earlier one stays
        line(90, "Activity observed again after 1 min 00 s: Reading Fallout4.esm");
        return log;
    };
    const auto r = dg::readLoadMonitorLog(make("1.10.163"));
    CHECK_EQ(r.silences.size(), size_t(1));
    if (!r.silences.empty())
        CHECK_EQ(r.silences[0].gameCode, std::string("TESLeveledList::HasObject <- TESDataHandler::CompileFiles"));
    const auto text = dg::formatLoadMonitorReading(r, nullptr);
    CHECK(text.find("In the game: TESLeveledList::HasObject <- TESDataHandler::CompileFiles") != std::string::npos);
    CHECK(text.find("f4_decomp") != std::string::npos);
    const auto newer = dg::readLoadMonitorLog(make("1.11.240"));
    CHECK(!newer.silences.empty() && newer.silences[0].gameCode.empty());
    CHECK(dg::formatLoadMonitorReading(newer, nullptr).find("f4_decomp") == std::string::npos);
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

    // Not installed: it is recommended as a mod of its own, which this app does not package.
    CHECK(dg::loadMonitorSuggestion().find("separate F4SE mod on Nexus Mods") != std::string::npos);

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
    add("2026-12-12 11:20:00", "in play", 9000);
    add("2026-12-12 11:30:00", "in play", 15000);
    const auto per = dg::loadTimesPerBuild({first, second}, times);
    CHECK_EQ(per.size(), size_t(2));
    CHECK_EQ(per[0].startups, size_t(3));
    CHECK_EQ(per[0].startupMs, 70000LL);
    CHECK_EQ(per[0].saves, size_t(1));
    CHECK_EQ(per[0].saveMs, 20000LL);
    CHECK_EQ(per[1].startups, size_t(1));
    CHECK_EQ(per[1].saves, size_t(0));
    CHECK_EQ(per[0].plays, size_t(0));
    CHECK_EQ(per[1].plays, size_t(2));
    CHECK_EQ(per[1].playMs, 15000LL);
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
    // Cut to fit between letters, not inside one ("\xC3\xA9" is one letter).
    CHECK_EQ(lm::sourceNamesLine({{"x.esp", "a\xC3\xA9\xC3\xA9\xC3\xA9\xC3\xA9"}}, "Opened plugin X.esp", 19),
             std::string("Mods in it: a\xC3\xA9..."));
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
    entries[2].newlyCompiled = 1; // the added one, compiled: still two plugins
    entries[2].newlyCompiledNames = {"TheSewers.esm"};
    CHECK_EQ(dg::slowerBuildNote(entries, times), note);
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

// 0.9: the monitor's file access lines, loading during play and the overlay's progress.
TEST(load_monitor_file_access_lines_and_play_loads)
{
    namespace lm = fo4mx::loadmon;
    CHECK_EQ(lm::dataRelative("E:\\Games\\Fallout 4\\Data\\Textures\\A.dds", "e:\\games\\fallout 4\\data\\"),
             std::string("Textures\\A.dds"));
    CHECK_EQ(lm::dataRelative("Data/Meshes/B.nif", ""), std::string("Meshes\\B.nif"));
    CHECK(lm::dataRelative("C:\\Windows\\x.dll", "e:\\games\\fallout 4\\data\\").empty());
    CHECK_EQ(lm::driveIndex("d:\\x"), 3);
    CHECK_EQ(lm::driveIndex("Data\\x.esp", "e:\\games\\data\\"), 4);
    CHECK_EQ(lm::driveIndex("\\\\server\\share\\x"), -1);

    lm::NameOnce once(2);
    CHECK(once.first("A.dds"));
    CHECK(!once.first("a.DDS")); // the same file
    CHECK(once.first("B.dds"));
    CHECK(!once.first("C.dds")); // over the limit: counted only
    CHECK(once.full());
    CHECK_EQ(once.distinct(), size_t(3));

    lm::AccessStats a;
    a.opened(400, "Data\\a.esp");
    a.opened(120000, "Data\\Textures\\slow.dds");
    a.opened(200, "Data\\b.esp");
    a.read(2, 3ull << 30, 4000000); // C: 3 GB in 4 s
    std::vector<std::string> lines;
    lm::accessLines(a, lines);
    CHECK_EQ(lines.size(), size_t(2));
    CHECK_EQ(lines[0], std::string("File opens: 3, average 40 ms, slowest 120 ms (Data\\Textures\\slow.dds)"));
    CHECK(lines[1].rfind("Reading speed: C: 768 MB/s (3.0 GB read, 4.0 s inside reads; 1 reads)", 0) == 0);

    lm::PlayLoadDetector d;
    lm::PlayLoadDetector::Burst b;
    CHECK(!d.window(100000, 5000, {{"A.ba2", 1u << 20}}, b)); // too little to start
    CHECK(!d.window(105000, 5000, {{"A.ba2", 40u << 20}, {"B.esp", 2u << 20}}, b));
    CHECK(!d.window(110000, 5000, {{"A.ba2", 30u << 20}}, b));
    CHECK(d.window(115000, 5000, {{"A.ba2", 1u << 20}}, b));
    CHECK_EQ(b.startMs, 100000LL);
    CHECK_EQ(b.ms, 10000LL);
    CHECK_EQ(b.bytes, std::uint64_t(72) << 20);
    CHECK_EQ(lm::playLoadLine(b),
             std::string("Loading during play: 10.0 s, 72.0 MB read (from +100.0 s); most from A.ba2 70.0 MB, B.esp 2.0 MB"));

    CHECK_EQ(lm::progressLine(false, 72000, 190000),
             std::string("Starting for 1 min 12 s (last time 3 min 10 s to the main menu: about 37%)"));
    CHECK_EQ(lm::progressLine(true, 50000, 30000),
             std::string("Loading the save for 50.0 s (last time 30.0 s for a save; 20.0 s longer so far)"));
    CHECK_EQ(lm::progressLine(true, 5000, 0), std::string("Loading the save for 5.0 s"));
    CHECK_EQ(lm::archivePositionLine("A - Main.ba2", 1234), std::string("Last archive position: A - Main.ba2 at byte 1234"));
}

// The app reads the 0.9 lines and puts them against the scanned load order.
TEST(load_monitor_names_archive_files_missing_files_and_loose_overrides)
{
    namespace lm = fo4mx::loadmon;
    namespace dg = fo4mx::diagnostics;
    const auto dir = fo4mx::fixtures::tempDir("load_monitor_assets");
    // An archive with three files; the test finds the one at a byte inside the second.
    const auto ba2 = dir / "SomeMod - Main.ba2";
    fo4mx::writeGeneralBa2(ba2,
                           {{"meshes\\somemod\\a.nif", std::vector<uint8_t>(100, 1)},
                            {"meshes\\somemod\\big.nif", std::vector<uint8_t>(5000, 2)},
                            {"textures\\somemod\\c.dds", std::vector<uint8_t>(50, 3)}},
                           false);
    fo4mx::AssetIndex assets;
    fo4mx::ArchiveInfo info;
    info.name = "SomeMod - Main.ba2";
    info.modName = "SomeMod";
    info.archive = fo4mx::Ba2Archive::open(ba2);
    CHECK(info.archive != nullptr);
    const auto& entries = info.archive->entries();
    const uint64_t inBig = entries[1].offset + 2500;
    CHECK_EQ(dg::ba2EntryAt(*info.archive, inBig), 1LL);
    CHECK_EQ(dg::ba2EntryAt(*info.archive, entries[0].offset), 0LL);
    CHECK_EQ(dg::ba2EntryAt(*info.archive, 3), -1LL); // the header
    assets.archives.push_back(std::move(info));
    const uint32_t someMod = assets.strings.intern("SomeMod"), patch = assets.strings.intern("Old Patch");
    for (size_t i = 0; i < entries.size(); ++i) {
        auto& e = assets.getOrAdd(entries[i].path);
        e.sources.push_back({0, static_cast<uint32_t>(i), 0, someMod, 1, 1});
    }
    // A loose copy of a.nif from another mod, and a loose-only file.
    assets.getOrAdd("meshes\\somemod\\a.nif").sources.push_back({fo4mx::kLooseFile, 0, 0, patch, 2, 1});
    assets.getOrAdd("textures\\only\\loose.dds").sources.push_back({fo4mx::kLooseFile, 1, 0, patch, 2, 1});

    std::string log;
    auto line = [&](double at, const std::string& text) {
        char stamp[48];
        std::snprintf(stamp, sizeof(stamp), "[14:10:05.123 +%4lld.%03llds] ", static_cast<long long>(at),
                      static_cast<long long>(at * 1000) % 1000);
        log += stamp + text + "\r\n";
    };
    line(0, "Fallout 4 Multiplexer Load Monitor 0.9.0 loaded (F4SE 0.6.23, Fallout 4 1.10.163, thread 100).");
    line(1, "Stage: Loading a save | F4SE message PreLoadGame: Save 1.fos (thread 100)");
    line(2, "Not found: Meshes\\SomeMod\\a.nif");        // the game looked for it loose: the archive has it
    line(2, "Not found: Meshes\\Gone\\x.nif");
    line(2, "Not found: Meshes\\Gone\\y.nif");
    line(2, "Not found: Textures\\Gone\\z.dds");
    line(2, "Not found: Strings\\Some_en.STRINGS");     // a probe
    line(3, "Loose file: Meshes\\SomeMod\\a.nif");
    line(3, "Loose file: Textures\\Only\\loose.dds");
    lm::Snapshot snap;
    snap.stage = "Loading a save";
    snap.stageSince = 1000;
    snap.current = "Reading SomeMod - Main.ba2 (1.0 MB read so far)";
    snap.lastActivity = 4000;
    line(25, lm::quietLine(snap, 25000));
    line(25, lm::archivePositionLine("SomeMod - Main.ba2", inBig));
    line(30, "Activity observed again after 26.0 s: Reading Fallout4.esm");
    line(30, "Reads in the last 5 s: SomeMod - Main.ba2 12.0 MB, Fallout4.esm 3.5 MB (+2 more files)");
    line(31, "Memory: game 3.2 GB committed (peak 3.4 GB), 2.9 GB in RAM (peak 3.0 GB), 900 handles; system RAM 8.0 GB "
             "free of 16.0 GB, commit 20.0 GB of 40.0 GB; video memory 7.2 GB of 7.6 GB budget");
    line(40, "File opens: 2345, average 3.50 ms, slowest 900 ms (E:\\Data\\Textures\\Big.dds)");
    line(40, "Reading speed: D: 95 MB/s (2.0 GB read, 21.6 s inside reads; 9000 reads), C: 900 MB/s (10.0 MB read, 0.0 s "
             "inside reads; 10 reads)");
    line(41, "Stage: Save loaded | F4SE message PostLoadGame: loaded (thread 100)");
    line(500, "Loading during play: 14.0 s, 340.0 MB read (from +486.0 s); most from SomeMod - Main.ba2 300.0 MB, B.esp 2.0 MB");

    const auto r = dg::readLoadMonitorLog(log);
    CHECK_EQ(r.notFound.size(), size_t(5));
    CHECK_EQ(r.looseFiles.size(), size_t(2));
    {
        // LooseFiles=1 names them with their whole path.
        std::string withFull = log;
        withFull += "[14:10:05.123 +  50.000s] Opened loose file E:\\Games\\Fallout 4\\Data\\Meshes\\SomeMod\\a.nif (0.1 MB, thread 7)\r\n";
        const auto full = dg::readLoadMonitorLog(withFull);
        CHECK_EQ(full.looseFiles.size(), size_t(3));
        CHECK_EQ(full.looseFiles.back(), std::string("Meshes\\SomeMod\\a.nif"));
    }
    CHECK_EQ(r.silences.size(), size_t(1));
    CHECK(r.silences[0].hasArchiveOffset);
    CHECK_EQ(r.silences[0].archive, std::string("SomeMod - Main.ba2"));
    CHECK(r.averageOpenMs > 3.4 && r.averageOpenMs < 3.6);
    CHECK_EQ(r.drives.size(), size_t(2));
    CHECK_EQ(r.drives[0].drive, 'D');
    CHECK(r.drives[0].mbRead > 2047 && r.drives[0].mbRead < 2049);
    CHECK(r.vramPeakGb > 7.1 && r.vramBudgetGb > 7.5);
    CHECK_EQ(r.playLoads.size(), size_t(1));
    CHECK_EQ(r.playLoads[0].ms, 14000LL);
    CHECK(r.playLoads[0].mb > 339 && r.playLoads[0].mb < 341);
    CHECK(r.points.size() >= 2);

    const auto res = dg::resolveLoadMonitorAssets(r, assets);
    CHECK_EQ(res.silenceFiles.size(), size_t(1));
    CHECK_EQ(res.silenceFiles[0], std::string("meshes\\somemod\\big.nif (in SomeMod - Main.ba2, from SomeMod)"));
    CHECK_EQ(res.missingTotal, size_t(3));
    CHECK_EQ(res.notFoundProvided, size_t(1));
    CHECK_EQ(res.missing.size(), size_t(2));
    CHECK_EQ(res.missing[0].folder, std::string("Meshes\\Gone"));
    CHECK_EQ(res.missing[0].count, size_t(2));
    CHECK_EQ(res.overrideTotal, size_t(1));
    CHECK_EQ(res.looseOnly, size_t(1));
    CHECK_EQ(res.overrides[0].mod, std::string("Old Patch"));
    CHECK_EQ(res.overrides[0].archives[0].first, std::string("SomeMod - Main.ba2"));

    const auto plain = dg::formatLoadMonitorReading(r);
    CHECK(plain.find("In the archive: SomeMod - Main.ba2 at byte") != std::string::npos);
    CHECK(plain.find("Scan the load order in the app to see which of them no mod provides") != std::string::npos);
    const auto text = dg::formatLoadMonitorReading(r, nullptr, &res);
    CHECK(text.find("In the archive: meshes\\somemod\\big.nif (in SomeMod - Main.ba2, from SomeMod)") != std::string::npos);
    CHECK(text.find("Meshes\\Gone: 2 (for example Meshes\\Gone\\x.nif, Meshes\\Gone\\y.nif)") != std::string::npos);
    CHECK(text.find("Old Patch: 1 file over SomeMod - Main.ba2 (1)") != std::string::npos);
    CHECK(text.find("usually antivirus") != std::string::npos);
    CHECK(text.find("D: reads at about 95 MB/s, like a hard disk") != std::string::npos);
    CHECK(text.find("C: reads at about") == std::string::npos); // too little read to judge
    CHECK(text.find("Video memory: at most 7.2 GB used of a 7.6 GB budget (95%)") != std::string::npos);
    CHECK(text.find("Near the budget") != std::string::npos);
    CHECK(text.find("Loading during play") != std::string::npos);
    CHECK(text.find("14.0 s, 340 MB read") != std::string::npos);
}

// The time line of a session and the one-file HTML report.
TEST(load_monitor_timeline_and_html_report)
{
    namespace dg = fo4mx::diagnostics;
    dg::LoadMonitorReading r;
    r.lastLineAt = 200;
    r.stages = {{"Opening plugin files", 10, ""}, {"Game data ready", 120, ""}, {"Main menu reached", 180, ""}};
    dg::LoadMonitorReading::Silence s;
    s.at = 90;
    s.ms = 30000;
    s.lastObserved = "Reading A<B>.esp";
    r.silences.push_back(s);
    r.playLoads.push_back({260, 14000, 340, "A.ba2 300.0 MB"});
    r.points = {{5, 10, -1}, {10, 40, -1}, {15, -1, 2.5}, {20, -1, 3.0}};
    const auto t = dg::loadMonitorTimeline(r);
    CHECK_EQ(t.stages.size(), size_t(3));
    CHECK_EQ(t.stages[2].to, 200.0);
    CHECK_EQ(t.silences[0].from, 60.0);
    CHECK_EQ(t.silences[0].to, 90.0);
    CHECK_EQ(t.playLoads[0].from, 246.0);
    CHECK_EQ(t.end, 260.0); // the play load ends after the last line
    CHECK_EQ(t.maxReadMb, 40.0);
    CHECK_EQ(t.maxCommitGb, 3.0);
    CHECK_EQ(t.reads.size(), size_t(2));

    // Noted at 130 s after 30 s, ended after 4 minutes: it began at 100 s, not before the log did.
    r.silences[0].at = 130;
    r.silences[0].notedMs = 30000;
    r.silences[0].ms = 240000;
    CHECK_EQ(dg::loadMonitorTimeline(r).silences[0].from, 100.0);
    CHECK_EQ(dg::loadMonitorTimeline(r).silences[0].to, 340.0);

    const auto ticks = dg::timelineTicks(260);
    CHECK_EQ(ticks.front(), 0.0);
    CHECK_EQ(ticks[1], 60.0);
    CHECK_EQ(dg::timelineTickLabel(45), std::string("45s"));
    CHECK_EQ(dg::timelineTickLabel(120), std::string("2 min"));
    CHECK_EQ(dg::timelineTickLabel(150), std::string("2:30"));
    CHECK_EQ(dg::timelineTickLabel(3900), std::string("1:05 h"));
    CHECK(dg::timelineTicks(0).empty());

    const auto svg = dg::loadMonitorTimelineSvg(t);
    CHECK(svg.rfind("<svg ", 0) == 0);
    CHECK(svg.find("Reading A&lt;B&gt;.esp") != std::string::npos); // escaped
    CHECK(svg.find("<polyline") != std::string::npos);
    const auto html = dg::loadMonitorHtmlReport("Load Monitor <session>", t, "Line & more");
    CHECK(html.rfind("<!doctype html>", 0) == 0);
    CHECK(html.find("<title>Load Monitor &lt;session&gt;</title>") != std::string::npos);
    CHECK(html.find("<pre>Line &amp; more</pre>") != std::string::npos);
    CHECK(html.find("prefers-color-scheme: dark") != std::string::npos);
    CHECK(dg::loadMonitorHtmlReport("x", dg::LoadMonitorTimeline{}, "y").find("<svg") == std::string::npos);
}

// 0.9.3: the log's date, a log from another day or an older monitor, and a save the game refused then loaded.
TEST(load_monitor_reading_dates_the_log_and_lists_refused_saves)
{
    namespace dg = fo4mx::diagnostics;
    const std::string log =
        "[22:11:09.374 +   0.005s] Fallout 4 Multiplexer Load Monitor 0.9.0 loaded (F4SE 0.6.23, Fallout 4 1.10.163, thread 1). Observation only: nothing is changed.\n"
        "[22:11:09.375 +   0.006s] Started: 2001-02-03 22:11:09 (local time)\n"
        "[22:18:43.732 + 454.364s] Stage: Loading a save | F4SE message PreLoadGame: Save2_Commonwealth (thread 16600)\n"
        "[22:18:44.013 + 454.644s] Stage: Save load failed | F4SE message PostLoadGame: the game reports failure (thread 16600)\n"
        "[22:18:44.040 + 454.671s] Opened loose file E:\\Fallout 4\\DATA\\INTERFACE\\MessageBoxMenu.swf (0.1 MB, thread 2)\n"
        "[22:18:52.296 + 462.928s] Stage: Loading a save | F4SE message PreLoadGame: Save2_Commonwealth (thread 16508)\n"
        "[22:21:49.870 + 640.502s] Stage: Save loaded | F4SE message PostLoadGame: loaded (thread 16508)\n";
    const auto r = dg::readLoadMonitorLog(log);
    CHECK_EQ(r.started, std::string("2001-02-03 22:11:09"));
    CHECK_EQ(r.failedLoads.size(), size_t(1));
    const auto& f = r.failedLoads[0];
    CHECK_EQ(f.save, std::string("Save2_Commonwealth"));
    CHECK(f.seconds > 0.2 && f.seconds < 0.4);
    CHECK(f.messageBox);
    CHECK(f.loadedAfter);
    const auto text = dg::formatLoadMonitorReading(r);
    CHECK(text.find("Session started 2001-02-03 22:11:09") != std::string::npos);
    CHECK(text.find("This log is from 2001-02-03, not today") != std::string::npos);
    CHECK(text.find("Written by Load Monitor 0.9.0, and this app was made for " + std::string(kMonitorVersionText)) !=
          std::string::npos);
    CHECK(text.find("Save2_Commonwealth, refused after 0.2 s; a message box opened; the same save loaded") !=
          std::string::npos);
    CHECK(text.find("no longer present") != std::string::npos);
    // The current version is not flagged; versions compare by number.
    auto current = r;
    current.version = kMonitorVersionText;
    CHECK(dg::formatLoadMonitorReading(current).find("this app ships") == std::string::npos);
    CHECK(compareVersions("0.10.0", "0.9.3") > 0);
    CHECK(compareVersions("0.9", "0.9.0") == 0);
    CHECK(compareVersions("0.5.0", "0.9.3") < 0);
}
