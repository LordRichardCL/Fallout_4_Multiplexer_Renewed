#pragma once

#include <functional>

#include "pages/Page.hpp"

#include "diagnostics/RecorderLog.hpp"

#include "engine/SupportBundle.hpp"

#include <optional>

class QLabel;
class QTreeWidget;
class QGridLayout;
class QResizeEvent;

class QDialog;
class QVBoxLayout;
class QHBoxLayout;

namespace gui {

// Reads a Diagnostic Recorder session (MultiplexerDiagnosticRecorder.dll) and shows what it
// recognises: likely causes, the evidence in the log, and what to check.
class CollapsibleSection;

class DiagnosticsPage : public Page {
    Q_OBJECT
public:
    explicit DiagnosticsPage(AppController* app, QWidget* parent = nullptr);
    void refresh() override;
    // The tool cards' columns for a page this wide: 3, 2 or 1 (so their text and buttons stay whole).
    static int toolColumnsFor(int width);
    int toolColumns() const { return toolColumns_; }
    // What the support bundle would hold now.
    fo4mx::SupportBundleInputs supportBundleInputs();
    // Follows the game: seen running, then closed for 30 s, the test steps count it as played and the Last Session
    // Summary is offered. True when it was offered.
    bool followGame(bool running, qint64 now);

protected:
    void resizeEvent(QResizeEvent* e) override;
    // The Load Monitor's log read in plain words (empty: the newest one); with a crash ending, the crash log
    // written at the same time is read too.
    void readLoadMonitorLog(QString file);
    void showLastSession();
    void showCrashSearch();
    QString lastSessionText(bool record = true) const;
    // Two sessions side by side ("A\nB"; empty: choose them).
    void compareLoadMonitorSessions(QString pair);
    // After the game closes: a new log that ends in a hang or a crash is offered for reading.
    void checkForEndedSession();

private:
    void layoutTools(int width);
    struct ToolGroup {
        QGridLayout* grid = nullptr;
        std::vector<QWidget*> cards;
    };
    ToolGroup mainTools_, moreTools_; // the usual tools, and the checks for one kind of problem
    CollapsibleSection* optionalTools_ = nullptr;
    std::vector<QWidget*> optionalCards_; // its three cards: Load Monitor, xEdit, Diagnostic Recorder
    int toolColumns_ = 0;
    void open(const QString& file);
    // Buffout 4 crash log read against the latest build (empty: the newest one, else ask).
    void readCrashLog(QString file);
    bool crashReading(const QString& file, QString* text) const;
    void showCrashReading(const QString& file, const QString& text);
    void showReading(const QString& title, const QString& file, const QString& text, const QString& filter,
                     const std::function<void(const QString&)>& again,
                     const std::function<QString(QWidget*)>& pickAnother = {},
                     const std::function<void(QDialog*, QVBoxLayout*, QHBoxLayout*)>& decorate = {});
    void readPapyrusLog(QString file);
    bool papyrusReading(const QString& file, QString* text) const;
    // Startup popups and MCM menus of the latest build, from a Papyrus log, MCM.log and the load order the game
    // had (f4se.log's plugin list, else the scanned one).
    void checkStartup(QString file);
    QString startupReading(const QString& papyrusFile) const;
    QString saveCheckReading(const QString& file) const;
    // Previs and precombine check of the load order: the findings in a filterable table.
    void showWorldCheck();
    // The Pointer Handle Limit Fix: installed or not, and its log (applied, handles in use).
    void readHandles(QString file);
    QString handlesReading(const QString& file) const;
    // "A mod doesn't seem to work": the later plugins that overwrite a plugin's changes (conflict analysis).
    void checkOverwritten(QString plugin);
    QString overwrittenReading(const QString& plugin) const;
    QString pickPlugin(QWidget* parent) const;
    QString lastChecked_;
    void checkSaveGame(QString file);
    QLabel* noLog_ = nullptr; // shown until a recorder log is opened
    // One zip with what it takes to look into a problem (Support Bundle…).
    void makeSupportBundle();
    std::filesystem::path packageRoot() const;

    void showInstallStatus();
    // The Load Monitor: its newest log read in plain words, its install status, and its package.
    QString pickLoadMonitorSessions(QWidget* parent) const;
    void showLoadMonitorStatus();
    void prepareLoadMonitor();
    void removeOldLoadMonitors();
    QLabel* loadMonitor_ = nullptr;
    // xEdit as a second check: which copy is found and how it starts, starting it, and its Check for Errors
    // messages read with the mod behind every output record.
    void showXEditStatus();
    void startXEdit();
    void readXEditLog(QString file);
    QString xEditReading(const QString& file) const;
    QLabel* xEdit_ = nullptr;
    std::vector<std::filesystem::path> monitorFolders_; // cached for the check after the game closes
    int monitorPolls_ = 0;
    std::filesystem::path seenLog_;
    std::filesystem::file_time_type seenTime_{}, changedTime_{};
    qint64 changedAt_ = 0; // ms since epoch of the last change seen
    bool offeredSeen_ = true; // the log found at start is not offered
    bool gameRunning_ = false; // Fallout4.exe seen running since the last summary offer
    qint64 gameClosedAt_ = 0;  // when it was first seen closed after running (0: not)

    QLabel* install_;
    QLabel* summary_;
    QTreeWidget* findings_;
    QString file_;
    fo4mx::diagnostics::RecorderSession session_;
    std::vector<fo4mx::diagnostics::Finding> results_;
    std::optional<fo4mx::diagnostics::PackageContext> package_;
};

} // namespace gui
