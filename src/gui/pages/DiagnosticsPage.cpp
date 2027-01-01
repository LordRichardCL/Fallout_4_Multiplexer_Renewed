#include "pages/DiagnosticsPage.hpp"
#include "widgets/MovedCellsDialog.hpp"
#include "widgets/FlowLayout.hpp"

#include "diagnostics/RecorderPackage.hpp"
#include "diagnostics/DumpDiver.hpp"
#include "diagnostics/HandleLimit.hpp"
#include "diagnostics/CrashBisect.hpp"
#include "TestSessionState.hpp"
#include "diagnostics/LastSession.hpp"
#include "diagnostics/LoadMonitorLog.hpp"
#include "diagnostics/CrashLog.hpp"
#include <functional>
#include "diagnostics/PapyrusLog.hpp"
#include "diagnostics/SaveGame.hpp"
#include "diagnostics/StartupCheck.hpp"
#include <QStandardPaths>
#include <QSettings>
#include <QDate>
#include "engine/BuildHistory.hpp"
#include "vfs/VirtualFileSystem.hpp"
#include "engine/SupportBundle.hpp"
#include "engine/SaveBackup.hpp"
#include "engine/OverwrittenChanges.hpp"
#include <QComboBox>
#include <QDialogButtonBox>
#include "engine/BuildComparison.hpp"
#include "engine/CompilationEngine.hpp"
#include "util/Platform.hpp"
#include "util/Text.hpp"
#include <QApplication>
#include <QDialog>
#include <QDateTime>
#include <QTimer>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QPlainTextEdit>
#include <set>

#include "Format.hpp"
#include "Theme.hpp"
#include <QGridLayout>
#include <QResizeEvent>
#include <QScrollArea>
#include <QStyle>
#include "widgets/LoadTimeline.hpp"
#include "widgets/Widgets.hpp"

#include "engine/Exporter.hpp"
#include "engine/OutputRuns.hpp"
#include "util/Platform.hpp"

#include <QDesktopServices>
#include <QFile>
#include <QFileDialog>
#include <QProcess>

#include <spdlog/spdlog.h>
#include <QHeaderView>
#include <QLabel>
#include <QMessageBox>
#include <QPushButton>
#include <QTreeWidget>
#include <QCheckBox>
#include <QClipboard>
#include <QLineEdit>
#include <QTableWidget>
#include <QTabWidget>
#include <QRegularExpression>
#include <QTextBrowser>
#include <QUrl>
#include <QVBoxLayout>

namespace gui {

namespace dg = fo4mx::diagnostics;

namespace {

// "How to check" with its help badge, at the size of the text around it (a section title is larger).
QWidget* makeHelpLink(const QString& text, const QString& help)
{
    auto* w = makeSectionTitle(text, help);
    if (auto* title = w->findChild<QLabel*>("SectionTitle")) {
        title->setObjectName("HelpLink");
        title->setText("<b>" + text.toHtmlEscaped() + "</b>");
    }
    // As tall as the buttons beside it, so its text lines up with theirs.
    w->setMinimumHeight(QPushButton("X").sizeHint().height());
    return w;
}

} // namespace

int DiagnosticsPage::toolColumnsFor(int width)
{
    return width >= 1080 ? 3 : width >= 720 ? 2 : 1;
}

void DiagnosticsPage::layoutTools(int width)
{
    const int columns = toolColumnsFor(width);
    const bool changed = columns != toolColumns_;
    toolColumns_ = columns;
    const int scrollBar = style()->pixelMetric(QStyle::PM_ScrollBarExtent);
    for (auto* group : {&mainTools_, &moreTools_}) {
        if (!group->grid)
            continue;
        if (changed) {
            for (auto* card : group->cards)
                group->grid->removeWidget(card);
            for (int c = 0; c < 3; ++c)
                group->grid->setColumnStretch(c, c < columns ? 1 : 0);
            for (size_t i = 0; i < group->cards.size(); ++i)
                group->grid->addWidget(group->cards[i], static_cast<int>(i) / columns, static_cast<int>(i) % columns);
        }
        // Each card at least as tall as its wrapped text and button need at the width it gets: the grid's own
        // minimum is a guess at the text's width, too short when the font is wider (the button was squeezed).
        // The width is worked out from the page's (less the margins around it and a scroll bar), so it is never
        // more than the card gets, and the height never less than it needs.
        const int margins = 56 + (group == &moreTools_ ? 36 : 0); // the section's own margins and frame
        const int column = (width - margins - scrollBar - group->grid->horizontalSpacing() * (columns - 1)) / columns;
        for (auto* card : group->cards)
            if (card->layout())
                card->setMinimumHeight(column > 0 ? std::max(card->layout()->totalHeightForWidth(column), 0) : 0);
    }
    // The optional tools' cards the same: one column inside their section.
    const int one = width - 56 - 36 - scrollBar;
    for (auto* card : optionalCards_)
        card->setMinimumHeight(one > 0 ? std::max(card->layout()->totalHeightForWidth(one), 0) : 0);
}

void DiagnosticsPage::resizeEvent(QResizeEvent* e)
{
    Page::resizeEvent(e);
    layoutTools(width());
}

DiagnosticsPage::DiagnosticsPage(AppController* app, QWidget* parent) : Page(app, parent)
{
    // In a scroll area: in a small window every card keeps the height its text and buttons need.
    auto* outer = new QVBoxLayout(this);
    outer->setContentsMargins(0, 0, 0, 0);
    auto* scroll = new QScrollArea(this);
    scroll->setObjectName("diagnosticsScroll");
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    outer->addWidget(scroll);
    auto* body = new QWidget;
    scroll->setWidget(body);
    auto* l = new QVBoxLayout(body);
    l->setContentsMargins(28, 24, 28, 18);
    l->setSpacing(10);
    auto* newest = makeButton("Open Newest Log", "Primary", "diagnostics");
    auto* openBtn = makeButton("Open Log…", nullptr, "folder");
    auto* folder = makeButton("Log Folder", nullptr, "folder");
    folder->setToolTip("Open the folder the Diagnostic Recorder writes its logs to");
    folder->setAccessibleName("Open Log Folder");
    auto* save = makeButton("Save Report…", nullptr, "export");
    auto* check = makeButton("Check Installation", nullptr, "check");
    auto* bundle = makeButton("Support Bundle…", nullptr, "export");
    bundle->setToolTip("One zip with what it takes to look into a problem: the latest build's reports and records, "
                       "this app's logs, your load order, the newest crash log with its reading, the newest recorder "
                       "log and the settings. No mod files; your home folder and user name are taken out.");
    auto* saveCheck = makeButton("Check a Save…", nullptr, "validation");
    saveCheck->setToolTip("Compares the plugins a save was made with against your load order, or the load order "
                          "after the build you just compiled: says whether the save would lose anything.");
    auto* papyrus = makeButton("Read Papyrus Log", nullptr, "warning");
    papyrus->setToolTip("Reads Papyrus.0.log with your current load order and names the original mod behind every "
                        "compiled record it mentions, with its most frequent errors.");
    auto* startup = makeButton("Check Startup", nullptr, "check");
    startup->setToolTip("Reads Papyrus.0.log and MCM.log against the latest build: which start-up quests it compiled "
                        "started or could not, popups that found no message, and the MCM menus whose required plugin "
                        "now names an output. Also writes a console batch to the game folder that asks the game "
                        "which of those quests are running, and reads its answer.");
    auto* overwritten = makeButton("Check a Mod…", nullptr, "conflicts");
    overwritten->setToolTip("Pick a plugin: lists the later plugins whose versions of its records leave out its "
                            "changes (and its patches' changes), with what to do about it. Uses the conflict "
                            "analysis of the last scan.");
    auto* handles = makeButton("Reference Handles", nullptr, "check");
    handles->setToolTip("Reads FalloutHandleCapRaise.log (the Pointer Handle Limit Fix): whether the game's pool of "
                        "reference handles was raised, and how many were in use while you played.");
    auto* cells = makeButton("Check Cells", nullptr, "check");
    cells->setToolTip("Reads your whole load order (with or without a build) for what can crash a cell or break it: "
                      "deleted references and navmeshes, precombined meshes and previs files that are not installed, "
                      "previs files read with another plugin's master list (objects vanish or pop in), and precombines "
                      "made stale by a later plugin (objects float or double up).");
    auto* loadLog = makeButton("Read Load Monitor Log", nullptr, "diagnostics");
    loadLog->setObjectName("readLoadMonitorLog");
    loadLog->setToolTip("Reads the newest MultiplexerLoadMonitor.log: how the session ended, the stages with their "
                        "times, the longest silences with what the threads were doing, memory warnings, and the mods "
                        "behind the output plugins it names.");
    auto* crash = makeButton("Read Crash Log", nullptr, "warning");
    crash->setToolTip("Read the newest Buffout 4 crash log (Documents\\My Games\\Fallout4\\F4SE\\Crash-*.log) and "
                      "name the original mod behind every output plugin FormID it mentions. With Dump Diver installed, its "
                      "report of the same crash is read too (or open one on its own): it names a mod's DLL creating a "
                      "Direct3D device at the time.");
    l->addWidget(makePageHeader("Diagnostics",
                                "Something went wrong in the game? Find the mod behind it, or check a save first.",
                                {}, "diagnostics"));

    // The tools, each with the situation it is for: the usual ones first, the checks for one kind of problem in
    // a section, and the optional programs in another. Laid out in 3, 2 or 1 columns by the page's width.
    auto addTool = [](ToolGroup& group, const QString& icon, const QColor& accent, const QString& title,
                      const QString& when, QPushButton* button) {
        auto* f = new QFrame;
        f->setObjectName("Card");
        f->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Minimum);
        auto* v = new QVBoxLayout(f);
        v->setContentsMargins(14, 12, 14, 12);
        v->setSpacing(6);
        auto* head = new QHBoxLayout;
        auto* ic = new QLabel;
        ic->setPixmap(linePixmap(icon, accent, 18));
        head->addWidget(ic);
        auto* t = new QLabel("<b>" + title + "</b>");
        head->addWidget(t, 1);
        v->addLayout(head);
        auto* d = new QLabel(when);
        d->setWordWrap(true);
        d->setObjectName("OptionDescription");
        d->setAlignment(Qt::AlignLeft | Qt::AlignTop);
        v->addWidget(d, 1);
        button->setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Fixed);
        v->addWidget(button, 0, Qt::AlignLeft);
        group.cards.push_back(f);
    };
    for (auto* g : {&mainTools_, &moreTools_}) {
        g->grid = new QGridLayout;
        g->grid->setSpacing(12);
    }
    auto* last = makeButton("Last Session Summary", nullptr, "diagnostics");
    last->setObjectName("lastSessionSummary");
    last->setToolTip("Reads every log the last game session left (crash log, Papyrus log, f4se.log, and the Load "
                     "Monitor, Diagnostic Recorder and Dump Diver logs when those are installed) and lists what "
                     "they point at, with the button that reads each in full.");
    addTool(mainTools_, "diagnostics", theme::kBlue, "After a test session",
            "Start here: what the last session's logs point at, all in one page: how it ended, plugins F4SE did not "
            "load, scripts filling the Papyrus log, refused saves.",
            last);
    connect(last, &QPushButton::clicked, this, [this] { showLastSession(); });
    connect(app_, &AppController::crashSearchRequested, this, [this] {
        emit navigate("Diagnostics");
        showCrashSearch();
    });
    connect(app_, &AppController::lastSessionRequested, this, [this] {
        emit navigate("Diagnostics");
        showLastSession();
    });
    addTool(mainTools_, "warning", theme::kRed, "The game crashed",
            "Reads the newest Buffout 4 crash log and names the original mod behind every compiled record in it.",
            crash);
    auto* bisect = makeButton("Crash Search…", nullptr, "conflicts");
    bisect->setObjectName("crashSearch");
    bisect->setToolTip("Finds the plugin behind a crash that keeps happening, by halves: each test session switches "
                       "off half of the plugins still suspected (to start with, those the latest build brought in "
                       "or changed). About five sessions find one plugin among thirty.");
    addTool(mainTools_, "conflicts", theme::kRed, "The same crash keeps happening",
            "Narrows it down to one plugin over a few sessions: says which half to switch off next, and remembers "
            "the results.",
            bisect);
    connect(bisect, &QPushButton::clicked, this, [this] { showCrashSearch(); });
    addTool(mainTools_, "conflicts", theme::kYellow, "A mod doesn't seem to work",
            "Names the later plugins that overwrite its changes, so the game uses their version of its records.",
            overwritten);
    addTool(mainTools_, "validation", theme::kGreen, "Before loading a save",
            "Says whether a save would lose anything with your load order, or with the build you just compiled.",
            saveCheck);
    addTool(mainTools_, "export", theme::kBlue, "Asking for help",
            "One zip with the reports, logs and readings to send. No mod files; your user name is taken out.", bundle);

    addTool(moreTools_, "warning", theme::kYellow, "Scripts misbehave",
            "Lists the most frequent Papyrus script errors and the mods behind the records they name.", papyrus);
    addTool(moreTools_, "check", theme::kGreen, "Popups and menus",
            "Did the compiled mods' start-up quests run, and which MCM menus should appear? Checks the last session.",
            startup);
    addTool(moreTools_, "check", theme::kYellow, "Objects or NPCs don't appear",
            "The game holds at most 2,097,152 loaded references. Shows how many were in use, with the Pointer Handle "
            "Limit Fix that doubles it.",
            handles);
    addTool(moreTools_, "warning", theme::kRed, "A cell crashes or flickers",
            "Checks every cell: deleted references and navmeshes (a classic crash), missing precombined meshes and "
            "previs files, previs read with the wrong plugin's master list, precombines broken by a later mod. No "
            "build needed.",
            cells);
    addTool(moreTools_, "diagnostics", theme::kBlue, "Loading is slow or hangs",
            "Reads the Load Monitor's log: the stages, the longest silences and what the game was doing then, memory, "
            "and how long start-up and save loads took.",
            loadLog);
    l->addLayout(mainTools_.grid);
    // Opened or closed as you left it.
    auto section = [this, l](const char* name, const QString& icon, const QString& title, const QString& summary) {
        const QString key = QString("diagnostics/") + name + "Open";
        auto* s = new CollapsibleSection(icon, title, QSettings().value(key, false).toBool());
        s->setObjectName(name);
        s->setStyleSheet("CollapsibleSection { background: transparent; }");
        s->setSummary(summary);
        s->body()->setSpacing(10);
        connect(s, &CollapsibleSection::toggled, this, [this, key](bool open) {
            QSettings().setValue(key, open);
            layoutTools(width());
        });
        l->addWidget(s);
        return s;
    };
    section("moreChecks", "check", "Checks for one kind of problem",
            "scripts, popups and menus, missing objects, cells, slow loading")
        ->body()
        ->addLayout(moreTools_.grid);
    optionalTools_ = section("optionalTools", "diagnostics", "Optional tools", "");
    layoutTools(1200);

    // The Load Monitor: installed or not, and the 0.7 editions left behind. It is a mod of its own (Nexus): never packaged here.
    QVBoxLayout* lm = nullptr;
    auto* lmCard = makeSectionCard("diagnostics", "Load Monitor: watches loading, says where it stops", &lm);
    lm->setSpacing(8);
    loadMonitor_ = new QLabel;
    loadMonitor_->setObjectName("loadMonitorStatus");
    loadMonitor_->setWordWrap(true);
    loadMonitor_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    lm->addWidget(loadMonitor_);
    auto* lmButtons = new FlowLayout; // wraps in a small window
    auto* lmRead = makeButton("Read Log", nullptr, "diagnostics");
    auto* lmOld = makeButton("Remove Old Editions…", nullptr, "warning");
    lmOld->setObjectName("removeOldLoadMonitors");
    lmOld->setToolTip("Deletes the 0.7 editions (MultiplexerLoadMonitorMemory.dll and the others) the scanned mods "
                      "still install: one of them would run instead of this one.");
    auto* lmCompare = makeButton("Compare Sessions…", nullptr, "conflicts");
    lmCompare->setObjectName("compareLoadMonitorSessions");
    lmCompare->setToolTip("Two Load Monitor sessions side by side (by default the one before the newest, and the "
                          "newest): each stage's time and the change, the time to the main menu, new silences and "
                          "the slowest plugins.");
    auto* lmFolder = makeButton("Log Folder", nullptr, "folder");
    lmFolder->setAccessibleName("Open Load Monitor Log Folder");
    for (auto* b : {lmRead, lmCompare, lmOld, lmFolder})
        lmButtons->addWidget(b);
    lm->addLayout(lmButtons);
    optionalTools_->body()->addWidget(lmCard);
    connect(loadLog, &QPushButton::clicked, this, [this] { readLoadMonitorLog({}); });
    connect(lmRead, &QPushButton::clicked, this, [this] { readLoadMonitorLog({}); });
    connect(lmCompare, &QPushButton::clicked, this, [this] { compareLoadMonitorSessions({}); });
    // After the game closes: a session that ended in a hang or a crash is offered for reading.
    auto* poll = new QTimer(this);
    poll->setInterval(20000);
    connect(poll, &QTimer::timeout, this, [this] { checkForEndedSession(); });
    poll->start();
    QTimer::singleShot(0, this, [this] { checkForEndedSession(); });
    connect(lmOld, &QPushButton::clicked, this, [this] { removeOldLoadMonitors(); });
    connect(lmFolder, &QPushButton::clicked, this, [this] {
        const auto files = dg::findLoadMonitorFiles(app_->loadMonitorFolders());
        const auto folders = app_->loadMonitorFolders();
        const auto dir = !files.log.empty() ? files.log.parent_path()
                         : folders.empty() ? std::filesystem::path{}
                                           : folders.back();
        if (!dir.empty())
            QDesktopServices::openUrl(QUrl::fromLocalFile(toQString(dir)));
    });

    // xEdit: a second opinion on the build's plugins.
    QVBoxLayout* xe = nullptr;
    auto* xeCard = makeSectionCard("validation", "xEdit: a second check of the build", &xe);
    xe->setSpacing(8);
    xEdit_ = new QLabel;
    xEdit_->setObjectName("xEditStatus");
    xEdit_->setWordWrap(true);
    xEdit_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    xe->addWidget(xEdit_);
    auto* xeButtons = new FlowLayout;
    auto* xeStart = makeButton("Start xEdit", nullptr, "play");
    xeStart->setObjectName("startXEdit");
    xeStart->setToolTip("Starts xEdit (FO4Edit) the way your mod manager needs: through Mod Organizer 2 when you "
                        "use it, so xEdit sees the output mod.");
    auto* xeRead = makeButton("Read xEdit Log", nullptr, "diagnostics");
    xeRead->setObjectName("readXEditLog");
    xeRead->setToolTip("Reads FO4Edit_log.txt (written when xEdit closes), or a text file with xEdit's messages: the "
                       "Check for Errors results counted by kind and plugin, with the mod behind every output record.");
    for (auto* b : {xeStart, xeRead})
        xeButtons->addWidget(b);
    auto* xeHow = makeHelpLink(
        "How to check",
        "Export, install the output mod and switch it on, then Start xEdit. In its plugin list keep everything "
        "ticked and press OK. When the Messages tab says \"Background Loader: finished\", select the output plugins "
        "(Dummy_Plugin_*.esp and Multiplexer_Patch.esp), right-click, Check for Errors, and wait for \"All Done\". "
        "Close xEdit without saving anything, then Read xEdit Log. An error the original mod has too (check its "
        "plugin the same way) is the mod's own, not the build's.");
    xeButtons->addWidget(xeHow);
    xe->addLayout(xeButtons);
    optionalTools_->body()->addWidget(xeCard);
    connect(xeStart, &QPushButton::clicked, this, [this] { startXEdit(); });
    connect(xeRead, &QPushButton::clicked, this, [this] { readXEditLog({}); });

    // The Diagnostic Recorder: its log, read into findings.
    QVBoxLayout* rec = nullptr;
    auto* recCard = makeSectionCard("diagnostics", "Diagnostic Recorder: how your last session went", &rec);
    rec->setSpacing(8);
    auto* recButtons = new FlowLayout;
    for (auto* b : {newest, openBtn, folder, check, save})
        recButtons->addWidget(b);
    auto* how = makeHelpLink("How to record",
                                 "Turn on \"Prepare the Diagnostic Recorder\" in Settings, export, and install "
                                 "Multiplexer Output\\Diagnostic Recorder\\Multiplexer Diagnostic Recorder.zip as its own "
                                 "mod. Start the game through F4SE; each session writes a log. Findings are likely "
                                 "causes with their evidence, not certainties; for crashes, keep a crash logger such "
                                 "as Buffout 4 as well. When a Multiplexer build is found, the game's load order is "
                                 "compared with the one it was built for.");
    recButtons->addWidget(how);
    rec->addLayout(recButtons);

    install_ = new QLabel;
    install_->setWordWrap(true);
    install_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    rec->addWidget(install_);

    summary_ = new QLabel;
    summary_->setWordWrap(true);
    summary_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    rec->addWidget(summary_);

    findings_ = new QTreeWidget;
    findings_->setColumnCount(4);
    findings_->setHeaderLabels({"Severity", "Finding", "Likely cause", "Confidence"});
    findings_->setAlternatingRowColors(true);
    findings_->setWordWrap(true);
    findings_->header()->setStretchLastSection(false);
    findings_->header()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
    findings_->header()->setSectionResizeMode(1, QHeaderView::Interactive);
    findings_->header()->setSectionResizeMode(2, QHeaderView::Stretch);
    findings_->header()->setSectionResizeMode(3, QHeaderView::ResizeToContents);
    findings_->setColumnWidth(1, 360);
    findings_->setMinimumHeight(260); // the page scrolls: the table keeps room for its rows
    rec->addWidget(findings_, 1);
    // Until a log is opened: what the section is for and how to get a log, instead of an empty table.
    noLog_ = new QLabel("<p><b>No session opened yet.</b></p><p>The Diagnostic Recorder is an optional F4SE plugin that "
                        "writes what happens while you play: which plugins and archives the game loaded, and the "
                        "errors it met. <b>Open Newest Log</b> reads your latest session; <b>How to record</b> says "
                        "how to install it.</p><p>For a crash, script errors or a save, the cards above work without "
                        "it.</p>");
    noLog_->setWordWrap(true);
    noLog_->setObjectName("OptionDescription");
    noLog_->setAlignment(Qt::AlignTop | Qt::AlignLeft);
    rec->addWidget(noLog_, 1);
    findings_->hide();
    summary_->hide();
    optionalTools_->body()->addWidget(recCard);
    optionalCards_ = {lmCard, xeCard, recCard};
    l->addStretch(1);

    connect(newest, &QPushButton::clicked, this, [this] {
        const auto file = dg::newestSession(dg::defaultRecorderFolder());
        if (file.empty()) {
            QMessageBox::information(this, "Diagnostics",
                                     "No recorder log yet in " + toQString(dg::defaultRecorderFolder()) +
                                         ".\n\nInstall the Diagnostic Recorder and start the game through F4SE first.");
            return;
        }
        open(toQString(file));
    });
    connect(openBtn, &QPushButton::clicked, this, [this] {
        const QString f = QFileDialog::getOpenFileName(this, "Open a Diagnostic Recorder log",
                                                       toQString(dg::defaultRecorderFolder()), "Recorder logs (*.jsonl)");
        if (!f.isEmpty())
            open(f);
    });
    connect(crash, &QPushButton::clicked, this, [this] { readCrashLog({}); });
    connect(bundle, &QPushButton::clicked, this, [this] { makeSupportBundle(); });
    connect(papyrus, &QPushButton::clicked, this, [this] { readPapyrusLog({}); });
    connect(startup, &QPushButton::clicked, this, [this] { checkStartup({}); });
    connect(overwritten, &QPushButton::clicked, this, [this] { checkOverwritten({}); });
    connect(saveCheck, &QPushButton::clicked, this, [this] { checkSaveGame({}); });
    connect(handles, &QPushButton::clicked, this, [this] { readHandles({}); });
    connect(cells, &QPushButton::clicked, this, [this] {
        if (app_->config().install.gamePath.empty()) {
            QMessageBox::information(this, "Check Cells", "Choose your game folder in Settings first.");
            return;
        }
        app_->runWorldCheck();
    });
    connect(app_, &AppController::taskFinished, this, [this](const QString& task, bool ok, const QString&) {
        if (task == "Check Cells" && ok)
            showWorldCheck();
    });
    connect(check, &QPushButton::clicked, this, [this] {
        showInstallStatus();
        const auto st = dg::checkRecorderInstall(app_->config().install.gamePath);
        QMessageBox::information(this, "Diagnostic Recorder", QString::fromStdString(dg::formatInstallStatus(st)));
    });
    connect(folder, &QPushButton::clicked, this,
            [] { QDesktopServices::openUrl(QUrl::fromLocalFile(toQString(dg::defaultRecorderFolder()))); });
    connect(save, &QPushButton::clicked, this, [this] {
        if (file_.isEmpty())
            return;
        const QString f = QFileDialog::getSaveFileName(this, "Save the diagnostics report", file_ + ".txt", "Text (*.txt)");
        if (f.isEmpty())
            return;
        QFile out(f);
        if (out.open(QIODevice::WriteOnly | QIODevice::Truncate))
            out.write(QByteArray::fromStdString(dg::formatReport(session_, results_, package_ ? &*package_ : nullptr)));
    });
}

std::filesystem::path DiagnosticsPage::packageRoot() const
{
    // The export to compare with: the one exported in this session, else the latest finished export
    // in the output folder (loadPackageContext resolves the folder holding the exports to it).
    auto* p = app_->pipeline();
    if (p && p->exportResult())
        return p->exportResult()->packageRoot;
    const auto loc = app_->outputLocation(); // the Output folder, or the mod manager's folder of mods
    if (auto latest = fo4mx::output::latestRun(loc))
        return *latest;
    return loc.root;
}

namespace {
const char* const kCrashFilter = "Crash logs (*.log);;Dump Diver reports (DumpDiver_*.json DumpDiver_*.txt)";
}

void DiagnosticsPage::readCrashLog(QString file)
{
    if (file.isEmpty()) {
        auto newest = dg::newestCrashLog();
        if (newest.empty()) // no Buffout 4 log: Dump Diver's newest report
            newest = dg::dumpDiverReportNear(dg::defaultDumpDiverFolder(), 0);
        file = newest.empty() ? QFileDialog::getOpenFileName(this, "Open a Buffout 4 crash log",
                                                             toQString(fo4mx::platform::fallout4DocumentsDir() / "F4SE"),
                                                             kCrashFilter)
                              : toQString(newest);
        if (file.isEmpty())
            return;
    }
    QString text;
    if (!crashReading(file, &text)) {
        QMessageBox::warning(this, "Crash log", "Cannot read " + file);
        return;
    }
    showCrashReading(file, text);
}

bool DiagnosticsPage::crashReading(const QString& file, QString* text) const
{
    QFile in(file);
    if (!in.open(QIODevice::ReadOnly))
        return false;
    if (dg::isDumpDiverReport(toPath(file))) {
        *text = QFileInfo(file).fileName() + "\n" + qs(dg::formatDumpDiverReport(dg::readDumpDiverFile(toPath(file))));
        return true;
    }
    const QByteArray bytes = in.readAll();
    // The latest build's FormID map and redirected copies (its Data folder, or the folder itself).
    std::vector<fo4mx::FormMapping> map;
    std::set<std::string> redirected;
    std::string buildNote = "No Multiplexer build found: FormIDs are shown with their plugins only.";
    if (const auto root = packageRoot(); !root.empty())
        for (const auto& dir : {root / "Data", root}) {
            const auto formMap = dir / "Multiplexer_FormMap.tsv";
            if (!std::filesystem::exists(formMap))
                continue;
            map = fo4mx::CompilationEngine::readFormMap(formMap);
            QFile r(toQString(dir / "Multiplexer_Redirected.tsv"));
            if (r.open(QIODevice::ReadOnly))
                for (const auto& line : QString::fromUtf8(r.readAll()).split('\n'))
                    if (!line.startsWith('#') && !line.trimmed().isEmpty())
                        redirected.insert(ss(line.section('\t', 0, 0).trimmed()));
            buildNote = "Read against the build in " + fo4mx::pathToUtf8(root) + " (" + std::to_string(map.size()) +
                        " FormID mappings).";
            if (const auto warn = dg::logBuildWarning(toPath(file), root); !warn.empty())
                buildNote += "\n" + warn;
            break;
        }
    const auto report = dg::translateCrashLog(std::string_view(bytes.constData(), size_t(bytes.size())), map, {}, redirected,
                                              dg::mediumPluginsBeside(toPath(file)));
    // The build made last before the crash, from the build history: what it changed.
    {
        std::error_code ec;
        const auto when = std::filesystem::last_write_time(toPath(file), ec);
        const auto history = fo4mx::Pipeline::buildHistoryFile(app_->config());
        if (!ec && !history.empty())
            if (const auto note = fo4mx::build_history::crashNote(fo4mx::build_history::read(history),
                                                                  std::time_t(fo4mx::toUnixTime(when)));
                !note.empty())
                buildNote += "\n" + note;
    }
    *text = QFileInfo(file).fileName() + "\n" + qs(buildNote) + "\n\n" +
            qs(dg::formatCrashReport(report));
    // Dump Diver's report of the same crash (within 5 minutes): every thread's stack, which a Buffout 4 log
    // does not have.
    {
        std::error_code ec;
        const auto when = std::filesystem::last_write_time(toPath(file), ec);
        if (!ec)
            if (const auto dd = dg::dumpDiverReportNear(dg::defaultDumpDiverFolder(),
                                                        std::time_t(fo4mx::toUnixTime(when)));
                !dd.empty())
                *text += "\nDump Diver's report of this crash (" + toQString(dd.filename()) + "):\n" +
                         qs(dg::formatDumpDiverReport(dg::readDumpDiverFile(dd)));
    }
    // A crash in Windows or the graphics driver names no mod: without Dump Diver (optional), suggest it.
    {
        std::error_code ec;
        const auto when = std::filesystem::last_write_time(toPath(file), ec);
        const bool near = !ec && !dg::dumpDiverReportNear(dg::defaultDumpDiverFolder(),
                                                          std::time_t(fo4mx::toUnixTime(when)))
                                      .empty();
        if (const auto hint = dg::dumpDiverHint(report.crashModule, near || dg::dumpDiverInstalled()); !hint.empty())
            *text += "\n" + qs(hint);
    }
    // The cells the crash names, against Check Cells (when it ran in this session).
    if (auto* p = app_->pipeline(); p && p->scanned()) {
        // A crash in a cell's precombined meshes: the cell, who wins it, and the mod the mesh comes from.
        if (!report.precombines.empty())
            *text += "\n" + qs(fo4mx::precombineCrashCheck(p->session(), report, p->worldCheck()));
        if (const auto* wc = p->worldCheck()) {
            if (const auto cells = fo4mx::worldCheckForCrash(*wc, p->session(), report); !cells.empty())
                *text += "\n" + qs(cells);
        } else {
            *text += "\nTo see whether the cells in this crash have known problems (deleted records, missing or broken "
                     "precombines and previs), run Diagnostics → Check Cells and read the crash log again.\n";
        }
    }
    return true;
}

void DiagnosticsPage::showCrashReading(const QString& file, const QString& text)
{
    showReading("Crash log", file, text, kCrashFilter, [this](const QString& f) { readCrashLog(f); });
}

void DiagnosticsPage::showReading(const QString& title, const QString& file, const QString& text,
                                  const QString& filter, const std::function<void(const QString&)>& again,
                                  const std::function<QString(QWidget*)>& pickAnother,
                                  const std::function<void(QDialog*, QVBoxLayout*, QHBoxLayout*)>& decorate)
{
    QDialog dlg(this);
    dlg.setWindowTitle(title);
    dlg.resize(820, 620);
    auto* v = new QVBoxLayout(&dlg);
    auto* view = new QPlainTextEdit(text);
    view->setReadOnly(true);
    view->setLineWrapMode(QPlainTextEdit::WidgetWidth);
    v->addWidget(view, 1);
    auto* buttons = new QHBoxLayout;
    auto* other = makeButton(pickAnother ? "Check Another…" : "Open Another…", nullptr, "folder");
    auto* saveText = makeButton("Save…", nullptr, "export");
    auto* close = makeButton("Close");
    buttons->addWidget(other);
    buttons->addStretch();
    buttons->addWidget(saveText);
    buttons->addWidget(close);
    v->addLayout(buttons);
    if (decorate)
        decorate(&dlg, v, buttons);
    connect(close, &QPushButton::clicked, &dlg, &QDialog::accept);
    connect(saveText, &QPushButton::clicked, &dlg, [&] {
        const QString f = QFileDialog::getSaveFileName(&dlg, "Save the reading", file + ".multiplexer.txt",
                                                       "Text (*.txt)");
        QFile out(f);
        if (!f.isEmpty() && out.open(QIODevice::WriteOnly | QIODevice::Truncate))
            out.write(text.toUtf8());
    });
    QString next;
    connect(other, &QPushButton::clicked, &dlg, [&] {
        next = pickAnother ? pickAnother(&dlg)
                           : QFileDialog::getOpenFileName(&dlg, "Open another " + title.toLower(),
                                                          QFileInfo(file).absolutePath(), filter);
        if (!next.isEmpty())
            dlg.accept();
    });
    dlg.exec();
    if (!next.isEmpty())
        again(next);
}

bool DiagnosticsPage::papyrusReading(const QString& file, QString* text) const
{
    auto* p = app_->pipeline();
    if (!p || !p->scanned())
        return false;
    if (!QFileInfo(file).isReadable())
        return false;
    // A Papyrus log can grow to many gigabytes: its last 64 MB (the latest lines) are read.
    bool clipped = false;
    const std::string bytes = dg::readLogPart(toPath(file), true, dg::kLogReadLimit, &clipped);
    std::vector<fo4mx::FormMapping> map;
    std::set<std::string> redirected;
    std::string buildNote = "No build found to read it against: compiled records are not translated.";
    if (clipped)
        buildNote = "The log is large: its last 64 MB are read.\n" + buildNote;
    if (const auto root = packageRoot(); dg::readBuildMap(root, map, redirected)) {
        buildNote = std::string(clipped ? "The log is large: its last 64 MB are read.\n" : "") +
                    "Read against the build in " + fo4mx::pathToUtf8(root) + " (" + std::to_string(map.size()) +
                    " FormID mappings).";
        if (const auto warn = dg::logBuildWarning(toPath(file), root); !warn.empty())
            buildNote += "\n" + warn;
    }
    // FormIDs are numbered by the load order the game had when it wrote the log: f4se.log's, for the latest
    // session (the scanned one differs once you switch back to your original load order).
    std::string loSource;
    const auto lo = dg::loadOrderForLog(toPath(file), dg::defaultF4seLog(), dg::runtimeLoadOrder(p->session()), loSource);
    buildNote += "\nFormIDs are read with " + loSource + ".";
    const auto report = dg::translatePapyrusLog(std::string_view(bytes), lo, map, redirected,
                                                dg::scriptOwnerOf(p->session()));
    *text = QFileInfo(file).fileName() + "\n" + qs(buildNote) + "\n\n" + qs(dg::formatPapyrusReport(report));
    return true;
}

namespace {
const char* const kQuestResultKey = "diagnostics/questCheckResult"; // a result file picked by hand
// Offer the Last Session Summary when the game closes (Diagnostics; "Don't Ask Again" turns it off).
constexpr const char* kOfferSummaryKey = "diagnostics/offerLastSession";
}

QString DiagnosticsPage::startupReading(const QString& papyrusFile) const
{
    auto slurp = [](const std::filesystem::path& f) {
        QFile in(toQString(f));
        return in.open(QIODevice::ReadOnly) ? ss(QString::fromUtf8(in.readAll())) : std::string();
    };
    dg::StartupCheckInputs in;
    in.exportRoot = packageRoot();
    in.papyrusLog = dg::readLogPart(toPath(papyrusFile), false); // the start of the session: its start-up quests
    in.mcmLog = slurp(dg::defaultMcmLog());
    // The load order the game had in that session: F4SE writes it to f4se.log with every save.
    const auto f4seLog = dg::defaultF4seLog();
    in.loadOrder = dg::loadOrderFromF4seLog(slurp(f4seLog));
    dg::addMediumPlugins(in.loadOrder, f4seLog);
    QString source = "the load order in " + toQString(f4seLog);
    if (in.loadOrder.full.empty()) {
        auto* p = app_->pipeline();
        if (p && p->scanned()) {
            in.loadOrder = dg::runtimeLoadOrder(p->session());
            source = "the scanned load order";
        } else {
            source = "no load order (scan first, or play a session so f4se.log lists one)";
        }
    }
    // The missing-script lookup: the scanned install's assets, and which archives the game opened.
    in.archiveLoaderLog = slurp(dg::defaultArchiveLoaderLog());
    if (auto* p = app_->pipeline(); p && p->scanned())
        in.assets = &p->session().assets;
    QString head = QFileInfo(papyrusFile).fileName() + "\nRead against the build in " + toQString(in.exportRoot) +
                   ", with " + source + ".\n";
    if (const auto warn = dg::logBuildWarning(toPath(papyrusFile), in.exportRoot); !warn.empty())
        head += qs(warn) + "\n";
    // The console quest check: its batch is written to the game folder; its result is the newest one found
    // there, in the other folders the console may write to, or the file picked with Open Result File.
    std::filesystem::path gameDir;
    if (const auto inst = app_->currentInstall())
        gameDir = inst->gamePath;
    const auto& install = app_->config().install;
    const auto places = dg::questCheckResultPlaces(
        gameDir, install.kind == fo4mx::InstallKind::ModOrganizer2 ? install.mo2Path : std::filesystem::path(),
        toPath(QSettings().value(kQuestResultKey).toString()));
    std::string searched, note;
    const auto result = dg::findQuestCheckResult(places, searched);
    if (!result.empty())
        in.consoleResult = dg::loadQuestCheckResult(result, in.exportRoot, note);
    else
        note = std::string("No console quest check result found (") + dg::kQuestCheckResult + "). Looked in: " +
               searched + ". A console replacement mod can stop the console's scof from writing it: save the "
               "console's text another way, or turn that mod off for one session, then use Open Result File.";
    const auto check = dg::checkStartup(in);
    if (!gameDir.empty() || !result.empty())
        head += qs(note) + "\n";
    if (!gameDir.empty()) {
        dg::writeQuestCheckBatch(gameDir / dg::kQuestCheckBatch, check, note);
        head += qs(note) + "\n";
    } else {
        head += "No game folder set up: the console quest check is not written (Setup).\n";
    }
    return head + "\n" + qs(dg::formatStartupCheck(check));
}

QString DiagnosticsPage::pickPlugin(QWidget* parent) const
{
    auto* p = app_->pipeline();
    QStringList names;
    for (auto pi : p->session().loadOrder)
        names << qs(p->session().plugins[pi].name);
    QDialog dlg(parent);
    dlg.setWindowTitle("Check a mod");
    dlg.setMinimumWidth(460);
    auto* v = new QVBoxLayout(&dlg);
    v->addWidget(new QLabel("The plugin of the mod that doesn't seem to work. Type part of its name to see the "
                            "plugins that match:"));
    auto* combo = new QComboBox;
    combo->addItems(names);
    makeNameSearch(combo, "Type a plugin name…");
    combo->setCurrentIndex(std::max<qsizetype>(0, names.indexOf(lastChecked_)));
    v->addWidget(combo);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    buttons->button(QDialogButtonBox::Ok)->setText("Check");
    v->addWidget(buttons);
    connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
    if (dlg.exec() != QDialog::Accepted)
        return {};
    // The typed text when it is a plugin's name (any case), else the plugin selected.
    const int typed = combo->findText(combo->currentText().trimmed(), Qt::MatchFixedString);
    return typed >= 0 ? combo->itemText(typed) : combo->itemText(combo->currentIndex());
}

QString DiagnosticsPage::overwrittenReading(const QString& plugin) const
{
    auto* p = app_->pipeline();
    if (!p || !p->scanned())
        return "Scan first: the check reads the conflict analysis of the scanned load order.";
    const auto carried = fo4mx::changesCarriedByBuild(p->patchPlan(), p->compiledOutput(),
                                                      p->config().compile.applyPatchPlan);
    const auto r = fo4mx::findOverwrittenChanges(p->session(), p->conflicts(), ss(plugin), true, &carried);
    return qs(fo4mx::formatOverwrittenChanges(p->session(), r, ss(plugin)));
}

void DiagnosticsPage::checkOverwritten(QString plugin)
{
    auto* p = app_->pipeline();
    if (!p || !p->scanned()) {
        QMessageBox::information(this, "Check a mod", "Scan your load order first (Dashboard → Scan).");
        return;
    }
    if (!p->conflicts()) {
        QMessageBox::information(this, "Check a mod",
                                 "The conflict analysis has not run yet: analyse or compile first, then check again.");
        return;
    }
    if (plugin.isEmpty())
        plugin = pickPlugin(this);
    if (plugin.isEmpty())
        return;
    lastChecked_ = plugin;
    showReading("Overwritten changes", plugin, overwrittenReading(plugin), {},
                [this](const QString& next) { checkOverwritten(next); },
                [this](QWidget* parent) { return pickPlugin(parent); });
}

void DiagnosticsPage::checkStartup(QString file)
{
    if (packageRoot().empty()) {
        QMessageBox::information(this, "Startup check", "No build found: export a build and play a session first.");
        return;
    }
    if (file.isEmpty()) {
        const auto def = dg::defaultPapyrusLog();
        file = std::filesystem::exists(def)
                   ? toQString(def)
                   : QFileDialog::getOpenFileName(this, "Open a Papyrus log", toQString(def.parent_path()),
                                                  "Papyrus logs (*.log)");
        if (file.isEmpty())
            return;
    }
    bool again = false;
    showReading("Startup check", file, startupReading(file), "Papyrus logs (*.log)",
                [this](const QString& f) { checkStartup(f); }, {},
                [this, &again](QDialog* dlg, QVBoxLayout*, QHBoxLayout* buttons) {
                    // The console quest check's result, saved anywhere (a console replacement mod may stop scof).
                    auto* pick = makeButton("Open Result File…", nullptr, "folder");
                    pick->setObjectName("openQuestCheckResult");
                    pick->setToolTip(QString("Pick the console quest check's output (%1, or the console's text "
                                             "saved another way); it is remembered.")
                                         .arg(dg::kQuestCheckResult));
                    buttons->insertWidget(1, pick);
                    connect(pick, &QPushButton::clicked, dlg, [this, dlg, &again] {
                        QSettings settings;
                        const QString f = QFileDialog::getOpenFileName(
                            dlg, "Open the console quest check result", settings.value(kQuestResultKey).toString(),
                            "Text (*.txt);;All files (*)");
                        if (f.isEmpty())
                            return;
                        settings.setValue(kQuestResultKey, f);
                        again = true;
                        dlg->accept();
                    });
                });
    if (again)
        checkStartup(file);
}

QString DiagnosticsPage::saveCheckReading(const QString& file) const
{
    auto* p = app_->pipeline();
    if (!p || !p->scanned())
        return {};
    try {
        const auto save = dg::readSaveGame(toPath(file));
        const auto in = p->saveCheckInput();
        QString text = QFileInfo(file).fileName() + "\n" + qs(dg::formatSaveCheck(save, dg::checkSave(save, in), in.nextBuild));
        if (!in.nextBuild)
            text += "\nCompile first to check it against the next build instead.\n";
        return text;
    } catch (const std::exception& e) {
        return QFileInfo(file).fileName() + "\nCannot read it: " + e.what();
    }
}

void DiagnosticsPage::readPapyrusLog(QString file)
{
    auto* p = app_->pipeline();
    if (!p || !p->scanned()) {
        QMessageBox::information(this, "Papyrus log",
                                 "Scan first: a Papyrus log has no plugin list, so it is read with your current load "
                                 "order.");
        return;
    }
    if (file.isEmpty()) {
        const auto def = dg::defaultPapyrusLog();
        file = std::filesystem::exists(def)
                   ? toQString(def)
                   : QFileDialog::getOpenFileName(this, "Open a Papyrus log", toQString(def.parent_path()),
                                                  "Papyrus logs (*.log)");
        if (file.isEmpty())
            return;
    }
    QString text;
    if (!papyrusReading(file, &text)) {
        QMessageBox::warning(this, "Papyrus log", "Cannot read " + file);
        return;
    }
    showReading("Papyrus log", file, text, "Papyrus logs (*.log)", [this](const QString& f) { readPapyrusLog(f); });
}

void DiagnosticsPage::showWorldCheck()
{
    const auto* p = app_->pipeline();
    const auto* r = p ? p->worldCheck() : nullptr;
    if (!r)
        return;
    QDialog dlg(this);
    dlg.setWindowTitle("Cells: previs, precombines and deleted records");
    dlg.resize(1100, 680);
    auto* l = new QVBoxLayout(&dlg);
    auto* summary = new QLabel;
    summary->setWordWrap(true);
    QString text = tidyPlurals(QString("<b>%1 crash risk(s)</b>, %2 finding(s) in all. %3 cells checked, %4 with precombined meshes "
                           "(%5 meshes looked for), %6 with their own previs data.")
                       .arg(r->crashRisks())
                       .arg(r->findings.size())
                       .arg(formatCount(qint64(r->cellsChecked)))
                       .arg(formatCount(qint64(r->precombinedCells)))
                       .arg(formatCount(qint64(r->meshesChecked)))
                       .arg(formatCount(qint64(r->previsCells))));
    if (!r->assetsChecked)
        text += " <span style='color:#f5c542'>The asset scan did not run, so missing meshes and previs files were not "
                "looked for: scan with assets to include them.</span>";
    summary->setText(text);
    l->addWidget(summary);

    auto* filters = new QHBoxLayout;
    auto* search = new QLineEdit;
    search->setPlaceholderText("Cell or record: name, FormID or plugin (e.g. SanctuaryExt, 0000E55E)");
    search->setClearButtonEnabled(true);
    auto* crashOnly = new QCheckBox("Crash risks only");
    filters->addWidget(search, 1);
    filters->addWidget(crashOnly);
    l->addLayout(filters);

    // By mod: the plugins responsible, with what to do; double-click one to see its findings.
    auto* tabs = new QTabWidget;
    auto* modTable = new QTableWidget(int(r->byPlugin.size()), 6);
    modTable->setHorizontalHeaderLabels({"Mod (responsible)", "Crash risks", "Visual", "Notes", "Cells", "What to do"});
    modTable->setSelectionBehavior(QAbstractItemView::SelectRows);
    modTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
    modTable->verticalHeader()->hide();
    modTable->setWordWrap(true);
    for (int i = 0; i < int(r->byPlugin.size()); ++i) {
        const auto& m = r->byPlugin[size_t(i)];
        modTable->setItem(i, 0, new QTableWidgetItem(qs(m.plugin)));
        auto num = [&](int col, size_t v) {
            auto* it = new QTableWidgetItem;
            it->setData(Qt::DisplayRole, qulonglong(v));
            modTable->setItem(i, col, it);
        };
        num(1, m.crash);
        num(2, m.visual);
        num(3, m.note);
        num(4, m.cells);
        modTable->setItem(i, 5, new QTableWidgetItem(qs(m.action)));
        if (m.crash)
            modTable->item(i, 1)->setForeground(theme::kRed);
    }
    modTable->resizeColumnsToContents();
    modTable->horizontalHeader()->setSectionResizeMode(5, QHeaderView::Stretch);
    modTable->setSortingEnabled(true);
    tabs->addTab(modTable, QString("By mod (%1)").arg(r->byPlugin.size()));
    auto* table = new QTableWidget(int(r->findings.size()), 5);
    table->setHorizontalHeaderLabels({"Risk", "Problem", "Cell", "Record", "Plugin"});
    table->setSelectionBehavior(QAbstractItemView::SelectRows);
    table->setSelectionMode(QAbstractItemView::SingleSelection);
    table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table->verticalHeader()->hide();
    for (int i = 0; i < int(r->findings.size()); ++i) {
        const auto& f = r->findings[size_t(i)];
        auto* risk = new QTableWidgetItem(fo4mx::worldRiskName(f.risk));
        risk->setData(Qt::UserRole, i);
        risk->setForeground(f.risk == fo4mx::WorldFinding::Risk::Crash    ? theme::kRed
                            : f.risk == fo4mx::WorldFinding::Risk::Visual ? theme::kYellow
                                                                         : theme::kMuted);
        table->setItem(i, 0, risk);
        table->setItem(i, 1, new QTableWidgetItem(fo4mx::worldFindingKindName(f.kind)));
        table->setItem(i, 2, new QTableWidgetItem(qs(f.cellLabel)));
        table->setItem(i, 3, new QTableWidgetItem(qs(f.recordLabel)));
        table->setItem(i, 4, new QTableWidgetItem(qs(f.plugin)));
    }
    table->resizeColumnsToContents();
    table->horizontalHeader()->setSectionResizeMode(2, QHeaderView::Stretch);
    table->setSortingEnabled(true);
    tabs->addTab(table, QString("Findings (%1)").arg(r->findings.size()));
    l->addWidget(tabs, 1);
    auto* detail = new QTextBrowser;
    detail->setMaximumHeight(130);
    l->addWidget(detail);

    auto apply = [=] {
        const QString needle = search->text().trimmed();
        for (int row = 0; row < table->rowCount(); ++row) {
            const auto& f = r->findings[size_t(table->item(row, 0)->data(Qt::UserRole).toInt())];
            bool show = !crashOnly->isChecked() || f.risk == fo4mx::WorldFinding::Risk::Crash;
            if (show && !needle.isEmpty())
                show = qs(f.cellLabel).contains(needle, Qt::CaseInsensitive) ||
                       qs(f.recordLabel).contains(needle, Qt::CaseInsensitive) ||
                       qs(f.plugin).contains(needle, Qt::CaseInsensitive);
            table->setRowHidden(row, !show);
        }
    };
    connect(search, &QLineEdit::textChanged, &dlg, apply);
    connect(crashOnly, &QCheckBox::toggled, &dlg, apply);
    connect(modTable, &QTableWidget::cellDoubleClicked, &dlg, [=](int row, int) {
        search->setText(modTable->item(row, 0)->text());
        tabs->setCurrentIndex(1);
    });
    connect(table, &QTableWidget::itemSelectionChanged, &dlg, [=] {
        const auto rows = table->selectionModel()->selectedRows();
        if (rows.isEmpty())
            return;
        const auto& f = r->findings[size_t(table->item(rows.first().row(), 0)->data(Qt::UserRole).toInt())];
        detail->setHtml("<b>" + qs(f.recordLabel).toHtmlEscaped() + "</b>" +
                        (f.cellLabel.empty() || f.cellLabel == f.recordLabel
                             ? QString()
                             : " in " + qs(f.cellLabel).toHtmlEscaped()) +
                        "<p>" + qs(f.problem).toHtmlEscaped() + "</p><p><b>Fix:</b> " + qs(f.fix).toHtmlEscaped() + "</p>");
    });

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Close);
    auto* save = buttons->addButton("Save TSV…", QDialogButtonBox::ActionRole);
    connect(save, &QPushButton::clicked, &dlg, [&] {
        const QString f = QFileDialog::getSaveFileName(&dlg, "Save the cell check", "Multiplexer_CellCheck.tsv",
                                                       "Tab-separated (*.tsv)");
        if (f.isEmpty())
            return;
        QFile out(f);
        if (out.open(QIODevice::WriteOnly))
            out.write(QByteArray::fromStdString(fo4mx::worldCheckTsv(*r)));
        // Beside it: the summary by mod.
        QString byMod = f;
        byMod.replace(QRegularExpression("\\.tsv$", QRegularExpression::CaseInsensitiveOption), "");
        QFile sum(byMod + "_ByMod.tsv");
        if (sum.open(QIODevice::WriteOnly))
            sum.write(QByteArray::fromStdString(fo4mx::worldCheckSummaryTsv(*r)));
    });
    connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
    l->addWidget(buttons);
    dlg.exec();
}

QString DiagnosticsPage::handlesReading(const QString& file) const
{
    const auto fix = dg::detectHandleCapRaise(app_->config().install.gamePath);
    QString text;
    if (!app_->config().install.gamePath.empty())
        text = fix.installed ? "FalloutHandleCapRaise.dll is installed in Data\\F4SE\\Plugins.\n\n"
                             : "FalloutHandleCapRaise.dll is not in Data\\F4SE\\Plugins: the game keeps its own pool of "
                               "2,097,152 reference handles. The Pointer Handle Limit Fix (Nexus Mods, Fallout 4 mod "
                               "108851) doubles it.\n\n";
    if (auto* p = app_->pipeline(); p && p->compiledOutput())
        text += QString("The build you compiled creates about %1 placed references at start-up.\n\n")
                    .arg(formatCount(qint64(p->compiledOutput()->startupReferences)));
    if (file.isEmpty() || !QFileInfo::exists(file))
        return text + "No FalloutHandleCapRaise.log yet: start the game with the plugin installed.";
    return text + QFileInfo(file).fileName() + "\n" + qs(dg::formatHandleLog(dg::readHandleLog(toPath(file))));
}

void DiagnosticsPage::readHandles(QString file)
{
    if (file.isEmpty())
        file = toQString(dg::defaultHandleLog());
    showReading("Reference handles", file, handlesReading(file), "FalloutHandleCapRaise log (*.log)",
                [this](const QString& f) { readHandles(f); });
}

void DiagnosticsPage::checkSaveGame(QString file)
{
    auto* p = app_->pipeline();
    if (!p || !p->scanned()) {
        QMessageBox::information(this, "Save check", "Scan first: a save is checked against your load order.");
        return;
    }
    if (file.isEmpty()) {
        const auto newest = app_->newestSave();
        const auto folder = app_->savesFolder();
        file = QFileDialog::getOpenFileName(this, "Choose a save to check",
                                            toQString(newest.empty() ? folder : newest), "Fallout 4 saves (*.fos)");
        if (file.isEmpty())
            return;
    }
    const QString text = saveCheckReading(file);
    showReading("Save check", file, text, "Fallout 4 saves (*.fos)", [this](const QString& f) { checkSaveGame(f); });
}

fo4mx::SupportBundleInputs DiagnosticsPage::supportBundleInputs()
{
    fo4mx::SupportBundleInputs in;
    in.packageRoot = packageRoot();
    in.reportDirectory = app_->config().reportDirectory;
    in.stoppedReportDirectory = fo4mx::Pipeline::stoppedReportsDirectory(
        app_->pipeline() ? app_->pipeline()->config() : app_->config());
    in.readings.push_back({"build history.txt",
                           fo4mx::build_history::format(fo4mx::build_history::read(fo4mx::Pipeline::buildHistoryFile(
                                                            app_->pipeline() ? app_->pipeline()->config()
                                                                             : app_->config())),
                                                        100)});
    std::error_code ec;
    const auto logs = fo4mx::platform::applicationDataDir() / "logs";
    for (auto it = std::filesystem::directory_iterator(logs, ec); !ec && it != std::filesystem::directory_iterator();
         it.increment(ec))
        if (it->is_regular_file(ec))
            in.logs.push_back(it->path());
    if (auto* p = app_->pipeline(); p && p->scanned()) {
        const auto& install = p->session().install;
        for (const auto& f : {install.pluginsFile, install.profilePath / "loadorder.txt", install.profilePath / "modlist.txt"})
            if (!f.empty() && std::filesystem::is_regular_file(f, ec))
                in.loadOrder.push_back(f);
    }
    in.crashLog = dg::newestCrashLog();
    if (!in.crashLog.empty()) {
        QString text;
        if (crashReading(toQString(in.crashLog), &text))
            in.crashReading = ss(text);
    }
    // Dump Diver (optional, a separate mod): its newest report, .json and .txt, and the reading. Never the .dmp:
    // a memory dump is large and holds what was in the game's memory.
    if (const auto dd = dg::dumpDiverReportNear(dg::defaultDumpDiverFolder(), 0); !dd.empty()) {
        for (const char* ext : {".json", ".txt"}) {
            auto f = dd;
            f.replace_extension(ext);
            std::error_code fec;
            if (std::filesystem::is_regular_file(f, fec))
                in.extraFiles.push_back({f, "crash/dumpdiver/" + fo4mx::pathToUtf8(f.filename())});
        }
        in.readings.push_back({"crash/dumpdiver/" + fo4mx::pathToUtf8(dd.stem()) + ".reading.txt",
                               dg::formatDumpDiverReport(dg::readDumpDiverFile(dd))});
    }
    in.readings.push_back({"last session.txt", ss(lastSessionText(false))});
    if (const auto search = dg::readCrashBisect(dg::defaultCrashBisectFile()); search.active())
        in.readings.push_back({"crash search.txt", dg::formatCrashBisect(search)});
    {
        // Where the test steps are for the latest build.
        const auto steps = fo4mx::diagnostics::testSessionSteps(test_session::facts(app_->appliedTestBuild()));
        std::string text = fo4mx::diagnostics::testSessionProgress(steps) + "\n\n";
        for (const auto& s : steps)
            text += std::string(s.done ? "[x] " : "[ ] ") + s.title + "\n";
        in.readings.push_back({"test steps.txt", text});
        if (const auto cells = fo4mx::readMovedCells(app_->latestExportFolder()); !cells.empty())
            in.readings.push_back({"moved cells.txt", fo4mx::formatMovedCells(cells, movedCellResults())});
    }
    in.recorderSession = dg::newestSession(dg::defaultRecorderFolder());
    {
        const auto sources = dg::outputSourcesOf(in.packageRoot);
        // With a scanned load order (and no task running), files in the log are named against it.
        const fo4mx::AssetIndex* assets =
            !app_->busy() && app_->pipeline() && app_->pipeline()->scanned() ? &app_->pipeline()->session().assets
                                                                              : nullptr;
        auto lm = dg::loadMonitorForBundle(app_->loadMonitorFolders(), &sources, assets);
        for (auto& f : lm.files)
            in.extraFiles.push_back(std::move(f));
        if (!lm.reading.empty())
            in.readings.push_back({"load monitor.txt", std::move(lm.reading)});
    }
    if (const auto xlog = dg::newestXEditLog(app_->xEditPrograms()); !xlog.empty())
        in.readings.push_back({"xedit check.txt", ss(xEditReading(toQString(xlog)))});
    if (!app_->busy() && app_->pipeline() && app_->pipeline()->scanned())
        in.readings.push_back({"recommendations.txt", fo4mx::formatRecommendations(app_->recommendations())});
    if (const auto* wc = app_->pipeline() ? app_->pipeline()->worldCheck() : nullptr) {
        in.readings.push_back({"cell check.txt", fo4mx::formatWorldCheck(*wc)});
        in.readings.push_back({"cell check.tsv", fo4mx::worldCheckTsv(*wc)});
        in.readings.push_back({"cell check by mod.tsv", fo4mx::worldCheckSummaryTsv(*wc)});
    }
    if (const auto handles = dg::defaultHandleLog(); std::filesystem::exists(handles, ec)) {
        in.extraFiles.push_back({handles, "f4se/" + fo4mx::pathToUtf8(handles.filename())});
        in.readings.push_back({"reference handles.txt", ss(handlesReading(toQString(handles)))});
    }
    // What a test session leaves to read: the Papyrus log and its reading, a check of the newest save, this
    // build against the previous one, and the Precombined Cell Check rows.
    if (const auto papyrus = dg::defaultPapyrusLog(); std::filesystem::exists(papyrus)) {
        in.extraFiles.push_back({papyrus, "papyrus/" + fo4mx::pathToUtf8(papyrus.filename())});
        QString text;
        if (papyrusReading(toQString(papyrus), &text))
            in.readings.push_back({"papyrus/" + fo4mx::pathToUtf8(papyrus.filename()) + ".reading.txt", ss(text)});
        if (!packageRoot().empty())
            in.readings.push_back({"startup check.txt", ss(startupReading(toQString(papyrus)))});
        if (const auto mcm = dg::defaultMcmLog(); std::filesystem::exists(mcm))
            in.extraFiles.push_back({mcm, "f4se/" + fo4mx::pathToUtf8(mcm.filename())});
    }
    if (const auto* p = app_->pipeline(); p && p->compiledAt()) {
        // Reports come from the latest export: a later compilation that stopped (or was not exported yet) makes
        // them describe an earlier build, which the bundle's README then says.
        in.latestCompile = p->compiledAt();
        in.latestCompileBlocked = p->validation() && p->validation()->critical();
    }
    if (auto* p = app_->pipeline(); p && p->scanned()) {
        if (const auto save = app_->newestSave(); !save.empty())
            in.readings.push_back({"save check.txt", ss(saveCheckReading(toQString(save)))});
        if (const auto* cmp = p->comparison())
            in.readings.push_back({"build comparison.txt", fo4mx::formatBuildComparison(*cmp, 2000)});
        if (const auto* v = p->validation()) {
            // The errors that stop the build come first (the export waits for them), then the findings that
            // explain plugins kept out, cells, and what changes for saves made with the build in use.
            std::string rows;
            auto row = [&](const fo4mx::ValidationIssue& is) {
                rows += is.category + "\t" + is.plugin + "\t" + is.formId + "\t" + is.message + "\n";
            };
            size_t errorRows = 0;
            for (const auto& is : v->issues)
                if (is.severity == fo4mx::Severity::Error && errorRows++ < 500)
                    row(is);
            for (const auto& is : v->issues)
                if (is.severity != fo4mx::Severity::Error &&
                    (is.category == "Precombined Cell Check" || is.category == "Previs Check" ||
                     is.category == "Kept Out Automatically" || is.category == "FormID Stability" ||
                     is.category == "Returning Plugins" || is.category == "Save Impact"))
                    row(is);
            if (!rows.empty())
                in.readings.push_back({"validation highlights.tsv", "#check\tplugin\tform_id\tmessage\n" + rows});
        }
    }
    QSettings settings;
    for (const auto& k : settings.allKeys())
        in.settings.push_back({ss(k), ss(settings.value(k).toStringList().join(", ").isEmpty()
                                            ? settings.value(k).toString()
                                            : settings.value(k).toStringList().join(", "))});
    return in;
}

void DiagnosticsPage::makeSupportBundle()
{
    const QString name = "Multiplexer Support " + QDate::currentDate().toString("ddMMyy") + ".zip";
    const QString where = QFileDialog::getSaveFileName(
        this, "Save the support bundle", QStandardPaths::writableLocation(QStandardPaths::DesktopLocation) + "/" + name,
        "Zip (*.zip)");
    if (where.isEmpty())
        return;
    const auto in = supportBundleInputs();
    try {
        const auto r = fo4mx::writeSupportBundle(in, toPath(where));
        QMessageBox::information(this, "Support bundle",
                                 QString("Saved %1 (%2 files). Personal details are taken out; no mod files are "
                                         "included.%3%4")
                                     .arg(where)
                                     .arg(r.included.size())
                                     .arg(in.crashLog.empty() ? QString("\n\nNo crash log was found.") : QString())
                                     .arg(r.stale.empty()
                                              ? QString()
                                              : QString("\n\nThe reports in it come from the last export, made "
                                                        "before your latest compilation%1. The bundle's README says "
                                                        "so; the log and the validation highlights cover the latest "
                                                        "one.")
                                                    .arg(in.latestCompileBlocked
                                                             ? QString(" (which stopped on blocking errors)")
                                                             : QString())));
    } catch (const std::exception& e) {
        QMessageBox::warning(this, "Support bundle", QString("Could not write it: ") + e.what());
    }
}

void DiagnosticsPage::open(const QString& file)
{
    file_ = file;
    noLog_->hide();
    optionalTools_->setExpanded(true); // where the session is shown
    findings_->show();
    layoutTools(width());
    summary_->show();
    session_ = dg::loadRecorderLog(toPath(file));
    std::optional<dg::PackageContext> package;
    if (const auto root = packageRoot(); !root.empty())
        package = dg::loadPackageContext(root);
    if (package)
        package->expectedProfile =
            app_->config().install.runtime == fo4mx::RuntimeProfile::NextGen ? "nextgen" : "oldgen";
    results_ = dg::analyse(session_, package ? &*package : nullptr);
    package_ = package;
    const auto archives = dg::checkArchives(session_, package ? &*package : nullptr);

    size_t active = 0;
    for (const auto& p : session_.plugins)
        active += p.second;
    summary_->setText(QString("<b>%1</b><br>Started %2 · Fallout 4 %3 · F4SE %4 · recorder %5 · %6 active plugins · "
                              "%7<br>%8")
                          .arg(file.toHtmlEscaped())
                          .arg(QString::fromStdString(session_.startTime))
                          .arg(QString::fromStdString(session_.runtimeVersion))
                          .arg(QString::fromStdString(session_.f4seVersion))
                          .arg(QString::fromStdString(session_.recorderVersion))
                          .arg(active)
                          .arg(session_.ended                       ? "ended normally"
                               : dg::quitAfterExitSave(session_) ? "quit after the exit save"
                                                                 : "<b>no normal exit recorded</b>")
                          .arg((package ? "Compared with the build in " + toQString(package->root).toHtmlEscaped()
                                        : QString("No Multiplexer build found to compare with.")) +
                               (archives.available
                                    ? QString("<br><b>Archives:</b> %1 of %2 requested loaded%3 · %4")
                                          .arg(archives.loaded.size())
                                          .arg(archives.requested.size())
                                          .arg(archives.truncated
                                                   ? QString(" · list cut at %1 characters").arg(archives.received)
                                                   : QString())
                                          .arg(QString::fromStdString(archives.verdict).toHtmlEscaped())
                                    : QString())));

    findings_->clear();
    for (const auto& f : results_) {
        auto* item = new QTreeWidgetItem(findings_, {dg::findingSeverityName(f.severity), QString::fromStdString(f.title),
                                                     QString::fromStdString(f.cause), QString::fromStdString(f.confidence)});
        for (int c = 1; c <= 2; ++c)
            item->setToolTip(c, item->text(c));
        for (const auto& e : f.evidence)
            new QTreeWidgetItem(item, {"Evidence", QString::fromStdString(e)});
        for (const auto& c : f.checks)
            new QTreeWidgetItem(item, {"Check", QString::fromStdString(c)});
        item->setExpanded(f.severity == dg::FindingSeverity::Error);
    }
    if (results_.empty())
        new QTreeWidgetItem(findings_, {"", "No recognised problems in this session."});
}

void DiagnosticsPage::refresh()
{
    showInstallStatus();
    showLoadMonitorStatus();
    showXEditStatus();
    layoutTools(width()); // the texts may have changed
}

void DiagnosticsPage::showXEditStatus()
{
    const auto programs = app_->xEditPrograms();
    if (programs.empty()) {
        xEdit_->setText("xEdit (FO4Edit) was not found. Install it from its Nexus Mods page (\"FO4Edit\"); with Mod "
                        "Organizer 2 add it to MO2's executables, or set its path in Settings → Diagnostics.");
        return;
    }
    const auto install = app_->currentInstall();
    const auto launch = dg::xEditLaunch(programs.front(), install ? &*install : nullptr);
    QString text = QString("Found: %1 (%2).").arg(toQString(programs.front().exe), qs(programs.front().from));
    if (!launch.note.empty())
        text += " " + qs(launch.note);
    if (const auto log = dg::newestXEditLog(programs); !log.empty())
        text += QString(" Its log: %1.").arg(toQString(log));
    xEdit_->setText(text);
}

void DiagnosticsPage::startXEdit()
{
    const auto programs = app_->xEditPrograms();
    if (programs.empty()) {
        QMessageBox::information(this, "xEdit", xEdit_->text());
        return;
    }
    const auto install = app_->currentInstall();
    const auto launch = dg::xEditLaunch(programs.front(), install ? &*install : nullptr);
    if (launch.program.empty()) {
        QMessageBox::information(this, "xEdit", qs(launch.note));
        return;
    }
    QStringList args;
    for (const auto& a : launch.args)
        args << qs(a);
    if (!QProcess::startDetached(toQString(launch.program), args, toQString(launch.workingDir)))
        QMessageBox::warning(this, "xEdit", QString("%1 could not be started.").arg(toQString(launch.program)));
    else
        spdlog::info("Started xEdit: {}", fo4mx::pathToUtf8(launch.program));
}

QString DiagnosticsPage::xEditReading(const QString& file) const
{
    QFile in(file);
    if (!in.open(QIODevice::ReadOnly))
        return QString("%1 could not be read.").arg(file);
    const QByteArray bytes = in.readAll();
    std::vector<fo4mx::FormMapping> map;
    std::string note = "No Multiplexer build found: errors are shown without the mods behind them.";
    if (const auto root = packageRoot(); !root.empty())
        for (const auto& dir : {root / "Data", root})
            if (const auto formMap = dir / "Multiplexer_FormMap.tsv"; std::filesystem::exists(formMap)) {
                map = fo4mx::CompilationEngine::readFormMap(formMap);
                note = "Read against the build in " + fo4mx::pathToUtf8(root) + ".";
                break;
            }
    const auto check = dg::readXEditCheck(std::string_view(bytes.constData(), size_t(bytes.size())), map);
    return qs(note + "\n\n" + dg::formatXEditCheck(check));
}

void DiagnosticsPage::readXEditLog(QString file)
{
    if (file.isEmpty()) {
        const auto programs = app_->xEditPrograms();
        const auto log = dg::newestXEditLog(programs);
        file = !log.empty() ? toQString(log)
                            : QFileDialog::getOpenFileName(this, "Open xEdit's log or saved messages",
                                                           programs.empty() ? QString()
                                                                            : toQString(programs.front().exe.parent_path()),
                                                           "Text files (*.txt *.log)");
        if (file.isEmpty())
            return;
    }
    showReading("xEdit check", file, xEditReading(file), "Text files (*.txt *.log)",
                [this](const QString& f) { readXEditLog(f); });
}

QString DiagnosticsPage::lastSessionText(bool record) const
{
    auto files = dg::defaultLastSessionFiles();
    files.recordHistory = record;
    files.loadMonitorLog = dg::findLoadMonitorFiles(app_->loadMonitorFolders()).log;
    dg::ScriptOwner owner;
    if (auto* p = app_->pipeline(); p && p->scanned() && !app_->busy()) {
        const auto& session = p->session();
        files.gameVersion = session.install.gameVersion;
        owner = dg::scriptOwnerOf(session);
        files.installedDlls = dg::installedF4seDlls(session.vfs);
        for (const auto& pl : session.plugins)
            if (pl.active && !pl.sourceMod.empty())
                files.activePluginsByMod[pl.sourceMod].push_back(pl.name);
    }
    return qs(dg::lastSessionSummary(files, owner));
}

void DiagnosticsPage::showCrashSearch()
{
    const auto file = dg::defaultCrashBisectFile();
    auto search = dg::readCrashBisect(file);
    // Plugins that list a plugin as a master go off with it.
    dg::PluginDependents dependents;
    if (auto* p = app_->pipeline(); p && p->scanned() && !app_->busy())
        for (const auto& pl : p->session().plugins)
            if (pl.active)
                for (auto m : pl.masters)
                    if (m != fo4mx::kInvalidPlugin)
                        dependents[p->session().plugins[m].key].push_back(pl.name);
    QDialog dlg(this);
    dlg.setWindowTitle("Crash search");
    dlg.resize(720, 560);
    auto* v = new QVBoxLayout(&dlg);
    auto* view = new QPlainTextEdit;
    view->setObjectName("crashSearchText");
    v->addWidget(view, 1);
    auto* buttons = new QHBoxLayout;
    v->addLayout(buttons);
    auto* start = makeButton("Start Search", "Primary", "check");
    auto* crashed = makeButton("It Crashed", nullptr, "warning");
    auto* fine = makeButton("No Crash", nullptr, "check");
    auto* copy = makeButton("Copy List", nullptr, "export");
    auto* stop = makeButton("Stop Search", nullptr, "folder");
    auto* close = makeButton("Close");
    for (auto* b : {start, crashed, fine, copy, stop})
        buttons->addWidget(b);
    buttons->addStretch();
    buttons->addWidget(close);
    auto refresh = [&] {
        const bool running = search.active();
        view->setReadOnly(running);
        if (running) {
            view->setPlainText(qs(dg::formatCrashBisect(search, dependents)));
        } else {
            // Suspects to start with: the plugins the latest build brought in or changed.
            std::vector<std::string> suspects;
            const auto history = fo4mx::build_history::read(fo4mx::Pipeline::buildHistoryFile(
                app_->pipeline() ? app_->pipeline()->config() : app_->config()));
            for (auto it = history.rbegin(); it != history.rend() && suspects.empty(); ++it)
                if (it->outcome == "exported")
                    suspects = dg::crashBisectSuspects(*it);
            QString text = "# One plugin per line: the plugins that could be behind the crash. Filled in with "
                           "those the latest exported build brought in or changed; add or remove any. Lines "
                           "starting with # are ignored.\n";
            for (const auto& s : suspects)
                text += qs(s) + "\n";
            view->setPlainText(text);
        }
        start->setVisible(!running);
        crashed->setVisible(running && !search.finished());
        fine->setVisible(running && !search.finished());
        copy->setVisible(running && !search.finished());
        stop->setVisible(running);
        stop->setText(search.finished() ? "Finish" : "Stop Search");
    };
    refresh();
    connect(start, &QPushButton::clicked, &dlg, [&] {
        std::vector<std::string> suspects;
        for (const auto& line : view->toPlainText().split('\n')) {
            const QString t = line.trimmed();
            if (!t.isEmpty() && !t.startsWith('#'))
                suspects.push_back(ss(t));
        }
        if (suspects.size() < 2) {
            QMessageBox::information(&dlg, "Crash search", "List at least two plugins to search among.");
            return;
        }
        search = dg::startCrashBisect(suspects, dependents);
        dg::writeCrashBisect(file, search);
        refresh();
    });
    auto record = [&](bool didCrash) {
        dg::recordCrashBisect(search, didCrash, dependents);
        dg::writeCrashBisect(file, search);
        refresh();
    };
    connect(crashed, &QPushButton::clicked, &dlg, [&] { record(true); });
    connect(fine, &QPushButton::clicked, &dlg, [&] { record(false); });
    connect(copy, &QPushButton::clicked, &dlg, [&] {
        QStringList names;
        for (const auto& n : dg::crashBisectSwitchOff(search, dependents))
            names << qs(n);
        QApplication::clipboard()->setText(names.join("\n"));
    });
    connect(stop, &QPushButton::clicked, &dlg, [&] {
        search = {};
        dg::writeCrashBisect(file, search);
        refresh();
    });
    connect(close, &QPushButton::clicked, &dlg, &QDialog::accept);
    dlg.exec();
}

void DiagnosticsPage::showLastSession()
{
    test_session::markAfter("summary", "play");
    QApplication::setOverrideCursor(Qt::WaitCursor);
    const QString text = lastSessionText();
    QApplication::restoreOverrideCursor();
    showReading("Last session", toQString(fo4mx::platform::fallout4DocumentsDir() / "Last session"), text, {}, {}, {},
                [this](QDialog* dlg, QVBoxLayout*, QHBoxLayout* buttons) {
                    if (auto* other = buttons->itemAt(0)->widget())
                        other->hide(); // one summary: nothing else to open
                    auto* again = makeButton("Read Again", nullptr, "check");
                    again->setObjectName("lastSessionAgain");
                    buttons->insertWidget(1, again);
                    auto* offer = new QCheckBox("Offer this when the game closes");
                    offer->setObjectName("lastSessionOfferToggle");
                    offer->setChecked(QSettings().value(kOfferSummaryKey, true).toBool());
                    buttons->insertWidget(2, offer);
                    QObject::connect(offer, &QCheckBox::toggled, dlg,
                                     [](bool on) { QSettings().setValue(kOfferSummaryKey, on); });
                    QObject::connect(again, &QPushButton::clicked, dlg, [this, dlg] {
                        dlg->accept();
                        QTimer::singleShot(0, this, [this] { showLastSession(); });
                    });
                });
}

void DiagnosticsPage::readLoadMonitorLog(QString file)
{
    const auto files = dg::findLoadMonitorFiles(app_->loadMonitorFolders());
    if (file.isEmpty()) {
        if (files.log.empty()) {
            // No log: usually the monitor is not installed. Say what it is before asking for a file.
            QMessageBox box(QMessageBox::Information, "Load Monitor",
                            "No Load Monitor log was found.\n\nIf you do not have it: " +
                                qs(dg::loadMonitorSuggestion()),
                            QMessageBox::Close, this);
            box.setObjectName("noLoadMonitorLog");
            auto* choose = box.addButton("Choose a Log File…", QMessageBox::AcceptRole);
            box.exec();
            if (box.clickedButton() != choose)
                return;
        }
        file = files.log.empty()
                   ? QFileDialog::getOpenFileName(this, "Open a Load Monitor log",
                                                  toQString(fo4mx::platform::fallout4DocumentsDir() / "F4SE"),
                                                  "Load Monitor logs (*.log)")
                   : toQString(files.log);
        if (file.isEmpty())
            return;
    }
    QApplication::setOverrideCursor(Qt::WaitCursor);
    const auto sources = dg::outputSourcesOf(packageRoot());
    const fo4mx::AssetIndex* assets =
        !app_->busy() && app_->pipeline() && app_->pipeline()->scanned() ? &app_->pipeline()->session().assets : nullptr;
    QString text = qs(dg::loadMonitorReadingOf(toPath(file), &sources, files.loadTimes, assets));
    // A crash: the crash log written within a few minutes of the log's end, read too.
    if (dg::loadMonitorEndKind(dg::readLoadMonitorFile(toPath(file))) == dg::LoadMonitorEnd::Crashed) {
        std::error_code ec;
        const auto crash = dg::newestCrashLog();
        const auto logTime = std::filesystem::last_write_time(toPath(file), ec);
        if (!crash.empty() && !ec) {
            const auto crashTime = std::filesystem::last_write_time(crash, ec);
            const auto apart = crashTime > logTime ? crashTime - logTime : logTime - crashTime;
            QString reading;
            if (!ec && apart <= std::chrono::minutes(5) && crashReading(toQString(crash), &reading))
                text += "\n\n==== The crash log written at the same time: " + toQString(crash) + " ====\n\n" + reading;
        }
    }
    QApplication::restoreOverrideCursor();
    // The session on a time line above the reading, and the two together as a one-file HTML report.
    const auto parsed = dg::readLoadMonitorFile(toPath(file));
    const auto timeline = dg::loadMonitorTimeline(parsed);
    // Detail=1: every file read from the archives while saves loaded, as a table (a compact log has only the last
    // ones, and the reading names them).
    std::string filesTable;
    if (assets && !parsed.compact && !parsed.archiveReads.empty())
        filesTable = dg::loadMonitorFilesTable(parsed, dg::resolveLoadMonitorAssets(parsed, *assets));
    // A save the game refused to load: the newest such save that is still in the saves folder, to check.
    std::filesystem::path refused;
    {
        std::filesystem::path folder;
        if (auto* p = app_->pipeline(); p && p->scanned())
            folder = fo4mx::save_backup::savesFolder(p->session().install);
        for (auto it = parsed.failedLoads.rbegin(); it != parsed.failedLoads.rend() && refused.empty(); ++it) {
            refused = dg::findSave(it->save, folder);
            if (refused.empty() && !folder.empty())
                refused = dg::findSave(it->save);
        }
    }
    showReading("Load Monitor log", file, text, "Load Monitor logs (*.log)",
                [this](const QString& f) { readLoadMonitorLog(f); }, {},
                [this, timeline, file, text, refused, filesTable](QDialog* dlg, QVBoxLayout* v, QHBoxLayout* buttons) {
                    if (!timeline.empty())
                        v->insertWidget(0, new LoadTimeline(timeline));
                    if (!refused.empty()) {
                        auto* check = makeButton("Check Refused Save", nullptr, "check");
                        check->setObjectName("checkRefusedSave");
                        check->setToolTip("The game refused to load " + toQString(refused.filename()) +
                                          ". Check it against your load order: the plugins it needs that are "
                                          "missing, and what it loses with this build.");
                        buttons->insertWidget(1, check);
                        QObject::connect(check, &QPushButton::clicked, dlg,
                                         [this, refused] { checkSaveGame(toQString(refused)); });
                    }
                    if (!filesTable.empty()) {
                        auto* list = makeButton("Save File List…", nullptr, "export");
                        list->setObjectName("saveLoadFiles");
                        list->setToolTip("Every file read from the archives while saves loaded, with its archive and "
                                         "mod, as a table to open in a spreadsheet or search in a text editor.");
                        buttons->insertWidget(buttons->count() - 2, list);
                        QObject::connect(list, &QPushButton::clicked, dlg, [dlg, file, filesTable] {
                            const QString out = QFileDialog::getSaveFileName(dlg, "Save the file list", file + ".files.tsv",
                                                                             "Table (*.tsv)");
                            if (out.isEmpty())
                                return;
                            QFile f(out);
                            if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate) ||
                                f.write(QByteArray::fromStdString(filesTable)) != qint64(filesTable.size()))
                                QMessageBox::warning(dlg, "Save the file list", "Could not write " + out + ".");
                        });
                    }
                    auto* html = makeButton("Save Report (HTML)…", nullptr, "export");
                    html->setObjectName("saveLoadReport");
                    html->setToolTip("One file with the time line and the reading, to share on a forum or Discord. "
                                     "Opens in any browser.");
                    buttons->insertWidget(buttons->count() - 2, html);
                    QObject::connect(html, &QPushButton::clicked, dlg, [dlg, timeline, file, text] {
                        const QString out = QFileDialog::getSaveFileName(
                            dlg, "Save the report", file + ".report.html", "Web page (*.html)");
                        if (out.isEmpty())
                            return;
                        QFile f(out);
                        const auto page = dg::loadMonitorHtmlReport(
                            "Load Monitor: " + QFileInfo(file).fileName().toStdString(), timeline, text.toStdString());
                        if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate) ||
                            f.write(QByteArray::fromStdString(page)) != qint64(page.size()))
                            QMessageBox::warning(dlg, "Save the report", "Could not write " + out + ".");
                    });
                });
}

QString DiagnosticsPage::pickLoadMonitorSessions(QWidget* parent) const
{
    const auto files = dg::findLoadMonitorFiles(app_->loadMonitorFolders());
    std::vector<std::filesystem::path> logs;
    if (!files.log.empty())
        logs.push_back(files.log);
    logs.insert(logs.end(), files.keptLogs.begin(), files.keptLogs.end());
    if (logs.size() < 2) {
        const QStringList picked = QFileDialog::getOpenFileNames(
            parent, "Choose two Load Monitor logs (the earlier one first)",
            toQString(files.log.empty() ? fo4mx::platform::fallout4DocumentsDir() / "F4SE" : files.log.parent_path()),
            "Load Monitor logs (*.log)");
        if (picked.size() != 2) {
            if (!picked.isEmpty())
                QMessageBox::information(parent, "Compare sessions", "Choose exactly two logs.");
            return {};
        }
        return picked[0] + "\n" + picked[1];
    }
    QDialog dlg(parent);
    dlg.setWindowTitle("Compare two Load Monitor sessions");
    auto* v = new QVBoxLayout(&dlg);
    auto* intro = new QLabel("The earlier session is A, the later one B. The newest is the log the game writes now; "
                             "the others are the sessions the monitor kept.");
    intro->setWordWrap(true);
    v->addWidget(intro);
    auto* grid = new QGridLayout;
    auto* a = new QComboBox;
    auto* b = new QComboBox;
    for (size_t i = 0; i < logs.size(); ++i) {
        const QString name = i == 0 ? "Newest session (" + toQString(logs[i].filename()) + ")" : toQString(logs[i].filename());
        a->addItem(name, toQString(logs[i]));
        b->addItem(name, toQString(logs[i]));
    }
    a->setCurrentIndex(1);
    b->setCurrentIndex(0);
    grid->addWidget(new QLabel("A (earlier):"), 0, 0);
    grid->addWidget(a, 0, 1);
    grid->addWidget(new QLabel("B (later):"), 1, 0);
    grid->addWidget(b, 1, 1);
    v->addLayout(grid);
    auto* box = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    box->button(QDialogButtonBox::Ok)->setText("Compare");
    connect(box, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
    connect(box, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
    v->addWidget(box);
    if (dlg.exec() != QDialog::Accepted || a->currentIndex() == b->currentIndex())
        return {};
    return a->currentData().toString() + "\n" + b->currentData().toString();
}

void DiagnosticsPage::compareLoadMonitorSessions(QString pair)
{
    if (pair.isEmpty())
        pair = pickLoadMonitorSessions(this);
    const QStringList two = pair.split('\n');
    if (two.size() != 2)
        return;
    QApplication::setOverrideCursor(Qt::WaitCursor);
    const auto sources = dg::outputSourcesOf(packageRoot());
    const auto text = dg::compareLoadMonitorLogs(toPath(two[0]), toPath(two[1]), &sources);
    QApplication::restoreOverrideCursor();
    showReading("Load Monitor sessions compared", two[1], qs(text), "Load Monitor logs (*.log)",
                [this](const QString& p) { compareLoadMonitorSessions(p); },
                [this](QWidget* parent) { return pickLoadMonitorSessions(parent); });
}

bool DiagnosticsPage::followGame(bool running, qint64 now)
{
    // Every session: once the game has been closed for 30 s (its logs written), offer the Last Session Summary.
    // It covers the Load Monitor's hang or crash too, so that offer is then skipped.
    {
        if (running) {
            gameRunning_ = true;
            gameClosedAt_ = 0;
        } else if (gameRunning_) {
            if (!gameClosedAt_)
                gameClosedAt_ = now;
            if (now - gameClosedAt_ >= 30000 && !QApplication::activeModalWidget()) {
                gameRunning_ = false;
                gameClosedAt_ = 0;
                if (test_session::done("apply") || app_->appliedTestBuild()) // the test steps: played since Apply
                    test_session::mark("play");
                QSettings settings;
                if (settings.value(kOfferSummaryKey, true).toBool()) {
                    offeredSeen_ = true; // the Load Monitor's own offer is not needed as well
                    QMessageBox box(QMessageBox::Question, "Game closed",
                                    "The game has closed. Read the Last Session Summary: how it ended, plugins F4SE "
                                    "did not load, scripts filling the Papyrus log, and what changed since the "
                                    "session before?",
                                    QMessageBox::Yes | QMessageBox::No, this);
                    box.setObjectName("lastSessionOffer");
                    box.button(QMessageBox::Yes)->setText("Read Summary");
                    box.button(QMessageBox::No)->setText("Not Now");
                    auto* never = box.addButton("Don't Ask Again", QMessageBox::RejectRole);
                    const int answer = box.exec();
                    if (box.clickedButton() == never)
                        settings.setValue(kOfferSummaryKey, false);
                    else if (answer == QMessageBox::Yes) {
                        emit navigate("Diagnostics");
                        showLastSession();
                    }
                    return true;
                }
            }
        }
    }
    return false;
}

void DiagnosticsPage::checkForEndedSession()
{
    if (followGame(fo4mx::platform::isProcessRunning("Fallout4.exe"), QDateTime::currentMSecsSinceEpoch()))
        return;
    // The folders are worked out again now and then (they need the install), not on every check.
    if (monitorFolders_.empty() || ++monitorPolls_ % 15 == 0)
        monitorFolders_ = app_->loadMonitorFolders();
    const auto log = dg::findLoadMonitorFiles(monitorFolders_).log;
    if (log.empty())
        return;
    std::error_code ec;
    const auto time = std::filesystem::last_write_time(log, ec);
    if (ec)
        return;
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    if (log != seenLog_ || time != seenTime_) {
        const bool first = seenLog_.empty();
        seenLog_ = log;
        seenTime_ = time;
        changedAt_ = now;
        offeredSeen_ = first; // the log there when the app started is not offered
        return;
    }
    // Offered once, when it has not changed for 30 s (the heartbeat writes every minute while the game runs,
    // so the game is also checked) and no dialog is open.
    if (offeredSeen_ || now - changedAt_ < 30000 || QApplication::activeModalWidget() ||
        fo4mx::platform::isProcessRunning("Fallout4.exe"))
        return;
    offeredSeen_ = true;
    const auto reading = dg::readLoadMonitorFile(log);
    const auto end = dg::loadMonitorEndKind(reading);
    if (end != dg::LoadMonitorEnd::Hung && end != dg::LoadMonitorEnd::Crashed)
        return;
    const QString what = end == dg::LoadMonitorEnd::Hung ? "hung" : "ended without closing normally (likely a crash)";
    QMessageBox box(QMessageBox::Question, "Load Monitor",
                    "The last game session " + what + ".\n\n" + qs(dg::loadMonitorEnding(reading)) +
                        "\n\nRead the Load Monitor's log now" +
                        (end == dg::LoadMonitorEnd::Crashed ? QString(" (with the crash log, when one was written)")
                                                            : QString()) +
                        "?",
                    QMessageBox::Yes | QMessageBox::No, this);
    box.setObjectName("loadMonitorSessionEnded");
    box.button(QMessageBox::Yes)->setText("Read Log");
    box.button(QMessageBox::No)->setText("Not Now");
    if (box.exec() != QMessageBox::Yes)
        return;
    emit navigate("Diagnostics");
    readLoadMonitorLog(toQString(log));
}

void DiagnosticsPage::showLoadMonitorStatus()
{
    if (!loadMonitor_)
        return;
    const auto installed = app_->installedLoadMonitors();
    QStringList lines;
    bool current = false;
    QStringList old;
    for (const auto& m : installed) {
        if (!m.winner)
            continue;
        if (m.old)
            old << qs(m.dll) + " (" + qs(m.source) + ")";
        else {
            current = true;
            lines << QString("<b>Installed:</b> %1, from %2.").arg(qs(m.dll).toHtmlEscaped(), qs(m.source).toHtmlEscaped());
        }
    }
    if (!app_->pipeline() || !app_->pipeline()->scanned())
        lines << "<b>Installed:</b> run Scan to see whether your mods install it.";
    else if (!current)
        lines << "<b>Not installed.</b> Recommended for long loads and hangs: " + qs(dg::loadMonitorSuggestion());
    if (optionalTools_)
        optionalTools_->setSummary(QString("Load Monitor, xEdit, Diagnostic Recorder") +
                                   (old.isEmpty() ? "" : " · old Load Monitor editions are installed: open to remove them"));
    if (!old.isEmpty())
        lines << QString("<span style=\"color:#e0a040\"><b>Old editions installed:</b> %1. One of them runs "
                         "instead of this one: Remove Old Editions…, or remove them in your mod manager.</span>")
                     .arg(old.join(", ").toHtmlEscaped());
    const int full = dg::exclusiveFullScreen(fo4mx::platform::fallout4DocumentsDir() / "Fallout4Prefs.ini");
    if (full >= 0)
        lines << (full == 1 ? QString("<b>Display:</b> exclusive full screen, so its overlay is drawn in the game's "
                                      "picture.")
                            : QString("<b>Display:</b> windowed or borderless, so its overlay is a small window on "
                                      "top of the game."));
    const auto files = dg::findLoadMonitorFiles(app_->loadMonitorFolders());
    if (!files.loadTimes.empty()) {
        const auto times = dg::readLoadTimes(files.loadTimes);
        const fo4mx::loadmon::LoadTime *startup = nullptr, *save = nullptr;
        for (auto it = times.rbegin(); it != times.rend() && (!startup || !save); ++it) {
            if (!startup && it->kind == "start-up")
                startup = &*it;
            if (!save && it->kind == "save")
                save = &*it;
        }
        QStringList t;
        if (startup)
            t << "start-up " + qs(fo4mx::loadmon::duration(startup->ms)) + " (" + qs(startup->when) + ")";
        if (save)
            t << "save " + qs(fo4mx::loadmon::duration(save->ms)) + " (" + qs(save->when) + ")";
        if (!t.isEmpty())
            lines << "<b>Last load times:</b> " + t.join("; ").toHtmlEscaped() + ".";
    }
    if (!files.log.empty())
        lines << "<b>Newest log:</b> " + toQString(files.log).toHtmlEscaped();
    loadMonitor_->setText(lines.join("<br>"));
}

void DiagnosticsPage::removeOldLoadMonitors()
{
    std::vector<dg::InstalledLoadMonitor> old;
    for (const auto& m : app_->installedLoadMonitors())
        if (m.old)
            old.push_back(m);
    if (old.empty()) {
        QMessageBox::information(this, "Load Monitor",
                                 app_->pipeline() && app_->pipeline()->scanned()
                                     ? "No old editions are installed."
                                     : "Run Scan first: it finds the old editions your mods install.");
        return;
    }
    QStringList list;
    for (const auto& m : old)
        list << toQString(m.file);
    if (QMessageBox::question(this, "Remove old Load Monitor editions",
                              "Delete these files (and their .ini beside them)?\n\n" + list.join("\n") +
                                  "\n\nRun Scan again afterwards.") != QMessageBox::Yes)
        return;
    QStringList failed;
    for (const auto& m : old) {
        std::error_code ec;
        std::filesystem::remove(m.file, ec);
        if (ec)
            failed << toQString(m.file) + ": " + qs(ec.message());
        auto ini = m.file;
        ini.replace_extension(".ini");
        std::filesystem::remove(ini, ec);
    }
    if (!failed.isEmpty())
        QMessageBox::warning(this, "Load Monitor", "Not removed:\n" + failed.join("\n"));
    showLoadMonitorStatus();
}

void DiagnosticsPage::showInstallStatus()
{
    // Read from f4se.log of the last game start: whether F4SE loaded the recorder, or why not.
    const auto st = dg::checkRecorderInstall(app_->config().install.gamePath);
    install_->setText(QString("<b>Recorder:</b> <span style=\"color:%1\">%2</span> %3")
                          .arg(st.ok ? "#6fbf73" : "#e0a040")
                          .arg(st.ok ? "loaded" : "not loaded")
                          .arg(QString::fromStdString(st.verdict).toHtmlEscaped()));
}

} // namespace gui
