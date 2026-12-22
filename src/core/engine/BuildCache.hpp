#pragma once

#include "db/Database.hpp"
#include "engine/CacheCodec.hpp"
#include "engine/CacheVersions.hpp"

#include <atomic>
#include <filesystem>
#include <mutex>
#include <optional>
#include <unordered_map>
#include <span>
#include <string>
#include <vector>

namespace fo4mx {

// Persistent cache that makes rescans and recompiles incremental. Entries are
// keyed by content signatures, so a changed plugin only invalidates the work
// that involves it. Each component (plugin index, references, conflicts, merges) also carries the version of
// the code that wrote it (CacheVersions): opening the cache empties a component whose version differs, and
// keeps the others. Thread-safe.
class BuildCache {
public:
    explicit BuildCache(const std::filesystem::path& file, const CacheVersions& versions = CacheVersions::current());
    static std::filesystem::path defaultPathFor(const std::filesystem::path& databasePath);
    // Space in the file no longer used by any entry (freed pages, kept for later writes): what compacting frees.
    static uint64_t unusedBytes(const std::filesystem::path& file);
    // Rewrites the file without its unused space (SQLite VACUUM: needs about the file's size free while it runs).
    // The cache must not be open elsewhere in this process.
    static void compact(const std::filesystem::path& file);

    std::optional<CachedPluginIndex> loadPluginIndex(const std::string& path, uint64_t size, int64_t modified,
                                                     uint64_t sample);
    void storePluginIndex(const std::string& path, uint64_t size, int64_t modified, uint64_t sample,
                          const CachedPluginIndex& index);

    // Generic content-addressed blobs: table is one of "conflicts", "merges", "edges", "assets".
    std::optional<std::vector<uint8_t>> get(const char* table, uint64_t key);
    void put(const char* table, uint64_t key, std::span<const uint8_t> blob);
    // Many entries at once, read in key order (the table's own order, so the reads walk it front to back
    // rather than jumping about it). A key of 0 is not looked up. Results are in the order of keys.
    std::vector<std::optional<std::vector<uint8_t>>> getMany(const char* table, const std::vector<uint64_t>& keys);
    // Many entries in one transaction, stored in key order (blobs encoded beforehand, e.g. in parallel).
    void putMany(const char* table, const std::vector<uint64_t>& keys, const std::vector<std::vector<uint8_t>>& blobs);

    void begin();
    void commit();
    void clear();

    struct Counters {
        std::atomic<uint64_t> hits{0};
        std::atomic<uint64_t> misses{0};
        std::atomic<uint64_t> unreadable{0}; // found but could not be decoded: recomputed (counted as misses too)
    };
    Counters plugins, conflicts, merges, edges, assets;
    void resetCounters();
    // Stops using the store after an error (see failed_); a damaged file is set aside.
    void fail(const char* doing, const std::exception& e);
    bool failed() const { return failed_; }

    // What opening the cache did to each component: kept (with how many entries) or emptied, and why.
    struct ComponentState {
        std::string name;  // "plugin index", "references", "conflicts", "merges", "asset contents"
        std::string table;
        bool reset = false;
        std::string reason; // why it was emptied
        std::optional<uint64_t> entries; // kept entries, when known
    };
    const std::vector<ComponentState>& components() const { return components_; }

    // Above this size, emptying the large tables starts a new file rather than deleting their rows.
    static inline uintmax_t freshFileThreshold = 64ull * 1024 * 1024; // tests lower it

private:
    std::filesystem::path file_;
    std::vector<ComponentState> components_;
    std::mutex mutex_;
    // The store failed (disk full, file locked or damaged): from then on nothing is read or stored. Only time is
    // lost, so a build goes on without it.
    bool failed_ = false;
    db::Database db_;
    // Prepared statements, by SQL text (a lookup or store per record otherwise prepares one each time).
    std::unordered_map<std::string, db::Statement> statements_;
    db::Statement& statement(const std::string& sql);
    void openFile();
    // Replaces the file with a new one holding Info and the tables in `keep`. False when that could not be done;
    // the old file is then open again, unchanged.
    bool startFreshFile(const std::vector<std::string>& keep);
    // Entries in a table, kept in Info as they are stored (callers hold mutex_ or run before any other use).
    std::optional<uint64_t> storedCount(const char* table);
    void setStoredCount(const char* table, uint64_t n);
};

// Logs one component's use of the cache in a stage: reused, computed, unreadable, and an estimate of the time
// reuse saved (computing the reused entries at the average speed of those computed, over `threads` workers,
// less the time restoring them took). No estimate without computed entries to measure.
void logCacheUse(const char* what, const char* unit, const BuildCache::Counters& c, uint64_t computeNanos,
                 double restoreSeconds, unsigned threads);

} // namespace fo4mx
