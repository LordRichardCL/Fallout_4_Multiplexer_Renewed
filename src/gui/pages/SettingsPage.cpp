#include "pages/SettingsPage.hpp"
#include "SettingsProfiles.hpp"

#include "Format.hpp"
#include "SetupDialog.hpp"
#include "Theme.hpp"
#include "widgets/BuildsDialog.hpp"
#include "widgets/Widgets.hpp"

#include "engine/VortexSupport.hpp"
#include "vfs/GameInstall.hpp"
#include "util/Platform.hpp"
#include "util/Text.hpp"

#include <cmath>
#include <QButtonGroup>
#include <QCheckBox>
#include <QComboBox>
#include <QDesktopServices>
#include <QDir>
#include <QFileDialog>
#include <QFormLayout>
#include <QInputDialog>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QRadioButton>
#include <QScrollArea>
#include <QSettings>
#include <QSpinBox>
#include <QUrl>
#include <QVBoxLayout>

namespace gui {

using fo4mx::InstallKind;

SettingsPage::SettingsPage(AppController* app, QWidget* parent) : Page(app, parent)
{
    auto* outer = new QVBoxLayout(this);
    outer->setContentsMargins(0, 0, 0, 0);
    auto* scroll = new QScrollArea;
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    outer->addWidget(scroll);
    auto* body = new QWidget;
    scroll->setWidget(body);
    auto* l = new QVBoxLayout(body);
    l->setContentsMargins(28, 24, 28, 24);
    l->setSpacing(12);

    auto* setupBtn = makeButton("Open Setup Screen", nullptr, "settings");
    auto* saveBtn = makeSaveSettingsButton();
    saveBtn->setObjectName("Primary"); // saving is this page's main action
    saveBtn->setIcon(lineIcon("check", QColor(0xea, 0xff, 0xf2), 15));
    l->addWidget(makePageHeader("Settings", "Where your game and mods are, and how analysis behaves.", {setupBtn, saveBtn},
                                "settings",
                                "Every page shares one set of settings. Changes are kept while you move between pages "
                                "and take effect once saved with Save Settings (on this page, Compilation or "
                                "Auto-Merger); saving keeps them after a restart."));

    QVBoxLayout* il = nullptr;
    auto* installBox = makeSectionCard("folder", "Installation", &il);
    auto* kinds = new QHBoxLayout;
    kinds->setSpacing(22);
    mo2_ = new QRadioButton("Mod Organizer 2");
    vortex_ = new QRadioButton("Vortex");
    standalone_ = new QRadioButton("Standalone");
    auto* group = new QButtonGroup(this);
    for (auto* r : {mo2_, vortex_, standalone_}) {
        group->addButton(r);
        kinds->addWidget(r);
    }
    kinds->addStretch();
    il->addLayout(kinds);

    mo2Rows_ = new QWidget;
    auto* mo2Form = new QFormLayout(mo2Rows_);
    mo2Form->setContentsMargins(0, 0, 0, 0);
    auto* mo2Row = pathRow(mo2Path_, true, "Folder containing ModOrganizer.ini");
    auto* findMo2 = makeButton("Find Instances", nullptr, "scan");
    static_cast<QHBoxLayout*>(mo2Row->layout())->addWidget(findMo2);
    mo2Form->addRow("MO2 instance folder", mo2Row);
    connect(findMo2, &QPushButton::clicked, this, [this] {
        const auto found = fo4mx::findMo2Instances();
        if (found.empty()) {
            QMessageBox::information(this, "Mod Organizer 2 instances",
                                     "No global Mod Organizer 2 instance for Fallout 4 was found. A portable instance is "
                                     "the folder where you installed Mod Organizer 2: browse to the folder that holds "
                                     "ModOrganizer.ini.");
            return;
        }
        QStringList items;
        for (const auto& f : found)
            items << toQString(f);
        bool ok = false;
        // Never chosen for the user, even when there is only one.
        const QString pick = QInputDialog::getItem(this, "Mod Organizer 2 instances",
                                                   QString("%1 instance(s) for Fallout 4 found. Which one do you use?")
                                                       .arg(items.size()),
                                                   items, 0, false, &ok);
        if (ok && !pick.isEmpty()) {
            mo2Path_->setText(pick);
            reloadProfiles();
        }
    });
    profile_ = new QComboBox;
    profile_->setEditable(true);
    mo2Form->addRow("Profile", profile_);
    il->addWidget(mo2Rows_);

    // Vortex: where Apply to Game copies the package for Vortex to install.
    vortexRows_ = new QWidget;
    auto* vortexForm = new QVBoxLayout(vortexRows_);
    vortexForm->setContentsMargins(0, 0, 0, 0);
    auto* vf = new QFormLayout;
    vf->setContentsMargins(0, 0, 0, 0);
    auto* dlRow = pathRow(vortexDownloads_, true, "Vortex downloads folder for Fallout 4 (…\\downloads\\fallout4)");
    auto* suggest = makeButton("Use Vortex's Default");
    auto* checkDl = makeButton("Check");
    auto* clearDl = makeButton("Clear");
    for (auto* b : {suggest, checkDl, clearDl})
        static_cast<QHBoxLayout*>(dlRow->layout())->addWidget(b);
    vf->addRow("Vortex downloads folder", dlRow);
    auto* stagingRow = pathRow(vortexStaging_, true, "Empty: the one Vortex's last deployment names");
    vf->addRow("Vortex staging folder", stagingRow);
    vortexForm->addLayout(vf);
    auto* dlHelp = new QLabel(
        "Optional. When set, Apply to Game can copy Multiplexer Output.zip here, so it appears on Vortex's "
        "Downloads page ready to install (restart Vortex if it does not show). In Vortex: Settings → Downloads shows "
        "the folder; use its \"fallout4\" subfolder. Without it, drag the zip onto Vortex's Mods page instead.");
    dlHelp->setWordWrap(true);
    dlHelp->setObjectName("OptionDescription");
    vortexForm->addWidget(dlHelp);
    auto* stagingHelp = new QLabel(
        "Where Vortex keeps each installed mod (Vortex: Settings → Mods → Mod Staging Folder). Used to export "
        "straight into Vortex as a mod, without the zip (Compilation page: Exports). Empty: the folder Vortex's last "
        "deployment names in vortex.deployment.json.");
    stagingHelp->setWordWrap(true);
    stagingHelp->setObjectName("OptionDescription");
    vortexForm->addWidget(stagingHelp);
    il->addWidget(vortexRows_);
    connect(suggest, &QPushButton::clicked, this, [this] {
        const auto folder = fo4mx::vortex::suggestedDownloadsFolder();
        if (folder.empty())
            QMessageBox::information(this, "Vortex downloads folder",
                                     "Vortex's default downloads folder for Fallout 4 was not found on this PC. Look "
                                     "it up in Vortex (Settings → Downloads) and browse to its \"fallout4\" folder.");
        else
            vortexDownloads_->setText(toQString(folder));
    });
    connect(clearDl, &QPushButton::clicked, this, [this] { vortexDownloads_->clear(); });
    connect(checkDl, &QPushButton::clicked, this, [this] {
        const auto c = fo4mx::vortex::checkDownloadsFolder(toPath(vortexDownloads_->text().trimmed()));
        QStringList lines;
        for (const auto& p : c.problems)
            lines << "\u2022 " + qs(p);
        for (const auto& n : c.notes)
            lines << "\u2022 " + qs(n);
        if (c.ok())
            QMessageBox::information(this, "Vortex downloads folder",
                                     lines.isEmpty() ? QString("The folder can be used.")
                                                     : "The folder can be used. Note:\n" + lines.join("\n"));
        else
            QMessageBox::warning(this, "Vortex downloads folder", "This folder cannot be used:\n" + lines.join("\n"));
    });

    auto* form = new QFormLayout;
    auto* gameRow = pathRow(gamePath_, true, "Fallout 4 folder (contains Fallout4.exe)");
    auto* detect = makeButton("Detect", nullptr, "scan");
    static_cast<QHBoxLayout*>(gameRow->layout())->addWidget(detect);
    form->addRow("Game folder", gameRow);
    form->addRow("plugins.txt override", pathRow(pluginsFile_, false, "Optional: use this plugins.txt instead"));
    form->addRow("INI folder override", pathRow(iniDir_, true, "Optional: folder with Fallout4.ini / Fallout4Custom.ini"));
    language_ = new QComboBox;
    for (const char* lang : {"en", "fr", "de", "it", "es", "pl", "ru", "ptbr", "ja", "cn"})
        language_->addItem(lang);
    language_->setEditable(true);
    form->addRow("String table language", language_);
    runtime_ = new QComboBox;
    runtime_->addItem("Fallout 4 1.10.163 (Old Gen) — recommended", int(fo4mx::RuntimeProfile::OldGen_1_10_163));
    runtime_->addItem("Fallout 4 Next Gen (experimental)", int(fo4mx::RuntimeProfile::NextGen));
    form->addRow("Runtime profile", runtime_);
    il->addLayout(form);
    l->addWidget(installBox);

    QVBoxLayout* al = nullptr;
    l->addWidget(makeSectionCard("compile", "Analysis and compilation", &al));
    al->addWidget(makeSectionTitle("Never compile these plugins",
                                   "One plugin file name per line. These stay in the load order as they are, whatever "
                                   "their eligibility. It is the same list as the Plugins page's \"Exclude from "
                                   "compilation\" and the switches under \"Plugins to compile\" on the Compilation "
                                   "page (with \"All eligible\"): a change in any of them shows in all three."));
    {
        auto* hint = new QLabel("The same list as the switches on the Compilation page and Exclude on the Plugins page.");
        hint->setObjectName("OptionDescription");
        hint->setWordWrap(true);
        al->addWidget(hint);
    }
    excluded_ = new QPlainTextEdit;
    excluded_->setPlaceholderText("One plugin per line, e.g. MyMod.esp");
    excluded_->setMaximumHeight(90);
    al->addWidget(excluded_);
    pluginChoice_ = new QComboBox;
    pluginChoice_->addItem("Ask at each build", int(AppController::PluginChoice::Ask));
    pluginChoice_->addItem("All plugins in the load order", int(AppController::PluginChoice::All));
    pluginChoice_->addItem("Enabled plugins only", int(AppController::PluginChoice::EnabledOnly));
    al->addWidget(makeOptionRow(
        "Plugins an Update Build or Full Rebuild reads", "Saved at once.",
        "All plugins in the load order: every plugin listed in plugins.txt, enabled or not (not the outputs of a "
        "build, ghosted plugins or those kept switched off), and the plugins the last build compiled. The choice for "
        "adding mods day after day: a plugin listed but not yet enabled is built in, and Apply to Game enables it if "
        "it stays in the load order. Enabled plugins only: what the mod manager has enabled now; plugins the last "
        "build compiled and switched off are left out (you are warned first).",
        {pluginChoice_}));
    connect(pluginChoice_, &QComboBox::currentIndexChanged, this, [this] {
        if (!loading_)
            app_->setPluginChoice(static_cast<AppController::PluginChoice>(pluginChoice_->currentData().toInt()));
    });
    creationClub_ = new ToggleSwitch("Allow compiling Creation Club plugins");
    allTypes_ = new ToggleSwitch("Show field differences for record types that are not merged (slower, display only)");
    al->addWidget(makeOptionRow("Allow compiling Creation Club plugins", "Off by default: they stay in the load order.",
                                "Creation Club plugins are official content the game may check for by name. Leaving "
                                "them in the load order is the safe default; turn this on only if you know the "
                                "content does not depend on its own file.",
                                {creationClub_}));
    al->addWidget(makeOptionRow("Show field differences for every record type",
                                "Slower. Display only: nothing compiled changes.",
                                "The Conflict Centre compares values field by field for the record types that are "
                                "merged. With this on it does the same for the other types too, so you can read their "
                                "differences.",
                                {allTypes_}));

    QVBoxLayout* pl = nullptr;
    l->addWidget(makeSectionCard("settings", "Profiles", &pl));
    {
        profiles_ = new QComboBox;
        profiles_->setObjectName("settingsProfiles");
        profiles_->setMinimumWidth(220);
        auto* saveAs = makeButton("Save As…");
        saveAs->setObjectName("profileSaveAs");
        auto* use = makeButton("Use", nullptr, "check");
        use->setObjectName("profileUse");
        auto* del = makeButton("Delete");
        auto* exportBtn = makeButton("Export…");
        auto* importBtn = makeButton("Import…");
        pl->addWidget(makeOptionRow(
            "Settings profiles", "Named sets of build choices, to switch between or share.",
            "A profile keeps the build choices: the Compilation page's options and preset, the plugins never compiled "
            "or chosen, allowed back and kept from redirecting, the rules, and the diagnostics helpers. Not the "
            "installation or the folders, which belong to this PC. Use one to switch, for example, between a Safest "
            "set for a new game and an Advanced one for testing; Export writes a .json file to share or keep.",
            {profiles_, use, saveAs, del, exportBtn, importBtn}));
        profileNote_ = new QLabel;
        profileNote_->setObjectName("profileInUse");
        profileNote_->setWordWrap(true);
        pl->addWidget(profileNote_);
        auto refill = [this](const QString& select = {}) {
            profiles_->clear();
            profiles_->addItems(profiles::names());
            if (!select.isEmpty())
                profiles_->setCurrentText(select);
            else if (!profiles::inUse().isEmpty())
                profiles_->setCurrentText(profiles::inUse());
            updateProfileNote();
        };
        connect(app_, &AppController::settingsChanged, this, [this] { updateProfileNote(); });
        refill();
        auto chosen = [this] { return profiles_->currentText(); };
        auto none = [this] {
            QMessageBox::information(this, "Settings profiles", "Save a profile first (Save As…).");
        };
        connect(saveAs, &QPushButton::clicked, this, [this, refill] {
            bool ok = false;
            const QString name = profiles::cleanName(QInputDialog::getText(
                this, "Save settings profile", "Name for the current build choices:", QLineEdit::Normal,
                profiles_->currentText(), &ok));
            if (!ok || name.isEmpty())
                return;
            if (profiles::names().contains(name) &&
                QMessageBox::question(this, "Save settings profile", "Replace the profile " + name + "?") !=
                    QMessageBox::Yes)
                return;
            app_->saveSettings();
            profiles::save(name);
            refill(name);
        });
        connect(use, &QPushButton::clicked, this, [this, chosen, none, refill] {
            if (chosen().isEmpty())
                return none();
            const QString name = chosen();
            QString msg;
            if (app_->applyProfile(name, &msg)) {
                refill(name);
                QMessageBox::information(this, "Settings profiles", msg);
            } else
                QMessageBox::warning(this, "Settings profiles", msg);
        });
        connect(del, &QPushButton::clicked, this, [this, chosen, none, refill] {
            if (chosen().isEmpty())
                return none();
            if (QMessageBox::question(this, "Settings profiles", "Delete the profile " + chosen() + "?") ==
                QMessageBox::Yes) {
                profiles::remove(chosen());
                refill();
            }
        });
        connect(exportBtn, &QPushButton::clicked, this, [this, chosen, none] {
            if (chosen().isEmpty())
                return none();
            const QString file = QFileDialog::getSaveFileName(this, "Export settings profile",
                                                              chosen() + ".json", "Settings profile (*.json)");
            QString error;
            if (!file.isEmpty() && !profiles::exportTo(chosen(), file, &error))
                QMessageBox::warning(this, "Settings profiles", error);
        });
        connect(importBtn, &QPushButton::clicked, this, [this, refill] {
            const QString file =
                QFileDialog::getOpenFileName(this, "Import settings profile", {}, "Settings profile (*.json)");
            if (file.isEmpty())
                return;
            QString error;
            const QString name = profiles::importFrom(file, &error);
            if (name.isEmpty())
                QMessageBox::warning(this, "Settings profiles", error);
            else {
                refill(name);
                QMessageBox::information(this, "Settings profiles",
                                         "Imported " + name + ". Use it to switch the build choices to it.");
            }
        });
    }

    QVBoxLayout* sl = nullptr;
    l->addWidget(makeSectionCard("scan", "Scan", &sl));
    previewInactive_ = new ToggleSwitch("Also preview inactive plugins");
    askScan_ = new ToggleSwitch("Ask before each scan");
    sl->addWidget(makeOptionRow("Also preview inactive plugins",
                                "Display only: the build reads what the game loads either way.",
                                "Scans also read the plugins in Data that are not enabled, apart from the load order. "
                                "The Plugins page (Show inactive plugins) then says for each whether it would likely "
                                "compile and which active mods it would conflict with if you enabled it.",
                                {previewInactive_}));
    sl->addWidget(makeOptionRow("Ask before each scan", "Shows what the scan will read, with the counts, first.",
                                "Scan asks what to read and shows how many active and inactive plugins and archives "
                                "there are. Turn it off to scan straight away with the choice above.",
                                {askScan_}));
    connect(askScan_, &QCheckBox::toggled, this, [this](bool on) { app_->setAskBeforeScan(on); });
    autoPreCheck_ = new ToggleSwitch("Pre-Check automatically when your mods change");
    sl->addWidget(makeOptionRow(
        "Pre-Check automatically when your mods change",
        "Off: a Pre-Check button appears at the bottom instead, and you choose when to check.",
        "While the app is open it watches plugins.txt, the Data folder and the mod manager's files. When one changes "
        "(a mod installed, updated or re-sorted), Pre-Check compares the install with the last build and says whether "
        "a rebuild is needed. With this off, the status bar says \"Pre-Check is recommended\" with a Pre-Check button "
        "and nothing runs until you press it. The check at start-up runs either way.",
        {autoPreCheck_}));
    connect(autoPreCheck_, &QCheckBox::toggled, this, [this](bool on) { app_->setAutoPreCheck(on); });
    notifyDone_ = new ToggleSwitch("Tell me when a long task finishes");
    sl->addWidget(makeOptionRow(
        "Tell me when a long task finishes",
        "Flashes the taskbar button, and shows a notification when the app is in the background.",
        "For a build, export or scan that ran a minute or more: when it finishes, or stops on a question (Returning "
        "Plugins, FormID Stability, the memory check), the app's taskbar button flashes; when the window is "
        "minimised or behind another, a Windows notification says what happened. Click it to bring the app back.",
        {notifyDone_}));
    connect(notifyDone_, &QCheckBox::toggled, this, [this](bool on) { app_->setNotifyWhenDone(on); });

    QVBoxLayout* dl = nullptr;
    l->addWidget(makeSectionCard("diagnostics", "Diagnostics", &dl));
    recorder_ = new ToggleSwitch("Prepare the Diagnostic Recorder (optional F4SE plugin) with each export");
    dl->addWidget(makeOptionRow(
        "Prepare the Diagnostic Recorder with each export",
        "An optional F4SE plugin that records what happens while you play, for the Diagnostics page.",
        "MultiplexerDiagnosticRecorder.dll records a small, fixed set of events while you play (versions, F4SE's "
        "start-up, game data, new game, load and save messages, the active plugins, which F4SE plugins loaded, and "
        "whether the game exited normally) so the Diagnostics page can point to likely causes. It changes no "
        "plugin, save or game data and installs no hooks. Export puts it in Multiplexer DiagHelpers.zip, with install notes, in "
        "\"Multiplexer Output\\DiagHelpers\" (beside the package, never inside it, and a zip also when exporting "
        "straight into the mod manager); install that zip as its own mod to use it. Its logs: Documents\\My Games\\Fallout4\\F4SE\\MultiplexerDiagnosticRecorder.",
        {recorder_}));
    loadMonitor_ = new ToggleSwitch("Prepare the Load Monitor (optional F4SE plugin) with each export");
    dl->addWidget(makeOptionRow(
        "Prepare the Load Monitor with each export",
        "An optional F4SE plugin that shows what the game is loading, and says where it is when loading stops.",
        "MultiplexerLoadMonitor.dll watches the files the game opens while it starts and loads a save, shows them in "
        "a small window (or in the game's picture in exclusive full screen), and writes a log when loading goes "
        "quiet: the last files, what the threads are doing and the memory in use. It also writes how long each "
        "start-up and save load took, so the Build History can show load times per build. It changes no plugin, "
        "save or game data. Export puts it in Multiplexer DiagHelpers.zip (with the Diagnostic "
        "Recorder when that is on too), in \"Multiplexer Output\\DiagHelpers\" (beside the package, never inside it). Diagnostics reads its log; its card there also prepares it on "
        "demand.",
        {loadMonitor_}));

    // xEdit, for the second check of a build (Diagnostics -> xEdit).
    {
        auto* xf = new QFormLayout;
        xf->setContentsMargins(0, 0, 0, 0);
        xf->addRow("xEdit (FO4Edit.exe)", pathRow(xEdit_, false, "Empty: found in Mod Organizer 2's executables or near the game"));
        dl->addLayout(xf);
        connect(xEdit_, &QLineEdit::textChanged, this, [this](const QString& t) {
            if (!loading_)
                app_->setXEditPath(t);
        });
    }

    QVBoxLayout* apl = nullptr;
    l->addWidget(makeSectionCard("settings", "Appearance", &apl));
    {
        auto* size = new QComboBox;
        size->setObjectName("textSize");
        size->addItem("Normal", 1.0);
        size->addItem("Larger", 1.15);
        size->addItem("Largest", 1.3);
        const double now = theme::textScale();
        int best = 0;
        for (int i = 1; i < size->count(); ++i)
            if (std::abs(size->itemData(i).toDouble() - now) < std::abs(size->itemData(best).toDouble() - now))
                best = i;
        size->setCurrentIndex(best);
        auto* note = new QLabel;
        note->setObjectName("textSizeNote");
        note->setWordWrap(true);
        apl->addWidget(makeOptionRow("Text size", "How large the app's text is. Shows the next time the app starts.",
                                     "Every page's text, tables and the log are drawn this much larger. Use it on a "
                                     "high-resolution screen, or if the text is hard to read.",
                                     {size}));
        apl->addWidget(note);
        connect(size, &QComboBox::currentIndexChanged, this, [size, note, now](int) {
            const double v = size->currentData().toDouble();
            theme::setTextScale(v);
            note->setText(std::abs(v - now) < 0.001 ? QString()
                                                    : QString("Text size %1: restart the app to see it.")
                                                          .arg(size->currentText().toLower()));
        });
    }

    QVBoxLayout* ul = nullptr;
    l->addWidget(makeSectionCard("refresh", "Updates", &ul));
    checkUpdates_ = new ToggleSwitch("Check for a newer version when the app starts");
    checkUpdates_->setObjectName("checkUpdatesAtStart");
    auto* checkNow = makeButton("Check Now", "Secondary", "refresh");
    checkNow->setObjectName("checkUpdatesNow");
    auto* skip = skipRelease_ = makeButton("Skip This Version", "Secondary");
    skip->setObjectName("skipRelease");
    ul->addWidget(makeOptionRow(
        "Check for a newer version when the app starts",
        "At most once a day. The Dashboard says when one is out, with a link to its release page.",
        "Asks GitHub for the list of releases of Fallout 4 Multiplexer Renewed (api.github.com) and compares the "
        "newest with this version. Nothing about you, your PC or your mods is sent: only the app's name and version. "
        "Nothing is downloaded or installed; the release page has the download. Windows only.",
        {checkUpdates_}));
    updateStatus_ = new QLabel;
    updateStatus_->setObjectName("updateStatus");
    updateStatus_->setWordWrap(true);
    updateStatus_->setTextInteractionFlags(Qt::TextBrowserInteraction);
    updateStatus_->setOpenExternalLinks(true);
    auto* ub = new QHBoxLayout;
    ub->addWidget(checkNow);
    ub->addWidget(skip);
    ub->addWidget(updateStatus_, 1);
    ul->addLayout(ub);
    connect(checkUpdates_, &QCheckBox::toggled, this, [this](bool on) {
        if (!loading_)
            app_->setCheckUpdatesAtStart(on);
    });
    connect(checkNow, &QPushButton::clicked, this, [this, checkNow] {
        checkNow->setEnabled(false);
        updateStatus_->setText("Checking…");
        app_->checkForUpdates(true);
    });
    connect(skip, &QPushButton::clicked, this, [this] {
        const auto rel = app_->newerRelease();
        if (rel.tag.isEmpty())
            return;
        app_->skipRelease(rel.tag);
        showUpdateStatus();
        updateStatus_->setText(QString("%1 skipped: the Dashboard no longer mentions it. A later release will be "
                                       "shown again.")
                                   .arg(rel.tag));
    });
    connect(app_, &AppController::updateChecked, this, [this, checkNow] {
        checkNow->setEnabled(true);
        showUpdateStatus();
    });

    QVBoxLayout* ll = nullptr;
    l->addWidget(makeSectionCard("assets", "Archives", &ll));
    archiveLoader_ = new ToggleSwitch("Load compiled plugins' archives with the F4SE archive loader (requires F4SE)");
    ll->addWidget(makeOptionRow(
        "Load compiled plugins' archives with the F4SE archive loader",
        "Requires F4SE and Fallout 4 1.10.163. Lets plugins with many archives compile.",
        "Fallout 4 reads only the first 1,023 characters of the archive list in Fallout4Custom.ini, so without this "
        "plugins whose archives do not fit stay in the load order. With it, export ships MultiplexerArchiveLoader.dll "
        "and the full list in the package (Data\\F4SE\\Plugins); the loader gives the game the whole list when it "
        "starts. The game must then always be started through F4SE. Fallout 4 1.10.163 only. Its log: "
        "Documents\\My Games\\Fallout4\\F4SE\\MultiplexerArchiveLoader.log.",
        {archiveLoader_}));

    QVBoxLayout* advBody = nullptr;
    l->addWidget(makeSectionCard("settings", "Advanced", &advBody));
    auto* af = new QFormLayout;
    advBody->addLayout(af);
    threads_ = new QSpinBox;
    threads_->setRange(0, 64);
    threads_->setSpecialValueText("Automatic");
    af->addRow("Worker threads", threads_);
    af->addRow("Results database", pathRow(database_, false, "SQLite file"));
    af->addRow("Report folder", pathRow(reports_, true, "Default: next to the output plugins"));
    auto* logs = new QLabel(QString("Logs: %1").arg(toQString(fo4mx::platform::applicationDataDir() / "logs")));
    logs->setObjectName("PageSubtitle");
    logs->setTextInteractionFlags(Qt::TextSelectableByMouse);
    af->addRow(logs);

    QVBoxLayout* stl = nullptr;
    l->addWidget(makeSectionCard("folder", "Storage", &stl));
    storage_ = new QLabel;
    storage_->setObjectName("storageOverview");
    storage_->setWordWrap(true);
    storage_->setTextFormat(Qt::RichText);
    storage_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    stl->addWidget(storage_);
    auto* manage = makeButton("Manage Builds…", "Secondary", "folder");
    compact_ = makeButton("Compact Build Cache", "Secondary", "refresh");
    compact_->setObjectName("compactCache");
    compact_->setToolTip("Rewrites the build cache without the space left by entries that were replaced or emptied. "
                         "Needs about the cache's size free while it runs. The cache keeps everything it holds.");
    openBackups_ = makeButton("Open Save Backups", "Secondary", "folder");
    auto* openBackups = openBackups_;
    auto* again = makeButton("Refresh", "Secondary", "refresh");
    auto* sbr = new QHBoxLayout;
    for (auto* b : {manage, compact_, openBackups, again})
        sbr->addWidget(b);
    sbr->addStretch();
    stl->addLayout(sbr);
    connect(manage, &QPushButton::clicked, this, [this] {
        showBuildsDialog(app_, this);
        refreshStorage();
    });
    connect(compact_, &QPushButton::clicked, app_, &AppController::compactCache);
    connect(openBackups, &QPushButton::clicked, this, [this] {
        for (const auto& item : app_->storage())
            if (item.name == "Save backups") {
                std::error_code ec;
                std::filesystem::create_directories(item.path, ec);
                QDesktopServices::openUrl(QUrl::fromLocalFile(toQString(item.path)));
            }
    });
    connect(again, &QPushButton::clicked, this, &SettingsPage::refreshStorage);
    connect(app_, &AppController::taskFinished, this, [this] {
        if (isVisible())
            refreshStorage();
    });
    connect(app_, &AppController::busyChanged, compact_, [this](bool busy) { compact_->setEnabled(!busy); });

    QVBoxLayout* rl = nullptr;
    l->addWidget(makeSectionCard("refresh", "Start fresh", &rl));
    auto* reset = makeButton("Reset to Fresh State…", "Danger", "block");
    rl->addWidget(makeOptionRow("Reset to fresh state", "Forget everything this app has stored. Your outputs are kept.",
                                "Forget settings, folders, exclusions, conflict resolutions, the results database, the "
                                "build cache and the logs. Not needed after installing a new version: the app keeps what is "
                                "still valid and redoes the rest. Use it to start over from the Setup screen, or if results "
                                "still look wrong after a new Scan. The next build then scans, analyses and compiles from scratch. "
                                "Generated plugins and reports in your output folder are not deleted.",
                                {reset}));

    status_ = new QLabel;
    status_->setObjectName("PageSubtitle");
    l->addWidget(status_);
    l->addStretch();

    connect(app_, &AppController::unsavedSettingsChanged, this, [this](bool unsaved) {
        status_->setText(unsaved ? "Some settings are not saved yet: they are kept while you move between pages; "
                                   "Save Settings keeps them after a restart."
                                 : "Settings saved. Run Scan to apply installation changes.");
    });
    // Every option is written to the settings state as it changes.
    for (auto* e : {mo2Path_, gamePath_, pluginsFile_, iniDir_, vortexDownloads_, vortexStaging_, database_, reports_})
        connect(e, &QLineEdit::textChanged, this, [this] { store(); });
    connect(profile_, &QComboBox::currentTextChanged, this, [this] { store(); });
    connect(language_, &QComboBox::currentTextChanged, this, [this] { store(); });
    connect(runtime_, &QComboBox::currentIndexChanged, this, [this] { store(); });
    connect(excluded_, &QPlainTextEdit::textChanged, this, [this] { store(); });
    for (auto* c : {creationClub_, allTypes_, recorder_, loadMonitor_, archiveLoader_, previewInactive_})
        connect(c, &QCheckBox::toggled, this, [this] { store(); });
    connect(threads_, &QSpinBox::valueChanged, this, [this] { store(); });
    connect(setupBtn, &QPushButton::clicked, this, [this] {
        SetupDialog setup(app_, this);
        if (setup.exec() == QDialog::Accepted)
            status_->setText("Setup saved. Run Scan to apply installation changes.");
    });
    connect(app_, &AppController::settingsChanged, this, [this] { load(); });
    connect(reset, &QPushButton::clicked, this, [this] {
        if (app_->busy()) {
            status_->setText("Wait for the current task to finish first.");
            return;
        }
        auto answer = QMessageBox::warning(
            this, "Reset to fresh state",
            "This deletes all settings, the results database, the build cache and the logs, as if the app had just "
            "been installed.\n\nYour mods, your load order and the generated plugins in the output folder are not "
            "touched.\n\nContinue?",
            QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel);
        if (answer != QMessageBox::Yes)
            return;
        QStringList removed = app_->resetToFreshState();
        QMessageBox::information(this, "Reset to fresh state",
                                 "Removed:\n" + removed.join("\n") + "\n\nThe Setup screen opens next.");
        SetupDialog setup(app_, this);
        setup.exec();
        load();
        status_->setText("Reset complete. Run Scan to start again.");
    });
    connect(group, &QButtonGroup::buttonToggled, this, [this] {
        updateVisibility();
        store();
    });
    connect(mo2Path_, &QLineEdit::editingFinished, this, [this] { reloadProfiles(); });
    connect(detect, &QPushButton::clicked, this, [this] {
        if (auto p = fo4mx::platform::detectGamePath())
            gamePath_->setText(toQString(*p));
        else
            status_->setText("Fallout 4 was not found in the registry; please browse to it.");
    });
    load();
}

QWidget* SettingsPage::pathRow(QLineEdit*& edit, bool directory, const QString& placeholder)
{
    auto* w = new QWidget;
    auto* h = new QHBoxLayout(w);
    h->setContentsMargins(0, 0, 0, 0);
    edit = new QLineEdit;
    edit->setPlaceholderText(placeholder);
    auto* b = makeButton("Browse…");
    h->addWidget(edit, 1);
    h->addWidget(b);
    QLineEdit* target = edit;
    connect(b, &QPushButton::clicked, this, [this, target, directory] {
        QString v = directory ? QFileDialog::getExistingDirectory(this, "Select folder", target->text())
                              : QFileDialog::getSaveFileName(this, "Select file", target->text(), QString(), nullptr,
                                                             QFileDialog::DontConfirmOverwrite);
        if (!v.isEmpty()) {
            target->setText(QDir::toNativeSeparators(v));
            if (target == mo2Path_)
                reloadProfiles();
        }
    });
    return w;
}

void SettingsPage::reloadProfiles()
{
    QString current = profile_->currentText();
    profile_->clear();
    QDir dir(mo2Path_->text() + "/profiles");
    for (const auto& name : dir.entryList(QDir::Dirs | QDir::NoDotAndDotDot))
        profile_->addItem(name);
    profile_->insertItem(0, "(selected in MO2)");
    int idx = profile_->findText(current);
    profile_->setCurrentIndex(idx >= 0 ? idx : 0);
}

void SettingsPage::updateVisibility()
{
    mo2Rows_->setVisible(mo2_->isChecked());
    vortexRows_->setVisible(vortex_->isChecked());
}

void SettingsPage::refresh()
{
    load();
    refreshStorage();
    updateProfileNote();
}

void SettingsPage::refreshStorage()
{
    QString html = "<table cellspacing='0' cellpadding='3'>";
    quint64 total = 0;
    bool backups = false;
    for (const auto& item : app_->storage()) {
        total += item.bytes;
        backups = backups || item.name == "Save backups";
        html += QString("<tr><td><b>%1</b></td><td align='right'>&nbsp;&nbsp;%2&nbsp;&nbsp;</td><td>%3</td></tr>")
                    .arg(item.name.toHtmlEscaped(), toQString(fo4mx::formatBytes(item.bytes)), item.note.toHtmlEscaped());
    }
    html += QString("<tr><td><b>In all</b></td><td align='right'>&nbsp;&nbsp;%1&nbsp;&nbsp;</td><td></td></tr></table>")
                .arg(toQString(fo4mx::formatBytes(total)));
    storage_->setText(html);
    openBackups_->setVisible(backups);
    compact_->setEnabled(!app_->busy());
}

namespace {

// Sets a line edit's text unless it already says the same, so what is being typed is left alone.
void showPath(QLineEdit* e, const std::filesystem::path& p)
{
    if (toPath(e->text().trimmed()) != p)
        e->setText(toQString(p));
}

std::vector<std::string> excludedFrom(const QString& text)
{
    std::vector<std::string> out;
    for (const auto& line : text.split('\n', Qt::SkipEmptyParts))
        if (!line.trimmed().isEmpty())
            out.push_back(ss(line.trimmed()));
    return out;
}

} // namespace

void SettingsPage::showUpdateStatus()
{
    skipRelease_->setEnabled(!app_->newerRelease().tag.isEmpty());
    const auto& r = app_->lastUpdateCheck();
    const QString current = qs(fo4mx::update::currentVersion().text());
    if (app_->updateCheckRunning()) {
        updateStatus_->setText("Checking…");
        return;
    }
    if (!r.checked && r.error.empty()) {
        const auto last = QSettings().value("updates/lastCheck").toDateTime();
        updateStatus_->setText(QString("This is %1.").arg(current) +
                               (last.isValid() ? QString(" Last checked %1.").arg(last.toString("d MMM yyyy, HH:mm")) : ""));
        return;
    }
    if (!r.checked) {
        updateStatus_->setText(QString("This is %1. The check did not work: %2").arg(current, qs(r.error)));
        return;
    }
    if (const auto rel = app_->newerRelease(); !rel.tag.isEmpty())
        updateStatus_->setText(QString("This is %1. <a href=\"%2\">%3</a> is available.")
                                   .arg(current, rel.url.toHtmlEscaped(), (rel.name.isEmpty() ? rel.tag : rel.name).toHtmlEscaped()));
    else if (r.newer)
        updateStatus_->setText(QString("This is %1. %2 is available (skipped).").arg(current, qs(r.newer->tag)));
    else
        updateStatus_->setText(QString("This is %1, the newest release%2.")
                                   .arg(current, r.latest ? QString(" (%1)").arg(qs(r.latest->tag)) : QString()));
}

void SettingsPage::load()
{
    loading_ = true;
    const auto& c = app_->config();
    const auto& in = c.install;
    mo2_->setChecked(in.kind == InstallKind::ModOrganizer2);
    vortex_->setChecked(in.kind == InstallKind::Vortex);
    standalone_->setChecked(in.kind == InstallKind::Standalone);
    showPath(mo2Path_, in.mo2Path);
    reloadProfiles();
    if (!in.mo2Profile.empty()) {
        int idx = profile_->findText(qs(in.mo2Profile));
        if (idx < 0)
            profile_->addItem(qs(in.mo2Profile));
        profile_->setCurrentText(qs(in.mo2Profile));
    }
    if (in.mo2Profile.empty())
        profile_->setCurrentIndex(0);
    showPath(gamePath_, in.gamePath);
    showPath(pluginsFile_, in.pluginsFile);
    showPath(iniDir_, in.iniDirectory);
    showPath(vortexDownloads_, in.vortexDownloads);
    showPath(vortexStaging_, in.vortexStaging);
    if (ss(language_->currentText().trimmed()) != in.language)
        language_->setCurrentText(qs(in.language));
    runtime_->setCurrentIndex(runtime_->findData(int(in.runtime)));
    pluginChoice_->setCurrentIndex(pluginChoice_->findData(int(app_->pluginChoice())));
    if (excludedFrom(excluded_->toPlainText()) != c.analysis.excludedPlugins)
        excluded_->setPlainText(app_->excludedPlugins().join("\n"));
    creationClub_->setChecked(c.analysis.compileCreationClub);
    recorder_->setChecked(c.diagnosticRecorder);
    loadMonitor_->setChecked(c.loadMonitorPackage);
    archiveLoader_->setChecked(c.f4seArchiveLoader);
    allTypes_->setChecked(c.conflicts.analyseAllRecordTypes);
    previewInactive_->setChecked(c.scan.previewInactive);
    {
        QSignalBlocker b(askScan_);
        askScan_->setChecked(app_->askBeforeScan());
    }
    {
        QSignalBlocker b(autoPreCheck_);
        autoPreCheck_->setChecked(app_->autoPreCheck());
    }
    {
        QSignalBlocker b(notifyDone_);
        notifyDone_->setChecked(app_->notifyWhenDone());
    }
    threads_->setValue(static_cast<int>(c.scan.threads));
    checkUpdates_->setChecked(app_->checkUpdatesAtStart());
    xEdit_->setText(app_->xEditPath());
    showUpdateStatus();
    showPath(database_, c.databasePath);
    showPath(reports_, c.reportDirectory);
    updateVisibility();
    loading_ = false;
}

void SettingsPage::store()
{
    if (loading_)
        return;
    auto& c = app_->config();
    auto& in = c.install;
    in.kind = mo2_->isChecked() ? InstallKind::ModOrganizer2 : vortex_->isChecked() ? InstallKind::Vortex : InstallKind::Standalone;
    in.mo2Path = toPath(mo2Path_->text().trimmed());
    in.mo2Profile = profile_->currentIndex() == 0 && profile_->currentText().startsWith("(") ? std::string()
                                                                                              : ss(profile_->currentText());
    in.gamePath = toPath(gamePath_->text().trimmed());
    in.pluginsFile = toPath(pluginsFile_->text().trimmed());
    in.iniDirectory = toPath(iniDir_->text().trimmed());
    in.vortexDownloads = toPath(vortexDownloads_->text().trimmed());
    in.vortexStaging = toPath(vortexStaging_->text().trimmed());
    in.language = ss(language_->currentText().trimmed());
    in.runtime = static_cast<fo4mx::RuntimeProfile>(runtime_->currentData().toInt());
    c.analysis.excludedPlugins = excludedFrom(excluded_->toPlainText());
    c.analysis.compileCreationClub = creationClub_->isChecked();
    c.diagnosticRecorder = recorder_->isChecked();
    c.loadMonitorPackage = loadMonitor_->isChecked();
    c.f4seArchiveLoader = archiveLoader_->isChecked();
    c.conflicts.analyseAllRecordTypes = allTypes_->isChecked();
    c.scan.previewInactive = previewInactive_->isChecked();
    c.scan.threads = static_cast<unsigned>(threads_->value());
    // The results database in use changes when saved (AppController::saveSettings).
    if (!database_->text().trimmed().isEmpty())
        c.databasePath = toPath(database_->text().trimmed());
    c.reportDirectory = toPath(reports_->text().trimmed());
    app_->settingsEdited();
}

void SettingsPage::updateProfileNote()
{
    if (!profileNote_)
        return;
    const QString name = profiles::inUse();
    profileNote_->setText(name.isEmpty() ? QString()
                          : profiles::changedSinceUse()
                              ? "In use: " + name + ", with changes saved since (Save As… to keep them in it)."
                              : "In use: " + name + ".");
    profileNote_->setVisible(!name.isEmpty());
}

} // namespace gui
