#include "engine/AssetTracer.hpp"

#include "assets/AssetPreview.hpp"
#include "engine/BuildCache.hpp"
#include "util/Binary.hpp"
#include "util/Text.hpp"

#include <chrono>
#include <filesystem>
#include <map>
#include <set>
#include <unordered_map>

#include <spdlog/spdlog.h>

namespace fo4mx {

namespace {

std::string underRoot(const std::string& value, const char* root)
{
    std::string p = normalizeAssetPath(value);
    if (p.empty())
        return p;
    // Some records carry absolute build paths ("c:\projects\...\data\meshes\..."); the engine
    // resolves them from the part after "data\".
    if (auto pos = p.rfind("data\\"); pos != std::string::npos && p.find(':') != std::string::npos)
        p = p.substr(pos + 5);
    return istartsWith(p, root) ? p : std::string(root) + p;
}

struct Child {
    std::string path;
    std::string role;
};

bool hasContents(const std::string& path)
{
    return iendsWith(path, ".nif") || iendsWith(path, ".bgsm") || iendsWith(path, ".bgem");
}

// A mesh's or material's list in the build cache: count, then role (0 material, 1 texture) and path of each.
std::vector<uint8_t> encodeChildren(const std::vector<Child>& list)
{
    BinaryWriter w;
    w.write<uint32_t>(static_cast<uint32_t>(list.size()));
    for (const auto& c : list) {
        w.write<uint8_t>(c.role == "Material" ? 0 : 1);
        w.write<uint32_t>(static_cast<uint32_t>(c.path.size()));
        w.writeBytes(c.path.data(), c.path.size());
    }
    return w.take();
}

std::optional<std::vector<Child>> decodeChildren(std::span<const uint8_t> blob)
{
    try {
        BinaryReader r(blob);
        std::vector<Child> out(r.read<uint32_t>());
        for (auto& c : out) {
            const uint8_t role = r.read<uint8_t>();
            if (role > 1)
                return std::nullopt;
            c.role = role == 0 ? "Material" : "Texture";
            auto bytes = r.readBytes(r.read<uint32_t>());
            c.path.assign(reinterpret_cast<const char*>(bytes.data()), bytes.size());
        }
        if (!r.atEnd())
            return std::nullopt;
        return out;
    } catch (const std::exception&) {
        return std::nullopt;
    }
}

} // namespace

AssetTrace AssetTracer::trace(Session& session, const CompiledOutput& compiled, bool followMeshes, ProgressSink& progress)
{
    progress.stage("Tracing assets");
    AssetTrace out;
    std::set<std::string> compiledNames;
    for (auto pi : compiled.compiledPlugins)
        compiledNames.insert(session.plugins[pi].key);

    std::unordered_map<std::string, std::vector<Child>> children; // parsed meshes/materials
    std::set<std::string> unreadable; // could not be read this time (in use, say): not kept in the build cache

    auto locate = [&](TracedAsset& a) {
        const AssetEntry* e = session.assets.find(a.path);
        // Sound descriptors name .wav files; the game ships them as .xwm or .fuz.
        if (!e && iendsWith(a.path, ".wav"))
            for (const char* ext : {".xwm", ".fuz"})
                if ((e = session.assets.find(a.path.substr(0, a.path.size() - 4) + ext)))
                    break;
        a.found = e != nullptr;
        if (!e)
            return;
        const auto& w = e->winner();
        a.mod = session.assets.modName(w);
        a.loose = w.archive == kLooseFile;
        if (a.loose) {
            a.physical = pathToUtf8(session.vfs.physicalPath(session.vfs.files()[w.entry], w.slot));
        } else {
            const auto& ar = session.assets.archives[w.archive];
            a.archive = ar.name;
            a.physical = ar.archive ? pathToUtf8(ar.archive->path()) : ar.name;
            if (ar.owner != kInvalidPlugin) {
                a.archiveOwner = session.plugins[ar.owner].name;
                a.needsRegistration = compiledNames.count(session.plugins[ar.owner].key) != 0 &&
                                      !compiled.hasArchiveLoader(ar.owner);
            }
        }
    };

    auto childrenOf = [&](const std::string& path) -> const std::vector<Child>& {
        auto it = children.find(path);
        if (it != children.end())
            return it->second;
        std::vector<Child> list;
        try {
            if (iendsWith(path, ".nif")) {
                auto bytes = session.readAsset(path, 4 * 1024 * 1024);
                if (auto m = preview::readNifInfo(bytes)) {
                    for (const auto& s : m->strings) {
                        if (iendsWith(s, ".bgsm") || iendsWith(s, ".bgem"))
                            list.push_back({underRoot(s, "materials\\"), "Material"});
                        else if (iendsWith(s, ".dds"))
                            list.push_back({underRoot(s, "textures\\"), "Texture"});
                    }
                    // Texture sets in the mesh itself (shapes without a material file).
                    for (const auto& t : m->embeddedTextures)
                        if (iendsWith(t, ".dds"))
                            list.push_back({underRoot(t, "textures\\"), "Texture"});
                }
            } else if (iendsWith(path, ".bgsm") || iendsWith(path, ".bgem")) {
                auto bytes = session.readAsset(path);
                if (auto m = preview::readMaterialInfo(bytes))
                    for (const auto& t : m->textures)
                        if (iendsWith(t, ".dds"))
                            list.push_back({underRoot(t, "textures\\"), "Texture"});
            }
        } catch (const std::exception& e) {
            spdlog::debug("Cannot inspect {}: {}", path, e.what());
            unreadable.insert(path);
        }
        return children.emplace(path, std::move(list)).first->second;
    };

    // The game path a field names, when the field names an asset.
    auto assetOf = [&](const EmittedRecord& rec, const NormSub& s, std::string& role) -> std::string {
        const AssetRole assetRole = session.defs.assetRole(rec.sig, s.sig);
        if (assetRole == AssetRole::None || !s.refs.empty() || s.bytes.empty() || s.bytes.back() != 0)
            return {};
        const char* root = assetRoot(assetRole);
        std::string path = underRoot(std::string(reinterpret_cast<const char*>(s.bytes.data())), root);
        if (path.size() <= std::string(root).size())
            return {};
        role = assetRoleName(assetRole);
        return path;
    };

    // What meshes and materials name inside them, from the build cache where the file they are read from (the
    // loose file or the archive, by path, size and date) is unchanged: reading them (out of archives, mostly) is
    // most of the trace's time on a large load order.
    std::unordered_map<uint32_t, std::string> archiveStamps;
    auto stamp = [](const std::filesystem::path& file) {
        std::error_code ec;
        const auto size = std::filesystem::file_size(file, ec);
        const auto time = std::filesystem::last_write_time(file, ec);
        return pathToUtf8(file) + "|" + std::to_string(ec ? 0 : size) + "|" +
               std::to_string(ec ? 0 : static_cast<long long>(time.time_since_epoch().count()));
    };
    auto contentsKey = [&](const std::string& path) -> uint64_t {
        const AssetEntry* e = session.assets.find(path);
        if (!e)
            return 0;
        const auto& w = e->winner();
        std::string sig = path + "\n";
        if (w.archive == kLooseFile) {
            sig += stamp(session.vfs.physicalPath(session.vfs.files()[w.entry], w.slot));
        } else {
            auto it = archiveStamps.find(w.archive);
            if (it == archiveStamps.end()) {
                const auto& ar = session.assets.archives[w.archive];
                it = archiveStamps.emplace(w.archive, ar.archive ? stamp(ar.archive->path()) : ar.name).first;
            }
            sig += it->second + "|" + std::to_string(w.entry) + "|" + std::to_string(w.size);
        }
        const uint64_t k = fnv1a64(sig.data(), sig.size());
        return k ? k : 1;
    };
    std::vector<uint64_t> storeKeys;
    std::vector<std::vector<uint8_t>> storeBlobs;
    size_t reused = 0, read = 0;
    double restoreSeconds = 0;
    const auto readStarted = std::chrono::steady_clock::now();
    auto prime = [&](const std::set<std::string>& paths) {
        std::vector<std::string> list;
        std::vector<uint64_t> keys;
        for (const auto& p : paths)
            if (!children.count(p)) {
                list.push_back(p);
                keys.push_back(session.cache ? contentsKey(p) : 0);
            }
        std::vector<std::optional<std::vector<uint8_t>>> got(list.size());
        if (session.cache) {
            const auto t0 = std::chrono::steady_clock::now();
            got = session.cache->getMany("assets", keys);
            restoreSeconds += std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        }
        for (size_t i = 0; i < list.size(); ++i) {
            if (got[i]) {
                if (auto decoded = decodeChildren(*got[i])) {
                    children.emplace(list[i], std::move(*decoded));
                    reused++;
                    if (session.cache)
                        session.cache->assets.hits++;
                    continue;
                }
                if (session.cache)
                    session.cache->assets.unreadable++;
            }
            const auto& found = childrenOf(list[i]);
            read++;
            if (session.cache && keys[i]) {
                session.cache->assets.misses++;
                if (unreadable.count(list[i]))
                    continue;
                storeKeys.push_back(keys[i]);
                storeBlobs.push_back(encodeChildren(found));
            }
        }
    };
    if (followMeshes) {
        std::set<std::string> direct;
        for (const auto& rec : compiled.records) {
            auto visit = [&](const NormSub& s) {
                std::string role;
                if (auto path = assetOf(rec, s, role); hasContents(path))
                    direct.insert(std::move(path));
            };
            for (const auto& f : rec.fields.fields) {
                for (const auto& s : f.subs)
                    visit(s);
                for (const auto& item : f.items)
                    for (const auto& s : item.subs)
                        visit(s);
            }
        }
        prime(direct);
        std::set<std::string> materials; // named inside meshes
        for (const auto& p : direct)
            for (const auto& c : children[p])
                if (c.role == "Material")
                    materials.insert(c.path);
        prime(materials);
        if (session.cache && !storeKeys.empty())
            session.cache->putMany("assets", storeKeys, storeBlobs);
        spdlog::info("Asset trace: contents of {} meshes and materials reused from the build cache, {} read{} "
                     "({:.1f} s, restoring {:.1f} s)",
                     reused, read, session.cache ? std::string() : std::string(" (no build cache)"),
                     std::chrono::duration<double>(std::chrono::steady_clock::now() - readStarted).count(),
                     restoreSeconds);
    }

    for (uint32_t ri = 0; ri < compiled.records.size(); ++ri) {
        const auto& rec = compiled.records[ri];
        std::set<std::string> seen;
        bool any = false;
        auto add = [&](const std::string& path, const std::string& role, const std::string& via, bool direct) {
            if (path.empty() || !seen.insert(path).second)
                return;
            TracedAsset a;
            a.record = ri;
            a.path = path;
            a.role = role;
            a.via = via;
            locate(a);
            if (!a.found && direct)
                out.missing++;
            if (a.needsRegistration)
                out.viaRegisteredArchives++;
            out.assets.push_back(std::move(a));
            any = true;
        };
        auto visitSub = [&](const NormSub& s) {
            std::string role;
            const std::string path = assetOf(rec, s, role);
            if (path.empty())
                return;
            add(path, role, {}, true);
            if (!followMeshes)
                return;
            for (const auto& c : childrenOf(path)) {
                add(c.path, c.role, path, false);
                if (c.role == "Material")
                    for (const auto& t : childrenOf(c.path))
                        add(t.path, t.role, c.path, false);
            }
        };
        for (const auto& f : rec.fields.fields) {
            for (const auto& s : f.subs)
                visitSub(s);
            for (const auto& item : f.items)
                for (const auto& s : item.subs)
                    visitSub(s);
        }
        if (any)
            out.records++;
        if ((ri & 0x3FF) == 0)
            progress.progress(ri, compiled.records.size(), "assets");
    }
    spdlog::info("Asset trace: {} assets referenced by {} compiled records, {} missing, {} served by archives of "
                 "compiled plugins",
                 out.assets.size(), out.records, out.missing, out.viaRegisteredArchives);
    return out;
}

} // namespace fo4mx
