#pragma once

#include "db/Database.hpp"
#include "engine/AutoMerger.hpp"
#include "engine/AssetTracer.hpp"
#include "engine/ChangeDetector.hpp"
#include "engine/CompilationEngine.hpp"
#include "engine/ConflictEngine.hpp"
#include "engine/DependencyEngine.hpp"
#include "engine/InactivePreview.hpp"
#include "engine/Session.hpp"
#include "engine/ValidationEngine.hpp"

#include <tuple>
#include "util/Progress.hpp"

#include <optional>
#include <string>
#include <unordered_map>

namespace fo4mx::db {

// Persists engine results so the UI and reports can query them with SQL.
class DatabaseWriter {
public:
    explicit DatabaseWriter(Database& db) : db_(db) {}

    void initSchema();
    void setMeta(const std::string& key, const std::string& value);
    std::optional<std::string> meta(const std::string& key);

    void writeScan(const Session& session, ProgressSink& progress = nullProgress());
    // Hash of every row and meta value writeScan writes for this session (a few seconds against minutes of
    // writing): the scan tables are kept while it, and the code that writes them, are unchanged.
    static uint64_t scanContentHash(const Session& session);
    void writeAnalysis(const Session& session, const ConflictReport& conflicts, const DependencyReport& deps,
                       ProgressSink& progress = nullProgress());
    void writeCompilation(const Session& session, const CompiledOutput& compiled);
    void writeValidation(const std::string& stage, const ValidationReport& report, bool clearPrevious);
    // The findings and counts of a stage written earlier (the definition check survives a new scan).
    std::optional<ValidationReport> loadValidation(const std::string& stage);
    // Advanced Users Auto-Merger results (report null: the Auto-Merger is off, tables are cleared).
    void writeAutoMerge(const Session& session, const AutoMergeReport* report, const CompiledOutput* compiled);
    void updatePlugins(const Session& session);
    void writeAssetTrace(const CompiledOutput& compiled, const AssetTrace& trace);

    // Mod space snapshots ("scan", "build") and the latest change report.
    void saveSnapshot(const std::string& kind, const InstallSnapshot& snapshot);
    std::optional<InstallSnapshot> loadSnapshot(const std::string& kind);
    void writeChanges(const ChangeReport& report);
    // Replaces the inactive-plugin preview (empty: the scan did not preview).
    void writeInactivePreview(const std::vector<InactivePreviewRow>& rows);
    std::vector<std::string> resolutionStrings();

    // User decisions survive rescans because they are keyed by plugin name.
    void saveResolution(const std::string& originPlugin, uint32_t objectId, const std::string& winnerPlugin);
    void clearResolution(const std::string& originPlugin, uint32_t objectId);
    std::unordered_map<uint64_t, PluginIndex> loadResolutions(const Session& session);
    // Every saved resolution as stored: origin plugin, object ID, winner (by name, sorted).
    std::vector<std::tuple<std::string, uint32_t, std::string>> resolutionRows();
    void clearResolutions();

private:
    void writePlugins(const Session& session);
    Database& db_;
};

} // namespace fo4mx::db
