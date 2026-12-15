// The Load Monitor's platform-independent core: file kinds, the observed-state record, read counters and
// the text it logs and shows.

#include "Test.hpp"

#include "../src/loadmonitor/MonitorCore.hpp"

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
