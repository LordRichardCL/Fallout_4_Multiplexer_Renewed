#pragma once

#include "diagnostics/LoadMonitorLog.hpp"
#include "diagnostics/SaveGame.hpp"
#include <QElapsedTimer>
#include <optional>
#include <QTimer>
#include <QFileSystemWatcher>

#include "engine/OutputRuns.hpp"
#include "engine/Pipeline.hpp"
#include "engine/Recommendations.hpp"
#include "diagnostics/XEditCheck.hpp"

#include "engine/RedundantPlugins.hpp"

#include <QObject>
#include <QSqlDatabase>
#include <QString>
#include <QStringList>

#include <atomic>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>

class QThread;

namespace gui {

class QtProgress;

// Owns the compiler pipeline and runs its stages on a worker thread.
// Pages read results from the SQLite database through readDb().
class AppController : public QObject {
    Q_OBJECT
public:
    explicit AppController(QObject* parent = nullptr);
    ~AppController() override;

    // The application's settings state, shared by every page. Pages write option changes here as they
    // are made (and call settingsEdited()), so they survive navigating between pages; saveSettings()
    // persists them and survives a restart. Pages show what is here, never keep their own copy.
    fo4mx::PipelineConfig& config() { return config_; }
    // The name of the quiet changes check that runs when a watched file changes (watchInstall).
    static constexpr const char* kAutoCheck = "Auto check";
    void loadSettings();
    // Persists the whole settings state (QSettings) and applies it to the pipeline.
    void saveSettings();
    // Saves the settings, then switches the build choices to the named profile's (the installation is kept).
    bool applyProfile(const QString& name, QString* message);
    // A page changed the settings state without saving it: marks it unsaved.
    void settingsEdited();
    bool hasUnsavedSettings() const { return unsaved_; }

    fo4mx::Pipeline* pipeline() { return pipeline_.get(); }
    bool busy() const { return busy_; }

    // What a scan would read, from the plugin and archive lists only (no plugin is opened): for the
    // question asked before scanning.
    struct ScanSummary {
        bool ok = false;
        QString error;
        QString manager; // "Vortex", "Mod Organizer 2 (profile Default)", ...
        int activePlugins = 0;
        int inactivePlugins = 0;
        int archives = 0;
    };
    ScanSummary scanSummary() const;
    // Whether Scan asks what to read first (saved at once).
    // xEdit: the path set in Settings (empty: found automatically), and every copy found.
    QString xEditPath() const;
    void setXEditPath(const QString& path);
    std::vector<fo4mx::diagnostics::XEditProgram> xEditPrograms() const;
    bool askBeforeScan() const;
    void setAskBeforeScan(bool ask);
    // The task names of Update Build and Full Rebuild (scan, analyse, compile and export in one go).
    static bool isBuildTask(const QString& task) { return task == "Update Build" || task == "Full Rebuild"; }
    // Which plugins Update Build and Full Rebuild read: asked each time (the default), or fixed in Settings.
    enum class PluginChoice { Ask, All, EnabledOnly };
    PluginChoice pluginChoice() const;
    void setPluginChoice(PluginChoice choice); // saved at once
    // Whether a change to the mods or load order (a watched file) runs Pre-Check (the changes check) by itself.
    // Off by default: the status bar then offers a Pre-Check button instead (preCheckSuggested).
    bool autoPreCheck() const;
    // Alert (taskbar flash, and a notification when the window is in the background) when a task of a minute
    // or more finishes or stops on a question. On by default.
    bool notifyWhenDone() const;
    void setNotifyWhenDone(bool on);
    // How long the task took the last time it finished, from the steps the status bar remembers (0: unknown).
    static qint64 lastTaskMs(const QString& task);
    // "The last Update Build took about 38 min (12 Dec)." or empty.
    static QString lastTaskText(const QString& task);
    void setAutoPreCheck(bool on);
    // The app itself just wrote watched files (Apply to Game, Switch Back, Export): the change events they cause
    // in the next few seconds are not the user's, so they do not offer Pre-Check.
    void noteOwnWrites();
    bool switchPlugins(const QStringList& names, bool on, QString* message);
    QString switchedOffKey() const;    // QSettings group of this load order's list
    void forgetPluginsSwitchedOn();    // ones switched on again elsewhere (mod manager, Switch Back)
    // Also preview inactive plugins when scanning (saved at once).
    bool previewInactive() const { return config_.scan.previewInactive; }
    void setPreviewInactive(bool preview);
    bool hasSession() const { return pipeline_ && pipeline_->scanned(); }
    QString databasePath() const;
    QSqlDatabase readDb();
    void reopenDatabase();
    // Forgets everything this app stored: settings, the results database, the build cache, logs
    // and remembered conflict resolutions. Generated plugins in the output folder are not touched.
    // Returns what was removed.
    QStringList resetToFreshState(bool keepSettings = false);
    // On the first start of a different build: clears the previous build's derived results (settings,
    // conflict resolutions and build snapshots are kept; the build cache checks itself). Returns true when it did.
    // Called once at start-up with this app build's id. A different build keeps the earlier results (they are
    // checked against the install, not thrown away); only a change of the results database's layout clears
    // them. Returns whether they were cleared.
    bool clearResultsAfterUpgrade(const QString& buildId);
    // The results in the database were computed by another build of the app (shown with them; a scan redoes
    // them with this one).
    bool resultsFromEarlierVersion() const;
    // Empties the results database's derived tables (what Scan and Analyse compute), keeping the user's
    // conflict resolutions and the build snapshots. The build cache is left to check itself.
    void clearDerivedResults();

    // Finished builds (export folders) in the output folder, newest first.
    struct BuildFolder {
        std::filesystem::path folder;
        QString name;       // "Multiplexer Output 291126 220432"
        QString when;       // "29 Nov 2026 22:04", from the name
        quint64 bytes = 0;  // what deleting it frees
        bool latest = false;
        bool inUse = false; // the build Apply to Game last switched the game to (not switched back)
        bool hasReport = false;
    };
    fo4mx::output::Location outputLocation() const;
    // Where Multiplexer DiagHelpers goes: the output folder for packages; for an export straight into the mod
    // manager, the output folder set for packages when it is one, else the game folder's "Multiplexer Output".
    std::filesystem::path diagHelpersRoot() const;
    // The latest finished export folder (its package root), also before a scan; empty when there is none.
    std::filesystem::path latestExportFolder() const;
    // Where the saves are, for the backup before Apply to Game and Switch Back (the scanned install, else read).
    std::optional<fo4mx::ResolvedInstall> currentInstall() const;
    // The Load Monitor DLLs the scanned mods install (empty before a scan), and the folders its logs can be in.
    std::vector<fo4mx::diagnostics::InstalledLoadMonitor> installedLoadMonitors() const;
    std::vector<std::filesystem::path> loadMonitorFolders() const;
    // The Load Monitor's load times, and the note when the latest build made loading clearly slower.
    std::vector<fo4mx::loadmon::LoadTime> loadMonitorLoadTimes() const;
    std::string slowerBuildNote() const;
    // What to look at in the scanned load order (engine/Recommendations), worked out once per analysis.
    // Empty while busy or before a scan.
    const std::vector<fo4mx::Recommendation>& recommendations() const;
    // Plugins none of whose records reach the game, and what needs them (engine/RedundantPlugins); as above.
    const std::vector<fo4mx::RedundantPlugin>& redundantPlugins() const;
    // Switches plugins off in the load order the game reads (engine/PluginSwitch): the newest saves and the file
    // are backed up first, and they are kept switched off, so no later build reads them again. Remembered, so
    // they can be switched back on. False with `message` when nothing was changed.
    bool switchPluginsOff(const QStringList& names, QString* message);
    bool switchPluginsBackOn(const QStringList& names, QString* message);
    // The ones switched off that way and still off.
    QStringList pluginsSwitchedOff() const;
    // Where this install keeps its saves (a Mod Organizer 2 profile can have its own), and the newest one there.
    std::filesystem::path savesFolder() const;
    std::filesystem::path newestSave() const;
    // What switching them off means for the newest save (empty: no save, or it cannot be read).
    QString newestSaveNote(const QStringList& names) const;
    std::vector<BuildFolder> builds() const;
    // How many of the newest builds "Delete older builds" keeps (saved at once; at least 1).
    int keepBuilds() const;
    void setKeepBuilds(int keep);
    // The builds beyond the newest `keep` that would be deleted (never the latest or the one in use).
    std::vector<BuildFolder> olderBuilds(int keep) const;
    // Deletes them, and unfinished exports left by a failed run, as a task.
    void deleteOlderBuilds(int keep);

    // What this app keeps on disk, for Settings → Storage.
    struct StorageItem {
        QString name;
        std::filesystem::path path; // the file or folder (opened by Open Folder)
        quint64 bytes = 0;
        QString note; // "2 builds", "1.8 GB unused: Compact frees it"
    };
    std::vector<StorageItem> storage() const;
    // Compacts the build cache (a task: it closes the cache, rewrites it and opens it again).
    void compactCache();

    QStringList excludedPlugins() const;
    // Plugins an earlier build compiled that stay switched off (InstallConfig::keepSwitchedOff), saved at once.
    QStringList keepSwitchedOff() const;
    void setKeepSwitchedOff(const QString& plugin, bool off);
    void setExcluded(const QString& plugin, bool excluded);
    // Master Redirection: plugins kept as they are (never redirected). Saved at once.
    QStringList notRedirected() const;
    void setRedirect(const QString& plugin, bool allowed);
    // Which plugins are compiled (Compilation page): every eligible one not excluded, or only the chosen
    // ones (opt-in). Like exclusions these are saved at once and applied to the current analysis.
    void setExcludedMany(const QStringList& plugins, bool excluded);
    bool onlySelected() const { return config_.analysis.onlySelected; }
    QStringList chosenPlugins() const;
    void setOnlySelected(bool on);
    void setChosen(const QStringList& plugins, bool chosen);
    void applySelection();
    void saveResolution(const QString& originPlugin, quint32 objectId, const QString& winnerPlugin);
    void clearResolution(const QString& originPlugin, quint32 objectId);
    // The same for many records at once (one transaction): `records` holds (origin plugin, object ID).
    void saveResolutions(const QVector<QPair<QString, quint32>>& records, const QString& winnerPlugin);
    void clearResolutions(const QVector<QPair<QString, quint32>>& records);
    // The compatibility patch plan: the user's choice for one change (action -1: back to the default,
    // 0: carry forward, 1: keep the winner's value). Saved next to the database. False while a task runs or
    // before Analyse.
    bool setPlanDecision(const QString& originPlugin, quint32 objectId, const QString& changeId, int action);
    // Accepts the automatic choice for the changes that wait (one record, or every record with
    // originPlugin empty): they keep the winner's values, as compiling does, and stop waiting. Returns how many
    // changes were decided, or -1 when it cannot run now (a task is running, or Analyse has not run).
    int acceptAutomatic(const QString& originPlugin = {}, quint32 objectId = 0);
    // The user's choices as Multiplexer_Decisions.json (engine/Decisions.hpp). Empty on success, else why not.
    QString exportDecisions(const QString& file);
    // What the start-up check of the results database did (a damaged file set aside and made anew): shown once.
    QString takeDatabaseNotice();
    // Applies a decisions file; `summary` says what changed. Empty on success, else why not.
    QString importDecisions(const QString& file, bool replace, QString* summary);

    // Apply to Game, in two steps: what it will do (nothing changes yet), then doing it.
    struct ApplyPreview {
        bool ready = false;         // false: switching over must wait (see summary)
        QString summary;            // the planned changes and the checks, in plain language
        bool offerGhosting = false; // plugins that may be ghosted (manual install, or not deployed by Vortex)
        int ghostable = 0;
        int ghostRefused = 0;
        QString ghostDetails;       // which plugins cannot be ghosted, and why
        // Vortex and Mod Organizer 2
        bool vortex = false;
        bool mo2 = false;
        bool managerRunning = false; // Vortex.exe / ModOrganizer.exe is running
        QString outputMod;           // MO2: the output folder is this mod in MO2's mods folder
        bool outputModEnabled = false;
        QString ownership;           // MO2: which mods provide the compiled plugins
        QString directMod;           // exported straight into the mod manager: the mod it is (no zip)
        bool outputsDeployed = false; // the game sees this build's output plugins (Vortex: deployed)
        bool zipAvailable = false;  // this export wrote Multiplexer Output.zip
        QString zipPath;
        QString downloadsFolder;    // Vortex: from Settings; MO2: from ModOrganizer.ini; empty when not set
        QString downloadsProblem;   // why it cannot be used (empty: usable)
        QString downloadsNote;
        bool zipInDownloads = false; // a file of the same name is already there
        bool diagHelpersAvailable = false; // this export prepared the Multiplexer DiagHelpers zip
        QString diagHelpersZipPath;
        bool diagHelpersInDownloads = false; // an older copy is there (it is replaced, backed up)
        // The newest saves, copied before the load order is switched (engine/SaveBackup.hpp).
        bool offerSaveBackup = false; // the load order is switched and there are saves not yet backed up
        QString saveBackup;           // what would be copied where, or why nothing is
        QString rebuildWarning;       // Pre-Check recommends a rebuild (the changes); empty when the build fits
    };
    struct ApplyChoice {
        bool ghost = false;
        bool copyZip = false;
        bool replaceZip = false; // the archive is already in the downloads folder: replace it (else keep both)
        bool enableOutputMod = false; // MO2: enable the output mod in the profile
        bool copyDiagHelpers = false;    // also copy the Multiplexer DiagHelpers zip to the downloads folder
        bool backupSaves = true;      // copy the newest saves first when the load order is switched
    };
    bool previewApply(ApplyPreview* preview, QString* message);
    bool applyToProfile(const ApplyChoice& choice, QString* message);
    // Switch back: undo the last Apply to Game from its backups (recorded in the folder holding the exports).
    bool canSwitchBack() const;
    // The build the test steps are for: the newest one exported. A newer one starts them over.
    void syncTestBuild();
    // Whether that build was applied to the game (after it was compiled) and not switched back.
    bool appliedTestBuild() const;
    bool previewSwitchBack(QString* text, QString* message);
    bool switchBack(QString* message);

    // Last task's outcome, for the status bar.
    QString lastMessage() const { return lastMessage_; }

public slots:
    void runScan();
    void runAnalyse();
    void runCompile();
    void runExport();
    // Compares the mod space with the last build (no full scan).
    void runCheck();
    // Update Build: scan, analyse, compile and export in one go, reusing cached work and keeping the previous
    // build's FormIDs (saves keep working). Asks which plugins to read (pluginChoice) first.
    void updateBuild();
    // One click for mods added day after day: an Update Build (with its usual questions), then, when it
    // finishes, Apply to Game's review. Stops wherever a question is answered with Cancel or the build stops.
    void updateAndApply();
    // Full Rebuild: the same from scratch (no cached work, FormIDs assigned anew), after a confirmation that
    // saves made with the current build may not load. Asks which plugins to read too.
    void fullRebuild();
    // Update Build without questions, with the plugin sources as configured (the screenshot run).
    void runUpdateBuild();
    // Decodes every record of the supported types and reports layouts that look wrong.
    void runDefinitionCheck();
    // Previs and precombine check (Diagnostics), as a task named "Check Cells".
    void runWorldCheck();
    // On startup: check for changes when a previous build exists.
    void checkOnStartup();
    // Watches plugins.txt, the mod list and the mods and Data folders while the app is open: a few seconds
    // after one changes, the changes check runs again quietly ("Auto check": no summary card), so the
    // Dashboard says a rebuild is needed without a restart. Only once a build exists.
    void watchInstall();
    void cancel();

signals:
    void busyChanged(bool busy);
    // The mods or load order changed since the last Pre-Check (true), or a check has run since (false).
    void preCheckSuggested(bool suggested);
    void taskStarted(const QString& task);
    void stageStarted(const QString& stage);
    void progressChanged(qint64 done, qint64 total, const QString& detail);
    // Just before taskFinished (whose handlers can open questions): how long the task ran, for the alert.
    void taskEnding(const QString& task, bool ok, const QString& message, qint64 elapsedMs);
    void taskFinished(const QString& task, bool ok, const QString& message);
    // An Update and Apply's build finished: Apply to Game is next (the Compilation page opens its review).
    void applyRequested();
    // The Dashboard's Review for plugins allowed back: the Compilation page opens its list.
    void allowedBackReviewRequested();
    // The test steps want the Last Session Summary: the Diagnostics page opens it.
    void lastSessionRequested();
    // The Dashboard's reminders: the Compilation page opens the test steps, Diagnostics the crash search.
    void testStepsRequested();
    void buildHistoryRequested();
    void crashSearchRequested();
    void dataChanged();
    void logMessage(int level, const QString& text);
    // The settings state was loaded, saved or reset: pages show it again.
    void settingsChanged();
    // Whether the settings state has changes that are not saved yet.
    void unsavedSettingsChanged(bool unsaved);

private:
    void checkDatabase();
    QString databaseNotice_;
    std::filesystem::path switchBackDirectory() const;
    void runTask(const QString& name, std::function<QString(fo4mx::ProgressSink&)> work);
    QElapsedTimer taskClock_;
    void runBuild(bool full);
    // Plugins allowed back that are not installed any more (after a scan or build) leave the list.
    void dropUninstalledAllowedBack();
    bool applyAfterBuild_ = false; // Update and Apply: open Apply to Game when the build finishes
    // Why a compilation stopped, and where its reports went.
    std::string stoppedMessage() const;
    // The plugin choice for a build, asked if so set: false when cancelled. May turn an Update Build into a
    // Full Rebuild (*full) when the user takes that advice.
    bool choosePluginSources(bool* full, const fo4mx::Pipeline::BuildPreview* preview);
    // The Full Rebuild confirmation, naming the newest save and offering to back the saves up first.
    bool confirmFullRebuild(const fo4mx::Pipeline::BuildPreview* preview);
    // What the build would read and the newest save (Pipeline::previewBuild); none when it cannot be worked out.
    std::optional<fo4mx::Pipeline::BuildPreview> previewBuild();
    void ensurePipeline(bool fresh);
    bool memoryAllows(const QString& what);
    // Free disk space for a build (results, cache) and an export (a new export folder): asks when short.
    bool diskAllows(const QString& what, bool build, bool exporting);

    // The pipeline's configuration from the settings state. The results database is the saved one:
    // a path typed on the Settings page takes effect when saved.
    fo4mx::PipelineConfig pipelineConfig() const;
    void setUnsaved(bool unsaved);

    fo4mx::PipelineConfig config_;
    mutable std::map<std::string, quint64> buildBytes_; // finished builds never change: sized once
    mutable std::vector<fo4mx::Recommendation> recommendations_;
    mutable const void* recommendationsFor_ = nullptr; // the conflict report they were worked out from
    mutable std::vector<fo4mx::RedundantPlugin> redundant_;
    mutable size_t recommendationsGroups_ = 0;
    mutable bool computedRecommendations_ = false;
    std::filesystem::path activeDatabase_; // the saved results database (what readDb() opens)
    bool unsaved_ = false;
    std::unique_ptr<fo4mx::Pipeline> pipeline_;
    std::unique_ptr<QtProgress> progress_;
    QThread* worker_ = nullptr;
    bool busy_ = false;
    QFileSystemWatcher* watcher_ = nullptr;
    QTimer* watchDelay_ = nullptr;
    bool watchPending_ = false; // a change came in while a task ran
    void watchedChange(const QString& path);
    void autoCheck();
    void changesSettled(); // a watched file changed and the writes have settled
    QElapsedTimer ownWrites_; // noteOwnWrites
    // outputLocation before a scan, for the install and output folder it was worked out for (reading the install
    // can mean reading Vortex's deployment manifest, too slow for every button refresh).
    struct CachedLocation {
        fo4mx::InstallConfig install;
        std::filesystem::path outputDirectory;
        bool intoModManager = false;
        fo4mx::output::Location location;
    };
    mutable std::optional<CachedLocation> cachedLocation_;
    // The newest save as last read, for newestSaveNote (asked again at every tick in Switch Off).
    struct ReadSave {
        std::filesystem::path file;
        std::filesystem::file_time_type modified;
        fo4mx::diagnostics::SaveGameInfo save;
    };
    mutable std::optional<ReadSave> readSave_;
    bool hasBuild() const;
    QString lastMessage_;
    QString appBuild_;
    QString connectionName_ = "fo4mx-ui";
    std::shared_ptr<void> logSink_;
};

} // namespace gui
