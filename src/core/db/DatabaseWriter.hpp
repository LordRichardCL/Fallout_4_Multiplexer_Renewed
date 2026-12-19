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

    // The scan's tables in four parts, each written (or kept) on its own: records (Forms, Records,
    // OverrideChains), archives, assets (Assets, AssetSources) and name references.
    enum ScanPart : unsigned { ScanRecords = 1, ScanArchives = 2, ScanAssets = 4, ScanReferences = 8, ScanAll = 15 };
    static const char* scanPartName(ScanPart part);
    // Writes the parts given (their tables emptied first) and the scan's meta values, which are always written.
    void writeScan(const Session& session, ProgressSink& progress = nullProgress(), unsigned parts = ScanAll);
    // Hash of every row writeScan writes for one part (a few seconds for all of them against minutes of
    // writing): a part's tables are kept while its hash, and the code that writes them, are unchanged.
    struct ScanHashes {
        uint64_t records = 0, archives = 0, assets = 0, references = 0;
        uint64_t of(ScanPart part) const;
    };
    static ScanHashes scanContentHashes(const Session& session);
    // All parts in one value.
    static uint64_t scanContentHash(const Session& session);
    // The analysis's two large parts, each written (or kept) on its own: conflicts (Conflicts, ConflictFields,
    // ConflictPlugins) and dependencies (one row per record reference). The plugins, the dependency issues,
    // the eligibility blockers and the counts are always written.
    enum AnalysisPart : unsigned { AnalysisConflicts = 1, AnalysisDependencies = 2, AnalysisAll = 3 };
    static const char* analysisPartName(AnalysisPart part);
    void writeAnalysis(const Session& session, const ConflictReport& conflicts, const DependencyReport& deps,
                       ProgressSink& progress = nullProgress(), unsigned parts = AnalysisAll);
    struct AnalysisHashes {
        uint64_t conflicts = 0, dependencies = 0;
        uint64_t of(AnalysisPart part) const;
    };
    static AnalysisHashes analysisContentHashes(const Session& session, const ConflictReport& conflicts);
    void writeCompilation(const Session& session, const CompiledOutput& compiled);
    void writeValidation(const std::string& stage, const ValidationReport& report, bool clearPrevious);
    // The findings and counts of a stage written earlier (the definition check survives a new scan).
    std::optional<ValidationReport> loadValidation(const std::string& stage);
    // Advanced Users Auto-Merger results (report null: the Auto-Merger is off, tables are cleared).
    void writeAutoMerge(const Session& session, const AutoMergeReport* report, const CompiledOutput* compiled);
    void updatePlugins(const Session& session);
    void writeAssetTrace(const CompiledOutput& compiled, const AssetTrace& trace);
    // Hash of every row writeAssetTrace writes (from the same values), so an unchanged trace keeps its table.
    static uint64_t assetTraceHash(const CompiledOutput& compiled, const AssetTrace& trace);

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
