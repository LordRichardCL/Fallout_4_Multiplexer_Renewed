#include "engine/PluginScanner.hpp"
#include "engine/Redirection.hpp"

#include "engine/BuildCache.hpp"
#include "engine/EarlierBuilds.hpp"
#include "engine/MediumPlugins.hpp"
#include "engine/ParallelFor.hpp"
#include "engine/SlotUsage.hpp"
#include "esp/PluginFile.hpp"
#include "util/Compression.hpp"
#include "util/Text.hpp"

#include <algorithm>
#include <thread>
#include <chrono>
#include <cstdio>
#include <unordered_set>

#include <spdlog/spdlog.h>

namespace fo4mx {

namespace {

bool isPluginFile(std::string_view name)
{
    return iendsWith(name, ".esp") || iendsWith(name, ".esm") || iendsWith(name, ".esl");
}

PluginKind classify(const PluginInfo& p)
{
    bool light = p.header.isLightFlagged();
    if (iendsWith(p.name, ".esl"))
        return PluginKind::ESL;
    if (iendsWith(p.name, ".esm"))
        return light ? PluginKind::LightESM : PluginKind::ESM;
    return light ? PluginKind::LightESP : PluginKind::ESP;
}

// Cheap EDID extraction: uncompressed records almost always start with EDID.
std::string editorIdAt(std::span<const uint8_t> d)
{
    if (d.size() >= 6 && loadLE<uint32_t>(d.data()) == sig::EDID.value) {
        uint16_t len = loadLE<uint16_t>(d.data() + 4);
        if (6u + len <= d.size()) {
            BinaryReader r(d.data() + 6, len);
            return r.readZString();
        }
    }
    return {};
}

// The Editor ID (always the first subrecord when present). For compressed records only the start
// of the stream is inflated, so this stays cheap for large records of any type.
std::string quickEditorId(const RecordLocation& loc)
{
    try {
        if (!loc.header.compressed())
            return editorIdAt(loc.rawData);
        if (loc.rawData.size() < 4)
            return {};
        const size_t full = loadLE<uint32_t>(loc.rawData.data());
        const auto stream = std::span<const uint8_t>(loc.rawData).subspan(4);
        auto head = zlibInflatePrefix(stream, std::min<size_t>(full, 6));
        if (head.size() < 6 || loadLE<uint32_t>(head.data()) != sig::EDID.value)
            return {};
        size_t need = std::min<size_t>(full, 6u + loadLE<uint16_t>(head.data() + 4));
        return editorIdAt(zlibInflatePrefix(stream, need));
    } catch (const std::exception&) {
    }
    return {};
}

} // namespace

bool PluginScanner::switchedOffInList(const PluginInfo& p)
{
    return p.listed && !p.active && !p.generated && !p.ghosted && !p.implicit && !p.reactivated && p.error.empty();
}

std::vector<std::string> PluginScanner::switchedOffPlugins(const Session& session)
{
    std::vector<std::string> names;
    for (PluginIndex li : session.listOrder) {
        const auto& p = session.plugins[li];
        if (p.includedOff || (switchedOffInList(p) &&
                              std::none_of(session.install.config.keepSwitchedOff.begin(),
                                           session.install.config.keepSwitchedOff.end(),
                                           [&](const std::string& n) { return iequals(n, p.name); })))
            names.push_back(p.name);
    }
    return names;
}

std::vector<std::string> PluginScanner::compiledAndSwitchedOff(const Session& session)
{
    std::vector<std::string> names;
    for (PluginIndex li : session.listOrder) {
        const auto& p = session.plugins[li];
        if (p.reactivated || (!p.active && !p.generated && p.error.empty() && session.reactivate.count(p.key)))
            names.push_back(p.name);
    }
    return names;
}

void PluginScanner::discoverPlugins(Session& session, ProgressSink& progress)
{
    progress.stage("Discovering plugins");
    session.plugins.clear();
    session.loadOrder.clear();

    // Plugin files visible in the virtual Data folder. A ghosted plugin ("Example.esp.ghost", the
    // name tools use to hide a plugin from the game) is the plugin "Example.esp", not loaded by the
    // game: it is still seen, so a build that compiled it keeps it as a source.
    std::unordered_map<std::string, const VirtualFileSystem::File*> files;
    std::unordered_map<std::string, const VirtualFileSystem::File*> ghosts;
    for (const auto* f : session.vfs.rootFiles()) {
        const auto& rel = f->relativePath;
        if (isPluginFile(rel))
            files[toLower(rel)] = f;
        else if (iendsWith(rel, kGhostSuffix) && isPluginFile(std::string_view(rel).substr(0, rel.size() - kGhostSuffix.size())))
            ghosts[toLower(rel.substr(0, rel.size() - kGhostSuffix.size()))] = f;
    }
    std::unordered_set<std::string> ghosted;
    for (const auto& [key, f] : ghosts) {
        if (files.count(key)) {
            spdlog::warn("{} exists both as a plugin and ghosted; the ghosted copy is ignored", f->relativePath);
            continue;
        }
        files[key] = f;
        ghosted.insert(key);
    }

    std::unordered_set<std::string> ccSet;
    for (const auto& c : session.install.creationClub)
        ccSet.insert(toLower(c));

    std::vector<std::string> order;
    std::unordered_map<std::string, PluginListEntry> entries;
    for (const auto& e : session.install.plugins) {
        auto key = toLower(e.name);
        if (!files.count(key)) {
            if (e.active && !e.implicit)
                spdlog::warn("{} is enabled in the load order but not present in Data", e.name);
            continue;
        }
        if (entries.emplace(key, e).second)
            order.push_back(key);
    }
    // Plugins present in Data but not listed anywhere are inactive.
    std::vector<std::string> unlisted;
    for (const auto& [key, f] : files)
        if (!entries.count(key))
            unlisted.push_back(key);
    std::sort(unlisted.begin(), unlisted.end());
    for (const auto& key : unlisted) {
        entries[key] = PluginListEntry{files[key]->relativePath, false, false};
        order.push_back(key);
    }

    std::vector<const VirtualFileSystem::File*> fileOf;
    for (const auto& key : order) {
        const auto* f = files[key];
        fileOf.push_back(f);
        PluginInfo info;
        info.ghosted = ghosted.count(key) != 0;
        info.name = info.ghosted ? f->relativePath.substr(0, f->relativePath.size() - kGhostSuffix.size())
                                 : f->relativePath;
        info.path = session.vfs.winnerPath(*f);
        info.sourceMod = session.vfs.winnerName(*f);
        info.fileSize = f->sizes.back();
        info.modified = f->mtimes.back();
        info.active = entries[key].active && !info.ghosted; // the game cannot load a ghosted file
        if (info.ghosted)
            spdlog::info("{} is ghosted ({}): not loaded by the game", info.name, f->relativePath);
        info.implicit = entries[key].implicit;
        info.listed = std::any_of(session.install.plugins.begin(), session.install.plugins.end(),
                                  [&](const PluginListEntry& e) { return toLower(e.name) == key; });
        info.baseGame = isBaseGamePlugin(info.name);
        info.creationClub = ccSet.count(key) != 0;
        auto vit = session.install.vortexOwners.find(key);
        if (vit != session.install.vortexOwners.end())
            info.sourceMod = vit->second;
        session.addPlugin(std::move(info));
    }

    // Headers (parallel, they are small).
    parallelFor(session.plugins.size(), [&](size_t i) {
        auto& p = session.plugins[i];
        try {
            p.header = readPluginHeader(p.path);
            p.kind = classify(p);
        } catch (const std::exception& e) {
            p.error = e.what();
            p.active = false;
        }
    });

    // This app's own files: Dummy plugins and patches are outputs, never sources. An archive
    // loader stands in for a compiled plugin, so the original underneath it is read instead.
    // A redirected copy (Master Redirection) stands in for a plugin that stays: the original underneath is
    // read instead, and put back where it loaded before the copy moved it after the outputs.
    std::vector<std::pair<PluginIndex, std::string>> restore; // (plugin, the plugin it loaded after)
    for (auto& p : session.plugins) {
        if (!p.error.empty() || p.header.author != kGeneratorAuthor)
            continue;
        const auto* f = fileOf[p.index];
        if (auto after = redirectedAfter(p.header.description)) {
            if (f->sources.size() < 2) { // the original is gone: nothing to read
                p.generated = true;
                p.active = false;
                continue;
            }
            size_t slot = f->sources.size() - 2;
            p.path = session.vfs.physicalPath(*f, slot);
            p.sourceMod = session.vfs.roots()[f->sources[slot]].name;
            p.fileSize = f->sizes[slot];
            p.modified = f->mtimes[slot];
            p.behindRedirect = true;
            restore.push_back({p.index, *after});
            try {
                p.header = readPluginHeader(p.path);
                p.kind = classify(p);
            } catch (const std::exception& e) {
                p.error = e.what();
                p.active = false;
            }
            continue;
        }
        if (p.header.description.rfind(kArchiveLoaderTag, 0) == 0 && f->sources.size() > 1) {
            size_t slot = f->sources.size() - 2;
            p.path = session.vfs.physicalPath(*f, slot);
            p.sourceMod = session.vfs.roots()[f->sources[slot]].name;
            p.fileSize = f->sizes[slot];
            p.modified = f->mtimes[slot];
            p.behindLoader = true;
            try {
                p.header = readPluginHeader(p.path);
                p.kind = classify(p);
            } catch (const std::exception& e) {
                p.error = e.what();
                p.active = false;
            }
            continue;
        }
        p.generated = true;
        p.active = false;
    }
    // Outputs of earlier builds in the load order: the plugins they compiled are still sources.
    earlier::apply(session, session.buildRecords);
    // Plugins the last build compiled are still sources, in their recorded position, unless the user keeps
    // them switched off.
    std::unordered_set<std::string> keepOff;
    for (const auto& name : session.install.config.keepSwitchedOff)
        keepOff.insert(toLower(name));
    const auto sources = session.install.config.sources;
    std::vector<std::string> leftOut;
    for (auto& p : session.plugins)
        if (!p.active && !p.generated && p.error.empty() && session.reactivate.count(p.key)) {
            if (sources == PluginSources::EnabledOnly) {
                leftOut.push_back(p.name);
                continue;
            }
            if (keepOff.count(p.key)) {
                spdlog::info("{} was compiled by an earlier build and is kept switched off (Plugins page)", p.name);
                continue;
            }
            p.active = true;
            p.reactivated = true;
        }
    // On request, the plugins switched off in the list are sources too.
    if (!leftOut.empty())
        spdlog::warn("Enabled plugins only, as asked: {} plugins the last build compiled are switched off and left "
                     "out, so what they hold is missing from this build (a build of all plugins in the load order "
                     "reads them again): {}",
                     leftOut.size(), join(leftOut, ", "));
    if (sources == PluginSources::AllListed) {
        std::vector<std::string> included;
        for (auto& p : session.plugins)
            if (PluginScanner::switchedOffInList(p) && !keepOff.count(p.key)) {
                p.active = true;
                p.includedOff = true;
                included.push_back(p.name);
            }
        if (!included.empty())
            spdlog::info("{} plugins switched off in the load order are included in this build, as asked: {}",
                         included.size(), join(included, ", "));
    }

    // The list as plugins.txt means it, with each redirected plugin back after the one it loaded after.
    session.listOrder.clear();
    for (size_t i = 0; i < session.plugins.size(); ++i)
        session.listOrder.push_back(static_cast<PluginIndex>(i));
    for (const auto& [pi, after] : restore) {
        auto& lo = session.listOrder;
        lo.erase(std::find(lo.begin(), lo.end(), pi));
        if (after.empty()) {
            lo.insert(lo.begin(), pi);
            continue;
        }
        const auto* a = session.findPlugin(after);
        auto at = a ? std::find(lo.begin(), lo.end(), a->index) : lo.end();
        if (at == lo.end()) {
            spdlog::warn("{} was redirected after {}, which is no longer installed: it keeps its place in plugins.txt",
                         session.plugins[pi].name, after);
            lo.push_back(pi);
            continue;
        }
        lo.insert(at + 1, pi);
        spdlog::info("{}: read the original underneath its redirected copy, in its place after {}",
                     session.plugins[pi].name, after);
    }

    // Final load order: implicit plugins first, then masters, then the rest,
    // each group keeping the recorded order (this is what the engine does).
    std::vector<PluginIndex> implicitList, masters, others;
    for (PluginIndex li : session.listOrder) {
        auto& p = session.plugins[li];
        if (!p.active)
            continue;
        if (p.implicit)
            implicitList.push_back(p.index);
        else if (p.isMaster())
            masters.push_back(p.index);
        else
            others.push_back(p.index);
    }
    for (auto* list : {&implicitList, &masters, &others})
        session.loadOrder.insert(session.loadOrder.end(), list->begin(), list->end());

    // Plugins compiled by the last build are switched back on here only to be read as sources: the game does not
    // load them, so they do not count against its limits.
    markMediumPlugins(session);
    int fullIndex = 0, lightIndex = 0, mediumIndex = 0, fullInGame = 0, lightInGame = 0, mediumInGame = 0;
    for (size_t i = 0; i < session.loadOrder.size(); ++i) {
        auto& p = session.plugins[session.loadOrder[i]];
        p.loadOrder = static_cast<int32_t>(i);
        char buf[16];
        if (p.isLight()) {
            std::snprintf(buf, sizeof(buf), "FE %03X", lightIndex++);
            lightInGame += p.reactivated ? 0 : 1;
        } else if (p.medium) {
            std::snprintf(buf, sizeof(buf), "FD %02X", mediumIndex++);
            mediumInGame += p.reactivated ? 0 : 1;
        } else {
            std::snprintf(buf, sizeof(buf), "%02X", fullIndex++);
            fullInGame += p.reactivated ? 0 : 1;
        }
        p.loadOrderHex = buf;
    }
    auto checkLimit = [](const char* kind, int read, int inGame, int limit) {
        if (inGame > limit)
            spdlog::error("Load order has {} {} plugins; Fallout 4 supports at most {}", inGame, kind, limit);
        else if (read > limit)
            spdlog::info("Reading {} {} plugins, {} of them switched off since the last build compiled them; the game "
                         "loads {} (at most {})",
                         read, kind, read - inGame, inGame, limit);
    };
    SlotUsage inGame;
    inGame.full = static_cast<size_t>(fullInGame);
    inGame.medium = static_cast<size_t>(mediumInGame);
    checkLimit("full", fullIndex, fullInGame, static_cast<int>(inGame.fullLimit()));
    checkLimit("light", lightIndex, lightInGame, static_cast<int>(SlotUsage::kLightLimit));
    if (mediumIndex)
        spdlog::info("{} medium plugins share the last full slot ({}, from {})", mediumInGame, kMediumPluginsDll,
                     session.medium.source);
    if (const auto text = mediumWarning(session); !text.empty())
        spdlog::warn("{}", text);

    // Masters.
    for (auto& p : session.plugins) {
        p.masters.clear();
        p.missingMasters.clear();
        for (const auto& m : p.header.masters) {
            const PluginInfo* mp = session.findPlugin(m.name);
            if (!mp) {
                p.masters.push_back(kInvalidPlugin);
                p.missingMasters.push_back(m.name);
                continue;
            }
            p.masters.push_back(mp->index);
            if (p.active && (!mp->active || mp->loadOrder > p.loadOrder))
                p.missingMasters.push_back(m.name + (mp->active ? " (loads after this plugin)" : " (not active)"));
        }
    }
    session.computeMasterClosure();
    spdlog::info("Discovered {} plugins ({} active)", session.plugins.size(), session.loadOrder.size());
}

void PluginScanner::indexRecords(Session& session, const ScanOptions& options, ProgressSink& progress)
{
    progress.stage("Scanning plugins");
    std::vector<std::vector<RecordInstance>> perPlugin(session.loadOrder.size());
    struct PendingCache {
        bool store = false;
        uint64_t sample = 0;
        CachedPluginIndex index;
    };
    std::vector<PendingCache> pending(session.loadOrder.size());
    BuildCache* cache = session.cache;
    std::atomic<size_t> done{0};
    std::atomic<uint64_t> parseNanos{0}, restoreNanos{0};

    parallelFor(
        session.loadOrder.size(),
        [&](size_t pos) {
            auto& p = session.plugins[session.loadOrder[pos]];
            auto& out = perPlugin[pos];
            const auto t0 = std::chrono::steady_clock::now();
            auto elapsed = [&] {
                return static_cast<uint64_t>(
                    std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - t0).count());
            };
            try {
                // Unchanged plugin: restore its record index instead of parsing it.
                uint64_t sample = 0;
                if (cache && p.modified != 0) {
                    sample = sampleFileHash(p.path, p.fileSize);
                    if (auto cached = cache->loadPluginIndex(pathToUtf8(p.path), p.fileSize, p.modified, sample)) {
                        out.reserve(cached->records.size());
                        for (const auto& c : cached->records) {
                            RecordInstance r;
                            r.plugin = p.index;
                            r.signature = c.sig;
                            r.flags = c.flags;
                            r.dataSize = c.dataSize;
                            r.rawFormId = c.rawFormId;
                            r.offset = c.offset;
                            r.hash = c.hash;
                            r.loadPos = p.loadOrder;
                            r.placement = c.placement;
                            r.persistent = c.persistent;
                            r.parentRaw = c.parentRaw;
                            r.versionControl1 = c.versionControl1;
                            r.versionControl2 = c.versionControl2;
                            r.key = session.resolve(p, c.rawFormId);
                            if (!c.editorId.empty())
                                r.editorId = session.strings.intern(c.editorId);
                            ++p.recordCount;
                            ++p.typeCounts[c.sig];
                            if (c.flags & RecordFlags::Deleted)
                                ++p.deletedCount;
                            out.push_back(r);
                        }
                        p.fileHash = cached->fileHash;
                        p.fromCache = true;
                        p.scanned = true;
                        restoreNanos += elapsed();
                        size_t n = ++done;
                        progress.progress(n, session.loadOrder.size(), p.name);
                        return;
                    }
                }
                auto file = PluginFile::load(p.path);
                p.header = file.header();
                p.fileHash = fnv1a64(file.bytes().data(), file.bytes().size());
                auto& pc = pending[pos];
                pc.store = cache && p.modified != 0;
                pc.sample = sample;
                pc.index.fileHash = p.fileHash;
                file.forEachRecord([&](const RecordLocation& loc) {
                    if ((p.recordCount & 0xFFFF) == 0 && progress.cancelled())
                        return false;
                    RecordInstance r;
                    r.plugin = p.index;
                    r.signature = loc.header.signature;
                    r.flags = loc.header.flags;
                    r.dataSize = loc.header.dataSize;
                    r.rawFormId = loc.header.formId;
                    r.offset = loc.offset;
                    r.loadPos = p.loadOrder;
                    r.key = session.resolve(p, loc.header.formId);
                    const auto placement = loc.placement();
                    r.placement = static_cast<uint8_t>(placement.kind);
                    r.persistent = placement.persistent;
                    r.parentRaw = placement.parent;
                    r.versionControl1 = loc.header.versionControl1;
                    r.versionControl2 = loc.header.versionControl2;
                    uint32_t flagsForHash = loc.header.flags & ~RecordFlags::Compressed;
                    r.hash = fnv1a64(loc.rawData.data(), loc.rawData.size(), 0xcbf29ce484222325ULL ^ flagsForHash);
                    auto edid = quickEditorId(loc);
                    if (!edid.empty())
                        r.editorId = session.strings.intern(edid);
                    ++p.recordCount;
                    ++p.typeCounts[loc.header.signature];
                    if (loc.header.deleted())
                        ++p.deletedCount;
                    out.push_back(r);
                    if (pc.store)
                        pc.index.records.push_back({r.signature, r.flags, r.dataSize, r.rawFormId, r.offset, r.hash, edid,
                                                    r.placement, r.persistent, r.parentRaw, r.versionControl1,
                                                    r.versionControl2});
                    return true;
                });
                p.scanned = true;
                parseNanos += elapsed();
            } catch (const std::exception& e) {
                p.error = e.what();
                spdlog::error("Failed to scan {}: {}", p.name, e.what());
            }
            size_t n = ++done;
            progress.progress(n, session.loadOrder.size(), p.name);
        },
        progress, options.threads);

    if (cache) {
        cache->begin();
        // Encoded and compressed on every thread (the store itself is serialised by the cache).
        parallelFor(
            pending.size(),
            [&](size_t pos) {
                const auto& pc = pending[pos];
                const auto& p = session.plugins[session.loadOrder[pos]];
                if (pc.store && p.scanned)
                    cache->storePluginIndex(pathToUtf8(p.path), p.fileSize, p.modified, pc.sample, pc.index);
            },
            nullProgress(), options.threads);
        cache->commit();
        const unsigned workers = options.threads ? options.threads : std::max(1u, std::thread::hardware_concurrency());
        logCacheUse("Plugin index cache", "plugins", cache->plugins, parseNanos.load(),
                    restoreNanos.load() / 1e9 / workers, options.threads);
    }

    size_t total = 0;
    for (const auto& v : perPlugin)
        total += v.size();
    session.records.clear();
    session.records.reserve(total);
    for (auto& v : perPlugin) {
        session.records.insert(session.records.end(), v.begin(), v.end());
        std::vector<RecordInstance>().swap(v);
    }

    progress.stage("Building override chains");
    // By FormKey, then load order. Sorting small (key, position) entries and moving each record once is much
    // cheaper than sorting the records themselves (a million of them on a real load order).
    {
        struct Entry {
            uint64_t key;
            int32_t loadPos;
            uint32_t index;
        };
        std::vector<Entry> order(session.records.size());
        for (uint32_t i = 0; i < order.size(); ++i)
            order[i] = {session.records[i].key.packed(), session.records[i].loadPos, i};
        std::sort(order.begin(), order.end(), [](const Entry& a, const Entry& b) {
            return a.key != b.key ? a.key < b.key : a.loadPos < b.loadPos;
        });
        std::vector<RecordInstance> sorted;
        sorted.reserve(order.size());
        for (const auto& e : order)
            sorted.push_back(std::move(session.records[e.index]));
        session.records.swap(sorted);
    }

    // The game ignores an override whose record type differs from the first definition: it keeps
    // the record it already has. Drop such overrides so every later stage sees what the game loads.
    session.typeMismatches.clear();
    {
        size_t w = 0;
        for (size_t i = 0; i < session.records.size();) {
            size_t j = i + 1;
            while (j < session.records.size() && session.records[j].key == session.records[i].key)
                ++j;
            const RecordInstance first = session.records[i];
            for (size_t k = i; k < j; ++k) {
                const auto& r = session.records[k];
                if (k != i && r.signature != first.signature) {
                    session.typeMismatches.push_back(
                        {r.key, r.plugin, r.signature, first.plugin, first.signature, r.editorId});
                    continue;
                }
                session.records[w++] = r;
            }
            i = j;
        }
        session.records.resize(w);
        if (!session.typeMismatches.empty())
            spdlog::warn("{} overrides of another record type ignored, as the game does",
                         session.typeMismatches.size());
    }

    session.groups.clear();
    for (uint32_t i = 0; i < session.records.size();) {
        uint32_t j = i + 1;
        while (j < session.records.size() && session.records[j].key == session.records[i].key)
            ++j;
        session.groups.push_back({i, j});
        // Classify each instance as new / override / injected.
        const auto& first = session.records[i];
        bool definedByOrigin = first.plugin == first.key.origin;
        for (uint32_t k = i; k < j; ++k) {
            auto& p = session.plugins[session.records[k].plugin];
            if (session.records[k].plugin == session.records[k].key.origin)
                ++p.newRecords;
            else if (!definedByOrigin && k == i)
                ++p.injected;
            else
                ++p.overrides;
        }
        i = j;
    }
    session.scanned = true;
    spdlog::info("Indexed {} records in {} plugins ({} unique forms)", session.records.size(), session.loadOrder.size(),
                 session.groups.size());
}

void PluginScanner::scan(Session& session, const ScanOptions& options, ProgressSink& progress)
{
    discoverPlugins(session, progress);
    indexRecords(session, options, progress);
}

} // namespace fo4mx
