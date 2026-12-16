#include "engine/BuildCache.hpp"

#include "util/Text.hpp"

#include <algorithm>
#include <cstdio>
#include <thread>

#include <spdlog/spdlog.h>

// The store: SQLite tables of encoded entries, with a version per component. What an entry holds is encoded in
// CacheCodec.cpp; changing how this file stores or finds entries (the tables, their keys) needs the formats in
// CacheVersions.cpp raised, since this file is not in the components' code fingerprints.

namespace fo4mx {

namespace {

const char* kCacheSchema = R"SQL(
CREATE TABLE IF NOT EXISTS Info (key TEXT PRIMARY KEY, value TEXT);
CREATE TABLE IF NOT EXISTS PluginIndex (path TEXT PRIMARY KEY, size INTEGER, modified INTEGER, sample INTEGER, data BLOB);
CREATE TABLE IF NOT EXISTS conflicts (key INTEGER PRIMARY KEY, data BLOB);
CREATE TABLE IF NOT EXISTS merges (key INTEGER PRIMARY KEY, data BLOB);
CREATE TABLE IF NOT EXISTS edges (key INTEGER PRIMARY KEY, data BLOB);
)SQL";

} // namespace

BuildCache::BuildCache(const std::filesystem::path& file, const CacheVersions& versions)
{
    db_.open(file);
    // A larger page cache (128 MB): the tables hold millions of rows on a large load order.
    db_.exec("PRAGMA cache_size=-131072");
    db_.exec(kCacheSchema);
    // One transaction: a component is emptied and stamped with its new version together, so an interrupted
    // run never leaves old entries under a new version (or new entries under the old one).
    db_.begin();
    // Caches written before components had versions: one number for everything, kept since by clearing the
    // whole cache on every app update. Nothing in them is known to match today's code.
    const bool legacy = db_.scalar("SELECT COUNT(*) FROM Info WHERE key = 'version'").value_or(0) > 0;
    const std::pair<const char*, const std::string*> parts[] = {{"PluginIndex", &versions.pluginIndex},
                                                               {"edges", &versions.edges},
                                                               {"conflicts", &versions.conflicts},
                                                               {"merges", &versions.merges}};
    const char* names[] = {"plugin index", "references", "conflicts", "merges"};
    for (size_t i = 0; i < std::size(parts); ++i) {
        const auto& [table, version] = parts[i];
        ComponentState st;
        st.name = names[i];
        st.table = table;
        std::string stored;
        {
            auto q = db_.prepare("SELECT value FROM Info WHERE key = ?");
            q.bind(1, std::string("component:") + table);
            if (q.step())
                stored = q.columnText(0);
        }
        if (legacy || stored != *version) {
            st.reset = true;
            st.reason = legacy           ? "cache written before components had versions"
                        : stored.empty() ? "no version stored"
                                         : "the code or format that writes it changed (" + stored + " -> " + *version + ")";
            db_.exec(std::string("DELETE FROM ") + table + ";");
            db_.prepare("INSERT OR REPLACE INTO Info(key, value) VALUES(?, ?)")
                .bind(1, std::string("component:") + table)
                .bind(2, *version)
                .run();
            setStoredCount(table, 0);
        } else {
            // The count kept as entries are stored: counting the rows would read the whole table (on a large
            // load order, gigabytes and minutes before a build can start). None stored (older caches): unknown.
            st.entries = std::string_view(table) == "PluginIndex"
                             // a few thousand rows, their data in overflow pages a count does not read
                             ? std::optional<uint64_t>(static_cast<uint64_t>(
                                   db_.scalar("SELECT COUNT(*) FROM PluginIndex").value_or(0)))
                             : storedCount(table);
        }
        components_.push_back(std::move(st));
    }
    if (legacy)
        db_.exec("DELETE FROM Info WHERE key = 'version';");
    db_.commit();
    for (const auto& c : components_)
        if (c.reset)
            spdlog::info("Build cache: {} emptied: {}", c.name, c.reason);
        else if (c.entries)
            spdlog::info("Build cache: {} kept ({} entries)", c.name, *c.entries);
        else
            spdlog::info("Build cache: {} kept", c.name);
}

void logCacheUse(const char* what, const char* unit, const BuildCache::Counters& c, uint64_t computeNanos,
                 double restoreSeconds, unsigned threads)
{
    const uint64_t hits = c.hits.load(), misses = c.misses.load(), unreadable = c.unreadable.load();
    const unsigned workers = threads ? threads : std::max(1u, std::thread::hardware_concurrency());
    std::string saved;
    if (hits && misses) {
        const double perEntry = computeNanos / 1e9 / static_cast<double>(misses) / workers;
        char buf[96];
        std::snprintf(buf, sizeof(buf), "; about %.1f s saved (estimate)", std::max(0.0, hits * perEntry - restoreSeconds));
        saved = buf;
    } else if (hits) {
        saved = "; all reused (compare with a run without the cache for the time saved)";
    }
    spdlog::info("{}: {} {} reused, {} computed{}{}; restoring took {:.1f} s", what, hits, unit, misses,
                 unreadable ? ", " + std::to_string(unreadable) + " unreadable entries recomputed" : std::string(),
                 saved, restoreSeconds);
}

std::filesystem::path BuildCache::defaultPathFor(const std::filesystem::path& databasePath)
{
    auto dir = databasePath.has_parent_path() ? databasePath.parent_path() : std::filesystem::current_path();
    return dir / (pathToUtf8(databasePath.stem()) + ".cache.sqlite");
}

void BuildCache::resetCounters()
{
    for (auto* c : {&plugins, &conflicts, &merges, &edges}) {
        c->hits = 0;
        c->misses = 0;
        c->unreadable = 0;
    }
}
std::optional<CachedPluginIndex> BuildCache::loadPluginIndex(const std::string& path, uint64_t size, int64_t modified,
                                                             uint64_t sample)
{
    std::vector<uint8_t> blob;
    {
        std::lock_guard lock(mutex_);
        auto& st = statement("SELECT data FROM PluginIndex WHERE path = ? AND size = ? AND modified = ? AND sample = ?");
        st.bind(1, path).bind(2, size).bind(3, static_cast<int64_t>(modified)).bind(4, sample);
        const bool found = st.step();
        if (found)
            blob = st.columnBlob(0);
        st.reset();
        if (!found) {
            plugins.misses++;
            return std::nullopt;
        }
    }
    auto out = decodePluginIndex(blob);
    if (!out) {
        plugins.misses++;
        plugins.unreadable++;
        return std::nullopt;
    }
    plugins.hits++;
    return out;
}

void BuildCache::storePluginIndex(const std::string& path, uint64_t size, int64_t modified, uint64_t sample,
                                  const CachedPluginIndex& index)
{
    auto blob = encodePluginIndex(index);
    std::lock_guard lock(mutex_);
    statement("INSERT OR REPLACE INTO PluginIndex(path, size, modified, sample, data) VALUES(?,?,?,?,?)")
        .bind(1, path)
        .bind(2, size)
        .bind(3, static_cast<int64_t>(modified))
        .bind(4, sample)
        .bindBlob(5, blob.data(), blob.size())
        .run();
}

db::Statement& BuildCache::statement(const std::string& sql)
{
    auto it = statements_.find(sql);
    if (it == statements_.end())
        it = statements_.emplace(sql, db_.prepare(sql)).first;
    return it->second;
}

std::optional<std::vector<uint8_t>> BuildCache::get(const char* table, uint64_t key)
{
    std::lock_guard lock(mutex_);
    auto& st = statement(std::string("SELECT data FROM ") + table + " WHERE key = ?");
    st.bind(1, static_cast<int64_t>(key));
    std::optional<std::vector<uint8_t>> out;
    if (st.step())
        out = st.columnBlob(0);
    st.reset();
    return out;
}

void BuildCache::put(const char* table, uint64_t key, std::span<const uint8_t> blob)
{
    std::lock_guard lock(mutex_);
    statement(std::string("INSERT OR REPLACE INTO ") + table + "(key, data) VALUES(?, ?)")
        .bind(1, static_cast<int64_t>(key))
        .bindBlob(2, blob.data(), blob.size())
        .run();
}

// Positions of the keys in the order of the table's key (SQLite orders INTEGER PRIMARY KEY as signed).
static std::vector<size_t> keyOrder(const std::vector<uint64_t>& keys, size_t count)
{
    std::vector<size_t> order(count);
    for (size_t i = 0; i < count; ++i)
        order[i] = i;
    std::sort(order.begin(), order.end(), [&](size_t a, size_t b) {
        return static_cast<int64_t>(keys[a]) < static_cast<int64_t>(keys[b]);
    });
    return order;
}

std::vector<std::optional<std::vector<uint8_t>>> BuildCache::getMany(const char* table,
                                                                     const std::vector<uint64_t>& keys)
{
    std::vector<std::optional<std::vector<uint8_t>>> out(keys.size());
    const auto order = keyOrder(keys, keys.size());
    std::lock_guard lock(mutex_);
    auto& st = statement(std::string("SELECT data FROM ") + table + " WHERE key = ?");
    for (size_t i : order) {
        if (keys[i] == 0)
            continue;
        st.bind(1, static_cast<int64_t>(keys[i]));
        if (st.step())
            out[i] = st.columnBlob(0);
        st.reset();
    }
    return out;
}

void BuildCache::putMany(const char* table, const std::vector<uint64_t>& keys,
                         const std::vector<std::vector<uint8_t>>& blobs)
{
    // In key order: each row goes after the last, instead of into a random page of a table that does not fit
    // in memory (on a large load order, millions of rows: the difference between seconds and many minutes).
    const auto order = keyOrder(keys, std::min(keys.size(), blobs.size()));
    std::lock_guard lock(mutex_);
    db_.begin();
    auto& st = statement(std::string("INSERT OR REPLACE INTO ") + table + "(key, data) VALUES(?, ?)");
    for (size_t i : order)
        st.bind(1, static_cast<int64_t>(keys[i])).bindBlob(2, blobs[i].data(), blobs[i].size()).run();
    // Entries are stored only for what the cache did not have, so the count grows by as many (an entry that
    // was there but unreadable is replaced, and counted twice: the count is for the log, not exact).
    if (auto n = storedCount(table))
        setStoredCount(table, *n + order.size());
    db_.commit();
}

void BuildCache::begin()
{
    std::lock_guard lock(mutex_);
    db_.begin();
}

void BuildCache::commit()
{
    std::lock_guard lock(mutex_);
    db_.commit();
}

void BuildCache::clear()
{
    std::lock_guard lock(mutex_);
    db_.exec("DELETE FROM PluginIndex; DELETE FROM conflicts; DELETE FROM merges; DELETE FROM edges;");
    for (const char* t : {"PluginIndex", "conflicts", "merges", "edges"})
        setStoredCount(t, 0);
}

std::optional<uint64_t> BuildCache::storedCount(const char* table)
{
    auto& q = statement("SELECT value FROM Info WHERE key = ?");
    q.bind(1, std::string("count:") + table);
    std::optional<uint64_t> out;
    if (q.step())
        out = std::strtoull(q.columnText(0).c_str(), nullptr, 10);
    q.reset();
    return out;
}

void BuildCache::setStoredCount(const char* table, uint64_t n)
{
    statement("INSERT OR REPLACE INTO Info(key, value) VALUES(?, ?)")
        .bind(1, std::string("count:") + table)
        .bind(2, std::to_string(n))
        .run();
}

} // namespace fo4mx
