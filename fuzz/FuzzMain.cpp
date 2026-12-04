// fo4mx_fuzz: feeds damaged and random input to every parser of files the app reads from mods (plugins, BA2
// archives, zips, saves, previs files, string tables, Papyrus scripts, DDS/NIF/BGSM headers, logs), built with
// AddressSanitizer and UndefinedBehaviorSanitizer (the linux-asan preset). A parser may reject bad input
// with an exception; reading out of bounds, an overflow, a crash or an uncaught non-standard exception is a bug.
//
//   fo4mx_fuzz [target|all] [--seconds N] [--seed S] [--out DIR] [--input FILE]
//
// Each target starts from valid seeds made here with the test fixtures' writers, then mutates them at random
// (bit flips, interesting numbers in 1/2/4-byte fields, cut, repeated and removed parts) for N seconds. The run
// is reproducible from its seed. When a sanitizer stops it, the input is saved to DIR/crash-<target>.bin first;
// `--input FILE` runs one saved input again.

#include "Fixtures.hpp"

#include "assets/AssetPreview.hpp"
#include "ba2/Ba2Archive.hpp"
#include "diagnostics/CrashLog.hpp"
#include "diagnostics/HandleLimit.hpp"
#include "diagnostics/PapyrusLog.hpp"
#include "diagnostics/RecorderLog.hpp"
#include "diagnostics/SaveGame.hpp"
#include "diagnostics/StartupCheck.hpp"
#include "engine/CompilationEngine.hpp"
#include "engine/Decisions.hpp"
#include "esp/FieldDecoder.hpp"
#include "esp/PluginFile.hpp"
#include "esp/PrevisFile.hpp"
#include "esp/RecordDefinitions.hpp"
#include "esp/StringTables.hpp"
#include "papyrus/Pex.hpp"
#include "util/Json.hpp"
#include "util/Zip.hpp"

#if defined(__has_feature)
#if __has_feature(address_sanitizer)
#define FO4MX_ASAN 1
#endif
#endif
#if defined(__SANITIZE_ADDRESS__)
#define FO4MX_ASAN 1
#endif
#ifdef FO4MX_ASAN
#include <sanitizer/common_interface_defs.h>
#endif
#include <unistd.h>

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <fstream>
#include <functional>
#include <iostream>
#include <random>
#include <set>
#include <string>
#include <vector>

namespace fs = std::filesystem;
using namespace fo4mx;
using namespace fo4mx::fixtures;
using Bytes = std::vector<uint8_t>;

namespace {

fs::path g_work;              // scratch folder for parsers that read files
fs::path g_out;               // where a crashing input is saved
std::string g_target;         // the target running
const Bytes* g_input = nullptr; // the input being parsed

void saveInput()
{
    if (!g_input)
        return;
    std::error_code ec;
    fs::create_directories(g_out, ec);
    const auto file = g_out / ("crash-" + g_target + ".bin");
    std::ofstream out(file, std::ios::binary);
    out.write(reinterpret_cast<const char*>(g_input->data()), std::streamsize(g_input->size()));
    std::fprintf(stderr, "\nfo4mx_fuzz: the input is saved as %s (run it again with: fo4mx_fuzz %s --input %s)\n",
                 file.string().c_str(), g_target.c_str(), file.string().c_str());
}

Bytes slurp(const fs::path& p)
{
    std::ifstream in(p, std::ios::binary);
    return Bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

Bytes text(const std::string& s)
{
    return Bytes(s.begin(), s.end());
}

std::string_view asText(const Bytes& b)
{
    return {reinterpret_cast<const char*>(b.data()), b.size()};
}

fs::path writeTemp(const Bytes& b, const char* name)
{
    const auto p = g_work / name;
    writeBytes(p, b);
    return p;
}

// ---- Targets ----------------------------------------------------------------------------------------------

void fuzzPlugin(const Bytes& b)
{
    const auto file = PluginFile::fromBytes(b);
    (void)file.header();
    const auto& defs = RecordDefinitions::get();
    size_t n = 0;
    file.forEachRecord([&](const RecordLocation& loc) {
        try {
            const Record r = file.recordAt(loc.offset);
            (void)decodeLayout(defs, r.signature(), r.subrecords);
            if (const auto* v = r.find(Signature("VMAD")))
                (void)replaceScriptString(v->data, "Script", "Property", "Old", "New");
        } catch (const std::exception&) {
        }
        return ++n < 4000;
    });
    (void)file.tree();
    file.forEachGroup([](const GroupHeader&, uint32_t) {});
}

void fuzzBa2(const Bytes& b)
{
    const auto archive = Ba2Archive::open(writeTemp(b, "fuzz.ba2"));
    for (size_t i = 0; i < archive->entries().size() && i < 64; ++i) {
        try {
            (void)archive->extract(i);
            (void)archive->extractHead(i, 64);
        } catch (const std::exception&) {
        }
    }
}

void fuzzZip(const Bytes& b)
{
    (void)verifyZip(writeTemp(b, "fuzz.zip"), 20);
}

void fuzzSave(const Bytes& b)
{
    (void)diagnostics::parseSaveGame(b);
}

void fuzzPrevis(const Bytes& b)
{
    (void)readPrevisFile(b);
}

void fuzzStrings(const Bytes& b)
{
    StringTables t;
    for (auto kind : {StringFileKind::Strings, StringFileKind::DLStrings, StringFileKind::ILStrings}) {
        try {
            t.load(kind, b);
        } catch (const std::exception&) {
        }
    }
    (void)t.lookup(1, StringFileKind::Strings);
}

void fuzzPex(const Bytes& b)
{
    const auto s = pex::scan(b);
    (void)s;
}

void fuzzAssets(const Bytes& b)
{
    (void)preview::readDdsInfo(b);
    (void)preview::decodeDds(b, 64);
    (void)preview::readNifInfo(b);
    (void)preview::readMaterialInfo(b);
}

void fuzzLogs(const Bytes& b)
{
    const auto t = asText(b);
    (void)diagnostics::translateCrashLog(t, {}, {"dummy_plugin_01.esp"}, {});
    const auto order = diagnostics::loadOrderFromF4seLog(t);
    (void)diagnostics::translatePapyrusLog(t, order, {}, {});
    (void)diagnostics::parseHandleLog(t);
    (void)diagnostics::parseRecorderLog(t);
    try {
        (void)json::Value::parse(t);
    } catch (const std::exception&) {
    }
    try {
        (void)DecisionsFile::fromJson(t);
    } catch (const std::exception&) {
    }
}

// ---- Seeds ------------------------------------------------------------------------------------------------

std::vector<Bytes> pluginSeeds()
{
    std::vector<Bytes> seeds;
    const auto p = g_work / "seed.esp";
    std::vector<Record> recs = {
        record("GMST", 0x01000800, {zs("EDID", "fGameSetting"), raw("DATA", {0, 0, 128, 63})}),
        record("KYWD", 0x01000801, {zs("EDID", "Keyword")}),
        record("QUST", 0x01000802, {zs("EDID", "Quest"), raw("VMAD", questVmad(0x01000801, 0x01000802, 0x01000801))}),
        record("WEAP", 0x01000803, {zs("EDID", "Gun"), weaponData(0x01000801, 7)}),
        record("LVLI", 0x01000804, {zs("EDID", "List"), lvlo(1, 0x01000803, 2), lvlo(5, 0x01000803, 1)}),
        record("COBJ", 0x01000805, {zs("EDID", "Recipe"), components({{0x01000803, 2}}), hasPerk(0x01000801)}),
        record("CELL", 0x01000806, {zs("EDID", "Room")}),
        record("REFR", 0x01000807, {u32("NAME", 0x01000803)}),
        // Large enough to be written compressed.
        record("NPC_", 0x01000808, {zs("EDID", "Person"), raw("DATA", Bytes(3000, 0x41))}),
    };
    writePlugin(p, {"Fallout4.esm"}, recs, 0, true);
    seeds.push_back(slurp(p));
    writePlugin(p, {}, {record("GMST", 0x00000800, {zs("EDID", "fOther")})}, 0x200);
    seeds.push_back(slurp(p));
    return seeds;
}

std::vector<Bytes> ba2Seeds()
{
    std::vector<Bytes> seeds;
    const auto p = g_work / "seed.ba2";
    const std::vector<std::pair<std::string, Bytes>> files = {
        {"meshes\\a.nif", Bytes(500, 7)}, {"scripts\\b.pex", {1, 2, 3, 4}}, {"vis\\c.uvd", Bytes(300, 0)}};
    for (bool compress : {false, true})
        for (bool names : {true, false}) {
            writeGeneralBa2(p, files, compress, names);
            seeds.push_back(slurp(p));
        }
    return seeds;
}

std::vector<Bytes> zipSeeds()
{
    const auto dir = g_work / "zipseed";
    fs::create_directories(dir / "Data" / "vis");
    writeFile(dir / "Data" / "a.txt", std::string(2000, 'a'));
    writeBytes(dir / "Data" / "vis" / "b.uvd", Bytes(400, 3));
    const auto zip = g_work / "seed.zip";
    writeZip(zip, dir, "Out/");
    return {slurp(zip)};
}

std::vector<Bytes> saveSeeds()
{
    Bytes b;
    auto put = [&](const void* p, size_t n) { b.insert(b.end(), (const uint8_t*)p, (const uint8_t*)p + n); };
    auto u8 = [&](uint8_t v) { put(&v, 1); };
    auto u16 = [&](uint16_t v) { put(&v, 2); };
    auto u32v = [&](uint32_t v) { put(&v, 4); };
    auto str = [&](const std::string& s) { u16(uint16_t(s.size())); put(s.data(), s.size()); };
    put("FO4_SAVEGAME", 12);
    const size_t sizeAt = b.size();
    u32v(0);
    const size_t start = b.size();
    u32v(15);
    u32v(42);
    str("Nora");
    u32v(23);
    str("Sanctuary Hills");
    str("1d.2h.3m");
    str("HumanRace");
    u16(1);
    float f = 10.f;
    put(&f, 4);
    put(&f, 4);
    uint64_t t = 133000000000000000ull;
    put(&t, 8);
    u32v(2);
    u32v(1);
    const uint32_t header = uint32_t(b.size() - start);
    std::memcpy(b.data() + sizeAt, &header, 4);
    for (int i = 0; i < 8; ++i)
        u8(0xAB);
    u8(68);
    str("1.10.163.0");
    const size_t infoAt = b.size();
    u32v(0);
    const size_t infoStart = b.size();
    u8(2);
    str("Fallout4.esm");
    str("Mod.esp");
    u16(1);
    str("Light.esl");
    const uint32_t info = uint32_t(b.size() - infoStart);
    std::memcpy(b.data() + infoAt, &info, 4);
    for (int i = 0; i < 40; ++i)
        u8(0);
    return {b};
}

std::vector<Bytes> previsSeeds()
{
    Bytes b(0x60 + 4 * 6, 0);
    auto put = [&](size_t at, uint32_t v) { std::memcpy(b.data() + at, &v, 4); };
    put(0, PrevisFile::kMagic);
    put(0x08, uint32_t(b.size()));
    put(0x40, 6);
    put(0x50, 0x60);
    for (uint32_t i = 0; i < 6; ++i)
        put(0x60 + 4 * i, i % 2 ? 0xFD000001 + i : 0x00012340 + i);
    return {b};
}

std::vector<Bytes> stringSeeds()
{
    const std::map<uint32_t, std::string> strings = {{1, "One"}, {2, "Two"}, {300, std::string(100, 'x')}};
    return {stringTable(strings, false), stringTable(strings, true)};
}

std::vector<Bytes> pexSeeds()
{
    ScriptOptions o;
    o.assignName = true;
    o.unused = "Other.esp";
    return {testScript(0x812, "Mod.esp"), testScript(0x900, "Mod.esp", o), constantsScript("Mod.esp"),
            flowScript("Mod.esp", 0x812, true), pairScript(true)};
}

std::vector<Bytes> assetSeeds()
{
    Bytes dds = makeDdsHeader(8, 8, 1, 71, false); // BC1
    dds.resize(dds.size() + 32, 0x55);
    Bytes dds2 = makeDdsHeader(4, 4, 1, 28, false); // RGBA8
    dds2.resize(dds2.size() + 64, 0x80);
    Bytes nif = text("Gamebryo File Format, Version 20.2.0.7\n");
    const uint8_t tail[] = {7, 0, 2, 20, 1, 12, 0, 0, 0, 130, 0, 0, 0};
    nif.insert(nif.end(), std::begin(tail), std::end(tail));
    nif.resize(nif.size() + 64, 0);
    Bytes bgsm = text("BGSM");
    bgsm.resize(200, 0);
    return {dds, dds2, nif, bgsm};
}

std::vector<Bytes> logSeeds()
{
    return {
        text("Fallout 4 v1.10.163\nBuffout 4 v1.28.6\n\nUnhandled exception \"EXCEPTION_ACCESS_VIOLATION\" at "
             "0x7FF6A1B2C3D4 Fallout4.exe+1234567\n\nPROBABLE CALL STACK:\n\t[ 0] 0x7FF6A1B2C3D4 Fallout4.exe+1234567\n\n"
             "REGISTERS:\n\tRAX 0x1F2E3D4C5B60 (TESObjectWEAP*)\n\t\tName: \"Laser Musket\"\n\t\tFormID: 0x0A000805\n"
             "\t\tFormType: kWEAP (43)\n\t\tFile: \"Dummy_Plugin_01.esp\"\n\tRBX 0x1 (TESObjectCELL*)\n\t\tFormID: "
             "0x0001F669\n\t\tModified by: \"Fallout4.esm\" -> \"Dummy_Plugin_01.esp\"\n\nSTACK:\n\t[RSP+38  ] 0x1 "
             "(TESObjectWEAP*)\n\t\tFormID: 0x0A000805\n\nMODULES:\n\tFallout4.exe 0x7FF6A0000000\n\nPLUGINS:\n\t[00]"
             "     Fallout4.esm\n\t[FE:001]  Light.esl\n"),
        text("[11/23/2026 - 10:00:00PM] Papyrus log opened (PC)\n[11/23/2026 - 10:00:00PM] Cannot open store for class "
             "\"ModA:MissingScript\", missing file?\n[11/23/2026 - 10:00:00PM] error: Unable to bind script "
             "ModA:MissingScript to ModA_Broken (02000802) because their base types do not match\n[11/23/2026 - "
             "10:00:01PM] error: Cannot call Show() on a None object, aborting function call\nstack:\n\t[Quest "
             "(0A000801)].ModA:QuestScript.OnInit() - \"QuestScript.psc\" Line 12\n"),
        text("F4SE runtime: initialize (version = 0.6.23 010A0A30 01DA0000000000, os = 6.2 (9200))\nplugin directory = "
             "C:\\Games\\Fallout 4\\Data\\F4SE\\Plugins\\\nchecking plugin x.dll\n"
             "loaded correctly (handle 3)\n00 Fallout4.esm\nFE 001 Light.esl\n"),
        text("FalloutHandleCapRaise 1.0.2 loaded\nSUCCESS: reference-handle slots raised 2,097,152 -> 4,194,304\n"
             "[12:00:00] handle usage: inUse=2039086/4194304 free=2155218 aboveVanilla=0\nABORT: test\n"),
        text("{\"format\": 1, \"app\": \"x\", \"resolutions\": [{\"plugin\": \"A.esp\", \"objectId\": \"000800\", "
             "\"winner\": \"B.esp\"}], \"plan\": [{\"record\": \"A.esp:000800\", \"change\": \"DATA\", \"action\": "
             "\"carry\"}], \"excludedPlugins\": [\"C.esp\"]}"),
        text("{\"format\": 1, \"run\": \"Out\", \"outputs\": [{\"name\": \"A.esp\", \"size\": \"0010\"}], \"x\": [1.5e3,"
             " true, null, \"\\u00e9\\n\"]}"),
    };
}

struct Target {
    const char* name;
    std::function<void(const Bytes&)> run;
    std::function<std::vector<Bytes>()> seeds;
};

const std::vector<Target>& targets()
{
    static const std::vector<Target> t = {
        {"plugin", fuzzPlugin, pluginSeeds}, {"ba2", fuzzBa2, ba2Seeds},
        {"zip", fuzzZip, zipSeeds},          {"save", fuzzSave, saveSeeds},
        {"previs", fuzzPrevis, previsSeeds}, {"strings", fuzzStrings, stringSeeds},
        {"pex", fuzzPex, pexSeeds},          {"assets", fuzzAssets, assetSeeds},
        {"logs", fuzzLogs, logSeeds},
    };
    return t;
}

// ---- Mutation ---------------------------------------------------------------------------------------------

void mutate(Bytes& b, std::mt19937_64& rng, bool textual)
{
    auto pick = [&](size_t n) { return n ? size_t(rng() % n) : 0; };
    static const uint32_t interesting[] = {0,          1,          2,          0x7F,       0x80,       0xFF,
                                           0x100,      0x7FFF,     0x8000,     0xFFFF,     0x10000,    0x7FFFFFFF,
                                           0x80000000, 0xFFFFFFFE, 0xFFFFFFFF, 0x00100000, 0x40000000};
    static const char* tokens[] = {"\n", "\t", "\"", "0x", "FormID: 0x", " -> ", "(", ")", "[", "]", "{", "}", ":",
                                   ",", "\\", "FFFFFFFF", "error: ", "\r\n", "PLUGINS:\n", "REGISTERS:\n", "\xc3", "\xff"};
    const int ops = 1 + int(rng() % 6);
    for (int i = 0; i < ops; ++i) {
        switch (rng() % (textual ? 9 : 8)) {
        case 0: // flip a bit
            if (!b.empty())
                b[pick(b.size())] ^= uint8_t(1u << (rng() % 8));
            break;
        case 1: // a random byte
            if (!b.empty())
                b[pick(b.size())] = uint8_t(rng());
            break;
        case 2: { // an interesting number in a 1, 2 or 4-byte field
            const size_t width = size_t(1) << (rng() % 3);
            if (b.size() >= width) {
                uint32_t v = interesting[pick(std::size(interesting))];
                if (rng() % 4 == 0)
                    v = uint32_t(b.size() + (rng() % 9)) - 4u;
                std::memcpy(b.data() + pick(b.size() - width + 1), &v, width);
            }
            break;
        }
        case 3: // cut
            if (!b.empty())
                b.resize(pick(b.size()));
            break;
        case 4: { // remove a part
            if (b.size() > 2) {
                const size_t at = pick(b.size()), n = 1 + pick(std::min<size_t>(b.size() - at, 64));
                b.erase(b.begin() + std::ptrdiff_t(at), b.begin() + std::ptrdiff_t(std::min(b.size(), at + n)));
            }
            break;
        }
        case 5: { // repeat a part
            if (!b.empty() && b.size() < (1u << 20)) {
                const size_t at = pick(b.size()), n = 1 + pick(std::min<size_t>(b.size() - at, 256));
                const Bytes part(b.begin() + std::ptrdiff_t(at), b.begin() + std::ptrdiff_t(at + n));
                b.insert(b.begin() + std::ptrdiff_t(pick(b.size() + 1)), part.begin(), part.end());
            }
            break;
        }
        case 6: { // insert random bytes
            const size_t n = 1 + pick(16);
            Bytes r(n);
            for (auto& c : r)
                c = uint8_t(rng());
            b.insert(b.begin() + std::ptrdiff_t(pick(b.size() + 1)), r.begin(), r.end());
            break;
        }
        case 7: // copy 4 bytes from elsewhere in the file (a size or offset field becomes another's)
            if (b.size() >= 8) {
                const size_t from = pick(b.size() - 3), to = pick(b.size() - 3);
                std::memmove(b.data() + to, b.data() + from, 4);
            }
            break;
        default: { // a token that matters to a text parser
            const std::string t = tokens[pick(std::size(tokens))];
            b.insert(b.begin() + std::ptrdiff_t(pick(b.size() + 1)), t.begin(), t.end());
            break;
        }
        }
    }
}

// Runs one input: exceptions derived from std::exception are the parser rejecting it, as intended.
void runOne(const Target& t, const Bytes& input)
{
    g_input = &input;
    try {
        t.run(input);
    } catch (const std::exception&) {
    }
    g_input = nullptr;
}

int usage()
{
    std::fputs("fo4mx_fuzz [target|all] [--seconds N] [--seed S] [--out DIR] [--input FILE]\ntargets:", stderr);
    for (const auto& t : targets())
        std::fprintf(stderr, " %s", t.name);
    std::fputs("\n", stderr);
    return 2;
}

} // namespace

int main(int argc, char** argv)
{
    std::string which = "all";
    double seconds = 10;
    uint64_t seed = 1;
    std::string input;
    g_out = fs::current_path() / "fuzz-crashes";
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        auto next = [&]() -> std::string { return i + 1 < argc ? argv[++i] : std::string(); };
        if (a == "--seconds")
            seconds = std::atof(next().c_str());
        else if (a == "--seed")
            seed = std::strtoull(next().c_str(), nullptr, 10);
        else if (a == "--out")
            g_out = next();
        else if (a == "--input")
            input = next();
        else if (a == "--help" || a == "-h")
            return usage();
        else if (!a.empty() && a[0] != '-')
            which = a;
        else
            return usage();
    }
    g_work = fs::temp_directory_path() / ("fo4mx_fuzz_" + std::to_string(::getpid()));
    fs::create_directories(g_work);
#ifdef FO4MX_ASAN
    __sanitizer_set_death_callback(saveInput);
#else
    std::fputs("fo4mx_fuzz: built without AddressSanitizer: only crashes are found (use the linux-asan preset)\n", stderr);
#endif
    std::set_terminate([] {
        std::fputs("fo4mx_fuzz: an exception that is not a std::exception escaped the parser\n", stderr);
        saveInput();
        std::abort();
    });

    int ran = 0;
    for (const auto& t : targets()) {
        if (which != "all" && which != t.name)
            continue;
        ++ran;
        g_target = t.name;
        if (!input.empty()) {
            runOne(t, slurp(input));
            std::printf("%s: the input ran without a sanitizer error\n", t.name);
            continue;
        }
        const auto seeds = t.seeds();
        for (const auto& s : seeds)
            runOne(t, s);
        const bool textual = std::string(t.name) == "logs";
        std::mt19937_64 rng(seed ^ std::hash<std::string>{}(t.name));
        const auto until = std::chrono::steady_clock::now() + std::chrono::duration<double>(seconds);
        uint64_t runs = 0;
        Bytes current;
        while (std::chrono::steady_clock::now() < until) {
            current = seeds[rng() % seeds.size()];
            mutate(current, rng, textual);
            // Now and then mutate a mutant further.
            for (int depth = 0; depth < 3 && rng() % 3 == 0; ++depth)
                mutate(current, rng, textual);
            runOne(t, current);
            ++runs;
        }
        std::printf("%-8s %8llu inputs, no sanitizer error\n", t.name, static_cast<unsigned long long>(runs));
        std::fflush(stdout);
    }
    std::error_code ec;
    fs::remove_all(g_work, ec);
    if (!ran)
        return usage();
    return 0;
}
