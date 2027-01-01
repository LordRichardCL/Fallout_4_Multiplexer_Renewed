#include "db/DatabaseWriter.hpp"
#include "engine/SlotUsage.hpp"

#include "db/Schema.hpp"
#include "engine/Diagnosis.hpp"
#include "util/Text.hpp"

#include <set>
#include <type_traits>
#include <algorithm>

#include <spdlog/spdlog.h>

namespace fo4mx::db {

namespace {

// A bulk write of millions of rows: the tables' indexes are dropped first and built once at the end (keeping
// them up to date row by row, in a page cache too small for them, takes minutes on a large load order), with a
// larger page cache for the duration. Inside the caller's transaction, so a failed write leaves them as they were.
class BulkWrite {
public:
    BulkWrite(Database& db, const std::vector<const char*>& tables) : db_(db)
    {
        db_.exec("PRAGMA cache_size=-131072");
        for (const char* t : tables) {
            auto q = db_.prepare("SELECT name, sql FROM sqlite_master WHERE type = 'index' AND tbl_name = ? AND "
                                 "sql IS NOT NULL");
            q.bind(1, t);
            while (q.step())
                indexes_.emplace_back(q.columnText(0), q.columnText(1));
        }
        for (const auto& [name, sql] : indexes_)
            db_.exec("DROP INDEX IF EXISTS " + name);
    }
    ~BulkWrite()
    {
        try {
            db_.exec("PRAGMA cache_size=-2000");
        } catch (...) {
        }
    }
    // Builds the indexes again; call before the transaction commits.
    void finish()
    {
        for (const auto& [name, sql] : indexes_)
            db_.exec(sql);
        indexes_.clear();
    }

private:
    Database& db_;
    std::vector<std::pair<std::string, std::string>> indexes_;
};

std::string recordTypesSummary(const PluginInfo& p)
{
    std::vector<std::pair<uint32_t, std::string>> types;
    for (const auto& [s, n] : p.typeCounts)
        types.emplace_back(n, s.str());
    std::sort(types.rbegin(), types.rend());
    std::string out;
    for (size_t i = 0; i < types.size(); ++i) {
        if (i)
            out += ", ";
        out += types[i].second + " " + std::to_string(types[i].first);
    }
    return out;
}

// How much of a plugin the compiler understands: every record type merged, how many records are
// compiled winner-only, how many are of types kept as they are, or record types unknown to Fallout 4.
std::string supportLevel(const Session& session, const PluginInfo& p)
{
    if (p.typeCounts.empty())
        return "No records";
    uint64_t total = 0, preserved = 0, winner = 0, unknown = 0;
    for (const auto& [s, n] : p.typeCounts) {
        total += n;
        if (!session.defs.catalogueEntry(s))
            unknown += n;
        else if (!session.defs.isCompilable(s))
            preserved += n;
        else if (!session.fieldsMerge(s))
            winner += n;
    }
    if (unknown)
        return "Unknown record types (" + std::to_string(unknown) + " records)";
    const std::string winnerNote = winner ? " (" + std::to_string(winner) + " winner-only)" : std::string();
    if (!preserved)
        return (winner ? "All types compiled" : "All types merged") + winnerNote;
    if (preserved == total)
        return "Not merged (all " + std::to_string(total) + " records)";
    return "Partly: " + std::to_string(preserved) + " of " + std::to_string(total) + " records not merged" + winnerNote;
}

std::string pluginStatus(const PluginInfo& p)
{
    if (!p.error.empty())
        return "Error";
    if (!p.missingMasters.empty())
        return "Missing Masters";
    if (!p.active)
        return "Disabled";
    if (p.hardConflictCount)
        return "Hard Conflicts";
    if (p.conflictCount)
        return "Conflicting";
    return "OK";
}

} // namespace

void DatabaseWriter::initSchema()
{
    db_.exec(kSchema);
    // Columns added after the first release: databases created earlier get them here.
    auto ensureColumn = [&](const char* table, const char* column, const char* type = "TEXT") {
        auto q = db_.prepare(std::string("SELECT COUNT(*) FROM pragma_table_info('") + table + "') WHERE name = ?");
        q.bind(1, column);
        if (q.step() && q.columnText(0) == "0")
            db_.exec(std::string("ALTER TABLE ") + table + " ADD COLUMN " + column + " " + type + ";");
    };
    ensureColumn("DependencyIssues", "cause");
    ensureColumn("ValidationResults", "cause");
    ensureColumn("EligibilityBlockers", "category");
    ensureColumn("EligibilityBlockers", "support");
    ensureColumn("Conflicts", "preserved", "INTEGER");
    ensureColumn("Plugins", "support");
    ensureColumn("Plugins", "holds_back", "INTEGER");
    ensureColumn("Plugins", "holds_back_names");
    ensureColumn("Plugins", "held_by");
    ensureColumn("Plugins", "redirect_note");
    ensureColumn("DependencyIssues", "cleaning", "INTEGER");
    for (const char* c : {"kind", "format", "text", "context", "location", "class", "reason"})
        ensureColumn("NameReferences", c);
    setMeta("schema_version", std::to_string(kSchemaVersion));
}

void DatabaseWriter::setMeta(const std::string& key, const std::string& value)
{
    auto st = db_.prepare("INSERT INTO Meta(key, value) VALUES(?, ?) ON CONFLICT(key) DO UPDATE SET value=excluded.value");
    st.bind(1, key).bind(2, value).run();
}

void DatabaseWriter::writePlugins(const Session& session)
{
    db_.exec("DELETE FROM Plugins; DELETE FROM Masters;");
    auto st = db_.prepare(
        "INSERT INTO Plugins(id, name, type, load_order, load_order_hex, active, base_game, creation_club, source_mod, "
        "path, file_size, header_version, author, description, flags, localized, record_count, new_records, "
        "override_count, injected_count, itm_count, deleted_count, conflict_count, hard_conflict_count, master_count, "
        "status, eligibility, eligibility_reason, archives, record_types, support, holds_back, holds_back_names, "
        "held_by, redirect_note) VALUES(?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?)");
    auto ms = db_.prepare(
        "INSERT INTO Masters(plugin_id, position, master_name, master_plugin_id, missing) VALUES(?,?,?,?,?)");
    for (const auto& p : session.plugins) {
        st.bind(1, p.index)
            .bind(2, p.name)
            .bind(3, pluginKindName(p.kind))
            .bind(4, p.loadOrder)
            .bind(5, p.loadOrderHex)
            .bind(6, p.active ? 1 : 0)
            .bind(7, p.baseGame ? 1 : 0)
            .bind(8, p.creationClub ? 1 : 0)
            .bind(9, p.sourceMod)
            .bind(10, pathToUtf8(p.path))
            .bind(11, p.fileSize)
            .bind(12, static_cast<double>(p.header.version))
            .bind(13, p.header.author)
            .bind(14, p.header.description)
            .bind(15, p.header.record.flags)
            .bind(16, p.header.isLocalized() ? 1 : 0)
            .bind(17, p.recordCount)
            .bind(18, p.newRecords)
            .bind(19, p.overrides)
            .bind(20, p.injected)
            .bind(21, p.itmCount)
            .bind(22, p.deletedCount)
            .bind(23, p.conflictCount)
            .bind(24, p.hardConflictCount)
            .bind(25, static_cast<uint32_t>(p.header.masters.size()))
            .bind(26, pluginStatus(p))
            .bind(27, eligibilityName(p.eligibility))
            .bind(28, join(p.reasons, "; "))
            .bind(29, join(p.archives, ", "))
            .bind(30, recordTypesSummary(p))
            .bind(31, supportLevel(session, p));
        {
            std::vector<std::string> held;
            for (PluginIndex h : p.holdsBack)
                held.push_back(session.plugins[h].name);
            st.bind(32, static_cast<uint32_t>(p.holdsBack.size()))
                .bind(33, join(held, ", "))
                .bind(34, p.heldBy == kInvalidPlugin ? std::string() : session.plugins[p.heldBy].name)
                .bind(35, p.redirectNote);
        }
        st.run();
        for (size_t i = 0; i < p.header.masters.size(); ++i) {
            PluginIndex m = i < p.masters.size() ? p.masters[i] : kInvalidPlugin;
            ms.bind(1, p.index).bind(2, static_cast<int>(i)).bind(3, p.header.masters[i].name);
            if (m == kInvalidPlugin)
                ms.bindNull(4).bind(5, 1);
            else
                ms.bind(4, m).bind(5, 0);
            ms.run();
        }
    }
}

void DatabaseWriter::updatePlugins(const Session& session)
{
    Transaction tx(db_);
    writePlugins(session);
    tx.commit();
}

namespace {

struct Null {};

// Every row the scan writes (Forms, Records, OverrideChains, Archives, Assets, AssetSources, NameReferences) and
// the scan's meta values, in the order written, given to `out`: DatabaseWriter::writeScan writes them,
// scanContentHash hashes them. One list for both, so the hash covers exactly what is written.
template <class Rows>
void scanRows(const Session& session, Rows& out, ProgressSink& progress, unsigned parts)
{
    // Records: everything compilable plus every instance in an override chain.
    size_t n = 0;
    static const std::remove_cvref_t<decltype(session.groups)> noGroups;
    static const std::remove_cvref_t<decltype(session.nameReferences)> noReferences;
    const auto& groups = (parts & DatabaseWriter::ScanRecords) ? session.groups : noGroups;
    for (const auto& g : groups) {
        auto inst = session.instances(g);
        bool compilable = session.defs.isCompilable(inst[0].signature);
        bool overridden = inst.size() > 1;
        if ((++n & 0xFFFF) == 0)
            progress.progress(n, session.groups.size(), "records");
        if (!compilable && !overridden)
            continue;
        const auto& first = inst[0];
        std::string fid = session.loadOrderFormId(first.key);
        std::string_view edid;
        for (size_t i = inst.size(); i-- > 0;)
            if (inst[i].editorId) {
                edid = session.strings.get(inst[i].editorId);
                break;
            }
        out.form(first.key.origin, first.key.objectId, fid, first.signature.str(), edid, inst.back().plugin);
        for (size_t i = 0; i < inst.size(); ++i) {
            const auto& r = inst[i];
            const char* kind = r.plugin == r.key.origin ? "New" : (i == 0 ? "Injected" : "Override");
            int64_t id = out.record(r.plugin, r.signature.str(), r.key.origin, r.key.objectId, fid, r.rawFormId,
                                    session.strings.get(r.editorId), r.flags, r.dataSize, r.offset, kind,
                                    i + 1 == inst.size() ? 1 : 0);
            if (overridden)
                out.chain(r.key.origin, r.key.objectId, static_cast<int>(i), r.plugin, id);
        }
    }

    // Archives and assets.
    const auto& assets = session.assets;
    for (uint32_t i = 0; (parts & DatabaseWriter::ScanArchives) && i < assets.archives.size(); ++i) {
        const auto& a = assets.archives[i];
        const auto version = a.archive ? a.archive->version() : 0u;
        const auto files = a.archive ? static_cast<uint64_t>(a.archive->entries().size()) : uint64_t{0};
        const char* type = a.archive ? (a.archive->type() == Ba2Type::General ? "General" : "Textures") : "Unreadable";
        const std::string path = a.archive ? pathToUtf8(a.archive->path()) : std::string();
        if (a.owner == kInvalidPlugin)
            out.archive(i, a.name, a.modName, Null{}, a.loadSequence, type, version, files, path);
        else
            out.archive(i, a.name, a.modName, a.owner, a.loadSequence, type, version, files, path);
    }
    auto physical = [&](const AssetSource& s) -> std::string {
        if (s.archive != kLooseFile) {
            const auto& a = assets.archives[s.archive];
            return a.archive ? pathToUtf8(a.archive->path()) : a.name;
        }
        return pathToUtf8(session.vfs.physicalPath(session.vfs.files()[s.entry], s.slot));
    };
    for (uint32_t i = 0; (parts & DatabaseWriter::ScanAssets) && i < assets.entries.size(); ++i) {
        const auto& e = assets.entries[i];
        const auto& w = e.winner();
        bool loose = w.archive == kLooseFile;
        const char* reason;
        if (e.sources.size() == 1)
            reason = "Only source";
        else if (loose)
            reason = e.sources[e.sources.size() - 2].archive == kLooseFile
                         ? "Highest priority mod providing a loose file"
                         : "Loose files override archives";
        else
            reason = "Archive loaded last";
        out.asset(i, assets.path(e), assetTypeName(e.type), static_cast<uint32_t>(e.sources.size()), assets.modName(w),
                  loose ? "Loose" : "Archive", loose ? std::string() : assets.archives[w.archive].name, w.size,
                  physical(w), reason);
        if (e.sources.size() > 1) {
            for (size_t s = 0; s < e.sources.size(); ++s) {
                const auto& v = e.sources[s];
                bool l = v.archive == kLooseFile;
                out.source(i, static_cast<int>(s), assets.modName(v), l ? "Loose" : "Archive",
                           l ? std::string() : assets.archives[v.archive].name, physical(v), v.size, v.priority,
                           s + 1 == e.sources.size() ? 1 : 0);
            }
        }
        if ((i & 0xFFFF) == 0)
            progress.progress(i, assets.entries.size(), "assets");
    }

    for (const auto& r : (parts & DatabaseWriter::ScanReferences) ? session.nameReferences : noReferences)
        out.nameReference(r.plugin, r.assetPath, r.source, referenceKindName(r.kind), r.format, r.text, r.context,
                          r.location, referenceClassName(r.cls), r.reason);

    out.meta("game_path", pathToUtf8(session.install.gamePath));
    const auto now = slotsNow(session);
    out.meta("slots_full_now", std::to_string(now.full));
    out.meta("slots_light_now", std::to_string(now.light));
    out.meta("slots_medium_now", std::to_string(now.medium));
    out.meta("install_kind", installKindName(session.install.config.kind));
    out.meta("game_version", session.install.gameVersion);
    out.meta("runtime_profile", session.defs.profileName());
    out.meta("mods_enabled", std::to_string(session.install.enabledModCount()));
    out.meta("total_records", std::to_string(session.records.size()));
    out.meta("unique_forms", std::to_string(session.groups.size()));
    out.meta("archive_count", std::to_string(assets.archives.size()));
    out.meta("asset_count", std::to_string(assets.entries.size()));
    out.meta("loose_file_count", std::to_string(assets.looseFileCount()));
    out.meta("asset_conflicts", std::to_string(assets.conflictCount()));
}

// Binds a row's values to a prepared statement, in order, and runs it.
class RowStatement {
public:
    explicit RowStatement(Statement st) : st_(std::move(st)) {}
    template <class... Args>
    void run(const Args&... args)
    {
        int i = 0;
        (bindOne(++i, args), ...);
        st_.run();
    }

private:
    void bindOne(int i, Null) { st_.bindNull(i); }
    template <class T>
    void bindOne(int i, const T& v)
    {
        st_.bind(i, v);
    }
    Statement st_;
};

class ScanWriter {
public:
    ScanWriter(Database& db, DatabaseWriter& writer)
        : db_(db), writer_(writer),
          form_(db.prepare("INSERT OR REPLACE INTO Forms(origin_plugin_id, object_id, form_id, signature, editor_id, "
                           "winner_plugin_id) VALUES(?,?,?,?,?,?)")),
          record_(db.prepare("INSERT INTO Records(plugin_id, signature, origin_plugin_id, object_id, form_id, "
                             "raw_form_id, editor_id, flags, data_size, file_offset, kind, is_winner) "
                             "VALUES(?,?,?,?,?,?,?,?,?,?,?,?)")),
          chain_(db.prepare("INSERT INTO OverrideChains(origin_plugin_id, object_id, position, plugin_id, record_id) "
                            "VALUES(?,?,?,?,?)")),
          archive_(db.prepare("INSERT INTO Archives(id, name, mod_name, owner_plugin_id, load_sequence, type, version, "
                              "file_count, path) VALUES(?,?,?,?,?,?,?,?,?)")),
          asset_(db.prepare("INSERT INTO Assets(id, path, asset_type, source_count, winner_mod, winner_kind, "
                            "winner_archive, winner_size, winner_physical, reason) VALUES(?,?,?,?,?,?,?,?,?,?)")),
          source_(db.prepare("INSERT INTO AssetSources(asset_id, position, mod_name, kind, archive, physical, size, "
                             "priority, is_winner) VALUES(?,?,?,?,?,?,?,?,?)")),
          nameReference_(db.prepare("INSERT INTO NameReferences(plugin_id, asset_path, source, kind, format, text, "
                                    "context, location, class, reason) VALUES(?,?,?,?,?,?,?,?,?,?)"))
    {
    }
    template <class... A> void form(const A&... a) { form_.run(a...); }
    template <class... A> int64_t record(const A&... a)
    {
        record_.run(a...);
        return db_.lastInsertId();
    }
    template <class... A> void chain(const A&... a) { chain_.run(a...); }
    template <class... A> void archive(const A&... a) { archive_.run(a...); }
    template <class... A> void asset(const A&... a) { asset_.run(a...); }
    template <class... A> void source(const A&... a) { source_.run(a...); }
    template <class... A> void nameReference(const A&... a) { nameReference_.run(a...); }
    // After the tables are complete (meta is outside the bulk write's transaction).
    void meta(std::string key, std::string value) { meta_.emplace_back(std::move(key), std::move(value)); }
    void writeMeta()
    {
        for (const auto& [k, v] : meta_)
            writer_.setMeta(k, v);
    }

private:
    Database& db_;
    DatabaseWriter& writer_;
    RowStatement form_, record_, chain_, archive_, asset_, source_, nameReference_;
    std::vector<std::pair<std::string, std::string>> meta_;
};

// Hashes rows as SQLite stores their values, into the hash `row` is given.
class RowHashing {
protected:
    template <class... A>
    void row(uint64_t& h, char table, const A&... a)
    {
        h_ = &h;
        add(&table, 1);
        (one(a), ...);
    }
    void add(const void* p, size_t n) { *h_ = fnv1a64(p, n, *h_); }
    void one(Null) { add("\0N", 2); }
    void one(std::string_view v)
    {
        const uint64_t n = v.size();
        add(&n, sizeof(n));
        add(v.data(), v.size());
    }
    void one(const std::string& v) { one(std::string_view(v)); }
    void one(const char* v) { one(std::string_view(v)); }
    template <class T>
        requires std::is_arithmetic_v<T>
    void one(T v)
    {
        const int64_t x = static_cast<int64_t>(v); // as SQLite stores it
        add(&x, sizeof(x));
    }
    static constexpr uint64_t kBasis = 0xcbf29ce484222325ULL;

private:
    uint64_t* h_ = nullptr;
};

// One hash per part (DatabaseWriter::ScanPart). The meta values are not hashed: they are written every scan.
class ScanHasher : RowHashing {
public:
    template <class... A> void form(const A&... a) { row(hashes_.records, 'F', a...); }
    template <class... A> int64_t record(const A&... a)
    {
        row(hashes_.records, 'R', a...);
        return ++records_; // the row id, in the order written
    }
    template <class... A> void chain(const A&... a) { row(hashes_.records, 'C', a...); }
    template <class... A> void archive(const A&... a) { row(hashes_.archives, 'A', a...); }
    template <class... A> void asset(const A&... a) { row(hashes_.assets, 'S', a...); }
    template <class... A> void source(const A&... a) { row(hashes_.assets, 'O', a...); }
    template <class... A> void nameReference(const A&... a) { row(hashes_.references, 'N', a...); }
    void meta(const std::string&, const std::string&) {}
    const DatabaseWriter::ScanHashes& value() const { return hashes_; }

private:
    DatabaseWriter::ScanHashes hashes_{kBasis, kBasis, kBasis, kBasis};
    int64_t records_ = 0;
};

// Every row of the analysis's two large parts (conflicts with their fields and plugins; the record
// dependencies), given to `out` in the order written: writeAnalysis writes them, analysisContentHashes hashes
// them. One list for both, so the hash covers exactly what is written.
template <class Rows>
void analysisRows(const Session& session, const ConflictReport& conflicts, Rows& out, ProgressSink& progress,
                  unsigned parts)
{
    size_t n = 0;
    for (size_t ei = 0; (parts & DatabaseWriter::AnalysisConflicts) && ei < conflicts.entries.size(); ++ei) {
        const auto& e = conflicts.entries[ei];
        std::vector<std::string> names;
        for (auto p : e.chain)
            names.push_back(session.pluginName(p));
        const int64_t id = out.conflict(e.key.origin, e.key.objectId, session.loadOrderFormId(e.key), e.sig.str(),
                                        e.editorId, static_cast<int>(e.type), conflictTypeName(e.type),
                                        conflictSeverityName(e.severity), e.winner,
                                        static_cast<uint32_t>(e.chain.size()), join(names, " > "),
                                        e.winnerLosesChanges ? 1 : 0, e.summary, static_cast<int>(e.handling));
        std::set<PluginIndex> uniq(e.chain.begin(), e.chain.end());
        for (auto p : uniq)
            out.conflictPlugin(id, p);
        for (size_t fi = 0; fi < e.fields.size(); ++fi) {
            const auto& f = e.fields[fi];
            out.conflictField(id, static_cast<int>(fi), f.label, f.hard ? 1 : 0, -1, -1, f.result, "Result");
            for (size_t pos = 0; pos < f.cells.size(); ++pos)
                out.conflictField(id, static_cast<int>(fi), f.label, f.hard ? 1 : 0, static_cast<int>(pos),
                                  f.cells[pos].plugin, f.cells[pos].value, cellStatusName(f.cells[pos].status));
        }
        if ((++n & 0xFFF) == 0)
            progress.progress(n, conflicts.entries.size(), "conflicts");
    }
    if (parts & DatabaseWriter::AnalysisDependencies)
        for (const auto& e : session.recordEdges)
            out.dependency(e.from.origin, e.from.objectId, e.to.valid() ? int64_t(e.to.origin) : int64_t(-1),
                           e.to.objectId, e.via.str());
}

class AnalysisHasher : RowHashing {
public:
    template <class... A> int64_t conflict(const A&... a)
    {
        row(hashes_.conflicts, 'X', a...);
        return ++conflicts_; // the row id, in the order written
    }
    template <class... A> void conflictPlugin(const A&... a) { row(hashes_.conflicts, 'P', a...); }
    template <class... A> void conflictField(const A&... a) { row(hashes_.conflicts, 'Y', a...); }
    template <class... A> void dependency(const A&... a) { row(hashes_.dependencies, 'D', a...); }
    const DatabaseWriter::AnalysisHashes& value() const { return hashes_; }

private:
    DatabaseWriter::AnalysisHashes hashes_{kBasis, kBasis};
    int64_t conflicts_ = 0;
};

class AnalysisWriter {
public:
    explicit AnalysisWriter(Database& db)
        : db_(db),
          conflict_(db.prepare("INSERT INTO Conflicts(origin_plugin_id, object_id, form_id, signature, editor_id, "
                               "conflict_type, type_name, severity, winner_plugin_id, chain_length, chain, "
                               "winner_loses_changes, summary, preserved) VALUES(?,?,?,?,?,?,?,?,?,?,?,?,?,?)")),
          field_(db.prepare("INSERT INTO ConflictFields(conflict_id, field_index, field, hard, position, plugin_id, "
                            "value, status) VALUES(?,?,?,?,?,?,?,?)")),
          plugin_(db.prepare("INSERT INTO ConflictPlugins(conflict_id, plugin_id) VALUES(?,?)")),
          dependency_(db.prepare(
              "INSERT INTO Dependencies(from_origin, from_object, to_origin, to_object, via) VALUES(?,?,?,?,?)"))
    {
    }
    template <class... A> int64_t conflict(const A&... a)
    {
        conflict_.run(a...);
        return db_.lastInsertId();
    }
    template <class... A> void conflictPlugin(const A&... a) { plugin_.run(a...); }
    template <class... A> void conflictField(const A&... a) { field_.run(a...); }
    template <class... A> void dependency(const A&... a) { dependency_.run(a...); }

private:
    Database& db_;
    RowStatement conflict_, field_, plugin_, dependency_;
};

} // namespace

const char* DatabaseWriter::scanPartName(ScanPart part)
{
    switch (part) {
    case ScanRecords: return "records";
    case ScanArchives: return "archives";
    case ScanAssets: return "assets";
    case ScanReferences: return "name references";
    default: return "scan results";
    }
}

uint64_t DatabaseWriter::ScanHashes::of(ScanPart part) const
{
    switch (part) {
    case ScanRecords: return records;
    case ScanArchives: return archives;
    case ScanAssets: return assets;
    case ScanReferences: return references;
    default: return records ^ (archives * 3) ^ (assets * 5) ^ (references * 7);
    }
}

DatabaseWriter::ScanHashes DatabaseWriter::scanContentHashes(const Session& session)
{
    ScanHasher h;
    scanRows(session, h, nullProgress(), ScanAll);
    return h.value();
}

uint64_t DatabaseWriter::scanContentHash(const Session& session)
{
    return scanContentHashes(session).of(ScanAll);
}

void DatabaseWriter::writeScan(const Session& session, ProgressSink& progress, unsigned parts)
{
    progress.stage("Writing scan results");
    // A larger page cache for the bulk write (about a million rows and their indexes); back to the default after.
    db_.exec("PRAGMA cache_size=-131072");
    Transaction tx(db_);
    if (parts & ScanRecords) {
        db_.exec("DELETE FROM Records; DELETE FROM OverrideChains; DELETE FROM Forms;");
        // A real load order writes about a million rows here: the secondary indexes are built once afterwards
        // (in the same transaction) rather than kept up to date row by row.
        db_.exec("DROP INDEX IF EXISTS idx_records_key; DROP INDEX IF EXISTS idx_records_plugin; "
                 "DROP INDEX IF EXISTS idx_records_edid; DROP INDEX IF EXISTS idx_chains_key; "
                 "DROP INDEX IF EXISTS idx_forms_edid;");
    }
    if (parts & ScanArchives)
        db_.exec("DELETE FROM Archives;");
    if (parts & ScanAssets)
        db_.exec("DELETE FROM Assets; DELETE FROM AssetSources;");
    if (parts & ScanReferences)
        db_.exec("DELETE FROM NameReferences;");
    // Assets: over a million files and their sources on a large install.
    std::optional<BulkWrite> bulk;
    if (parts & ScanAssets)
        bulk.emplace(db_, std::initializer_list<const char*>{"Assets", "AssetSources"});
    writePlugins(session);

    ScanWriter out(db_, *this);
    scanRows(session, out, progress, parts);

    // No Editor ID indexes: the app searches Editor IDs by substring (LIKE '%...%'), which no index serves, and
    // the Forms lookup by Editor ID or FormID scans either way; building them cost a second per million rows.
    if (parts & ScanRecords)
        db_.exec("CREATE INDEX IF NOT EXISTS idx_records_key ON Records(origin_plugin_id, object_id); "
                 "CREATE INDEX IF NOT EXISTS idx_records_plugin ON Records(plugin_id); "
                 "CREATE INDEX IF NOT EXISTS idx_chains_key ON OverrideChains(origin_plugin_id, object_id);");
    if (bulk)
        bulk->finish();
    tx.commit();
    out.writeMeta();
    setMeta("slots_full_after", ""); // until the next compile
    setMeta("slots_light_after", "");
    setMeta("slots_medium_after", "");
    db_.exec("PRAGMA cache_size=-2000");
}

const char* DatabaseWriter::analysisPartName(AnalysisPart part)
{
    return part == AnalysisConflicts ? "conflicts" : part == AnalysisDependencies ? "dependencies" : "analysis";
}

uint64_t DatabaseWriter::AnalysisHashes::of(AnalysisPart part) const
{
    return part == AnalysisConflicts ? conflicts : part == AnalysisDependencies ? dependencies
                                                                                : conflicts ^ (dependencies * 3);
}

DatabaseWriter::AnalysisHashes DatabaseWriter::analysisContentHashes(const Session& session,
                                                                     const ConflictReport& conflicts)
{
    AnalysisHasher h;
    analysisRows(session, conflicts, h, nullProgress(), AnalysisAll);
    return h.value();
}

void DatabaseWriter::writeAnalysis(const Session& session, const ConflictReport& conflicts, const DependencyReport& deps,
                                   ProgressSink& progress, unsigned parts)
{
    progress.stage("Writing analysis results");
    Transaction tx(db_);
    // Millions of rows on a large load order (a dependency for each record reference).
    std::vector<const char*> bulkTables;
    if (parts & AnalysisConflicts) {
        db_.exec("DELETE FROM Conflicts; DELETE FROM ConflictFields; DELETE FROM ConflictPlugins;");
        bulkTables.insert(bulkTables.end(), {"Conflicts", "ConflictFields", "ConflictPlugins"});
    }
    if (parts & AnalysisDependencies) {
        db_.exec("DELETE FROM Dependencies;");
        bulkTables.push_back("Dependencies");
    }
    std::optional<BulkWrite> bulk;
    if (!bulkTables.empty())
        bulk.emplace(db_, bulkTables);
    db_.exec("DELETE FROM DependencyIssues;");
    writePlugins(session);

    AnalysisWriter out(db_);
    analysisRows(session, conflicts, out, progress, parts);

    auto di = db_.prepare(
        "INSERT INTO DependencyIssues(severity, category, plugin_id, form_id, message, cause, cleaning) "
        "VALUES(?,?,?,?,?,?,?)");
    for (const auto& is : deps.issues) {
        di.bind(1, severityName(is.severity)).bind(2, is.category);
        if (is.plugin == kInvalidPlugin)
            di.bindNull(3);
        else
            di.bind(3, is.plugin);
        di.bind(4, is.form.valid() ? session.loadOrderFormId(is.form) : std::string()).bind(5, is.message);
        di.bind(6, is.cause.empty() ? diagnosis::forCategory(is.category, is.message) : is.cause);
        di.bind(7, is.cleaning ? 1 : 0);
        di.run();
    }
    db_.exec("DELETE FROM EligibilityBlockers;");
    auto eb = db_.prepare(
        "INSERT INTO EligibilityBlockers(signature, name, plugins, records, sole_blocker, unlocks, category, support) "
        "VALUES(?,?,?,?,?,?,?,?)");
    for (const auto& b : deps.blockers)
        eb.bind(1, b.sig.str())
            .bind(2, b.name)
            .bind(3, static_cast<uint64_t>(b.plugins))
            .bind(4, static_cast<uint64_t>(b.records))
            .bind(5, static_cast<uint64_t>(b.soleBlocker))
            .bind(6, static_cast<uint64_t>(b.unlocks))
            .bind(7, b.category)
            .bind(8, b.support)
            .run();
    if (bulk)
        bulk->finish();
    tx.commit();
    setMeta("blocked_by_types", std::to_string(deps.blockedByTypes));
    setMeta("unlocked_by_all_types", std::to_string(deps.unlockedByAll));
    setMeta("conflicts_type1", std::to_string(conflicts.byType[1]));
    setMeta("conflicts_type2", std::to_string(conflicts.byType[2]));
    setMeta("conflicts_type3", std::to_string(conflicts.byType[3]));
    setMeta("conflicts_type4", std::to_string(conflicts.byType[4]));
    setMeta("conflicts_total", std::to_string(conflicts.conflictCount()));
    setMeta("itm_chains", std::to_string(conflicts.identicalOverrides));
    setMeta("eligible_plugins", std::to_string(deps.eligiblePlugins));
    setMeta("eligible_records", std::to_string(deps.eligibleRecords));
}

void DatabaseWriter::writeCompilation(const Session& session, const CompiledOutput& compiled)
{
    Transaction tx(db_);
    BulkWrite bulk(db_, {"FormMappings", "GeneratedRecords"});
    db_.exec("DELETE FROM CompilationGroups; DELETE FROM FormMappings; DELETE FROM GeneratedRecords;");
    auto g = db_.prepare("INSERT INTO CompilationGroups(output_index, output_name, record_count, new_records, overrides, "
                         "size_bytes, light, strategy, masters) VALUES(?,?,?,?,?,?,?,?,?)");
    for (const auto& op : compiled.outputs) {
        g.bind(1, op.index)
            .bind(2, op.name)
            .bind(3, static_cast<uint32_t>(op.records.size()))
            .bind(4, op.newRecords)
            .bind(5, op.overrides)
            .bind(6, op.bytes)
            .bind(7, op.light ? 1 : 0)
            .bind(8, allocationStrategyName(compiled.options.strategy))
            .bind(9, join(op.masterNames, ", "));
        g.run();
    }
    auto m = db_.prepare("INSERT INTO FormMappings(source_plugin, source_plugin_id, source_object_id, output_plugin, "
                         "output_index, output_object_id, signature, editor_id) VALUES(?,?,?,?,?,?,?,?)");
    for (const auto& fm : compiled.mappings) {
        m.bind(1, fm.sourcePlugin)
            .bind(2, fm.source.origin)
            .bind(3, fm.sourceObjectId)
            .bind(4, fm.outputPlugin)
            .bind(5, fm.output)
            .bind(6, fm.objectId)
            .bind(7, fm.sig.str())
            .bind(8, fm.editorId);
        m.run();
    }
    auto r = db_.prepare("INSERT INTO GeneratedRecords(output_index, output_plugin, form_id, signature, editor_id, "
                         "origin_plugin_id, object_id, is_new, merged, winner_plugin_id, contributors, size_bytes) "
                         "VALUES(?,?,?,?,?,?,?,?,?,?,?,?)");
    for (const auto& e : compiled.records) {
        std::vector<std::string> contrib;
        for (auto p : e.contributors)
            contrib.push_back(session.pluginName(p));
        r.bind(1, e.output)
            .bind(2, compiled.outputName(e.output))
            .bind(3, formatFormId(e.rawFormId))
            .bind(4, e.sig.str())
            .bind(5, e.editorId)
            .bind(6, e.key.origin)
            .bind(7, e.key.objectId)
            .bind(8, e.isNew ? 1 : 0)
            .bind(9, e.merged ? 1 : 0)
            .bind(10, e.winner)
            .bind(11, join(contrib, ", "))
            .bind(12, e.size);
        r.run();
    }
    bulk.finish();
    tx.commit();
    size_t used = 0;
    for (const auto& op : compiled.outputs)
        used += op.patch || op.records.empty() ? 0 : 1;
    std::vector<std::string> patches;
    for (const auto& op : compiled.outputs)
        if (op.patch)
            patches.push_back(op.name);
    setMeta("patch_name", join(patches, ","));
    setMeta("patched_records", std::to_string(compiled.patchedRecords));
    setMeta("compiled_plugins", std::to_string(compiled.compiledPlugins.size()));
    setMeta("merges_reused", std::to_string(compiled.mergesReused));
    setMeta("merges_computed", std::to_string(compiled.mergesComputed));
    setMeta("compiled_records", std::to_string(compiled.records.size()));
    setMeta("output_plugins", std::to_string(used));
    const auto after = slotsAfter(session, compiled);
    setMeta("slots_full_after", std::to_string(after.full));
    setMeta("slots_light_after", std::to_string(after.light));
    setMeta("slots_medium_after", std::to_string(after.medium));
}

void DatabaseWriter::writeValidation(const std::string& stage, const ValidationReport& report, bool clearPrevious)
{
    Transaction tx(db_);
    // Definition checks run separately and stay until the next definition check.
    if (stage == "definitions")
        db_.exec("DELETE FROM ValidationResults WHERE stage = 'definitions';");
    else if (clearPrevious)
        db_.exec("DELETE FROM ValidationResults WHERE stage <> 'definitions';");
    auto st = db_.prepare(
        "INSERT INTO ValidationResults(stage, severity, category, message, plugin, form_id, cause) "
        "VALUES(?,?,?,?,?,?,?)");
    for (const auto& is : report.issues)
        st.bind(1, stage)
            .bind(2, severityName(is.severity))
            .bind(3, is.category)
            .bind(4, is.message)
            .bind(5, is.plugin)
            .bind(6, is.formId)
            .bind(7, is.cause.empty() ? diagnosis::forCategory(is.category, is.message) : is.cause)
            .run();
    tx.commit();
    setMeta("validation_" + stage + "_checks", std::to_string(report.checks));
    setMeta("validation_" + stage + "_passed", std::to_string(report.passed));
    setMeta("validation_" + stage + "_warnings", std::to_string(report.warnings));
    setMeta("validation_" + stage + "_errors", std::to_string(report.errors));
}

std::optional<ValidationReport> DatabaseWriter::loadValidation(const std::string& stage)
{
    ValidationReport r;
    auto count = [&](const char* what) -> uint64_t {
        auto st = db_.prepare("SELECT value FROM Meta WHERE key = ?");
        st.bind(1, "validation_" + stage + "_" + what);
        return st.step() ? std::strtoull(st.columnText(0).c_str(), nullptr, 10) : 0;
    };
    r.checks = count("checks");
    r.passed = count("passed");
    r.warnings = count("warnings");
    r.errors = count("errors");
    auto st = db_.prepare("SELECT severity, category, message, plugin, form_id, cause FROM ValidationResults "
                          "WHERE stage = ? ORDER BY id");
    st.bind(1, stage);
    while (st.step()) {
        ValidationIssue is;
        const std::string sev = st.columnText(0);
        is.severity = sev == severityName(Severity::Error)     ? Severity::Error
                      : sev == severityName(Severity::Warning) ? Severity::Warning
                                                               : Severity::Info;
        is.category = st.columnText(1);
        is.message = st.columnText(2);
        is.plugin = st.columnText(3);
        is.formId = st.columnText(4);
        is.cause = st.columnText(5);
        r.issues.push_back(std::move(is));
    }
    if (r.issues.empty() && r.checks == 0)
        return std::nullopt;
    return r;
}

namespace {

// The values of one RecordAssets row, as writeAssetTrace writes them and assetTraceHash hashes them.
template <class F>
void forEachAssetRow(const CompiledOutput& compiled, const AssetTrace& trace, F&& row)
{
    for (const auto& a : trace.assets) {
        const auto& e = compiled.records[a.record];
        row(compiled.outputName(e.output), formatFormId(e.rawFormId), e.editorId, a,
            std::string_view(!a.found ? "Missing" : a.loose ? "Loose" : "Archive"));
    }
}

} // namespace

uint64_t DatabaseWriter::assetTraceHash(const CompiledOutput& compiled, const AssetTrace& trace)
{
    uint64_t h = fnv1a64(nullptr, 0);
    auto text = [&](std::string_view v) {
        h = fnv1a64(v.data(), v.size(), h);
        h = fnv1a64("\x1f", 1, h);
    };
    forEachAssetRow(compiled, trace, [&](const std::string& output, const std::string& formId,
                                         const std::string& editorId, const TracedAsset& a, std::string_view kind) {
        for (std::string_view v : {std::string_view(output), std::string_view(formId), std::string_view(editorId),
                                   std::string_view(a.path), std::string_view(a.role), std::string_view(a.via), kind,
                                   std::string_view(a.mod), std::string_view(a.archive),
                                   std::string_view(a.archiveOwner), std::string_view(a.physical)})
            text(v);
        const uint8_t flags = (a.found ? 1 : 0) | (a.needsRegistration ? 2 : 0);
        h = fnv1a64(&flags, 1, h);
    });
    const size_t counts[] = {trace.assets.size(), trace.missing};
    return fnv1a64(counts, sizeof(counts), h);
}

void DatabaseWriter::writeAssetTrace(const CompiledOutput& compiled, const AssetTrace& trace)
{
    Transaction tx(db_);
    BulkWrite bulk(db_, {"RecordAssets"});
    db_.exec("DELETE FROM RecordAssets;");
    auto st = db_.prepare("INSERT INTO RecordAssets(output_plugin, form_id, editor_id, asset_path, role, via, found, "
                          "source_kind, origin_mod, archive, archive_owner, physical, needs_registration) "
                          "VALUES(?,?,?,?,?,?,?,?,?,?,?,?,?)");
    forEachAssetRow(compiled, trace, [&](const std::string& output, const std::string& formId,
                                         const std::string& editorId, const TracedAsset& a, std::string_view kind) {
        st.bind(1, output)
            .bind(2, formId)
            .bind(3, editorId)
            .bind(4, a.path)
            .bind(5, a.role)
            .bind(6, a.via)
            .bind(7, a.found ? 1 : 0)
            .bind(8, std::string(kind))
            .bind(9, a.mod)
            .bind(10, a.archive)
            .bind(11, a.archiveOwner)
            .bind(12, a.physical)
            .bind(13, a.needsRegistration ? 1 : 0);
        st.run();
    });
    bulk.finish();
    tx.commit();
    setMeta("traced_assets", std::to_string(trace.assets.size()));
    setMeta("missing_assets", std::to_string(trace.missing));
}

void DatabaseWriter::saveSnapshot(const std::string& kind, const InstallSnapshot& snapshot)
{
    db_.prepare("INSERT OR REPLACE INTO Snapshots(kind, created, data) VALUES(?,?,?)")
        .bind(1, kind)
        .bind(2, static_cast<int64_t>(snapshot.created))
        .bind(3, snapshot.toJson().dump(0))
        .run();
}

std::optional<std::string> DatabaseWriter::meta(const std::string& key)
{
    auto st = db_.prepare("SELECT value FROM Meta WHERE key = ?");
    st.bind(1, key);
    if (!st.step())
        return std::nullopt;
    return st.columnText(0);
}

std::optional<InstallSnapshot> DatabaseWriter::loadSnapshot(const std::string& kind)
{
    auto st = db_.prepare("SELECT data FROM Snapshots WHERE kind = ?");
    st.bind(1, kind);
    if (!st.step())
        return std::nullopt;
    try {
        return InstallSnapshot::fromJson(json::Value::parse(st.columnText(0)));
    } catch (const std::exception& e) {
        spdlog::warn("Ignoring unreadable {} snapshot: {}", kind, e.what());
        return std::nullopt;
    }
}

void DatabaseWriter::writeInactivePreview(const std::vector<InactivePreviewRow>& rows)
{
    Transaction tx(db_);
    db_.exec("DELETE FROM InactivePreview;");
    auto st = db_.prepare("INSERT OR REPLACE INTO InactivePreview(plugin, records, new_records, overrides, conflicts, "
                          "conflicts_with, missing_masters, likely_compiles, reason) VALUES(?,?,?,?,?,?,?,?,?)");
    for (const auto& r : rows) {
        std::vector<std::string> with;
        for (const auto& [name, n] : r.conflictsWith)
            with.push_back(name + " (" + std::to_string(n) + ")");
        st.bind(1, r.name)
            .bind(2, static_cast<int64_t>(r.records))
            .bind(3, static_cast<int64_t>(r.newRecords))
            .bind(4, static_cast<int64_t>(r.overrides))
            .bind(5, static_cast<int64_t>(r.conflicts))
            .bind(6, join(with, ", "))
            .bind(7, join(r.missingMasters, ", "))
            .bind(8, r.likelyCompiles ? 1 : 0)
            .bind(9, r.reason)
            .run();
    }
    tx.commit();
}

void DatabaseWriter::writeChanges(const ChangeReport& r)
{
    {
        Transaction tx(db_);
        db_.exec("DELETE FROM Changes;");
        auto st = db_.prepare("INSERT INTO Changes(category, kind, name, detail, affects_build) VALUES(?,?,?,?,?)");
        for (const auto& i : r.items)
            st.bind(1, i.category).bind(2, i.kind).bind(3, i.name).bind(4, i.detail).bind(5, i.affectsBuild ? 1 : 0).run();
        tx.commit();
    }
    setMeta("build_status", buildStatusName(r.status));
    setMeta("build_checked", std::to_string(r.checkedTime));
    setMeta("build_reference", std::to_string(r.referenceTime));
    setMeta("changes_new_mods", std::to_string(r.newMods));
    setMeta("changes_removed_mods", std::to_string(r.removedMods));
    setMeta("changes_updated_mods", std::to_string(r.updatedMods));
    setMeta("changes_added_plugins", std::to_string(r.addedPlugins));
    setMeta("changes_removed_plugins", std::to_string(r.removedPlugins));
    setMeta("changes_updated_plugins", std::to_string(r.updatedPlugins));
    setMeta("changes_archives", std::to_string(r.archiveChanges));
    setMeta("changes_load_order", std::to_string(r.loadOrderChanges));
    setMeta("changes_affected_types", join(r.affectedRecordTypes, " "));
    setMeta("changes_unaffected_types", join(r.unaffectedRecordTypes, " "));
    setMeta("changes_reasons", join(r.reasons, "\n"));
    setMeta("changes_save_warnings", join(r.saveWarnings, "\n"));
}

std::vector<std::string> DatabaseWriter::resolutionStrings()
{
    std::vector<std::string> out;
    auto st = db_.prepare("SELECT origin_plugin, object_id, winner_plugin FROM UserResolutions");
    while (st.step())
        out.push_back(st.columnText(0) + ":" + std::to_string(st.columnInt(1)) + "=" + st.columnText(2));
    return out;
}

void DatabaseWriter::saveResolution(const std::string& originPlugin, uint32_t objectId, const std::string& winnerPlugin)
{
    db_.prepare("INSERT OR REPLACE INTO UserResolutions(origin_plugin, object_id, winner_plugin) VALUES(?,?,?)")
        .bind(1, originPlugin)
        .bind(2, objectId)
        .bind(3, winnerPlugin)
        .run();
}

void DatabaseWriter::clearResolution(const std::string& originPlugin, uint32_t objectId)
{
    db_.prepare("DELETE FROM UserResolutions WHERE origin_plugin = ? AND object_id = ?")
        .bind(1, originPlugin)
        .bind(2, objectId)
        .run();
}

std::vector<std::tuple<std::string, uint32_t, std::string>> DatabaseWriter::resolutionRows()
{
    std::vector<std::tuple<std::string, uint32_t, std::string>> out;
    auto st = db_.prepare(
        "SELECT origin_plugin, object_id, winner_plugin FROM UserResolutions ORDER BY origin_plugin, object_id");
    while (st.step())
        out.emplace_back(st.columnText(0), static_cast<uint32_t>(st.columnInt(1)), st.columnText(2));
    return out;
}

void DatabaseWriter::clearResolutions()
{
    db_.exec("DELETE FROM UserResolutions");
}

std::unordered_map<uint64_t, PluginIndex> DatabaseWriter::loadResolutions(const Session& session)
{
    std::unordered_map<uint64_t, PluginIndex> out;
    auto st = db_.prepare("SELECT origin_plugin, object_id, winner_plugin FROM UserResolutions");
    while (st.step()) {
        auto origin = session.findPlugin(st.columnText(0));
        auto winner = session.findPlugin(st.columnText(2));
        if (!origin || !winner)
            continue;
        FormKey k{origin->index, static_cast<uint32_t>(st.columnInt(1))};
        out[k.packed()] = winner->index;
    }
    return out;
}

void DatabaseWriter::writeAutoMerge(const Session& session, const AutoMergeReport* report, const CompiledOutput* compiled)
{
    Transaction tx(db_);
    db_.exec("DELETE FROM AutoMergePlugins; DELETE FROM AutoMergeFiles;");
    setMeta("auto_merge_enabled", report ? "1" : "0");
    if (!report) {
        tx.commit();
        return;
    }
    auto pl = db_.prepare("INSERT INTO AutoMergePlugins(plugin_id, plugin, files, status, reason) VALUES(?,?,?,?,?)");
    for (const auto& [p, files] : report->filesOf) {
        std::string reason;
        for (size_t i : files)
            if (!report->files[i].problem.empty()) {
                reason = report->files[i].path + ": " + report->files[i].problem;
                break;
            }
        auto kept = report->keptOut.find(p);
        if (kept != report->keptOut.end())
            reason = kept->second;
        const char* status = !report->relinkable.count(p)              ? "Kept out"
                             : kept != report->keptOut.end()           ? "Kept out by a failed check"
                             : compiled && compiled->isCompiled(p) ? "Compiled and relinked"
                                                                       : "Relinkable";
        pl.bind(1, p).bind(2, session.pluginName(p)).bind(3, static_cast<uint64_t>(files.size())).bind(4, status).bind(5, reason);
        pl.run();
    }
    auto fl = db_.prepare("INSERT INTO AutoMergeFiles(path, mod, kind, plugins, calls, pairs, mentions, problem, result) "
                          "VALUES(?,?,?,?,?,?,?,?,?)");
    for (const auto& f : report->files) {
        std::vector<std::string> names;
        for (PluginIndex p : f.plugins)
            names.push_back(session.pluginName(p));
        std::string result = !f.problem.empty()     ? "Not relinkable"
                             : !f.validation.empty() ? "Check failed: " + f.validation
                             : f.cls == ReferenceClass::Safe ? "Nothing to change (safe)"
                             : f.written ? "Relinked: " + std::to_string(f.changedCalls) + " calls, " +
                                               std::to_string(f.changedPairs) + " pairs, " + std::to_string(f.renamed) +
                                               " names"
                                         : "Relinkable";
        for (const auto& n : f.notes)
            result += "; " + n;
        fl.bind(1, f.path)
            .bind(2, f.mod)
            .bind(3, relinkKindName(f.kind))
            .bind(4, join(names, ", "))
            .bind(5, static_cast<uint64_t>(f.formCalls))
            .bind(6, static_cast<uint64_t>(f.pairs))
            .bind(7, static_cast<uint64_t>(f.mentions))
            .bind(8, f.problem)
            .bind(9, result);
        fl.run();
    }
    tx.commit();
}

} // namespace fo4mx::db
