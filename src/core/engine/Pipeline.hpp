#pragma once

#include "engine/BuildComparison.hpp"
#include <map>
#include "engine/WorldCheck.hpp"
#include "diagnostics/SaveGame.hpp"
#include "engine/PatchPlan.hpp"
#include "assets/AssetScanner.hpp"
#include "db/Database.hpp"
#include "engine/Decisions.hpp"
#include "engine/AssetTracer.hpp"
#include "engine/AutoMerger.hpp"
#include "engine/CacheVersions.hpp"
#include "engine/InactivePreview.hpp"
#include "engine/BuildRecord.hpp"
#include "engine/BuildCache.hpp"
#include "engine/ChangeDetector.hpp"
#include "engine/CompilationEngine.hpp"
#include "engine/ConflictEngine.hpp"
#include "engine/DependencyEngine.hpp"
#include "engine/Exporter.hpp"
#include "engine/PluginScanner.hpp"
#include "engine/OutputRuns.hpp"
#include "engine/Session.hpp"
#include "engine/ValidationEngine.hpp"

#include <filesystem>
#include <functional>
#include <chrono>
#include <ctime>
#include <memory>
#include <optional>

namespace fo4mx {

// A callback held in the configuration. Configurations are compared (to decide whether a compilation can be
// reused), so it compares by whether one is set; the ones used here run at export time only.
template <class Signature>
struct ConfigHook : std::function<Signature> {
    using std::function<Signature>::function;
    using std::function<Signature>::operator=;
    bool operator==(const ConfigHook& other) const { return bool(*this) == bool(other); }
};

// Whether the results in the database (from an earlier session) still describe the install: the scan's
// snapshot of the mod space and the analysis's inputs, compared with the install as it is now
// (Pipeline::checkForChanges). Shown when the app reopens, so earlier results are used, not redone, while
// they hold, and never trusted once something they depend on changed.
struct WorkspaceStatus {
    bool checked = false;      // compared with the install in this session
    bool hasScan = false;      // a scan's results are in the database
    bool hasAnalysis = false;  // an analysis's results are in the database
    int64_t scannedAt = 0;     // when (Unix seconds)
    int64_t analysedAt = 0;
    bool recordsCurrent = false;  // no plugin, mod or load order change since the scan
    bool assetsCurrent = false;   // no archive or loose-file change since the scan
    bool analysisCurrent = false; // records current, and the analysis was made from this scan with these settings
    std::vector<ChangeItem> sinceScan; // what changed since the scan
    std::string analysisNote;          // why the analysis is out of date (empty: it is current, or none)
};

struct PipelineConfig {
    InstallConfig install;
    ScanOptions scan;
    AssetScanOptions assets;
    ConflictOptions conflicts;
    AnalysisOptions analysis;
    CompileOptions compile;
    ExportOptions exportOptions;
    std::filesystem::path databasePath; // empty = no database
    std::filesystem::path reportDirectory;
    bool useCache = true;               // incremental scans / analysis / compilation
    // Full Rebuild: from scratch. The build cache is emptied, the stored scan and analysis tables are written
    // again, and the previous build's FormID map and output count are not used, so FormIDs are assigned anew
    // (saves made with the previous build may not load). The plugins the last build compiled are still sources
    // (InstallConfig::sources decides). Off: an Update Build, which reuses all of them.
    bool fullRebuild = false;
    std::filesystem::path cachePath;    // default: next to the database
    // The build cache components' versions (tests simulate a component's code changing with another value).
    CacheVersions cacheVersions = CacheVersions::current();
    // The user's choices in the compatibility patch plan (JSON); default: next to the database.
    std::filesystem::path patchPlanDecisions;
    bool traceAssets = true;            // resolve the assets compiled records use
    // When validation finds records that cannot be written safely, keep their source plugins out of
    // compilation (and those records out of the patch) and compile again, instead of blocking export.
    bool autoIsolate = true;
    // Mod Organizer 2 with the output folder inside the mods folder: replace compiled plugins that
    // have archives with archive loaders so their archives keep their priority (no INI change).
    bool archiveLoaders = true;
    // Keep a plugin out of compilation when its archives, loaded from the INI list after switching
    // over, would no longer serve files they serve today (other archives would win them).
    bool keepArchivePriority = true;
    // Instead of keeping it out, keep each such file's winner by writing it loose into the output
    // folder (a loose file wins over every archive, as the archive did); a plugin needing more copies
    // than the limit is kept out.
    bool archiveWinnerCopies = true;
    size_t archiveWinnerCopyLimit = 2000;
    // The optional Diagnostic Recorder (F4SE plugin): when on, export puts it, ready to install, in
    // "Multiplexer Output\Diagnostic Recorder" (never inside the package's Data folder).
    bool diagnosticRecorder = false;
    std::filesystem::path diagnosticRecorderDll; // MultiplexerDiagnosticRecorder.dll (next to the application)
    // The optional Load Monitor (F4SE plugin that watches loading): when on, export puts it, ready to install,
    // in "Multiplexer Output\Load Monitor" (never inside the package's Data folder).
    bool loadMonitorPackage = false;
    std::filesystem::path loadMonitorDll, loadMonitorIni; // next to the application
    // The F4SE archive loader (MultiplexerArchiveLoader.dll, next to the application): when on, compiled
    // plugins' archives are not limited by the 1,023 characters the game reads of SResourceArchiveList2.
    // Export ships the DLL and the full list (Data\F4SE\Plugins\MultiplexerArchives.txt) in the package;
    // the game must be started through F4SE. Only on Fallout 4 1.10.163, where it was tested.
    bool f4seArchiveLoader = false;
    std::filesystem::path archiveLoaderDll;
    // Editor IDs of the base-game masters from an independent tool (next to the application): the
    // Definition Check compares this app's reading of those plugins with it. Optional.
    std::filesystem::path formIdReference;
    // Tests: runs after the export's new folder is created, before the export writes anything.
    ConfigHook<void(const std::filesystem::path& outputDirectory)> beforeExportWrite;
    // Record definitions to use instead of the runtime profile's (tests, trial catalogues). Not owned.
    const RecordDefinitions* definitions = nullptr;
    bool operator==(const PipelineConfig&) const = default;
};

// Runs the compiler stages in order and keeps every intermediate result:
// Scan -> Analyse -> (Resolve, Merge, Rewrite, Compile) -> Validate -> Export.
class Pipeline {
public:
    explicit Pipeline(PipelineConfig config);
    ~Pipeline();

    PipelineConfig& config() { return config_; }
    const PipelineConfig& config() const { return config_; }
    Session& session() { return *session_; }
    const Session& session() const { return *session_; }

    void scan(ProgressSink& progress = nullProgress());
    void analyse(ProgressSink& progress = nullProgress());
    // Resolve, merge, rewrite, compile and validate in memory. Returns false on critical validation failures.
    bool compile(ProgressSink& progress = nullProgress());
    // The last compile() kept the compilation before it (FormID changes accepted, nothing else changed).
    bool reusedCompile() const { return reusedCompile_; }
    // Writes plugins and side files, re-validates them and writes reports.
    ExportResult exportOutputs(ProgressSink& progress = nullProgress());
    // Written in the package folder when an export fails (removed by the next successful one).
    static constexpr const char* kBuildFailedMarker = "MULTIPLEXER_BUILD_FAILED.txt";
    std::vector<std::filesystem::path> writeReports(const std::filesystem::path& directory);
    // Where a compilation that stops on blocking errors writes its reports (it is not exported): beside the
    // results database. Empty without a database. Emptied when a later compilation passes.
    static std::filesystem::path stoppedReportsDirectory(const PipelineConfig& config);
    // The build history (BuildHistory.hpp) beside the results database; empty without a database.
    static std::filesystem::path buildHistoryFile(const PipelineConfig& config);
    // Plugins in compile.allowReturn that are not installed at all any more (after a scan): nothing to allow.
    std::vector<std::string> allowedBackNotInstalled() const;
    // Decodes every record of the supported types and reports layouts that look wrong.
    DefinitionCheck checkDefinitions(const std::vector<Signature>& types = {}, ProgressSink& progress = nullProgress());

    // Compares the mod space with the last exported build without a full scan.
    ChangeReport checkForChanges(ProgressSink& progress = nullProgress());
    // Before a rebuild: whether the memory free now covers what the last build needed (its recorded peak against
    // the commit free on Windows). Empty when it does or cannot be told; otherwise a warning, also logged.
    std::string memoryForecast();
    // The build cache's file (empty when the cache is off), and compacting it: closes it first (reopened when
    // next needed).
    std::filesystem::path cacheFile() const;
    void compactCache();
    // Free disk space for what a build (writing the results and the cache) and an export (a new export folder,
    // the size of `lastExport` or 1 GB) need, on each drive; empty when it fits. `exportRoot` empty: no export.
    std::string diskForecast(bool build, const std::filesystem::path& exportRoot,
                             const std::filesystem::path& lastExport) const;
    // What an Update Build or a Full Rebuild would read, and the save it may affect, from plugins.txt, the plugin
    // headers and the newest save (well under a second): shown before they start. Leaves the results as they are.
    struct BuildPreview {
        std::vector<std::string> enabled;       // enabled now: read either way
        std::vector<std::string> switchedOff;   // listed but switched off: read with all plugins only
        std::vector<std::string> newSinceBuild; // of those, not in the last build
        std::vector<std::string> compiledOff;   // the last build compiled them, switched off: left out by enabled only
        bool hasBuild = false;
        std::filesystem::path savesFolder;
        std::filesystem::path saveBackupRoot; // where save_backup::run copies saves
        std::filesystem::path newestSave;     // empty: none found
        std::string saveDescription;          // "your latest save (Nora, level 41, Sanctuary, saved 2026-12-17 21:20)"
        bool saveUsesBuild = false;           // it lists the last build's outputs: made with that build
    };
    BuildPreview previewBuild();
    // New records the previous build placed, by the plugin they come from (lowercase name): what saves made with
    // that build lose of a plugin that returns to the load order. Read from its FormID map (kept while the file
    // is unchanged); empty without one.
    const std::map<std::string, size_t>& previousRecordsBySource();
    const ChangeReport& changes() const { return changes_; }
    // Set by checkForChanges: whether the database's earlier results still describe the install.
    const WorkspaceStatus& workspace() const { return workspace_; }
    // The build cache in use (null without one): its components' state and this run's counters.
    const BuildCache* cache() const { return cache_.get(); }
    // What each inactive plugin would bring if enabled (empty unless ScanOptions::previewInactive).
    const std::vector<InactivePreviewRow>& inactivePreview() const { return inactivePreview_; }
    const AssetTrace& assetTrace() const { return assetTrace_; }
    const std::vector<ArchivePriorityChange>& archivePriorityChanges() const { return archiveChanges_; }
    BuildCache* cache() { return cache_.get(); }
    uint64_t currentSettingsHash() const;

    bool scanned() const { return session_->scanned; }
    bool analysed() const { return conflicts_.has_value(); }
    bool compiled() const { return compiled_.has_value(); }

    const ConflictReport* conflicts() const { return conflicts_ ? &*conflicts_ : nullptr; }
    // The reviewable compatibility patch plan, built after Analyse from the conflicts and saved choices.
    const PatchPlan* patchPlan() const { return plan_ ? &*plan_ : nullptr; }
    const PlanDecisions& planDecisions() const { return planDecisions_; }
    std::filesystem::path planDecisionsPath() const;
    // Records the user's choice for one change (nullopt: back to the default), saves it and rebuilds the plan
    // (pointers into the previous plan are invalidated).
    void setPlanDecision(FormKey record, const std::string& changeId, std::optional<PlanAction> action);
    // Accepts the automatic choice for the changes that wait for one (of `record`, or of every record): each is
    // recorded as "keep the winner's value", which is what compiling does with an undecided change, so the build
    // stays the same and the records no longer wait. Saved once; returns how many changes were decided.
    size_t acceptAutomatic(std::optional<FormKey> record = std::nullopt);
    // The user's choices (conflict winners, patch plan choices, excluded plugins) as a decisions file
    // (engine/Decisions.hpp), written into every export and exported or imported on demand.
    DecisionsFile decisions();
    void exportDecisions(const std::filesystem::path& file);
    // Applies a decisions file: its choices are added to the saved ones (`replace`: the saved ones are cleared
    // first). Plan choices take effect at once; conflict winners at the next Analyse. Throws on a file that does
    // not read.
    DecisionsImport importDecisions(const std::filesystem::path& file, bool replace = false);
    // Writes the choices to the decisions backup beside the database (engine/DatabaseRecovery.hpp), which puts
    // them back if the database is ever damaged. Called after every change to them; never throws.
    void backupDecisions();
    // What opening the results database found ("" normally; see checkResultsDatabase).
    const std::string& databaseNotice() const { return databaseNotice_; }
    // After a task failed with `error`: when it says the results database is damaged, closes it, sets it aside
    // and makes it anew with the user's choices (recoverResultsDatabase). Returns the notice, "" otherwise.
    std::string recoverDatabase(const std::string& error);
    const DependencyReport* dependencies() const { return dependencies_ ? &*dependencies_ : nullptr; }
    const CompiledOutput* compiledOutput() const { return compiled_ ? &*compiled_ : nullptr; }
    const ValidationReport* validation() const { return validation_ ? &*validation_ : nullptr; }
    // For the Validation Report: the compile validation plus the latest definition check (its
    // findings are never errors). Null when neither has run.
    const ValidationReport* reportValidation() const;
    const std::optional<ExportResult>& exportResult() const { return exported_; }
    // Advanced Users Auto-Merger results (null when it is off or before Analyse).
    const AutoMergeReport* autoMerge() const { return autoMerge_ ? &*autoMerge_ : nullptr; }
    // This compile compared with the previous build (when there is one).
    const BuildComparison* comparison() const { return comparison_ ? &*comparison_ : nullptr; }
    // When the latest compilation in this session finished (0: none).
    std::time_t compiledAt() const { return compiledAt_; }
    // Previs and precombine check of the load order as it stands (scans first when nothing is scanned).
    const WorldCheckResult& checkWorld(ProgressSink& progress = nullProgress());
    const WorldCheckResult* worldCheck() const { return worldCheck_ ? &*worldCheck_ : nullptr; }
    // What a save is checked against: the load order after this compile when there is one, else now.
    diagnostics::SaveCheckInput saveCheckInput() const;
    // What the newest save loses with the build just compiled, by plugin (diagnostics::formatSaveLoss); empty
    // when nothing is compiled, no save is found, or it loses no records.
    std::string newestSaveLoss() const;

    // "Ready to test?": what the testing guide asks for before Apply to Game, each Pass, Warn or Fail with why.
    // `save`: a save to check against the build (the newest by default; none checked when empty).
    struct ReadinessItem {
        enum class State { Pass, Warn, Fail } state = State::Pass;
        std::string title;
        std::string detail;
    };
    struct Readiness {
        std::vector<ReadinessItem> items;
        bool ready() const
        {
            for (const auto& i : items)
                if (i.state == ReadinessItem::State::Fail)
                    return false;
            return true;
        }
        std::string format() const;
    };
    Readiness readiness(const std::filesystem::path& save) const;
    db::Database* database() { return db_ ? db_.get() : nullptr; }

    // Re-evaluate eligibility after the user changes exclusions (no rescan needed).
    void refreshEligibility();

    // The latest finished export, reopened after a scan (restoreLastBuild): enough to Apply it without compiling
    // again. When the load order or settings changed since, it is still reopened with its rebuildReasons (Apply is
    // then not recommended). Null when there is none, or its files or compiled plugins are gone (restoreProblem
    // says why, restoreDetails lists what).
    const RestoredBuild* restoredBuild() const { return restored_ ? &*restored_ : nullptr; }
    const std::string& restoreProblem() const { return restoreProblem_; }
    const std::vector<std::string>& restoreDetails() const { return restoreDetails_; }
    // Checks the latest finished export against the scanned load order and its own files, and reopens it
    // when everything still matches (scan() calls it). Returns whether a build was reopened.
    bool restoreLastBuild();

    // The build Apply to Game works on: this session's compiled and exported build, else the reopened one.
    struct ApplySource {
        const CompiledOutput* compiled = nullptr;
        const ExportResult* exported = nullptr;
        const ValidationReport* validation = nullptr;
        bool restored = false;
        explicit operator bool() const { return compiled && exported; }
    };
    ApplySource applySource() const;
    // Why Pre-Check recommends a rebuild of the build Apply to Game works on: the load order or settings changed
    // since it was made. Applying it is allowed but not recommended. Empty when it still fits (or there is none).
    std::vector<std::string> rebuildRecommended() const;

    // The folder holding the exports (where Apply to Game records what it changed, for Switch back).
    std::filesystem::path outputRoot() const;
    // Where exports go (the Output folder setting, or the mod manager's own folder of mods when exporting
    // straight into it).
    output::Location outputLocation() const;
    // Where exports are looked for: outputLocation() first, then where the other export choice (package
    // or straight into the mod manager) puts them, so changing it keeps the previous build.
    std::vector<output::Location> exportLocations() const;

private:
    // The session merges the WholeTypeMerge types too when the option is on (before analysis and compile).
    void applyWholeTypeMerges();
    // This app's own files that stay open while it runs (results database, build cache): never moved
    // to an output backup and never packaged, even when they sit in the output folder.
    std::vector<std::filesystem::path> workingFiles() const;
    // The latest finished export's folder of build records (FormID map, copy lists; empty: none), and
    // where the next export will write.
    std::filesystem::path previousBuildDirectory() const;
    std::filesystem::path pendingOutputDirectory() const;
    // The Mod Organizer 2 mod the next export writes into (archive loaders and master placeholders are
    // written only there); empty, with the reason in `off`, when there is none.
    std::string loaderMod(std::string* off) const;
    // The analysis options, with whether master placeholders are possible for the next export.
    AnalysisOptions analysisOptions() const;
    void markBuildFailed(const std::filesystem::path& directory, const std::filesystem::path& packageRoot,
                         const std::vector<std::filesystem::path>& written, const std::string& reason);

    void openDatabase();
    void openCache();
    void forgetEarlierWork(); // Full Rebuild: empties the build cache and the stored table keys
    // Hands the session and every result made from it to a background thread to free, leaving a new empty
    // session (a large load order holds millions of records: freeing them took a noticeable time at the
    // start of each scan and when the app replaced its pipeline).
    void releaseResults();
    // The plugin selection for change detection: the analysis options' and the plugins kept switched off.
    std::vector<std::string> selectionKey() const;
    static std::vector<std::string> saveWarnings(const InstallSnapshot& build, const InstallSnapshot& current,
                                                 const ChangeReport& report);
    ChangeReport finishChangeReport(const std::optional<InstallSnapshot>& build, InstallSnapshot current,
                                    uint64_t settings,
                                    bool recordsCurrent = false);

    PipelineConfig config_;
    std::unique_ptr<Session> session_;
    std::string databaseNotice_;
    std::unique_ptr<db::Database> db_;
    std::optional<ConflictReport> conflicts_;
    std::optional<PatchPlan> plan_;
    PlanDecisions planDecisions_;
    void writeReviewState(); // ConflictReview, from the plan
    std::optional<DependencyReport> dependencies_;
    std::optional<CompiledOutput> compiled_;
    std::optional<ValidationReport> validation_;
    mutable std::optional<ValidationReport> definitionCheck_; // latest definition check's findings
    std::optional<ValidationReport> candidateCheck_;          // this analysis's check of the Candidate types
    mutable std::optional<ValidationReport> reportValidation_;
    std::vector<ArchivePriorityChange> archiveChanges_;
    std::optional<ExportResult> exported_;
    std::optional<RestoredBuild> restored_;
    std::string restoreProblem_;
    std::vector<std::string> restoreDetails_;
    std::optional<AutoMergeReport> autoMerge_;
    std::optional<BuildComparison> comparison_;
    std::optional<WorldCheckResult> worldCheck_;
    std::unique_ptr<BuildCache> cache_;
    std::time_t compiledAt_ = 0;
    std::chrono::steady_clock::time_point compileStarted_ = std::chrono::steady_clock::now();
    void recordInHistory(bool ok);
    AssetTrace assetTrace_;
    ChangeReport changes_;
    WorkspaceStatus workspace_;
    // What the analysis depends on besides the scan: the plugins chosen or excluded, the record definitions
    // and the conflict resolutions (not the compile settings: they change the build, not the analysis).
    std::string analysisInputsKey();
    // The configuration of the last compilation (acceptance of FormID changes left out), cleared by
    // anything else that shapes a compilation; and the FormID Stability error that stopped it, if one did.
    std::optional<PipelineConfig> lastCompileInputs_;
    std::optional<size_t> formIdGate_;
    std::filesystem::path recordsBySourceFile_;
    std::filesystem::file_time_type recordsBySourceTime_{};
    std::map<std::string, size_t> recordsBySource_;
    bool reusedCompile_ = false;
    std::string formIdGateText_;
    void prepareCompileConfig();
    PipelineConfig compileInputs() const;
    bool finishCompile();
    std::vector<InactivePreviewRow> inactivePreview_;
};

} // namespace fo4mx
