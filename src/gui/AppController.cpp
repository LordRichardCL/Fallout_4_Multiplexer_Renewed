#include "AppController.hpp"
#include "SettingsProfiles.hpp"
#include "TestSessionState.hpp"
#include <QFileInfo>
#include <set>
#include "engine/SwitchBack.hpp"
#include "engine/PluginSwitch.hpp"

#include "diagnostics/RecorderPackage.hpp"
#include "diagnostics/DiagHelpers.hpp"
#include "diagnostics/LoadMonitorLog.hpp"
#include "engine/BuildHistory.hpp"

#include "Format.hpp"

#include "db/Database.hpp"
#include "db/DatabaseWriter.hpp"
#include "db/Schema.hpp"
#include "engine/BuildCache.hpp"
#include "engine/Exporter.hpp"
#include "engine/PluginScanner.hpp"
#include "engine/CompilationResult.hpp"
#include "engine/PostCompilation.hpp"
#include "reference/FormIdReference.hpp"
#include "engine/VortexSupport.hpp"
#include "engine/Mo2Support.hpp"
#include "engine/OutputRuns.hpp"
#include "util/FileTransaction.hpp"
#include "util/Log.hpp"
#include "engine/DiskSpace.hpp"
#include "util/Platform.hpp"
#include "util/Text.hpp"
#include "engine/DatabaseRecovery.hpp"
#include "engine/SaveBackup.hpp"

#include <QApplication>
#include <QMessageBox>
#include <QCheckBox>
#include <QPushButton>
#include <QMetaObject>
#include <QCoreApplication>
#include <QDateTime>
#include <QLocale>
#include <QSet>
#include <QCryptographicHash>
#include <QFile>
#include <QSettings>
#include <QSqlError>
#include <QThread>

#include <mutex>
#include <algorithm>
#include <fstream>

#include <spdlog/sinks/base_sink.h>

namespace gui {

using namespace fo4mx;

// Forwards engine progress to the UI thread through queued signals.
class QtProgress : public QObject, public ProgressSink {
public:
    explicit QtProgress(AppController* owner) : owner_(owner) {}
    void stage(std::string_view name) override
    {
        QString n = QString::fromUtf8(name.data(), static_cast<qsizetype>(name.size()));
        QMetaObject::invokeMethod(owner_, [o = owner_, n] { emit o->stageStarted(n); }, Qt::QueuedConnection);
    }
    void progress(uint64_t done, uint64_t total, std::string_view detail) override
    {
        // Throttle: at most ~ every 0.5% of progress.
        uint64_t bucket = total ? done * 200 / total : 0;
        if (bucket == last_ && done != total)
            return;
        last_ = bucket;
        QString d = QString::fromUtf8(detail.data(), static_cast<qsizetype>(detail.size()));
        QMetaObject::invokeMethod(
            owner_, [o = owner_, done, total, d] { emit o->progressChanged(qint64(done), qint64(total), d); },
            Qt::QueuedConnection);
    }

private:
    AppController* owner_;
    std::atomic<uint64_t> last_{~0ull};
};

namespace {

class UiLogSink : public spdlog::sinks::base_sink<std::mutex> {
public:
    explicit UiLogSink(AppController* owner) : owner_(owner) {}

protected:
    void sink_it_(const spdlog::details::log_msg& msg) override
    {
        if (msg.level < spdlog::level::info)
            return;
        QString text = QString::fromUtf8(msg.payload.data(), static_cast<qsizetype>(msg.payload.size()));
        int level = static_cast<int>(msg.level);
        QMetaObject::invokeMethod(owner_, [o = owner_, level, text] { emit o->logMessage(level, text); },
                                  Qt::QueuedConnection);
    }
    void flush_() override {}

private:
    AppController* owner_;
};

} // namespace

AppController::AppController(QObject* parent) : QObject(parent), progress_(std::make_unique<QtProgress>(this))
{
    auto sink = std::make_shared<UiLogSink>(this);
    log::addSink(sink);
    logSink_ = sink;
    loadSettings();
    checkDatabase();
}

void AppController::checkDatabase()
{
    try {
        if (const auto check = fo4mx::checkResultsDatabase(activeDatabase_); check.recovered)
            databaseNotice_ = QString::fromStdString(check.notice());
    } catch (const std::exception& e) {
        databaseNotice_ = QString::fromStdString(e.what());
    }
}

QString AppController::takeDatabaseNotice()
{
    QString n = databaseNotice_;
    databaseNotice_.clear();
    return n;
}

AppController::~AppController()
{
    if (worker_) {
        progress_->requestCancel();
        worker_->wait();
    }
    log::removeSink(std::static_pointer_cast<spdlog::sinks::sink>(logSink_));
    {
        QSqlDatabase db = QSqlDatabase::database(connectionName_, false);
        if (db.isOpen())
            db.close();
    }
    QSqlDatabase::removeDatabase(connectionName_);
}

QString AppController::databasePath() const
{
    return toQString(activeDatabase_);
}

QSqlDatabase AppController::readDb()
{
    if (QSqlDatabase::contains(connectionName_)) {
        QSqlDatabase db = QSqlDatabase::database(connectionName_);
        if (db.databaseName() == databasePath())
            return db;
        db.close();
    }
    QSqlDatabase db = QSqlDatabase::contains(connectionName_) ? QSqlDatabase::database(connectionName_, false)
                                                              : QSqlDatabase::addDatabase("QSQLITE", connectionName_);
    db.setDatabaseName(databasePath());
    db.setConnectOptions("QSQLITE_OPEN_READONLY;QSQLITE_BUSY_TIMEOUT=5000");
    if (!std::filesystem::exists(activeDatabase_))
        return db; // not open: pages show empty state
    if (!db.open())
        spdlog::warn("Cannot open results database: {}", db.lastError().text().toStdString());
    return db;
}

bool AppController::clearResultsAfterUpgrade(const QString& buildId)
{
    QSettings s;
    QString previous = s.value("app/build").toString();
    s.setValue("app/build", buildId);
    appBuild_ = buildId;
    if (previous.isEmpty() || previous == buildId)
        return false;
    // The results stay: the start-up check compares what they were made from with the install, and the pages
    // say when they came from an earlier version. Only a database whose layout this build does not read is
    // cleared (the build cache checks each of its parts against the new code by itself).
    std::string stored;
    std::error_code ec;
    if (!activeDatabase_.empty() && std::filesystem::exists(activeDatabase_, ec)) {
        try {
            db::Database d(activeDatabase_);
            stored = db::DatabaseWriter(d).meta("schema_version").value_or("");
        } catch (const std::exception& e) {
            spdlog::warn("Could not read the results database's version: {}", e.what());
        }
    }
    if (!stored.empty() && stored != std::to_string(db::kSchemaVersion)) {
        spdlog::info("New build ({} -> {}) with another results database layout ({} -> {}): clearing the earlier "
                     "results",
                     previous.toStdString(), buildId.toStdString(), stored, db::kSchemaVersion);
        clearDerivedResults();
        return true;
    }
    spdlog::info("New build ({} -> {}): the earlier results are kept and checked against your mods",
                 previous.toStdString(), buildId.toStdString());
    return false;
}

bool AppController::resultsFromEarlierVersion() const
{
    return QSettings().value("results/build").toString() != appBuild_;
}

void AppController::clearDerivedResults()
{
    if (busy_)
        return;
    pipeline_.reset();
    if (QSqlDatabase::contains(connectionName_)) {
        QSqlDatabase::database(connectionName_, false).close();
        QSqlDatabase::removeDatabase(connectionName_);
    }
    // Results the new code computes again on the next scan and analysis are emptied. Kept: the conflict
    // resolutions the user chose, and the snapshots (the last build's manifest: what it compiled, its outputs and
    // settings), which change detection and save-safe rebuilds read. The build cache file is not touched: each
    // of its components is kept or emptied by the cache itself, by the version of the code that wrote it. The
    // exports (with their FormID maps) and the patch plan decisions are files of their own, never touched here.
    static const QSet<QString> kept = {"UserResolutions", "Snapshots"};
    std::error_code ec;
    if (activeDatabase_.empty() || !std::filesystem::exists(activeDatabase_, ec))
        return;
    try {
        db::Database d(activeDatabase_);
        std::vector<std::string> tables;
        auto q = d.prepare("SELECT name FROM sqlite_master WHERE type = 'table' AND name NOT LIKE 'sqlite_%'");
        while (q.step())
            tables.push_back(q.columnText(0));
        d.begin();
        for (const auto& t : tables)
            if (!kept.contains(QString::fromStdString(t)))
                d.exec("DELETE FROM \"" + t + "\";");
        d.commit();
    } catch (const std::exception& e) {
        spdlog::warn("Could not clear the previous build's results in {}: {}", pathToUtf8(activeDatabase_), e.what());
    }
    emit dataChanged();
}

QStringList AppController::resetToFreshState(bool keepSettings)
{
    QStringList removed;
    if (busy_)
        return removed;
    pipeline_.reset();
    if (QSqlDatabase::contains(connectionName_)) {
        QSqlDatabase::database(connectionName_, false).close();
        QSqlDatabase::removeDatabase(connectionName_);
    }

    namespace fs = std::filesystem;
    auto remove = [&](const fs::path& p) {
        std::error_code ec;
        if (!fs::exists(p, ec))
            return;
        if (fs::remove(p, ec)) {
            removed << toQString(p);
            return;
        }
        // The current log file stays open while the app runs: empty it instead.
        std::ofstream(p, std::ios::trunc);
        removed << toQString(p) + " (emptied)";
    };
    std::vector<fs::path> databases = {activeDatabase_, platform::applicationDataDir() / "multiplexer.sqlite"};
    for (const auto& db : databases) {
        if (db.empty())
            continue;
        if (keepSettings && fs::exists(db)) {
            // Keep the conflict resolutions the user chose; empty everything else.
            try {
                db::Database d(db);
                std::vector<std::string> tables;
                auto q = d.prepare("SELECT name FROM sqlite_master WHERE type = 'table' AND name NOT LIKE 'sqlite_%'");
                while (q.step())
                    tables.push_back(q.columnText(0));
                for (const auto& t : tables)
                    if (t != "UserResolutions")
                        d.exec("DELETE FROM \"" + t + "\";");
                removed << toQString(db) + " (results cleared, conflict resolutions kept)";
            } catch (const std::exception& e) {
                spdlog::warn("Could not clear {}: {}", pathToUtf8(db), e.what());
            }
        } else {
            remove(db);
            for (const char* suffix : {"-wal", "-shm", "-journal"})
                remove(fs::path(db.native() + fs::path(suffix).native()));
        }
        auto cache = config_.cachePath.empty() ? BuildCache::defaultPathFor(db) : config_.cachePath;
        remove(cache);
        for (const char* suffix : {"-wal", "-shm", "-journal"})
            remove(fs::path(cache.native() + fs::path(suffix).native()));
    }
    std::error_code ec;
    if (!keepSettings)
        for (const auto& entry : fs::directory_iterator(platform::applicationDataDir() / "logs", ec))
            remove(entry.path());

    if (!keepSettings) {
        QSettings().clear();
        QSettings().sync();
        removed << "All saved settings, exclusions and conflict resolutions";
        config_ = PipelineConfig{};
        loadSettings(); // defaults
    }
    setUnsaved(false);
    spdlog::info("Reset to a fresh state: {} items removed", removed.size());
    emit settingsChanged();
    emit dataChanged();
    return removed;
}

void AppController::reopenDatabase()
{
    if (QSqlDatabase::contains(connectionName_)) {
        QSqlDatabase db = QSqlDatabase::database(connectionName_, false);
        db.close();
    }
    readDb();
}

void AppController::loadSettings()
{
    QSettings s;
    auto& in = config_.install;
    in.kind = static_cast<InstallKind>(s.value("install/kind", int(InstallKind::ModOrganizer2)).toInt());
    in.gamePath = toPath(s.value("install/gamePath").toString());
    if (in.gamePath.empty())
        if (auto detected = platform::detectGamePath())
            in.gamePath = *detected;
    in.mo2Path = toPath(s.value("install/mo2Path").toString());
    in.mo2Profile = ss(s.value("install/mo2Profile").toString());
    in.pluginsFile = toPath(s.value("install/pluginsFile").toString());
    in.iniDirectory = toPath(s.value("install/iniDirectory").toString());
    in.language = ss(s.value("install/language", "en").toString());
    in.runtime = static_cast<RuntimeProfile>(s.value("install/runtime", 0).toInt());
    in.vortexDownloads = toPath(s.value("vortex/downloadsFolder").toString());
    in.vortexStaging = toPath(s.value("vortex/stagingFolder").toString());
    // The plugin sources the last Update Build or Full Rebuild used: change detection compares with them.
    in.sources = static_cast<PluginSources>(std::clamp(s.value("install/pluginSources", 0).toInt(), 0, 2));
    in.keepSwitchedOff.clear();
    for (const auto& name : s.value("install/keepSwitchedOff").toStringList())
        in.keepSwitchedOff.push_back(ss(name));

    auto& c = config_.compile;
    c.outputCount = s.value("compile/outputCount", 20).toInt();
    c.autoOutputs = s.value("compile/autoOutputs", false).toBool();
    c.outputPrefix = ss(s.value("compile/prefix", fo4mx::CompileOptions::kDefaultOutputPrefix).toString());
    c.strategy = static_cast<AllocationStrategy>(s.value("compile/strategy", int(AllocationStrategy::Balanced)).toInt());
    c.mergeCompatible = s.value("compile/merge", true).toBool();
    c.lightOutputsWhenPossible = s.value("compile/light", false).toBool();
    c.lightHeadroom = s.value("compile/lightHeadroom", fo4mx::CompileOptions::kDefaultLightHeadroom).toUInt();
    // First run: the Safest preset (the least change); Recommended and Advanced are one click away.
    c.translatePrevis = s.value("compile/translatePrevis", false).toBool();
    c.mergeCellConfig = s.value("compile/mergeCellConfig", false).toBool();
    c.mergeWholeRecordTypes = s.value("compile/mergeWholeTypes", false).toBool();
    c.applyPatchPlan = s.value("compile/applyPatchPlan", false).toBool();
    c.brokenReferencesAsNull = s.value("compile/brokenReferencesAsNull", false).toBool();
    c.unusedMasterPlaceholders = s.value("compile/unusedMasterPlaceholders", false).toBool();
    c.redirectMasters = s.value("compile/redirectMasters", false).toBool();
    c.noRedirect.clear();
    for (const auto& n : s.value("compile/noRedirect").toStringList())
        c.noRedirect.push_back(ss(n));
    c.compileNewQuestsAndNpcs = s.value("compile/newQuestsAndNpcs", false).toBool();
    c.movePrecombinedCells = s.value("compile/movePrecombinedCells", false).toBool();
    c.buildPatch = s.value("compile/patch", false).toBool();
    c.patchOnly = s.value("compile/patchOnly", false).toBool();
    c.autoMerge = s.value("compile/autoMerge", false).toBool();
    c.allowReturn.clear();
    for (const auto& n : s.value("compile/allowReturn").toStringList())
        c.allowReturn.push_back(ss(n));
    c.rewriteHeuristicReferences = false; // removed: never rewrite values because they look like FormIDs
    c.rules.clear();
    for (const auto& r : s.value("compile/rules").toStringList()) {
        auto parts = r.split('=');
        if (parts.size() == 2)
            c.rules.push_back({ss(parts[0].trimmed()), parts[1].trimmed().toInt()});
    }
    config_.exportOptions.outputDirectory = toPath(s.value("compile/outputDirectory").toString());
    config_.exportOptions.intoModManager = s.value("compile/intoModManager", false).toBool();

    config_.analysis.excludedPlugins.clear();
    for (const auto& p : s.value("analysis/excluded").toStringList())
        config_.analysis.excludedPlugins.push_back(ss(p));
    config_.analysis.compileCreationClub = s.value("analysis/compileCreationClub", false).toBool();
    config_.analysis.onlySelected = s.value("analysis/onlySelected", false).toBool();
    config_.analysis.selectedPlugins.clear();
    for (const auto& p : s.value("analysis/selected").toStringList())
        config_.analysis.selectedPlugins.push_back(ss(p));
    config_.diagnosticRecorder = s.value("diagnostics/recorder", false).toBool();
    // MultiplexerDiagnosticRecorder.dll ships next to the application.
    config_.diagnosticRecorderDll =
        toPath(QCoreApplication::applicationDirPath()) / fo4mx::diagnostics::kRecorderDllName;
    config_.loadMonitorPackage = s.value("diagnostics/loadMonitor", false).toBool();
    config_.loadMonitorDll = toPath(QCoreApplication::applicationDirPath()) / fo4mx::diagnostics::kLoadMonitorDll;
    config_.loadMonitorIni = toPath(QCoreApplication::applicationDirPath()) / fo4mx::diagnostics::kLoadMonitorIni;
    config_.f4seArchiveLoader = s.value("archives/f4seLoader", false).toBool();
    config_.archiveLoaderDll = toPath(QCoreApplication::applicationDirPath()) / fo4mx::Exporter::kArchiveLoaderDll;
    config_.formIdReference = toPath(QCoreApplication::applicationDirPath()) / fo4mx::FormIdReference::kFileName;
    config_.conflicts.analyseAllRecordTypes = s.value("analysis/allTypes", true).toBool();
    config_.scan.threads = s.value("advanced/threads", 0).toUInt();
    config_.scan.previewInactive = s.value("scan/previewInactive", false).toBool();
    config_.conflicts.threads = config_.analysis.threads = config_.compile.threads = config_.scan.threads;

    QString db = s.value("advanced/database").toString();
    config_.databasePath = db.isEmpty() ? platform::applicationDataDir() / "multiplexer.sqlite" : toPath(db);
    config_.reportDirectory = toPath(s.value("advanced/reportDirectory").toString());
    activeDatabase_ = config_.databasePath;
    setUnsaved(false);
}

void AppController::settingsEdited()
{
    setUnsaved(true);
}

void AppController::setUnsaved(bool unsaved)
{
    if (unsaved_ == unsaved)
        return;
    unsaved_ = unsaved;
    emit unsavedSettingsChanged(unsaved);
}

PipelineConfig AppController::pipelineConfig() const
{
    PipelineConfig c = config_;
    c.databasePath = activeDatabase_;
    c.conflicts.threads = c.analysis.threads = c.compile.threads = c.scan.threads;
    return c;
}

void AppController::saveSettings()
{
    QSettings s;
    const auto& in = config_.install;
    s.setValue("install/kind", int(in.kind));
    s.setValue("install/gamePath", toQString(in.gamePath));
    s.setValue("install/mo2Path", toQString(in.mo2Path));
    s.setValue("install/mo2Profile", qs(in.mo2Profile));
    s.setValue("install/pluginsFile", toQString(in.pluginsFile));
    s.setValue("install/iniDirectory", toQString(in.iniDirectory));
    s.setValue("install/language", qs(in.language));
    s.setValue("install/runtime", int(in.runtime));
    s.setValue("vortex/downloadsFolder", toQString(in.vortexDownloads));
    s.setValue("vortex/stagingFolder", toQString(in.vortexStaging));
    s.setValue("install/keepSwitchedOff", keepSwitchedOff());
    s.setValue("install/pluginSources", int(in.sources));

    const auto& c = config_.compile;
    s.setValue("compile/outputCount", c.outputCount);
    s.setValue("compile/autoOutputs", c.autoOutputs);
    s.setValue("compile/prefix", qs(c.outputPrefix));
    s.setValue("compile/strategy", int(c.strategy));
    s.setValue("compile/merge", c.mergeCompatible);
    s.setValue("compile/light", c.lightOutputsWhenPossible);
    s.setValue("compile/lightHeadroom", c.lightHeadroom);
    s.setValue("compile/translatePrevis", c.translatePrevis);
    s.setValue("compile/mergeCellConfig", c.mergeCellConfig);
    s.setValue("compile/mergeWholeTypes", c.mergeWholeRecordTypes);
    s.setValue("compile/applyPatchPlan", c.applyPatchPlan);
    s.setValue("compile/brokenReferencesAsNull", c.brokenReferencesAsNull);
    s.setValue("compile/unusedMasterPlaceholders", c.unusedMasterPlaceholders);
    s.setValue("compile/redirectMasters", c.redirectMasters);
    s.setValue("compile/newQuestsAndNpcs", c.compileNewQuestsAndNpcs);
    s.setValue("compile/movePrecombinedCells", c.movePrecombinedCells);
    s.setValue("compile/patch", c.buildPatch);
    s.setValue("compile/patchOnly", c.patchOnly);
    s.setValue("compile/autoMerge", c.autoMerge);
    {
        QStringList allow;
        for (const auto& n : c.allowReturn)
            allow << QString::fromStdString(n);
        s.setValue("compile/allowReturn", allow);
    }
    QStringList rules;
    for (const auto& r : c.rules)
        rules << qs(r.pattern) + "=" + QString::number(r.output);
    s.setValue("compile/rules", rules);
    s.setValue("compile/outputDirectory", toQString(config_.exportOptions.outputDirectory));
    s.setValue("compile/intoModManager", config_.exportOptions.intoModManager);
    s.setValue("analysis/excluded", excludedPlugins());
    s.setValue("analysis/compileCreationClub", config_.analysis.compileCreationClub);
    s.setValue("analysis/onlySelected", config_.analysis.onlySelected);
    s.setValue("analysis/selected", chosenPlugins());
    s.setValue("diagnostics/recorder", config_.diagnosticRecorder);
    s.setValue("diagnostics/loadMonitor", config_.loadMonitorPackage);
    s.setValue("archives/f4seLoader", config_.f4seArchiveLoader);
    s.setValue("analysis/allTypes", config_.conflicts.analyseAllRecordTypes);
    s.setValue("advanced/threads", config_.scan.threads);
    s.setValue("scan/previewInactive", config_.scan.previewInactive);
    s.setValue("advanced/database", toQString(config_.databasePath));
    s.setValue("advanced/reportDirectory", toQString(config_.reportDirectory));
    s.sync();
    config_.conflicts.threads = config_.analysis.threads = config_.compile.threads = config_.scan.threads;
    const bool databaseChanged = activeDatabase_ != config_.databasePath;
    activeDatabase_ = config_.databasePath;
    if (pipeline_ && !busy_)
        ensurePipeline(false);
    if (databaseChanged) {
        checkDatabase();
        reopenDatabase();
    }
    setUnsaved(false);
    emit settingsChanged();
}

bool AppController::applyProfile(const QString& name, QString* message)
{
    if (busy_) {
        *message = "Wait for the task to finish first.";
        return false;
    }
    saveSettings(); // what was being edited is kept; the profile then replaces the build choices
    if (!gui::profiles::load(name)) {
        *message = "There is no profile named " + name + ".";
        return false;
    }
    loadSettings();
    if (pipeline_)
        ensurePipeline(false);
    emit settingsChanged();
    *message = "The build choices are now those of " + name + ". The next build uses them; an Update Build "
               "notices what changed.";
    return true;
}

QStringList AppController::excludedPlugins() const
{
    QStringList out;
    for (const auto& p : config_.analysis.excludedPlugins)
        out << qs(p);
    return out;
}

QStringList AppController::chosenPlugins() const
{
    QStringList out;
    for (const auto& p : config_.analysis.selectedPlugins)
        out << qs(p);
    return out;
}

namespace {
void setMembership(std::vector<std::string>& list, const QStringList& plugins, bool in)
{
    for (const auto& plugin : plugins) {
        const auto key = toLower(ss(plugin));
        list.erase(std::remove_if(list.begin(), list.end(), [&](const std::string& p) { return toLower(p) == key; }),
                   list.end());
        if (in)
            list.push_back(ss(plugin));
    }
}
} // namespace

void AppController::applySelection()
{
    // Saved at once (actions, not options), without saving other unsaved settings.
    QSettings s;
    s.setValue("analysis/excluded", excludedPlugins());
    s.setValue("analysis/onlySelected", config_.analysis.onlySelected);
    s.setValue("analysis/selected", chosenPlugins());
    emit settingsChanged();
    if (pipeline_ && pipeline_->scanned() && !busy_) {
        pipeline_->config().analysis = config_.analysis;
        pipeline_->refreshEligibility();
        emit dataChanged();
    }
}

void AppController::setExcludedMany(const QStringList& plugins, bool excluded)
{
    setMembership(config_.analysis.excludedPlugins, plugins, excluded);
    applySelection();
}

void AppController::setOnlySelected(bool on)
{
    if (config_.analysis.onlySelected == on)
        return;
    config_.analysis.onlySelected = on;
    applySelection();
}

void AppController::setChosen(const QStringList& plugins, bool chosen)
{
    setMembership(config_.analysis.selectedPlugins, plugins, chosen);
    if (chosen) // switching one on undoes an exclusion
        setMembership(config_.analysis.excludedPlugins, plugins, false);
    applySelection();
}

QStringList AppController::notRedirected() const
{
    QStringList out;
    for (const auto& n : config_.compile.noRedirect)
        out << qs(n);
    return out;
}

void AppController::setRedirect(const QString& plugin, bool allowed)
{
    auto& list = config_.compile.noRedirect;
    const auto key = toLower(ss(plugin));
    list.erase(std::remove_if(list.begin(), list.end(), [&](const std::string& p) { return toLower(p) == key; }),
               list.end());
    if (!allowed)
        list.push_back(ss(plugin));
    // Saved at once, like an exclusion.
    QSettings().setValue("compile/noRedirect", notRedirected());
    emit settingsChanged();
    if (pipeline_ && pipeline_->scanned() && !busy_) {
        pipeline_->config().compile.noRedirect = config_.compile.noRedirect;
        pipeline_->refreshEligibility();
        emit dataChanged();
    }
}

QStringList AppController::keepSwitchedOff() const
{
    QStringList out;
    for (const auto& n : config_.install.keepSwitchedOff)
        out << qs(n);
    return out;
}

void AppController::setKeepSwitchedOff(const QString& plugin, bool off)
{
    auto& list = config_.install.keepSwitchedOff;
    const auto key = toLower(ss(plugin));
    list.erase(std::remove_if(list.begin(), list.end(), [&](const std::string& p) { return toLower(p) == key; }),
               list.end());
    if (off)
        list.push_back(ss(plugin));
    // Saved at once, like an exclusion. It changes what is read as a source: the next scan (an Update Build) uses
    // it, and Apply to Game waits for that build.
    QSettings().setValue("install/keepSwitchedOff", keepSwitchedOff());
    emit settingsChanged();
    if (pipeline_ && !busy_) {
        pipeline_->config().install.keepSwitchedOff = list;
        if (pipeline_->scanned()) // Apply to Game reads it from the scanned install
            pipeline_->session().install.config.keepSwitchedOff = list;
    }
    emit dataChanged();
}

void AppController::setExcluded(const QString& plugin, bool excluded)
{
    auto& list = config_.analysis.excludedPlugins;
    auto key = toLower(ss(plugin));
    list.erase(std::remove_if(list.begin(), list.end(), [&](const std::string& p) { return toLower(p) == key; }),
               list.end());
    if (excluded)
        list.push_back(ss(plugin));
    // Saved at once (an action on the Plugins page, not an option), without saving other unsaved
    // settings.
    QSettings().setValue("analysis/excluded", excludedPlugins());
    emit settingsChanged();
    if (pipeline_ && pipeline_->scanned() && !busy_) {
        pipeline_->config().analysis = config_.analysis;
        pipeline_->refreshEligibility();
        emit dataChanged();
    }
}

void AppController::saveResolution(const QString& originPlugin, quint32 objectId, const QString& winnerPlugin)
{
    db::Database db(activeDatabase_);
    db::DatabaseWriter(db).saveResolution(ss(originPlugin), objectId, ss(winnerPlugin));
    if (pipeline_) {
        auto& s = pipeline_->session();
        auto o = s.findPlugin(ss(originPlugin));
        auto w = s.findPlugin(ss(winnerPlugin));
        if (o && w)
            pipeline_->config().compile.forcedWinners[FormKey{o->index, objectId}.packed()] = w->index;
    }
    if (pipeline_)
        pipeline_->backupDecisions(); // put back if the database is ever damaged
}

void AppController::saveResolutions(const QVector<QPair<QString, quint32>>& records, const QString& winnerPlugin)
{
    db::Database db(activeDatabase_);
    db.exec("BEGIN");
    db::DatabaseWriter w(db);
    for (const auto& [origin, objectId] : records)
        w.saveResolution(ss(origin), objectId, ss(winnerPlugin));
    db.exec("COMMIT");
    if (pipeline_) {
        auto& s = pipeline_->session();
        auto win = s.findPlugin(ss(winnerPlugin));
        for (const auto& [origin, objectId] : records)
            if (auto o = s.findPlugin(ss(origin)); o && win)
                pipeline_->config().compile.forcedWinners[FormKey{o->index, objectId}.packed()] = win->index;
    }
    if (pipeline_)
        pipeline_->backupDecisions(); // put back if the database is ever damaged
}

void AppController::clearResolutions(const QVector<QPair<QString, quint32>>& records)
{
    db::Database db(activeDatabase_);
    db.exec("BEGIN");
    db::DatabaseWriter w(db);
    for (const auto& [origin, objectId] : records)
        w.clearResolution(ss(origin), objectId);
    db.exec("COMMIT");
    if (pipeline_) {
        auto& s = pipeline_->session();
        for (const auto& [origin, objectId] : records)
            if (auto o = s.findPlugin(ss(origin)))
                pipeline_->config().compile.forcedWinners.erase(FormKey{o->index, objectId}.packed());
    }
    if (pipeline_)
        pipeline_->backupDecisions(); // put back if the database is ever damaged
}

bool AppController::setPlanDecision(const QString& originPlugin, quint32 objectId, const QString& changeId, int action)
{
    if (busy_ || !pipeline_ || !pipeline_->patchPlan())
        return false;
    auto& s = pipeline_->session();
    auto o = s.findPlugin(ss(originPlugin));
    if (!o)
        return false;
    std::optional<fo4mx::PlanAction> a;
    if (action == 0)
        a = fo4mx::PlanAction::CarryForward;
    else if (action == 1)
        a = fo4mx::PlanAction::KeepWinner;
    pipeline_->setPlanDecision(fo4mx::FormKey{o->index, objectId}, ss(changeId), a);
    return true;
}

QString AppController::exportDecisions(const QString& file)
{
    if (busy_ || !pipeline_)
        return "a task is running";
    try {
        pipeline_->exportDecisions(fo4mx::utf8ToPath(ss(file)));
    } catch (const std::exception& e) {
        return QString::fromStdString(e.what());
    }
    return {};
}

QString AppController::importDecisions(const QString& file, bool replace, QString* summary)
{
    if (busy_ || !pipeline_)
        return "a task is running";
    try {
        const auto r = pipeline_->importDecisions(fo4mx::utf8ToPath(ss(file)), replace);
        if (summary)
            *summary = QString::fromStdString(r.summary());
    } catch (const std::exception& e) {
        return QString::fromStdString(e.what());
    }
    reopenDatabase();
    emit dataChanged();
    return {};
}

int AppController::acceptAutomatic(const QString& originPlugin, quint32 objectId)
{
    if (busy_ || !pipeline_ || !pipeline_->patchPlan())
        return -1;
    std::optional<fo4mx::FormKey> key;
    if (!originPlugin.isEmpty()) {
        const auto* o = pipeline_->session().findPlugin(ss(originPlugin));
        if (!o)
            return -1;
        key = fo4mx::FormKey{o->index, objectId};
    }
    const size_t n = pipeline_->acceptAutomatic(key);
    reopenDatabase();
    emit dataChanged();
    return int(n);
}

void AppController::clearResolution(const QString& originPlugin, quint32 objectId)
{
    db::Database db(activeDatabase_);
    db::DatabaseWriter(db).clearResolution(ss(originPlugin), objectId);
    if (pipeline_) {
        auto& s = pipeline_->session();
        if (auto o = s.findPlugin(ss(originPlugin)))
            pipeline_->config().compile.forcedWinners.erase(FormKey{o->index, objectId}.packed());
    }
    if (pipeline_)
        pipeline_->backupDecisions(); // put back if the database is ever damaged
}

void AppController::ensurePipeline(bool fresh)
{
    // Tasks use the settings state as shown, saved or not (saving is the user's choice).
    fo4mx::log::StepTimer settings("task start: reading the settings");
    const PipelineConfig cfg = pipelineConfig();
    settings.stop();
    if (fresh || !pipeline_) {
        // The old pipeline's results are freed in the background; closing its database and cache is timed.
        fo4mx::log::StepTimer t("task start: replacing the previous pipeline (closing its database and build cache)");
        pipeline_ = std::make_unique<Pipeline>(cfg);
    } else {
        auto& pc = pipeline_->config();
        auto forced = std::move(pc.compile.forcedWinners);
        pc.compile = cfg.compile;
        pc.compile.forcedWinners = std::move(forced);
        pc.exportOptions = cfg.exportOptions;
        pc.analysis = cfg.analysis;
        pc.conflicts = cfg.conflicts;
        pc.reportDirectory = cfg.reportDirectory;
        pc.diagnosticRecorder = cfg.diagnosticRecorder;
        pc.loadMonitorPackage = cfg.loadMonitorPackage;
        pc.f4seArchiveLoader = cfg.f4seArchiveLoader;
    }
}

void AppController::runTask(const QString& name, std::function<QString(ProgressSink&)> work)
{
    if (busy_)
        return;
    busy_ = true;
    taskClock_.start();
    progress_ = std::make_unique<QtProgress>(this);
    emit busyChanged(true);
    emit taskStarted(name);

    // Close our read connection so the writer is never blocked by an open read cursor.
    if (QSqlDatabase::contains(connectionName_))
        QSqlDatabase::database(connectionName_, false).close();

    auto ok = std::make_shared<bool>(false);
    auto message = std::make_shared<QString>();
    ProgressSink* progress = progress_.get();
    worker_ = QThread::create([work, ok, message, progress] {
        // No sleep while it runs (Windows): a build of a large load order takes half an hour or more.
        const platform::KeepAwake awake;
        try {
            *message = work(*progress);
            *ok = true;
        } catch (const CancelledError&) {
            *message = "Cancelled";
        } catch (const std::exception& e) {
            *message = QString::fromUtf8(e.what());
            spdlog::error("{}", e.what());
        }
    });
    connect(worker_, &QThread::finished, this, [this, name, ok, message] {
        worker_->deleteLater();
        worker_ = nullptr;
        busy_ = false;
        computedRecommendations_ = false; // a task may have scanned or analysed again: work them out afresh
        recommendations_.clear();
        if (!*ok && fo4mx::isDatabaseDamage(message->toStdString())) {
            // Damage a query only now reached: set the file aside and make it anew with the choices, so the
            // next task works instead of failing the same way.
            if (QSqlDatabase::contains(connectionName_))
                QSqlDatabase::database(connectionName_, false).close();
            try {
                const std::string notice = pipeline_ ? pipeline_->recoverDatabase(message->toStdString())
                                                     : fo4mx::recoverResultsDatabase(activeDatabase_,
                                                                                     message->toStdString()).notice();
                if (!notice.empty())
                    *message += "\n\n" + QString::fromStdString(notice);
            } catch (const std::exception& e) {
                *message += "\n\n" + QString::fromUtf8(e.what());
            }
        }
        lastMessage_ = *message;
        if (name == "Check" || name == kAutoCheck || name == "Scan" || isBuildTask(name))
            emit preCheckSuggested(false); // checked (a scan or rebuild checks too)
        if (name == "Export" || name == "Delete older builds") {
            // Their writes into the output folder (which can be in MO2's mods folder) are the app's own.
            watchPending_ = false;
            noteOwnWrites();
        }
        if (*ok && (name == "Scan" || name == "Analyse" || isBuildTask(name)))
            QSettings().setValue("results/build", appBuild_); // the results now come from this build
        if (*ok && pipeline_ && (name == "Scan" || isBuildTask(name)))
            dropUninstalledAllowedBack();
        if (*ok && name == "Scan")
            forgetPluginsSwitchedOn();
        if (*ok && (name == "Export" || isBuildTask(name)))
            syncTestBuild(); // a new build: the test steps start over
        reopenDatabase();
        emit busyChanged(false);
        const bool applyNext = applyAfterBuild_ && isBuildTask(name) && *ok;
        if (isBuildTask(name))
            applyAfterBuild_ = false;
        emit taskEnding(name, *ok, *message, taskClock_.elapsed());
        emit taskFinished(name, *ok, *message);
        emit dataChanged();
        if (name == "Scan" || isBuildTask(name))
            watchInstall(); // the install the scan read
        if (watchPending_ && watchDelay_) {
            watchPending_ = false;
            watchDelay_->start();
        }
        if (applyNext)
            QTimer::singleShot(0, this, &AppController::applyRequested);
    });
    worker_->start();
}

AppController::ScanSummary AppController::scanSummary() const
{
    ScanSummary out;
    try {
        const auto snap = fo4mx::ChangeDetector::captureQuick(config_.install, nullptr);
        for (const auto& p : snap.plugins)
            ++(p.active ? out.activePlugins : out.inactivePlugins);
        out.archives = static_cast<int>(snap.archives.size());
        out.manager = QString::fromStdString(fo4mx::installKindName(config_.install.kind));
        if (!snap.profile.empty())
            out.manager += QString(" (profile %1)").arg(QString::fromStdString(snap.profile));
        out.ok = true;
    } catch (const std::exception& e) {
        out.error = QString::fromStdString(e.what());
    }
    return out;
}

QString AppController::xEditPath() const
{
    return QSettings().value("tools/xEdit").toString();
}

void AppController::setXEditPath(const QString& path)
{
    QSettings().setValue("tools/xEdit", path.trimmed());
}

std::vector<fo4mx::diagnostics::XEditProgram> AppController::xEditPrograms() const
{
    const auto install = currentInstall();
    return fo4mx::diagnostics::findXEdit(install ? &*install : nullptr, toPath(xEditPath()));
}

bool AppController::askBeforeScan() const
{
    return QSettings().value("scan/askScope", true).toBool();
}

void AppController::setAskBeforeScan(bool ask)
{
    QSettings().setValue("scan/askScope", ask);
}

bool AppController::autoPreCheck() const
{
    return QSettings().value("changes/autoPreCheck", false).toBool();
}

bool AppController::notifyWhenDone() const
{
    return QSettings().value("notify/whenDone", true).toBool();
}

void AppController::setNotifyWhenDone(bool on)
{
    QSettings().setValue("notify/whenDone", on);
}

qint64 AppController::lastTaskMs(const QString& task)
{
    qint64 total = 0;
    for (const auto& v : QSettings().value("progress/" + task + "/ms").toList())
        total += v.toLongLong();
    return total;
}

QString AppController::lastTaskText(const QString& task)
{
    const qint64 ms = lastTaskMs(task);
    if (ms < 1000)
        return {};
    const qint64 s = ms / 1000;
    const QString length = s < 60 ? QString("%1 s").arg(s) : s < 5400 ? QString("about %1 min").arg((s + 30) / 60)
                                                                         : QString("about %1 h %2 min")
                                                                               .arg(s / 3600)
                                                                               .arg((s % 3600 + 30) / 60);
    const QDateTime when = QSettings().value("progress/" + task + "/finished").toDateTime();
    return QString("The last %1 took %2%3.")
        .arg(task, length, when.isValid() ? " (" + QLocale().toString(when.date(), "d MMM") + ")" : QString());
}

void AppController::setAutoPreCheck(bool on)
{
    QSettings().setValue("changes/autoPreCheck", on);
}

void AppController::setPreviewInactive(bool preview)
{
    config_.scan.previewInactive = preview;
    QSettings().setValue("scan/previewInactive", preview);
}

void AppController::runScan()
{
    ensurePipeline(true);
    runTask("Scan", [this](ProgressSink& p) {
        pipeline_->scan(p);
        const auto& s = pipeline_->session();
        return QString("Scanned %1 plugins and %2 records").arg(s.loadOrder.size()).arg(formatCount(qint64(s.records.size())));
    });
}

void AppController::runAnalyse()
{
    ensurePipeline(false);
    runTask("Analyse", [this](ProgressSink& p) {
        pipeline_->analyse(p);
        const auto* c = pipeline_->conflicts();
        return QString("Found %1 conflicts (%2 hard, %3 not merged)")
            .arg(formatCount(qint64(c->conflictCount())), formatCount(qint64(c->byType[3])),
                 formatCount(qint64(c->byType[4])));
    });
}

void AppController::runDefinitionCheck()
{
    ensurePipeline(false);
    runTask("Check Definitions", [this](ProgressSink& p) {
        auto check = pipeline_->checkDefinitions({}, p);
        return QString("Checked %1 record types: %2 layouts, %3 warnings")
            .arg(check.recordsByType.size())
            .arg(check.stats.size())
            .arg(check.report.warnings);
    });
}

void AppController::runWorldCheck()
{
    ensurePipeline(false);
    runTask("Check Cells", [this](ProgressSink& p) {
        const auto& r = pipeline_->checkWorld(p);
        return QString("Checked %1 cells: %2 finding(s), %3 crash risk(s)")
            .arg(formatCount(qint64(r.cellsChecked)))
            .arg(formatCount(qint64(r.findings.size())))
            .arg(formatCount(qint64(r.crashRisks())));
    });
}

std::string AppController::stoppedMessage() const
{
    std::string text = pipeline_->validation()->blockingSummary();
    const auto dir = Pipeline::stoppedReportsDirectory(pipeline_->config());
    std::error_code ec;
    if (!dir.empty() && std::filesystem::exists(dir, ec))
        text += "\n\nThe reports of this build are in " + fo4mx::pathToUtf8(dir) +
                " (a support bundle includes them).";
    return text;
}

void AppController::runCompile()
{
    ensurePipeline(false);
    if (!memoryAllows("Compile") || !diskAllows("Compile", true, false))
        return;
    runTask("Compile", [this](ProgressSink& p) {
        bool ok = pipeline_->compile(p);
        const auto* v = pipeline_->validation();
        const auto* c = pipeline_->compiledOutput();
        if (!ok)
            throw std::runtime_error(stoppedMessage());
        return QString("Compiled %1 records; %2 checks passed, %3 warnings")
            .arg(formatCount(qint64(c->records.size())))
            .arg(formatCount(qint64(v->passed)))
            .arg(formatCount(qint64(v->warnings)));
    });
}

void AppController::runExport()
{
    ensurePipeline(false);
    if (!diskAllows("Export", false, true))
        return;
    runTask("Export", [this](ProgressSink& p) {
        auto r = pipeline_->exportOutputs(p);
        QString recorder;
        if (!r.diagHelpersFolder.empty())
            recorder = QString(". Multiplexer DiagHelpers ready to install as its own mod (optional, see the Install "
                               "notes): %1")
                           .arg(toQString(r.diagHelpersFolder / fo4mx::diagnostics::kDiagHelpersZipName));
        if (!r.recorderProblem.empty())
            recorder += QString(". Diagnostic Recorder not prepared: %1").arg(QString::fromStdString(r.recorderProblem));
        if (!r.loadMonitorProblem.empty())
            recorder += QString(". Load Monitor not prepared: %1").arg(QString::fromStdString(r.loadMonitorProblem));
        if (!r.runName.empty())
            recorder += QString(". This export is %1 in %2%3")
                            .arg(qs(r.runName))
                            .arg(toQString(r.outputRoot))
                            .arg(r.latestRecorded ? QString() : QString(" (Multiplexer Latest.txt could not be updated)"));
        if (!r.zipPath.empty())
            return QString("Wrote %1 plugins; the installable package is %2%3")
                .arg(r.pluginFiles.size())
                .arg(toQString(r.zipPath))
                .arg(recorder);
        // Exported straight into the mod manager: the export is a mod there, to enable.
        if (const auto mod = fo4mx::output::modManagerModName(pipeline_->session().install, r.packageRoot); !mod.empty()) {
            const bool vortex = pipeline_->session().install.config.kind == fo4mx::InstallKind::Vortex;
            return QString("Wrote %1 plugins into the mod \"%2\" (no zip). %3%4")
                .arg(r.pluginFiles.size())
                .arg(qs(mod))
                .arg(vortex ? QString("In Vortex: restart it or press Refresh on its Mods page, enable the mod and "
                                      "Deploy; close Vortex, then Apply to Game")
                            : QString("In Mod Organizer 2: press Refresh (F5), close it, then Apply to Game (it "
                                      "enables the mod)"))
                .arg(recorder);
        }
        return QString("Wrote %1 plugins to %2%3").arg(r.pluginFiles.size()).arg(toQString(r.directory)).arg(recorder);
    });
}

void AppController::runCheck()
{
    ensurePipeline(false);
    runTask("Check", [this](ProgressSink& p) {
        auto r = pipeline_->checkForChanges(p);
        return QString("%1 — %2 change(s) since the last build").arg(qs(buildStatusLabel(r.status))).arg(r.items.size());
    });
}

// The last build's memory peak against what is free now: a build that runs out of memory fails late, so the
// user is asked first.
bool AppController::diskAllows(const QString& what, bool build, bool exporting)
{
    std::filesystem::path root, last;
    if (exporting) {
        try {
            root = outputLocation().root;
        } catch (const std::exception&) {
        }
        last = latestExportFolder();
    }
    const auto text = pipeline_->diskForecast(build, root, last);
    if (text.empty())
        return true;
    if (QMessageBox::warning(QApplication::activeWindow(), "Disk space may run short",
                             QString::fromStdString(text) +
                                 "\n\nA build that runs out of space fails partway, often while writing the export. "
                                 "Free some space first (Settings → Storage shows what this app keeps, and can remove "
                                 "older builds).\n\n" +
                                 what + " anyway?",
                             QMessageBox::Yes | QMessageBox::No, QMessageBox::No) == QMessageBox::Yes)
        return true;
    spdlog::info("{} not started: disk space may run short", what.toStdString());
    return false;
}

bool AppController::memoryAllows(const QString& what)
{
    const auto memory = pipeline_->memoryForecast();
    if (memory.empty())
        return true;
    if (QMessageBox::warning(QApplication::activeWindow(), "Memory may run short",
                             QString::fromStdString(memory) + "\n\n" + what + " anyway?",
                             QMessageBox::Yes | QMessageBox::No, QMessageBox::Yes) == QMessageBox::Yes)
        return true;
    spdlog::info("{} not started: memory may run short", what.toStdString());
    return false;
}

AppController::PluginChoice AppController::pluginChoice() const
{
    const auto v = QSettings().value("build/pluginChoice", "ask").toString();
    return v == "all" ? PluginChoice::All : v == "enabled" ? PluginChoice::EnabledOnly : PluginChoice::Ask;
}

void AppController::setPluginChoice(PluginChoice choice)
{
    QSettings().setValue("build/pluginChoice", choice == PluginChoice::All           ? "all"
                                               : choice == PluginChoice::EnabledOnly ? "enabled"
                                                                                     : "ask");
}

namespace {

// "A, B, C and 4 more"
QString someNames(const std::vector<std::string>& names, size_t shown = 5)
{
    QStringList list;
    for (size_t i = 0; i < names.size() && i < shown; ++i)
        list << QString::fromStdString(names[i]);
    if (names.size() > shown)
        list << QString("%1 more").arg(names.size() - shown);
    return list.size() > 1 ? list.mid(0, list.size() - 1).join(", ") + " and " + list.back() : list.join("");
}

QString plural(size_t n, const char* one, const char* many)
{
    return QString("%1 %2").arg(formatCount(qint64(n)), n == 1 ? one : many);
}

} // namespace

std::optional<Pipeline::BuildPreview> AppController::previewBuild()
{
    ensurePipeline(false);
    QApplication::setOverrideCursor(Qt::WaitCursor);
    std::optional<Pipeline::BuildPreview> preview;
    try {
        preview = pipeline_->previewBuild();
    } catch (const std::exception& e) {
        spdlog::warn("Could not work out what the build would read: {}", e.what());
    }
    QApplication::restoreOverrideCursor();
    return preview;
}

bool AppController::choosePluginSources(bool* full, const Pipeline::BuildPreview* preview)
{
    auto* parent = QApplication::activeWindow();
    auto choice = pluginChoice();
    if (choice == PluginChoice::Ask) {
        QMessageBox box(parent);
        box.setIcon(QMessageBox::Question);
        box.setWindowTitle(*full ? "Full Rebuild" : "Update Build");
        box.setText("Which plugins should this build read?");
        QString all = "All plugins in the load order: every plugin listed in your plugins.txt, enabled or not (not "
                      "the outputs of a build, ghosted plugins or those you keep switched off), and the plugins "
                      "your last build compiled. The choice for people adding mods day after day.";
        QString enabled = "Enabled plugins only: only what your mod manager has enabled now. Plugins your last build "
                          "compiled and switched off are left out.";
        if (preview) {
            const auto& p = *preview;
            const size_t total = p.enabled.size() + p.switchedOff.size() + p.compiledOff.size();
            all = QString("All plugins in the load order: %1 — %2 enabled").arg(plural(total, "plugin", "plugins"))
                      .arg(formatCount(qint64(p.enabled.size())));
            if (!p.compiledOff.empty())
                all += QString(", %1 your last build compiled").arg(formatCount(qint64(p.compiledOff.size())));
            if (!p.switchedOff.empty()) {
                all += QString(", %1 listed but switched off").arg(formatCount(qint64(p.switchedOff.size())));
                if (p.hasBuild && !p.newSinceBuild.empty())
                    all += QString(" (%1 not in your last build: %2)")
                               .arg(formatCount(qint64(p.newSinceBuild.size())), someNames(p.newSinceBuild));
                else if (!p.hasBuild)
                    all += QString(": %1").arg(someNames(p.switchedOff));
            }
            all += ". Plugins listed but switched off are built in, and Apply to Game switches them on if the build "
                   "keeps them in the load order.";
            enabled = QString("Enabled plugins only: %1").arg(plural(p.enabled.size(), "plugin", "plugins"));
            enabled += p.compiledOff.empty()
                           ? QString(".")
                           : QString(". The %1 your last build compiled and switched off %2 left out.")
                                 .arg(plural(p.compiledOff.size(), "plugin", "plugins"),
                                      p.compiledOff.size() == 1 ? "is" : "are");
            QStringList details;
            if (!p.switchedOff.empty()) {
                details << "Listed but switched off (read with All Plugins only):";
                for (const auto& n : p.switchedOff)
                    details << "  " + qs(n) +
                                   (p.hasBuild && std::find(p.newSinceBuild.begin(), p.newSinceBuild.end(), n) !=
                                                      p.newSinceBuild.end()
                                        ? "  (not in your last build)"
                                        : "");
            }
            if (!p.compiledOff.empty()) {
                details << "" << "Compiled by your last build and switched off (left out with Enabled Only):";
                for (const auto& n : p.compiledOff)
                    details << "  " + qs(n);
            }
            if (!details.isEmpty())
                box.setDetailedText(details.join("\n"));
        }
        const QString last = lastTaskText(*full ? "Full Rebuild" : "Update Build");
        box.setInformativeText(all + "\n\n" + enabled + (last.isEmpty() ? QString() : "\n\n" + last));
        auto* allButton = box.addButton("All Plugins", QMessageBox::AcceptRole);
        auto* enabledButton = box.addButton("Enabled Only", QMessageBox::AcceptRole);
        box.addButton(QMessageBox::Cancel);
        box.setDefaultButton(allButton);
        auto* remember = new QCheckBox("Remember my choice (Settings > Analysis and compilation)");
        box.setCheckBox(remember);
        box.exec();
        if (box.clickedButton() != allButton && box.clickedButton() != enabledButton)
            return false;
        choice = box.clickedButton() == allButton ? PluginChoice::All : PluginChoice::EnabledOnly;
        if (remember->isChecked())
            setPluginChoice(choice);
    }
    if (choice == PluginChoice::EnabledOnly) {
        // A build in use: the plugins it compiled were switched off by Apply to Game, and enabled only leaves
        // them out, so what they hold disappears from the game.
        size_t compiled = 0;
        if (preview)
            compiled = preview->compiledOff.size();
        else if (pipeline_ && pipeline_->scanned())
            compiled = PluginScanner::compiledAndSwitchedOff(pipeline_->session()).size();
        if (compiled > 0) {
            QMessageBox box(parent);
            box.setIcon(QMessageBox::Warning);
            box.setWindowTitle("A previous build is in use");
            box.setText(QString("Your last build compiled %1 that %2 switched off now. With enabled plugins only, "
                                "they are left out, and what they hold is missing from the new build.")
                            .arg(plural(compiled, "plugin", "plugins"), compiled == 1 ? "is" : "are"));
            if (preview)
                box.setDetailedText(QString::fromStdString(join(preview->compiledOff, "\n")));
            box.setInformativeText(
                *full ? "To keep them, read all plugins in the load order, or enable them in your mod manager first."
                      : "An Update Build builds on your current build: read all plugins in the load order for it. To "
                        "start again from what is enabled, use a Full Rebuild (FormIDs change: saves made with "
                        "the current build may not load).");
            auto* all = box.addButton("Use All Plugins", QMessageBox::AcceptRole);
            QAbstractButton* fullInstead = *full ? nullptr : box.addButton("Full Rebuild Instead", QMessageBox::AcceptRole);
            auto* anyway = box.addButton("Enabled Only Anyway", QMessageBox::DestructiveRole);
            box.addButton(QMessageBox::Cancel);
            box.setDefaultButton(static_cast<QPushButton*>(all));
            box.exec();
            if (box.clickedButton() == all)
                choice = PluginChoice::All;
            else if (fullInstead && box.clickedButton() == fullInstead)
                *full = true;
            else if (box.clickedButton() != anyway)
                return false;
            if (choice == PluginChoice::EnabledOnly)
                spdlog::warn("Enabled plugins only, after the warning that the last build's {} compiled plugins are "
                             "left out", compiled);
        }
    }
    config_.install.sources = choice == PluginChoice::All ? PluginSources::AllListed : PluginSources::EnabledOnly;
    QSettings().setValue("install/pluginSources", int(config_.install.sources));
    return true;
}

bool AppController::confirmFullRebuild(const Pipeline::BuildPreview* preview)
{
    QMessageBox box(QApplication::activeWindow());
    box.setIcon(QMessageBox::Warning);
    box.setWindowTitle("Full Rebuild");
    box.setText("A Full Rebuild builds everything again from scratch and assigns FormIDs anew.");
    QString saves;
    const bool canBackUp = preview && !preview->newestSave.empty() && !preview->saveBackupRoot.empty();
    if (!preview || preview->newestSave.empty())
        saves = "Saves made with your current build may not load, or may lose items and quests.";
    else if (preview->saveUsesBuild)
        saves = QString("⚠ %1 was made with your current build. After a Full Rebuild it may not load, or may lose "
                        "items and quests; so may every other save made with this build.")
                    .arg(qs(preview->saveDescription).replace(0, 1, "Y"));
    else
        saves = QString("%1 was not made with your current build, so it is not affected. Older saves made with "
                        "this build may not load after a Full Rebuild.")
                    .arg(qs(preview->saveDescription).replace(0, 1, "Y"));
    box.setInformativeText(
        saves +
        (canBackUp ? QString("\n\nBack Up Saves copies your newest %1 saves to \"%2\" first, as Apply to Game does.")
                         .arg(fo4mx::save_backup::kSaves)
                         .arg(toQString(preview->saveBackupRoot))
                   : QString()) +
        "\n\nNo cached work is reused, so it takes as long as a first build" +
        (lastTaskText("Full Rebuild").isEmpty() ? QString(".") : QString(". ") + lastTaskText("Full Rebuild")) +
        " Use it for a new playthrough, or when something looks wrong. To add or update mods for the game you are "
        "playing, use Update Build instead.");
    QAbstractButton* backUp = canBackUp ? box.addButton("Back Up Saves and Rebuild", QMessageBox::AcceptRole) : nullptr;
    auto* go = box.addButton(canBackUp ? "Rebuild Without Backup" : "Start Full Rebuild",
                             canBackUp ? QMessageBox::DestructiveRole : QMessageBox::AcceptRole);
    box.addButton(QMessageBox::Cancel);
    box.setDefaultButton(static_cast<QPushButton*>(backUp ? backUp : box.button(QMessageBox::Cancel)));
    box.exec();
    if (backUp && box.clickedButton() == backUp) {
        try {
            const auto& root = preview->saveBackupRoot;
            const auto plan = fo4mx::save_backup::plan(preview->savesFolder, root);
            const auto r = fo4mx::save_backup::run(plan, root, fo4mx::save_backup::kKept, std::time(nullptr),
                                                   "Full Rebuild");
            spdlog::info("Saves backed up before the Full Rebuild: {}", r.folder.empty()
                                                                         ? "already in " + pathToUtf8(plan.alreadyIn)
                                                                         : std::to_string(r.saves) + " saves in " +
                                                                               pathToUtf8(r.folder));
        } catch (const std::exception& e) {
            QMessageBox::critical(QApplication::activeWindow(), "Full Rebuild",
                                  QString("The saves could not be backed up (%1). Nothing was started.").arg(e.what()));
            return false;
        }
        return true;
    }
    return box.clickedButton() == go;
}

void AppController::updateBuild()
{
    if (busy_)
        return;
    const auto preview = previewBuild();
    const auto* p = preview ? &*preview : nullptr;
    bool full = false;
    if (!choosePluginSources(&full, p))
        return;
    if (full && !confirmFullRebuild(p))
        return;
    runBuild(full);
}

void AppController::dropUninstalledAllowedBack()
{
    const auto gone = pipeline_->allowedBackNotInstalled();
    if (gone.empty())
        return;
    auto& allowed = config_.compile.allowReturn;
    const std::set<std::string> drop(gone.begin(), gone.end());
    std::erase_if(allowed, [&](const std::string& n) { return drop.count(n) != 0; });
    pipeline_->config().compile.allowReturn = allowed;
    spdlog::info("Allowed back into the load order: {} plugin(s) no longer installed taken off the list: {}",
                 gone.size(), fo4mx::join(gone, ", "));
    settingsEdited();
}

void AppController::updateAndApply()
{
    if (busy_)
        return;
    spdlog::info("Update and Apply: an Update Build, then Apply to Game");
    applyAfterBuild_ = true;
    updateBuild();
    if (!busy_)
        applyAfterBuild_ = false; // a question was cancelled: nothing runs
}

void AppController::fullRebuild()
{
    if (busy_)
        return;
    const auto preview = previewBuild();
    const auto* p = preview ? &*preview : nullptr;
    if (!confirmFullRebuild(p))
        return;
    bool full = true;
    if (!choosePluginSources(&full, p))
        return;
    runBuild(true);
}

void AppController::runUpdateBuild()
{
    runBuild(false);
}

void AppController::runBuild(bool full)
{
    const QString name = full ? "Full Rebuild" : "Update Build";
    spdlog::info("{} started: {}", name.toStdString(), pluginSourcesName(config_.install.sources));
    ensurePipeline(true);
    if (!memoryAllows(name) || !diskAllows(name, true, true))
        return;
    pipeline_->config().fullRebuild = full;
    runTask(name, [this, full, name](ProgressSink& p) {
        struct Reset {
            Pipeline* pipeline;
            ~Reset() { pipeline->config().fullRebuild = false; } // a one-off
        } reset{pipeline_.get()};
        log::StepTimer whole((name + " (scan, analyse, compile and export)").toStdString());
        pipeline_->scan(p);
        pipeline_->analyse(p);
        if (!pipeline_->compile(p))
            throw std::runtime_error(stoppedMessage());
        auto r = pipeline_->exportOutputs(p);
        const auto* c = pipeline_->compiledOutput();
        if (full)
            return QString("Rebuilt from scratch: %1 chains · %2 plugins written (new FormIDs)")
                .arg(c->mergesComputed + c->mergesReused)
                .arg(r.writtenOutputs.size());
        return QString("Updated: %1 chains reused, %2 rebuilt · %3 plugins written, %4 unchanged")
            .arg(c->mergesReused)
            .arg(c->mergesComputed)
            .arg(r.writtenOutputs.size())
            .arg(r.unchangedOutputs.size());
    });
}

bool AppController::hasBuild() const
{
    if (!std::filesystem::exists(activeDatabase_))
        return false;
    try {
        db::Database db(activeDatabase_);
        return db.scalar("SELECT COUNT(*) FROM Snapshots WHERE kind = 'build'").value_or(0) > 0;
    } catch (const std::exception&) {
        return false;
    }
}

void AppController::watchInstall()
{
    if (!watcher_) {
        watcher_ = new QFileSystemWatcher(this);
        watchDelay_ = new QTimer(this);
        watchDelay_->setSingleShot(true);
        watchDelay_->setInterval(4000); // mod managers write several files in a row
        connect(watcher_, &QFileSystemWatcher::fileChanged, this, &AppController::watchedChange);
        connect(watcher_, &QFileSystemWatcher::directoryChanged, this, &AppController::watchedChange);
        connect(watchDelay_, &QTimer::timeout, this, &AppController::changesSettled);
    }
    std::vector<std::filesystem::path> paths;
    try {
        const auto install = pipeline_ && pipeline_->scanned() ? pipeline_->session().install
                                                               : fo4mx::resolveInstall(config_.install);
        paths = {install.pluginsFile, install.dataPath};
        if (!install.profilePath.empty())
            for (const char* f : {"modlist.txt", "loadorder.txt"})
                paths.push_back(install.profilePath / f);
        if (!install.modsPath.empty())
            paths.push_back(install.modsPath);
    } catch (const std::exception& e) {
        spdlog::debug("Not watching the install: {}", e.what());
        return;
    }
    if (!watcher_->files().isEmpty())
        watcher_->removePaths(watcher_->files());
    if (!watcher_->directories().isEmpty())
        watcher_->removePaths(watcher_->directories());
    for (const auto& p : paths) {
        std::error_code ec;
        if (!p.empty() && std::filesystem::exists(p, ec))
            watcher_->addPath(toQString(p));
    }
}

void AppController::watchedChange(const QString& path)
{
    // An editor or mod manager that replaces the file drops it from the watch: add it back.
    if (QFileInfo::exists(path) && !watcher_->files().contains(path) && !watcher_->directories().contains(path))
        watcher_->addPath(path);
    // What Apply to Game, Switch Back or Export just wrote: not the user's change. The events arrive once the
    // write has returned to the event loop, well within this window.
    if (ownWrites_.isValid() && ownWrites_.elapsed() < 3000)
        return;
    if (busy_) {
        watchPending_ = true; // a running task (Apply, Export) may be the one writing: check after it
        return;
    }
    watchDelay_->start();
}

void AppController::noteOwnWrites()
{
    ownWrites_.start();
}

std::optional<fo4mx::ResolvedInstall> AppController::currentInstall() const
{
    try {
        if (pipeline_ && pipeline_->scanned())
            return pipeline_->session().install;
        return fo4mx::resolveInstall(config_.install);
    } catch (const std::exception& e) {
        spdlog::warn("The install could not be read: {}", e.what());
        return std::nullopt;
    }
}

std::vector<fo4mx::diagnostics::InstalledLoadMonitor> AppController::installedLoadMonitors() const
{
    if (pipeline_ && pipeline_->scanned())
        return fo4mx::diagnostics::installedLoadMonitors(pipeline_->session().vfs);
    return {};
}

std::vector<std::filesystem::path> AppController::loadMonitorFolders() const
{
    const auto install = currentInstall();
    return fo4mx::diagnostics::loadMonitorFolders(install ? &*install : nullptr, installedLoadMonitors());
}

std::vector<fo4mx::loadmon::LoadTime> AppController::loadMonitorLoadTimes() const
{
    const auto files = fo4mx::diagnostics::findLoadMonitorFiles(loadMonitorFolders());
    return files.loadTimes.empty() ? std::vector<fo4mx::loadmon::LoadTime>{}
                                   : fo4mx::diagnostics::readLoadTimes(files.loadTimes);
}

std::string AppController::slowerBuildNote() const
{
    const auto times = loadMonitorLoadTimes();
    if (times.empty())
        return {};
    const auto& cfg = pipeline_ ? pipeline_->config() : config_;
    return fo4mx::diagnostics::slowerBuildNote(fo4mx::build_history::read(fo4mx::Pipeline::buildHistoryFile(cfg)), times);
}

const std::vector<fo4mx::Recommendation>& AppController::recommendations() const
{
    static const std::vector<fo4mx::Recommendation> none;
    if (busy() || !pipeline_ || !pipeline_->scanned())
        return none;
    const auto* conflicts = pipeline_->conflicts();
    const size_t groups = conflicts ? conflicts->analysedGroups : 0;
    if (!computedRecommendations_ || recommendationsFor_ != conflicts || recommendationsGroups_ != groups) {
        computedRecommendations_ = true;
        recommendations_ = fo4mx::recommend(pipeline_->session(), conflicts);
        redundant_ = fo4mx::redundantPlugins(pipeline_->session(), conflicts);
        recommendationsFor_ = conflicts;
        recommendationsGroups_ = groups;
    }
    return recommendations_;
}

const std::vector<fo4mx::RedundantPlugin>& AppController::redundantPlugins() const
{
    static const std::vector<fo4mx::RedundantPlugin> none;
    if (busy() || !pipeline_ || !pipeline_->scanned())
        return none;
    recommendations(); // both are worked out together
    return redundant_;
}

void AppController::changesSettled()
{
    if (autoPreCheck()) {
        autoCheck();
        return;
    }
    if (busy_) {
        watchPending_ = true;
        return;
    }
    if (hasBuild())
        emit preCheckSuggested(true); // the user decides when to check
}

void AppController::autoCheck()
{
    if (busy_) {
        watchPending_ = true;
        return;
    }
    if (!hasBuild())
        return;
    ensurePipeline(false);
    runTask(kAutoCheck, [this](ProgressSink& p) {
        auto r = pipeline_->checkForChanges(p);
        return QString("%1 — %2 change(s) since the last build").arg(qs(buildStatusLabel(r.status))).arg(r.items.size());
    });
}

void AppController::checkOnStartup()
{
    if (!std::filesystem::exists(activeDatabase_))
        return;
    try {
        db::Database db(activeDatabase_);
        db::DatabaseWriter(db).initSchema();
        // Earlier results (a scan, a build): Pre-Check compares them with the install (file sizes and dates). It runs
        // only when the user asks (the status bar offers it), or by itself with Settings -> Scan's automatic Pre-Check.
        if (db.scalar("SELECT COUNT(*) FROM Snapshots WHERE kind IN ('build', 'scan')").value_or(0) > 0) {
            if (autoPreCheck())
                runCheck();
            else
                emit preCheckSuggested(true);
        }
        watchInstall();
    } catch (const std::exception& e) {
        spdlog::warn("Startup change check skipped: {}", e.what());
    }
}

void AppController::cancel()
{
    if (busy_ && progress_)
        progress_->requestCancel();
}

namespace {

QString bullet(const std::vector<std::string>& lines, size_t limit = 50)
{
    QStringList out;
    for (size_t i = 0; i < lines.size() && i < limit; ++i)
        out << "  \u2022 " + qs(lines[i]);
    if (lines.size() > limit)
        out << QString("  \u2026 and %1 more").arg(lines.size() - limit);
    return out.join("\n");
}

} // namespace

namespace {

fo4mx::ApplyOptions applyOptions(const fo4mx::Session& s, const AppController::ApplyChoice& choice,
                                 const fo4mx::CompilationResult& result, const fo4mx::PipelineConfig&,
                                 bool managerRunning)
{
    fo4mx::ApplyOptions o;
    o.ghost = choice.ghost;
    o.managerRunning = managerRunning;
    const auto kind = s.install.config.kind;
    const auto folder = kind == fo4mx::InstallKind::Vortex ? s.install.config.vortexDownloads
                        : kind == fo4mx::InstallKind::ModOrganizer2 ? s.install.downloadsPath
                                                                     : std::filesystem::path();
    if (choice.copyZip && !folder.empty() && !result.zipPath.empty()) {
        const auto name = fo4mx::pathToUtf8(result.zipPath.filename());
        std::error_code ec;
        const bool exists = std::filesystem::exists(folder / result.zipPath.filename(), ec);
        if (exists && choice.replaceZip) {
            o.zipTo = folder / result.zipPath.filename();
            o.replaceZip = true;
        } else {
            o.zipTo = fo4mx::vortex::uniqueName(folder, name);
        }
    }
    if (choice.copyDiagHelpers && !folder.empty() && !result.diagHelpersZip.empty())
        o.diagHelpersZipTo = folder / result.diagHelpersZip.filename(); // one copy: an older one is replaced
    if (choice.enableOutputMod && kind == fo4mx::InstallKind::ModOrganizer2)
        o.enableOutputMod = fo4mx::mo2::outputModName(s, result.packageRoot); // the export's own folder
    return o;
}

AppController::ApplyChoice previewChoice(const AppController::ApplyPreview& p)
{
    AppController::ApplyChoice c;
    c.enableOutputMod = p.mo2 && !p.outputMod.isEmpty() && !p.outputModEnabled;
    return c;
}

bool managerIsRunning(const fo4mx::Session& s)
{
    switch (s.install.config.kind) {
    case fo4mx::InstallKind::Vortex: return fo4mx::platform::isProcessRunning(fo4mx::vortex::kProcessName);
    case fo4mx::InstallKind::ModOrganizer2: return fo4mx::platform::isProcessRunning(fo4mx::mo2::kProcessName);
    case fo4mx::InstallKind::Standalone: break;
    }
    return false;
}

} // namespace

bool AppController::previewApply(ApplyPreview* preview, QString* message)
{
    const auto src = pipeline_ ? pipeline_->applySource() : fo4mx::Pipeline::ApplySource{};
    if (!src) {
        *message = pipeline_ && !pipeline_->restoreProblem().empty()
                       ? qs(pipeline_->restoreProblem())
                       : QString("Compile and export first (or scan, to reopen the last build).");
        return false;
    }
    const auto& s = pipeline_->session();
    try {
        const auto result = fo4mx::makeCompilationResult(s, src.compiled, src.exported, src.validation);
        const bool isVortex = s.install.config.kind == fo4mx::InstallKind::Vortex;
        const bool isMo2 = s.install.config.kind == fo4mx::InstallKind::ModOrganizer2;
        *preview = ApplyPreview{};
        if (const auto why = pipeline_->rebuildRecommended(); !why.empty())
            preview->rebuildWarning = qs(why.front()) +
                                      (why.size() > 1 ? tidyPlurals(QString(" (and %1 more change(s))").arg(why.size() - 1))
                                                      : QString()) + ".";
        preview->vortex = isVortex;
        preview->mo2 = isMo2;
        preview->managerRunning = managerIsRunning(s);
        std::error_code ec;
        preview->zipAvailable = !result.zipPath.empty() && std::filesystem::is_regular_file(result.zipPath, ec);
        preview->zipPath = toQString(result.zipPath);
        preview->diagHelpersAvailable = !result.diagHelpersZip.empty();
        preview->diagHelpersZipPath = toQString(result.diagHelpersZip);
        if (result.zipPath.empty() && (isVortex || isMo2))
            preview->directMod = qs(fo4mx::output::modManagerModName(s.install, src.exported->packageRoot));
        if (isMo2) {
            const auto out = src.exported->packageRoot; // the export's own folder
            const auto mod = fo4mx::mo2::outputModName(s, out);
            preview->outputMod = qs(mod);
            preview->outputModEnabled = !mod.empty() && fo4mx::mo2::modEnabled(s.install.profilePath, mod);
            std::vector<std::string> compiledNames;
            for (const auto& i : result.included)
                compiledNames.push_back(i.name);
            const auto own = fo4mx::mo2::ownership(s, compiledNames);
            preview->ownership = QString("The %1 compiled plugins come from %2 mods. Only the plugins are switched "
                                         "off; the mods stay enabled, because their meshes, textures, sounds and "
                                         "scripts are still used.%3\n")
                                     .arg(own.plugins)
                                     .arg(own.mods)
                                     .arg(own.providedTwice
                                              ? QString(" %1 of the plugins are also in a lower-priority mod; MO2 "
                                                        "loads the winning copy, which is the one compiled.")
                                                    .arg(own.providedTwice)
                                              : QString()) +
                                 bullet(own.lines, 31);
        }
        if (isVortex || isMo2) {
            const auto& folder = isVortex ? s.install.config.vortexDownloads : s.install.downloadsPath;
            preview->downloadsFolder = toQString(folder);
            if (!folder.empty()) {
                const auto fc = fo4mx::vortex::checkDownloadsFolder(folder);
                if (!fc.ok())
                    preview->downloadsProblem = qs(fo4mx::join(fc.problems, "; "));
                if (!fc.notes.empty() && isVortex) // the "fallout4" subfolder is Vortex's convention
                    preview->downloadsNote = qs(fo4mx::join(fc.notes, "; "));
                preview->zipInDownloads = preview->zipAvailable &&
                                          std::filesystem::exists(folder / result.zipPath.filename(), ec);
                preview->diagHelpersInDownloads = !result.diagHelpersZip.empty() &&
                                               std::filesystem::exists(folder / result.diagHelpersZip.filename(), ec);
            }
        }

        fo4mx::FileTransaction tx("Apply to Game (preview)");
        const auto plan = fo4mx::PostCompilation::planApply(tx, s, *src.compiled, result, src.exported->outputRoot,
                                                            applyOptions(s, previewChoice(*preview), result, config_,
                                                                         preview->managerRunning));
        const auto& d = plan.check;
        preview->ready = d.blockers.empty();
        preview->outputsDeployed = d.missingOutputs.empty();
        QStringList text;
        if (!preview->rebuildWarning.isEmpty()) {
            const auto why = pipeline_->rebuildRecommended();
            text << "NOT RECOMMENDED: Pre-Check recommends an Update Build. Changes since this build:" << bullet(why, 20) << "";
        }
        text << QString("Mod manager: %1").arg(fo4mx::installKindName(s.install.config.kind));
        text << QString("Compiled plugins: %1    Output plugins: %2").arg(result.included.size()).arg(result.outputPlugins.size());
        text << QString("Active after switching: %1 full plugins (limit %2), %3 light")
                    .arg(d.fullPluginsAfter)
                    .arg(fo4mx::PostCompilation::kMaxFullPlugins)
                    .arg(d.lightPluginsAfter);
        if (!d.blockers.empty())
            text << "" << "Your load order will not be switched over until this is fixed:" << bullet(d.blockers);
        if (!d.warnings.empty())
            text << "" << "Check:" << bullet(d.warnings);
        if (preview->ready) {
            std::vector<std::string> lines = tx.summary();
            text << "" << "These files will change (each is backed up first; all or nothing):" << bullet(lines);
            if (plan.writesLoadOrder) {
                const auto saves = fo4mx::save_backup::plan(fo4mx::save_backup::savesFolder(s.install),
                                                            fo4mx::save_backup::backupRoot(s.install));
                preview->saveBackup = qs(saves.summary());
                preview->offerSaveBackup = saves.saves > 0 && saves.alreadyIn.empty();
                text << "" << preview->saveBackup;
            }
            if (isVortex)
                text << "" << "After this, start Vortex and check its Plugins page: the compiled plugins are disabled "
                              "and the outputs enabled.";
            if (isMo2)
                text << "" << "After this, start Mod Organizer 2: the compiled plugins are unticked in the right pane "
                              "and the outputs ticked; every mod stays enabled.";
        }
        for (const auto& g : plan.ghosts)
            (g.ok() ? preview->ghostable : preview->ghostRefused)++;
        std::vector<std::string> refused;
        for (const auto& g : plan.ghosts)
            if (!g.ok())
                refused.push_back(g.plugin + ": " + g.problem);
        preview->ghostDetails = bullet(refused, 200);
        if (isMo2)
            text << "" << preview->ownership;
        preview->offerGhosting = preview->ready && s.install.config.kind != fo4mx::InstallKind::ModOrganizer2 &&
                                 preview->ghostable > 0;
        preview->summary = text.join("\n");
        return true;
    } catch (const std::exception& e) {
        *message = QString::fromUtf8(e.what());
        return false;
    }
}

bool AppController::applyToProfile(const ApplyChoice& choice, QString* message)
{
    const auto src = pipeline_ ? pipeline_->applySource() : fo4mx::Pipeline::ApplySource{};
    if (!src) {
        *message = pipeline_ && !pipeline_->restoreProblem().empty()
                       ? qs(pipeline_->restoreProblem())
                       : QString("Compile and export first (or scan, to reopen the last build).");
        return false;
    }
    auto& s = pipeline_->session();
    try {
        const auto result = fo4mx::makeCompilationResult(s, src.compiled, src.exported, src.validation);
        const bool isVortex = s.install.config.kind == fo4mx::InstallKind::Vortex;
        const bool isMo2 = s.install.config.kind == fo4mx::InstallKind::ModOrganizer2;
        const bool running = managerIsRunning(s);
        // One transaction: zip copy, load order, INI, notes and ghosting change together or not at all.
        fo4mx::FileTransaction tx("Apply to Game");
        const auto plan = fo4mx::PostCompilation::planApply(tx, s, *src.compiled, result, src.exported->outputRoot,
                                                            applyOptions(s, choice, result, config_, running));
        if (tx.empty()) {
            QStringList why;
            if (!plan.zipProblem.empty())
                why << "  \u2022 " + qs(plan.zipProblem);
            if (!plan.diagHelpersZipProblem.empty())
                why << "  \u2022 DiagHelpers: " + qs(plan.diagHelpersZipProblem);
            why << bullet(plan.check.blockers);
            *message = "Nothing was changed:\n" + why.join("\n");
            return false;
        }
        // The newest saves first, while nothing is changed yet: a failed copy stops Apply.
        fo4mx::save_backup::Result savesBackup;
        if (choice.backupSaves && plan.writesLoadOrder) {
            try {
                const auto root = fo4mx::save_backup::backupRoot(s.install);
                savesBackup = fo4mx::save_backup::run(
                    fo4mx::save_backup::plan(fo4mx::save_backup::savesFolder(s.install), root), root);
            } catch (const std::exception& e) {
                *message = "Nothing was changed: " + QString::fromUtf8(e.what()) +
                           "\n\nFree some space, or untick \"Back up my newest saves first\" to apply without it.";
                return false;
            }
        }
        s.releaseFiles(); // Windows cannot rename a plugin this app has open
        try {
            tx.apply();
        } catch (...) {
            noteOwnWrites(); // the steps done and undone
            throw;
        }
        noteOwnWrites();
        // What changed, so Switch back can undo it (recording never undoes the Apply).
        try {
            fo4mx::switch_back::record(tx, src.exported->outputRoot.empty() ? pipeline_->outputRoot()
                                                                            : src.exported->outputRoot,
                                       src.exported->runName);
        } catch (const std::exception& e) {
            spdlog::warn("Could not record Apply to Game for Switch back: {}", e.what());
        }
        // Report only what was actually done.
        QStringList done;
        size_t ghosted = 0;
        for (const auto& op : tx.operations()) {
            if (!op.applied || op.skipped)
                continue;
            if (op.kind == fo4mx::FileTransaction::Kind::Rename)
                ++ghosted;
            else if (op.kind == fo4mx::FileTransaction::Kind::Copy)
                done << (op.target.filename() == fo4mx::diagnostics::kDiagHelpersZipName
                             ? "  \u2022 copied Multiplexer DiagHelpers to " + toQString(op.target) +
                                   "\n    Install it in your mod manager as its own mod (enable it and deploy); "
                                   "it records what the game loads and changes nothing in the game."
                             : "  \u2022 copied the package to " + toQString(op.target));
            else
                done << "  \u2022 " + toQString(op.target);
        }
        if (ghosted)
            done << tidyPlurals(QString("  \u2022 %1 compiled plugin(s) ghosted (renamed to .ghost)").arg(ghosted));
        if (!savesBackup.folder.empty())
            done << tidyPlurals(QString("  \u2022 backed up your %1 newest save(s) to %2")
                        .arg(savesBackup.saves)
                        .arg(toQString(savesBackup.folder)));
        *message = done.isEmpty() ? QString("Nothing needed to change.")
                                  : "Done (backups kept next to each changed file):\n" + done.join("\n");
        if (!plan.check.blockers.empty() && isMo2) {
            *message += "\n\nNext, in Mod Organizer 2: install the package (Downloads tab, or Install a new mod from "
                        "an archive), enable it and keep it at the bottom of the left pane. Then close Mod Organizer 2 "
                        "and press Apply to Game again. Still to do:\n" +
                        bullet(plan.check.blockers);
        } else if (!plan.check.blockers.empty()) {
            // Only the package was copied: switching over is the next step.
            const auto direct = result.zipPath.empty()
                                    ? fo4mx::output::modManagerModName(s.install, src.exported->packageRoot)
                                    : std::string();
            *message += QString(plan.copiesZip ? "\n\nNext, in Vortex: install and enable the package from the Downloads "
                                                 "page (restart Vortex if it is not listed), "
                                : !direct.empty() ? "\n\nNext, in Vortex: enable the mod \"" + qs(direct) +
                                                        "\" (press Refresh on the Mods page, or restart Vortex, if it is "
                                                        "not listed), "
                                                  : "\n\nNext, in Vortex: install and enable Multiplexer Output.zip, ") +
                        "let it win every file conflict and Deploy. Then close Vortex and press Apply to Game again to "
                        "switch your load order over. Still to do:\n" +
                        bullet(plan.check.blockers);
        } else if (isMo2) {
            *message += "\n\nStart Mod Organizer 2: the compiled plugins are unticked and the outputs ticked; every "
                        "mod stays enabled.";
        } else if (isVortex) {
            *message += "\n\nStart Vortex and check its Plugins page: the plugins in Multiplexer_DisablePlugins.txt "
                        "are disabled and the outputs enabled.";
        }
        if (plan.check.blockers.empty())
            *message += "\n\nStart a new game with this build.";
        return true;
    } catch (const std::exception& e) {
        *message = "Nothing was changed (every completed step was undone): " + QString::fromUtf8(e.what());
        return false;
    }
}

std::filesystem::path AppController::switchBackDirectory() const
{
    if (!pipeline_ || !pipeline_->scanned())
        return {};
    const auto src = pipeline_->applySource();
    if (src && src.exported && !src.exported->outputRoot.empty())
        return src.exported->outputRoot;
    return pipeline_->outputRoot();
}

fo4mx::output::Location AppController::outputLocation() const
{
    if (pipeline_ && pipeline_->scanned())
        return pipeline_->outputLocation();
    // Before a scan: the install's folders as configured (MO2's mods folder decides the layout).
    const auto& outDir = config_.exportOptions.outputDirectory;
    const bool into = config_.exportOptions.intoModManager;
    if (cachedLocation_ && cachedLocation_->install == config_.install && cachedLocation_->outputDirectory == outDir &&
        cachedLocation_->intoModManager == into)
        return cachedLocation_->location;
    try {
        const auto in = fo4mx::resolveInstall(config_.install);
        cachedLocation_ = CachedLocation{config_.install, outDir, into, fo4mx::output::locate(in, outDir, into)};
        return cachedLocation_->location;
    } catch (const std::exception&) {
    }
    const auto& game = config_.install.gamePath;
    return fo4mx::output::locate(config_.exportOptions.outputDirectory, game,
                                 game.empty() ? std::filesystem::path() : game / "Data", {});
}

std::filesystem::path AppController::diagHelpersRoot() const
{
    const auto loc = outputLocation();
    if (loc.layout == fo4mx::output::Layout::Package)
        return loc.root;
    try {
        const auto packages =
            fo4mx::output::locate(fo4mx::resolveInstall(config_.install), config_.exportOptions.outputDirectory, false);
        if (packages.layout == fo4mx::output::Layout::Package)
            return packages.root;
    } catch (const std::exception&) {
    }
    const auto& game = config_.install.gamePath;
    return game.empty() ? std::filesystem::path() : game / "Multiplexer Output";
}

std::filesystem::path AppController::latestExportFolder() const
{
    try {
        const auto loc = outputLocation();
        if (loc.layout == fo4mx::output::Layout::GameData)
            return {};
        if (const auto run = fo4mx::output::latestRun(loc))
            return *run;
    } catch (const std::exception& e) {
        spdlog::debug("No export folder found: {}", e.what());
    }
    return {};
}

std::vector<AppController::BuildFolder> AppController::builds() const
{
    std::vector<BuildFolder> out;
    const auto loc = outputLocation();
    if (loc.layout == fo4mx::output::Layout::GameData || loc.root.empty())
        return out;
    const auto latest = fo4mx::output::latestRun(loc);
    std::optional<std::filesystem::path> inUse;
    try {
        if (auto applied = fo4mx::switch_back::latest(loc.root); applied && !applied->switchedBack &&
                                                                 !applied->build.empty())
            inUse = loc.root / fo4mx::utf8ToPath(applied->build);
    } catch (const std::exception& e) {
        spdlog::warn("Could not read which build the game uses: {}", e.what());
    }
    std::map<std::string, quint64> sized;
    for (const auto& f : fo4mx::output::finishedRuns(loc)) {
        BuildFolder b;
        b.folder = f;
        b.name = toQString(f.filename());
        // "Multiplexer Output DDMMYY HHMMSS[ (n)]"
        const QString stamp = b.name.mid(int(std::string(fo4mx::output::kRunPrefix).size()), 13);
        QDateTime t = QDateTime::fromString(stamp, "ddMMyy HHmmss");
        if (t.isValid() && t.date().year() < 2000)
            t = t.addYears(100);
        b.when = t.isValid() ? t.toString("d MMM yyyy HH:mm") : stamp;
        const std::string key = fo4mx::pathToUtf8(f);
        auto it = buildBytes_.find(key);
        b.bytes = it != buildBytes_.end() ? it->second : fo4mx::output::folderBytes(f);
        sized[key] = b.bytes;
        b.latest = latest && *latest == f;
        b.inUse = inUse && fo4mx::output::runFolderOf(loc, *inUse) == f;
        b.hasReport = !fo4mx::output::reportFiles(f).empty();
        out.push_back(std::move(b));
    }
    buildBytes_ = std::move(sized); // forgets deleted builds
    return out;
}

int AppController::keepBuilds() const
{
    return std::max(1, QSettings().value("builds/keep", 3).toInt());
}

void AppController::setKeepBuilds(int keep)
{
    QSettings().setValue("builds/keep", std::max(1, keep));
}

std::vector<AppController::BuildFolder> AppController::olderBuilds(int keep) const
{
    std::vector<BuildFolder> out;
    const auto all = builds();
    for (size_t i = 0; i < all.size(); ++i)
        if (int(i) >= std::max(1, keep) && !all[i].latest && !all[i].inUse)
            out.push_back(all[i]);
    return out;
}

std::vector<AppController::StorageItem> AppController::storage() const
{
    std::vector<StorageItem> out;
    std::error_code ec;
    auto fileWithSidecars = [&](const std::filesystem::path& f) {
        quint64 n = 0;
        for (const char* suffix : {"", "-wal", "-shm", "-journal"}) {
            auto p = f;
            p += suffix;
            if (auto size = std::filesystem::file_size(p, ec); !ec)
                n += size;
        }
        return n;
    };
    const auto cfg = pipeline_ ? pipeline_->config() : pipelineConfig();
    out.push_back({"Results database", cfg.databasePath, fileWithSidecars(cfg.databasePath),
                   "the scan, analysis and compilation results; written again by each build"});
    const auto cache = cfg.cachePath.empty() ? fo4mx::BuildCache::defaultPathFor(cfg.databasePath) : cfg.cachePath;
    {
        StorageItem item{"Build cache", cache, fileWithSidecars(cache), "makes Update Builds fast"};
        try {
            if (const auto unused = fo4mx::BuildCache::unusedBytes(cache); unused >= (64ull << 20))
                item.note = QString("%1 of it unused (left by entries replaced or emptied): Compact frees it")
                                .arg(qs(fo4mx::formatBytes(unused)));
        } catch (const std::exception& e) {
            spdlog::debug("Build cache unused space not read: {}", e.what());
        }
        out.push_back(item);
    }
    {
        const auto all = builds();
        StorageItem item{"Exports (builds)", {}, 0, QString("%1 build%2").arg(all.size()).arg(all.size() == 1 ? "" : "s")};
        for (const auto& b : all) {
            item.bytes += b.bytes;
            if (item.path.empty())
                item.path = b.folder.parent_path();
        }
        out.push_back(item);
    }
    if (const auto install = currentInstall()) {
        const auto root = fo4mx::save_backup::backupRoot(*install);
        out.push_back({"Save backups", root, fo4mx::folderSize(root), "copies of your newest saves before Apply to Game "
                                                                       "and Full Rebuild (the newest five are kept)"});
    }
    const auto logs = platform::applicationDataDir() / "logs";
    out.push_back({"Logs", logs, fo4mx::folderSize(logs), "the app's logs (the support bundle reads them)"});
    if (const auto stopped = Pipeline::stoppedReportsDirectory(cfg); !stopped.empty() && std::filesystem::exists(stopped, ec))
        out.push_back({"Stopped build reports", stopped, fo4mx::folderSize(stopped),
                       "the reports of the last build that stopped; removed by the next one that passes"});
    return out;
}

void AppController::compactCache()
{
    ensurePipeline(false);
    runTask("Compact build cache", [this](ProgressSink& p) {
        p.stage("Compacting the build cache");
        const auto file = pipeline_->cacheFile();
        std::error_code ec;
        const auto before = std::filesystem::file_size(file, ec);
        pipeline_->compactCache();
        const auto after = std::filesystem::file_size(file, ec);
        return QString("Build cache compacted: %1 → %2").arg(qs(fo4mx::formatBytes(before)), qs(fo4mx::formatBytes(after)));
    });
}

void AppController::deleteOlderBuilds(int keep)
{
    const auto loc = outputLocation();
    std::vector<std::filesystem::path> protect;
    for (const auto& b : builds())
        if (b.inUse)
            protect.push_back(b.folder);
    keep = std::max(1, keep);
    if (const auto why = fo4mx::output::cleanupRefused(config_.install.kind, loc); !why.empty()) {
        emit taskFinished("Delete older builds", false, QString("Nothing deleted: %1.").arg(qs(why)));
        return;
    }
    runTask("Delete older builds", [loc, keep, protect](ProgressSink&) {
        const auto r = fo4mx::output::cleanupRuns(loc, size_t(keep), true, protect);
        QString text = tidyPlurals(QString("Deleted %1 older build(s).").arg(r.removed.size()));
        if (!r.skipped.empty()) {
            QStringList why;
            for (const auto& [folder, reason] : r.skipped)
                why << QString("%1: %2").arg(toQString(folder.filename()), QString::fromStdString(reason));
            text += QString(" Kept %1 that could not be deleted (in use?):\n").arg(r.skipped.size()) + why.join("\n");
        }
        return text;
    });
}

QString AppController::switchedOffKey() const
{
    if (!pipeline_ || !pipeline_->scanned())
        return {};
    const QByteArray file = toQString(pipeline_->session().install.pluginsFile).toLower().toUtf8();
    return "switchedOff/" + QString::fromLatin1(QCryptographicHash::hash(file, QCryptographicHash::Sha1).toHex().left(16));
}

QStringList AppController::pluginsSwitchedOff() const
{
    const QString key = switchedOffKey();
    if (key.isEmpty())
        return {};
    QStringList off = QSettings().value(key + "/plugins").toStringList();
    if (off.isEmpty())
        return off;
    QFile file(toQString(pipeline_->session().install.pluginsFile));
    if (!file.open(QIODevice::ReadOnly))
        return {};
    for (const auto& on : fo4mx::enabledPlugins(file.readAll().toStdString()))
        off.removeIf([&](const QString& n) { return toLower(ss(n)) == on; });
    return off;
}

void AppController::forgetPluginsSwitchedOn()
{
    const QString key = switchedOffKey();
    if (key.isEmpty())
        return;
    QSettings s;
    const QStringList still = pluginsSwitchedOff();
    QStringList kept = s.value(key + "/keptOff").toStringList(), allow;
    for (const auto& n : s.value(key + "/plugins").toStringList())
        if (!still.contains(n, Qt::CaseInsensitive) && kept.removeAll(n))
            allow << n;
    s.setValue(key + "/plugins", still);
    s.setValue(key + "/keptOff", kept);
    for (const auto& n : allow)
        setKeepSwitchedOff(n, false); // on again: nothing should hold it back
}

std::filesystem::path AppController::savesFolder() const
{
    const auto install = currentInstall();
    return install ? fo4mx::save_backup::savesFolder(*install) : fo4mx::platform::fallout4DocumentsDir() / "Saves";
}

std::filesystem::path AppController::newestSave() const
{
    return fo4mx::diagnostics::newestSave(savesFolder());
}

QString AppController::newestSaveNote(const QStringList& names) const
{
    if (!pipeline_ || !pipeline_->scanned() || names.isEmpty())
        return {};
    try {
        const auto file = newestSave();
        if (file.empty())
            return {};
        std::vector<std::string> list;
        for (const auto& n : names)
            list.push_back(ss(n));
        const auto modified = std::filesystem::last_write_time(file);
        if (!readSave_ || readSave_->file != file || readSave_->modified != modified)
            readSave_ = ReadSave{file, modified, fo4mx::diagnostics::readSaveGame(file)};
        return qs(fo4mx::saveSwitchNote(readSave_->save, list));
    } catch (const std::exception& e) {
        return "Your newest save could not be read, so it was not checked: " + QString::fromUtf8(e.what());
    }
}

bool AppController::switchPluginsOff(const QStringList& names, QString* message)
{
    return switchPlugins(names, false, message);
}

bool AppController::switchPluginsBackOn(const QStringList& names, QString* message)
{
    return switchPlugins(names, true, message);
}

bool AppController::switchPlugins(const QStringList& names, bool on, QString* message)
{
    if (busy_ || !pipeline_ || !pipeline_->scanned()) {
        *message = "Scan first, so your load order is known.";
        return false;
    }
    const auto& install = pipeline_->session().install;
    if (managerIsRunning(pipeline_->session())) {
        *message = "Close your mod manager first: it writes its own files when it exits and would undo the change.";
        return false;
    }
    try {
        std::vector<std::string> list;
        for (const auto& n : names)
            list.push_back(ss(n));
        fo4mx::FileTransaction tx(on ? "Switch plugins back on" : "Switch plugins off");
        const auto plan = fo4mx::planPluginSwitch(tx, pipeline_->session(), list, on);
        if (!plan.problems.empty()) {
            *message = "Nothing was changed:\n" + bullet(plan.problems, 20);
            return false;
        }
        if (plan.changed.empty()) {
            *message = on ? "They are on already." : "They are switched off already.";
            return false;
        }
        fo4mx::save_backup::Result saves;
        if (!on) {
            try {
                const auto root = fo4mx::save_backup::backupRoot(install);
                saves = fo4mx::save_backup::run(fo4mx::save_backup::plan(fo4mx::save_backup::savesFolder(install), root),
                                                root, fo4mx::save_backup::kKept, std::time(nullptr), "Switch Off");
            } catch (const std::exception& e) {
                *message = "Nothing was changed: " + QString::fromUtf8(e.what()) + "\n\nFree some space and try again.";
                return false;
            }
        }
        try {
            tx.apply();
        } catch (...) {
            noteOwnWrites();
            throw;
        }
        noteOwnWrites();
        const QString key = switchedOffKey();
        QSettings s;
        QStringList recorded = s.value(key + "/plugins").toStringList();
        QStringList kept = s.value(key + "/keptOff").toStringList();
        QStringList changeKept;
        for (const auto& c : plan.changed) {
            const QString n = qs(c);
            recorded.removeIf([&](const QString& r) { return r.compare(n, Qt::CaseInsensitive) == 0; });
            if (on) {
                if (kept.removeIf([&](const QString& r) { return r.compare(n, Qt::CaseInsensitive) == 0; }))
                    changeKept << n;
            } else {
                recorded << n;
                if (!keepSwitchedOff().contains(n, Qt::CaseInsensitive)) {
                    kept << n; // only what this set is taken off again
                    changeKept << n;
                }
            }
        }
        s.setValue(key + "/plugins", recorded);
        s.setValue(key + "/keptOff", kept);
        for (const auto& n : changeKept)
            setKeepSwitchedOff(n, !on);
        *message = QString("%1 %2 switched %3 in %4 (the file was backed up beside it).")
                       .arg(plan.changed.size())
                       .arg(plan.changed.size() == 1 ? "plugin" : "plugins")
                       .arg(on ? "back on" : "off", toQString(install.pluginsFile));
        if (!saves.folder.empty())
            *message += tidyPlurals(QString("\n\nBacked up first: your %1 newest save(s), to %2.")
                            .arg(saves.saves)
                            .arg(toQString(saves.folder)));
        *message += on ? "\n\nScan again before the next build."
                       : "\n\nScan again, then run an Update Build before you Apply. Switch Back On on this page undoes "
                         "this.";
        emit dataChanged();
        return true;
    } catch (const std::exception& e) {
        *message = "Nothing was changed (every completed step was undone): " + QString::fromUtf8(e.what());
        return false;
    }
}

bool AppController::canSwitchBack() const
{
    const auto dir = switchBackDirectory();
    if (dir.empty())
        return false;
    const auto last = fo4mx::switch_back::latest(dir);
    return last && !last->switchedBack;
}

void AppController::syncTestBuild()
{
    qint64 build = 0;
    const auto history = fo4mx::build_history::read(
        fo4mx::Pipeline::buildHistoryFile(pipeline_ ? pipeline_->config() : config_)); // newest last
    for (auto it = history.rbegin(); it != history.rend(); ++it)
        if (it->outcome == "exported") {
            build = static_cast<qint64>(it->time);
            break;
        }
    test_session::useBuild(build);
}

bool AppController::appliedTestBuild() const
{
    const auto dir = switchBackDirectory();
    const qint64 build = test_session::build();
    if (dir.empty() || !build)
        return false;
    const auto last = fo4mx::switch_back::latest(dir);
    // The record's time is the backups' stamp, "20261221-221109" in local time: it sorts as text.
    return last && !last->switchedBack &&
           last->when >= ss(QDateTime::fromSecsSinceEpoch(build).toString("yyyyMMdd-HHmmss"));
}

bool AppController::previewSwitchBack(QString* text, QString* message)
{
    const auto dir = switchBackDirectory();
    if (dir.empty()) {
        *message = "Scan first, so the output folder is known.";
        return false;
    }
    fo4mx::FileTransaction tx("Switch back (preview)");
    const auto plan = fo4mx::switch_back::plan(tx, dir);
    if (!plan.nothing.empty()) {
        *message = qs(plan.nothing) + ".";
        return false;
    }
    if (!plan.problems.empty()) {
        *message = "Switching back is not possible:\n" + bullet(plan.problems);
        return false;
    }
    QStringList t;
    t << QString("Undo Apply to Game of %1 (build %2): your load order, mod list and INI return to how they were "
                 "before it.")
             .arg(qs(plan.record.when), qs(plan.record.build));
    t << "" << "These files will change (each is backed up first; all or nothing):" << bullet(tx.summary());
    if (!plan.changedSince.empty())
        t << "" << "Changed since Apply (by your mod manager or by hand); switching back replaces those changes too:"
          << bullet(plan.changedSince);
    if (const auto install = currentInstall())
        t << "" << qs(fo4mx::save_backup::plan(fo4mx::save_backup::savesFolder(*install),
                                              fo4mx::save_backup::backupRoot(*install))
                         .summary());
    t << "" << "The output mod and its files stay where they are; nothing is deleted.";
    *text = t.join("\n");
    return true;
}

bool AppController::switchBack(QString* message)
{
    const auto dir = switchBackDirectory();
    if (dir.empty()) {
        *message = "Scan first, so the output folder is known.";
        return false;
    }
    if (pipeline_ && managerIsRunning(pipeline_->session())) {
        *message = "Close your mod manager first: it writes its own files when it exits and would undo the change.";
        return false;
    }
    try {
        fo4mx::FileTransaction tx("Switch back");
        const auto plan = fo4mx::switch_back::plan(tx, dir);
        if (!plan.possible) {
            *message = plan.nothing.empty() ? "Switching back is not possible:\n" + bullet(plan.problems)
                                            : qs(plan.nothing) + ".";
            return false;
        }
        // The newest saves first (made with the build being switched away from), while nothing is changed yet.
        fo4mx::save_backup::Result saves;
        if (const auto install = currentInstall()) {
            try {
                const auto root = fo4mx::save_backup::backupRoot(*install);
                saves = fo4mx::save_backup::run(
                    fo4mx::save_backup::plan(fo4mx::save_backup::savesFolder(*install), root), root,
                    fo4mx::save_backup::kKept, std::time(nullptr), "Switch Back");
            } catch (const std::exception& e) {
                *message = "Nothing was changed: " + QString::fromUtf8(e.what()) + "\n\nFree some space and try again.";
                return false;
            }
        }
        if (pipeline_)
            pipeline_->session().releaseFiles();
        try {
            tx.apply();
        } catch (...) {
            noteOwnWrites();
            throw;
        }
        noteOwnWrites();
        fo4mx::switch_back::markSwitchedBack(dir);
        forgetPluginsSwitchedOn(); // the load order from before Apply can have them on
        *message = "Switched back: your setup is as it was before Apply to Game (backups of what was replaced are "
                   "kept next to each file). Scan again before the next build.";
        if (!saves.folder.empty())
            *message += tidyPlurals(QString("\n\nBacked up first: your %1 newest save(s), to %2.")
                            .arg(saves.saves)
                            .arg(toQString(saves.folder)));
        emit dataChanged();
        return true;
    } catch (const std::exception& e) {
        *message = "Nothing was changed (every completed step was undone): " + QString::fromUtf8(e.what());
        return false;
    }
}

} // namespace gui
