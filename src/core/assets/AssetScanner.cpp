#include "assets/AssetScanner.hpp"

#include "engine/ParallelFor.hpp"
#include "engine/ReferenceScanner.hpp"
#include "util/Binary.hpp"
#include "util/Text.hpp"

#include <algorithm>
#include <atomic>
#include <fstream>
#include <iterator>
#include <cctype>
#include <tuple>
#include <mutex>
#include <set>
#include <unordered_map>
#include <unordered_set>

#include <spdlog/spdlog.h>

namespace fo4mx {

std::vector<std::string> AssetScanner::pluginArchives(const Session& session, const PluginInfo& plugin)
{
    const std::string base = plugin.baseName();
    std::vector<std::string> out;
    auto add = [&](std::string name) {
        if (!session.vfs.find(toLower(name)))
            return false;
        out.push_back(std::move(name));
        return true;
    };
    add(base + " - Main.ba2");
    add(base + " - Textures.ba2");
    const std::string language = session.install.voiceLanguage();
    if (!add(base + " - Voices_" + language + ".ba2") && language != "en")
        add(base + " - Voices_en.ba2");
    return out;
}

std::vector<std::string> AssetScanner::pexStrings(const std::vector<uint8_t>& pex)
{
    std::vector<std::string> out;
    try {
        BinaryReader r(pex);
        if (r.read<uint32_t>() != 0xFA57C0DEu)
            return out; // not a little-endian (Fallout 4) script
        r.skip(2 + 2 + 8); // version, game id, compile time
        r.readWString();   // source
        r.readWString();   // user
        r.readWString();   // machine
        uint16_t count = r.read<uint16_t>();
        out.reserve(count);
        for (uint16_t i = 0; i < count; ++i)
            out.push_back(r.readWString());
    } catch (const FormatError&) {
        // truncated read: keep what we have
    }
    return out;
}

std::vector<std::string> AssetScanner::pluginNamesInText(std::string_view text)
{
    std::vector<std::string> out;
    std::string lower = toLower(text);
    for (const char* ext : {".esp", ".esm", ".esl"}) {
        size_t pos = 0;
        while ((pos = lower.find(ext, pos)) != std::string::npos) {
            size_t end = pos + 4;
            bool boundary = end >= lower.size() || !std::isalnum(static_cast<unsigned char>(lower[end]));
            if (boundary) {
                // An apostrophe may quote the name or be part of it ("Tina's Candy Land.esp",
                // "Dr. Phibbs' ...esp"): every start after one is a candidate, and callers keep
                // the candidates that are plugin names. Missing the full name would let a plugin
                // named in a file name be compiled while that file still needs the name.
                std::vector<size_t> starts;
                size_t start = pos;
                while (start > 0) {
                    char c = lower[start - 1];
                    if (c == '\'') {
                        starts.push_back(start);
                        --start;
                        continue;
                    }
                    if (c == '"' || c == '=' || c == '|' || c == ',' || c == ':' || c == '\n' || c == '\r' ||
                        c == '\t' || c == '>' || c == '<' || c == '/' || c == '\\' || c == '~' || c == '[' ||
                        c == ']' || c == '{' || c == '}' || c == ';' || c == '(')
                        break;
                    --start;
                }
                starts.push_back(start);
                for (size_t s : starts) {
                    while (s < end && lower[s] == '\'')
                        ++s;
                    std::string name = trim(std::string_view(lower).substr(s, end - s));
                    if (name.size() > 4 && std::find(out.begin(), out.end(), name) == out.end())
                        out.push_back(name);
                }
            }
            pos = end;
        }
    }
    return out;
}

void AssetScanner::scan(Session& session, const AssetScanOptions& options, ProgressSink& progress)
{
    progress.stage("Scanning assets");
    auto& idx = session.assets;
    idx.clear();
    const auto& vfs = session.vfs;

    auto modOf = [&](const VirtualFileSystem::File& f) {
        auto it = session.install.vortexOwners.find(normalizeAssetPath(f.relativePath));
        if (it != session.install.vortexOwners.end())
            return it->second;
        return vfs.winnerName(f);
    };

    // 1. Archive load order: INI lists, then each active plugin's archives.
    std::unordered_set<std::string> queued;
    std::vector<std::pair<const VirtualFileSystem::File*, PluginIndex>> archiveFiles;
    auto queue = [&](const std::string& name, PluginIndex owner) {
        auto key = toLower(name);
        if (!queued.insert(key).second)
            return;
        if (auto f = vfs.find(key))
            archiveFiles.emplace_back(f, owner);
        else if (owner == kInvalidPlugin)
            spdlog::debug("INI archive {} not found", name);
    };
    // Archives an earlier build added to the INI list load as their plugin's archives (below), as
    // they did before: the baseline is the load order without this app's changes.
    size_t restored = 0;
    for (const auto& a : session.install.iniArchives()) {
        if (session.registeredArchives.count(toLower(a))) {
            ++restored;
            continue;
        }
        queue(a, kInvalidPlugin);
    }
    session.restoredArchives = restored;
    spdlog::info("{} archives an earlier build added to the INI list load as their plugin's ({} listed as added)",
                 restored, session.registeredArchives.size());
    for (auto pi : session.loadOrder)
        for (const auto& a : pluginArchives(session, session.plugins[pi]))
            queue(a, pi);

    // Record every "<plugin> - *.ba2" next to each plugin (loaded or not).
    for (auto& p : session.plugins)
        p.archives.clear();
    for (const auto* f : vfs.rootFiles()) {
        if (!iendsWith(f->relativePath, ".ba2"))
            continue;
        // "<plugin> - <suffix>.ba2"; the plugin name itself may contain " - " (FOLIP - New LODs).
        for (size_t sep = f->relativePath.find(" - "); sep != std::string::npos;
             sep = f->relativePath.find(" - ", sep + 1)) {
            std::string base = f->relativePath.substr(0, sep);
            for (const char* ext : {".esp", ".esm", ".esl"})
                if (auto p = session.findPlugin(base + ext))
                    p->archives.push_back(f->relativePath);
        }
    }

    idx.archives.resize(archiveFiles.size());
    std::atomic<size_t> opened{0};
    parallelFor(
        archiveFiles.size(),
        [&](size_t i) {
            auto& info = idx.archives[i];
            const auto* f = archiveFiles[i].first;
            info.name = f->relativePath;
            info.modName = modOf(*f);
            info.owner = archiveFiles[i].second;
            info.loadSequence = static_cast<uint32_t>(i);
            try {
                info.archive = Ba2Archive::open(vfs.winnerPath(*f));
            } catch (const std::exception& e) {
                spdlog::error("Cannot read archive {}: {}", info.name, e.what());
            }
            progress.progress(++opened, archiveFiles.size(), info.name);
        },
        progress, options.threads);

    // 2. Archive contents in load order (later archives win).
    for (uint32_t a = 0; a < idx.archives.size(); ++a) {
        const auto& info = idx.archives[a];
        if (!info.archive || !info.archive->hasNames())
            continue; // without a name table: matched by hash below
        uint32_t mod = idx.strings.intern(info.modName);
        const auto& entries = info.archive->entries();
        for (uint32_t e = 0; e < entries.size(); ++e) {
            AssetSource s;
            s.archive = a;
            s.entry = e;
            s.mod = mod;
            s.priority = a;
            s.size = entries[e].size();
            idx.getOrAdd(entries[e].path).sources.push_back(s);
        }
    }

    // 3. Loose files override every archive.
    const uint32_t looseBase = 1'000'000;
    // Loose copies an earlier export wrote to keep archive winners: each is read to tell the export's own copy
    // (same content) from a file a mod put there since. Thousands of files, mostly textures: read in parallel.
    std::set<std::pair<uint32_t, uint32_t>> ownCopies; // (file, slot)
    if (!session.archiveWinnerCopies.empty()) {
        std::vector<std::pair<uint32_t, uint32_t>> candidates;
        std::vector<uint64_t> expected;
        for (uint32_t fi = 0; fi < vfs.files().size(); ++fi) {
            const auto& f = vfs.files()[fi];
            if (f.relativePath.find('\\') == std::string::npos)
                continue;
            const auto copy = session.archiveWinnerCopies.find(normalizeAssetPath(f.relativePath));
            if (copy == session.archiveWinnerCopies.end())
                continue;
            for (uint32_t slot = 0; slot < f.sources.size(); ++slot) {
                candidates.emplace_back(fi, slot);
                expected.push_back(copy->second);
            }
        }
        std::vector<uint8_t> same(candidates.size(), 0);
        parallelFor(candidates.size(), [&](size_t i) {
            const auto& f = vfs.files()[candidates[i].first];
            std::ifstream in(vfs.physicalPath(f, candidates[i].second), std::ios::binary | std::ios::ate);
            if (!in)
                return;
            const auto size = static_cast<size_t>(in.tellg());
            std::vector<char> bytes(size);
            in.seekg(0);
            if (size && !in.read(bytes.data(), static_cast<std::streamsize>(size)))
                return;
            same[i] = fnv1a64(bytes.data(), bytes.size()) == expected[i];
        });
        for (size_t i = 0; i < candidates.size(); ++i)
            if (same[i])
                ownCopies.insert(candidates[i]);
    }
    for (uint32_t fi = 0; fi < vfs.files().size(); ++fi) {
        const auto& f = vfs.files()[fi];
        if (f.relativePath.find('\\') == std::string::npos && !isDataRootToolConfig(f.relativePath))
            continue; // Data root: plugins, archives, ini files (tool configs naming records are kept)
        std::string key = normalizeAssetPath(f.relativePath);
        if (istartsWith(key, "fomod\\"))
            continue;
        // A loose copy an earlier export wrote to keep an archive winner is not a source: the archive is.
        std::vector<uint32_t> slots;
        for (uint32_t slot = 0; slot < f.sources.size(); ++slot)
            if (!ownCopies.count({fi, slot}))
                slots.push_back(slot);
        if (slots.empty())
            continue; // only our copy: the archive version is the source
        auto& entry = idx.getOrAdd(key);
        for (uint32_t slot : slots) {
            AssetSource s;
            s.archive = kLooseFile;
            s.entry = fi;
            s.slot = slot;
            uint32_t root = f.sources[slot];
            auto vit = session.install.vortexOwners.find(key);
            s.mod = idx.strings.intern(vit != session.install.vortexOwners.end() ? vit->second : vfs.roots()[root].name);
            s.priority = looseBase + root;
            s.size = f.sizes[slot];
            entry.sources.push_back(s);
        }
    }
    // Archives written without a name table (Archive2 -nostrings): the game finds each file by its
    // hashes, so each one is the path of any other archive or loose file with the same hashes; a
    // file that no other source names keeps the name xEdit shows ("<dir hash>\<name hash>.<ext>").
    {
        std::unordered_map<uint64_t, std::vector<uint32_t>> byHash; // dir and name hash -> entries
        bool any = false;
        for (const auto& info : idx.archives)
            any |= info.archive && !info.archive->hasNames();
        if (any)
            for (uint32_t i = 0; i < idx.entries.size(); ++i) {
                const auto h = ba2Hash(idx.path(idx.entries[i]));
                byHash[(static_cast<uint64_t>(h.dirHash) << 32) | h.nameHash].push_back(i);
            }
        size_t matched = 0, unmatched = 0;
        for (uint32_t a = 0; a < idx.archives.size(); ++a) {
            const auto& info = idx.archives[a];
            if (!info.archive || info.archive->hasNames())
                continue;
            uint32_t mod = idx.strings.intern(info.modName);
            const auto& entries = info.archive->entries();
            for (uint32_t e = 0; e < entries.size(); ++e) {
                const auto& en = entries[e];
                std::string path;
                if (auto it = byHash.find((static_cast<uint64_t>(en.dirHash) << 32) | en.nameHash); it != byHash.end())
                    for (uint32_t i : it->second)
                        if (ba2Hash(idx.path(idx.entries[i])).extension == en.extension) {
                            path = idx.path(idx.entries[i]);
                            break;
                        }
                (path.empty() ? unmatched : matched)++;
                if (path.empty())
                    path = unnamedBa2Path(en);
                AssetSource src;
                src.archive = a;
                src.entry = e;
                src.mod = mod;
                src.priority = a;
                src.size = en.size();
                idx.getOrAdd(path).sources.push_back(src);
            }
            spdlog::info("Archive {} has no name table: {} files matched by hash, {} named by hash only", info.name,
                         matched, unmatched);
            matched = unmatched = 0;
        }
    }
    for (auto& e : idx.entries)
        std::stable_sort(e.sources.begin(), e.sources.end(),
                         [](const AssetSource& a, const AssetSource& b) { return a.priority < b.priority; });

    spdlog::info("Assets: {} unique files, {} archives, {} loose files, {} conflicting", idx.entries.size(),
                 idx.archives.size(), idx.looseFileCount(), idx.conflictCount());

    // 4. Files that refer to plugins by name, classified by what they are and how they use the name.
    ReferenceScanOptions refs;
    refs.scripts = options.scanScriptsForPluginNames;
    refs.configs = options.scanConfigsForPluginNames;
    refs.threads = options.threads;
    ReferenceScanner::scan(session, refs, progress);
    session.assetsScanned = true;
}

} // namespace fo4mx
