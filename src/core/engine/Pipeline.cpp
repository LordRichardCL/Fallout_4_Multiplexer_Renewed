#include "engine/Pipeline.hpp"

#include "engine/CopiedFiles.hpp"

#include "engine/BuildHistory.hpp"
#include "engine/DiskSpace.hpp"
#include "engine/PluginScanner.hpp"
#include "engine/SaveBackup.hpp"
#include "util/BackgroundFree.hpp"
#include "util/Log.hpp"
#include "diagnostics/SaveGame.hpp"
#include "engine/CacheVersions.hpp"
#include "engine/SlotUsage.hpp"

#include <chrono>

#include "assets/AssetScanner.hpp"
#include "engine/CompilationResult.hpp"
#include "engine/Exporter.hpp"
#include "engine/PluginIni.hpp"
#include "engine/PostCompilation.hpp"
#include "engine/OutputRuns.hpp"
#include "reference/FormIdReference.hpp"
#include "util/FileTransaction.hpp"

#include "diagnostics/RecorderPackage.hpp"
#include "diagnostics/DiagHelpers.hpp"
#include "diagnostics/LoadMonitorLog.hpp"
#include "engine/WholeTypeMerge.hpp"
#include "diagnostics/HandleLimit.hpp"
#include "diagnostics/MemoryCheck.hpp"
#include "diagnostics/LastSession.hpp"
#include "diagnostics/PapyrusLog.hpp"
#include "diagnostics/RecorderLog.hpp"
#include "diagnostics/StartupCheck.hpp"

#include "db/DatabaseWriter.hpp"
#include "engine/CleaningEngine.hpp"
#include "engine/DatabaseRecovery.hpp"
#include "report/ReportGenerator.hpp"
#include "util/IniFile.hpp"
#include "util/Text.hpp"
#include "util/Version.hpp"

#include <algorithm>
#include <fstream>
#include <iterator>
#include <ctime>
#include <map>
#include <set>
#include <unordered_set>

#include <spdlog/spdlog.h>

namespace fo4mx {

namespace {

const RecordDefinitions& definitions(const PipelineConfig& config)
{
    return config.definitions ? *config.definitions : RecordDefinitions::get(config.install.runtime);
}

std::vector<std::string> conflictingMoves(const Session& s, const std::vector<std::string>& oldOrder,
                                          const std::vector<std::string>& newOrder, size_t limit);

} // namespace

Pipeline::Pipeline(PipelineConfig config)
    : config_(std::move(config)), session_(std::make_unique<Session>(definitions(config_)))
{
}

Pipeline::~Pipeline()
{
    try {
        releaseResults();
    } catch (...) {
        // freed here instead, as members
    }
}

void Pipeline::releaseResults()
{
    struct Held {
        std::unique_ptr<Session> session;
        std::optional<ConflictReport> conflicts;
        std::optional<PatchPlan> plan;
        std::optional<DependencyReport> dependencies;
        std::optional<CompiledOutput> compiled;
        std::optional<ValidationReport> validation;
        std::optional<AutoMergeReport> autoMerge;
        AssetTrace assetTrace;
    };
    auto held = std::make_unique<Held>();
    held->session = std::exchange(session_, std::make_unique<Session>(definitions(config_)));
    held->plan = std::exchange(plan_, std::nullopt); // points into the conflicts: they go together
    held->conflicts = std::exchange(conflicts_, std::nullopt);
    held->dependencies = std::exchange(dependencies_, std::nullopt);
    held->compiled = std::exchange(compiled_, std::nullopt);
    held->validation = std::exchange(validation_, std::nullopt);
    held->autoMerge = std::exchange(autoMerge_, std::nullopt);
    held->assetTrace = std::exchange(assetTrace_, AssetTrace{});
    freeInBackground(std::move(held));
}

void Pipeline::openDatabase()
{
    if (config_.databasePath.empty() || db_)
        return;
    // A damaged file is set aside and made anew, the user's choices put back (engine/DatabaseRecovery.hpp).
    if (const auto check = checkResultsDatabase(config_.databasePath); check.recovered)
        databaseNotice_ = check.notice();
    db_ = std::make_unique<db::Database>(config_.databasePath);
    db::DatabaseWriter(*db_).initSchema();
}

std::filesystem::path Pipeline::cacheFile() const
{
    if (!config_.useCache)
        return {};
    if (!config_.cachePath.empty())
        return config_.cachePath;
    return config_.databasePath.empty() ? std::filesystem::path() : BuildCache::defaultPathFor(config_.databasePath);
}

void Pipeline::compactCache()
{
    const auto file = cacheFile();
    if (file.empty())
        return;
    if (session_)
        session_->cache = nullptr;
    cache_.reset();
    BuildCache::compact(file);
    openCache();
    if (session_)
        session_->cache = cache_.get();
}

void Pipeline::openCache()
{
    if (!config_.useCache || cache_)
        return;
    auto path = config_.cachePath;
    if (path.empty()) {
        if (config_.databasePath.empty())
            return;
        path = BuildCache::defaultPathFor(config_.databasePath);
    }
    try {
        cache_ = std::make_unique<BuildCache>(path, config_.cacheVersions);
        return;
    } catch (const std::exception& e) {
        spdlog::warn("Build cache unreadable ({}): set aside and started anew", e.what());
    }
    // A damaged cache file is only lost work: moved aside (kept for a support request) and created again.
    std::error_code ec;
    auto aside = path;
    aside += ".unreadable";
    std::filesystem::remove(aside, ec);
    std::filesystem::rename(path, aside, ec);
    for (const char* suffix : {"-wal", "-shm", "-journal"}) {
        auto side = path;
        side += suffix;
        std::filesystem::remove(side, ec);
    }
    try {
        cache_ = std::make_unique<BuildCache>(path, config_.cacheVersions);
    } catch (const std::exception& e) {
        spdlog::warn("Build cache unavailable ({}); continuing without incremental reuse", e.what());
    }
}

void Pipeline::forgetEarlierWork()
{
    openCache();
    if (cache_)
        cache_->clear();
    if (db_) {
        using DW = db::DatabaseWriter;
        DW w(*db_);
        for (auto part : {DW::ScanRecords, DW::ScanArchives, DW::ScanAssets, DW::ScanReferences})
            w.setMeta(std::string("scan_key_") + DW::scanPartName(part), "");
        for (auto part : {DW::AnalysisConflicts, DW::AnalysisDependencies})
            w.setMeta(std::string("analysis_key_") + DW::analysisPartName(part), "");
        w.setMeta("asset_trace_key", "");
    }
    spdlog::info("Full Rebuild: the build cache was emptied and every result is worked out again; the previous "
                 "build's FormIDs are not kept");
}

std::vector<std::string> Pipeline::selectionKey() const
{
    auto key = config_.analysis.selectionKey();
    for (const auto& name : config_.install.keepSwitchedOff) // they are no longer sources
        key.push_back("off:" + toLower(name));
    if (config_.install.sources == PluginSources::AllListed) // switched-off plugins are sources too
        key.push_back("include-switched-off");
    else if (config_.install.sources == PluginSources::EnabledOnly) // the last build's plugins are not
        key.push_back("enabled-only");
    return key;
}

uint64_t Pipeline::currentSettingsHash() const
{
    return ChangeDetector::settingsHash(*session_, config_.compile, selectionKey());
}

namespace {

// "your latest save (Nora, level 41, Sanctuary, saved 2026-12-17 21:20)"
std::string describeSave(const diagnostics::SaveGameInfo& save)
{
    std::string text = "your latest save (" + (save.player.empty() ? std::string() : save.player + ", ") + "level " +
                       std::to_string(save.level) + (save.location.empty() ? std::string() : ", " + save.location);
    if (save.savedAt > 0) {
        const std::time_t t = static_cast<std::time_t>(save.savedAt);
        std::tm tm{};
#ifdef _WIN32
        localtime_s(&tm, &t);
#else
        localtime_r(&t, &tm);
#endif
        char when[32];
        std::strftime(when, sizeof when, "%Y-%m-%d %H:%M", &tm);
        text += std::string(", saved ") + when;
    }
    return text + ")";
}

} // namespace

Pipeline::BuildPreview Pipeline::previewBuild()
{
    log::StepTimer timer("Build preview: the plugins it would read and the newest save");
    BuildPreview out;
    openDatabase();
    std::optional<InstallSnapshot> build;
    if (db_)
        build = db::DatabaseWriter(*db_).loadSnapshot("build");
    out.hasBuild = build && build->isBuild;
    // Discovered as a build of all plugins would: each plugin is then marked by why it is read.
    Session session;
    auto config = config_.install;
    config.sources = PluginSources::AllListed;
    session.install = resolveInstall(config);
    populateVfs(session.install, session.vfs);
    std::set<std::string> inBuild; // read by the last build
    if (out.hasBuild) {
        for (const auto& name : build->compiledPlugins)
            session.reactivate.insert(toLower(name));
        for (const auto& p : build->plugins)
            if (p.active)
                inBuild.insert(toLower(p.name));
    }
    PluginScanner::discoverPlugins(session);
    for (PluginIndex li : session.listOrder) {
        const auto& p = session.plugins[li];
        if (p.generated || !p.error.empty() || p.implicit)
            continue;
        if (p.reactivated)
            out.compiledOff.push_back(p.name);
        else if (p.includedOff) {
            out.switchedOff.push_back(p.name);
            if (!inBuild.count(p.key))
                out.newSinceBuild.push_back(p.name);
        } else if (p.active)
            out.enabled.push_back(p.name);
    }
    // The newest save, and whether it was made with the last build (it lists that build's outputs).
    out.savesFolder = save_backup::savesFolder(session.install);
    out.saveBackupRoot = save_backup::backupRoot(session.install);
    if (!out.savesFolder.empty())
        out.newestSave = diagnostics::newestSave(out.savesFolder);
    if (!out.newestSave.empty())
        try {
            const auto save = diagnostics::readSaveGame(out.newestSave);
            out.saveDescription = describeSave(save);
            if (out.hasBuild) {
                std::set<std::string> outputs;
                for (const auto& o : build->outputs)
                    outputs.insert(toLower(o.name));
                for (const auto* list : {&save.plugins, &save.lightPlugins})
                    for (const auto& p : *list)
                        out.saveUsesBuild = out.saveUsesBuild || outputs.count(toLower(p));
            }
        } catch (const std::exception& e) {
            spdlog::debug("Build preview: could not read the newest save {}: {}", pathToUtf8(out.newestSave), e.what());
        }
    spdlog::info("Build preview: {} plugins enabled, {} listed but switched off ({} not in the last build), {} "
                 "compiled by the last build and switched off; newest save: {}",
                 out.enabled.size(), out.switchedOff.size(), out.newSinceBuild.size(), out.compiledOff.size(),
                 out.saveDescription.empty() ? std::string("none") : out.saveDescription +
                     (out.saveUsesBuild ? ", made with the last build" : ", not made with the last build"));
    return out;
}

const std::map<std::string, size_t>& Pipeline::previousRecordsBySource()
{
    std::filesystem::path map = config_.compile.previousFormMap;
    if (map.empty() && session_ && !session_->buildRecordsDirectory.empty())
        map = session_->buildRecordsDirectory / "Multiplexer_FormMap.tsv";
    std::error_code ec;
    const auto time = map.empty() ? std::filesystem::file_time_type{} : std::filesystem::last_write_time(map, ec);
    if (map.empty() || ec) {
        recordsBySource_.clear();
        recordsBySourceFile_.clear();
        return recordsBySource_;
    }
    if (map == recordsBySourceFile_ && time == recordsBySourceTime_)
        return recordsBySource_;
    log::StepTimer t("reading the previous build's records by plugin");
    recordsBySource_.clear();
    for (const auto& m : CompilationEngine::readFormMap(map))
        ++recordsBySource_[toLower(m.sourcePlugin)];
    recordsBySourceFile_ = map;
    recordsBySourceTime_ = time;
    return recordsBySource_;
}

// The build is in use when it replaces the plugins it compiled in the load order: saves are being made with it. A plugin
// it compiled that is gone now takes the records the build gave it out of the game on a rebuild (or, with the
// build kept, the outputs lose their master); one that was updated may have dropped some. Counted from the
// build's FormID map where it can be read.
std::vector<std::string> Pipeline::saveWarnings(const InstallSnapshot& build, const InstallSnapshot& current,
                                                const ChangeReport& report)
{
    std::vector<std::string> out;
    if (!current.buildInUse)
        return out;
    std::set<std::string> compiled;
    for (const auto& p : build.compiledPlugins)
        compiled.insert(toLower(p));
    std::vector<std::pair<std::string, bool>> affected; // name, removed
    for (const auto& i : report.items)
        if (i.category == "Plugin" && (i.kind == "Removed" || i.kind == "Updated") && compiled.count(toLower(i.name)))
            affected.emplace_back(i.name, i.kind == "Removed");
    if (affected.empty())
        return out;
    std::map<std::string, size_t> records; // records the build placed, by source plugin
    std::error_code ec;
    const auto map = utf8ToPath(build.outputDirectory) / "Multiplexer_FormMap.tsv";
    if (!build.outputDirectory.empty() && std::filesystem::exists(map, ec))
        for (const auto& m : CompilationEngine::readFormMap(map))
            ++records[toLower(m.sourcePlugin)];
    // The newest save says whether saves are really being made with this build: it lists the plugins it was made
    // with, the build's outputs among them when it was.
    std::optional<diagnostics::SaveGameInfo> save;
    if (!current.savesFolder.empty()) {
        const auto file = diagnostics::newestSave(current.savesFolder);
        if (!file.empty())
            try {
                save = diagnostics::readSaveGame(file);
            } catch (const std::exception& e) {
                spdlog::debug("Pre-Check: could not read the newest save {}: {}", pathToUtf8(file), e.what());
            }
    }
    std::string saveName;
    bool saveUsesBuild = false;
    if (save) {
        std::set<std::string> outputs;
        for (const auto& o : build.outputs)
            outputs.insert(toLower(o.name));
        for (const auto* list : {&save->plugins, &save->lightPlugins})
            for (const auto& p : *list)
                saveUsesBuild = saveUsesBuild || outputs.count(toLower(p));
        saveName = describeSave(*save);
    }
    if (save && !saveUsesBuild) {
        std::vector<std::string> names;
        for (const auto& a : affected)
            names.push_back(a.first);
        std::sort(names.begin(), names.end(),
                  [](const std::string& x, const std::string& y) { return toLower(x) < toLower(y); });
        out.push_back(join(names, ", ") + (names.size() == 1 ? " was" : " were") +
                      " compiled into the build in your load order and " + (names.size() == 1 ? "has" : "have") +
                      " been removed or updated since, but " + saveName +
                      " was not made with that build, so it is not affected. Older saves made with that build can "
                      "lose records of " + (names.size() == 1 ? "it" : "them") + " after the next build");
        return out;
    }
    const std::string who = saveUsesBuild ? saveName + " and other saves made with that build" : "saves made with that build";
    for (const auto& [name, removed] : affected) {
        const auto it = records.find(toLower(name));
        const size_t n = it == records.end() ? 0 : it->second;
        const std::string count =
            n ? std::to_string(n) + " record" + (n == 1 ? "" : "s") + " of it" : std::string("its records");
        if (removed)
            out.push_back(name + " was compiled into the build you are playing with and has been removed: " + who +
                          " lose " + count +
                          " (items, NPCs, placed objects, quests) once the build is updated without it. Put the mod back "
                          "to keep those saves, or start a new game after the next build");
        else
            out.push_back(name + " was compiled into the build you are playing with and has been updated: if the "
                                 "update removed any of " + count + ", " + who +
                          " lose them after the next build (its Save Impact check names each one)");
    }
    return out;
}

std::string Pipeline::diskForecast(bool build, const std::filesystem::path& exportRoot,
                                   const std::filesystem::path& lastExport) const
{
    std::vector<DiskNeed> needs;
    std::error_code ec;
    if (build && !config_.databasePath.empty()) {
        uint64_t stored = 0;
        for (const auto& f : workingFiles())
            if (auto n = std::filesystem::file_size(f, ec); !ec)
                stored += n;
        // A build writes its tables again (and SQLite's log holds them until written back): a quarter of what is
        // stored now, at least a gigabyte.
        needs.push_back({config_.databasePath, "the results database and build cache",
                         std::max<uint64_t>(1ull << 30, stored / 4)});
    }
    if (!exportRoot.empty()) {
        uint64_t last = lastExport.empty() ? 0 : folderSize(lastExport);
        // The first export that moves cells has their meshes on top of what the last one held.
        if (last && !build && compiled_ && !compiled_->precombinedFiles.empty() &&
            !std::filesystem::exists(output::dataDir(lastExport, outputLocation().layout) / "Multiplexer_Precombined.tsv", ec))
            for (const auto& f : compiled_->precombinedFiles)
                last += f.size;
        needs.push_back({exportRoot,
                         last ? std::string("the new export (the size of the last one)")
                              : std::string("the new export (an estimate)"),
                         last ? last + (256ull << 20) : 1ull << 30});
    }
    auto text = assessDiskSpace(needs);
    if (!text.empty())
        spdlog::warn("Disk space: {}", text);
    return text;
}

std::string Pipeline::memoryForecast()
{
    openDatabase();
    if (!db_)
        return {};
    std::optional<InstallSnapshot> build;
    try {
        build = db::DatabaseWriter(*db_).loadSnapshot("build");
    } catch (const std::exception& e) {
        spdlog::debug("Memory forecast: no build to compare with ({})", e.what());
    }
    if (!build || build->peakMemory == 0)
        return {};
    const auto facts = diagnostics::readMemoryFacts();
    const auto now = platform::processMemory();
    if (facts.known)
        spdlog::info("Memory before the build: the last build peaked at {:.1f} GB; {:.1f} GB of commit free now",
                     double(build->peakMemory) / double(1ull << 30),
                     double(facts.commitLimit - std::min(facts.commitUsed, facts.commitLimit)) / double(1ull << 30));
    auto text = diagnostics::assessBuildMemory(build->peakMemory, now.current, facts);
    if (!text.empty())
        spdlog::warn("Memory: {}", text);
    return text;
}

ChangeReport Pipeline::finishChangeReport(const std::optional<InstallSnapshot>& build, InstallSnapshot current,
                                          uint64_t settings, bool recordsCurrent)
{
    if (build)
        ChangeDetector::fingerprintOutputs(*build, current);
    ChangeReport r = ChangeDetector::compare(build ? &*build : nullptr, current);
    if (build && build->isBuild)
        r.saveWarnings = saveWarnings(*build, current, r);
    if (build && build->isBuild && build->settingsHash != settings) {
        r.items.push_back({"Settings", "Changed", "Compilation settings", "output count, strategy, rules, exclusions or resolutions", true});
        r.reasons.push_back("Compilation settings changed");
        r.status = BuildStatus::RequiresRebuild;
    }
    // A re-sort (LOOT, the mod manager) moves plugins; only a move between plugins that edit the same record
    // changes what the build decided. When moves are the only change, they are checked record by record, with
    // the session's records (`recordsCurrent`: they are the plugins as they are now).
    if (build && recordsCurrent && session_ && session_->scanned && r.status == BuildStatus::RequiresRebuild &&
        std::all_of(r.items.begin(), r.items.end(), [](const ChangeItem& i) {
            return !i.affectsBuild || (i.category == "Load Order" && i.kind == "Moved");
        })) {
        const auto conflicts = conflictingMoves(*session_, build->loadOrder, current.loadOrder, 20);
        size_t moved = 0;
        for (const auto& i : r.items)
            moved += i.affectsBuild;
        if (conflicts.empty()) {
            for (auto& i : r.items)
                if (i.affectsBuild) {
                    i.affectsBuild = false;
                    i.detail += i.detail.empty() ? "no effect on the build" : "; no effect on the build";
                }
            r.reasons.clear();
            r.status = BuildStatus::ChangesDetected;
            spdlog::info("{} plugins moved since the build; none now loads before a plugin it shares a record with, "
                         "so the build still holds", moved);
        } else {
            r.reasons = conflicts;
            r.reasons.insert(r.reasons.begin(),
                             std::to_string(moved) + " plugins moved since the build; " +
                                 (conflicts.size() >= 20 ? "20 or more" : std::to_string(conflicts.size())) +
                                 " pairs of them that edit the same records swapped places, so the winner of those "
                                 "records changes. An Update Build takes the new winners; the rest of the build is reused "
                                 "from the build cache, and records keep their FormIDs");
        }
    }
    // Files the build copied from mods (voices, faces, archive winners...): the copies win in the game, so an update
    // of the originals needs a build too, whatever else changed.
    if (build && build->isBuild) {
        const auto dir = utf8ToPath(build->outputDirectory);
        if (!current.copiesChecked && session_ && session_->scanned)
            current.copiesChanged = changedLooseSources(dir, session_->vfs);
        addCopiedChanges(r, dir, current.copiesChanged);
    }
    return r;
}

ChangeReport Pipeline::checkForChanges(ProgressSink& progress)
{
    log::StepTimer whole("Pre-Check");
    log::StepTimer reading("Pre-Check: opening the results database and reading the last build and scan");
    openDatabase();
    std::optional<InstallSnapshot> build;
    std::vector<std::string> resolutions;
    if (db_) {
        db::DatabaseWriter w(*db_);
        build = w.loadSnapshot("build");
        resolutions = w.resolutionStrings();
    }
    std::optional<InstallSnapshot> scanned;
    if (db_)
        scanned = db::DatabaseWriter(*db_).loadSnapshot("scan");
    reading.stop();
    log::StepTimer capturing("Pre-Check: reading the mods, plugins and archives as they are now");
    auto current = ChangeDetector::captureQuick(config_.install, build ? &*build : scanned ? &*scanned : nullptr, progress);
    capturing.stop();
    log::StepTimer comparing("Pre-Check: comparing with the last build and scan");
    // The earlier session's results: still valid while nothing they were made from changed.
    workspace_ = WorkspaceStatus{};
    workspace_.checked = true;
    if (scanned && db_) {
        db::DatabaseWriter w(*db_);
        workspace_.hasScan = true;
        workspace_.scannedAt = scanned->created;
        workspace_.recordsCurrent = true;
        workspace_.assetsCurrent = true;
        // compare() reads a build snapshot; the scan's, as one without compiled plugins or outputs, is compared
        // file by file the same way.
        InstallSnapshot reference = *scanned;
        reference.isBuild = true;
        for (auto& item : ChangeDetector::compare(&reference, current).items) {
            if (item.category == "Output")
                continue; // this app's own outputs: not part of what was scanned
            // A plugin or the load order: the records (and so the analysis); a mod's files or an archive: the
            // assets (a mod's changed plugin is reported as a plugin of its own).
            if (item.category == "Plugin" || item.category == "Load Order")
                workspace_.recordsCurrent = false;
            else
                workspace_.assetsCurrent = false;
            workspace_.sinceScan.push_back(std::move(item));
        }
        const auto analysedAt = w.meta("analysed_at");
        workspace_.hasAnalysis = analysedAt && !analysedAt->empty();
        if (workspace_.hasAnalysis) {
            workspace_.analysedAt = std::stoll(*analysedAt);
            if (!workspace_.recordsCurrent)
                workspace_.analysisNote = "the mods changed since the scan it was made from";
            else if (w.meta("analysis_scan").value_or("") != std::to_string(scanned->created))
                workspace_.analysisNote = "it was made from an earlier scan";
            else if (w.meta("analysis_key").value_or("") != analysisInputsKey())
                workspace_.analysisNote = "the plugin selection, exclusions, record definitions or conflict resolutions "
                                          "changed since";
            workspace_.analysisCurrent = workspace_.analysisNote.empty();
        }
    }
    uint64_t settings = ChangeDetector::settingsHash(config_.compile, selectionKey(),
                                                     definitionsId(definitions(config_)),
                                                     std::move(resolutions));
    // The scanned records are the plugins as they are now when nothing but the load order changed since the scan.
    const bool recordsCurrent =
        workspace_.hasScan && std::all_of(workspace_.sinceScan.begin(), workspace_.sinceScan.end(), [](const ChangeItem& i) {
            return (i.category != "Plugin" && i.category != "Load Order") ||
                   (i.category == "Load Order" && i.kind == "Moved");
        });
    changes_ = finishChangeReport(build, std::move(current), settings, recordsCurrent);
    if (db_)
        db::DatabaseWriter(*db_).writeChanges(changes_);
    comparing.stop();
    spdlog::info("Build status: {} ({} changes)", buildStatusName(changes_.status), changes_.items.size());
    return changes_;
}

void Pipeline::scan(ProgressSink& progress)
{
    lastCompileInputs_.reset();
    {
        log::StepTimer t("scan start: handing the previous results over to be freed");
        releaseResults();
    }
    {
        log::StepTimer t("scan start: opening the build cache");
        if (cache_ && cache_->failed()) // tried again: the disk may have room now
            cache_.reset();
        openCache();
    }
    session_->cache = cache_.get();
    if (cache_)
        cache_->resetCounters();
    conflicts_.reset();
    plan_.reset();
    dependencies_.reset();
    compiled_.reset();
    validation_.reset();
    exported_.reset();
    restored_.reset();
    restoreProblem_.clear();
    restoreDetails_.clear();

    progress.stage("Scan");
    log::StepTimer openingDb("scan start: opening the results database and reading the last build");
    openDatabase();
    if (config_.fullRebuild)
        forgetEarlierWork();
    std::optional<BuildRecord> fromDatabase;
    if (db_)
        if (auto build = db::DatabaseWriter(*db_).loadSnapshot("build"); build && build->isBuild) {
            BuildRecord r;
            r.source = "the results database (last build)";
            for (const auto& name : build->compiledPlugins) {
                session_->reactivate.insert(toLower(name));
                r.compiled.push_back(name);
            }
            for (const auto& o : build->outputs)
                r.outputs.push_back(o.name);
            if (!r.outputs.empty())
                fromDatabase = std::move(r);
        }
    openingDb.stop();
    spdlog::info("Reading {} configuration", installKindName(config_.install.kind));
    {
        log::StepTimer t("scan: reading the mod manager's configuration and the Data folder");
        session_->install = resolveInstall(config_.install);
    }
    // What earlier builds compiled, so their outputs in the load order can be matched with it: every
    // finished export (newest first), then the database. The list installed with the outputs is read
    // by the scan and comes before these.
    {
        log::StepTimer t("scan: reading the records of earlier exports");
        session_->buildRecords.clear();
        for (const auto& loc : exportLocations())
            for (auto& r : earlier::recordsFromExports(loc))
                session_->buildRecords.push_back(std::move(r));
    }
    if (fromDatabase)
        session_->buildRecords.push_back(std::move(*fromDatabase));
    for (const auto& name : config_.analysis.excludedPlugins)
        session_->userRetained.insert(toLower(name));

    progress.stage("Building virtual file system");
    populateVfs(session_->install, session_->vfs, progress);
    spdlog::info("Virtual Data folder: {} files from {} sources", session_->vfs.files().size(),
                 session_->vfs.roots().size());

    PluginScanner::scan(*session_, config_.scan, progress);
    // The Auto-Merger's copies in the output folder are never read as originals, and archives an
    // earlier build added to the INI list count as their plugin's. Read from the latest finished export.
    auto outputDir = previousBuildDirectory();
    // The build's own records ship inside the package's Data folder: when the output folder is gone
    // (deleted between builds) but the package is installed, they are read from the game's Data.
    if (outputDir.empty() || !std::filesystem::exists(outputDir / "Multiplexer_FormMap.tsv"))
        for (const auto* f : session_->vfs.rootFiles())
            if (iequals(f->relativePath, "Multiplexer_FormMap.tsv")) {
                outputDir = session_->vfs.winnerPath(*f).parent_path();
                spdlog::info("Reading the previous build's records from the installed package in {}",
                             pathToUtf8(outputDir));
                break;
            }
    session_->buildRecordsDirectory = outputDir;
    session_->relinkedCopies.clear();
    session_->relinkedPlugins.clear();
    session_->archiveWinnerCopies.clear();
    session_->registeredArchives.clear();
    if (!outputDir.empty()) {
        session_->relinkedCopies = AutoMerger::readManifest(outputDir);
        session_->relinkedPlugins = AutoMerger::readManifestPlugins(outputDir);
        session_->archiveWinnerCopies = Exporter::archiveWinnerCopies(outputDir);
        for (const auto& a : Exporter::registeredArchives(outputDir)) // written by earlier versions
            session_->registeredArchives.insert(a);
    }
    // Apply to Game keeps its record of the archives it added beside the exports (never inside one).
    for (const auto& loc : exportLocations())
        for (const auto& a : Exporter::registeredArchives(loc.root))
            session_->registeredArchives.insert(a);
    // Also from the oldest backup of Fallout4Custom.ini (written before this app first changed it):
    // archives of active plugins in today's list that were not in that list were added since. This
    // holds when the output folder and the database were deleted between builds.
    if (!session_->install.iniDirectory.empty()) {
        std::error_code ec;
        std::filesystem::path oldest;
        for (const auto& entry : std::filesystem::directory_iterator(session_->install.iniDirectory, ec)) {
            const std::string name = toLower(pathToUtf8(entry.path().filename()));
            if (name.rfind("fallout4custom.ini.multiplexer-backup-", 0) == 0 &&
                (oldest.empty() || name < toLower(pathToUtf8(oldest.filename()))))
                oldest = entry.path();
        }
        if (!oldest.empty()) {
            IniFile before;
            before.load(oldest);
            std::unordered_set<std::string> original;
            for (const auto& a : split(before.get("Archive", "SResourceArchiveList2", ""), ','))
                original.insert(toLower(a));
            for (const auto& a : split(session_->install.ini.get("Archive", "SResourceArchiveList2", ""), ',')) {
                const std::string lower = toLower(a);
                if (lower.empty() || original.count(lower) || !iendsWith(lower, ".ba2"))
                    continue;
                for (size_t sep = lower.find(" - "); sep != std::string::npos; sep = lower.find(" - ", sep + 1))
                    for (const char* ext : {".esp", ".esm", ".esl"})
                        if (const auto* p = session_->findPlugin(lower.substr(0, sep) + ext);
                            p && p->active && !p->baseGame)
                            session_->registeredArchives.insert(lower);
            }
        }
    }
    // Also from the last build in the database (the file lives in a folder a mod manager manages):
    // archives of plugins it compiled that are now in the INI list were put there by it.
    for (const auto& a : session_->install.iniArchives()) {
        const std::string lower = toLower(a);
        if (!iendsWith(lower, ".ba2"))
            continue;
        for (const auto& name : session_->reactivate) {
            const std::string base = name.size() > 4 ? name.substr(0, name.size() - 4) : name;
            if (lower.size() > base.size() + 3 && lower.compare(0, base.size() + 3, base + " - ") == 0)
                session_->registeredArchives.insert(lower);
        }
    }
    AssetScanner::scan(*session_, config_.assets, progress);
    DependencyEngine::evaluateEligibility(*session_, analysisOptions());
    inactivePreview_.clear();
    if (config_.scan.previewInactive)
        inactivePreview_ = InactivePreview::run(*session_, progress, config_.scan.threads);

    openDatabase();
    if (db_) {
        db::DatabaseWriter w(*db_);
        auto t0 = std::chrono::steady_clock::now();
        auto since = [](std::chrono::steady_clock::time_point t) {
            return std::chrono::duration<double>(std::chrono::steady_clock::now() - t).count();
        };
        // Fingerprint the mod space (for the change report).
        auto snapshot = ChangeDetector::capture(*session_);
        // The scan's tables come in four parts (records, archives, assets, name references). Each holds exactly
        // this scan when the rows it would write (hashed, a few seconds for all of them) and the code that writes
        // them are what they were written with: then it is kept. About a million rows on a real load order,
        // minutes to write, so an app update or a rescan that changes nothing in a part keeps it. The plugins and
        // the scan's meta values are always written (their eligibility and counts can differ).
        const auto hashStart = std::chrono::steady_clock::now();
        const auto hashes = db::DatabaseWriter::scanContentHashes(*session_);
        const std::string codeKey = scanTablesVersion() + "|" + std::to_string(session_->defs.fingerprint());
        spdlog::info("Hashed the scan results in {:.1f}s", since(hashStart));
        using DW = db::DatabaseWriter;
        unsigned parts = 0;
        std::vector<std::string> kept, written;
        for (auto part : {DW::ScanRecords, DW::ScanArchives, DW::ScanAssets, DW::ScanReferences}) {
            const std::string key = std::to_string(hashes.of(part)) + "|" + codeKey;
            const auto stored = w.meta(std::string("scan_key_") + DW::scanPartName(part));
            if (stored && *stored == key) {
                kept.push_back(DW::scanPartName(part));
                continue;
            }
            parts |= part;
            written.push_back(std::string(DW::scanPartName(part)) +
                              (!stored || stored->empty() ? " (not written before)"
                               : stored->substr(stored->find('|')) != "|" + codeKey
                                   ? " (the code that writes them changed)"
                                   : " (changed since the last scan)"));
        }
        for (auto part : {DW::ScanRecords, DW::ScanArchives, DW::ScanAssets, DW::ScanReferences})
            if (parts & part)
                w.setMeta(std::string("scan_key_") + DW::scanPartName(part), ""); // until written in full
        w.writeScan(*session_, progress, parts);
        for (auto part : {DW::ScanRecords, DW::ScanArchives, DW::ScanAssets, DW::ScanReferences})
            if (parts & part)
                w.setMeta(std::string("scan_key_") + DW::scanPartName(part),
                          std::to_string(hashes.of(part)) + "|" + codeKey);
        if (written.empty())
            spdlog::info("Scan results unchanged since the last scan: kept ({:.1f}s)", since(t0));
        else
            spdlog::info("Wrote the scan results in {:.1f}s: {}{}", since(t0), join(written, ", "),
                         kept.empty() ? std::string() : "; kept " + join(kept, ", "));
        w.writeInactivePreview(inactivePreview_);
        w.saveSnapshot("scan", snapshot);
        auto build = w.loadSnapshot("build");
        auto forced = config_.compile.forcedWinners;
        for (const auto& [k, v] : w.loadResolutions(*session_))
            forced.emplace(k, v);
        CompileOptions effective = config_.compile;
        effective.forcedWinners = std::move(forced);
        changes_ = finishChangeReport(build, std::move(snapshot),
                                      ChangeDetector::settingsHash(*session_, effective, selectionKey()),
                                      true);
        w.writeChanges(changes_);
    }
    const auto restoreStart = std::chrono::steady_clock::now();
    try {
        restoreLastBuild();
    } catch (const std::exception& e) {
        restored_.reset();
        restoreProblem_ = std::string("The last build could not be reopened: ") + e.what();
        spdlog::warn("{}", restoreProblem_);
    }
    spdlog::info("Checked the last build in {:.1f}s",
                 std::chrono::duration<double>(std::chrono::steady_clock::now() - restoreStart).count());
}

Pipeline::ApplySource Pipeline::applySource() const
{
    ApplySource a;
    if (compiled_ && exported_) {
        a.compiled = &*compiled_;
        a.exported = &*exported_;
        a.validation = validation_ ? &*validation_ : nullptr;
    } else if (restored_) {
        a.compiled = &restored_->compiled;
        a.exported = &restored_->exported;
        a.restored = true;
    }
    return a;
}

std::vector<std::string> Pipeline::rebuildRecommended() const
{
    const bool fromRestore = !(compiled_ && exported_) && restored_;
    // A Pre-Check after the build was reopened (or after this session's export) is the latest word.
    if (changes_.status == BuildStatus::RequiresRebuild && (!fromRestore || changes_.checkedTime > restored_->checkedTime)) {
        std::vector<std::string> out = changes_.reasons;
        if (out.empty())
            out.push_back("The load order or the settings changed since it was built");
        return out;
    }
    if (fromRestore && changes_.checkedTime <= restored_->checkedTime)
        return restored_->rebuildReasons;
    return {};
}

bool Pipeline::restoreLastBuild()
{
    restored_.reset();
    restoreProblem_.clear();
    restoreDetails_.clear();
    if (!session_ || !session_->scanned)
        return false;
    const auto location = outputLocation();
    if (location.layout == output::Layout::GameData)
        return false; // written straight into Data: no export folder to reopen
    const auto latest = output::latestRun(location);
    if (!latest)
        return false; // never exported
    const std::string run = pathToUtf8(latest->filename());
    auto refuse = [&](std::string why) {
        restoreProblem_ = "The last build (" + run + ") was not reopened: " + std::move(why);
        spdlog::info("{}", restoreProblem_);
        for (const auto& d : restoreDetails_)
            spdlog::info("  {}", d);
        return false;
    };
    std::error_code ec;
    if (!std::filesystem::exists(*latest / buildrecord::kFile, ec))
        return refuse("it was exported by an earlier version of this app, which did not record what Apply to Game "
                      "needs. Compile and export again");
    buildrecord::Record rec;
    try {
        rec = buildrecord::read(*latest);
    } catch (const std::exception& e) {
        return refuse(e.what());
    }
    if (std::filesystem::exists(*latest / kBuildFailedMarker, ec))
        return refuse("the export did not finish successfully");

    // 1. The load order and settings: the same comparison as the change check, against the build's own
    //    snapshot (the results database may have been cleared since).
    auto report = finishChangeReport(rec.snapshot, ChangeDetector::capture(*session_), currentSettingsHash(), true);
    if (rec.settingsHash != currentSettingsHash() && report.status != BuildStatus::RequiresRebuild) {
        report.reasons.push_back("Compilation settings changed");
        report.status = BuildStatus::RequiresRebuild;
    }
    // A rebuild is recommended, but the build is still reopened (to open, check and, at the user's choice, apply).
    std::vector<std::string> rebuildReasons;
    if (report.status == BuildStatus::RequiresRebuild) {
        for (const auto& r : report.reasons)
            rebuildReasons.push_back(r);
        for (const auto& i : report.items)
            if (i.affectsBuild && rebuildReasons.size() < 50)
                rebuildReasons.push_back(i.category + " " + i.kind + ": " + i.name +
                                         (i.detail.empty() ? std::string() : " (" + i.detail + ")"));
        if (rebuildReasons.empty())
            rebuildReasons.push_back("The load order or the settings changed since it was built");
    }

    // 2. Its own files: every output exactly as written, and the archive loader when used.
    RestoredBuild rb;
    rb.run = run;
    auto at = [&](const std::string& rel) { return rel.empty() ? std::filesystem::path() : *latest / rel; };
    for (const auto& o : rec.outputs) {
        const auto file = at(o.file);
        if (file.empty() || !std::filesystem::is_regular_file(file, ec)) {
            restoreDetails_.push_back(o.name + ": missing");
            continue;
        }
        if (std::filesystem::file_size(file, ec) != o.size || buildrecord::hashFile(file).value_or(0) != o.hash) {
            restoreDetails_.push_back(o.name + ": changed since it was exported");
            continue;
        }
        rb.exported.pluginFiles.push_back(file);
    }
    // The F4SE archive loader and its list are always at Data\F4SE\Plugins in the export (exports made
    // before this was recorded correctly listed them without a path).
    const auto dataDir = rec.directory.empty() ? *latest : at(rec.directory);
    std::vector<std::filesystem::path> loaderFiles;
    if (rec.f4seArchiveLoader)
        for (const char* name : {Exporter::kArchiveLoaderDll, Exporter::kArchiveManifest}) {
            const auto f = dataDir / "F4SE" / "Plugins" / name;
            if (!std::filesystem::is_regular_file(f, ec))
                restoreDetails_.push_back(std::string("F4SE\\Plugins\\") + name + ": missing");
            loaderFiles.push_back(f);
        }
    if (!restoreDetails_.empty())
        return refuse("its files are missing or were changed. Compile and export again");

    // 3. The compiled plugins, as this scan knows them.
    for (const auto& name : rec.compiled) {
        const auto* p = session_->findPlugin(name);
        if (!p) {
            restoreDetails_.push_back(name + ": not in the load order");
            continue;
        }
        rb.compiled.compiledPlugins.push_back(p->index);
    }
    for (const auto& name : rec.archiveLoaders)
        if (const auto* p = session_->findPlugin(name))
            rb.compiled.archiveLoaders.push_back(p->index);
    for (const auto& entry : rec.redirected) {
        const auto bar = entry.find('|');
        const std::string name = entry.substr(0, bar);
        const auto* p = session_->findPlugin(name);
        if (!p) {
            restoreDetails_.push_back(name + " (redirected): not in the load order");
            continue;
        }
        RedirectedPlugin rp;
        rp.plugin = p->index;
        rp.name = p->name;
        rp.after = bar == std::string::npos ? std::string() : entry.substr(bar + 1);
        rb.compiled.redirected.push_back(std::move(rp));
    }
    if (!restoreDetails_.empty())
        return refuse("plugins it compiled are no longer found. Compile again");

    rb.compiled.options = config_.compile;
    rb.compiled.restored = true;
    rb.compiled.f4seArchiveLoader = rec.f4seArchiveLoader;
    rb.compiled.archivesToRegister = rec.archivesToRegister;
    rb.compiled.markCompiled(session_->plugins.size());
    int index = 0;
    for (const auto& o : rec.outputs) {
        OutputPlugin op;
        op.index = index++;
        op.name = o.name;
        op.light = o.light;
        op.master = o.master;
        op.patch = o.patch;
        op.newRecords = o.newRecords;
        op.overrides = o.overrides;
        op.restoredWritten = true;
        rb.compiled.outputs.push_back(std::move(op));
    }
    auto& e = rb.exported;
    e.packageRoot = *latest;
    e.directory = rec.directory.empty() ? *latest : at(rec.directory);
    e.zipPath = at(rec.zip);
    if (!e.zipPath.empty() && !std::filesystem::is_regular_file(e.zipPath, ec))
        e.zipPath.clear();
    e.disableList = at(rec.disableList);
    e.diagHelpersFolder = rec.diagHelpersFolder.empty() ? std::filesystem::path()
                          : std::filesystem::u8path(rec.diagHelpersFolder).is_absolute()
                              ? std::filesystem::u8path(rec.diagHelpersFolder)
                              : at(rec.diagHelpersFolder);
    e.archiveLoaderFiles = loaderFiles;
    for (const auto& f : rec.loaderPlugins)
        e.archiveLoaders.push_back(at(f));
    e.runName = run;
    e.outputRoot = location.root;
    e.latestRecorded = true;
    if (report.status == BuildStatus::ChangesDetected)
        for (const auto& i : report.items)
            if (rb.notes.size() < 50)
                rb.notes.push_back(i.category + " " + i.kind + ": " + i.name);
    rb.rebuildReasons = std::move(rebuildReasons);
    rb.checkedTime = changes_.checkedTime;
    restored_ = std::move(rb);
    if (restored_->rebuildReasons.empty())
        spdlog::info("Reopened the last build ({}): {} compiled plugins, {} outputs, verified; Apply to Game is available",
                     run, restored_->compiled.compiledPlugins.size(), restored_->compiled.outputs.size());
    else
        spdlog::warn("Reopened the last build ({}), but the load order or settings changed since it was built: a "
                     "Update Build is recommended before Apply to Game ({})",
                     run, restored_->rebuildReasons.front());
    return true;
}

const WorldCheckResult& Pipeline::checkWorld(ProgressSink& progress)
{
    if (!session_->scanned)
        scan(progress);
    worldCheck_ = fo4mx::checkWorld(*session_, progress);
    spdlog::info("Previs and precombine check: {} cells, {} finding(s), {} crash risk(s)", worldCheck_->cellsChecked,
                 worldCheck_->findings.size(), worldCheck_->crashRisks());
    return *worldCheck_;
}

DefinitionCheck Pipeline::checkDefinitions(const std::vector<Signature>& types, ProgressSink& progress)
{
    if (!session_->scanned)
        scan(progress);
    auto check = ValidationEngine::checkDefinitions(*session_, types, progress, config_.scan.threads);
    // Cross-check with the independent reference of the base-game masters, when it is installed.
    try {
        if (auto ref = FormIdReference::tryLoad(config_.formIdReference)) {
            progress.stage("Comparing with the FormID reference");
            const auto cmp = compareWithReference(*ref, *session_);
            reportReferenceComparison(cmp, check.report);
            spdlog::info("FormID reference: {} plugin(s) compared, {}", cmp.plugins.size(),
                         cmp.agrees() ? "all agree" : "differences found (see Reference Check)");
        }
    } catch (const std::exception& e) {
        check.report.fail(Severity::Warning, "Reference Check", std::string("The FormID reference could not be read: ") + e.what());
    }
    openDatabase();
    if (db_)
        db::DatabaseWriter(*db_).writeValidation("definitions", check.report, false);
    definitionCheck_ = check.report;
    return check;
}

const ValidationReport* Pipeline::reportValidation() const
{
    // A definition check run before the last scan (which starts a fresh pipeline in the app) is
    // still in the database.
    if (!definitionCheck_ && db_)
        if (auto stored = db::DatabaseWriter(*db_).loadValidation("definitions"))
            definitionCheck_ = std::move(*stored);
    // This analysis's candidate check is current; a full definition check (with the group layout
    // check) is used when there is no candidate check.
    const ValidationReport* extra = candidateCheck_ ? &*candidateCheck_ : definitionCheck_ ? &*definitionCheck_ : nullptr;
    if (!extra)
        return validation();
    reportValidation_ = validation_ ? *validation_ : ValidationReport{};
    reportValidation_->merge(*extra);
    if (candidateCheck_ && definitionCheck_)
        for (const auto& is : definitionCheck_->issues) // the group layout result is only in the full check
            if (is.category == "Group Layout")
                reportValidation_->issues.push_back(is);
    return &*reportValidation_;
}

void Pipeline::applyWholeTypeMerges()
{
    session_->mergedWholeTypes.clear();
    if (config_.compile.mergeWholeRecordTypes && config_.compile.mergeCompatible)
        for (const auto& t : wholeTypeMerges())
            if (session_->defs.isCompilable(t.type))
                session_->mergedWholeTypes.insert(t.type);
}

void Pipeline::analyse(ProgressSink& progress)
{
    lastCompileInputs_.reset();
    if (!session_->scanned)
        scan(progress);
    progress.stage("Analyse");
    log::StepTimer whole("Analyse (all of it)");
    applyWholeTypeMerges();
    {
        log::StepTimer t("analyse: conflicts (with the conflict cache)");
        conflicts_ = ConflictEngine::analyse(*session_, config_.conflicts, progress);
    }
    {
        log::StepTimer t("analyse: compatibility patch plan");
        planDecisions_ = PlanDecisions::load(planDecisionsPath());
        plan_ = buildPatchPlan(*session_, *conflicts_, planDecisions_);
    }
    session_->autoMergeEnabled = config_.compile.autoMerge;
    if (config_.compile.autoMerge) {
        progress.stage("Auto-Merger: checking scripts and configs");
        log::StepTimer t("analyse: Auto-Merger, checking scripts and configs");
        autoMerge_ = AutoMerger::analyse(*session_);
    } else {
        autoMerge_.reset();
    }
    {
        log::StepTimer t("analyse: dependencies and references (with the reference cache)");
        dependencies_ = DependencyEngine::analyse(*session_, analysisOptions(), progress);
    }
    {
        log::StepTimer t("analyse: cleaning check");
        CleaningEngine::analyse(*session_, *conflicts_, *dependencies_);
    }
    // The Candidate types (described, not compiled yet) are checked against this load order every
    // time, so the Validation Report always says whether they are confirmed.
    {
        std::vector<Signature> candidates;
        for (const auto& e : session_->defs.catalogue().entries())
            if (session_->defs.strategy(e.sig) == MergeStrategy::Candidate)
                candidates.push_back(e.sig);
        candidateCheck_.reset();
        if (!candidates.empty()) {
            progress.stage("Checking candidate record types");
            log::StepTimer t("analyse: checking candidate record types");
            candidateCheck_ =
                ValidationEngine::checkDefinitions(*session_, candidates, progress, config_.scan.threads, false).report;
        }
    }
    compiled_.reset();
    validation_.reset();
    if (db_) {
        log::StepTimer t("analyse: writing the analysis to the results database");
        db::DatabaseWriter w(*db_);
        // As with the scan's tables: each large part (conflicts, dependencies: millions of rows, minutes to
        // write) is kept while the rows it would write, and the code that writes them, are unchanged.
        const auto t0 = std::chrono::steady_clock::now();
        const auto hashes = db::DatabaseWriter::analysisContentHashes(*session_, *conflicts_);
        const double hashSeconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        using DW = db::DatabaseWriter;
        unsigned parts = 0;
        std::vector<std::string> kept, written;
        for (auto part : {DW::AnalysisConflicts, DW::AnalysisDependencies}) {
            const std::string metaKey = std::string("analysis_key_") + DW::analysisPartName(part);
            const std::string key = std::to_string(hashes.of(part)) + "|" + scanTablesVersion();
            const auto stored = w.meta(metaKey);
            if (stored && *stored == key) {
                kept.push_back(DW::analysisPartName(part));
                continue;
            }
            parts |= part;
            written.push_back(std::string(DW::analysisPartName(part)) +
                              (!stored || stored->empty() ? " (not written before)"
                               : stored->substr(stored->find('|')) != "|" + scanTablesVersion()
                                   ? " (the code that writes them changed)"
                                   : " (changed since the last analysis)"));
            w.setMeta(metaKey, ""); // until written in full
        }
        w.writeAnalysis(*session_, *conflicts_, *dependencies_, progress, parts);
        for (auto part : {DW::AnalysisConflicts, DW::AnalysisDependencies})
            if (parts & part)
                w.setMeta(std::string("analysis_key_") + DW::analysisPartName(part),
                          std::to_string(hashes.of(part)) + "|" + scanTablesVersion());
        const double total = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        if (written.empty())
            spdlog::info("Analysis results unchanged since the last analysis: kept (hashed in {:.1f}s, {:.1f}s in all)",
                         hashSeconds, total);
        else
            spdlog::info("Wrote the analysis results in {:.1f}s (hashed in {:.1f}s): {}{}", total, hashSeconds,
                         join(written, ", "), kept.empty() ? std::string() : "; kept " + join(kept, ", "));
        // What this analysis was made from, so a later session can tell whether it still holds.
        const auto scanned = w.loadSnapshot("scan");
        w.setMeta("analysis_scan", scanned ? std::to_string(scanned->created) : std::string());
        w.setMeta("analysis_key", analysisInputsKey());
        w.setMeta("analysed_at",
                  std::to_string(std::chrono::duration_cast<std::chrono::seconds>(
                                     std::chrono::system_clock::now().time_since_epoch())
                                     .count()));
    }
    log::StepTimer saving("analyse: saving the review state and decisions");
    writeReviewState();
    if (db_)
        db::DatabaseWriter(*db_).writeAutoMerge(*session_, autoMerge(), nullptr);
    backupDecisions();
}

std::string Pipeline::analysisInputsKey()
{
    std::string text = definitionsId(definitions(config_));
    for (const auto& s : selectionKey())
        text += "\n" + s;
    if (db_)
        for (const auto& r : db::DatabaseWriter(*db_).resolutionStrings())
            text += "\nR" + r;
    return std::to_string(fnv1a64(text.data(), text.size()));
}

std::filesystem::path Pipeline::planDecisionsPath() const
{
    if (!config_.patchPlanDecisions.empty())
        return config_.patchPlanDecisions;
    if (!config_.databasePath.empty())
        return config_.databasePath.parent_path() / "patch_plan_decisions.json";
    return {};
}

void Pipeline::setPlanDecision(FormKey record, const std::string& changeId, std::optional<PlanAction> action)
{
    lastCompileInputs_.reset(); // the plan shapes what is compiled
    planDecisions_.set(PlanDecisions::recordId(*session_, record), changeId, action);
    if (const auto path = planDecisionsPath(); !path.empty())
        planDecisions_.save(path);
    if (conflicts_)
        plan_ = buildPatchPlan(*session_, *conflicts_, planDecisions_);
    writeReviewState();
    backupDecisions();
}

size_t Pipeline::acceptAutomatic(std::optional<FormKey> record)
{
    lastCompileInputs_.reset(); // the plan shapes what is compiled
    if (!plan_)
        return 0;
    size_t decided = 0;
    for (const auto& pr : plan_->records) {
        if (record && pr.conflict->key != *record)
            continue;
        const std::string id = PlanDecisions::recordId(*session_, pr.conflict->key);
        for (const auto& e : pr.entries)
            if (e.decision == PlanDecision::Pending) {
                planDecisions_.set(id, pr.conflict->changes[e.change].changeId, PlanAction::KeepWinner);
                ++decided;
            }
    }
    if (decided) {
        if (const auto path = planDecisionsPath(); !path.empty())
            planDecisions_.save(path);
        plan_ = buildPatchPlan(*session_, *conflicts_, planDecisions_);
        backupDecisions();
    }
    writeReviewState();
    return decided;
}

DecisionsFile Pipeline::decisions()
{
    DecisionsFile d;
    d.app = versionString();
    if (db_)
        for (auto& [origin, id, winner] : db::DatabaseWriter(*db_).resolutionRows())
            d.resolutions.push_back({origin, id, winner});
    // The saved choices, also before an analysis has loaded them.
    d.plan = (conflicts_ || planDecisionsPath().empty()) ? planDecisions_ : PlanDecisions::load(planDecisionsPath());
    d.excludedPlugins = config_.analysis.excludedPlugins;
    return d;
}

void Pipeline::exportDecisions(const std::filesystem::path& file)
{
    atomicWriteText(file, decisions().toJson());
}

std::string Pipeline::recoverDatabase(const std::string& error)
{
    if (config_.databasePath.empty() || !isDatabaseDamage(error))
        return {};
    db_.reset(); // closed before it is moved
    const auto check = recoverResultsDatabase(config_.databasePath, error);
    databaseNotice_ = check.notice();
    openDatabase(); // the new file
    return databaseNotice_;
}

void Pipeline::backupDecisions()
{
    if (config_.databasePath.empty())
        return;
    try {
        atomicWriteText(decisionsBackupPath(config_.databasePath), decisions().toJson());
    } catch (const std::exception& e) {
        spdlog::warn("Could not write the decisions backup: {}", e.what());
    }
}

DecisionsImport Pipeline::importDecisions(const std::filesystem::path& file, bool replace)
{
    std::ifstream in(file, std::ios::binary);
    if (!in)
        throw std::runtime_error("cannot read " + pathToUtf8(file));
    const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    const DecisionsFile incoming = DecisionsFile::fromJson(text);
    DecisionsImport r;
    std::set<std::string> unknown;
    auto known = [&](const std::string& plugin) {
        if (session_->scanned && !session_->findPlugin(plugin))
            unknown.insert(plugin);
    };
    if (!db_ && !incoming.resolutions.empty())
        throw std::runtime_error("conflict winner choices need the results database, which is not open");
    if (db_) {
        db::DatabaseWriter w(*db_);
        db::Transaction tx(*db_);
        if (replace)
            w.clearResolutions();
        std::map<std::pair<std::string, uint32_t>, std::string> saved;
        for (auto& [origin, id, winner] : w.resolutionRows())
            saved[{toLower(origin), id}] = toLower(winner);
        for (const auto& c : incoming.resolutions) {
            known(c.origin);
            known(c.winner);
            const auto it = saved.find({toLower(c.origin), c.objectId});
            if (it == saved.end())
                ++r.resolutionsAdded;
            else if (it->second != toLower(c.winner))
                ++r.resolutionsChanged;
            else {
                ++r.resolutionsSame;
                continue;
            }
            w.saveResolution(c.origin, c.objectId, c.winner);
        }
        tx.commit();
    }
    PlanDecisions plan = replace ? PlanDecisions{} : decisions().plan;
    for (const auto& [key, action] : incoming.plan.choices) {
        known(key.substr(0, key.find(':')));
        const auto it = plan.choices.find(key);
        if (it == plan.choices.end())
            ++r.planAdded;
        else if (it->second != action)
            ++r.planChanged;
        else
            ++r.planSame;
        plan.choices[key] = action;
    }
    planDecisions_ = std::move(plan);
    if (const auto path = planDecisionsPath(); !path.empty())
        planDecisions_.save(path);
    lastCompileInputs_.reset(); // the choices shape what is compiled
    if (conflicts_)
        plan_ = buildPatchPlan(*session_, *conflicts_, planDecisions_);
    writeReviewState();
    r.unknownPlugins.assign(unknown.begin(), unknown.end());
    backupDecisions();
    return r;
}

void Pipeline::writeReviewState()
{
    if (!db_ || !plan_)
        return;
    db::Transaction tx(*db_);
    db_->exec("DELETE FROM ConflictReview");
    auto ins = db_->prepare("INSERT OR REPLACE INTO ConflictReview(origin_plugin_id, object_id, state) VALUES(?,?,?)");
    for (const auto& pr : plan_->records) {
        bool waiting = false, user = false;
        for (const auto& e : pr.entries) {
            waiting |= e.decision == PlanDecision::Pending;
            user |= e.decision == PlanDecision::User;
        }
        if (!waiting && !user)
            continue;
        ins.bind(1, pr.conflict->key.origin).bind(2, pr.conflict->key.objectId).bind(3, waiting ? "waiting" : "user");
        ins.run();
    }
    tx.commit();
}

std::string Pipeline::loaderMod(std::string* off) const
{
    std::string why;
    std::string mod;
    if (!config_.archiveLoaders) {
        why = "archive loaders are turned off";
    } else if (session_->install.config.kind != InstallKind::ModOrganizer2 && config_.exportOptions.intoModManager) {
        why = std::string("archive loaders are only written into a mod in Mod Organizer 2's mods folder (") +
              installKindName(session_->install.config.kind) + " here)";
    } else if (session_->install.config.kind != InstallKind::ModOrganizer2) {
        why = std::string("the output is the installable package, the same for every mod manager (") +
              installKindName(session_->install.config.kind) +
              " here); archive loaders are only written when the output folder is a mod inside Mod Organizer "
              "2's mods folder";
    } else if (session_->install.modsPath.empty()) {
        why = "Mod Organizer's mods folder is unknown";
    } else {
        const auto outputDir = pendingOutputDirectory();
        // Windows paths differ in letter case and slash direction between MO2's INI and a folder
        // picked by hand: compare them normalised.
        auto norm = [](const std::filesystem::path& p) {
            std::string g = toLower(pathToUtf8(std::filesystem::path(p).lexically_normal().generic_u8string()));
            while (g.size() > 1 && g.back() == '/')
                g.pop_back();
            return g;
        };
        std::string mods = norm(session_->install.modsPath) + "/";
        std::string out = norm(outputDir);
        if (out.rfind(mods, 0) == 0 && out.size() > mods.size()) {
            std::string rest = pathToUtf8(std::filesystem::path(outputDir).lexically_normal().generic_u8string());
            rest = rest.substr(rest.size() - (out.size() - mods.size())); // original spelling
            mod = rest.substr(0, rest.find('/'));
        } else {
            why = "the output is the installable package (" + pathToUtf8(outputDir) +
                  "), the same for every mod manager; archive loaders are only written when the output folder "
                  "is a mod inside Mod Organizer's mods folder (" + pathToUtf8(session_->install.modsPath) + ")";
        }
    }
    if (off)
        *off = why;
    return mod;
}

std::filesystem::path Pipeline::outputRoot() const
{
    if (!session_)
        return {};
    return outputLocation().root;
}

AnalysisOptions Pipeline::analysisOptions() const
{
    AnalysisOptions a = config_.analysis;
    a.masterPlaceholders = config_.compile.unusedMasterPlaceholders;
    a.newQuestsAndNpcs = config_.compile.compileNewQuestsAndNpcs;
    a.placeholdersOff.clear();
    a.redirectMasters = config_.compile.redirectMasters;
    a.noRedirect = config_.compile.noRedirect;
    a.redirectOff.clear();
    if (session_) { // also with both off: the Holding Back view says whether redirection would be possible
        std::string off;
        if (loaderMod(&off).empty()) {
            a.redirectOff = off;
            if (a.masterPlaceholders)
                a.placeholdersOff = off;
        }
    }
    return a;
}

void Pipeline::refreshEligibility()
{
    session_->userRetained.clear();
    for (const auto& name : config_.analysis.excludedPlugins)
        session_->userRetained.insert(toLower(name));
    DependencyEngine::evaluateEligibility(*session_, analysisOptions(),
                                          dependencies_ ? &*dependencies_ : nullptr);
    if (db_)
        db::DatabaseWriter(*db_).updatePlugins(*session_);
}

namespace {

// Outputs of earlier builds in the load order, and the plugins they compiled that are switched off.
void reportEarlierBuilds(const Session& session, ValidationReport& v)
{
    auto sample = [](const std::vector<std::string>& names) {
        std::string t;
        for (size_t i = 0; i < names.size() && i < 30; ++i)
            t += (i ? ", " : "") + names[i];
        if (names.size() > 30)
            t += ", ... and " + std::to_string(names.size() - 30) + " more";
        return t;
    };
    // Installed plugins switched off in plugins.txt that no earlier build's record accounts for.
    std::vector<std::string> unaccounted;
    for (const auto& p : session.plugins)
        if (!p.active && !p.generated && !p.implicit && !p.ghosted && p.error.empty())
            unaccounted.push_back(p.name);
    for (const auto& b : session.earlierBuilds) {
        const std::string what = b.output + (b.active ? " (enabled)" : " (switched off)") +
                                 " is the output of an earlier build";
        if (b.known() && !b.switchedOff.empty()) {
            v.fail(Severity::Info, "Earlier Build",
                   what + ". " + std::to_string(b.switchedOff.size()) +
                       " plugin(s) it compiled are switched off in plugins.txt; they are read as sources in their "
                       "place in the load order, so this build does not leave them out (from " + b.source + "): " +
                       sample(b.switchedOff),
                   b.output);
        } else if (b.known()) {
            v.fail(Severity::Info, "Earlier Build",
                   what + "; every plugin it compiled is enabled again (from " + b.source + ")", b.output);
        } else if (!unaccounted.empty()) {
            v.fail(Severity::Error, "Earlier Build",
                   what + ", but the list of plugins it compiled was not found (no " + earlier::kCompiledListFile +
                       " installed with it, no export folder holding it, nothing in the results database). Plugins it "
                       "compiled that are still switched off would be read as uninstalled and left out of this build. "
                       "Switch them back on (they are in that build's Multiplexer_DisablePlugins.txt), or remove " +
                       b.output + " from the game if it is no longer used, then scan again. Switched off now: " +
                       sample(unaccounted),
                   b.output);
        } else {
            v.fail(Severity::Info, "Earlier Build",
                   what + "; no installed plugin is switched off, so nothing it compiled can be missing", b.output);
        }
    }
}

} // namespace

void Pipeline::prepareCompileConfig()
{
    if (db_) {
        auto resolutions = db::DatabaseWriter(*db_).loadResolutions(*session_);
        for (const auto& [k, v] : resolutions)
            config_.compile.forcedWinners.emplace(k, v);
    }
    if (config_.fullRebuild) // FormIDs are assigned anew
        config_.compile.previousFormMap.clear();
    else if (config_.compile.previousFormMap.empty() && !session_->buildRecordsDirectory.empty()) {
        // The latest finished export's FormID map: FormIDs stay the same from build to build.
        auto previous = session_->buildRecordsDirectory / "Multiplexer_FormMap.tsv";
        if (std::filesystem::exists(previous))
            config_.compile.previousFormMap = previous;
    }
}

PipelineConfig Pipeline::compileInputs() const
{
    PipelineConfig c = config_;
    c.compile.acceptFormIdChanges = false; // what is being decided, not an input of the result
    return c;
}

bool Pipeline::finishCompile()
{
    exported_.reset();
    compiledAt_ = std::time(nullptr);
    if (db_) {
        db::DatabaseWriter w(*db_);
        {
            log::StepTimer t("compile: writing the compilation to the results database");
            w.writeCompilation(*session_, *compiled_);
        }
        {
            // Like the scan's tables: about 1.4 million rows on a large load order, kept while they are unchanged.
            log::StepTimer t("compile: writing the asset trace to the results database");
            const std::string key = std::to_string(db::DatabaseWriter::assetTraceHash(*compiled_, assetTrace_)) +
                                    "|" + scanTablesVersion();
            const auto stored = w.meta("asset_trace_key");
            if (stored && *stored == key) {
                spdlog::info("Asset trace unchanged since the last compilation: its {} rows kept",
                             assetTrace_.assets.size());
            } else {
                w.setMeta("asset_trace_key", ""); // until written in full
                w.writeAssetTrace(*compiled_, assetTrace_);
                w.setMeta("asset_trace_key", key);
            }
        }
        log::StepTimer t("compile: writing the validation to the results database");
        w.writeValidation("pre-export", *validation_, true);
    }
    const bool ok = !validation_->critical();
    recordInHistory(ok);
    // A build that stops is never exported, so its reports would be nowhere: they go beside the results
    // database instead (the support bundle takes them), and go once a later compilation passes.
    if (const auto dir = stoppedReportsDirectory(config_); !dir.empty()) {
        std::error_code ec;
        if (ok) {
            std::filesystem::remove_all(dir, ec);
        } else {
            try {
                log::StepTimer t("compile: writing the reports of the stopped build");
                std::filesystem::remove_all(dir, ec);
                writeReports(dir);
            } catch (const std::exception& e) {
                spdlog::warn("Could not write the reports of the stopped build: {}", e.what());
            }
        }
    }
    return ok;
}

std::vector<std::string> Pipeline::allowedBackNotInstalled() const
{
    std::vector<std::string> out;
    if (!scanned())
        return out;
    for (const auto& n : config_.compile.allowReturn)
        if (!session_->findPlugin(n))
            out.push_back(n);
    return out;
}

std::filesystem::path Pipeline::buildHistoryFile(const PipelineConfig& config)
{
    if (config.databasePath.empty())
        return {};
    return (config.databasePath.has_parent_path() ? config.databasePath.parent_path()
                                                  : std::filesystem::current_path()) /
           build_history::kFile;
}

void Pipeline::recordInHistory(bool ok)
{
    const auto file = buildHistoryFile(config_);
    if (file.empty() || !compiled_)
        return;
    BuildHistoryEntry e;
    e.time = std::time(nullptr);
    const auto* cmp = comparison();
    e.kind = config_.fullRebuild ? "Full Rebuild" : cmp ? "Update Build" : "First build";
    e.outcome = ok ? "compiled" : "stopped";
    e.appVersion = versionString();
    e.pluginSources = pluginSourcesName(config_.install.sources);
    for (auto pi : session_->loadOrder)
        if (!session_->plugins[pi].generated)
            e.pluginsRead++;
    e.pluginsCompiled = compiled_->compiledPlugins.size();
    e.outputs = compiled_->outputs.size();
    e.records = compiled_->records.size();
    for (const auto& is : validation_->issues)
        if (is.severity == Severity::Error)
            e.blockingErrors++;
    if (cmp) {
        e.compared = true;
        e.kept = cmp->kept;
        e.added = cmp->added.size();
        e.moved = cmp->moved.size();
        e.renumbered = cmp->renumbered.size();
        e.removed = cmp->removed.size();
        e.newlyCompiled = cmp->newlyCompiled.size();
        e.returned = cmp->returned.size();
        e.newlyCompiledNames = cmp->newlyCompiled;
        e.returnedNames = cmp->returned;
    }
    // What changed since the build exported before: the scan's change report against it.
    if (changes_.status != BuildStatus::NotBuilt)
        for (const auto& item : changes_.items) {
            if (item.category != "Plugin")
                continue;
            auto add = [&](std::vector<std::string>& l, size_t& count) {
                ++count;
                if (l.size() < build_history::kNamesKept)
                    l.push_back(item.name);
            };
            if (item.kind == "Added")
                add(e.pluginsAdded, e.pluginsAddedCount);
            else if (item.kind == "Updated" || item.kind == "Modified")
                add(e.pluginsUpdated, e.pluginsUpdatedCount);
            else if (item.kind == "Removed" || item.kind == "Missing")
                add(e.pluginsRemoved, e.pluginsRemovedCount);
        }
    e.seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - compileStarted_).count();
    build_history::append(file, e);
}

std::filesystem::path Pipeline::stoppedReportsDirectory(const PipelineConfig& config)
{
    if (config.databasePath.empty())
        return {};
    return (config.databasePath.has_parent_path() ? config.databasePath.parent_path()
                                                  : std::filesystem::current_path()) /
           "Stopped Build Reports";
}

bool Pipeline::compile(ProgressSink& progress)
{
    compileStarted_ = std::chrono::steady_clock::now();
    if (!conflicts_)
        analyse(progress);
    applyWholeTypeMerges();
    prepareCompileConfig();
    // Accepting FormID changes for the compilation that just stopped on them: that compilation's records,
    // outputs and every other check do not depend on the acceptance (it only grades one finding), so when
    // nothing that shapes a compilation changed since (the whole configuration compared, and scanning,
    // analysing or a patch plan choice discard the stamp), the result is kept and only that finding is
    // graded again, exactly as compiling again would grade it.
    if (config_.compile.acceptFormIdChanges && compiled_ && validation_ && formIdGate_ && lastCompileInputs_ &&
        *lastCompileInputs_ == compileInputs()) {
        auto& issue = validation_->issues.at(*formIdGate_);
        issue.severity = Severity::Warning;
        issue.message = formIdGateText_ + " Accepted for this build.";
        --validation_->errors;
        ++validation_->warnings;
        formIdGate_.reset();
        reusedCompile_ = true;
        spdlog::info("FormID changes accepted: the compilation just made is kept instead of compiling again");
        return finishCompile();
    }
    reusedCompile_ = false;
    lastCompileInputs_.reset();
    formIdGate_.reset();
    // Compile, and while validation finds records that cannot be written safely, set their source
    // plugins (or patch records) aside and compile again. Each round only ever removes work.
    session_->autoRetained.clear();
    session_->previsChecks.clear();
    session_->newCellChecks.clear();
    session_->redirectFailed.clear();
    CompileOptions options = config_.compile;
    if (diagnostics::detectHandleCapRaise(session_->install.gamePath).installed)
        options.referenceHandles = diagnostics::kRaisedReferenceHandles;
    // The reviewed compatibility patch plan: the changes to carry, for the records that are Ready.
    options.plannedChanges.clear();
    if (options.applyPatchPlan && plan_)
        for (const auto& pr : plan_->records) {
            if (pr.status != PlanStatus::Ready)
                continue;
            auto& ids = options.plannedChanges[pr.conflict->key.packed()];
            for (const auto& pe : pr.entries)
                if (pe.action == PlanAction::CarryForward)
                    ids.push_back(pr.conflict->changes[pe.change].changeId);
        }

    // Archive loaders need the output mod to override the original plugin files, which only a
    // Mod Organizer 2 mod folder does. Anywhere else they would overwrite the originals.
    // Where the next export will write (it does not exist yet: every export gets a new folder).
    const auto outputDir = pendingOutputDirectory();
    std::string loadersOff; // why archive loaders are not used, for the validation report
    const std::string outputMod = loaderMod(&loadersOff);
    options.archiveLoaders = !outputMod.empty();
    if (options.autoMerge) // with it off, nothing is rewritten and no group is needed
        for (const auto& g : AutoMerger::sameOutputGroups(*session_)) {
            auto& keys = options.sameOutputGroups.emplace_back();
            for (const auto& k : g)
                keys.push_back(k.packed());
        }
    // The F4SE archive loader: the archive list is not limited to what the game reads of the INI.
    std::string archiveLoaderOff;
    if (config_.f4seArchiveLoader) {
        std::error_code ec;
        if (session_->install.config.runtime != RuntimeProfile::OldGen_1_10_163)
            archiveLoaderOff = "it has been tested on Fallout 4 1.10.163 only";
        else if (config_.archiveLoaderDll.empty() || !std::filesystem::is_regular_file(config_.archiveLoaderDll, ec))
            archiveLoaderOff = std::string(Exporter::kArchiveLoaderDll) + " was not found next to the application (" +
                               pathToUtf8(config_.archiveLoaderDll) + ")";
    }
    const bool archiveLoaderOn = config_.f4seArchiveLoader && archiveLoaderOff.empty();
    spdlog::info("F4SE archive loader: {}", archiveLoaderOn                 ? std::string("on")
                                            : config_.f4seArchiveLoader     ? "turned on but not used: " + archiveLoaderOff
                                                                            : std::string("off (Settings > Archives)"));
    std::map<std::string, std::string> isolatedPatchRecords; // record label -> finding
    if (autoMerge_)
        autoMerge_->keptOut.clear();
    // The rounds compile the same load order again with plugins set aside: each hands the next its merges and
    // the previous build's FormID map instead of reading them from the cache and the file again.
    CompileReuse reuse;
    // The automatic output count starts from the last build's (a rebuild nearly always keeps it).
    if (options.autoOutputs && db_ && !config_.fullRebuild)
        if (const auto build = db::DatabaseWriter(*db_).loadSnapshot("build"))
            reuse.outputCountHint = build->outputCount;
    for (int round = 0;; ++round) {
        DependencyEngine::evaluateEligibility(*session_, analysisOptions(), dependencies_ ? &*dependencies_ : nullptr);
        const auto roundStart = std::chrono::steady_clock::now();
        const uint64_t roundPeakBefore = platform::processMemory().peak;
        compiled_ = CompilationEngine::compile(*session_, options, progress, &reuse);
        const double compileSeconds =
            std::chrono::duration<double>(std::chrono::steady_clock::now() - roundStart).count();
        validation_ = ValidationEngine::validate(*session_, *compiled_, progress);
        const double validateSeconds =
            std::chrono::duration<double>(std::chrono::steady_clock::now() - roundStart).count() - compileSeconds;
        size_t isolated = 0;
        // Master Redirection: a plugin whose copy cannot be written faithfully is not redirected, so its
        // masters stay in the load order (fail closed) and the compilation runs again.
        for (const auto& rp : compiled_->redirected)
            if (!rp.failure.empty() &&
                session_->redirectFailed.emplace(session_->plugins[rp.plugin].key, rp.failure).second)
                ++isolated;
        // References that cannot be written faithfully (fail closed, unless written as null on request):
        // the plugin that stores each stays in the load order, so the game reads its own data unchanged.
        for (const auto& br : compiled_->brokenReferences)
            if (br.plugin < session_->plugins.size() && compiled_->isCompiled(br.plugin) &&
                session_->autoRetained
                    .emplace(session_->plugins[br.plugin].key,
                             "Broken reference: " + br.message +
                                 ". It stays in the load order, so the game reads its own data unchanged; to compile it "
                                 "anyway with such references written as null (lossy), turn on \"Write broken "
                                 "references as null\" (Compilation page, or --broken-references-as-null)")
                    .second)
                ++isolated;
        // Data\<plugin>.ini of compiled plugins: carried into an output's INI, read after every plugin that
        // stays; a plugin whose setting would end with another value stays in the load order.
        {
            std::vector<uint8_t> flag(session_->plugins.size(), 0);
            for (auto pi : compiled_->compiledPlugins)
                flag[pi] = 1;
            for (const auto& [pi, why] : plugin_ini::conflicts(*session_, flag))
                if (session_->autoRetained.emplace(session_->plugins[pi].key, "Plugin INI: " + why).second)
                    ++isolated;
        }
        // Advanced Users Auto-Merger: plan and check the rewritten copies; a plugin whose copy fails a
        // check stays in the load order (fail closed) and the compilation runs again.
        if (autoMerge_)
            for (const auto& [pi, why] : AutoMerger::plan(*session_, *compiled_, outputDir, *autoMerge_))
                if (session_->autoRetained.emplace(session_->plugins[pi].key, why).second)
                    ++isolated;
        // A compiled plugin whose archives would lose files to other archives (INI list) changes what
        // the game shows: it stays in the load order instead.
        if (config_.keepArchivePriority)
            for (const auto& [pi, files] : ValidationEngine::archiveLosers(*session_, *compiled_))
                if ((!config_.archiveWinnerCopies || files > config_.archiveWinnerCopyLimit) &&
                    session_->autoRetained
                        .emplace(session_->plugins[pi].key,
                                 "Archive priority: " + std::to_string(files) +
                                     " files its archives provide today would be served by other archives once "
                                     "they load from the INI list (before every plugin's own archives)" +
                                     (config_.archiveWinnerCopies
                                          ? ", more than the " + std::to_string(config_.archiveWinnerCopyLimit) +
                                                " kept as loose copies"
                                          : std::string()) +
                                     ". On Mod Organizer 2, with the output inside the mods folder, archive "
                                     "loaders keep their place")
                        .second)
                    ++isolated;
        // The INI archive list must fit the 1,024-byte buffer the game reads it into: past it, archives
        // never load. Full plugins first (compiling them frees the slots that matter), then light ones,
        // each in load order; a plugin whose archives no longer fit stays in the load order.
        if (!compiled_->archivesToRegister.empty() && !archiveLoaderOn) {
            const auto list = Exporter::archiveList(*session_, *compiled_, outputDir);
            if (join(list, ", ").size() > Exporter::kArchiveListLimit) {
                std::unordered_set<std::string> ours, present;
                for (const auto& a : compiled_->archivesToRegister)
                    ours.insert(toLower(a));
                size_t used = 0;
                for (const auto& a : list)
                    if (!ours.count(toLower(a))) {
                        used += (used ? 2 : 0) + a.size();
                        present.insert(toLower(a));
                    }
                const std::string lang =
                    session_->install.config.language.empty() ? "en" : session_->install.config.language;
                std::vector<PluginIndex> owners;
                for (auto pi : compiled_->compiledPlugins)
                    if (!compiled_->hasArchiveLoader(pi))
                        owners.push_back(pi);
                std::stable_sort(owners.begin(), owners.end(), [&](PluginIndex a, PluginIndex b) {
                    const auto& pa = session_->plugins[a];
                    const auto& pb = session_->plugins[b];
                    if (pa.isLight() != pb.isLight())
                        return !pa.isLight();
                    return pa.loadOrder < pb.loadOrder;
                });
                for (auto pi : owners) {
                    const auto& p = session_->plugins[pi];
                    std::vector<std::string> archives;
                    for (const auto& a : AssetScanner::pluginArchiveNames(p, lang))
                        if (session_->vfs.find(toLower(a)) && !present.count(toLower(a)))
                            archives.push_back(a);
                    if (archives.empty())
                        continue;
                    size_t cost = 0;
                    for (const auto& a : archives)
                        cost += 2 + a.size();
                    if (used == 0)
                        cost -= 2;
                    if (used + cost <= Exporter::kArchiveListLimit) {
                        used += cost;
                        for (const auto& a : archives)
                            present.insert(toLower(a));
                    } else if (session_->autoRetained
                                   .emplace(p.key, "Archive list full: Fallout 4 reads at most " +
                                                       std::to_string(Exporter::kArchiveListLimit) +
                                                       " characters of SResourceArchiveList2, and its archives (" +
                                                       join(archives, ", ") +
                                                       ") no longer fit, so they would never load. Turn on the F4SE "
                                                       "archive loader (Settings > Archives, or --archive-loader) "
                                                       "to compile it; on Mod Organizer 2, with the output inside "
                                                       "the mods folder, archive loaders need no INI list either")
                                   .second) {
                        ++isolated;
                    }
                }
            }
        }
        spdlog::info("Compile round {}: compiled in {:.1f} s, validated in {:.1f} s, checks after it {:.1f} s ({})",
                     round + 1, compileSeconds, validateSeconds,
                     std::chrono::duration<double>(std::chrono::steady_clock::now() - roundStart).count() -
                         compileSeconds - validateSeconds,
                     log::StepTimer::memoryNote(roundPeakBefore));
        if (isolated && round < 8)
            continue;
        if (!validation_->critical() || !config_.autoIsolate || round >= 8)
            break;
        for (const auto& is : validation_->issues) {
            if (is.severity != Severity::Error || !is.record.valid())
                continue;
            auto it = compiled_->indexByKey.find(is.record);
            if (it == compiled_->indexByKey.end())
                continue;
            const auto& e = compiled_->records[it->second];
            if (e.patch || e.configOnly) { // a record written only to merge: left out next round
                if (options.skipPatchRecords.insert(e.key.packed()).second) {
                    isolatedPatchRecords.emplace(session_->formLabel(e.key), is.message);
                    ++isolated;
                }
                continue;
            }
            std::vector<PluginIndex> sources;
            if (e.isNew)
                sources.push_back(e.key.origin);
            else
                for (auto pi : e.chain)
                    if (compiled_->isCompiled(pi))
                        sources.push_back(pi);
            for (auto pi : sources)
                if (session_->autoRetained.emplace(session_->plugins[pi].key, is.message).second)
                    ++isolated;
        }
        if (isolated == 0)
            break; // the remaining errors are not tied to a plugin or record
        spdlog::info("Validation round {}: kept {} plugins and {} patch records aside; compiling again", round + 1,
                     session_->autoRetained.size(), options.skipPatchRecords.size());
    }
    log::StepTimer afterRounds("compile: findings after the rounds (kept out, cells, redirection, archive loaders)");
    for (const auto& [key, reason] : session_->autoRetained) {
        const auto* p = session_->findPlugin(key);
        validation_->fail(Severity::Warning, "Kept Out Automatically",
                          (p ? p->name : key) +
                              (reason.rfind("Advanced Users Auto-Merger", 0) == 0 ||
                                       reason.rfind("Archive priority", 0) == 0 ||
                                       reason.rfind("Archive list full", 0) == 0
                                   ? " stays in the load order: " + reason
                                   : " stays in the load order because one of its records could not be written "
                                     "safely: " + reason),
                          p ? p->name : key);
    }
    reportEarlierBuilds(*session_, *validation_);
    if (autoMerge_)
        for (const auto& f : autoMerge_->files) {
            if (f.validation.empty())
                continue;
            for (auto pi : f.plugins)
                if (compiled_->isCompiled(pi))
                    validation_->fail(Severity::Error, "Auto-Merger",
                                      session_->plugins[pi].name + " is compiled but " + f.path +
                                          " could not be rewritten safely: " + f.validation,
                                      session_->plugins[pi].name);
        }
    for (const auto& [cell, text] : session_->previsChecks)
        validation_->fail(Severity::Info, "Previs Check", text, session_->pluginName(cell.origin),
                          session_->loadOrderFormId(cell));
    // Stage PC1 (read only): which new cells' files could move, and the plugins that would no longer be kept
    // out by their cells.
    if (!session_->newCellChecks.empty()) {
        std::map<PluginIndex, std::pair<size_t, size_t>> perPlugin; // movable, cells
        for (const auto& [cell, a] : session_->newCellChecks) {
            auto& [movable, cells] = perPlugin[cell.origin];
            movable += a.movable;
            ++cells;
        }
        size_t cells = 0, movableCells = 0, plugins = 0;
        std::vector<std::pair<size_t, std::string>> byPlugin; // cells, "Plugin: n cells, m movable"
        for (const auto& [p, counts] : perPlugin) {
            movableCells += counts.first;
            cells += counts.second;
            plugins += counts.first == counts.second;
            byPlugin.push_back({counts.second, session_->plugins[p].name + " " + std::to_string(counts.second) +
                                                   " (" + std::to_string(counts.first) + " movable)"});
        }
        std::sort(byPlugin.begin(), byPlugin.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
        std::string top;
        for (size_t i = 0; i < byPlugin.size() && i < 10; ++i)
            top += (i ? ", " : "") + byPlugin[i].second;
        // The summary first: reports keep a limited number of rows per check.
        validation_->fail(Severity::Info, "Precombined Cell Check",
                          "Summary: " + std::to_string(movableCells) + " of " + std::to_string(cells) +
                              " new cells kept out for their precombine or previs data could have their files moved "
                              "(stage PC2); " + std::to_string(plugins) + " of " + std::to_string(perPlugin.size()) +
                              " plugins would then no longer be kept out by their cells. " +
                              std::string(config_.compile.movePrecombinedCells
                                              ? "Those that can move are moved (Precombined Cell Moved); these could not. "
                                              : "Nothing is moved: turn on Move precombined new cells to move them. ") +
                              "By plugin: " + top + (byPlugin.size() > 10 ? ", ..." : "") + ".");
        for (const auto& [cell, a] : session_->newCellChecks)
            validation_->fail(Severity::Info, "Precombined Cell Check", a.text, session_->pluginName(cell.origin),
                              session_->loadOrderFormId(cell));
    }
    for (const auto& [label, reason] : isolatedPatchRecords)
        validation_->fail(Severity::Warning, "Kept Out Automatically",
                          label + " was left out of the patch (last plugin wins for it): " + reason);
    if (db_ && !session_->autoRetained.empty())
        db::DatabaseWriter(*db_).updatePlugins(*session_);

    // The rounds stopped while a plugin's copy still could not be written: its compiled masters would leave
    // it without them. Never export that.
    for (const auto& rp : compiled_->redirected)
        if (!rp.failure.empty())
            for (PluginIndex m : session_->plugins[rp.plugin].masters)
                if (m != kInvalidPlugin && compiled_->isCompiled(m))
                    validation_->fail(Severity::Error, "Master Redirection",
                                      rp.name + " cannot be redirected (" + rp.failure + "), but its master " +
                                          session_->plugins[m].name + " was compiled. Compile again",
                                      rp.name);
    for (const auto& [key, why] : session_->redirectFailed) {
        const auto* p = session_->findPlugin(key);
        validation_->fail(Severity::Warning, "Master Redirection",
                          (p ? p->name : key) + " is not redirected: " + why +
                              ". Its masters stay in the load order with it.",
                          p ? p->name : key);
    }
    for (const auto& rp : compiled_->redirected)
        if (rp.failure.empty())
            validation_->fail(Severity::Info, "Master Redirection",
                              rp.name + " stays in the load order as a copy in the output that lists the outputs "
                                        "instead of " + join(rp.replacedMasters, ", ") + " (" +
                                  std::to_string(rp.translated) + " FormIDs translated, " +
                                  std::to_string(rp.dropped) + " overrides left to the outputs or later plugins as "
                                  "today, " + std::to_string(rp.winnerCopies) +
                                  " cells or other containers written as the game shows them today). It loads after "
                                  "the outputs; switching the output mod off restores the original.",
                              rp.name);
    for (auto pi : compiled_->masterPlaceholders) {
        std::vector<std::string> by;
        for (const auto& [q, m] : session_->unusedMasters)
            if (m == pi)
                by.push_back(session_->plugins[q].name);
        validation_->fail(Severity::Info, "Master Placeholders",
                          session_->plugins[pi].name + " is compiled; an empty placeholder plugin with its name keeps " +
                              join(by, ", ") + " loading (they list it as a master but use none of its records). "
                              "Keep " + session_->plugins[pi].name + " enabled.");
    }
    if (!compiled_->archiveLoaders.empty()) {
        // The output mod must win over every mod whose plugin it replaces with a loader.
        const ModInfo* out = nullptr;
        for (const auto& m : session_->install.mods)
            if (iequals(m.name, outputMod))
                out = &m;
        std::vector<std::string> above;
        for (auto pi : compiled_->archiveLoaders) {
            const auto& p = session_->plugins[pi];
            for (const auto& m : session_->install.mods)
                if (out && iequals(m.name, p.sourceMod) && m.priority > out->priority)
                    above.push_back(p.name + " (" + m.name + ")");
        }
        if (!out)
            validation_->fail(Severity::Info, "Archive Loaders",
                              std::to_string(compiled_->archiveLoaders.size()) +
                                  " compiled plugins keep their archives through archive loaders in '" + outputMod +
                                  "'. After exporting, refresh Mod Organizer and keep that mod at the bottom of the "
                                  "left pane so it overrides the original plugins.");
        else if (!above.empty())
            validation_->fail(Severity::Warning, "Archive Loaders",
                              "Move '" + outputMod + "' to the bottom of Mod Organizer's left pane: these mods are "
                              "below it, so their original plugins would win over the archive loaders: " +
                                  join(above, ", "));
        else
            validation_->pass();
    }

    // Make the baseline visible: archives an earlier build put in the INI list count as their plugin's.
    if (!session_->registeredArchives.empty() || session_->restoredArchives)
        validation_->fail(Severity::Info, "Archive Priority",
                          std::to_string(session_->restoredArchives) + " archives in the INI list were added by an "
                          "earlier build (" + std::to_string(session_->registeredArchives.size()) +
                          " listed in Multiplexer_RegisteredArchives.txt); they are compared as their plugin's own "
                          "archives, where the game loaded them before");
    compiled_->f4seArchiveLoader = archiveLoaderOn && !compiled_->archivesToRegister.empty();
    if (compiled_->f4seArchiveLoader)
        validation_->fail(Severity::Info, "Archive Loader",
                          std::to_string(compiled_->archivesToRegister.size()) +
                              " archives of compiled plugins load through the F4SE archive loader (" +
                              Exporter::kArchiveLoaderDll + ", shipped in the package): the archive list is not limited "
                              "to the 1,023 characters the game reads. Start the game through F4SE");
    else if (!archiveLoaderOff.empty())
        validation_->fail(Severity::Warning, "Archive Loader",
                          std::string("The F4SE archive loader is turned on but not used: ") + archiveLoaderOff +
                              ". The archive list is kept within the 1,023 characters the game reads");
    afterRounds.stop();
    {
        log::StepTimer t("compile: checking archive priority");
        archiveChanges_ = ValidationEngine::checkArchivePriority(*session_, *compiled_);
    }
    if (!loadersOff.empty() && !compiled_->archivesToRegister.empty())
        validation_->fail(Severity::Info, "Archive Loaders",
                          "Archive loaders are not used because " + loadersOff + ". Compiled plugins' archives are "
                          "added to the INI list instead (Apply to Game).");
    if (!archiveChanges_.empty() && config_.archiveWinnerCopies) {
        validation_->fail(Severity::Info, "Archive Priority",
                          std::to_string(archiveChanges_.size()) +
                              " files a compiled plugin's archive serves today would be served by another archive "
                              "once compiled plugins' archives load from the INI list; they are written loose into "
                              "the output folder on export (Multiplexer_ArchiveWinners.tsv), so the same version "
                              "wins");
        validation_->pass();
    } else if (!archiveChanges_.empty()) {
        validation_->fail(Severity::Warning, "Archive Priority",
                          std::to_string(archiveChanges_.size()) +
                              " files would be served by a different archive once compiled plugins' archives load "
                              "from the INI list (they load before every plugin's own archives). The full list is "
                              "written to Multiplexer_ArchivePriority.txt on export. To keep a compiled mod's "
                              "version, exclude that mod from compilation or provide the file loose.");
        size_t shown = 0;
        for (const auto& c : archiveChanges_) {
            if (++shown > 50)
                break;
            validation_->fail(Severity::Warning, "Archive Priority",
                              c.path + ": " + c.before + " (" + c.beforeMod + ") wins today; " + c.after + " (" +
                                  c.afterMod + ") would win after switching");
        }
    } else {
        validation_->pass();
    }
    assetTrace_ = AssetTrace{};
    if (config_.traceAssets) {
        log::StepTimer t("compile: tracing the assets compiled records use");
        assetTrace_ = AssetTracer::trace(*session_, *compiled_, true, progress);
        // Compiling never changes asset paths: a file no installed mod provides was already missing for
        // the source plugin (the game shows the same result). Summed up, with examples.
        size_t missing = 0;
        for (const auto& a : assetTrace_.assets) {
            if (a.found || !a.via.empty())
                continue;
            if (++missing > 50)
                continue;
            const auto& e = compiled_->records[a.record];
            validation_->fail(Severity::Info, "Missing Assets",
                              session_->formLabel(e.key) + " uses " + a.path +
                                  ", which no installed mod provides (as for its source plugin)",
                              compiled_->outputName(e.output), formatFormId(e.rawFormId));
        }
        if (missing)
            validation_->fail(Severity::Info, "Missing Assets",
                              std::to_string(missing) + " asset paths named by compiled records are provided by no "
                              "installed mod. Compiling does not change asset paths, so they were missing for the "
                              "source plugins too (the game shows the same result); the first 50 are listed");
        if (assetTrace_.viaRegisteredArchives)
            validation_->fail(Severity::Info, "Assets",
                              std::to_string(assetTrace_.viaRegisteredArchives) +
                                  " assets come from archives of compiled plugins; they keep loading from their "
                                  "original archives through Multiplexer_Archives.ini");
    }
    // This build compared with the previous one: what moves, what is new, what goes.
    comparison_.reset();
    if (!config_.compile.previousFormMap.empty() && !config_.compile.patchOnly) { // patch only: nothing compiles
        log::StepTimer t("compile: comparing with the previous build");
        BuildSide before;
        if (readBuildSide(config_.compile.previousFormMap.parent_path(), before)) {
            BuildSide after;
            after.mappings = compiled_->mappings;
            for (auto pi : compiled_->compiledPlugins)
                after.compiled.push_back(session_->plugins[pi].name);
            for (const auto& op : compiled_->outputs)
                if (!op.records.empty())
                    after.outputs.push_back(op.name);
            comparison_ = compareBuilds(before, after);
            comparison_->previousSource = pathToUtf8(config_.compile.previousFormMap.parent_path());
            const auto& cmp = *comparison_;
            spdlog::info("Compared with the previous build: {} records keep their FormID, {} new, {} get another "
                         "FormID, {} no longer in the build; {} plugins compiled for the first time, {} back in the "
                         "load order",
                         cmp.kept, cmp.added.size(), cmp.moved.size() + cmp.renumbered.size(), cmp.removed.size(),
                         cmp.newlyCompiled.size(), cmp.returned.size());
            validation_->fail(Severity::Info, "Build Comparison",
                              cmp.same() ? std::string("Same as the previous build: every record keeps its FormID")
                                         : std::to_string(cmp.kept) + " record(s) keep their FormID, " +
                                               std::to_string(cmp.added.size()) + " new, " +
                                               std::to_string(cmp.moved.size() + cmp.renumbered.size()) +
                                               " get another FormID, " + std::to_string(cmp.removed.size()) +
                                               " no longer in the build; " + std::to_string(cmp.newlyCompiled.size()) +
                                               " plugin(s) compiled for the first time, " +
                                               std::to_string(cmp.returned.size()) +
                                               " back in the load order (Compilation Report → Changes since the "
                                               "previous build)");
        }
    }
    // Plugins the last build compiled (switched off since, so saves may hold their records under the
    // outputs' FormIDs) that this build would return to the load order, without the user asking for it:
    // stop and ask instead of doing it silently.
    {
        std::unordered_set<std::string> allowed;
        for (const auto& n : config_.compile.allowReturn)
            allowed.insert(toLower(n));
        for (const auto& p : session_->plugins) {
            if (config_.compile.patchOnly || !p.reactivated || compiled_->isCompiled(p.index) ||
                session_->userRetained.count(p.key))
                continue;
            if (config_.analysis.onlySelected && // not chosen: the user's choice too
                std::none_of(config_.analysis.selectedPlugins.begin(), config_.analysis.selectedPlugins.end(),
                             [&](const std::string& n) { return toLower(n) == p.key; }))
                continue;
            // In the log too, so a support bundle says why each one no longer compiles.
            const std::string why = p.reasons.empty() ? std::string("not compiled") : join(p.reasons, "; ");
            spdlog::info("Returning to the load order{}: {} (compiled by the last build): {}",
                         allowed.count(p.key) ? " (you allowed it)" : ", waiting for your choice", p.name, why);
            if (allowed.count(p.key)) {
                validation_->fail(Severity::Warning, "Returning Plugins",
                                  p.name + " returns to the load order (you allowed it): " + join(p.reasons, "; "),
                                  p.name);
                continue;
            }
            validation_->fail(
                Severity::Error, "Returning Plugins",
                p.name + " was compiled by the last build and is switched off, but this build would return it to the "
                         "load order: " + (p.reasons.empty() ? std::string("not compiled") : join(p.reasons, "; ")) +
                    ". Saves made with the last build hold its records under the outputs' FormIDs; with it back, the "
                    "outputs no longer have them, so those saves lose what they used of it. Allow it back (Compilation "
                    "page, or --allow-return), exclude it yourself (Plugins page), or remove or switch off what keeps "
                    "it out (when a new or updated plugin needs it as a master), then compile again.",
                p.name);
        }
    }
    // Records the previous build placed that would get other FormIDs while that build is in use (its
    // outputs enabled, or plugins it compiled switched off): saves made with it would lose them.
    {
        const bool inUse = std::any_of(session_->earlierBuilds.begin(), session_->earlierBuilds.end(),
                                       [](const EarlierBuild& b) { return b.active; }) ||
                           std::any_of(session_->plugins.begin(), session_->plugins.end(),
                                       [](const PluginInfo& p) { return p.reactivated; });
        size_t changed = 0;
        std::string example;
        for (const auto& e : compiled_->records)
            if (e.formIdChanged && ++changed == 1)
                example = session_->formLabel(e.key);
        if (inUse && changed) {
            const std::string what = std::to_string(changed) + " record(s) the previous build placed would get " +
                                     "other FormIDs (e.g. " + example +
                                     "; the FormID Stability warnings say why). Saves made with the previous build "
                                     "would lose them.";
            if (config_.compile.acceptFormIdChanges) {
                validation_->fail(Severity::Warning, "FormID Stability", what + " Accepted for this build.");
            } else {
                validation_->fail(Severity::Error, "FormID Stability",
                                  what + " Compile anyway only if you start a new game or accept that loss (the "
                                         "Compilation page asks; --accept-formid-changes on the command line).");
                formIdGate_ = validation_->issues.size() - 1;
                formIdGateText_ = tidyPlurals(what);
            }
        }
    }
    // New records of the build in use that this one does not write: saves made with it lose them, whatever
    // keeps their FormIDs. Grouped by plugin and why, so the cause is plain (a mod removed, a plugin now kept in
    // the load order, a record its update removed).
    if (!compiled_->lostFromPrevious.empty()) {
        const bool inUse = std::any_of(session_->earlierBuilds.begin(), session_->earlierBuilds.end(),
                                       [](const EarlierBuild& b) { return b.active; }) ||
                           std::any_of(session_->plugins.begin(), session_->plugins.end(),
                                       [](const PluginInfo& p) { return p.reactivated; });
        using Why = CompiledOutput::LostRecord::Why;
        std::map<std::pair<std::string, Why>, std::pair<size_t, std::string>> byPlugin; // count, example
        for (const auto& l : compiled_->lostFromPrevious) {
            auto& [n, example] = byPlugin[{l.sourcePlugin, l.why}];
            if (n++ == 0) {
                char id[16];
                std::snprintf(id, sizeof(id), "%06X", l.objectId);
                example = (l.editorId.empty() ? std::string() : l.editorId + " ") + "[" + l.outputPlugin + ":" + id + "]";
            }
        }
        spdlog::info("{} new records of the previous build are not in this one ({} plugins)",
                     compiled_->lostFromPrevious.size(), byPlugin.size());
        if (inUse)
            for (const auto& [k, v] : byPlugin) {
                const auto& [plugin, why] = k;
                const auto& [n, example] = v;
                const std::string count = std::to_string(n) + " new record" + (n == 1 ? "" : "s");
                const char* are = n == 1 ? "is" : "are";
                const char* them = n == 1 ? "it" : "them";
                std::string text;
                switch (why) {
                case Why::PluginGone:
                    text = plugin + " is no longer in the load order: its " + count + " (e.g. " + example +
                           ") in the build in use " + are + " not in this build";
                    break;
                case Why::PluginNotCompiled:
                    text = plugin + " stays in the load order in this build: its " + count + " (e.g. " + example +
                           ") " + are + " back under its own FormIDs, not the ones the build in use gave " + them;
                    break;
                case Why::RecordGone:
                    text = plugin + " no longer has " + count + " the build in use placed (e.g. " + example +
                           "; removed by an update of the mod, or no longer compiled)";
                    break;
                }
                validation_->fail(Severity::Warning, "Save Impact",
                                  text + ". Saves made with the build in use lose " + them +
                                      " (items, NPCs, placed objects, quests). Keep the build in use for those saves, "
                                      "or start a new game");
            }
    }
    lastCompileInputs_ = compileInputs();
    return finishCompile();
}

// A failed export leaves nothing that looks like a result: the plugins it wrote and the package
// zip are removed, relinked copies are rolled back, and a note says why.
void Pipeline::markBuildFailed(const std::filesystem::path& directory, const std::filesystem::path& packageRoot,
                               const std::vector<std::filesystem::path>& written, const std::string& reason)
{
    std::error_code ec;
    for (const auto& f : written)
        std::filesystem::remove(f, ec);
    std::filesystem::remove(packageRoot / "Multiplexer Output.zip", ec);
    AutoMerger::rollback(directory);
    std::filesystem::create_directories(packageRoot, ec);
    std::ofstream out(packageRoot / kBuildFailedMarker, std::ios::binary | std::ios::trunc);
    out << "This build FAILED and must not be installed.\n\n"
        << "Reason: " << reason << "\n\n"
        << "The output plugins of this build and the package zip were removed; relinked scripts and configs were "
           "rolled back. Anything else in this folder is left over and is not a current result. Fix the problem "
           "named above (the Validation page lists every finding) and build again; a successful export removes "
           "this file.\n";
    spdlog::error("Export failed: {}", reason);
}

std::vector<std::filesystem::path> Pipeline::workingFiles() const
{
    // The results database and the build cache stay open while the app runs (with SQLite's side files).
    std::vector<std::filesystem::path> out;
    auto add = [&](const std::filesystem::path& p) {
        if (p.empty())
            return;
        for (const char* suffix : {"", "-journal", "-wal", "-shm"}) {
            auto f = p;
            f += suffix;
            out.push_back(f);
        }
    };
    add(config_.databasePath);
    add(config_.cachePath.empty() && !config_.databasePath.empty() ? BuildCache::defaultPathFor(config_.databasePath)
                                                                   : config_.cachePath);
    return out;
}

output::Location Pipeline::outputLocation() const
{
    return output::locate(*session_, config_.exportOptions.outputDirectory, config_.exportOptions.intoModManager);
}

std::vector<output::Location> Pipeline::exportLocations() const
{
    std::vector<output::Location> out{outputLocation()};
    const auto other =
        output::locate(*session_, config_.exportOptions.outputDirectory, !config_.exportOptions.intoModManager);
    auto key = [](const std::filesystem::path& p) {
        return toLower(pathToUtf8(std::filesystem::absolute(p).lexically_normal().generic_u8string()));
    };
    if (!other.root.empty() && key(other.root) != key(out.front().root))
        out.push_back(other);
    return out;
}

std::filesystem::path Pipeline::previousBuildDirectory() const
{
    const auto loc = outputLocation();
    if (loc.layout == output::Layout::GameData)
        return loc.root;
    // The latest export of either choice (package, or straight into the mod manager): the newest FormID
    // map, so switching between them keeps every FormID.
    {
        std::filesystem::path best;
        std::filesystem::file_time_type bestTime{};
        for (const auto& l : exportLocations()) {
            if (l.layout == output::Layout::GameData)
                continue;
            const auto latest = output::latestRun(l);
            if (!latest)
                continue;
            const auto dir = output::dataDir(*latest, l.layout);
            std::error_code ec;
            const auto t = std::filesystem::last_write_time(dir / "Multiplexer_FormMap.tsv", ec);
            if (best.empty() || (!ec && t > bestTime)) {
                best = dir;
                bestTime = ec ? std::filesystem::file_time_type{} : t;
            }
        }
        if (!best.empty())
            return best;
    }
    // Before export folders: the single output folder earlier versions wrote (only ever read).
    std::vector<std::filesystem::path> legacy;
    if (!config_.exportOptions.outputDirectory.empty())
        legacy.push_back(config_.exportOptions.outputDirectory);
    legacy.push_back(Exporter::defaultOutputDirectory(*session_));
    for (const auto& d : legacy)
        if (std::filesystem::exists(d / "Multiplexer_FormMap.tsv"))
            return d;
    return {};
}

std::filesystem::path Pipeline::pendingOutputDirectory() const
{
    const auto loc = outputLocation();
    switch (loc.layout) {
    case output::Layout::GameData: return loc.root;
    case output::Layout::ModFolder: return loc.root / "Multiplexer Output (newest export)";
    case output::Layout::Package: break;
    }
    return loc.root / "Multiplexer Output (newest export)" / "Data";
}

namespace {

// Pairs of plugins that edit the same record and whose order differs from `oldOrder` (active plugins at
// the build): only such a move can change which version of a record wins. A move between plugins that
// share no record changes nothing the build decided. Up to `limit` pairs, as "A before B (now after)".
std::vector<std::string> conflictingMoves(const Session& s, const std::vector<std::string>& oldOrder,
                                          const std::vector<std::string>& newOrder, size_t limit)
{
    std::unordered_map<std::string, int> oldPos, newPos;
    for (size_t i = 0; i < oldOrder.size(); ++i)
        oldPos.emplace(toLower(oldOrder[i]), static_cast<int>(i));
    for (size_t i = 0; i < newOrder.size(); ++i)
        newPos.emplace(toLower(newOrder[i]), static_cast<int>(i));
    std::vector<int> oldOf(s.plugins.size(), -1), newOf(s.plugins.size(), -1);
    for (const auto& p : s.plugins) {
        const auto name = toLower(p.name);
        if (auto it = oldPos.find(name); it != oldPos.end())
            oldOf[p.index] = it->second;
        if (auto it = newPos.find(name); it != newPos.end())
            newOf[p.index] = it->second;
    }
    std::set<std::pair<PluginIndex, PluginIndex>> pairs;
    std::vector<PluginIndex> editors;
    for (const auto& g : s.groups) {
        if (g.size() < 2)
            continue;
        // The plugins that edit this record and were in both load orders, in today's order.
        editors.clear();
        for (const auto& inst : s.instances(g))
            if (inst.plugin < oldOf.size() && oldOf[inst.plugin] >= 0 && newOf[inst.plugin] >= 0)
                editors.push_back(inst.plugin);
        std::sort(editors.begin(), editors.end(), [&](PluginIndex a, PluginIndex b) { return newOf[a] < newOf[b]; });
        int maxOld = -1;
        PluginIndex maxPlugin = kInvalidPlugin;
        for (auto pi : editors) {
            if (oldOf[pi] < maxOld)
                pairs.insert({maxPlugin, pi});
            else {
                maxOld = oldOf[pi];
                maxPlugin = pi;
            }
        }
        if (pairs.size() >= limit)
            break;
    }
    std::vector<std::string> out;
    for (const auto& [a, b] : pairs)
        // `a` comes first in today's order but loaded after `b` at the build.
        out.push_back(s.plugins[a].name + " now loads before " + s.plugins[b].name +
                      " (they edit the same records; it loaded after it at the build)");
    return out;
}

// After the export folder is renamed from "<name>.tmp" to "<name>": the same paths in the new place.
void rebase(std::filesystem::path& p, const std::string& from, const std::filesystem::path& to)
{
    if (p.empty())
        return;
    const std::string s = pathToUtf8(p.lexically_normal().generic_u8string());
    if (s.size() >= from.size() && s.compare(0, from.size(), from) == 0 && (s.size() == from.size() || s[from.size()] == '/'))
        p = s.size() == from.size() ? to : to / utf8ToPath(s.substr(from.size() + 1));
}

} // namespace

ExportResult Pipeline::exportOutputs(ProgressSink& progress)
{
    if (!compiled_)
        throw std::runtime_error("nothing compiled yet");
    if (validation_ && validation_->critical())
        throw std::runtime_error("validation found " + std::to_string(validation_->errors) +
                                 " critical errors; export is blocked");
    progress.stage("Export");
    // Every export writes into a new folder of its own, "<name>.tmp" until it is complete; an earlier
    // export is never moved, renamed, deleted or changed. (Writing straight into the game's Data folder
    // is the one exception: there the files are replaced in place, as before.)
    const auto location = outputLocation();
    std::optional<output::Run> run;
    std::filesystem::path directory;
    std::vector<std::string> previousOutputs;
    if (location.layout == output::Layout::GameData) {
        directory = location.root;
        if (db_)
            if (auto build = db::DatabaseWriter(*db_).loadSnapshot("build");
                build && build->isBuild && utf8ToPath(build->outputDirectory) == directory)
                for (const auto& o : build->outputs)
                    previousOutputs.push_back(o.name);
    } else {
        run = output::beginRun(location);
        directory = run->dataDir();
    }
    auto exportOptions = config_.exportOptions;
    exportOptions.archiveWinnerCopies = config_.archiveWinnerCopies;
    exportOptions.outputDirectory = directory;
    if (config_.beforeExportWrite)
        config_.beforeExportWrite(directory);
    ExportResult result;
    try {
        result = Exporter::write(*session_, *compiled_, exportOptions, previousOutputs);
    } catch (const std::exception& e) {
        markBuildFailed(directory, Exporter::packageRoot(directory), {}, e.what());
        throw;
    }
    result.outputRoot = location.root;
    if (run)
        result.runName = run->name;
    {
        auto list = result.packageRoot / "Multiplexer_ArchivePriority.txt";
        std::error_code ec;
        // With loose copies the winners do not change: the list would only mislead.
        if (archiveChanges_.empty() || config_.archiveWinnerCopies) {
            std::filesystem::remove(list, ec);
        } else {
            std::ofstream out(list, std::ios::binary | std::ios::trunc);
            out << "# Files whose winning archive changes after switching to the compiled output\n"
                   "# path\twins today (mod)\twould win (mod)\n";
            for (const auto& c : archiveChanges_)
                out << c.path << '\t' << c.before << " (" << c.beforeMod << ")\t" << c.after << " (" << c.afterMod
                    << ")\n";
        }
    }
    // A failed export stays "<name>.tmp" with a note saying why: never the latest export, and the
    // latest one is left as it is (also in this session: exportResult() keeps naming it).
    auto post = ValidationEngine::validateWrittenFiles(*compiled_, result.pluginFiles);
    if (post.critical()) {
        // The files on disk are not what was compiled: nothing of this build may look installable,
        // and no script or config is relinked to it.
        std::string first;
        for (const auto& is : post.issues)
            if (is.severity == Severity::Error) {
                first = is.message;
                break;
            }
        markBuildFailed(result.directory, result.packageRoot, result.pluginFiles,
                        "the written plugins failed verification (" + std::to_string(post.errors) + " errors; first: " +
                            first + ")");
        validation_->merge(post);
        if (db_)
            db::DatabaseWriter(*db_).writeValidation("post-export", post, false);
        spdlog::error("Written files failed verification ({} errors); the build was marked failed", post.errors);
        return result;
    }
    {
        std::error_code ec;
        std::filesystem::remove(result.packageRoot / kBuildFailedMarker, ec);
    }
    {
        // Relinked scripts and configs (or removal of an earlier export's copies when it is off).
        AutoMergeReport none;
        AutoMergeReport& am = config_.compile.autoMerge && autoMerge_ ? *autoMerge_ : none;
        AutoMerger::relink(*session_, result.directory, am);
        for (const auto& e : am.errors)
            post.fail(Severity::Error, "Auto-Merger",
                      e + ". The plugin was compiled but this file still names it: re-enable it or turn the "
                          "Auto-Merger off and compile again");
        if (am.enabled)
            post.pass(am.written.size());
        if (db_)
            db::DatabaseWriter(*db_).writeAutoMerge(*session_, autoMerge(), &*compiled_);
    }
    validation_->merge(post);
    if (db_)
        db::DatabaseWriter(*db_).writeValidation("post-export", post, false);
    if (post.critical()) {
        // A compiled plugin is still named by a file that could not be relinked: not a usable build.
        markBuildFailed(result.directory, result.packageRoot, result.pluginFiles,
                        "the Advanced Users Auto-Merger could not relink every file naming a compiled plugin (" +
                            std::to_string(post.errors) + " errors)");
        return result;
    }
    // The F4SE archive loader and the full archive list, in the package's Data\F4SE\Plugins. Where an earlier
    // build wrote into the game's Data folder itself, a list of ours no longer needed is removed.
    {
        const auto plugins = result.directory / "F4SE" / "Plugins";
        const auto manifest = plugins / Exporter::kArchiveManifest;
        const std::string header = "# Written by Fallout 4 Multiplexer Renewed";
        std::error_code ec;
        if (compiled_->f4seArchiveLoader) {
            std::string text = header + ": the archive list MultiplexerArchiveLoader.dll supplies\n"
                                        "# to the game in full (SResourceArchiveList2, in this order). It changes nothing\n"
                                        "# unless what the game read from the INI is the start of this list.\n";
            for (const auto& a : Exporter::archiveList(*session_, *compiled_, result.directory))
                text += a + "\n";
            std::filesystem::create_directories(plugins, ec);
            atomicWriteText(manifest, text);
            std::filesystem::copy_file(config_.archiveLoaderDll, plugins / Exporter::kArchiveLoaderDll,
                                       std::filesystem::copy_options::overwrite_existing);
            result.archiveLoaderFiles = {plugins / Exporter::kArchiveLoaderDll, manifest};
        } else if (std::filesystem::exists(manifest, ec)) {
            std::ifstream in(manifest, std::ios::binary);
            std::string first;
            std::getline(in, first);
            in.close();
            if (first.rfind(header, 0) == 0)
                std::filesystem::remove(manifest, ec);
        }
    }
    // Every file is in Data now: zip it into the installable package. Not when the output folder is the
    // game's own Data folder: a package of it would hold the whole game.
    if (config_.exportOptions.intoModManager && location.layout != output::Layout::ModFolder)
        spdlog::warn("Export straight into the mod manager is on, but {}: exported as the package with its zip "
                     "instead",
                     session_->install.config.kind == InstallKind::Standalone
                         ? std::string("there is no mod manager (Standalone)")
                     : session_->install.config.kind == InstallKind::Vortex
                         ? "Vortex's staging folder is unknown (set it in Settings, or deploy once in Vortex)"
                         : std::string("Mod Organizer 2's mods folder is unknown"));
    if (location.layout == output::Layout::GameData)
        spdlog::warn("No Multiplexer Output.zip: the output folder is the game's Data folder");
    else if (config_.exportOptions.intoModManager && location.layout == output::Layout::ModFolder)
        spdlog::info("No Multiplexer Output.zip: exported straight into {}'s mods as the mod \"{}\"",
                     installKindName(session_->install.config.kind), result.runName);
    else if (config_.exportOptions.writeZip) {
        try {
            Exporter::writePackageZip(result, workingFiles());
        } catch (const std::exception& e) {
            spdlog::error("Could not write Multiplexer Output.zip: {}", e.what());
        }
    }
    // The optional F4SE plugins (Diagnostic Recorder, Load Monitor) as one zip, "Multiplexer DiagHelpers",
    // beside the package (installing the package never installs them). An export straight into the mod
    // manager's folder of mods puts it in the output folder instead: always a zip, never a mod folder there.
    // The F4SE archive loader is part of the build itself.
    {
        const auto base = result.packageRoot == result.directory ? result.directory.parent_path() : result.packageRoot;
        auto helpersRoot = base;
        if (location.layout == output::Layout::ModFolder) {
            diagnostics::removeDiagHelpersPackage(base); // and the separate packages earlier versions put there
            const auto packages = output::locate(session_->install, config_.exportOptions.outputDirectory, false);
            // The output folder set for packages; when that is itself the mods or Data folder, the default
            // one in the game folder.
            helpersRoot = packages.layout == output::Layout::Package ? packages.root
                          : session_->install.gamePath.empty()
                              ? std::filesystem::path()
                              : session_->install.gamePath / "Multiplexer Output";
        }
        if (helpersRoot.empty()) {
            if (config_.diagnosticRecorder || config_.loadMonitorPackage)
                spdlog::warn("DiagHelpers not prepared: no folder outside the mod manager's mods to put the zip in "
                             "(the game folder is not known)");
            if (config_.diagnosticRecorder)
                result.recorderProblem = "the output folder is not a place for packages (Settings: Output folder)";
            if (config_.loadMonitorPackage)
                result.loadMonitorProblem = result.recorderProblem.empty()
                                                ? "the output folder is not a place for packages (Settings: Output folder)"
                                                : result.recorderProblem;
        } else {
            const auto hp = diagnostics::writeDiagHelpersPackage(
                config_.diagnosticRecorder ? config_.diagnosticRecorderDll : std::filesystem::path(),
                config_.loadMonitorPackage ? config_.loadMonitorDll : std::filesystem::path(), config_.loadMonitorIni,
                helpersRoot);
            result.recorderProblem = hp.recorderProblem;
            result.loadMonitorProblem = hp.monitorProblem;
            if (hp.written) {
                result.diagHelpersFolder = hp.folder;
                result.diagHelpersRecorder = hp.recorder;
                result.diagHelpersMonitor = hp.monitor;
                spdlog::info("DiagHelpers ready to install ({}{}{}): {}", hp.recorder ? "Diagnostic Recorder" : "",
                             hp.recorder && hp.monitor ? ", " : "", hp.monitor ? "Load Monitor" : "",
                             pathToUtf8(hp.zip));
            }
            for (const auto* why : {&hp.recorderProblem, &hp.monitorProblem})
                if (!why->empty())
                    spdlog::warn("DiagHelpers: {}", *why);
        }
        // The mods behind each output, for the Load Monitor's overlay (only when it is in use).
        bool monitorInstalled = false;
        for (const auto& m : diagnostics::installedLoadMonitors(session_->vfs))
            monitorInstalled |= !m.old && m.winner;
        if ((config_.loadMonitorPackage || monitorInstalled) && !result.formMap.empty()) {
            const auto names = diagnostics::loadMonitorNamesFile();
            if (diagnostics::writeLoadMonitorNames(
                    diagnostics::outputSources(CompilationEngine::readFormMap(result.formMap)), result.runName, names))
                spdlog::info("Load Monitor overlay names written: {}", pathToUtf8(names));
        }
    }
    // The guide to switching over to this build, beside the package.
    try {
        const auto cr = makeCompilationResult(*session_, &*compiled_, &result, &*validation_);
        const auto check = PostCompilation::check(*session_, *compiled_, cr);
        atomicWriteText(result.packageRoot / PostCompilation::kInstructionsFile,
                        PostCompilation::instructions(*session_, cr, check));
        for (const auto& b : check.blockers)
            spdlog::error("Before switching over: {}", b);
        for (const auto& w : check.warnings)
            spdlog::warn("Before switching over: {}", w);
    } catch (const std::exception& e) {
        spdlog::warn("Could not write {}: {}", PostCompilation::kInstructionsFile, e.what());
    }
    // Reports go into the export (unless a report folder is set) before it is finished.
    const auto reportDir =
        config_.reportDirectory.empty() ? result.packageRoot / "Multiplexer Reports" : config_.reportDirectory;
    writeReports(reportDir);

    // Finish: "<name>.tmp" becomes "<name>" in one rename, then it is the latest export.
    if (run) {
        const std::string from = pathToUtf8(run->folder.lexically_normal().generic_u8string());
        try {
            output::finishRun(*run);
        } catch (const std::exception& e) {
            // Complete but not finished: left as "<name>.tmp" (never the latest), with a note.
            std::ofstream out(result.packageRoot / kBuildFailedMarker, std::ios::binary | std::ios::trunc);
            out << "This export was written completely but could not be finished: " << e.what()
                << "\nIt is not the latest export. Export again, or delete this folder.\n";
            spdlog::error("{}", e.what());
            throw;
        }
        result.runName = run->name;
        for (auto* p : {&result.directory, &result.packageRoot, &result.zipPath, &result.formMap, &result.archiveIni,
                        &result.disableList, &result.pluginsTxt, &result.voiceManifest, &result.diagHelpersFolder})
            rebase(*p, from, run->folder);
        for (auto* list : {&result.pluginFiles, &result.archiveLoaders, &result.seqFiles, &result.archiveLoaderFiles,
                           &result.redirectedCopies})
            for (auto& p : *list)
                rebase(p, from, run->folder);
        if (autoMerge_)
            for (auto& p : autoMerge_->written)
                rebase(p, from, run->folder);
        result.latestRecorded = output::setLatest(*run);
    }
    exported_ = result;
    restored_.reset();
    restoreProblem_.clear();
    restoreDetails_.clear();
    // This build becomes the reference state for change detection, in the results database and in the
    // export itself (Multiplexer_Build.json: what reopening it after a restart needs).
    auto buildSnapshot = ChangeDetector::capture(*session_);
    ChangeDetector::addBuild(buildSnapshot, *session_, *compiled_, result, currentSettingsHash());
    if (!result.runName.empty()) {
        try {
            buildrecord::write(result.packageRoot.empty() ? result.directory : result.packageRoot,
                               buildrecord::make(*session_, *compiled_, result, buildSnapshot, currentSettingsHash()));
        } catch (const std::exception& e) {
            spdlog::warn("Could not write {}: {} (the build cannot be reopened after a restart)", buildrecord::kFile,
                         e.what());
        }
        // The choices it was made with, in a file that can be imported to make it again.
        try {
            exportDecisions((result.packageRoot.empty() ? result.directory : result.packageRoot) / DecisionsFile::kFile);
        } catch (const std::exception& e) {
            spdlog::warn("Could not write {}: {}", DecisionsFile::kFile, e.what());
        }
    }
    if (db_) {
        db::DatabaseWriter w(*db_);
        auto snapshot = buildSnapshot;
        w.saveSnapshot("build", snapshot);
        changes_ = ChangeReport{};
        changes_.status = BuildStatus::UpToDate;
        changes_.referenceTime = changes_.checkedTime = snapshot.created;
        w.writeChanges(changes_);
        w.setMeta("export_written", std::to_string(result.writtenOutputs.size()));
        w.setMeta("export_unchanged", std::to_string(result.unchangedOutputs.size()));
        w.setMeta("export_removed", std::to_string(result.removedOutputs.size()));
    }
    if (const auto file = buildHistoryFile(config_); !file.empty())
        build_history::markExported(file, result.runName.empty() ? pathToUtf8(result.packageRoot.filename())
                                                                 : result.runName);
    return result;
}

std::vector<std::filesystem::path> Pipeline::writeReports(const std::filesystem::path& directory)
{
    ReportContext ctx;
    ctx.session = session_.get();
    ctx.conflicts = conflicts();
    ctx.plan = patchPlan();
    ctx.dependencies = dependencies();
    ctx.compiled = compiledOutput();
    ctx.validation = reportValidation();
    ctx.autoMerge = autoMerge();
    ctx.comparison = comparison();
    auto files = ReportGenerator::writeAll(ctx, directory);
    spdlog::info("Wrote {} report files to {}", files.size(), pathToUtf8(directory));
    return files;
}

} // namespace fo4mx

namespace fo4mx {

std::string Pipeline::newestSaveLoss() const
{
    if (!session_ || !session_->scanned || !compiled_)
        return {};
    const auto folder = save_backup::savesFolder(session_->install);
    const auto file = folder.empty() ? std::filesystem::path() : diagnostics::newestSave(folder);
    if (file.empty())
        return {};
    try {
        const auto save = diagnostics::readSaveGame(file);
        return diagnostics::formatSaveLoss(save, diagnostics::checkSave(save, saveCheckInput()));
    } catch (const std::exception& e) {
        spdlog::debug("Newest save's loss: could not read {}: {}", pathToUtf8(file), e.what());
        return {};
    }
}

diagnostics::SaveCheckInput Pipeline::saveCheckInput() const
{
    diagnostics::SaveCheckInput in;
    const auto& s = *session_;
    for (const auto& p : s.plugins) {
        if (p.generated)
            in.outputs.insert(p.name);
        if (p.generated && p.active && !p.ghosted) { // the build the game loads now
            in.outputsInGame.insert(p.name);
            in.buildInGameSince = std::max(in.buildInGameSince, p.modified);
        }
        if (p.reactivated || p.behindLoader) // compiled by the last build
            in.compiledBefore.insert(p.name);
    }
    if (!compiled_) {
        for (auto pi : s.loadOrder)
            in.loadOrder.push_back(s.plugins[pi].name);
        return in;
    }
    in.nextBuild = true;
    in.comparison = comparison();
    for (auto pi : s.loadOrder)
        if (!s.plugins[pi].generated && !compiled_->isCompiled(pi))
            in.loadOrder.push_back(s.plugins[pi].name);
    for (const auto& op : compiled_->outputs)
        if (!op.records.empty()) {
            in.loadOrder.push_back(op.name);
            in.outputs.insert(op.name);
        }
    for (auto pi : compiled_->compiledPlugins)
        in.compiledAway.push_back(s.plugins[pi].name);
    return in;
}

} // namespace fo4mx

namespace fo4mx {

Pipeline::Readiness Pipeline::readiness(const std::filesystem::path& save) const
{
    using S = ReadinessItem::State;
    Readiness r;
    auto add = [&](S state, std::string title, std::string detail) {
        r.items.push_back({state, std::move(title), std::move(detail)});
    };
    if (!session_->scanned) {
        add(S::Fail, "Scan", "Nothing is scanned yet: Scan, Analyse and Compile first.");
        return r;
    }
    // 1. Compiled, and validation found no errors.
    if ((!compiled_ || !validation_) && restored_) {
        add(S::Pass, "Validation", "The latest export (" + restored_->run +
                                       ") was validated when it was written, and still fits this load order.");
    } else if (!compiled_ || !validation_) {
        add(S::Fail, "Compile", "Not compiled in this session: Compile (and Export) first.");
    } else if (validation_->errors) {
        add(S::Fail, "Validation", std::to_string(validation_->errors) +
                                      " error(s): the Validation page says which and why. They block the export.");
    } else {
        add(S::Pass, "Validation",
            "0 errors, " + std::to_string(validation_->warnings) + " warning(s)" +
                (validation_->warnings ? ": worth reading before you play (Validation page)" : ""));
    }
    // Pre-Check: the load order or settings changed since the build.
    if (const auto why = rebuildRecommended(); !why.empty())
        add(S::Fail, "Update Build recommended",
            "Pre-Check found changes since this build (" + why.front() + (why.size() > 1 ? ", ..." : "") +
                "). Applying it is not recommended: run an Update Build first. It can still be applied.");
    // 2. Exported: Apply switches to an export.
    if (exported_ && !exported_->directory.empty())
        add(S::Pass, "Export", "Exported to " + pathToUtf8(exported_->directory) + ".");
    else if (restored_)
        add(S::Pass, "Export", "The latest export (" + restored_->run + ") fits this load order.");
    else
        add(S::Fail, "Export", "Export this build before Apply to Game.");
    // 3. Plugin slots.
    if (const CompiledOutput* c = compiled_ ? &*compiled_ : restored_ ? &restored_->compiled : nullptr) {
        const auto after = slotsAfter(*session_, *c);
        const std::string counts = std::to_string(after.full) + " of 254 full plugins and " +
                                   std::to_string(after.light) + " of 4,096 light plugins after switching over";
        if (after.full > SlotUsage::kFullLimit || after.light > SlotUsage::kLightLimit)
            add(S::Fail, "Plugin slots", counts + ": over the game's limit.");
        else if (after.full > 240)
            add(S::Warn, "Plugin slots", counts + ": close to the limit.");
        else
            add(S::Pass, "Plugin slots", counts + ".");
    }
    // 4. The save to test with.
    if (save.empty())
        add(S::Pass, "Your newest save", "No save found: testing with a new game is what the testing guide asks for.");
    else {
        try {
            const auto info = diagnostics::readSaveGame(save);
            const auto in = saveCheckInput();
            const auto check = diagnostics::checkSave(info, in);
            if (check.safe)
                add(S::Pass, "Your newest save", pathToUtf8(save.filename()) + " loses nothing with this build.");
            else if (check.earlierBuild && check.missing.empty() && check.compiledAway.empty())
                add(S::Warn, "Your newest save",
                    pathToUtf8(save.filename()) +
                        " was made with an earlier build than the one the game loads: its FormIDs may name other "
                        "records now (quests and scenes break). Start a new game.");
            else {
                const auto loss = diagnostics::formatSaveLoss(info, check);
                add(S::Warn, "Your newest save",
                    pathToUtf8(save.filename()) + " would lose content (" +
                        std::to_string(check.missing.size() + check.compiledAway.size()) + " plugin(s)" +
                        (check.recordsChanged ? ", " + std::to_string(check.recordsChanged) + " records" : "") +
                        "): test with a new game, or read Diagnostics > Check a Save." +
                        (loss.empty() ? std::string() : " " + loss + "."));
            }
        } catch (const std::exception& e) {
            add(S::Warn, "Your newest save", "Could not read " + pathToUtf8(save.filename()) + ": " + e.what());
        }
    }
    // Reference handles: the game's pool of 2,097,152 holds every placed reference created at start-up and
    // everything that loads while playing. The Pointer Handle Limit Fix doubles it.
    if (compiled_) {
        const auto fix = diagnostics::detectHandleCapRaise(session_->install.gamePath);
        const uint64_t start = compiled_->startupReferences;
        const std::string count = "about " + formatCount(start) + " placed references at start-up";
        std::optional<diagnostics::HandleLog> hlog;
        if (fix.installed) {
            const auto file = diagnostics::defaultHandleLog();
            std::error_code hec;
            if (std::filesystem::is_regular_file(file, hec))
                hlog = diagnostics::readHandleLog(file);
        }
        if (fix.installed && hlog && !hlog->raised && (hlog->addictolBlocks || !hlog->aborts.empty()))
            add(start >= 1500000 ? S::Fail : S::Warn, "Reference handles",
                std::string("The Pointer Handle Limit Fix is installed but did not raise the limit last session") +
                    (hlog->addictolBlocks ? " (Addictol's older hook blocks it: update Addictol to 1.5.0 or newer)"
                                          : " (Diagnostics > Reference Handles says why)") +
                    "; this build has " + count + " of the game's 2,097,152.");
        else if (fix.installed)
            add(S::Pass, "Reference handles",
                count + ", with the Pointer Handle Limit Fix installed (a pool of 4,194,304)" +
                    (hlog && hlog->peak ? "; most in use last session: " + formatCount(hlog->peak) : std::string()) +
                    ".");
        else if (start >= 1500000)
            add(start >= 1900000 ? S::Fail : S::Warn, "Reference handles",
                count + " out of the game's pool of 2,097,152 reference handles, leaving little for what loads while "
                        "you play (references stop loading when it is full). Install the Pointer Handle Limit Fix "
                        "(Nexus Mods, Fallout 4 mod 108851): it doubles the pool.");
        else
            add(S::Pass, "Reference handles", count + " out of the game's pool of 2,097,152.");
    }
    // Cells: the last Check Cells of this session (it reads every cell, so it runs from Diagnostics).
    if (worldCheck_) {
        const size_t crash = worldCheck_->crashRisks();
        std::string worst;
        if (!worldCheck_->byPlugin.empty() && worldCheck_->byPlugin.front().crash)
            worst = " (most from " + worldCheck_->byPlugin.front().plugin + ")";
        if (crash)
            add(S::Warn, "Cells",
                std::to_string(crash) + " crash risk(s) in cells" + worst +
                    ": deleted records or missing precombined meshes. Diagnostics → Check Cells → By mod says what to do.");
        else
            add(S::Pass, "Cells",
                "No crash risk in " + formatCount(worldCheck_->cellsChecked) + " cells" +
                    (worldCheck_->findings.empty() ? std::string(".")
                                                   : " (" + std::to_string(worldCheck_->findings.size()) +
                                                         " visual problem(s) or note(s): Diagnostics → Check Cells)."));
    } else {
        add(S::Warn, "Cells",
            "Not checked yet: Diagnostics → Check Cells finds what can crash a cell (deleted records, missing "
            "precombined meshes) before you play.");
    }
    // Memory and the page file: a large load order can need more than RAM, and the game crashes or hangs when
    // RAM and the page file run out.
    if (const auto mem = diagnostics::readMemoryFacts(); mem.known) {
        diagnostics::TextureLoad load;
        for (const auto& e : session_->assets.entries)
            if (e.type == AssetType::Texture && !e.sources.empty()) {
                load.textureBytes += e.winner().size;
                load.largeTextures += e.winner().size >= 16ull * 1024 * 1024;
            }
        const auto a = diagnostics::assessMemory(mem, load);
        add(a.state == diagnostics::MemoryAssessment::State::Pass ? S::Pass : S::Warn, "Memory", a.detail);
    }
    // 5. What the game needs for the switches that are on, and a crash logger for the test.
    const auto& install = session_->install;
    // The game's version against the runtime chosen in Settings.
    if (const auto m = runtimeMismatch(install.config.runtime, install.gameVersion); !m.empty())
        add(S::Warn, "Game version", m);
    else if (runtimeOfGameVersion(install.gameVersion))
        add(S::Pass, "Game version",
            "Fallout 4 " + install.gameVersion +
                (install.config.runtime == RuntimeProfile::NextGen
                     ? std::string(" (Next Gen). Next Gen support is experimental: the record layouts are Old Gen's, "
                                   "checked by size, and the F4SE archive loader stays off.")
                     : std::string(" (Old Gen), the version this app is tested on.")));
    std::error_code ec;
    const bool f4se = std::filesystem::exists(install.gamePath / "f4se_loader.exe", ec);
    if (config_.f4seArchiveLoader || config_.diagnosticRecorder || config_.loadMonitorPackage)
        add(f4se ? S::Pass : S::Fail, "F4SE",
            f4se ? std::string("Installed: start the game through f4se_loader.exe or your mod manager's F4SE entry.")
                 : std::string("Not found in the game folder, but the F4SE archive loader or the Diagnostic Recorder "
                               "is on: install F4SE, or turn them off."));
    if (config_.diagnosticRecorder && exported_)
        add(exported_->diagHelpersRecorder ? S::Pass : S::Warn, "Diagnostic Recorder",
            exported_->diagHelpersRecorder
                ? "Ready to install, in " + pathToUtf8(exported_->diagHelpersFolder / diagnostics::kDiagHelpersZipName) + "."
                : "Not prepared: " + exported_->recorderProblem);
    // The Load Monitor: an old edition runs instead of it; where its logs go; suggested for a large load order.
    {
        const auto monitors = diagnostics::installedLoadMonitors(session_->vfs);
        std::vector<std::string> old;
        const diagnostics::InstalledLoadMonitor* current = nullptr;
        for (const auto& m : monitors)
            if (m.winner) {
                if (m.old)
                    old.push_back(m.dll + " (" + m.source + ")");
                else
                    current = &m;
            }
        if (!old.empty())
            add(S::Warn, "Load Monitor",
                "An old edition is installed: " + join(old, ", ") +
                    ". It runs instead of the current Load Monitor (one edition since 0.8): remove it "
                    "(Diagnostics > Load Monitor > Remove Old Editions).");
        else if (current) {
            add(S::Pass, "Load Monitor",
                "Installed (" + current->source + "). Its logs: Documents\\My Games\\Fallout4\\F4SE (0.9.1 and "
                "later; earlier versions wrote beside the DLL).");
        } else if (session_->plugins.size() >= 500)
            add(S::Pass, "Load Monitor",
                "Not installed. With " + std::to_string(session_->plugins.size()) +
                    " plugins, it can tell where a long load or a hang stops: Diagnostics > Load Monitor > Prepare "
                    "Install Package (optional; it is in the Multiplexer DiagHelpers zip).");
    }
    if (config_.loadMonitorPackage && exported_)
        add(exported_->diagHelpersMonitor ? S::Pass : S::Warn, "Load Monitor",
            exported_->diagHelpersMonitor
                ? "Ready to install, in " + pathToUtf8(exported_->diagHelpersFolder / diagnostics::kDiagHelpersZipName) + "."
                : "Not prepared: " + exported_->loadMonitorProblem);
    // The last game start: F4SE plugins it did not load (f4se.log), and a Papyrus log filled by one script.
    // Both files are optional; nothing is said when they are missing.
    long long lastStart = -1; // Unix time, -1 unknown
    const auto writtenBefore = [](const std::filesystem::path& file, long long t) {
        std::error_code e;
        const auto written = std::filesystem::last_write_time(file, e);
        return t >= 0 && !e && static_cast<long long>(toUnixTime(written)) < t - 60;
    };
    if (std::ifstream in{diagnostics::defaultF4seLog(), std::ios::binary}) {
        const std::string text{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
        lastStart = diagnostics::f4seStartTime(text);
        std::vector<std::string> failed;
        for (const auto& p : diagnostics::f4sePluginProblems(text, install.gameVersion))
            if (!p.notPlugin)
                failed.push_back(p.dll + " (" + p.cause + ")");
        std::vector<std::string> unseen;
        for (const auto& d : diagnostics::dllsF4seDidNotSee(diagnostics::installedF4seDlls(session_->vfs), text))
            unseen.push_back(d.dll + " (" + d.mod + ")");
        if (!unseen.empty())
            add(S::Warn, "F4SE plugins",
                "Installed but not in f4se.log, so F4SE did not see them at the last game start: " + join(unseen, ", ") +
                    ". They were installed since (fine), not deployed then, or the game was started without F4SE.");
        if (!failed.empty())
            add(S::Warn, "F4SE plugins",
                "At the last game start F4SE did not load " + std::to_string(failed.size()) + " plugin" +
                    (failed.size() == 1 ? "" : "s") + ": " + join(failed, "; ") +
                    ". Their mods' scripts then call functions that do not exist (f4se.log, in Documents\\My Games\\Fallout4\\F4SE, "
                    "has the lines).");
    }
    // A Papyrus log older than that start is an earlier session's (logging was off since).
    if (const auto papyrus = diagnostics::defaultPapyrusLog();
        std::filesystem::is_regular_file(papyrus, ec) && !writtenBefore(papyrus, lastStart)) {
        constexpr uint64_t kLarge = 25ull << 20;
        const uint64_t size = std::filesystem::file_size(papyrus, ec);
        const auto report = diagnostics::translatePapyrusLog(diagnostics::readLogPart(papyrus, true, 8ull << 20),
                                                             {}, {}, {}, diagnostics::scriptOwnerOf(*session_));
        std::vector<std::string> named;
        for (const auto& u : report.unbound)
            if (!u.script.empty() && named.size() < 3)
                named.push_back(u.script + (u.mod.empty() ? "" : " (" + u.mod + ")") +
                                " calls functions no loaded F4SE plugin provides");
        for (const auto& n : report.noisy)
            if (named.size() < 3 && std::none_of(named.begin(), named.end(), [&](const std::string& x) {
                    return x.rfind(n.script + " ", 0) == 0;
                }))
                named.push_back(n.script + (n.mod.empty() ? "" : " (" + n.mod + ")") + " fills much of it");
        // A mod whose scripts call its DLL's functions while it installs no DLL: removed, plugin left on.
        std::map<std::string, std::vector<std::string>> byMod;
        for (const auto& pl : session_->plugins)
            if (pl.active && !pl.sourceMod.empty())
                byMod[pl.sourceMod].push_back(pl.name);
        for (const auto& m : diagnostics::modsMissingTheirDll(report.unbound,
                                                              diagnostics::installedF4seDlls(session_->vfs), byMod))
            add(S::Warn, "Mod without its DLL",
                m.mod + " installs no F4SE plugin, but " + join(m.plugins, ", ") + (m.plugins.size() == 1 ? " is" : " are") +
                    " on and its scripts called functions its DLL would provide " + std::to_string(m.calls) +
                    " times in the last session. Reinstall the DLL, or turn the plugin off too.");
        if (!ec && (size >= kLarge || !report.unbound.empty()))
            add(S::Warn, "Papyrus log",
                "The last session's Papyrus log is " + std::to_string(size >> 20) + " MB" +
                    (named.empty() ? std::string(".") : ": " + join(named, "; ") + ".") +
                    " A script erroring all the time slows the game's scripts; Diagnostics > Read Papyrus Log has "
                    "the details.");
    }
    // Papyrus logging: the Papyrus checks (here, Read Papyrus Log, Check Startup, Last Session Summary) need it.
    if (!install.ini.empty() && install.ini.get("Papyrus", "bEnableLogging", "0") != "1")
        add(S::Warn, "Papyrus logging",
            "Off, so the game writes no Papyrus.0.log and the script checks (Read Papyrus Log, Check Startup, Last "
            "Session Summary) have nothing to read. For the test, add to Fallout4Custom.ini (in "
            "Documents\\My Games\\Fallout4, or the MO2 profile's when it has its own INIs): [Papyrus] "
            "bEnableLogging=1, bEnableTrace=1, bLoadDebugInformation=1. Turn it off again for normal play.");
    bool buffout = false;
    for (const char* dll : {"f4se\\plugins\\buffout4.dll", "f4se\\plugins\\crashlogger.dll"})
        buffout |= session_->vfs.find(dll) != nullptr || session_->assets.find(dll) != nullptr;
    add(buffout ? S::Pass : S::Warn, "Crash logger",
        buffout ? std::string("Installed: a crash writes a log Diagnostics can read.")
                : std::string("No Buffout 4 found: install one so a crash leaves a log to read."));
    return r;
}

std::string Pipeline::Readiness::format() const
{
    std::string out = ready() ? "Ready to test.\n\n" : "Not ready yet: fix what is marked FAIL first.\n\n";
    for (const auto& i : items) {
        const char* mark = i.state == ReadinessItem::State::Pass ? "OK  " : i.state == ReadinessItem::State::Warn ? "NOTE" : "FAIL";
        out += std::string(mark) + "  " + i.title + ": " + i.detail + "\n";
    }
    out += "\nThen: Apply to Game, start a new game, and follow the testing guide. Switch back undoes Apply.\n";
    return out;
}

} // namespace fo4mx
