#include "pages/CompilationPage.hpp"
#include "TestSessionState.hpp"
#include "diagnostics/TestSession.hpp"

#include "diagnostics/LoadMonitorLog.hpp"
#include <QStyle>
#include <QSettings>
#include "diagnostics/SaveGame.hpp"

#include "Format.hpp"
#include "models/GroupedSqlModel.hpp"
#include "models/SqlModel.hpp"
#include "Theme.hpp"
#include "widgets/MovedCellsDialog.hpp"
#include "widgets/PluginSelection.hpp"
#include "widgets/Widgets.hpp"

#include "engine/Exporter.hpp"

#include <QCheckBox>
#include <QComboBox>
#include <QDesktopServices>
#include <QDialogButtonBox>
#include <QDialog>
#include <QFileDialog>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include "engine/BuildComparison.hpp"
#include "engine/BuildHistory.hpp"
#include "util/Text.hpp"
#include <spdlog/spdlog.h>
#include <map>
#include <set>
#include <QApplication>
#include <QClipboard>
#include <QTableWidget>
#include <QPlainTextEdit>
#include <QProgressBar>
#include <QDateTime>
#include <functional>
#include <QAction>
#include <QGridLayout>
#include <QMenu>
#include <QScrollArea>
#include <QScrollBar>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QSqlQuery>
#include <QSplitter>
#include <QTabWidget>
#include <QTableView>
#include <QTreeView>
#include <QTextBrowser>
#include <QUrl>
#include <QTimer>
#include <QVBoxLayout>

namespace gui {

using fo4mx::AllocationStrategy;

namespace {
// Prefers the height of everything in it (a QScrollArea prefers at most about 24 lines), so the card shows every
// row where the window has room and shrinks to its minimum height, scrolling, where it has not.
class FullHeightScrollArea : public QScrollArea {
public:
    QSize sizeHint() const override
    {
        QSize s = QScrollArea::sizeHint();
        if (widget())
            s.setHeight(widget()->sizeHint().height() + 2 * frameWidth());
        return s;
    }
    // At least about six rows (or all of them, when fewer), measured as the rows are now (the theme sets
    // their padding).
    QSize minimumSizeHint() const override
    {
        QSize s = QScrollArea::minimumSizeHint();
        int shown = 0, rows = 0;
        if (widget())
            for (auto* row : widget()->findChildren<QWidget*>("AttentionRow", Qt::FindDirectChildrenOnly)) {
                if (rows < 6)
                    shown += row->sizeHint().height();
                ++rows;
            }
        if (rows)
            s.setHeight(std::min(shown, widget()->sizeHint().height()) + 2 * frameWidth());
        return s;
    }
};

// Scrolls up and down only: always as wide as what is in it needs, so nothing is cut off on the right.
class ColumnScrollArea : public QScrollArea {
public:
    QSize minimumSizeHint() const override
    {
        QSize s = QScrollArea::minimumSizeHint();
        if (widget())
            s.setWidth(std::max(widget()->minimumSizeHint().width(), widget()->minimumWidth()) +
                       verticalScrollBar()->sizeHint().width());
        return s;
    }

protected:
    bool eventFilter(QObject* o, QEvent* e) override
    {
        if (o == widget() && e->type() == QEvent::LayoutRequest)
            updateGeometry(); // what is in it changed
        return QScrollArea::eventFilter(o, e);
    }
};

} // namespace

CompilationPage::CompilationPage(AppController* app, QWidget* parent) : Page(app, parent)
{
    auto* outer = new QVBoxLayout(this);
    outer->setContentsMargins(0, 0, 0, 0);
    outer->setSpacing(0);
    auto* l = new QVBoxLayout;
    l->setContentsMargins(28, 22, 28, 0);
    l->setSpacing(12);
    outer->addLayout(l, 1);
    compile_ = makeButton("Compile", "Big");
    compile_->setIcon(lineIcon("compile", QColor(0xea, 0xff, 0xf2), 17));
    export_ = makeButton("Export");
    export_->setIcon(lineIcon("export", theme::kText, 15));
    export_->setAccessibleName("Export Plugins");
    apply_ = makeButton("Apply to Game…");
    apply_->setIcon(lineIcon("install", theme::kText, 15));
    apply_->setToolTip("Mod Organizer 2: switch the profile's load order to the output plugins. All installs: add "
                       "compiled plugins' archives to Fallout4Custom.ini so their assets keep loading.");
    openFolder_ = new QAction("Open Folder", this);
    openFolder_->setIcon(lineIcon("folder", theme::kText, 15));
    auto* saveSettings = makeSaveSettingsButton();

    // Header: title, one line, and the presets.
    // From the least to the most change: Safest is the start for everyone, Advanced holds the risky switches.
    presets_ = new SegmentedControl({"Safest", "Recommended", "Advanced"});
    presets_->button("Safest")
        ->setToolTip("Start here. Combine compatible changes only: no patch choices, no cell merge, no previs "
                     "translation, no patch, no light outputs, broken references never written as null, and plugins "
                     "that add new quests, dialogue or NPCs kept in the load order; no placeholders, no Master "
                     "Redirection.");
    presets_->button("Recommended")
        ->setToolTip("Once a Safest build works in game: also apply your patch choices, merge cell settings, translate "
                     "previs files, compile new quests, dialogue and NPCs, and build Multiplexer_Patch.esp. Light "
                     "outputs, writing broken references as null, placeholders and Master Redirection stay off.");
    presets_->button("Advanced")
        ->setToolTip("Your own choice of switches below, including the risky ones (light outputs, placeholders, Master "
                     "Redirection, broken references as null). Test each on a new game.");
    l->addWidget(makePageHeader("Compilation", "Turns your mods into a few output plugins, with the same game data.",
                                {presets_}));

    // Until it is dismissed: the app is still being tested, so say where it is safe to try it.
    if (!QSettings().value("notice/alphaSeen", false).toBool()) {
        auto* notice = new QFrame;
        notice->setObjectName("Card");
        notice->setStyleSheet("QFrame#Card { border: 1px solid #6b5a1f; background: #1f1c10; }");
        auto* nh = new QHBoxLayout(notice);
        nh->setContentsMargins(14, 10, 14, 10);
        auto* icon = new QLabel;
        icon->setPixmap(linePixmap("warning", theme::kYellow, 18));
        nh->addWidget(icon, 0, Qt::AlignTop);
        auto* text = new QLabel(
            "<b>Alpha:</b> Multiplexer is still being tested on real load orders. Start with the <b>Safest</b> "
            "preset and a <b>new game</b>, keep your saves backed up, and use <b>Ready to Test?</b> before Apply to "
            "Game. <b>Switch Back</b> undoes Apply. <i>Recommended</i> and <i>Advanced</i> change more; try them once "
            "a Safest build works in game.");
        text->setWordWrap(true);
        nh->addWidget(text, 1);
        auto* ok = makeButton("Got it");
        nh->addWidget(ok, 0, Qt::AlignVCenter);
        connect(ok, &QPushButton::clicked, notice, [notice] {
            QSettings().setValue("notice/alphaSeen", true);
            notice->hide();
        });
        l->addWidget(notice);
    }

    auto* cols = new QHBoxLayout;
    cols->setSpacing(16);

    // ---- Options (left) ----
    auto* optionsScroll = new QScrollArea;
    optionsScroll->setWidgetResizable(true);
    optionsScroll->setFrameShape(QFrame::NoFrame);
    auto* options = new QWidget;
    optionsScroll->setWidget(options);
    auto* ol = new QVBoxLayout(options);
    ol->setContentsMargins(0, 0, 8, 12);
    ol->setSpacing(12);

    outputs_ = new QSpinBox;
    outputs_->setRange(fo4mx::CompileOptions::kMinOutputs, fo4mx::CompileOptions::kMaxOutputs);
    outputs_->setFixedWidth(70);
    prefix_ = new QLineEdit;
    prefix_->setFixedWidth(190);
    outputDir_ = new QLineEdit;
    outputDir_->setMinimumWidth(240);
    outputDir_->setPlaceholderText("Default: <game folder>\\Multiplexer Output");
    auto* browse = makeButton("Browse");
    autoOutputs_ = new ToggleSwitch("Automatic");
    autoOutputs_->setToolTip("Use the fewest output plugins whose master lists all fit (Fallout 4 allows at most 254 "
                             "masters per plugin), from 1 up to the maximum. Fewer outputs take fewer load order "
                             "slots; each one is larger. The number used is shown after Compile.");
    auto* autoLabel = new QLabel("Auto");
    autoLabel->setObjectName("OptionDescription");
    connect(autoOutputs_, &QCheckBox::toggled, outputs_, [this](bool on) { outputs_->setEnabled(!on); });
    prefix_->setPlaceholderText(QString("Default: %1").arg(fo4mx::CompileOptions::kDefaultOutputPrefix));
    auto* prefixDefault = makeButton("Default");
    prefixDefault->setToolTip(QString("Use the default name prefix, %1 (outputs %101.esp, %102.esp, …)")
                                  .arg(fo4mx::CompileOptions::kDefaultOutputPrefix));
    connect(prefixDefault, &QPushButton::clicked, this,
            [this] { prefix_->setText(fo4mx::CompileOptions::kDefaultOutputPrefix); });
    const QString outputsHelp = QString(
        "The most output plugins the compiler may create (%1 to %2). It fills them in order and starts a new one only "
        "when the current one holds about its share of the records, so a small load order uses fewer.\n\n"
        "Each output that is not ESL-flagged takes one of Fallout 4's 254 full plugin slots, shared with the plugins "
        "that stay enabled; validation stops the export if the total would pass 254. More outputs also leave fewer "
        "masters for the worldspace output (254 minus this number).\n\nAuto: " + autoOutputs_->toolTip())
                                    .arg(fo4mx::CompileOptions::kMinOutputs)
                                    .arg(fo4mx::CompileOptions::kMaxOutputs);
    outputs_->setToolTip(outputsHelp);
    prefix_->setToolTip(QString("Output plugins are named <prefix>01.esp, <prefix>02.esp, … The default is %1; "
                                "any other prefix works the same. After changing it, the earlier build's outputs keep "
                                "their old names: remove them from the game once the new build is switched on.")
                            .arg(fo4mx::CompileOptions::kDefaultOutputPrefix));
    outputDir_->setToolTip(
        "The folder that holds the exports. By default \"Multiplexer Output\" next to the game. Every export gets "
        "a folder of its own in it, \"Multiplexer Output DDMMYY HHMMSS\": its Data folder holds everything the game "
        "loads, and \"Multiplexer Output.zip\" beside it is the package for your mod manager. An export never "
        "changes an earlier one; \"Multiplexer Latest.txt\" names the latest.\n\n"
        "Advanced: a folder inside Mod Organizer 2's mods folder makes every export a mod of its own there; then "
        "compiled plugins that have archives are replaced by archive loaders instead of loose copies and INI entries.");
    selection_ = new PluginSelection(app_);
    ol->addWidget(selection_);
    QVBoxLayout* outputBody = nullptr; // light outputs are added below, once their switches exist
    {
        QVBoxLayout*& body = outputBody;
        ol->addWidget(makeSectionCard("compile", "Output", &body));
        body->addWidget(makeOptionRow("Number of output plugins", "How many plugins your mods are compiled into",
                                      outputsHelp, {outputs_, autoOutputs_, autoLabel}));
        auto* nameRow = makeOptionRow("Name", "", prefix_->toolTip(), {prefix_, prefixDefault});
        prefixDescription_ = nameRow->findChild<QLabel*>("OptionDescription");
        body->addWidget(nameRow);
        body->addWidget(makeOptionRow("Output folder", "A Mod Organizer 2 mod or any folder", outputDir_->toolTip(),
                                      {outputDir_, browse}));
        exportMode_ = new QComboBox;
        exportMode_->addItem("Package with Multiplexer Output.zip", false);
        exportMode_->addItem("Straight into the mod manager as a mod (no zip)", true);
        exportMode_->setToolTip(
            "Package (the default): every export gets \"Multiplexer Output.zip\", the one archive any mod manager "
            "installs; Apply to Game can copy it into Vortex's or Mod Organizer 2's downloads folder.\n\n"
            "Straight into the mod manager: every export is written as a mod into Mod Organizer 2's mods folder or "
            "Vortex's staging folder (set in Settings, or the one Vortex's last deployment names), and no zip is made. "
            "On a large load order that saves writing tens of gigabytes a second time, and installing them again. "
            "Mod Organizer 2: Apply to Game enables the new mod. Vortex: restart Vortex or press Refresh on its Mods "
            "page, enable the new mod and Deploy, then Apply to Game. Without a mod manager (Standalone), or while "
            "its folder is unknown, exports are the package.");
        body->addWidget(makeOptionRow("Exports", "How the export reaches your mod manager", exportMode_->toolTip(),
                                      {exportMode_}));
    }

    merge_ = new ToggleSwitch("Merge compatible edits (keyword lists, leveled lists, form lists, different fields)");
    light_ = new ToggleSwitch("ESL-flag outputs that fit the light plugin range (≤ 2048 new records)");
    merge_->setToolTip("Where two or more mods change the same record in different ways (a leveled list, keywords, "
                       "different fields), combine their changes instead of keeping only the last mod's version.");
    light_->setToolTip("An output with few enough new records (2,048 or fewer) is ESL-flagged, so it takes no full "
                       "plugin slot. Outputs with new cells or worldspaces are never ESL-flagged.");
    lightHeadroom_ = new QSpinBox;
    lightHeadroom_->setRange(0, 2000);
    lightHeadroom_->setSingleStep(50);
    lightHeadroom_->setSuffix(" records free");
    lightHeadroom_->setToolTip(
        "An output keeps its light or full state on rebuilds, because switching gives all its records other "
        "FormIDs and breaks saves. So an output is only made light when it leaves this many new records free: "
        "room for mod updates to add records without the output having to become a full plugin. Outputs that "
        "are light already are not affected.");
    translatePrevis_ = new ToggleSwitch("Translate previs files into the output's numbering");
    translatePrevis_->setToolTip(
        "A cell written to an output wins in game, so its previs file (.uvd) is read in the output's numbering. "
        "On: a translated copy is written loose. Off: the original file is used. Either way the same plugins "
        "compile: this setting only decides whether translated copies are written. The checks still run, and a "
        "previs file that cannot be translated keeps its cell's plugins out. Turn off only to compare the two in "
        "game.");
    mergeCellConfig_ = new ToggleSwitch("Merge cell configuration (lighting, location, water, regions...)");
    mergeCellConfig_->setToolTip(
        "A cell several mods change keeps the winning mod's precombine and previs data, and takes the last real "
        "change of each configuration field from the others: lighting, lighting template, location, encounter "
        "zone, music, acoustic space, image space, god rays, water, regions and the cell's flags. Like "
        "FO4CheckPrevisbines' \"Fix only Cell Config Conflicts\". Off: the winning mod's version is written as "
        "it is. Worldspaces take the same from their versions (climate, water, music, map, location...), and keep "
        "the large references the game uses today. A cell or worldspace whose winning mod stays in the load order "
        "is written, merged, to Multiplexer_Patch.esp. Every field taken is listed in the report (Cell "
        "Configuration).");
    mergeWholeTypes_ = new ToggleSwitch("Merge compatible changes in whole-record types (experimental)");
    mergeWholeTypes_->setObjectName("mergeWholeTypes");
    mergeWholeTypes_->setToolTip(
        "Some record types are compiled by taking the winning mod's version whole, so a change another mod "
        "made to a different part of the record is lost: NPCs, leveled spells, locations, encounter zones, "
        "classes and combat styles. On: their compatible changes merge field by field, as for weapons or "
        "leveled lists (an NPC keeps one mod's added perk and another's added faction). An NPC's appearance "
        "(race, head parts, hair, face morphs, tints, skin, weight) always comes whole from the last mod that "
        "changed it, so it matches the face files made from that version. Records only plugins that stay "
        "change go to Multiplexer_Patch.esp (with the patch on); records a compiled plugin changes go to the "
        "outputs. Turn it off and Update Build to go back to the winning versions. Not yet confirmed in game.");
    applyPlan_ = new ToggleSwitch("Apply the compatibility patch plan");
    applyPlan_->setToolTip(
        "Records the compatibility patch plan marks Ready (Conflict Report, \"Compatibility patch plan\") are "
        "written as their winning version plus the changes the plan carries: Green ones by default, Yellow ones "
        "you chose. Only plugins that stay hold the record: it goes to Multiplexer_Patch.esp. A compiled plugin "
        "holds it: it goes to an output. Each record is checked to hold every planned change before it is "
        "written; one that does not is written as it would be without the plan. Off: the plan is only reported.");
    brokenAsNull_ = new ToggleSwitch("Write broken references as null (lossy)");
    brokenAsNull_->setToolTip(
        "A reference that cannot be written faithfully (its master is missing, or it names a record its compiled "
        "plugin does not contain) is never guessed. Off (default): the plugin that stores it stays in the load "
        "order, so the game reads its own data unchanged (Kept Out Automatically: Broken reference). On: such "
        "references are written as null (00000000) and the plugin compiles; each is listed under Broken in "
        "Source. The game's own reading of these references is not verified, so this can lose data.");
    movePrecombined_ = new ToggleSwitch("Move precombined new cells (experimental)");
    movePrecombined_->setObjectName("movePrecombinedCells");
    movePrecombined_->setToolTip(
        "A plugin that adds a new interior cell with precombined meshes or previs data stays in the load order "
        "today: the game finds those files by the plugin's name and the cell's FormID, which compiling changes. "
        "On: the cell compiles, and its meshes and previs file are copied to the output's folders under the "
        "output's name and the cell's new FormID (the FormID inside each mesh renamed, the previs file translated; "
        "listed in Multiplexer_Precombined.tsv). Only when it can be done exactly: no \"clean\" precombines, every "
        "mesh installed and naming the cell, its own previs file, not a light output. Exterior cells still stay. "
        "Turns Translate previs files on, which it needs. Not yet confirmed in game: after Export, More → Cells to "
        "Walk Through lists each moved cell and how to get there.");
    newQuestsNpcs_ = new ToggleSwitch("Compile new quests, dialogue and NPCs");
    newQuestsNpcs_->setToolTip(
        "On (default): plugins that add new quests, dialogue, scenes or NPCs compile like any other. Their records "
        "get new FormIDs in the outputs; voice files and FaceGen (faces) are copied under the new FormIDs, "
        "start-game-enabled quests are listed in the outputs' .seq files, and scripts or configs that name the "
        "plugin are checked as for every plugin. Off: such plugins stay in the load order, which is the safest "
        "choice for quest-heavy load orders and saves in progress; overrides of quests, dialogue and NPCs still "
        "compile. Switching it off after a build is in use returns those plugins to the load order (you are asked "
        "first).");
    masterPlaceholders_ = new ToggleSwitch("Placeholders for unused masters");
    masterPlaceholders_->setToolTip(
        "A plugin that stays in the load order keeps its masters there too. Some list a master without using any "
        "of its records (common in patches). On: such a master compiles, and an empty light plugin with its name "
        "(like an archive loader) keeps the plugin that lists it loading. A master counts as unused only when "
        "none of the plugin's records overrides it, sits in its groups, or names it in a FormID; data the "
        "definitions do not describe counts as using it. Mod Organizer 2 with the output folder in the mods "
        "folder only, as for archive loaders. The Dependency Report lists every unused master either way.");
    redirectMasters_ = new ToggleSwitch("Master Redirection");
    redirectMasters_->setToolTip(
        "A plugin that stays in the load order keeps its masters there too, even frameworks that could compile. "
        "On: such a plugin gets a copy in the output, with the same name, that lists the output plugins instead "
        "of its compiled masters, every FormID translated; it loads after the outputs. Its own records keep their "
        "FormIDs, and records later plugins also change are left to them (a cell holding its references is "
        "written as the game shows it today), so the game shows what it does now. Only plugins every record of "
        "which the app describes completely (previs files of its cells are translated), that no other plugin lists as a "
        "master. The original file is never changed: switching the output mod off restores it. Mod Organizer 2 "
        "with the output folder in the mods folder only. Keep a plugin out of it from the Plugins page.");
    planPending_ = new QLabel;
    planPending_->setObjectName("Pill");
    planPending_->setStyleSheet("background:#2a2614; color:#f5c542;");
    planPending_->setToolTip("Choices waiting in the Conflicts page (Compatibility patch plan)");
    outputBody->addWidget(makeOptionRow("Light outputs", "ESL-flag outputs that fit, so they take no full plugin slot",
                                        light_->toolTip(), {light_}));
    {
        // A sub-option: only used with light outputs on.
        auto* room = makeOptionRow("Room to grow", "With light outputs: new records a new light output leaves free",
                                   lightHeadroom_->toolTip(), {lightHeadroom_});
        room->setContentsMargins(28, 0, 0, 0);
        room->setVisible(false); // shown while light outputs are on
        lightRoomRow_ = room;
        outputBody->addWidget(room);
    }
    {
        QVBoxLayout* body = nullptr;
        ol->addWidget(makeSectionCard("conflicts", "When mods change the same thing", &body));
        body->addWidget(makeOptionRow("Combine compatible changes", "Keywords, leveled lists and different fields from every mod",
                                      merge_->toolTip(), {merge_}));
        body->addWidget(makeOptionRow("Merge NPCs and other whole records", "Experimental · NPCs, leveled spells, locations and more",
                                      mergeWholeTypes_->toolTip(), {mergeWholeTypes_}));
        body->addWidget(makeOptionRow("Apply my patch choices", "Keep changes the winning mod would lose",
                                      applyPlan_->toolTip(), {planPending_, applyPlan_}));
        body->addWidget(makeOptionRow("Merge cell settings", "Lighting, water, location and regions · never precombines",
                                      mergeCellConfig_->toolTip(), {mergeCellConfig_}));
        body->addWidget(makeOptionRow("Translate previs files", "Writes copies that match the outputs' numbering",
                                      translatePrevis_->toolTip(), {translatePrevis_}));
    }
    // What may compile: each switch lets more plugins compile, and says what it would change on this load order
    // (from the last analysis).
    {
        QVBoxLayout* body = nullptr;
        ol->addWidget(makeSectionCard("dependencies", "Compile more plugins", &body));
        auto impact = [](QLabel*& label) {
            label = new QLabel;
            label->setObjectName("OptionDescription");
            label->setWordWrap(true);
            label->setContentsMargins(4, 0, 0, 4);
            label->setStyleSheet("color:#3ddc84;");
            label->hide();
            return label;
        };
        auto mo2Pill = [] {
            auto* pill = new QLabel("Mod Organizer 2");
            pill->setObjectName("Pill");
            pill->setStyleSheet("background:#142235; color:#7fb3ff;");
            pill->setToolTip("Only when the output folder is a mod inside Mod Organizer 2's mods folder");
            return pill;
        };
        body->addWidget(makeOptionRow("New quests, dialogue and NPCs", "Off keeps plugins that add them in the load order",
                                      newQuestsNpcs_->toolTip(), {newQuestsNpcs_}));
        body->addWidget(impact(questsImpact_));
        body->addWidget(makeOptionRow("Precombined new cells", "Move their meshes and previs files to the output (interior cells; experimental)",
                                      movePrecombined_->toolTip(), {movePrecombined_}));
        body->addWidget(impact(precombinedImpact_));
        body->addWidget(makeOptionRow("Placeholders for unused masters",
                                      "Compile masters that plugins staying in the load order only list, without using them",
                                      masterPlaceholders_->toolTip(), {mo2Pill(), masterPlaceholders_}));
        body->addWidget(impact(placeholdersImpact_));
        body->addWidget(makeOptionRow("Master Redirection",
                                      "Compile frameworks that a plugin staying in the load order uses (it stays as a copy)",
                                      redirectMasters_->toolTip(), {mo2Pill(), redirectMasters_}));
        body->addWidget(impact(redirectImpact_));
    }

    patch_ = new ToggleSwitch("Build Multiplexer_Patch.esp for plugins that stay in the load order");
    patchOnly_ = new ToggleSwitch("Patch only: compile no plugins");
    const QString patchHelp = "Like a Bashed Patch: where last-plugin-wins would drop edits (leveled lists, form "
                              "lists, keywords, different fields), the patch carries the merged record. It only "
                              "overrides existing records, so it is always ESL-flagged and adds no FormIDs. It must "
                              "load last.";
    patch_->setToolTip(patchHelp);
    patchSection_ = new CollapsibleSection("validation", "Patch");
    patchSection_->body()->addWidget(makeOptionRow("Build Multiplexer_Patch.esp",
                                                   "Merged records for the plugins that stay in your load order",
                                                   patchHelp, {patch_}));
    patchSection_->body()->addWidget(makeOptionRow("Patch only", "Build only the patch: compile no plugins",
                                                   "Compile no plugins: only Multiplexer_Patch.esp is built, for the "
                                                   "load order as it is.",
                                                   {patchOnly_}));
    ol->addWidget(patchSection_);

    strategy_ = new QComboBox;
    strategy_->addItem("Balanced size (recommended)", int(AllocationStrategy::Balanced));
    strategy_->addItem("Grouped by record type", int(AllocationStrategy::ByRecordType));
    strategy_->addItem("Balanced, with my rules", int(AllocationStrategy::UserDefined));
    strategy_->setItemData(0, "Fills the outputs one after another to about the same size, in dependency order.",
                           Qt::ToolTipRole);
    strategy_->setItemData(1, "Gives each group of record types (items, NPCs, quests, world, …) its own outputs.",
                           Qt::ToolTipRole);
    strategy_->setItemData(2, "Balanced size, then your rules send record types or mods to the output you name.",
                           Qt::ToolTipRole);
    strategy_->setMinimumWidth(240);
    strategyNote_ = new QLabel;
    strategyNote_->setObjectName("OptionDescription");
    strategyNote_->setWordWrap(true);
    rules_ = new QPlainTextEdit;
    rules_->setPlaceholderText("One rule per line: PATTERN=OUTPUT\nWEAP=3\nMyWeaponPack.esp=5");
    rules_->setMaximumHeight(90);
    const QString allocationHelp =
        "Whatever the strategy: a record always goes into the same or a later output than the new records it "
        "references; cells, worldspaces and quests with dialogue go together into the last outputs; and records keep "
        "the output they had in the previous build when its FormID map is in the output folder. The strategy changes "
        "how records are spread, not what the game sees.";
    advancedSection_ = new CollapsibleSection("records", "Advanced");
    advancedSection_->body()->addWidget(
        makeOptionRow("Record allocation", "How records are spread over the outputs", allocationHelp, {strategy_}));
    advancedSection_->body()->addWidget(strategyNote_);
    advancedSection_->body()->addWidget(rules_);
    auto* lossy = new QLabel("lossy");
    lossy->setObjectName("Pill");
    lossy->setStyleSheet("background:#2a1616; color:#ff5c5c;");
    advancedSection_->body()->addWidget(makeOptionRow("Write broken references as null",
                                                      "Lets plugins with broken references compile",
                                                      brokenAsNull_->toolTip(), {lossy, brokenAsNull_}));
    ol->addWidget(advancedSection_);

    auto* installSection = new CollapsibleSection("install", "How to install");
    installNote_ = new QLabel;
    installNote_->setObjectName("OptionDescription");
    installNote_->setWordWrap(true);
    installNote_->setTextFormat(Qt::RichText);
    outputsNote_ = new QLabel;
    outputsNote_->setObjectName("OptionDescription");
    outputsNote_->setWordWrap(true);
    installSection->body()->setSpacing(8);
    installSection->body()->addWidget(installNote_);
    installSection->body()->addWidget(outputsNote_);
    installSection->setSummary("after Export, for your mod manager");
    ol->addWidget(installSection);
    auto updateOutputsNote = [this] {
        const QString count = autoOutputs_->isChecked() ? QString("the fewest output plugins that fit")
                                                        : QString("up to %1 output plugins").arg(outputs_->value());
        outputsNote_->setText(
            "Compiles eligible plugins into " + count + ", plus Multiplexer_Patch.esp when the patch is on. "
            "The output folder also receives the files the game finds by plugin name and FormID (voice files, FaceGen, "
            "start-game quest lists in seq\\), loose copies that keep archive winners, and the Auto-Merger's relinked "
            "scripts and configs. The Multiplexer_*.tsv files in Data are the build's records for the next build; the "
            "lists, INI line and reports next to Data are notes for you. The game reads none of them.");
    };
    connect(outputs_, &QSpinBox::valueChanged, this, updateOutputsNote);
    connect(autoOutputs_, &QCheckBox::toggled, this, updateOutputsNote);
    updateOutputsNote();
    ol->addStretch();
    cols->addWidget(optionsScroll, 5);

    // ---- Results (right) ----
    auto* results = new QWidget;
    auto* rl = new QVBoxLayout(results);
    rl->setContentsMargins(0, 0, 0, 12);
    rl->setSpacing(10);
    stages_ = new StageIndicator({"Scan", "Analyse", "Resolve", "Merge", "Rewrite", "Compile", "Validate", "Export"});
    stageCard_ = new QFrame;
    stageCard_->setObjectName("Card");
    auto* sfl = new QVBoxLayout(stageCard_);
    sfl->setContentsMargins(10, 4, 10, 4);
    sfl->addWidget(stages_);
    stageCard_->hide();
    rl->addWidget(stageCard_);

    auto* resultCard = new QFrame;
    resultCard->setObjectName("Card");
    auto* rc = new QVBoxLayout(resultCard);
    rc->setContentsMargins(18, 14, 18, 12);
    rc->setSpacing(8);
    auto* rh = new QHBoxLayout;
    auto* lb = new QLabel("Last build");
    lb->setObjectName("SectionCardTitle");
    buildPill_ = new QLabel;
    buildPill_->setObjectName("Pill");
    lastBuild_ = new QLabel;
    lastBuild_->setObjectName("OptionDescription");
    rh->addWidget(lb);
    rh->addWidget(buildPill_);
    rh->addStretch();
    rh->addWidget(lastBuild_);
    rc->addLayout(rh);
    auto* flow = new QHBoxLayout;
    flow->setSpacing(14);
    auto number = [&](QLabel*& value, const QString& caption) {
        auto* v = new QVBoxLayout;
        v->setSpacing(0);
        value = new QLabel("—");
        value->setObjectName("TileValue");
        auto* c = new QLabel(caption);
        c->setObjectName("OptionDescription");
        v->addWidget(value);
        v->addWidget(c);
        flow->addLayout(v);
    };
    auto arrow = [&] {
        auto* a = new QLabel("→");
        a->setStyleSheet(theme::scaled("color:#3ddc84; font-size:15pt;"));
        flow->addWidget(a);
    };
    number(compiledN_, "plugins compiled");
    arrow();
    number(outputsN_, "output plugins");
    arrow();
    number(recordsN_, "records written");
    flow->addStretch();
    rc->addLayout(flow);
    outputsList_ = new QWidget;
    auto* olist = new QVBoxLayout(outputsList_);
    olist->setContentsMargins(0, 0, 0, 0);
    olist->setSpacing(0);
    // In a scroll area: in a small window the rows keep their height and scroll, instead of being squeezed
    // on top of each other.
    outputsScroll_ = new FullHeightScrollArea;
    outputsScroll_->setObjectName("OutputsScroll");
    outputsScroll_->setWidget(outputsList_);
    outputsScroll_->setWidgetResizable(true);
    outputsScroll_->setFrameShape(QFrame::NoFrame);
    outputsScroll_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    outputsScroll_->setStyleSheet("QScrollArea#OutputsScroll, QScrollArea#OutputsScroll > QWidget > QWidget "
                                  "{ background: transparent; }");
    rc->addWidget(outputsScroll_);
    summary_ = new QLabel;
    summary_->setWordWrap(true);
    summary_->setObjectName("OptionDescription");
    rc->addWidget(summary_);
    auto* details = makeButton("Every record, FormID and asset: Output Details →", "LinkButton");
    details->setToolTip("The output plugins, generated records, FormID mappings and assets used, on a tab of their "
                        "own; select a record to trace it back to its source plugins.");
    connect(details, &QPushButton::clicked, this, [this] { pageTabs_->setCurrentIndex(1); });
    rc->addWidget(details, 0, Qt::AlignLeft);
    rl->addWidget(resultCard);

    auto* checks = new QHBoxLayout;
    checks->setSpacing(10);
    auto check = [&](QLabel*& value, const QString& caption, const QString& color, const QString& page) {
        auto* f = new QFrame;
        f->setObjectName("Card");
        auto* v = new QVBoxLayout(f);
        v->setContentsMargins(14, 8, 14, 8);
        v->setSpacing(0);
        auto* top = new QHBoxLayout;
        value = new QLabel("—");
        value->setObjectName("TileValue");
        value->setStyleSheet("color:" + color + ";");
        top->addWidget(value);
        top->addStretch();
        auto* open = makeButton("Open", "LinkButton");
        connect(open, &QPushButton::clicked, this, [this, page] { emit navigate(page); });
        top->addWidget(open);
        v->addLayout(top);
        auto* c = new QLabel(caption);
        c->setObjectName("OptionDescription");
        v->addWidget(c);
        checks->addWidget(f, 1);
    };
    check(errorsN_, "errors", "#3ddc84", "Validation");
    check(warningsN_, "warnings", "#f5c542", "Validation");
    check(keptN_, "plugins kept out", "#e4efe8", "Advanced Users Auto-Merger");
    rl->addLayout(checks);

    tabs_ = new QTabWidget;
    outputsView_ = new QTableView;
    outputsModel_ = new SqlModel(this);
    styleTable(outputsView_);
    outputsView_->setModel(outputsModel_);
    // The detailed tabs are grouped by plugin: collapsed groups, each expanded and sorted on its own.
    recordsView_ = new QTreeView;
    mappingsView_ = new QTreeView;
    assetsView_ = new QTreeView;
    recordsModel_ = new GroupedSqlModel(this);
    mappingsModel_ = new GroupedSqlModel(this);
    assetsModel_ = new GroupedSqlModel(this);
    styleGroupedTree(recordsView_, recordsModel_);
    styleGroupedTree(mappingsView_, mappingsModel_);
    styleGroupedTree(assetsView_, assetsModel_);
    recordsView_->setToolTip("Grouped by output plugin. Expand a plugin to see its records; click a column header to "
                             "sort the records inside each group.");
    mappingsView_->setToolTip("Grouped by the plugin the records came from. Expand a plugin to see where each of its "
                              "records went; click a column header to sort inside each group.");
    assetsView_->setToolTip("Grouped by output plugin. Expand a plugin to see the files its records use; click a "
                            "column header to sort inside each group.");
    tabs_->addTab(outputsView_, "Output Plugins");
    tabs_->addTab(recordsView_, "Generated Records");
    tabs_->addTab(mappingsView_, "FormID Mappings");
    tabs_->addTab(assetsView_, "Assets Used");
    auto* resultSplit = new QSplitter(Qt::Vertical);
    resultSplit->addWidget(tabs_);
    trace_ = new QTextBrowser;
    trace_->setHtml("<p style='color:#8aa196'>Select a generated record to trace it back to its source plugins and the "
                    "original files its meshes, materials and textures load from. Compiled plugins contain records "
                    "only; assets stay in their original mods and archives.</p>");
    resultSplit->addWidget(trace_);
    resultSplit->setStretchFactor(0, 3);
    resultSplit->setStretchFactor(1, 2);
    rl->addStretch(1);
    connect(recordsView_->selectionModel(), &QItemSelectionModel::currentRowChanged, this,
            [this](const QModelIndex& i) { showTrace(i); });
    // On a short screen the column scrolls, instead of pushing the buttons below it off the window.
    auto* resultsScroll = new ColumnScrollArea;
    resultsScroll->setWidgetResizable(true);
    resultsScroll->setFrameShape(QFrame::NoFrame);
    resultsScroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    resultsScroll->setObjectName("ResultsScroll");
    resultsScroll->viewport()->setObjectName("ResultsViewport");
    results->setObjectName("ResultsPane");
    resultsScroll->setStyleSheet("#ResultsScroll, #ResultsViewport, #ResultsPane { background: transparent; }");
    resultsScroll->setWidget(results);
    cols->addWidget(resultsScroll, 4);

    // Two tabs, each with the page's full width: the build, and what it wrote.
    pageTabs_ = new QTabWidget;
    pageTabs_->setObjectName("CompilationTabs");
    pageTabs_->setDocumentMode(true);
    auto* buildTab = new QWidget;
    auto* bt = new QVBoxLayout(buildTab);
    bt->setContentsMargins(0, 10, 0, 0);
    bt->addLayout(cols, 1);
    pageTabs_->addTab(buildTab, "Build");
    auto* detailsTab = new QWidget;
    auto* dt = new QVBoxLayout(detailsTab);
    dt->setContentsMargins(0, 10, 0, 12);
    dt->setSpacing(8);
    auto* detailsIntro = new QLabel("What the last compilation wrote: each output plugin, every generated record, "
                                    "where each source record went (FormID mappings) and the files their records use. "
                                    "Select a generated record to trace it back to its source plugins.");
    detailsIntro->setWordWrap(true);
    detailsIntro->setObjectName("OptionDescription");
    dt->addWidget(detailsIntro);
    dt->addWidget(resultSplit, 1);
    pageTabs_->addTab(detailsTab, "Output Details");
    pageTabs_->setCurrentIndex(qBound(0, QSettings().value("compilation/tab", 0).toInt(), 1));
    connect(pageTabs_, &QTabWidget::currentChanged, this,
            [](int i) { QSettings().setValue("compilation/tab", i); });
    l->addWidget(pageTabs_, 1);

    // ---- Action bar (bottom) ----
    auto* bar = new QFrame;
    bar->setObjectName("ActionBar");
    auto* rows = new QVBoxLayout(bar); // the progress above the buttons, so neither cuts the other
    rows->setContentsMargins(28, 8, 28, 10);
    rows->setSpacing(6);
    auto* bh = new QHBoxLayout;
    bh->setSpacing(10);
    pipe_ = new QLabel;
    pipe_->setTextFormat(Qt::RichText);
    pipe_->setObjectName("OptionDescription");
    rows->addWidget(pipe_);
    rows->addLayout(bh);
    bh->addStretch();
    switchBack_ = makeButton("Switch Back…");
    switchBack_->setIcon(lineIcon("refresh", theme::kText, 15));
    switchBack_->setToolTip("Undo the last Apply to Game: your load order, mod list and INI return to how they were "
                            "before it, from the backups it made. Shown only when there is something to undo.");
    switchBack_->hide();
    ready_ = makeButton("Ready to Test?");
    ready_->setIcon(lineIcon("validation", theme::kText, 15));
    ready_->setToolTip("Before Apply to Game: checks what the testing guide asks for (no validation errors, "
                       "exported, plugin slots, your newest save, F4SE and a crash logger) and says what is left.");
    testSteps_ = makeButton("Test Steps…");
    testSteps_->setObjectName("testSteps");
    testSteps_->setToolTip("The testing guide as a checklist: export, Ready to Test?, Apply, play, read the Last "
                           "Session Summary, then keep the build or Switch Back. Remembers how far you got.");
    connect(testSteps_, &QPushButton::clicked, this, &CompilationPage::showTestSteps);
    allowedBack_ = new QAction("Allowed Back…", this);
    allowedBack_->setToolTip("The plugins your last build compiled that you allowed back into the load order, with "
                             "the records saves made with that build lose for each. Untick one to stop allowing it.");
    allowedBack_->setVisible(false);
    connect(allowedBack_, &QAction::triggered, this, &CompilationPage::reviewAllowedBack);
    history_ = new QAction("Build History…", this);
    history_->setToolTip("Every build made with this app, newest first: exported or stopped, what it read and "
                         "compiled, and what changed against the build before it");
    connect(history_, &QAction::triggered, this, &CompilationPage::showBuildHistory);
    movedCells_ = new QAction("Cells to Walk Through…", this);
    movedCells_->setObjectName("movedCells");
    movedCells_->setToolTip("The new cells your latest export moved with their precombined meshes, with the console "
                            "command to visit each and a place to note what you saw.");
    movedCells_->setVisible(false);
    connect(movedCells_, &QAction::triggered, this, [this] {
        app_->syncTestBuild();
        showMovedCells(this, movedCellList());
    });
    // The way through, left to right; what is needed now and then is under More.
    auto* more = makeButton("More");
    more->setObjectName("moreActions");
    auto* moreMenu = new QMenu(more);
    moreMenu->setToolTipsVisible(true);
    for (auto* a : {openFolder_, movedCells_, history_, allowedBack_})
        moreMenu->addAction(a);
    more->setMenu(moreMenu);
    bh->insertWidget(0, saveSettings);
    bh->insertWidget(1, more);
    for (auto* b : {switchBack_, compile_, export_, ready_, apply_, testSteps_})
        bh->addWidget(b);
    connect(ready_, &QPushButton::clicked, this, [this] {
        if (needsScanFirst(ready_, "Ready to Test?"))
            return;
        auto* p = app_->pipeline();
        if (!p)
            return;
        const auto r = p->readiness(app_->newestSave());
        if (r.ready()) {
            app_->syncTestBuild();
            test_session::mark("ready");
            updateButtons(); // Apply is next
        }
        using S = fo4mx::Pipeline::ReadinessItem::State;
        QString html = theme::scaled("<p style='font-size:12pt'><b>%1</b></p><table cellspacing='0' cellpadding='5'>")
                           .arg(r.ready() ? "Ready to test." : "Not ready yet: fix what is marked ✗ first.");
        for (const auto& i : r.items) {
            const QString mark = i.state == S::Pass   ? "<span style='color:#3ddc84'>✓</span>"
                                 : i.state == S::Warn ? "<span style='color:#f2c94c'>!</span>"
                                                      : "<span style='color:#ff6b6b'>✗</span>";
            html += theme::scaled("<tr><td valign='top' style='font-size:12pt'>%1</td><td valign='top'><b>%2</b></td>"
                            "<td valign='top'>%3</td></tr>")
                        .arg(mark, QString::fromStdString(i.title).toHtmlEscaped(),
                             QString::fromStdString(i.detail).toHtmlEscaped());
        }
        html += "</table><p>Then: <b>Apply to Game</b>, start a new game, and follow the testing guide. "
                "<b>Switch Back</b> undoes Apply.</p>";
        QMessageBox box(QMessageBox::NoIcon, "Ready to test?", html, QMessageBox::Ok, this);
        box.setTextFormat(Qt::RichText);
        box.setStyleSheet("QLabel { min-width: 620px; }");
        box.exec();
    });
    // Pre-Check found changes since the build: it can still be opened, checked and applied, but not recommended.
    rebuildWarning_ = new QLabel;
    rebuildWarning_->setWordWrap(true);
    rebuildWarning_->setTextFormat(Qt::RichText);
    rebuildWarning_->setContentsMargins(28, 8, 28, 0);
    rebuildWarning_->setStyleSheet("color:#f5c542;");
    rebuildWarning_->hide();
    outer->addWidget(rebuildWarning_);
    outer->addWidget(bar);

    connect(browse, &QPushButton::clicked, this, [this] {
        QString d = QFileDialog::getExistingDirectory(this, "Output folder", outputDir_->text());
        if (!d.isEmpty())
            outputDir_->setText(d);
    });
    connect(compile_, &QPushButton::clicked, app_, &AppController::runCompile);
    connect(export_, &QPushButton::clicked, app_, &AppController::runExport);
    connect(switchBack_, &QPushButton::clicked, this, [this] {
        QString text, msg;
        if (!app_->previewSwitchBack(&text, &msg)) {
            QMessageBox::information(this, "Switch back", msg);
            updateButtons();
            return;
        }
        if (QMessageBox::question(this, "Switch back", text + "\n\nSwitch back now?") != QMessageBox::Yes)
            return;
        const bool ok = app_->switchBack(&msg);
        if (ok) {
            test_session::mark("decide");
            test_session::mark("kept", false);
        }
        if (ok)
            QMessageBox::information(this, "Switch back", msg);
        else
            QMessageBox::warning(this, "Switch back", msg);
        updateButtons();
    });
    connect(apply_, &QPushButton::clicked, this, [this] {
        if (needsScanFirst(apply_, "Apply to Game"))
            return;
        // First what will happen (nothing changes yet), then the user's confirmation.
        AppController::ApplyPreview preview;
        QString msg;
        if (!app_->previewApply(&preview, &msg)) {
            QMessageBox::warning(this, "Apply to Game", msg);
            return;
        }
        QDialog dlg(this);
        dlg.setWindowTitle("Apply to Game");
        dlg.resize(780, 600);
        auto* v = new QVBoxLayout(&dlg);
        auto* intro = new QLabel(preview.ready
                                     ? "Review what will change. Every file is backed up first, and if any step "
                                       "fails everything already done is undone."
                                     : "<b>Your load order cannot be switched over yet</b> (see below)." +
                                           QString((preview.vortex || preview.mo2) && preview.directMod.isEmpty()
                                                       ? " You can still put the package where your mod manager "
                                                         "installs it from."
                                                       : ""));
        intro->setWordWrap(true);
        if (!preview.rebuildWarning.isEmpty()) {
            auto* warn = new QLabel("<b>⚠ Not recommended: Pre-Check recommends an Update Build.</b> " +
                                    preview.rebuildWarning.toHtmlEscaped() +
                                    " This build was made for your load order as it was then; applying it now may "
                                    "leave out or undo what changed. Run an Update Build first unless you know the change does not "
                                    "matter.");
            warn->setWordWrap(true);
            warn->setTextFormat(Qt::RichText);
            warn->setStyleSheet("color:#f5c542;");
            v->addWidget(warn);
        }
        v->addWidget(intro);

        // Vortex / Mod Organizer 2: the package first.
        QCheckBox* copyZip = nullptr;
        QCheckBox* enableMod = nullptr;
        QCheckBox* copyRecorder = nullptr;
        if (preview.vortex || preview.mo2) {
            const QString manager = preview.vortex ? "Vortex" : "Mod Organizer 2";
            auto* box = new QGroupBox("1. The package in " + manager);
            auto* bl = new QVBoxLayout(box);
            if (preview.mo2 && !preview.outputMod.isEmpty()) {
                // The output folder is itself a mod in MO2's mods folder: no zip needed.
                if (preview.outputModEnabled) {
                    bl->addWidget(new QLabel("The output folder is the mod \"" + preview.outputMod +
                                             "\", enabled in this profile."));
                } else {
                    enableMod = new QCheckBox("Enable the mod \"" + preview.outputMod +
                                              "\" (your output folder) in this profile");
                    enableMod->setChecked(true);
                    bl->addWidget(enableMod);
                    auto* note = new QLabel("A new entry goes to the top of the left pane (highest priority), so it "
                                            "wins every file conflict. Every other mod keeps its place and state.");
                    note->setWordWrap(true);
                    note->setStyleSheet("color: palette(placeholder-text);");
                    bl->addWidget(note);
                }
            } else if (preview.vortex && !preview.directMod.isEmpty()) {
                // Exported straight into Vortex's staging folder: the export is a mod there, no zip to install.
                auto* what = new QLabel(
                    "This export is the mod \"" + preview.directMod.toHtmlEscaped() +
                    "\" in Vortex's staging folder (no zip to install).<br>" +
                    (preview.outputsDeployed
                         ? QString("<b>Deployed:</b> the game's Data folder has this build's output plugins.")
                         : QString("<b>Not deployed yet:</b> the game's Data folder does not have this build's output "
                                   "plugins (or has another build's).")));
                what->setWordWrap(true);
                what->setTextFormat(Qt::RichText);
                bl->addWidget(what);
            } else if (!preview.zipAvailable) {
                bl->addWidget(new QLabel("This export did not write Multiplexer Output.zip. Export again."));
            } else if (preview.downloadsFolder.isEmpty() || !preview.downloadsProblem.isEmpty()) {
                auto* how = new QLabel(
                    (preview.downloadsFolder.isEmpty()
                         ? (preview.vortex ? QString("Your Vortex downloads folder is not set (Settings → Installation). ")
                                           : QString("Mod Organizer 2's downloads folder is not known. "))
                         : manager + "'s downloads folder cannot be used: " + preview.downloadsProblem + ". ") +
                    (preview.vortex ? "Drag the zip onto Vortex's Mods page instead:\n"
                                    : "Use Install a new mod from an archive in Mod Organizer 2 instead:\n") +
                    preview.zipPath);
                how->setWordWrap(true);
                how->setTextInteractionFlags(Qt::TextSelectableByMouse);
                bl->addWidget(how);
            } else {
                copyZip = new QCheckBox("Copy Multiplexer Output.zip to " + manager + "'s downloads folder");
                copyZip->setChecked(true);
                bl->addWidget(copyZip);
                auto* where = new QLabel(preview.downloadsFolder +
                                         (preview.zipInDownloads ? "\nAn archive of that name is already there: you will "
                                                                   "be asked whether to replace it or keep both."
                                                                 : QString()) +
                                         (preview.downloadsNote.isEmpty() ? QString() : "\nNote: " + preview.downloadsNote));
                where->setWordWrap(true);
                where->setStyleSheet("color: palette(placeholder-text);");
                bl->addWidget(where);
            }
            // The Diagnostic Recorder (when this export prepared it): into the same downloads folder, to be
            // installed as its own mod (always a zip, also for an export straight into the mod manager).
            const bool downloadsUsable = !preview.downloadsFolder.isEmpty() && preview.downloadsProblem.isEmpty();
            if (preview.recorderAvailable && downloadsUsable) {
                copyRecorder = new QCheckBox("Also copy the Diagnostic Recorder (Multiplexer Diagnostic Recorder.zip) to " +
                                             manager + "'s downloads folder");
                copyRecorder->setChecked(true);
                bl->addWidget(copyRecorder);
                auto* rnote = new QLabel(QString("Install it as its own mod. It records what happens while you play, for the "
                                                 "Diagnostics page, and changes nothing in the game.") +
                                         (preview.recorderInDownloads ? " The copy already there is replaced (backed up "
                                                                        "first)."
                                                                      : ""));
                rnote->setWordWrap(true);
                rnote->setStyleSheet("color: palette(placeholder-text);");
                bl->addWidget(rnote);
            } else if (preview.recorderAvailable) {
                auto* rnote = new QLabel("The Diagnostic Recorder is ready to install as its own mod: " + preview.recorderZipPath);
                rnote->setWordWrap(true);
                rnote->setTextInteractionFlags(Qt::TextSelectableByMouse);
                bl->addWidget(rnote);
            }
            const bool vortexDirect = preview.vortex && !preview.directMod.isEmpty();
            auto* steps = new QLabel(
                vortexDirect
                    ? (preview.outputsDeployed
                           ? QString("Close Vortex before switching over: it keeps plugins.txt in step with its "
                                     "Plugins page.")
                           : "In Vortex: press Refresh on the Mods page (or restart Vortex) so it lists \"" +
                                 preview.directMod +
                                 "\", enable it" +
                                 (preview.recorderAvailable
                                      ? QString(" (install the Diagnostic Recorder from the Downloads page too)")
                                      : QString()) +
                                 ", let it win every file conflict and Deploy. Then close Vortex and "
                                 "press Apply to Game again to switch your load order over.")
                : preview.vortex
                    ? QString("In Vortex: install and enable the package from the Downloads page (restart Vortex if it "
                              "is not listed)%1, let it win every file conflict and Deploy. Then close Vortex and press "
                              "Apply to Game again to switch your load order over.")
                          .arg(preview.recorderAvailable ? " and the Diagnostic Recorder" : "")
                    : "In Mod Organizer 2: install the package from the Downloads tab (or Install a new mod from an "
                      "archive), enable it and keep it at the bottom of the left pane. Then close Mod Organizer 2 and "
                      "press Apply to Game again to switch your load order over. Your mods stay enabled.");
            steps->setWordWrap(true);
            bl->addWidget(steps);
            if (preview.managerRunning) {
                auto* running = new QLabel("<b>" + manager + " is running.</b> Close it before switching your load "
                                           "order over.");
                running->setWordWrap(true);
                bl->addWidget(running);
            }
            v->addWidget(box);
            v->addWidget(new QLabel("<b>2. Switching your load order over</b>"));
        }

        auto* text = new QPlainTextEdit(preview.summary);
        text->setReadOnly(true);
        v->addWidget(text, 1);
        QCheckBox* backupSaves = nullptr;
        if (preview.offerSaveBackup) {
            backupSaves = new QCheckBox("Back up my newest saves first");
            backupSaves->setChecked(true);
            backupSaves->setToolTip(preview.saveBackup +
                                    " Only the newest five backups are kept. Copy a save back into your saves "
                                    "folder to use it again (with the load order it was made with).");
            v->addWidget(backupSaves);
        }
        QCheckBox* ghost = nullptr;
        if (preview.offerGhosting) {
            ghost = new QCheckBox(tidyPlurals(QString("Also ghost the %1 compiled plugin(s) that can be (rename Example.esp to "
                                          "Example.esp.ghost)")
                                      .arg(preview.ghostable)));
            v->addWidget(ghost);
            auto* help = new QLabel(
                "Optional. Disabling the plugins in plugins.txt is enough; ghosting also hides them from the game "
                "and from tools that might enable them again. Undo it by renaming the file back. Multiplexer still "
                "reads ghosted plugins for the next build." +
                QString(preview.vortex ? " Plugins Vortex deployed are never ghosted (Vortex would restore them)." : ""));
            help->setWordWrap(true);
            help->setStyleSheet("color: palette(placeholder-text);");
            v->addWidget(help);
            if (preview.ghostRefused > 0) {
                v->addWidget(new QLabel(tidyPlurals(QString("%1 plugin(s) will not be ghosted:").arg(preview.ghostRefused))));
                auto* details = new QPlainTextEdit(preview.ghostDetails);
                details->setReadOnly(true);
                details->setMaximumHeight(110);
                v->addWidget(details);
            }
        }
        auto* buttons = new QDialogButtonBox(QDialogButtonBox::Cancel);
        auto* go = buttons->addButton(preview.rebuildWarning.isEmpty() ? "Apply" : "Apply Anyway",
                                      QDialogButtonBox::AcceptRole);
        auto updateGo = [&] {
            go->setEnabled(preview.ready || (copyZip && copyZip->isChecked()) ||
                           (copyRecorder && copyRecorder->isChecked()));
        };
        if (enableMod)
            connect(enableMod, &QCheckBox::toggled, &dlg, updateGo);
        updateGo();
        if (copyZip)
            connect(copyZip, &QCheckBox::toggled, &dlg, updateGo);
        if (copyRecorder)
            connect(copyRecorder, &QCheckBox::toggled, &dlg, updateGo);
        v->addWidget(buttons);
        connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
        connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
        if (dlg.exec() != QDialog::Accepted)
            return;

        AppController::ApplyChoice choice;
        choice.ghost = ghost && ghost->isChecked();
        choice.copyZip = copyZip && copyZip->isChecked();
        choice.enableOutputMod = enableMod && enableMod->isChecked();
        choice.copyRecorder = copyRecorder && copyRecorder->isChecked();
        choice.backupSaves = !backupSaves || backupSaves->isChecked();
        if (choice.copyZip && preview.zipInDownloads) {
            QMessageBox ask(QMessageBox::Question, "Multiplexer Output.zip is already there",
                            "An archive named Multiplexer Output.zip is already in the downloads folder.\n\n"
                            "Replace it (the old one is backed up first), or keep both (the new one gets a "
                            "numbered name)?",
                            QMessageBox::NoButton, this);
            auto* replace = ask.addButton("Replace", QMessageBox::AcceptRole);
            auto* both = ask.addButton("Keep Both", QMessageBox::AcceptRole);
            ask.addButton(QMessageBox::Cancel);
            ask.exec();
            if (ask.clickedButton() == replace)
                choice.replaceZip = true;
            else if (ask.clickedButton() != both)
                return;
        }
        bool ok = app_->applyToProfile(choice, &msg);
        if (ok) {
            app_->syncTestBuild();
            test_session::mark("apply");
            test_session::mark("play", false); // a session played after this Apply counts, not one before it
            test_session::mark("summary", false);
            test_session::mark("decide", false);
        }
        if (ok)
            QMessageBox::information(this, "Apply to Game", msg);
        else
            QMessageBox::warning(this, "Apply to Game", msg);
    });
    connect(openFolder_, &QAction::triggered, this, [this] {
        auto* p = app_->pipeline();
        if (const auto src = p ? p->applySource() : fo4mx::Pipeline::ApplySource{})
            QDesktopServices::openUrl(QUrl::fromLocalFile(
                toQString(src.exported->packageRoot.empty() ? src.exported->directory : src.exported->packageRoot)));
        else if (const auto last = app_->latestExportFolder(); !last.empty())
            QDesktopServices::openUrl(QUrl::fromLocalFile(toQString(last))); // before a scan: the last export
    });
    connect(app_, &AppController::allowedBackReviewRequested, this, &CompilationPage::reviewAllowedBack);
    connect(app_, &AppController::buildHistoryRequested, this, [this] {
        emit navigate("Compilation");
        showBuildHistory();
    });
    connect(app_, &AppController::testStepsRequested, this, [this] {
        emit navigate("Compilation");
        showTestSteps();
    });
    // Update and Apply: the build finished, Apply to Game's review is next.
    connect(app_, &AppController::applyRequested, this, [this] {
        emit navigate("Compilation");
        updateButtons();
        if (apply_->isEnabled() && apply_->isVisible())
            apply_->click();
        else
            QMessageBox::information(this, "Update and Apply",
                                     "The build is ready, but Apply to Game is not available now" +
                                         (apply_->toolTip().isEmpty() ? QString(".") : ": " + apply_->toolTip()));
    });
    // A scan asked for by Ready to Test? or Apply to Game: continue with it.
    app_->syncTestBuild(); // a build exported by the command line since counts too
    connect(app_, &AppController::taskFinished, this, [this](const QString& task, bool ok, const QString&) {
        if (task != "Scan" || !afterScan_)
            return;
        auto* action = afterScan_;
        afterScan_ = nullptr;
        if (!ok)
            return;
        auto* p = app_->pipeline();
        if (action == apply_ && !(p && p->applySource())) {
            QMessageBox::warning(this, "Apply to Game",
                                 p && !p->restoreProblem().empty()
                                     ? QString::fromStdString(p->restoreProblem())
                                     : QString("The last export could not be reopened: Compile and Export again."));
            return;
        }
        QTimer::singleShot(0, action, [action] { action->click(); });
    });
    connect(app_, &AppController::taskStarted, this, [this](const QString& task) {
        if (task != "Check")
            stages_->reset();
        if (task == "Compile" || AppController::isBuildTask(task) || task == "Export")
            pageTabs_->setCurrentIndex(0); // its progress is on the Build tab
    });
    connect(app_, &AppController::stageStarted, stages_, &StageIndicator::activate);
    connect(app_, &AppController::taskFinished, this, [this](const QString& task, bool ok, const QString&) {
        if (task != "Check")
            stages_->finish(ok);
        updateButtons();
        if (task == "Compile" || AppController::isBuildTask(task))
            app_->config().compile.acceptFormIdChanges = false; // for one build only
        if (!ok && (task == "Compile" || AppController::isBuildTask(task)))
            reviewReturning();
    });
    connect(app_, &AppController::busyChanged, this, [this] { updateButtons(); });
    connect(app_, &AppController::settingsChanged, this, [this] { loadOptions(); });
    connect(patchOnly_, &QCheckBox::toggled, this, [this](bool on) {
        if (on)
            patch_->setChecked(true);
        patch_->setEnabled(!on);
    });
    connect(strategy_, &QComboBox::currentIndexChanged, this, [this] {
        rules_->setEnabled(strategy_->currentData().toInt() == int(AllocationStrategy::UserDefined));
        updateStrategyNote();
    });
    // Every option is written to the settings state as it changes (saved with Save Settings).
    connect(outputs_, &QSpinBox::valueChanged, this, [this] { storeOptions(); });
    connect(lightHeadroom_, &QSpinBox::valueChanged, this, [this] { storeOptions(); });
    connect(prefix_, &QLineEdit::textChanged, this, [this] { storeOptions(); });
    connect(outputDir_, &QLineEdit::textChanged, this, [this] { storeOptions(); });
    connect(strategy_, &QComboBox::currentIndexChanged, this, [this] { storeOptions(); });
    connect(exportMode_, &QComboBox::currentIndexChanged, this, [this] { storeOptions(); });
    connect(rules_, &QPlainTextEdit::textChanged, this, [this] { storeOptions(); });
    for (auto* c : {autoOutputs_, merge_, mergeWholeTypes_, light_, translatePrevis_, mergeCellConfig_, applyPlan_, brokenAsNull_, patch_,
                    patchOnly_, masterPlaceholders_, newQuestsNpcs_, redirectMasters_, movePrecombined_})
        connect(c, &QCheckBox::toggled, this, [this] {
            storeOptions();
            updateImpact();
            updatePresetState();
            updateSummaries();
        });
    connect(strategy_, &QComboBox::currentIndexChanged, this, [this] { updateSummaries(); });
    // Moving a cell's previs file needs it translated: one switch without the other would do nothing.
    connect(movePrecombined_, &QCheckBox::toggled, this, [this](bool on) {
        if (on)
            translatePrevis_->setChecked(true);
    });
    connect(translatePrevis_, &QCheckBox::toggled, this, [this](bool on) {
        if (!on)
            movePrecombined_->setChecked(false);
    });
    connect(prefix_, &QLineEdit::textChanged, this, [this] { updateSummaries(); });
    connect(presets_, &SegmentedControl::picked, this, [this](const QString& name) { applyPreset(name); });
    connect(app_, &AppController::taskStarted, this, [this](const QString& task) {
        if (task != "Check")
            stageCard_->show();
    });
    connect(app_, &AppController::busyChanged, this, [this](bool busy) {
        if (!busy)
            stageCard_->hide();
    });
    loadOptions();
}

namespace {
struct Preset {
    bool merge, plan, cells, previs, patch, patchOnly, light, brokenNull, newQuests, placeholders, redirect;
};
// Placeholders and Master Redirection are off in both: they are choices for after a first build has been tried.
const Preset kRecommended{true, true, true, true, true, false, false, false, true, false, false};
const Preset kSafest{true, false, false, false, false, false, false, false, false, false, false};
} // namespace

void CompilationPage::applyPreset(const QString& name)
{
    if (name != "Recommended" && name != "Safest") {
        updatePresetState();
        return;
    }
    const Preset& p = name == "Recommended" ? kRecommended : kSafest;
    patchOnly_->setChecked(p.patchOnly);
    merge_->setChecked(p.merge);
    applyPlan_->setChecked(p.plan);
    mergeCellConfig_->setChecked(p.cells);
    translatePrevis_->setChecked(p.previs);
    patch_->setChecked(p.patch);
    light_->setChecked(p.light);
    brokenAsNull_->setChecked(p.brokenNull);
    newQuestsNpcs_->setChecked(p.newQuests);
    masterPlaceholders_->setChecked(p.placeholders);
    redirectMasters_->setChecked(p.redirect);
    mergeWholeTypes_->setChecked(false); // experimental: in neither preset
    updatePresetState();
}

void CompilationPage::updatePresetState()
{
    if (!presets_)
        return;
    const Preset now{merge_->isChecked(),  applyPlan_->isChecked(), mergeCellConfig_->isChecked(),
                     translatePrevis_->isChecked(), patch_->isChecked(), patchOnly_->isChecked(),
                     light_->isChecked(), brokenAsNull_->isChecked(), newQuestsNpcs_->isChecked(),
                     masterPlaceholders_->isChecked(), redirectMasters_->isChecked()};
    auto same = [&](const Preset& p) {
        return !mergeWholeTypes_->isChecked() && p.merge == now.merge && p.plan == now.plan && p.cells == now.cells && p.previs == now.previs &&
               p.patch == now.patch && p.patchOnly == now.patchOnly && p.light == now.light &&
               p.brokenNull == now.brokenNull && p.newQuests == now.newQuests &&
               p.placeholders == now.placeholders && p.redirect == now.redirect;
    };
    presets_->setCurrent(same(kRecommended) ? "Recommended" : same(kSafest) ? "Safest" : "Advanced");
}

void CompilationPage::updateSummaries()
{
    if (!patchSection_)
        return;
    const QString prefix = prefix_->text().trimmed().isEmpty() ? QString(fo4mx::CompileOptions::kDefaultOutputPrefix)
                                                               : prefix_->text().trimmed();
    if (prefixDescription_) {
        prefixDescription_->setText("Outputs are named " + prefix + "01.esp, " + prefix + "02.esp…");
        prefixDescription_->show();
    }
    patchSection_->setSummary(patchOnly_->isChecked() ? "patch only: no plugins compiled"
                              : patch_->isChecked()   ? "Multiplexer_Patch.esp on"
                                                      : "no patch");
    const int strategy = strategy_->currentData().toInt();
    advancedSection_->setSummary(
        QString("%1 · broken references %2")
            .arg(strategy == int(AllocationStrategy::ByRecordType)   ? "grouped by record type"
                 : strategy == int(AllocationStrategy::UserDefined) ? "balanced with your rules"
                                                                    : "balanced allocation",
                 brokenAsNull_->isChecked() ? "written as null" : "kept"));
}

namespace {

std::vector<fo4mx::AllocationRule> parseRules(const QString& text)
{
    std::vector<fo4mx::AllocationRule> rules;
    for (const auto& line : text.split('\n', Qt::SkipEmptyParts)) {
        auto parts = line.split('=');
        if (parts.size() == 2)
            rules.push_back({ss(parts[0].trimmed()), parts[1].trimmed().toInt()});
    }
    return rules;
}

std::string prefixFrom(const QString& text)
{
    return ss(text.trimmed().isEmpty() ? QString(fo4mx::CompileOptions::kDefaultOutputPrefix) : text.trimmed());
}

} // namespace

void CompilationPage::updateStrategyNote()
{
    switch (static_cast<AllocationStrategy>(strategy_->currentData().toInt())) {
    case AllocationStrategy::Balanced:
        strategyNote_->setText(
            "Outputs are filled one after another, each with about the same amount of data (at least 2 MB), keeping "
            "records that reference each other together. Fewest cross-output masters and the most even sizes; best for "
            "almost every load order. A record's output says nothing about what kind of record it is.");
        break;
    case AllocationStrategy::ByRecordType:
        strategyNote_->setText(
            "Each group of record types (the catalogue's allocation groups: items, actors, quests, world, …) gets its "
            "own outputs, sized by how much of it there is. Easier to browse in xEdit; but outputs reference each other "
            "more, so they need more masters, and sizes are uneven. Useful when you want to inspect the result.");
        break;
    case AllocationStrategy::UserDefined:
        strategyNote_->setText(
            "Balanced size, then each rule sends matching records to the output you name: a record type (WEAP=3) or a "
            "plugin, either the record's defining plugin or a compiled plugin that changes it (MyWeaponPack.esp=5). "
            "Dependencies still win, so a record can end up later than its rule says. For keeping a mod's records "
            "together in a known output.");
        break;
    }
}

void CompilationPage::updateInstallNote()
{
    using fo4mx::InstallKind;
    const auto kind = app_->config().install.kind;
    QString how;
    if (kind == InstallKind::Vortex)
        how = "<b>Vortex:</b> after Export, press <b>Apply to Game</b>: with your Vortex downloads folder set in "
              "Settings it copies <b>Multiplexer Output.zip</b> there (or drag the zip onto Vortex's Mods page). In "
              "Vortex install and enable it, let it win every file conflict and Deploy. Then <b>close Vortex</b> and "
              "press <b>Apply to Game</b> again: it disables the compiled plugins in plugins.txt, enables the outputs "
              "and keeps the compiled mods' archives loading. Vortex reads plugins.txt back when it starts.";
    else if (kind == InstallKind::ModOrganizer2)
        how = "<b>Mod Organizer 2:</b> after Export, install <b>Multiplexer Output.zip</b> (Install a new mod from an "
              "archive), enable it and keep it at the bottom of the left pane so it wins over the original mods. Then "
              "press <b>Apply to Game</b>: it switches the profile's plugins to the outputs and keeps the compiled "
              "mods' archives loading.";
    else
        how = "<b>Manual install:</b> after Export, extract <b>Multiplexer Output.zip</b> into the game folder (its Data "
              "folder merges with the game's), disable the plugins listed in Multiplexer_DisablePlugins.txt, enable the "
              "output plugins, and press <b>Apply to Game</b> so the compiled mods' archives keep loading.";
    installNote_->setText(how + " Keep the original mods installed: only their plugins are disabled; their files "
                                "are still used.");
}

void CompilationPage::loadOptions()
{
    loading_ = true;
    const auto& c = app_->config().compile;
    outputs_->setValue(std::clamp(c.outputCount, fo4mx::CompileOptions::kMinOutputs, fo4mx::CompileOptions::kMaxOutputs));
    autoOutputs_->setChecked(c.autoOutputs);
    outputs_->setEnabled(!c.autoOutputs);
    // Text that already says the same is left as typed (a rule being written, spaces).
    if (prefixFrom(prefix_->text()) != c.outputPrefix)
        prefix_->setText(qs(c.outputPrefix));
    strategy_->setCurrentIndex(strategy_->findData(int(c.strategy)));
    const auto shown = parseRules(rules_->toPlainText());
    const bool sameRules = shown.size() == c.rules.size() &&
                           std::equal(shown.begin(), shown.end(), c.rules.begin(), [](const auto& a, const auto& b) {
                               return a.pattern == b.pattern && a.output == b.output;
                           });
    if (!sameRules) {
        QStringList rules;
        for (const auto& r : c.rules)
            rules << qs(r.pattern) + "=" + QString::number(r.output);
        rules_->setPlainText(rules.join("\n"));
    }
    rules_->setEnabled(c.strategy == AllocationStrategy::UserDefined);
    updateStrategyNote();
    updateInstallNote();
    merge_->setChecked(c.mergeCompatible);
    light_->setChecked(c.lightOutputsWhenPossible);
    lightHeadroom_->setValue(int(c.lightHeadroom));
    lightHeadroom_->setEnabled(c.lightOutputsWhenPossible);
    if (lightRoomRow_)
        lightRoomRow_->setVisible(c.lightOutputsWhenPossible);
    translatePrevis_->setChecked(c.translatePrevis);
    mergeCellConfig_->setChecked(c.mergeCellConfig);
    mergeWholeTypes_->setChecked(c.mergeWholeRecordTypes);
    applyPlan_->setChecked(c.applyPatchPlan);
    brokenAsNull_->setChecked(c.brokenReferencesAsNull);
    masterPlaceholders_->setChecked(c.unusedMasterPlaceholders);
    redirectMasters_->setChecked(c.redirectMasters);
    newQuestsNpcs_->setChecked(c.compileNewQuestsAndNpcs);
    movePrecombined_->setChecked(c.movePrecombinedCells);
    patchOnly_->setChecked(c.patchOnly);
    patch_->setChecked(c.buildPatch || c.patchOnly);
    patch_->setEnabled(!c.patchOnly);
    if (toPath(outputDir_->text().trimmed()) != app_->config().exportOptions.outputDirectory)
        outputDir_->setText(toQString(app_->config().exportOptions.outputDirectory));
    exportMode_->setCurrentIndex(app_->config().exportOptions.intoModManager ? 1 : 0);
    loading_ = false;
    updatePresetState();
    updateSummaries();
}

void CompilationPage::storeOptions()
{
    if (loading_)
        return;
    auto& c = app_->config().compile;
    c.outputCount = outputs_->value();
    c.autoOutputs = autoOutputs_->isChecked();
    c.outputPrefix = prefixFrom(prefix_->text());
    c.strategy = static_cast<AllocationStrategy>(strategy_->currentData().toInt());
    c.rules = parseRules(rules_->toPlainText());
    c.mergeCompatible = merge_->isChecked();
    c.lightOutputsWhenPossible = light_->isChecked();
    c.lightHeadroom = static_cast<uint32_t>(lightHeadroom_->value());
    lightHeadroom_->setEnabled(c.lightOutputsWhenPossible);
    if (lightRoomRow_)
        lightRoomRow_->setVisible(c.lightOutputsWhenPossible);
    c.translatePrevis = translatePrevis_->isChecked();
    c.mergeCellConfig = mergeCellConfig_->isChecked();
    c.mergeWholeRecordTypes = mergeWholeTypes_->isChecked();
    c.applyPatchPlan = applyPlan_->isChecked();
    c.brokenReferencesAsNull = brokenAsNull_->isChecked();
    c.unusedMasterPlaceholders = masterPlaceholders_->isChecked();
    c.redirectMasters = redirectMasters_->isChecked();
    c.compileNewQuestsAndNpcs = newQuestsNpcs_->isChecked();
    c.movePrecombinedCells = movePrecombined_->isChecked();
    c.patchOnly = patchOnly_->isChecked();
    c.buildPatch = c.patchOnly || patch_->isChecked();
    app_->config().exportOptions.outputDirectory = toPath(outputDir_->text().trimmed());
    app_->config().exportOptions.intoModManager = exportMode_->currentData().toBool();
    app_->settingsEdited();
}

bool CompilationPage::needsScanFirst(QPushButton* action, const QString& what)
{
    auto* p = app_->pipeline();
    if ((p && p->scanned()) || app_->busy())
        return false;
    const auto last = app_->latestExportFolder();
    const QString run = last.empty() ? QString("your last export") : toQString(last.filename());
    const auto answer = QMessageBox::question(
        this, what,
        QString("%1 works on your last export (%2). It first reads your load order (Scan), so it knows which plugins "
                "the export replaces and can check it still fits; nothing is compiled again and nothing is changed.\n\n"
                "Scan now? %1 continues when the scan finishes.")
            .arg(what, run),
        QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Yes);
    if (answer != QMessageBox::Yes)
        return true;
    afterScan_ = action;
    app_->runScan();
    return true;
}

void CompilationPage::updateButtons()
{
    bool busy = app_->busy();
    auto* p = app_->pipeline();
    bool compiled = p && p->compiledOutput();
    bool valid = compiled && p->validation() && !p->validation()->critical();
    compile_->setEnabled(!busy);
    export_->setEnabled(!busy && valid);
    const auto allowedBack = app_->config().compile.allowReturn.size();
    allowedBack_->setVisible(allowedBack > 0);
    allowedBack_->setText(QString("Allowed Back (%1)…").arg(allowedBack));
    allowedBack_->setEnabled(!busy);
    {
        std::error_code ec;
        history_->setVisible(std::filesystem::exists(historyFile(), ec));
        movedCells_->setVisible(!movedCellList().empty());
    }
    // Apply works on this session's export, or on the last build reopened after a scan (verified); before a scan,
    // on the last export folder (its buttons scan first).
    const bool applicable = p && p->applySource();
    const bool scanned = p && p->scanned();
    const auto lastExport = applicable ? std::filesystem::path() : app_->latestExportFolder();
    const bool beforeScan = !scanned && !lastExport.empty();
    export_->setToolTip(valid ? ""
                        : applicable || !lastExport.empty()
                            ? "Export writes a new build from a compilation in this session: Compile first. Your last "
                              "export is already written: Open Folder, Ready to Test? and Apply to Game use it."
                            : "Compile first; export is blocked while critical validation errors exist.");
    apply_->setEnabled(!busy && (applicable || beforeScan));
    ready_->setEnabled(!busy && (scanned || beforeScan));
    switchBack_->setVisible(app_->canSwitchBack());
    switchBack_->setEnabled(!busy);
    apply_->setToolTip(applicable ? QString()
                       : beforeScan ? "Uses your last export (" + toQString(lastExport.filename()) +
                                          "). It reads your load order first (Scan); nothing is compiled again."
                       : scanned && !p->restoreProblem().empty() ? QString::fromStdString(p->restoreProblem())
                                                                 : QString("Compile and Export first."));
    openFolder_->setEnabled(applicable || !lastExport.empty());
    const auto rebuild = applicable ? p->rebuildRecommended() : std::vector<std::string>{};
    if (!rebuild.empty()) {
        QStringList why;
        for (size_t i = 0; i < rebuild.size() && i < 20; ++i)
            why << QString::fromStdString(rebuild[i]);
        rebuildWarning_->setText(
            QString("<b>⚠ Applying this compilation is not recommended: Pre-Check recommends an Update Build.</b> %1%2 "
                    "You can still open its folder, check it with Ready to Test? and apply it.")
                .arg(QString::fromStdString(rebuild.front()).toHtmlEscaped(),
                     rebuild.size() > 1 ? tidyPlurals(QString(" (and %1 more change(s); hover for the list).").arg(rebuild.size() - 1))
                                        : QString(".")));
        rebuildWarning_->setToolTip(why.join("\n"));
    }
    rebuildWarning_->setVisible(!rebuild.empty());
    apply_->setText(rebuild.empty() ? "Apply to Game…" : "Apply to Game (not recommended)…");
    // Progress through the three steps of this page.
    auto step = [](bool done, int n, const QString& text) {
        return done ? QString("<span style='color:#3ddc84'>✓</span> %1").arg(text)
                    : QString("<span style='color:#8aa196'>%1</span> %2").arg(n).arg(text);
    };
    // The button for the step that comes next stands out; the others stay as they are.
    const bool exported = applicable || beforeScan;
    QPushButton* nextStep = !rebuild.empty() ? compile_
                            : exported       ? (test_session::done("apply")   ? compile_ // the next round
                                                : test_session::done("ready") ? apply_
                                                                              : ready_)
                            : valid          ? export_
                                             : compile_;
    for (auto* b : {compile_, export_, ready_, apply_})
        if (const char* name = b == nextStep ? "Primary" : ""; b->objectName() != name) {
            b->setObjectName(name);
            b->style()->unpolish(b);
            b->style()->polish(b);
        }
    pipe_->setText(step(compiled || applicable || beforeScan, 1, "Compiled") + "&nbsp;&nbsp;—&nbsp;&nbsp;" +
                   step(exported, 2, "Exported") + "&nbsp;&nbsp;—&nbsp;&nbsp;" +
                   step(exported && test_session::done("ready"), 3, "Ready to test") + "&nbsp;&nbsp;—&nbsp;&nbsp;" +
                   step(exported && test_session::done("apply"), 4, "Apply to game"));
}

void CompilationPage::updateImpact()
{
    if (!redirectImpact_)
        return;
    QSqlDatabase db = app_->readDb();
    auto number = [&](const QString& sql, int column = 0) -> qint64 {
        if (!db.isOpen())
            return 0;
        QSqlQuery q(db);
        return q.exec(sql) && q.next() ? q.value(column).toLongLong() : 0;
    };
    auto show = [](QLabel* label, const QString& text, bool warn = false) {
        label->setText(text);
        label->setStyleSheet(warn ? "color:#f5c542;" : "color:#3ddc84;");
        label->setVisible(!text.isEmpty());
    };
    const auto plugins = [](qint64 n) { return formatCount(n) + (n == 1 ? " plugin" : " plugins"); };
    // New quests, dialogue and NPCs.
    {
        const qint64 kept = number("SELECT COUNT(*) FROM Plugins WHERE eligibility <> 'Eligible' AND eligibility_reason "
                                   "LIKE '%Adds new quests, dialogue or NPCs%'");
        show(questsImpact_, !newQuestsNpcs_->isChecked() && kept
                                ? "Your load order: " + plugins(kept) + " stay in the load order because this is off."
                                : QString());
    }
    // Precombined new cells (stage PC2).
    {
        const qint64 kept = number("SELECT COUNT(*) FROM Plugins WHERE eligibility <> 'Eligible' AND eligibility_reason "
                                   "LIKE '%is a new cell with precombine or previs data%'");
        show(precombinedImpact_, !movePrecombined_->isChecked() && kept
                                     ? "Your load order: " + plugins(kept) +
                                           " stay for a new cell's precombines; the interior ones may compile with this on."
                                     : QString());
    }
    // Placeholders for unused masters.
    {
        const qint64 waiting = number("SELECT COUNT(*) FROM Plugins WHERE eligibility <> 'Eligible' AND "
                                      "eligibility_reason LIKE '%could compile with an empty placeholder%'");
        const qint64 notHere = number("SELECT COUNT(*) FROM Plugins WHERE eligibility <> 'Eligible' AND "
                                      "eligibility_reason LIKE '%empty placeholder%not possible here%'");
        const qint64 compiled = number("SELECT COUNT(*) FROM Plugins WHERE eligibility = 'Eligible' AND "
                                       "eligibility_reason LIKE '%empty placeholder plugin of the same name%'");
        if (masterPlaceholders_->isChecked() && notHere)
            show(placeholdersImpact_,
                 "Not possible here: the output folder must be a mod inside Mod Organizer 2's mods folder (" +
                     plugins(notHere) + " wait for it).",
                 true);
        else if (masterPlaceholders_->isChecked())
            show(placeholdersImpact_, compiled ? "Your load order: " + plugins(compiled) + " compile with a placeholder."
                                               : QString());
        else
            show(placeholdersImpact_, waiting ? "Your load order: " + plugins(waiting) + " would compile with this on."
                                              : QString());
    }
    // Master Redirection.
    {
        const qint64 holders = number("SELECT COUNT(*) FROM Plugins WHERE redirect_note LIKE 'Would free%'");
        const qint64 freed = number("SELECT COALESCE(SUM(holds_back), 0) FROM Plugins WHERE redirect_note LIKE 'Would free%'");
        const qint64 needsMo2 = number("SELECT COUNT(*) FROM Plugins WHERE redirect_note LIKE 'Possible, but needs%'");
        const qint64 redirected = number("SELECT COUNT(*) FROM Plugins WHERE eligibility_reason LIKE "
                                         "'%Redirected (Master Redirection)%'");
        if (redirectMasters_->isChecked() && redirected)
            show(redirectImpact_, "Your load order: " + plugins(redirected) +
                                      " stay as redirected copies, so the masters they use compile.");
        else if (needsMo2 && !holders)
            show(redirectImpact_,
                 "Not possible here: the output folder must be a mod inside Mod Organizer 2's mods folder (" +
                     plugins(needsMo2) + " could be redirected).",
                 true);
        else if (holders)
            show(redirectImpact_, "Your load order: " + plugins(holders) + " could be redirected, freeing " +
                                      plugins(freed) + " they hold back" +
                                      (redirectMasters_->isChecked() ? " (Analyse again to see it)." : "."));
        else
            show(redirectImpact_, QString());
    }
}

void CompilationPage::refresh()
{
    loadOptions();
    selection_->refresh();
    updateImpact();
    QSqlDatabase db = app_->readDb();
    const QString patchName = meta("patch_name");
    outputsModel_->setNumberColumns({1, 2, 3});
    outputsModel_->setBytesColumns({4});
    outputsModel_->load(db,
                        "SELECT output_name AS Plugin, record_count AS Records, new_records AS 'New FormIDs', overrides AS "
                        "Overrides, size_bytes AS Size, CASE light WHEN 1 THEN 'Yes' ELSE 'No' END AS Light, masters AS "
                        "Masters FROM CompilationGroups WHERE record_count > 0 ORDER BY output_index");
    {
        GroupedSqlModel::Spec r;
        r.groupSql = "SELECT output_plugin, COUNT(*) FROM GeneratedRecords GROUP BY output_index, output_plugin "
                     "ORDER BY output_index";
        r.rowSql = "SELECT form_id, signature, editor_id, CASE WHEN is_new = 1 THEN 'New' WHEN instr(',' || ? || ',', "
                   "',' || output_plugin || ',') > 0 THEN 'Patch' ELSE 'Override' END, CASE merged WHEN 1 THEN "
                   "'Merged' ELSE '' END, p.name, size_bytes, contributors FROM GeneratedRecords g LEFT JOIN Plugins "
                   "p ON p.id = g.winner_plugin_id WHERE g.output_plugin = ? %ORDER% LIMIT ? OFFSET ?";
        r.headers = {"FormID", "Type", "Editor ID", "Kind", "Merge", "Source Winner", "Size", "Contributors"};
        r.sortExpr = {"form_id", "signature, form_id", "editor_id", "is_new, form_id", "merged, form_id",
                      "p.name, form_id", "size_bytes", "contributors"};
        r.defaultOrder = "ORDER BY signature, form_id";
        r.rowNoun = "records";
        // The patch plugins' names, written into the row query (the group query has no placeholder).
        r.rowSql.replace("instr(',' || ? || ',',", "instr(',' || '" + QString(patchName).replace("'", "''") + "' || ',',");
        recordsModel_->setMonoColumns({0});
        recordsModel_->setBytesColumns({6});
        recordsModel_->setStatusColumns({4});
        recordsModel_->load(db, r);
    }
    {
        GroupedSqlModel::Spec m;
        m.groupSql = "SELECT source_plugin, COUNT(*) FROM FormMappings GROUP BY source_plugin ORDER BY source_plugin "
                     "COLLATE NOCASE";
        m.rowSql = "SELECT printf('%06X', source_object_id), output_plugin, printf('%06X', output_object_id), signature, "
                   "editor_id FROM FormMappings WHERE source_plugin = ? %ORDER% LIMIT ? OFFSET ?";
        m.headers = {"Source Object", "Output", "New Object", "Type", "Editor ID"};
        m.sortExpr = {"source_object_id", "output_index, output_object_id", "output_object_id",
                      "signature, source_object_id", "editor_id"};
        m.defaultOrder = "ORDER BY source_object_id";
        m.rowNoun = "records moved";
        mappingsModel_->setMonoColumns({0, 2});
        mappingsModel_->load(db, m);
    }
    {
        GroupedSqlModel::Spec a;
        a.groupSql = "SELECT output_plugin, COUNT(*) FROM RecordAssets GROUP BY output_plugin ORDER BY output_plugin";
        a.rowSql = "SELECT form_id, editor_id, asset_path, CASE WHEN found = 0 THEN 'Missing' WHEN needs_registration = 1 "
                   "THEN 'Via Archive INI' ELSE 'OK' END, role, origin_mod, archive, archive_owner, physical FROM "
                   "RecordAssets WHERE output_plugin = ? %ORDER% LIMIT ? OFFSET ?";
        a.headers = {"FormID", "Editor ID", "Asset", "Status", "Role", "Origin Mod", "Archive", "Archive Owner",
                     "Physical Path"};
        a.sortExpr = {"form_id, role", "editor_id", "asset_path", "found, needs_registration, asset_path", "role, form_id",
                      "origin_mod", "archive", "archive_owner", "physical"};
        a.defaultOrder = "ORDER BY form_id, role";
        a.rowNoun = "asset uses";
        assetsModel_->setStatusColumns({3});
        assetsModel_->load(db, a);
    }
    fitColumns(outputsView_);
    for (auto* v : {recordsView_, mappingsView_, assetsView_})
        for (int c = 0; c + 1 < v->model()->columnCount(); ++c)
            v->setColumnWidth(c, c == 0 ? 220 : 150);

    QString compiled = meta("compiled_plugins");
    QString patchText;
    if (!patchName.isEmpty())
        patchText = QString(" · %1: %2 merged records").arg(QString(patchName).replace(",", ", "),
                                                               formatCount(meta("patched_records").toLongLong()));
    if (compiled.isEmpty()) {
        summary_->setText("Not compiled yet. Options on the left are saved with your settings.");
    } else {
        QString incremental;
        if (!meta("merges_reused").isEmpty())
            incremental = QString(" · incremental: %1 override chains reused, %2 rebuilt").arg(meta("merges_reused"),
                                                                                              meta("merges_computed"));
        if (!meta("export_written").isEmpty())
            incremental += tidyPlurals(QString(" · last export: %1 plugin(s) written, %2 unchanged, %3 removed")
                               .arg(meta("export_written"), meta("export_unchanged"), meta("export_removed")));
        summary_->setText(tidyPlurals(QString("%1 plugin(s) compiled into %2 output plugin(s) · %3 record(s) written · validation: "
                                  "%4 checks, %5 warning(s), %6 error(s)%7")
                              .arg(compiled, meta("output_plugins"), formatCount(meta("compiled_records").toLongLong()),
                                   formatCount(meta("validation_pre-export_checks").toLongLong()),
                                   meta("validation_pre-export_warnings"), meta("validation_pre-export_errors"),
                                   patchText + incremental)));
    }
    // The last build after a restart: reopened (verified) or why not. Reopening needs a scan.
    if (auto* p = app_->pipeline(); !p || !p->scanned()) {
        summary_->setText(summary_->text().toHtmlEscaped() +
                          "<br>After a restart, <b>Scan</b> (Dashboard) first: the last export is reopened for Apply to "
                          "Game when its files and the load order still match it, without compiling again.");
    } else if (!p->compiledOutput()) {
        if (const auto* rb = p->restoredBuild())
            summary_->setText(summary_->text().toHtmlEscaped() +
                              tidyPlurals(QString("<br>Last build reopened: <b>%1</b> (%2 compiled plugin(s), %3 output(s)). Its files and "
                                      "the load order still match it, so Apply to Game is available without compiling "
                                      "again.%4")
                                  .arg(QString::fromStdString(rb->run).toHtmlEscaped())
                                  .arg(rb->compiled.compiledPlugins.size())
                                  .arg(rb->compiled.outputs.size())
                                  .arg(rb->notes.empty() ? QString()
                                                         : QString(" %1 change(s) since then do not affect it.")
                                                               .arg(rb->notes.size()))));
        else if (!p->restoreProblem().empty())
            summary_->setText(summary_->text().toHtmlEscaped() + "<br>" +
                              QString::fromStdString(p->restoreProblem()).toHtmlEscaped() +
                              (p->restoreDetails().empty()
                                   ? QString()
                                   : " (first: " + QString::fromStdString(p->restoreDetails().front()).toHtmlEscaped() +
                                         ")"));
    }
    fillResults();
    updateButtons();
}

void CompilationPage::reviewFormIdStability(const QString& finding)
{
    // What the change costs, from the comparison with the build in use (in memory after the compile that stopped).
    const auto* cmp = app_->pipeline() ? app_->pipeline()->comparison() : nullptr;
    QDialog dlg(this);
    dlg.setObjectName("formIdStability");
    dlg.setWindowTitle("FormIDs would change");
    dlg.resize(780, cmp ? 600 : 320); // the details take the room when there are any
    auto* l = new QVBoxLayout(&dlg);
    std::set<std::string> allowedBack;
    for (const auto& n : app_->config().compile.allowReturn)
        allowedBack.insert(fo4mx::toLower(n));
    size_t fromAllowed = 0;
    QString headline = "<b>This build stopped: saves made with your current build would lose records.</b>";
    QStringList why;
    std::map<std::string, size_t> byPlugin;
    if (cmp) {
        const size_t total = cmp->formIdChanges();
        headline = QString("<b>This build stopped: saves made with your current build would lose %1 records.</b> "
                           "A save holds each record by its FormID; these would have another FormID, or none, in the "
                           "new build.")
                       .arg(formatCount(qint64(total)));
        auto note = [&](const std::string& plugin) {
            byPlugin[plugin]++;
            if (allowedBack.count(fo4mx::toLower(plugin)))
                fromAllowed++;
        };
        for (const auto& c : cmp->moved)
            note(c.before.sourcePlugin);
        for (const auto& c : cmp->renumbered)
            note(c.before.sourcePlugin);
        for (const auto& m : cmp->removed)
            note(m.sourcePlugin);
        if (!cmp->moved.empty())
            why << QString("<b>%1 moved to another output plugin</b> — the build placed them differently (for "
                           "example more outputs than last time).")
                       .arg(formatCount(qint64(cmp->moved.size())));
        if (!cmp->renumbered.empty())
            why << QString("<b>%1 renumbered</b> in the same output plugin.").arg(formatCount(qint64(cmp->renumbered.size())));
        if (!cmp->removed.empty())
            why << QString("<b>%1 no longer in the build</b> — their plugin was removed, updated, or is back in the "
                           "load order%2.")
                       .arg(formatCount(qint64(cmp->removed.size())))
                       .arg(fromAllowed ? QString(" (%1 of all the records lost come from plugins you allowed back)")
                                              .arg(formatCount(qint64(fromAllowed)))
                                        : QString());
        std::vector<std::pair<size_t, std::string>> top;
        for (const auto& [plugin, n] : byPlugin)
            top.push_back({n, plugin});
        std::sort(top.rbegin(), top.rend());
        QStringList names;
        for (size_t i = 0; i < top.size() && i < 5; ++i)
            names << QString("%1 (%2)").arg(qs(top[i].second).toHtmlEscaped(), formatCount(qint64(top[i].first)));
        if (!names.isEmpty())
            why << "Most from: " + names.join(", ") + (top.size() > 5 ? QString(", and %1 more plugins").arg(top.size() - 5)
                                                                     : QString()) + ".";
        // The save the user plays: what it loses, by plugin (only the outputs it lists count).
        if (const auto loss = app_->pipeline()->newestSaveLoss(); !loss.empty())
            why << "<b>Your newest save:</b> " + qs(loss).toHtmlEscaped() + ".";
    } else {
        why << finding.toHtmlEscaped();
    }
    auto* intro = new QLabel(headline + "<ul><li>" + why.join("</li><li>") + "</li></ul>");
    intro->setWordWrap(true);
    intro->setTextFormat(Qt::RichText);
    l->addWidget(intro);
    l->addWidget(new QLabel("<b>What would you like to do?</b>"));
    enum class Choice { None, Anyway, Full, AllowedBack };
    Choice choice = Choice::None;
    auto option = [&](const QString& button, const QString& text, Choice c, bool primary) {
        auto* row = new QHBoxLayout;
        auto* b = new QPushButton(button);
        b->setMinimumWidth(210);
        if (primary)
            b->setDefault(true);
        connect(b, &QPushButton::clicked, &dlg, [&, c] {
            choice = c;
            dlg.accept();
        });
        auto* t = new QLabel(text);
        t->setWordWrap(true);
        row->addWidget(b, 0, Qt::AlignTop);
        row->addWidget(t, 1);
        l->addLayout(row);
    };
    if (fromAllowed > 0)
        option(QString("Review Allowed Back (%1)…").arg(app_->config().compile.allowReturn.size()),
               "Keep your saves: stop allowing the plugins that cost the most, then compile again. The build then "
               "stops on them (Returning Plugins) until what keeps them out is fixed.",
               Choice::AllowedBack, true);
    option("Full Rebuild…",
           "Starting a new game, or many records affected: build from scratch with every FormID assigned anew. Your "
           "saves can be backed up first.",
           Choice::Full, fromAllowed == 0);
    option("Accept for This Build",
           "Keep the build in use as the base, and accept that saves made with it lose these records. For this one "
           "build only; only if you will start a new game or do not mind.",
           Choice::Anyway, false);
    if (cmp) {
        auto* details = new QPlainTextEdit(qs(fo4mx::formatBuildComparison(*cmp, 200)));
        details->setReadOnly(true);
        details->setVisible(false);
        auto* toggle = new QPushButton("Show Details");
        toggle->setCheckable(true);
        connect(toggle, &QPushButton::toggled, details, [details, toggle](bool on) {
            details->setVisible(on);
            toggle->setText(on ? "Hide Details" : "Show Details");
        });
        l->addWidget(toggle, 0, Qt::AlignLeft);
        l->addWidget(details, 1);
    }
    l->addStretch(0);
    auto* buttons = new QDialogButtonBox;
    buttons->addButton("Not Now", QDialogButtonBox::RejectRole);
    connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
    l->addWidget(buttons);
    if (dlg.exec() != QDialog::Accepted)
        return;
    switch (choice) {
    case Choice::Full:
        // After this task's end: the Full Rebuild asks first and starts its own task.
        QTimer::singleShot(0, app_, &AppController::fullRebuild);
        break;
    case Choice::Anyway:
        app_->config().compile.acceptFormIdChanges = true;
        app_->runCompile();
        break;
    case Choice::AllowedBack:
        QTimer::singleShot(0, this, &CompilationPage::reviewAllowedBack);
        break;
    case Choice::None:
        break;
    }
}

void CompilationPage::reviewReturning()
{
    QSqlDatabase db = app_->readDb();
    if (!db.isOpen())
        return;
    QSqlQuery q(db);
    q.exec("SELECT plugin, message FROM ValidationResults WHERE category = 'Returning Plugins' AND severity = 'Error' "
           "ORDER BY plugin");
    std::vector<std::pair<QString, QString>> rows;
    while (q.next())
        rows.push_back({q.value(0).toString(), q.value(1).toString()});
    if (rows.empty()) {
        // Records of the build in use would get other FormIDs.
        QSqlQuery f(db);
        f.exec("SELECT message FROM ValidationResults WHERE category = 'FormID Stability' AND severity = 'Error' "
               "LIMIT 1");
        if (!f.next())
            return;
        reviewFormIdStability(f.value(0).toString());
        return;
    }
    QDialog dlg(this);
    dlg.setWindowTitle("Plugins would return to the load order");
    dlg.resize(760, 480);
    auto* l = new QVBoxLayout(&dlg);
    auto* intro = new QLabel(
        "<b>These plugins were compiled by your last build and are switched off.</b> This build cannot compile them, "
        "so they would return to the load order. Saves made with the last build hold their records under the "
        "outputs' FormIDs; with them back, those saves lose what they used of them. Tick the ones that may return, "
        "or leave them and remove or switch off what keeps them out (often a new or updated plugin that needs them "
        "as a master), then compile again.");
    intro->setWordWrap(true);
    l->addWidget(intro);
    // One tick for every plugin listed (a large load order can list hundreds).
    auto* all = new QCheckBox(QString("Tick all %1").arg(rows.size()));
    l->addWidget(all);
    auto* scroll = new QScrollArea;
    scroll->setWidgetResizable(true);
    auto* body = new QWidget;
    auto* bl = new QVBoxLayout(body);
    std::vector<std::pair<QCheckBox*, QString>> boxes;
    const std::map<std::string, size_t>* counts =
        app_->pipeline() && !app_->busy() ? &app_->pipeline()->previousRecordsBySource() : nullptr;
    for (const auto& [plugin, message] : rows) {
        QString text = plugin;
        if (counts)
            if (auto it = counts->find(fo4mx::toLower(plugin.toStdString())); it != counts->end())
                text += QString(" — saves made with your current build lose %1 record%2 of it")
                            .arg(formatCount(qint64(it->second)), it->second == 1 ? "" : "s");
        auto* box = new QCheckBox(text);
        auto* why = new QLabel(message.toHtmlEscaped());
        why->setObjectName("OptionDescription");
        why->setWordWrap(true);
        bl->addWidget(box);
        bl->addWidget(why);
        boxes.push_back({box, plugin});
    }
    bl->addStretch(1);
    scroll->setWidget(body);
    l->addWidget(scroll, 1);
    auto* buttons = new QDialogButtonBox;
    auto* allow = buttons->addButton("Allow ticked and compile again", QDialogButtonBox::AcceptRole);
    buttons->addButton("Not now", QDialogButtonBox::RejectRole);
    allow->setEnabled(false);
    // The individual ticks decide: "Tick all" shows whether every one is ticked, and the button needs one.
    auto refresh = [allow, all, &boxes] {
        const auto ticked = static_cast<size_t>(
            std::count_if(boxes.begin(), boxes.end(), [](const auto& b) { return b.first->isChecked(); }));
        allow->setEnabled(ticked > 0);
        const QSignalBlocker quiet(all);
        all->setCheckState(ticked == 0                                  ? Qt::Unchecked
                           : ticked == boxes.size() ? Qt::Checked
                                                    : Qt::PartiallyChecked);
    };
    for (auto& [box, name] : boxes)
        connect(box, &QCheckBox::toggled, allow, refresh);
    connect(all, &QCheckBox::clicked, &dlg, [&boxes, all, refresh] {
        // A click on a partly ticked box ticks everything; on a full one, clears everything.
        const bool on = all->checkState() != Qt::Unchecked;
        for (auto& [box, name] : boxes) {
            const QSignalBlocker quiet(box);
            box->setChecked(on);
        }
        refresh();
    });
    connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
    l->addWidget(buttons);
    if (dlg.exec() != QDialog::Accepted)
        return;
    auto& c = app_->config().compile;
    for (const auto& [box, name] : boxes)
        if (box->isChecked())
            c.allowReturn.push_back(name.toStdString());
    if (app_->pipeline() && !app_->busy())
        app_->pipeline()->config().compile.allowReturn = c.allowReturn;
    app_->settingsEdited();
    app_->runCompile();
}

std::filesystem::path CompilationPage::historyFile() const
{
    return fo4mx::Pipeline::buildHistoryFile(app_->pipeline() ? app_->pipeline()->config() : app_->config());
}

void CompilationPage::showBuildHistory()
{
    const auto entries = fo4mx::build_history::read(historyFile());
    QDialog dlg(this);
    dlg.setObjectName("buildHistory");
    dlg.setWindowTitle("Build history");
    dlg.resize(1100, 520);
    auto* l = new QVBoxLayout(&dlg);
    auto* intro = new QLabel(entries.empty()
                                 ? QString("No builds recorded yet. Each compilation is added here from now on.")
                                 : QString("%1 builds, newest first. <i>Moved</i>, <i>renumbered</i> and <i>removed</i> "
                                           "are the records saves made with the build before lose; a jump there "
                                           "shows when it started.")
                                       .arg(entries.size()));
    intro->setWordWrap(true);
    l->addWidget(intro);
    if (const auto note = app_->slowerBuildNote(); !note.empty()) {
        auto* slower = new QLabel(qs(note));
        slower->setObjectName("slowerBuildNote");
        slower->setWordWrap(true);
        slower->setStyleSheet("color: #f5c542;");
        l->addWidget(slower);
    }
    const QStringList headers = {"When", "Build", "Outcome", "Read", "Compiled", "Outputs", "Records",
                                 "Kept", "New", "Moved", "Renumbered", "Removed", "Returned", "Start-up",
                                 "Save load", "In play", "App"};
    // The Load Monitor's load times, given to the exported build that was in the game at the time.
    std::vector<std::time_t> exportTimes;
    std::vector<size_t> exportIndex; // entry index -> position in exportTimes (npos when not exported)
    for (const auto& e : entries) {
        exportIndex.push_back(e.outcome == "exported" ? exportTimes.size() : size_t(-1));
        if (e.outcome == "exported")
            exportTimes.push_back(e.time);
    }
    std::vector<fo4mx::diagnostics::BuildLoadTimes> loadTimes;
    if (!exportTimes.empty()) {
        const auto files = fo4mx::diagnostics::findLoadMonitorFiles(app_->loadMonitorFolders());
        if (!files.loadTimes.empty())
            loadTimes = fo4mx::diagnostics::loadTimesPerBuild(exportTimes,
                                                              fo4mx::diagnostics::readLoadTimes(files.loadTimes));
    }
    auto* table = new QTableWidget(int(entries.size()), int(headers.size()));
    table->setHorizontalHeaderLabels(headers);
    table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table->setSelectionBehavior(QAbstractItemView::SelectRows);
    table->verticalHeader()->hide();
    int r = 0;
    for (auto it = entries.rbegin(); it != entries.rend(); ++it, ++r) {
        const auto& e = *it;
        auto text = [&](int c, const QString& t, const QString& tip = {}) {
            auto* item = new QTableWidgetItem(t);
            if (!tip.isEmpty())
                item->setToolTip(tip);
            table->setItem(r, c, item);
        };
        auto num = [&](int c, size_t n, bool known = true) {
            auto* item = new QTableWidgetItem(known ? formatCount(qint64(n)) : QString("—"));
            item->setTextAlignment(Qt::AlignRight | Qt::AlignVCenter);
            table->setItem(r, c, item);
            return item;
        };
        text(0, qs(fo4mx::build_history::formatTime(e.time)));
        text(1, qs(e.kind), qs(e.pluginSources));
        text(2,
             e.outcome == "stopped" ? QString("Stopped (%1 blocking)").arg(e.blockingErrors)
             : e.outcome == "exported" ? "Exported"
                                       : "Compiled, not exported",
             qs(e.exportName));
        num(3, e.pluginsRead);
        num(4, e.pluginsCompiled);
        num(5, e.outputs);
        num(6, e.records);
        num(7, e.kept, e.compared);
        num(8, e.added, e.compared);
        for (auto [c, n] : {std::pair{9, e.moved}, std::pair{10, e.renumbered}, std::pair{11, e.removed}}) {
            auto* item = num(c, n, e.compared);
            if (e.compared && n > 0)
                item->setForeground(QColor(0xf5, 0xc5, 0x42)); // saves made with the build before lose these
        }
        num(12, e.returned, e.compared);
        const size_t entryIndex = entries.size() - 1 - size_t(r);
        const size_t ex = exportIndex[entryIndex];
        const auto* lt = ex < loadTimes.size() ? &loadTimes[ex] : nullptr;
        auto timeCell = [&](int c, size_t count, long long ms, const char* what) {
            auto* item = new QTableWidgetItem(count ? qs(fo4mx::loadmon::duration(ms)) : QString("—"));
            item->setTextAlignment(Qt::AlignRight | Qt::AlignVCenter);
            item->setToolTip(count ? QString("Typical %1 of %2 recorded by the Load Monitor while this build was "
                                             "in the game.")
                                         .arg(what)
                                         .arg(count)
                                   : QString("No %1 recorded by the Load Monitor for this build.").arg(what));
            table->setItem(r, c, item);
        };
        timeCell(13, lt ? lt->startups : 0, lt ? lt->startupMs : 0, "start-up time");
        timeCell(14, lt ? lt->saves : 0, lt ? lt->saveMs : 0, "save load time");
        timeCell(15, lt ? lt->plays : 0, lt ? lt->playMs : 0, "loading during play (doors, fast travel)");
        // Clearly slower than the exported build before it with a time of that kind: marked.
        for (int kind = 0; lt && kind < 2; ++kind) {
            const long long ms = kind == 0 ? lt->startupMs : lt->saveMs;
            if (!(kind == 0 ? lt->startups : lt->saves))
                continue;
            for (size_t i = ex; i-- > 0;) {
                const auto& before = loadTimes[i];
                if (!(kind == 0 ? before.startups : before.saves))
                    continue;
                const long long was = kind == 0 ? before.startupMs : before.saveMs;
                if (ms >= was * 5 / 4 && ms - was >= 10000) {
                    auto* item = table->item(r, 13 + kind);
                    item->setForeground(QColor(0xf5, 0xc5, 0x42));
                    item->setToolTip(item->toolTip() + QString(" Up from %1 with the build before.")
                                                           .arg(qs(fo4mx::loadmon::duration(was))));
                }
                break;
            }
        }
        text(16, qs(e.appVersion));
    }
    table->resizeColumnsToContents();
    l->addWidget(table, 1);
    // The selected build's plugins: added, updated and removed since the build before, compiled for the first
    // time, and back in the load order.
    auto* plugins = new QLabel;
    plugins->setObjectName("buildHistoryPlugins");
    plugins->setWordWrap(true);
    plugins->setTextInteractionFlags(Qt::TextSelectableByMouse);
    plugins->setMinimumHeight(60);
    plugins->setAlignment(Qt::AlignTop | Qt::AlignLeft);
    l->addWidget(plugins);
    auto showPlugins = [table, plugins, entries] {
        const int row = table->currentRow();
        if (row < 0 || row >= int(entries.size())) {
            plugins->setText("Select a build to see its plugins.");
            return;
        }
        const auto& e = entries[entries.size() - 1 - size_t(row)];
        const auto text = qs(fo4mx::build_history::formatPlugins(e)).trimmed();
        plugins->setText(text.isEmpty() ? QString("%1: no plugins added, updated, removed, compiled for the first "
                                                  "time or back in the load order recorded.")
                                              .arg(qs(fo4mx::build_history::formatTime(e.time)))
                                        : qs(fo4mx::build_history::formatTime(e.time)) + "\n" + text);
    };
    connect(table, &QTableWidget::currentCellChanged, plugins, showPlugins);
    if (!entries.empty())
        table->selectRow(0);
    showPlugins();
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Close);
    auto* copy = buttons->addButton("Copy as Text", QDialogButtonBox::ActionRole);
    connect(copy, &QPushButton::clicked, &dlg, [entries] {
        QApplication::clipboard()->setText(qs(fo4mx::build_history::format(entries, entries.size())));
    });
    connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
    l->addWidget(buttons);
    dlg.exec();
}

void CompilationPage::reviewAllowedBack()
{
    auto& allowed = app_->config().compile.allowReturn;
    if (allowed.empty() || app_->busy())
        return;
    const std::map<std::string, size_t> empty;
    QApplication::setOverrideCursor(Qt::WaitCursor);
    const auto& counts = app_->pipeline() ? app_->pipeline()->previousRecordsBySource() : empty;
    QApplication::restoreOverrideCursor();
    struct Row {
        QString name;
        size_t records = 0;
        bool known = false;
    };
    std::vector<Row> rows;
    size_t total = 0;
    for (const auto& n : allowed) {
        Row row{qs(n)};
        if (auto it = counts.find(fo4mx::toLower(n)); it != counts.end()) {
            row.records = it->second;
            row.known = true;
            total += it->second;
        }
        rows.push_back(row);
    }
    std::stable_sort(rows.begin(), rows.end(), [](const Row& a, const Row& b) { return a.records > b.records; });

    QDialog dlg(this);
    dlg.setWindowTitle("Plugins allowed back into the load order");
    dlg.resize(720, 520);
    auto* l = new QVBoxLayout(&dlg);
    auto* intro = new QLabel(
        counts.empty()
            ? QString("<b>%1 plugins your last build compiled may return to the load order.</b> Saves made with that "
                      "build lose what they used of each. The record counts appear once the last build's FormID map "
                      "can be read (scan first).")
                  .arg(rows.size())
            : QString("<b>%1 plugins your last build compiled may return to the load order.</b> Saves made with that "
                      "build lose %2 records of them (the counts come from its FormID map: everything the build "
                      "placed for each). Untick a plugin to stop allowing it: the next build then stops and asks "
                      "again, unless the plugin compiles again (when what kept it out is fixed).")
                  .arg(rows.size())
                  .arg(formatCount(qint64(total))));
    intro->setWordWrap(true);
    intro->setTextFormat(Qt::RichText);
    l->addWidget(intro);
    auto* scroll = new QScrollArea;
    scroll->setWidgetResizable(true);
    auto* body = new QWidget;
    auto* bl = new QVBoxLayout(body);
    std::vector<std::pair<QCheckBox*, QString>> boxes;
    for (const auto& row : rows) {
        auto* box = new QCheckBox(row.known ? QString("%1 — %2 record%3")
                                                  .arg(row.name, formatCount(qint64(row.records)),
                                                       row.records == 1 ? "" : "s")
                                            : row.name);
        box->setChecked(true);
        bl->addWidget(box);
        boxes.push_back({box, row.name});
    }
    bl->addStretch(1);
    scroll->setWidget(body);
    l->addWidget(scroll, 1);
    auto* buttons = new QDialogButtonBox;
    buttons->addButton("Save", QDialogButtonBox::AcceptRole);
    buttons->addButton(QDialogButtonBox::Cancel);
    connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
    l->addWidget(buttons);
    if (dlg.exec() != QDialog::Accepted)
        return;
    std::vector<std::string> kept;
    for (const auto& [box, name] : boxes)
        if (box->isChecked())
            kept.push_back(name.toStdString());
    if (kept.size() == allowed.size())
        return;
    spdlog::info("Allowed back into the load order: {} of {} plugins kept, the others no longer allowed", kept.size(),
                 allowed.size());
    allowed = std::move(kept);
    if (app_->pipeline() && !app_->busy())
        app_->pipeline()->config().compile.allowReturn = allowed;
    app_->settingsEdited();
    updateButtons();
}

void CompilationPage::fillResults()
{
    const QString status = meta("build_status");
    struct {
        const char* text;
        const char* style;
    } pill = {"Not built", "background:#1c2420; color:#8aa196;"};
    if (status == "Up To Date")
        pill = {"Up to date", "background:#1a2a21; color:#3ddc84;"};
    else if (status == "Changes Detected")
        pill = {"Files changed", "background:#2a2614; color:#f5c542;"};
    else if (status == "Requires Rebuild")
        pill = {"Update needed", "background:#2a1616; color:#ff5c5c;"};
    buildPill_->setText(pill.text);
    buildPill_->setStyleSheet(pill.style);
    const qint64 built = meta("build_reference").toLongLong();
    lastBuild_->setText(built > 0 ? QDateTime::fromSecsSinceEpoch(built).toString("d MMM yyyy HH:mm") : QString());

    auto shortCount = [](qint64 v) {
        if (v >= 100000)
            return QString("%1k").arg(v / 1000);
        return formatCount(v);
    };
    const QString compiled = meta("compiled_plugins");
    const QString outputs = meta("output_plugins");
    const QString patchName = meta("patch_name");
    compiledN_->setText(compiled.isEmpty() ? QString("—") : formatCount(compiled.toLongLong()));
    outputsN_->setText(outputs.isEmpty() ? QString("—")
                       : patchName.isEmpty() ? outputs
                                             : QString("%1 + %2").arg(outputs).arg(patchName.split(',').size()));
    recordsN_->setText(compiled.isEmpty() ? QString("—") : shortCount(meta("compiled_records").toLongLong()));

    // One row per output: name, a bar for its size against the largest, records and size.
    auto* list = static_cast<QVBoxLayout*>(outputsList_->layout());
    while (auto* item = list->takeAt(0)) {
        if (auto* w = item->widget())
            w->deleteLater();
        delete item;
    }
    QSqlDatabase db = app_->readDb();
    if (db.isOpen()) {
        QSqlQuery q(db);
        q.exec("SELECT output_name, record_count, size_bytes, light FROM CompilationGroups WHERE record_count > 0 "
               "ORDER BY output_index");
        struct Row {
            QString name;
            qint64 records, bytes;
            bool light;
        };
        std::vector<Row> rows;
        qint64 largest = 1;
        while (q.next()) {
            rows.push_back({q.value(0).toString(), q.value(1).toLongLong(), q.value(2).toLongLong(), q.value(3).toInt() != 0});
            largest = std::max(largest, rows.back().bytes);
        }
        for (const auto& r : rows) {
            auto* w = new QWidget;
            w->setObjectName("AttentionRow");
            auto* h = new QHBoxLayout(w);
            h->setContentsMargins(0, 6, 0, 6);
            h->setSpacing(10);
            auto* name = new QLabel(r.name + (r.light ? "  <span style='color:#5cb8ff'>ESL</span>" : QString()));
            name->setTextFormat(Qt::RichText);
            // In a narrow window the name gives way (its end cut off, in full in the tooltip) rather than the
            // records and size beside it.
            name->setToolTip(r.name);
            name->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
            name->setMinimumWidth(80);
            h->addWidget(name, 1);
            auto* meter = new QProgressBar;
            meter->setTextVisible(false);
            meter->setRange(0, 1000);
            meter->setValue(int(std::max<qint64>(10, r.bytes * 1000 / largest)));
            meter->setFixedSize(90, 6);
            meter->setStyleSheet("QProgressBar { border: none; background: #1f2824; border-radius: 3px; }"
                                 "QProgressBar::chunk { border-radius: 3px; background: " +
                                 QString(r.light ? "#5cb8ff" : "#3ddc84") + "; }");
            h->addWidget(meter);
            auto* size = new QLabel(QString("%1 · %2").arg(formatCount(r.records), formatBytes(r.bytes)));
            size->setObjectName("OptionDescription");
            size->setMinimumWidth(130);
            size->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
            h->addWidget(size);
            w->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
            list->addWidget(w);
        }
    }
    list->addStretch();
    const int rowsShown = list->count() - 1;
    outputsScroll_->setVisible(rowsShown > 0);
    outputsScroll_->updateGeometry(); // its preferred and minimum heights follow the rows

    const QString errors = meta("validation_pre-export_errors");
    errorsN_->setText(errors.isEmpty() ? QString("—") : formatCount(errors.toLongLong()));
    errorsN_->setStyleSheet(QString("color:%1;").arg(errors.toLongLong() > 0 ? "#ff5c5c" : "#3ddc84"));
    const QString warnings = meta("validation_pre-export_warnings");
    warningsN_->setText(warnings.isEmpty() ? QString("—") : formatCount(warnings.toLongLong()));
    keptN_->setText(formatCount(scalar("SELECT COUNT(*) FROM AutoMergePlugins WHERE status LIKE 'Kept out%'").toLongLong()));

    const auto* plan = app_->pipeline() ? app_->pipeline()->patchPlan() : nullptr;
    planPending_->setText(plan ? QString("%1 waiting").arg(formatCount(qint64(plan->pending))) : QString());
    planPending_->setVisible(plan && plan->pending > 0);
}

void CompilationPage::showTrace(const QModelIndex& index)
{
    if (!index.isValid() || recordsModel_->isGroup(index))
        return;
    QString output = recordsModel_->groupKey(index);
    QString formId = recordsModel_->rowValue(index, 0).toString();
    QSqlDatabase db = app_->readDb();
    QSqlQuery q(db);
    q.prepare("SELECT g.editor_id, g.signature, o.name, w.name, g.contributors, g.is_new, g.merged, g.object_id "
              "FROM GeneratedRecords g LEFT JOIN Plugins o ON o.id = g.origin_plugin_id "
              "LEFT JOIN Plugins w ON w.id = g.winner_plugin_id WHERE g.output_plugin = ? AND g.form_id = ?");
    q.addBindValue(output);
    q.addBindValue(formId);
    if (!q.exec() || !q.next())
        return;
    auto v = [&](int i) { return q.value(i).toString().toHtmlEscaped(); };
    QString html = QString("<h3 style='color:#3ddc84;margin-bottom:2px'>%1 <span style='color:#8aa196'>[%2]</span></h3>")
                       .arg(v(0).isEmpty() ? "(no editor id)" : v(0), v(1));
    html += "<table cellpadding='3'>";
    auto row2 = [&](const QString& k, const QString& val) {
        html += "<tr><td style='color:#8aa196'>" + k + "</td><td>" + val + "</td></tr>";
    };
    row2("Generated plugin", output.toHtmlEscaped() + " · " + formId);
    row2("Source plugin", v(2) + (q.value(5).toInt()
                                      ? QString(" · object %1").arg(QString::number(q.value(7).toUInt(), 16).rightJustified(6, '0').toUpper())
                                      : QString(" (override of an existing record)")));
    row2("Winning override", v(3));
    row2("Changed by", v(4).isEmpty() ? v(3) : v(4));
    row2("Resolution", q.value(6).toInt() ? "merged from several plugins" : "taken from the winning plugin");
    html += "</table>";

    QSqlQuery a(db);
    a.prepare("SELECT role, asset_path, via, found, origin_mod, archive, archive_owner, physical, needs_registration "
              "FROM RecordAssets WHERE output_plugin = ? AND form_id = ? ORDER BY CASE role WHEN 'Mesh' THEN 0 WHEN "
              "'Icon' THEN 1 WHEN 'Material' THEN 2 ELSE 3 END");
    a.addBindValue(output);
    a.addBindValue(formId);
    a.exec();
    QString assets;
    while (a.next()) {
        QString origin;
        if (!a.value(3).toInt())
            origin = "<span style='color:#ff5c5c'>missing: no installed mod provides this file</span>";
        else if (!a.value(5).toString().isEmpty())
            origin = QString("%1 → <b>%2</b>%3").arg(a.value(4).toString().toHtmlEscaped(), a.value(5).toString().toHtmlEscaped(),
                                                      a.value(8).toInt() ? " <span style='color:#f5c542'>(kept loading through "
                                                                           "Fallout4Custom.ini after Apply to Game)</span>"
                                                                         : "");
        else
            origin = QString("%1 (loose file)").arg(a.value(4).toString().toHtmlEscaped());
        assets += QString("<p style='margin:4px 0'><b>%1:</b> <span style='font-family:monospace'>%2</span>%3<br>"
                          "<span style='color:#8aa196'>Origin:</span> %4<br><span style='color:#8aa196;font-family:monospace'>%5</span></p>")
                      .arg(a.value(0).toString(), a.value(1).toString().toHtmlEscaped(),
                           a.value(2).toString().isEmpty() ? QString() : " <span style='color:#8aa196'>(via " + a.value(2).toString().toHtmlEscaped() + ")</span>",
                           origin, a.value(7).toString().toHtmlEscaped());
    }
    html += "<h4>Referenced assets</h4>" + (assets.isEmpty() ? QString("<p style='color:#8aa196'>This record references no "
                                                                         "meshes, materials or textures.</p>")
                                                              : assets);
    trace_->setHtml(html);
}

std::vector<fo4mx::MovedCell> CompilationPage::movedCellList() const
{
    const auto* p = app_->pipeline();
    const auto source = p ? p->applySource() : decltype(p->applySource()){};
    return fo4mx::readMovedCells(source ? source.exported->directory : app_->latestExportFolder());
}

void CompilationPage::showTestSteps()
{
    QDialog dlg(this);
    dlg.setObjectName("testStepsDialog");
    dlg.setWindowTitle("Test steps");
    dlg.resize(760, 520);
    auto* l = new QVBoxLayout(&dlg);
    auto* intro = new QLabel;
    intro->setWordWrap(true);
    intro->setTextFormat(Qt::RichText);
    l->addWidget(intro);
    auto* list = new QWidget;
    auto* grid = new QGridLayout(list);
    grid->setColumnStretch(1, 1);
    l->addWidget(list);
    l->addStretch();
    auto* buttons = new QHBoxLayout;
    auto* next = makeButton("Do Next Step", nullptr, "check");
    next->setObjectName("testStepsNext");
    auto* keep = makeButton("Keep This Build");
    auto* cells = makeButton("Cells to Walk Through…");
    cells->setObjectName("testStepsCells");
    connect(cells, &QPushButton::clicked, &dlg, [&, this] { showMovedCells(&dlg, movedCellList()); });
    auto* restart = makeButton("Start Over");
    restart->setToolTip("Forget the steps ticked for this build.");
    auto* close = makeButton("Close");
    buttons->addWidget(restart);
    buttons->addWidget(cells);
    buttons->addStretch();
    for (auto* b : {keep, next, close})
        buttons->addWidget(b);
    l->addLayout(buttons);
    connect(close, &QPushButton::clicked, &dlg, &QDialog::accept);

    std::string current;
    std::function<void()> fill;
    fill = [&, this] {
        app_->syncTestBuild();
        updateButtons();
        auto f = test_session::facts(app_->appliedTestBuild());
        f.movedCells = movedCellList().size();
        cells->setVisible(f.movedCells > 0);
        const auto steps = fo4mx::diagnostics::testSessionSteps(f);
        while (auto* item = grid->takeAt(0)) {
            delete item->widget();
            delete item;
        }
        current.clear();
        int row = 0;
        for (const auto& s : steps) {
            auto* tick = new QCheckBox;
            tick->setChecked(s.done);
            tick->setToolTip("Tick a step done by hand (for one done before this app was watching).");
            const std::string id = s.id;
            connect(tick, &QCheckBox::toggled, &dlg, [&, id](bool on) {
                test_session::mark(id.c_str(), on);
                if (id == "decide" && on)
                    test_session::mark("kept");
                QTimer::singleShot(0, &dlg, fill);
            });
            auto* text = new QLabel(QString("<b>%1%2</b><br>%3")
                                        .arg(s.current ? "→ " : "", QString::fromStdString(s.title).toHtmlEscaped(),
                                             QString::fromStdString(s.detail).toHtmlEscaped()));
            text->setWordWrap(true);
            text->setTextFormat(Qt::RichText);
            if (s.done)
                text->setStyleSheet("color:#8a93a6;");
            grid->addWidget(tick, row, 0, Qt::AlignTop);
            grid->addWidget(text, row++, 1);
            if (s.current)
                current = s.id;
        }
        intro->setText(
            QString("<p>The testing guide, step by step. %1</p><p>Steps the app sees happen are ticked for you; "
                    "the list is kept for this build and starts over with the next one you export.</p>")
                .arg(QString::fromStdString(fo4mx::diagnostics::testSessionProgress(steps)).toHtmlEscaped() + "."));
        const QMap<QString, QString> label = {{"export", "Compile"},          {"ready", "Ready to Test?"},
                                              {"apply", "Apply to Game"},    {"play", "I Have Played"},
                                              {"summary", "Read Summary"},   {"decide", "Switch Back…"}};
        next->setVisible(!current.empty());
        next->setText(label.value(QString::fromStdString(current), "Do Next Step"));
        keep->setVisible(current == "decide");
    };
    connect(next, &QPushButton::clicked, &dlg, [&, this] {
        const std::string step = current;
        if (step == "export") {
            dlg.accept();
            (export_->isEnabled() ? export_ : compile_)->click();
            return;
        }
        if (step == "ready")
            ready_->click();
        else if (step == "apply") {
            dlg.accept();
            apply_->click();
            return;
        } else if (step == "play")
            test_session::mark("play");
        else if (step == "summary") {
            dlg.accept();
            emit app_->lastSessionRequested();
            return;
        } else if (step == "decide")
            switchBack_->click();
        fill();
    });
    connect(keep, &QPushButton::clicked, &dlg, [&] {
        test_session::mark("decide");
        test_session::mark("kept");
        fill();
    });
    connect(restart, &QPushButton::clicked, &dlg, [&] {
        QSettings().remove("testSession");
        fill();
    });
    fill();
    dlg.exec();
}

} // namespace gui
