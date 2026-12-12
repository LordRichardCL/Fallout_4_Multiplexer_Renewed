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
