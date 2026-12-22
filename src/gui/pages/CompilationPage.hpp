#pragma once

#include "engine/MovedCells.hpp"

#include "pages/Page.hpp"

class QScrollArea;
class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QPlainTextEdit;
class QPushButton;
class QAction;
class QSpinBox;
class QTableView;
class QTreeView;
class QModelIndex;
class QTabWidget;
class QTextBrowser;

namespace gui {

class SqlModel;
class GroupedSqlModel;
class StageIndicator;
class CollapsibleSection;
class SegmentedControl;

// Multiplexer Compilation System: options, pipeline, generated output.
class CompilationPage : public Page {
    Q_OBJECT
public:
    // The guided choice after a build stopped on FormID Stability: what saves would lose and why, and what to do.
    void reviewFormIdStability(const QString& finding);
    // Every build made with the app (build history), newest first.
    void showBuildHistory();
    void showTestSteps();
    // The newest exported build: the one the test steps are for (a newer one starts them over). Its time, or 0.
    qint64 syncTestBuild();
    explicit CompilationPage(AppController* app, QWidget* parent = nullptr);
    void refresh() override;

private:
    // The options shown come from the shared settings state (AppController::config()), and each change
    // is written back to it at once, so nothing is lost when another page is shown.
    void loadOptions();
    void updateStrategyNote();
    void updateInstallNote();
    void storeOptions();
    void updateButtons();
    // Ready to Test? and Apply to Game on the last export before this session scanned: they need the load order,
    // so the user is asked to Scan, and the button's action continues when the scan finishes.
    bool needsScanFirst(QPushButton* action, const QString& what);
    QPushButton* afterScan_ = nullptr;
    void showTrace(const QModelIndex& index);
    // Presets set the switches of "When mods change the same thing" and "Patch" (never the output count,
    // folder, name or allocation); the selector shows Custom when the switches match neither.
    void applyPreset(const QString& name);
    void updatePresetState();
    void updateSummaries();
    void fillResults();
    // After a compile stopped because plugins the last build compiled would return: ask which may.
    void reviewReturning();
    // The plugins allowed back into the load order, with the records saves made with the build in use lose for
    // each; unticking one stops allowing it.
    void reviewAllowedBack();
    std::filesystem::path historyFile() const;

    QSpinBox* outputs_;
    QCheckBox* autoOutputs_ = nullptr;
    QLineEdit* prefix_;
    QComboBox* strategy_;
    QLabel* strategyNote_ = nullptr;
    QLabel* outputsNote_ = nullptr;
    QLabel* installNote_ = nullptr;
    QPlainTextEdit* rules_;
    QCheckBox* merge_;
    QCheckBox* light_;
    QSpinBox* lightHeadroom_ = nullptr;
    QWidget* lightRoomRow_ = nullptr; // "Room to grow", shown while light outputs are on
    QCheckBox* translatePrevis_;
    QCheckBox* mergeCellConfig_;
    QCheckBox* mergeWholeTypes_ = nullptr;
    QCheckBox* applyPlan_;
    QCheckBox* brokenAsNull_;
    QCheckBox* masterPlaceholders_;
    QCheckBox* redirectMasters_ = nullptr;
    // What each "Compile more plugins" switch changes on this load order (last analysis).
    QLabel* questsImpact_ = nullptr;
    QLabel* placeholdersImpact_ = nullptr;
    QLabel* redirectImpact_ = nullptr;
    void updateImpact();
    QCheckBox* newQuestsNpcs_;
    QCheckBox* movePrecombined_;
    QAction* movedCells_ = nullptr;
    std::vector<fo4mx::MovedCell> movedCellList() const; // of the latest export
    QLabel* precombinedImpact_ = nullptr;
    class PluginSelection* selection_ = nullptr;
    QCheckBox* patch_;
    QCheckBox* patchOnly_;
    QLineEdit* outputDir_;
    QComboBox* exportMode_ = nullptr; // the package with its zip, or straight into the mod manager
    QPushButton* compile_;
    QPushButton* export_;
    QPushButton* ready_ = nullptr;
    QPushButton* testSteps_ = nullptr;
    QAction* allowedBack_ = nullptr; // these three are in the More menu
    QAction* history_ = nullptr;
    QPushButton* apply_;
    QPushButton* switchBack_ = nullptr;
    QAction* openFolder_ = nullptr;
    StageIndicator* stages_;
    QLabel* summary_;
    QTabWidget* tabs_;
    // The page's own tabs: Build (options, progress, last build) and Output Details (every output plugin,
    // generated record, FormID mapping and asset, with the trace), each with the full width.
    QTabWidget* pageTabs_ = nullptr;
    SqlModel* outputsModel_;
    GroupedSqlModel* recordsModel_;
    GroupedSqlModel* mappingsModel_;
    QTableView* outputsView_;
    QTreeView* recordsView_;
    QTreeView* mappingsView_;
    QTreeView* assetsView_;
    GroupedSqlModel* assetsModel_;
    QTextBrowser* trace_;
    SegmentedControl* presets_ = nullptr;
    CollapsibleSection* patchSection_ = nullptr;
    CollapsibleSection* advancedSection_ = nullptr;
    QLabel* prefixDescription_ = nullptr;
    QLabel* planPending_ = nullptr;
    QWidget* stageCard_ = nullptr;
    QLabel* lastBuild_ = nullptr;
    QLabel* buildPill_ = nullptr;
    QLabel* compiledN_ = nullptr;
    QLabel* outputsN_ = nullptr;
    QLabel* recordsN_ = nullptr;
    QWidget* outputsList_ = nullptr;
    // Holds outputsList_: as tall as every row where the window has room, scrolling where it has not.
    QScrollArea* outputsScroll_ = nullptr;
    QLabel* errorsN_ = nullptr;
    QLabel* warningsN_ = nullptr;
    QLabel* keptN_ = nullptr;
    QLabel* pipe_ = nullptr;
    QLabel* rebuildWarning_ = nullptr; // Pre-Check recommends a rebuild of the build Apply would use
    bool loading_ = false; // loadOptions() is setting the controls: no write-back
};

} // namespace gui
