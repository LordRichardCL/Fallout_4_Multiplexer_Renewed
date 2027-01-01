#include "engine/Exporter.hpp"

#include "engine/MovedCells.hpp"
#include "engine/EngineFiles.hpp"
#include "engine/Redirection.hpp"
#include "engine/PluginIni.hpp"

#include "engine/ParallelFor.hpp"
#include "engine/PrevisCheck.hpp"
#include "engine/ValidationEngine.hpp"
#include "esp/PluginFile.hpp"
#include "esp/PluginWriter.hpp"
#include "util/FileTransaction.hpp"
#include "vfs/GameInstall.hpp"
#include "util/Zip.hpp"
#include "util/Text.hpp"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <fstream>
#include <cstring>
#include <map>
#include <tuple>
#include <set>
#include <sstream>
#include <unordered_set>

#include <spdlog/spdlog.h>

namespace fo4mx {

namespace fs = std::filesystem;

namespace {

void writeText(const fs::path& path, const std::string& text)
{
    atomicWriteText(path, text);
}

bool sameContent(const fs::path& path, const std::vector<uint8_t>& image)
{
    std::error_code ec;
    if (!fs::exists(path, ec) || fs::file_size(path, ec) != image.size())
        return false;
    std::ifstream in(path, std::ios::binary);
    std::vector<uint8_t> current(image.size());
    in.read(reinterpret_cast<char*>(current.data()), static_cast<std::streamsize>(current.size()));
    return in.gcount() == static_cast<std::streamsize>(image.size()) && current == image;
}

void writeBinary(const fs::path& path, const std::vector<uint8_t>& image)
{
    auto tmp = path;
    tmp += ".tmp";
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        if (!out)
            throw std::runtime_error("cannot write " + pathToUtf8(path));
        out.write(reinterpret_cast<const char*>(image.data()), static_cast<std::streamsize>(image.size()));
    }
    fs::rename(tmp, path);
}

// A file copied out of the mods into the output folder (a relocated voice or FaceGen file, an archive winner).
struct CopyJob {
    const AssetEntry* entry = nullptr;
    size_t slot = 0;
    fs::path target;
    uint64_t hash = 0; // of the content, when asked for
    std::string error; // empty when copied
};

// The archive a copy's original (the winning version) is in, for the lists beside the outputs; empty: a loose file.
std::string archiveOf(const AssetIndex& idx, const AssetEntry& e)
{
    const auto& w = e.winner();
    return w.archive == kLooseFile ? std::string() : idx.archives[w.archive].name;
}

std::string archiveOf(const AssetIndex& idx, const std::string& path)
{
    const auto* e = idx.find(path);
    return e && !e->sources.empty() ? archiveOf(idx, *e) : std::string();
}

// Reads and writes the copies in parallel (thousands of them, mostly from archives: one at a time took
// minutes). An unchanged file is left as it is.
void runCopies(const AssetIndex& idx, const VirtualFileSystem& vfs, std::vector<CopyJob>& jobs, bool hash)
{
    parallelFor(jobs.size(), [&](size_t i) {
        auto& j = jobs[i];
        try {
            auto bytes = idx.read(*j.entry, j.slot, vfs);
            std::error_code ec;
            fs::create_directories(j.target.parent_path(), ec);
            if (!sameContent(j.target, bytes))
                writeBinary(j.target, bytes);
            if (hash)
                j.hash = fnv1a64(bytes.data(), bytes.size());
        } catch (const std::exception& ex) {
            j.error = ex.what();
            if (j.error.empty())
                j.error = "unknown error";
        }
    });
}

} // namespace

namespace {

const char* kRegisteredFile = "Multiplexer_RegisteredArchives.txt";
const char* kLoadersFile = "Multiplexer_ArchiveLoaders.txt";
const char* kRedirectedFile = "Multiplexer_Redirected.tsv";

std::vector<std::string> readLines(const fs::path& path)
{
    std::vector<std::string> out;
    std::ifstream in(path, std::ios::binary);
    std::string line;
    while (std::getline(in, line)) {
        line = std::string(trim(line));
        if (!line.empty() && line[0] != '#')
            out.push_back(line);
    }
    return out;
}

} // namespace

std::vector<std::string> Exporter::registeredArchives(const fs::path& outputDirectory)
{
    std::vector<std::string> out;
    for (const auto& a : readLines(outputDirectory / kRegisteredFile))
        out.push_back(toLower(a));
    return out;
}

std::vector<std::string> Exporter::archiveList(const Session& session, const CompiledOutput& c,
                                               const fs::path& outputDirectory)
{
    std::unordered_set<std::string> needed, stale;
    for (const auto& a : c.archivesToRegister)
        needed.insert(toLower(a));
    // Archives an earlier build registered: the record in the output folder and what the scan
    // gathered (the previous output may have been moved to a backup by this export).
    for (const auto& a : readLines(outputDirectory / kRegisteredFile))
        if (!needed.count(toLower(a)))
            stale.insert(toLower(a));
    for (const auto& a : session.registeredArchives)
        if (!needed.count(toLower(a)))
            stale.insert(toLower(a));

    std::vector<std::string> list;
    std::unordered_set<std::string> seen;
    // An entry whose archive is in no Data folder loads nothing, but still uses up the 1,023 characters
    // the game reads (an earlier build's list, mods since removed): left out. The game's own archives are
    // always kept.
    const bool dataKnown = !session.vfs.files().empty();
    for (auto& a : split(session.install.ini.get("Archive", "SResourceArchiveList2", "Fallout4 - Animations.ba2"), ',')) {
        if (a.empty() || stale.count(toLower(a)))
            continue;
        const std::string l = toLower(a);
        if (dataKnown && l.rfind("fallout4 - ", 0) != 0 && l.rfind("dlc", 0) != 0 && !session.vfs.find(l))
            continue;
        if (seen.insert(l).second)
            list.push_back(a);
    }
    for (const auto& a : c.archivesToRegister)
        if (seen.insert(toLower(a)).second)
            list.push_back(a);
    return list;
}

std::string Exporter::setIniValue(const std::string& text, const std::string& section, const std::string& key,
                                  const std::string& value)
{
    const std::string eol = text.find("\r\n") != std::string::npos ? "\r\n" : "\n";
    std::vector<std::string> lines;
    size_t start = 0;
    while (start < text.size()) {
        size_t nl = text.find('\n', start);
        std::string line = text.substr(start, nl == std::string::npos ? std::string::npos : nl - start);
        if (!line.empty() && line.back() == '\r')
            line.pop_back();
        lines.push_back(line);
        if (nl == std::string::npos)
            break;
        start = nl + 1;
    }
    const std::string entry = key + "=" + value;
    bool inSection = false, sectionSeen = false, done = false;
    size_t sectionEnd = 0;
    for (size_t i = 0; i < lines.size() && !done; ++i) {
        std::string t(trim(lines[i]));
        if (!t.empty() && t.front() == '[') {
            if (inSection)
                break; // key not found inside the section
            inSection = iequals(trim(std::string_view(t).substr(1, t.find(']') == std::string::npos ? t.size() - 1 : t.find(']') - 1)), section);
            if (inSection) {
                sectionSeen = true;
                sectionEnd = i + 1;
            }
            continue;
        }
        if (!inSection)
            continue;
        if (!t.empty() && t[0] != ';' && t[0] != '#') {
            auto eq = t.find('=');
            if (eq != std::string::npos && iequals(trim(std::string_view(t).substr(0, eq)), key)) {
                lines[i] = entry;
                done = true;
                break;
            }
            sectionEnd = i + 1;
        } else if (!t.empty()) {
            sectionEnd = i + 1;
        }
    }
    if (!done) {
        if (sectionSeen) {
            lines.insert(lines.begin() + static_cast<std::ptrdiff_t>(sectionEnd), entry);
        } else {
            while (!lines.empty() && trim(lines.back()).empty())
                lines.pop_back();
            if (!lines.empty())
                lines.push_back("");
            lines.push_back("[" + section + "]");
            lines.push_back(entry);
        }
    }
    bool endsWithNewline = text.empty() || text.back() == '\n';
    std::string out;
    for (size_t i = 0; i < lines.size(); ++i) {
        if (i)
            out += eol;
        out += lines[i];
    }
    if (endsWithNewline)
        out += eol;
    return out;
}

void Exporter::planArchiveIni(FileTransaction& tx, const Session& session, const CompiledOutput& c,
                              const fs::path& outputDirectory)
{
    const auto registeredPath = outputDirectory / kRegisteredFile;
    auto previously = readLines(registeredPath);
    if (c.archivesToRegister.empty() && previously.empty() && session.registeredArchives.empty())
        return; // nothing was ever registered and nothing needs to be

    fs::path dir = session.install.iniDirectory;
    if (dir.empty())
        throw std::runtime_error("the game's INI folder is unknown; set it in Settings");
    fs::create_directories(dir);
    fs::path custom = dir / "Fallout4Custom.ini";
    for (const auto& entry : fs::directory_iterator(dir))
        if (iequals(pathToUtf8(entry.path().filename()), "Fallout4Custom.ini"))
            custom = entry.path();

    std::string text;
    if (fs::exists(custom)) {
        std::ifstream in(custom, std::ios::binary);
        text.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    }
    // backupWhenMissing: an empty backup records that there was no Fallout4Custom.ini, so the
    // oldest backup is always the state before this app's first change (the scan's archive baseline).
    const std::string value = join(archiveList(session, c, outputDirectory), ", ");
    if (value.size() > kArchiveListLimit && !c.f4seArchiveLoader)
        throw std::runtime_error("the archive list (SResourceArchiveList2) would be " + std::to_string(value.size()) +
                                 " characters; Fallout 4 reads only the first " + std::to_string(kArchiveListLimit) +
                                 " and every archive after that would not load. Compile again: plugins whose "
                                 "archives do not fit stay in the load order");
    tx.write(custom, setIniValue(text, "Archive", "SResourceArchiveList2", value),
             "the archive list (SResourceArchiveList2) the compiled mods need", true);

    std::string record = "# Archives Fallout 4 Multiplexer Renewed added to SResourceArchiveList2\n";
    for (const auto& a : c.archivesToRegister)
        record += a + "\n";
    fs::create_directories(outputDirectory);
    tx.write(registeredPath, record, "the archives this build added to the INI");
}

std::vector<fs::path> Exporter::applyArchiveIni(const Session& session, const CompiledOutput& c,
                                                const fs::path& outputDirectory)
{
    FileTransaction tx("Archive INI");
    planArchiveIni(tx, session, c, outputDirectory);
    tx.apply();
    std::vector<fs::path> written;
    for (const auto& f : tx.changedFiles())
        if (f.parent_path() != outputDirectory)
            written.push_back(f);
    return written;
}

// Where earlier versions wrote their single output folder (now only read for their build records; see
// output::locate for where exports go). One installable mod for every mod manager: "Multiplexer Output\Data\..." next to the game, outside
// Data and outside any mod manager's folders, zipped as "Multiplexer Output.zip" (Data\ at its root)
// for Vortex or Mod Organizer 2 to install.
fs::path Exporter::defaultOutputDirectory(const Session& session)
{
    fs::path game = session.install.gamePath;
    if (game.empty())
        game = session.install.dataPath.parent_path();
    return game / "Multiplexer Output" / "Data";
}

fs::path Exporter::packageRoot(const fs::path& outputDirectory)
{
    return iequals(pathToUtf8(outputDirectory.filename()), "Data") ? outputDirectory.parent_path() : outputDirectory;
}

namespace {

// Whether plugin `p` is enabled once the build is applied.
bool enabledAfterApply(const Session& session, const CompiledOutput& c, const PluginInfo& p)
{
    if (!p.active || (c.isCompiled(p.index) && !c.hasArchiveLoader(p.index)))
        return false;
    for (const auto& off : session.install.config.keepSwitchedOff)
        if (iequals(off, p.name))
            return false;
    return true;
}

} // namespace

std::string Exporter::updatedLoadOrderFile(const Session& session, const CompiledOutput& c, const std::string& current,
                                           bool flags)
{
    const bool crlf = current.find("\r\n") != std::string::npos;
    std::vector<std::string> lines;
    {
        std::istringstream in(current);
        for (std::string line; std::getline(in, line);) {
            if (!line.empty() && line.back() == '\r')
                line.pop_back();
            lines.push_back(std::move(line));
        }
    }
    std::vector<std::string> outputNames;
    for (bool patch : {false, true})
        for (const auto& op : c.outputs)
            if (op.hasRecords() && op.patch == patch)
                outputNames.push_back(op.name);
    std::unordered_set<std::string> outputs;
    for (const auto& n : outputNames)
        outputs.insert(toLower(n));
    std::unordered_set<PluginIndex> redirected;
    for (const auto& rp : c.redirected)
        if (rp.failure.empty())
            redirected.insert(rp.plugin);

    // Each line: a plugin of the session (or one of this build's outputs), or anything else. Anything else stays
    // after the plugin line it followed (or at the top).
    struct Listed {
        std::string spelling;            // the name as the line has it (".ghost" kept)
        std::vector<std::string> after;  // the other lines that followed it
    };
    std::vector<std::string> head;
    std::unordered_map<std::string, Listed> listed; // lowercase plugin name
    std::vector<std::string>* trailing = &head;
    size_t pluginLines = 0;
    for (const auto& line : lines) {
        std::string t = trim(line);
        if (t.empty() || t[0] == '#') {
            trailing->push_back(line);
            continue;
        }
        if (flags && t[0] == '*')
            t = t.substr(1);
        const std::string key = toLower(withoutGhostSuffix(t));
        const auto* p = session.findPlugin(key);
        const bool ours = outputs.count(key) || (p && !p->implicit);
        if (!ours || listed.count(key)) {
            trailing->push_back(line); // the base game's, a plugin not installed, a repeated line: as it is
            continue;
        }
        ++pluginLines;
        auto& l = listed[key];
        l.spelling = t;
        trailing = &l.after;
    }

    std::string out;
    auto emit = [&](const std::string& line) { out += line + (crlf ? "\r\n" : "\n"); };
    auto emitPlugin = [&](const std::string& key, const std::string& name, bool enabled, bool always) {
        auto it = listed.find(key);
        if (it == listed.end() && !enabled && !always)
            return; // not in the file and stays off: nothing to add
        // Enabled: the plugin's own name (the game loads no ghost file); else as the file spelled it.
        const std::string spelled = it == listed.end() || enabled ? name : it->second.spelling;
        emit(std::string(flags && enabled ? "*" : "") + spelled);
        if (it != listed.end())
            for (const auto& other : it->second.after)
                emit(other);
    };
    if (pluginLines == 0 && flags) // no plugin lines to keep: the whole list, as the session has it
        emit("# Generated by Fallout 4 Multiplexer Renewed");
    for (const auto& line : head)
        emit(line);
    for (PluginIndex pi : session.pluginsInListOrder()) {
        const auto& p = session.plugins[pi];
        if (p.implicit || outputs.count(p.key) || redirected.count(pi)) // the base game's: as the file has them
            continue;
        emitPlugin(p.key, p.name, enabledAfterApply(session, c, p), pluginLines == 0);
    }
    // Every output after every other plugin, the patch last: the build decided each record's winner with the
    // outputs loading in that order. Redirected copies load after the outputs they master.
    for (const auto& n : outputNames)
        emitPlugin(toLower(n), n, true, true);
    for (const auto& rp : c.redirected)
        if (rp.failure.empty())
            emitPlugin(toLower(rp.name), rp.name, true, true);
    return out;
}

std::string Exporter::proposedPluginsTxt(const Session& session, const CompiledOutput& c)
{
    std::ifstream in(session.install.pluginsFile, std::ios::binary);
    std::stringstream current;
    if (in)
        current << in.rdbuf();
    return updatedLoadOrderFile(session, c, current.str(), true);
}

std::unordered_map<std::string, uint64_t> Exporter::archiveWinnerCopies(const std::filesystem::path& outputDir)
{
    // Translated previs files are copies too; on a path listed in both, the previs copy is what was
    // written last.
    auto out = looseCopies(outputDir, "Multiplexer_ArchiveWinners.tsv");
    for (const auto& [path, hash] : looseCopies(outputDir, "Multiplexer_Previs.tsv"))
        out[path] = hash;
    for (const auto& [path, hash] : looseCopies(outputDir, "Multiplexer_Precombined.tsv"))
        out[path] = hash;
    return out;
}

std::unordered_map<std::string, uint64_t> Exporter::looseCopies(const std::filesystem::path& outputDir,
                                                              const char* manifestName)
{
    std::unordered_map<std::string, uint64_t> out;
    std::ifstream in(outputDir / manifestName);
    for (std::string line; std::getline(in, line);) {
        if (!line.empty() && line.back() == '\r')
            line.pop_back();
        if (line.empty() || line[0] == '#')
            continue;
        const auto tab = line.find('\t');
        if (tab == std::string::npos)
            continue;
        out[line.substr(0, tab)] = std::strtoull(line.c_str() + tab + 1, nullptr, 16); // further columns ignored
    }
    return out;
}

ExportResult Exporter::write(const Session& session, const CompiledOutput& c, const ExportOptions& options,
                             const std::vector<std::string>& previousOutputs)
{
    ExportResult r;
    r.directory = options.outputDirectory.empty() ? defaultOutputDirectory(session) : options.outputDirectory;
    fs::create_directories(r.directory);
    // Notes for the user (lists, the INI line, reports) go next to Data, not into it, so the
    // package installs only what the game uses; the build's own records (FormID map, copy lists) stay
    // in Data, where the next scan finds them even once the package is installed.
    r.packageRoot = packageRoot(r.directory);
    const fs::path notes = r.packageRoot;

    // Every output is built in memory first: a record that cannot be written stops the export before
    // any file changes, instead of leaving some outputs of this build beside others of the last one.
    std::vector<std::pair<const OutputPlugin*, std::vector<uint8_t>>> images;
    for (const auto& op : c.outputs) {
        if (op.records.empty() && !options.writeEmptyOutputs)
            continue;
        PluginWriter w;
        w.setHeader(op.header);
        for (size_t i = 0; i < op.built.size(); ++i)
            w.addRecord(op.built[i], i < op.placements.size() ? op.placements[i] : Placement{});
        try {
            images.emplace_back(&op, w.build(options.compressLargeRecords));
        } catch (const std::exception& e) {
            throw std::runtime_error(op.name + " cannot be written (nothing was written): " + e.what());
        }
    }
    // Master Redirection copies: built and read back before anything is written (a copy that does not read
    // back as planned stops the export: its masters were compiled for it).
    std::vector<std::pair<const RedirectedPlugin*, std::vector<uint8_t>>> copies;
    for (const auto& rp : c.redirected) {
        if (!rp.failure.empty())
            continue;
        PluginWriter w;
        w.setHeader(rp.header);
        for (size_t i = 0; i < rp.built.size(); ++i)
            w.addRecord(rp.built[i], rp.placements[i]);
        std::vector<uint8_t> image;
        try {
            image = w.build(options.compressLargeRecords);
        } catch (const std::exception& e) {
            throw std::runtime_error("The redirected copy of " + rp.name + " cannot be written (nothing was written): " +
                                     e.what());
        }
        if (auto diff = checkRedirectedImage(rp, image); !diff.empty())
            throw std::runtime_error("The redirected copy of " + rp.name +
                                     " does not read back as planned (nothing was written): " + diff);
        copies.emplace_back(&rp, std::move(image));
    }
    for (auto& [opPtr, image] : images) {
        const auto& op = *opPtr;
        auto path = r.directory / utf8ToPath(op.name);
        r.pluginFiles.push_back(path);
        if (sameContent(path, image)) {
            r.unchangedOutputs.push_back(op.name);
            spdlog::info("{} is unchanged", op.name);
            continue;
        }
        writeBinary(path, image);
        r.writtenOutputs.push_back(op.name);
        spdlog::info("Wrote {} ({} records, {} masters)", op.name, op.built.size(), op.masterNames.size());
    }
    // SEQ files of the outputs (start-game-enabled quests); an output that no longer needs one loses it.
    for (const auto& op : c.outputs) {
        auto stem = op.name.substr(0, op.name.rfind('.'));
        auto seq = r.directory / "seq" / utf8ToPath(stem + ".seq");
        std::error_code ec;
        if (op.seqFormIds.empty() || (op.records.empty() && !options.writeEmptyOutputs)) {
            if (fs::exists(seq, ec))
                fs::remove(seq, ec);
            continue;
        }
        BinaryWriter w;
        for (uint32_t id : op.seqFormIds)
            w.write<uint32_t>(id);
        fs::create_directories(seq.parent_path(), ec);
        writeBinary(seq, w.buffer());
        r.seqFiles.push_back(seq);
        spdlog::info("Wrote {} ({} start-game-enabled quests)", pathToUtf8(seq.filename()), op.seqFormIds.size());
    }
    // Files the game finds by a record's defining plugin and FormID (FormID without its load order
    // index, 8 hex digits): a compiled new record is defined by its output with a new FormID, so its
    // files are copied there under the new name. Voice files (D3) for responses, FaceGen meshes and
    // face textures (N2) for NPCs. The FaceGen mesh keeps naming its textures by their original
    // path; those files stay installed with the original mod, and copies under the new name are
    // written as well.
    struct Relocation {
        const char* prefix;   // up to the plugin folder
        Signature sig;
        int folders;          // folders between the plugin folder and the file (voice type)
        const char* manifest;
        size_t* counter;
    };
    const Relocation relocations[] = {
        {"sound\\voice\\", Signature("INFO"), 1, "Multiplexer_Voices.tsv", &r.voiceFiles},
        {"meshes\\actors\\character\\facegendata\\facegeom\\", Signature("NPC_"), 0, "Multiplexer_FaceGen.tsv",
         &r.faceGenFiles},
        {"textures\\actors\\character\\facecustomization\\", Signature("NPC_"), 0, nullptr, &r.faceGenFiles},
    };
    std::map<std::string, std::set<std::string>> previousCopies, currentCopies; // manifest -> files
    std::map<std::string, std::string> manifests;
    for (const auto& rel : relocations)
        if (rel.manifest && !previousCopies.count(rel.manifest)) {
            std::ifstream in(r.directory / rel.manifest);
            auto& prev = previousCopies[rel.manifest];
            for (std::string line; std::getline(in, line);)
                if (!line.empty() && line[0] != '#')
                    prev.insert(line.substr(0, line.find('\t')));
            manifests[rel.manifest] = "# Fallout 4 Multiplexer Renewed relocated files v1\n#output_file\tsource_file\tarchive\n";
        }
    {
        std::map<std::tuple<Signature, std::string, uint32_t>, const FormMapping*> moved; // (type, plugin, id)
        // Responses that name their voice file themselves (IOVR): the game looks for "<name>_<response>" only, never
        // for the FormID. Several may use one name. The outputs leave the name out (CompilationEngine), so each
        // gets its own copy under its new FormID.
        std::map<std::pair<std::string, std::string>, std::vector<const FormMapping*>> named; // (plugin, name)
        for (const auto& m : c.mappings) {
            if (m.sig == Signature("INFO"))
                if (const auto at = c.indexByKey.find(m.source); at != c.indexByKey.end())
                    if (auto name = voiceFileOverride(c.records[at->second].fields); !name.empty()) {
                        named[{toLower(m.sourcePlugin), std::move(name)}].push_back(&m);
                        continue;
                    }
            if (m.sig == Signature("INFO") || m.sig == Signature("NPC_"))
                moved[{m.sig, toLower(m.sourcePlugin), m.sourceObjectId}] = &m;
        }
        const auto& idx = session.assets;
        // Collected first, copied in parallel, then listed in this order.
        struct Done {
            const char* manifest;
            size_t* counter;
            std::string dest;
            const std::string* path;
        };
        std::vector<CopyJob> jobs;
        std::vector<Done> done;
        const char* lastManifest = nullptr;
        for (const auto& rel : relocations) {
            const char* manifest = rel.manifest ? rel.manifest : lastManifest;
            lastManifest = manifest;
            if (moved.empty() && named.empty())
                continue;
            const size_t plen = std::strlen(rel.prefix);
            for (const auto& e : idx.entries) {
                const std::string& path = idx.path(e);
                if (!istartsWith(path, rel.prefix))
                    continue;
                // <prefix><plugin>\[<folder>\]<8 hex digits>(_|.)<rest>
                const size_t pluginEnd = path.find('\\', plen);
                if (pluginEnd == std::string::npos)
                    continue;
                size_t fileStart = pluginEnd + 1;
                bool ok = true;
                for (int f = 0; f < rel.folders && ok; ++f) {
                    const size_t next = path.find('\\', fileStart);
                    ok = next != std::string::npos;
                    fileStart = ok ? next + 1 : fileStart;
                }
                if (!ok)
                    continue;
                const std::string plugin = path.substr(plen, pluginEnd - plen);
                auto copyFor = [&](const FormMapping& m, size_t nameEnd) { // the file's name up to there: the new FormID
                    char id[16];
                    std::snprintf(id, sizeof(id), "%08x", m.objectId);
                    const std::string dest = std::string(rel.prefix) + toLower(m.outputPlugin) +
                                             path.substr(pluginEnd, fileStart - pluginEnd) + id + path.substr(nameEnd);
                    std::string destFs = dest;
                    std::replace(destFs.begin(), destFs.end(), '\\', '/');
                    jobs.push_back({&e, e.sources.size() - 1, r.directory / utf8ToPath(destFs)});
                    done.push_back({manifest, rel.counter, dest, &path});
                };
                if (rel.sig == Signature("INFO") && !named.empty()) {
                    // <name>_<response number>.<ext>
                    const size_t dot = path.rfind('.'), bar = path.rfind('_');
                    if (dot != std::string::npos && bar != std::string::npos && bar > fileStart && bar + 1 < dot &&
                        std::all_of(path.begin() + static_cast<std::ptrdiff_t>(bar) + 1,
                                    path.begin() + static_cast<std::ptrdiff_t>(dot),
                                    [](char ch) { return ch >= '0' && ch <= '9'; }))
                        if (const auto it = named.find({plugin, path.substr(fileStart, bar - fileStart)}); it != named.end())
                            for (const auto* m : it->second)
                                copyFor(*m, bar);
                }
                if (path.find('\\', fileStart) != std::string::npos || path.size() < fileStart + 9 ||
                    (path[fileStart + 8] != '_' && path[fileStart + 8] != '.'))
                    continue;
                const std::string hex = path.substr(fileStart, 8);
                if (!std::all_of(hex.begin(), hex.end(), [](char ch) { return std::isxdigit(static_cast<unsigned char>(ch)); }))
                    continue;
                const auto it = moved.find({rel.sig, plugin, static_cast<uint32_t>(std::strtoul(hex.c_str(), nullptr, 16))});
                if (it != moved.end())
                    copyFor(*it->second, fileStart + 8);
            }
        }
        runCopies(idx, session.vfs, jobs, false);
        for (size_t k = 0; k < jobs.size(); ++k) {
            const auto& d = done[k];
            if (!jobs[k].error.empty()) {
                spdlog::error("Could not copy {}: {}", *d.path, jobs[k].error);
                continue;
            }
            ++*d.counter;
            currentCopies[d.manifest].insert(d.dest);
            manifests[d.manifest] += d.dest + "\t" + *d.path + "\t" + archiveOf(idx, *jobs[k].entry) + "\n";
        }
    }
    // LOD billboards (textures\terrain\lodgen\<plugin>\), named by the base record's FormID: copied under
    // the output's folder and the record's new FormID. The scan cleared the plugin only when every file
    // there names one of its own records this way (ReferenceScanner).
    {
        constexpr const char* kPrefix = "textures\\terrain\\lodgen\\";
        constexpr const char* kManifest = "Multiplexer_LODBillboards.tsv";
        {
            std::ifstream in(r.directory / kManifest);
            auto& prev = previousCopies[kManifest];
            for (std::string line; std::getline(in, line);)
                if (!line.empty() && line[0] != '#')
                    prev.insert(line.substr(0, line.find('\t')));
            manifests[kManifest] = "# Fallout 4 Multiplexer Renewed relocated files v1\n#output_file\tsource_file\tarchive\n";
        }
        std::map<std::pair<std::string, uint32_t>, const FormMapping*> byId; // (plugin, object id)
        for (const auto& m : c.mappings)
            byId[{toLower(m.sourcePlugin), m.sourceObjectId}] = &m;
        const size_t plen = std::strlen(kPrefix);
        const auto& idx = session.assets;
        for (const auto& e : idx.entries) {
            if (byId.empty())
                break;
            const std::string& path = idx.path(e);
            if (!istartsWith(path, kPrefix))
                continue;
            const size_t pluginEnd = path.find('\\', plen);
            if (pluginEnd == std::string::npos || path.find('\\', pluginEnd + 1) != std::string::npos)
                continue;
            const std::string name = path.substr(pluginEnd + 1);
            const auto token = fileFormIdToken(name);
            if (!token)
                continue;
            auto it = byId.find({toLower(path.substr(plen, pluginEnd - plen)), token->objectId});
            if (it == byId.end())
                continue;
            char id[16];
            std::snprintf(id, sizeof(id), "%08x", it->second->objectId & 0xFFFFFF);
            const std::string dest = std::string(kPrefix) + toLower(it->second->outputPlugin) + "\\" +
                                     name.substr(0, token->pos) + id + name.substr(token->pos + 8);
            std::string destFs = dest;
            std::replace(destFs.begin(), destFs.end(), '\\', '/');
            const auto target = r.directory / utf8ToPath(destFs);
            try {
                auto bytes = idx.read(e, e.sources.size() - 1, session.vfs);
                std::error_code ec;
                fs::create_directories(target.parent_path(), ec);
                if (!sameContent(target, bytes))
                    writeBinary(target, bytes);
                ++r.lodBillboardFiles;
                currentCopies[kManifest].insert(dest);
                manifests[kManifest] += dest + "\t" + path + "\t" + archiveOf(idx, e) + "\n";
            } catch (const std::exception& ex) {
                spdlog::error("Could not copy {}: {}", path, ex.what());
            }
        }
    }
    for (const auto& [manifest, prev] : previousCopies) {
        const auto& now = currentCopies[manifest];
        for (const auto& old : prev)
            if (!now.count(old)) {
                std::string relFs = old;
                std::replace(relFs.begin(), relFs.end(), '\\', '/');
                std::error_code ec;
                fs::remove(r.directory / utf8ToPath(relFs), ec);
            }
        std::error_code ec;
        if (now.empty())
            fs::remove(r.directory / manifest, ec);
        else
            writeText(r.directory / manifest, manifests[manifest]);
    }
    if (r.voiceFiles)
        r.voiceManifest = r.directory / "Multiplexer_Voices.tsv";
    spdlog::info("Relocated files: {} voice files, {} FaceGen files, {} LOD billboards", r.voiceFiles, r.faceGenFiles,
                 r.lodBillboardFiles);
    // Archive winners: a compiled plugin's archive loads from the INI list after switching over, before
    // every plugin's own archives, so a file it serves today could be served by another archive. Each
    // such file is written loose into the output folder (a loose file wins over every archive), so the
    // game shows the same version.
    {
        const auto manifestPath = r.directory / "Multiplexer_ArchiveWinners.tsv";
        const auto previous = looseCopies(r.directory, "Multiplexer_ArchiveWinners.tsv");
        std::set<std::string> current;
        std::string manifest = "# Fallout 4 Multiplexer Renewed archive winners v1\n#file\tcontent_hash\tarchive\n";
        const auto& idx = session.assets;
        std::set<std::string> translated; // previs files written translated below, not as winners
        for (const auto& pf : c.previsFiles)
            translated.insert(pf.path);
        if (options.archiveWinnerCopies) {
            std::vector<CopyJob> jobs;
            for (const auto& [entry, slot] : ValidationEngine::archiveWinners(session, c)) {
                const auto& e = idx.entries[entry];
                const auto& path = idx.path(e);
                if (translated.count(path))
                    continue;
                std::string relFs = path;
                std::replace(relFs.begin(), relFs.end(), '\\', '/');
                jobs.push_back({&e, slot, r.directory / utf8ToPath(relFs)});
            }
            runCopies(idx, session.vfs, jobs, true);
            for (const auto& j : jobs) {
                const auto& path = idx.path(*j.entry);
                if (!j.error.empty()) {
                    spdlog::error("Could not keep {} as a loose copy: {}", path, j.error);
                    continue;
                }
                char hash[24];
                std::snprintf(hash, sizeof(hash), "%016llx", static_cast<unsigned long long>(j.hash));
                manifest += path + "\t" + hash + "\t" + idx.archives[j.entry->sources[j.slot].archive].name + "\n";
                current.insert(path);
                ++r.archiveWinnerFiles;
            }
        }
        for (const auto& [old, hash] : previous)
            if (!current.count(old)) {
                std::string relFs = old;
                std::replace(relFs.begin(), relFs.end(), '\\', '/');
                std::error_code ec;
                fs::remove(r.directory / utf8ToPath(relFs), ec);
            }
        std::error_code ec;
        if (current.empty()) {
            fs::remove(manifestPath, ec);
        } else {
            writeText(manifestPath, manifest);
            spdlog::info("Archive winners: {} files kept as loose copies", r.archiveWinnerFiles);
        }
    }
    // Previs files translated into an output's numbering (P2b): written loose (a loose file wins over
    // every archive); Multiplexer_Previs.tsv lists them with their content hash, so a later scan does
    // not take a copy for a source.
    {
        const auto manifestPath = r.directory / "Multiplexer_Previs.tsv";
        const auto previous = looseCopies(r.directory, "Multiplexer_Previs.tsv");
        std::set<std::string> current;
        std::string manifest = "# Fallout 4 Multiplexer Renewed translated previs files v1\n"
                               "#file\tcontent_hash\tcell\tsource\tread_in\twritten_for\tformids\tchanged\tarchive\n";
        for (const auto& pf : c.previsFiles) {
            std::string relFs = pf.path;
            std::replace(relFs.begin(), relFs.end(), '\\', '/');
            const auto dest = r.directory / utf8ToPath(relFs);
            std::error_code ec;
            fs::create_directories(dest.parent_path(), ec);
            if (!sameContent(dest, pf.bytes))
                writeBinary(dest, pf.bytes);
            char hash[24];
            std::snprintf(hash, sizeof(hash), "%016llx",
                          static_cast<unsigned long long>(fnv1a64(pf.bytes.data(), pf.bytes.size())));
            manifest += pf.path + "\t" + hash + "\t" + session.loadOrderFormId(pf.cell) + "\t" + pf.source + "\t" +
                        pf.numbering + "\t" + pf.output + "\t" + std::to_string(pf.formIds) + "\t" +
                        std::to_string(pf.changed) + "\t" + archiveOf(session.assets, pf.path) + "\n";
            current.insert(pf.path);
            ++r.previsFiles;
        }
        for (const auto& [old, hash] : previous)
            if (!current.count(old)) {
                std::string relFs = old;
                std::replace(relFs.begin(), relFs.end(), '\\', '/');
                std::error_code ec;
                fs::remove(r.directory / utf8ToPath(relFs), ec);
            }
        std::error_code ec;
        if (current.empty()) {
            fs::remove(manifestPath, ec);
        } else {
            writeText(manifestPath, manifest);
            spdlog::info("Previs files: {} translated copies written loose", r.previsFiles);
        }
    }
    // Stage PC2: new cells' precombined meshes and previs files, copied under the output's name and the cells'
    // new FormIDs; written loose and listed in Multiplexer_Precombined.tsv with their content hash, so a later
    // scan does not take a copy for a source and a later export removes the copies it no longer makes.
    {
        const auto manifestPath = r.directory / "Multiplexer_Precombined.tsv";
        const auto previous = looseCopies(r.directory, "Multiplexer_Precombined.tsv");
        std::set<std::string> current;
        std::string manifest = "# Fallout 4 Multiplexer Renewed moved precombined cells v1\n"
                               "#file\tcontent_hash\tcell\tsource_file\tsource\toutput\tkind\tarchive\n";
        // Made again from their originals, in parallel: a cell can have hundreds of meshes.
        std::vector<uint64_t> hashes(c.precombinedFiles.size(), 0);
        std::vector<std::string> problems(c.precombinedFiles.size());
        parallelFor(c.precombinedFiles.size(), [&](size_t i) {
            const auto& pf = c.precombinedFiles[i];
            try {
                const auto bytes = precombinedCopyBytes(session, pf);
                std::string relFs = pf.path;
                std::replace(relFs.begin(), relFs.end(), '\\', '/');
                const auto dest = r.directory / utf8ToPath(relFs);
                std::error_code ec;
                fs::create_directories(dest.parent_path(), ec);
                if (!sameContent(dest, bytes))
                    writeBinary(dest, bytes);
                hashes[i] = fnv1a64(bytes.data(), bytes.size());
            } catch (const std::exception& ex) {
                problems[i] = ex.what();
            }
        });
        for (const auto& problem : problems) // a cell without its meshes would be empty in the game
            if (!problem.empty())
                throw std::runtime_error(problem);
        for (size_t i = 0; i < c.precombinedFiles.size(); ++i) {
            const auto& pf = c.precombinedFiles[i];
            char hash[24];
            std::snprintf(hash, sizeof(hash), "%016llx", static_cast<unsigned long long>(hashes[i]));
            manifest += pf.path + "\t" + hash + "\t" + session.loadOrderFormId(pf.cell) + "\t" + pf.sourcePath +
                        "\t" + pf.source + "\t" + pf.output + "\t" + pf.kind + "\t" +
                        archiveOf(session.assets, pf.sourcePath) + "\n";
            current.insert(pf.path);
            ++r.precombinedFiles;
        }
        for (const auto& [old, hash] : previous)
            if (!current.count(old)) {
                std::string relFs = old;
                std::replace(relFs.begin(), relFs.end(), '\\', '/');
                std::error_code ec;
                fs::remove(r.directory / utf8ToPath(relFs), ec);
            }
        std::error_code ec;
        if (current.empty()) {
            fs::remove(manifestPath, ec);
        } else {
            writeText(manifestPath, manifest);
            spdlog::info("Precombined cells: {} files moved under the outputs' names", r.precombinedFiles);
        }
        // The same cells as a list to walk through in the game.
        const auto listPath = r.directory / kMovedCellsFile;
        if (const auto cells = movedCells(session, c); cells.empty())
            fs::remove(listPath, ec);
        else
            writeText(listPath, movedCellsTable(cells));
    }
    // Outputs from the previous build that this build no longer produces.
    for (const auto& name : previousOutputs) {
        bool current = std::any_of(r.pluginFiles.begin(), r.pluginFiles.end(),
                                   [&](const fs::path& p) { return iequals(pathToUtf8(p.filename()), name); });
        auto path = r.directory / utf8ToPath(name);
        std::error_code ec;
        if (!current && fs::exists(path, ec)) {
            fs::remove(path, ec);
            fs::remove(r.directory / "seq" / utf8ToPath(name.substr(0, name.rfind('.')) + ".seq"), ec);
            r.removedOutputs.push_back(name);
            spdlog::info("Removed {} (no longer produced)", name);
        }
    }

    // FormID map (also the input for stable FormIDs next time).
    r.formMap = r.directory / "Multiplexer_FormMap.tsv";
    std::string map = "# Fallout 4 Multiplexer Renewed FormID map v1\n"
                      "#source_plugin\tsource_object_id\toutput_plugin\toutput_object_id\tsignature\teditor_id\n";
    auto mapRow = [&](const char* start, const FormMapping& m) {
        map += start + m.sourcePlugin + "\t" + formatFormId(m.sourceObjectId).substr(2) + "\t" + m.outputPlugin + "\t" +
               formatFormId(m.objectId).substr(2) + "\t" + m.sig.str() + "\t" + m.editorId + "\n";
    };
    for (const auto& m : c.mappings)
        mapRow("", m);
    // Comments to everything but the next build (PreviousFormIds).
    if (!c.subListFormIds.empty())
        map += "# Sub-lists made for the leveled list named first.\n";
    for (const auto& m : c.subListFormIds)
        mapRow("#sublist\t", m);
    if (!c.keptFormIds.empty())
        map += "# FormIDs earlier builds gave to records this one does not have. A save can still hold them, so no other "
               "record gets them.\n";
    for (const auto& m : c.keptFormIds)
        mapRow("#kept\t", m);
    writeText(r.formMap, map);

    // What this build compiled, installed with its outputs: the next build reads the plugins in it as
    // sources while they are switched off, wherever this export folder ends up.
    {
        std::vector<std::string> outputs, compiled;
        for (const auto& op : c.outputs)
            if (!op.records.empty())
                outputs.push_back(op.name);
        for (auto pi : c.compiledPlugins)
            compiled.push_back(session.plugins[pi].name);
        writeText(r.directory / earlier::kCompiledListFile, earlier::formatCompiledList(outputs, compiled));
    }

    // Archive loaders: an empty ESL plugin with the compiled plugin's name, so the game keeps
    // loading that plugin's archives at exactly the same priority. The records are in the outputs.
    {
        std::unordered_set<std::string> current;
        for (auto pi : c.archiveLoaders) {
            const auto& p = session.plugins[pi];
            PluginHeader h;
            h.record.signature = sig::TES4;
            h.record.flags = RecordFlags::Light | (p.header.record.flags & RecordFlags::Master);
            h.record.formVersion = 131;
            h.version = 1.0f;
            h.author = kGeneratorAuthor;
            const bool placeholder =
                std::find(c.masterPlaceholders.begin(), c.masterPlaceholders.end(), pi) != c.masterPlaceholders.end();
            h.description = std::string(kArchiveLoaderTag) + ": keeps " +
                            (placeholder ? "the name of " + p.name +
                                               " for plugins that list it as a master (they use none of its records) "
                                               "and its archives"
                                         : "the archives of " + p.name) +
                            " loading at the same priority. Its records are in the Fallout 4 Multiplexer output plugins.";
            PluginWriter w;
            w.setHeader(h);
            auto path = r.directory / utf8ToPath(p.name);
            auto image = w.build(false);
            if (!sameContent(path, image))
                writeBinary(path, image);
            r.archiveLoaders.push_back(path);
            current.insert(toLower(p.name));
        }
        // Loaders a previous build wrote that are no longer needed (only files this app wrote).
        for (const auto& name : readLines(r.directory / kLoadersFile)) {
            if (current.count(toLower(name)))
                continue;
            auto path = r.directory / utf8ToPath(name);
            std::error_code ec;
            if (!fs::exists(path, ec))
                continue;
            try {
                if (readPluginHeader(path).author == kGeneratorAuthor) {
                    fs::remove(path, ec);
                    spdlog::info("Removed archive loader {} (no longer needed)", name);
                }
            } catch (const std::exception&) {
            }
        }
        std::string list = "# Archive loaders written by Fallout 4 Multiplexer Renewed (empty ESL plugins)\n";
        for (auto pi : c.archiveLoaders)
            list += session.plugins[pi].name + "\n";
        writeText(r.directory / kLoadersFile, list);
    }

    // Master Redirection copies (same file name as the plugin that stays; the output mod wins over it), and
    // the list of them. Copies a previous build wrote that are no longer needed are removed (only files this
    // app wrote).
    {
        std::unordered_set<std::string> current;
        std::string list = "# Fallout 4 Multiplexer Renewed redirected copies v1\n"
                           "#plugin\tloads_after\treplaced_masters\tmasters\tformids_translated\n";
        for (const auto& [rp, image] : copies) {
            auto path = r.directory / utf8ToPath(rp->name);
            if (!sameContent(path, image))
                writeBinary(path, image);
            r.redirectedCopies.push_back(path);
            current.insert(toLower(rp->name));
            list += rp->name + "\t" + rp->after + "\t" + join(rp->replacedMasters, ", ") + "\t" +
                    join(rp->masterNames, ", ") + "\t" + std::to_string(rp->translated) + "\n";
            spdlog::info("Wrote the redirected copy of {} ({} records, {} masters)", rp->name, rp->built.size(),
                         rp->masterNames.size());
        }
        for (const auto& line : readLines(r.directory / kRedirectedFile)) {
            const std::string name = line.substr(0, line.find('\t'));
            if (name.empty() || current.count(toLower(name)))
                continue;
            auto path = r.directory / utf8ToPath(name);
            std::error_code ec;
            if (!fs::exists(path, ec))
                continue;
            try {
                if (redirectedAfter(readPluginHeader(path).description)) {
                    fs::remove(path, ec);
                    spdlog::info("Removed the redirected copy of {} (no longer redirected)", name);
                }
            } catch (const std::exception&) {
            }
        }
        std::error_code ec;
        if (copies.empty())
            fs::remove(r.directory / kRedirectedFile, ec);
        else
            writeText(r.directory / kRedirectedFile, list);
    }

    // Data\<plugin>.ini of compiled plugins: their settings, in load order, in the last output's INI (read
    // while it is loaded; the compiler kept out plugins whose settings would end with another value).
    // INIs this app wrote for other outputs are removed.
    {
        std::string lastOutput;
        for (const auto& op : c.outputs)
            if (!op.records.empty() && !op.patch)
                lastOutput = op.name;
        std::vector<std::string> from;
        const std::string ini = plugin_ini::merged(session, c.compiledPlugins, &from);
        for (const auto& op : c.outputs) {
            const std::string base = op.name.size() > 4 ? op.name.substr(0, op.name.size() - 4) : op.name;
            const auto path = r.directory / utf8ToPath(base + ".ini");
            if (!ini.empty() && op.name == lastOutput) {
                if (!sameContent(path, std::vector<uint8_t>(ini.begin(), ini.end())))
                    writeText(path, ini);
                spdlog::info("Wrote {}.ini with the settings of {}", base, join(from, ", "));
                continue;
            }
            std::error_code ec;
            if (fs::exists(path, ec)) {
                std::ifstream in(path);
                std::string first;
                std::getline(in, first);
                in.close();
                if (first.rfind(plugin_ini::kTag, 0) == 0)
                    fs::remove(path, ec);
            }
        }
    }

    // Archives of compiled plugins without a loader no longer load with their plugin.
    r.archiveIni = notes / "Multiplexer_Archives.ini";
    std::vector<std::string> list = archiveList(session, c, r.directory);
    std::string ini = "; Generated by Fallout 4 Multiplexer Renewed\n"
                      "; The game does NOT read this file. It is a copy of the line \"Apply to Game\" writes into\n"
                      "; Fallout4Custom.ini (Documents\\My Games\\Fallout4, or the MO2 profile's INI), so the archives\n"
                      "; of plugins that were compiled and disabled keep loading. Apply to Game does this for you;\n"
                      "; to do it by hand, put this section into that file instead.\n"
                      "[Archive]\n"
                      "SResourceArchiveList2=" +
                      join(list, ", ") + "\n";
    writeText(r.archiveIni, ini);

    r.disableList = notes / "Multiplexer_DisablePlugins.txt";
    std::string disable = "# Plugins compiled into the output; disable these\n";
    for (auto pi : c.compiledPlugins)
        if (!c.hasArchiveLoader(pi))
            disable += session.plugins[pi].name + "\n";
    {
        // Compiled by an earlier build, switched off since, and kept in the load order by this one.
        std::vector<std::string> enable;
        for (const auto& p : session.plugins)
            if (p.reactivated && !c.isCompiled(p.index))
                enable.push_back(p.name);
        if (!enable.empty()) {
            disable += "# Enable these: an earlier build compiled them, this build keeps them in the load order\n";
            for (const auto& n : enable)
                disable += "# " + n + "\n";
        }
    }
    if (!c.archiveLoaders.empty()) {
        disable += "# Keep these enabled: the output mod replaces them with archive loaders\n";
        for (auto pi : c.archiveLoaders)
            disable += "# " + session.plugins[pi].name + "\n";
    }
    writeText(r.disableList, disable);

    r.pluginsTxt = notes / "Multiplexer_plugins.txt";
    writeText(r.pluginsTxt, proposedPluginsTxt(session, c));

    // A stale summary from an earlier build (no longer written: the Compilation Report has it all).
    {
        std::error_code ec;
        fs::remove(notes / "Multiplexer_Compilation.json", ec);
        fs::remove(r.directory / "Multiplexer_Compilation.json", ec);
    }
    return r;
}

void Exporter::planProfile(FileTransaction& tx, const Session& session, const CompiledOutput& c,
                           const fs::path& pluginsTxt)
{
    auto read = [](const fs::path& f) {
        std::ifstream in(f, std::ios::binary);
        std::stringstream text;
        if (in)
            text << in.rdbuf();
        return text.str();
    };
    tx.write(pluginsTxt, updatedLoadOrderFile(session, c, read(pluginsTxt), true),
             "compiled plugins disabled, outputs enabled at the end; every other line as it was");
    auto loadOrder = pluginsTxt.parent_path() / "loadorder.txt";
    if (fs::exists(loadOrder))
        tx.write(loadOrder, updatedLoadOrderFile(session, c, read(loadOrder), false),
                 "outputs at the end; every other line as it was");
}

std::vector<fs::path> Exporter::applyToProfile(const Session& session, const CompiledOutput& c, const fs::path& pluginsTxt)
{
    FileTransaction tx("Profile load order");
    planProfile(tx, session, c, pluginsTxt);
    tx.apply();
    return tx.changedFiles();
}

} // namespace fo4mx

namespace fo4mx {

std::filesystem::path Exporter::writePackageZip(ExportResult& r, const std::vector<fs::path>& neverPackage)
{
    // This app's own working files (database, build cache) are never packaged, wherever they are.
    std::vector<std::string> own;
    for (const auto& p : neverPackage)
        if (!p.empty())
            own.push_back(toLower(pathToUtf8(fs::absolute(p).lexically_normal().generic_u8string())));
    const fs::path base = fs::absolute(r.directory).lexically_normal();
    auto isOwn = [&](const fs::path& rel) {
        if (own.empty())
            return false;
        const std::string full = toLower(pathToUtf8((base / rel).lexically_normal().generic_u8string()));
        for (const auto& o : own)
            if (o == full)
                return true;
        return false;
    };
    const auto zip = r.packageRoot / "Multiplexer Output.zip";
    ZipStats stats;
    if (r.packageRoot != r.directory) {
        stats = writeZip(zip, r.directory, "Data/", isOwn);
    } else {
        // An output folder chosen by hand (not named Data) holds the notes and reports too: the zip
        // gets only what belongs in the game's Data folder, and never itself.
        static const char* const kNotes[] = {"multiplexer output.zip",          "multiplexer_archives.ini",
                                             "multiplexer_disableplugins.txt",  "multiplexer_plugins.txt",
                                             "multiplexer_instructions.txt",    "multiplexer_archivepriority.txt",
                                             "multiplexer_build_failed.txt",    "multiplexer_compilation.json",
                                             "multiplexer_run.txt"};
        static const char* const kFolders[] = {"multiplexer reports", "diagnostic recorder"};
        stats = writeZip(zip, r.directory, "Data/", [&](const fs::path& rel) {
            if (isOwn(rel))
                return true;
            const std::string first = toLower(pathToUtf8(*rel.begin()));
            for (const char* f : kFolders)
                if (first == f)
                    return true;
            if (first.rfind("multiplexer outputs backup ", 0) == 0)
                return true; // never package a backup
            if (std::distance(rel.begin(), rel.end()) == 1 && first == "meta.ini")
                return true; // Mod Organizer 2's description of the mod folder, not part of the export
            if (std::distance(rel.begin(), rel.end()) != 1)
                return false;
            const std::string name = toLower(pathToUtf8(rel.filename()));
            for (const char* n : kNotes)
                if (name == n)
                    return true;
            return iendsWith(name, ".zip") || iendsWith(name, ".multiplexer-tmp");
        });
    }
    spdlog::info("Wrote {} ({} files, {} bytes before compression)", pathToUtf8(zip), stats.files, stats.bytes);
    // Read back the way an extractor (7-Zip, which Vortex uses) reads it: every entry's header, data and
    // CRC. A zip that fails is renamed ".damaged" and not offered for installing.
    const auto check = verifyZip(zip);
    if (!check.ok() || check.entries != stats.files) {
        std::error_code ec;
        fs::path damaged = zip;
        damaged += ".damaged";
        fs::remove(damaged, ec);
        fs::rename(zip, damaged, ec);
        std::string why = join(check.problems, "; ");
        if (check.ok())
            why = std::to_string(check.entries) + " entries read back, " + std::to_string(stats.files) + " written";
        throw std::runtime_error("Multiplexer Output.zip failed its check after writing (" + why +
                                 "); kept as " + pathToUtf8(damaged.filename()) + " and not offered for installing");
    }
    spdlog::info("Checked {}: {} entries read back, every CRC matches", pathToUtf8(zip.filename()), check.entries);
    r.zipPath = zip;
    return zip;
}

} // namespace fo4mx
