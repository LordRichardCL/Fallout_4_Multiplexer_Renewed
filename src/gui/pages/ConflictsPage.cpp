#include "pages/ConflictsPage.hpp"

#include "Format.hpp"
#include "Theme.hpp"
#include "models/SqlModel.hpp"
#include "widgets/Widgets.hpp"

#include <QComboBox>
#include <QDir>
#include <QFileDialog>
#include <QStandardPaths>
#include <QMenu>
#include <QCompleter>
#include <QFrame>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QMap>
#include <QMessageBox>
#include <QPushButton>
#include <QScrollArea>
#include <QSplitter>
#include <QSqlQuery>
#include <QTableView>
#include <QTableWidget>
#include <QTabWidget>
#include <QVBoxLayout>

#include <map>

namespace gui {

namespace {

// One cell of the field comparison grid. Kept at namespace scope and in std::map:
// a function-local type inside nested QMaps made MSVC 19.44 hang while compiling.
struct FieldCell {
    QString value;
    QString status;
};

// Columns of the conflict list. Hidden ones carry keys for the detail panel.
enum Column {
    ColFormId,
    ColType,
    ColEditorId,
    ColConflict,
    ColHandling,
    ColSeverity,
    ColReview,
    ColWinner,
    ColResolvedIn,
    ColOrigin,
    ColPlugins,
    ColChain,
    ColSummary,
    ColId,
    ColOriginId,
    ColObjectId,
    ColPreserved,
};

// Most serious first: hard conflicts, conflicts that are not merged, merges, overrides (conflictPriority).
const QString kPriority = "CASE c.conflict_type WHEN 3 THEN 0 WHEN 4 THEN 1 WHEN 2 THEN 2 ELSE 3 END";

// Where the user stands with a record: a winner they chose, or plan choices they made, or changes that
// still wait for them (ConflictReview, written by Analyse and each decision).
const QString kReview = "CASE WHEN ur.object_id IS NOT NULL OR r.state = 'user' THEN 'Your choice' "
                        "WHEN r.state = 'waiting' THEN 'Waiting for you' ELSE '' END";

// ORDER BY expression for each sortable column.
QString sortExpression(int column)
{
    switch (column) {
    case ColFormId: return "c.form_id";
    case ColType: return "c.signature";
    case ColEditorId: return "c.editor_id COLLATE NOCASE";
    case ColConflict: return kPriority;
    case ColHandling: return "c.preserved";
    case ColSeverity: return "CASE c.severity WHEN 'Critical' THEN 0 WHEN 'High' THEN 1 WHEN 'Medium' THEN 2 ELSE 3 END";
    case ColReview: return kReview;
    case ColWinner: return "p.name COLLATE NOCASE";
    case ColOrigin: return "o.name COLLATE NOCASE";
    case ColPlugins: return "c.chain_length";
    case ColChain: return "c.chain COLLATE NOCASE";
    case ColResolvedIn: return "resolved_in COLLATE NOCASE";
    case ColSummary: return "c.summary COLLATE NOCASE";
    default: return {};
    }
}

} // namespace

ConflictsPage::ConflictsPage(AppController* app, QWidget* parent) : Page(app, parent)
{
    auto* l = new QVBoxLayout(this);
    l->setContentsMargins(28, 24, 28, 18);
    l->setSpacing(10);
    search_ = new QLineEdit;
    search_->setPlaceholderText("Editor ID, FormID or plugin…");
    search_->setClearButtonEnabled(true);
    search_->setMinimumWidth(260);
    signature_ = new QComboBox;
    signature_->setMinimumWidth(110);
    l->addWidget(makePageHeader("Conflict Centre", "Which plugin wins each record, and what the others changed.",
                                {signature_, search_}, "conflicts",
                                "Every record more than one plugin changes. Hard conflicts change the same value "
                                "differently; compatible merges change different values and are combined when "
                                "compiling; simple overrides change nothing another plugin changed. Select a record to "
                                "see its override chain, the values field by field, and where each change came from. "
                                "\"Winner when compiling\" lets you choose a different winner for one record."));
    chips_ = new FilterChips({"All", "Waiting for you", "Your choices", "Hard Conflicts", "Compatible Merges",
                              "Simple Overrides", "Not Merged", "Critical"});
    plugin_ = new QComboBox;
    plugin_->setMinimumWidth(240);
    plugin_->setToolTip("Only show conflicts involving this plugin. Type part of a plugin's name to see the plugins "
                        "that match, then pick one; clear the text for any plugin.");
    // Searchable: typing shows every plugin whose name contains the text, wherever it appears in the name.
    makeNameSearch(plugin_, "Type a plugin name…");
    role_ = new QComboBox;
    role_->addItem("is involved", "involved");
    role_->addItem("wins", "wins");
    role_->addItem("loses", "loses");
    role_->setToolTip("Involved: the plugin edits the record. Wins: it is the last plugin to edit it. "
                      "Loses: it edits the record but another plugin wins.");
    auto* clear = makeButton("Clear Filters", nullptr, "refresh");
    bulkWinner_ = makeButton("Winner for Listed…", nullptr, "conflicts");
    bulkWinner_->setToolTip("Pick a plugin in the Plugin filter first. Makes that plugin's version win every listed "
                            "record it takes part in when compiling (the \"Winner when compiling\" choice, for the "
                            "whole list), or puts them all back to automatic.");
    auto* bulkMenu = new QMenu(bulkWinner_);
    auto* makeWin = bulkMenu->addAction("Make the plugin win every listed record");
    auto* backAuto = bulkMenu->addAction("Back to automatic for every listed record");
    bulkWinner_->setMenu(bulkMenu);
    connect(makeWin, &QAction::triggered, this, [this] { chooseWinnerForListed(false); });
    connect(backAuto, &QAction::triggered, this, [this] { chooseWinnerForListed(true); });
    auto* choices = makeButton("Choices…", nullptr, "export");
    choices->setToolTip("Save your choices (winners when compiling, patch plan choices) as a file to keep or share, "
                        "or apply such a file. Every export writes one too: Multiplexer_Decisions.json.");
    auto* choicesMenu = new QMenu(choices);
    auto* exportChoices = choicesMenu->addAction("Export choices…");
    auto* importChoices = choicesMenu->addAction("Import choices (add to mine)…");
    auto* replaceChoices = choicesMenu->addAction("Import choices (replace mine)…");
    choices->setMenu(choicesMenu);
    connect(exportChoices, &QAction::triggered, this, [this] {
        const QString file = QFileDialog::getSaveFileName(
            this, "Export choices",
            QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation) + "/Multiplexer_Decisions.json",
            "Decisions (*.json)");
        if (file.isEmpty())
            return;
        if (const QString why = app_->exportDecisions(file); !why.isEmpty())
            QMessageBox::warning(this, "Export choices", "Not saved: " + why);
        else
            QMessageBox::information(this, "Export choices", "Saved to " + QDir::toNativeSeparators(file) + ".");
    });
    auto importFrom = [this](bool replace) {
        const QString file = QFileDialog::getOpenFileName(
            this, replace ? "Import choices (replace mine)" : "Import choices",
            QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation), "Decisions (*.json)");
        if (file.isEmpty())
            return;
        if (replace &&
            QMessageBox::question(this, "Import choices",
                                  "Your saved winners and patch plan choices are cleared first, then the file's are "
                                  "applied. Continue?") != QMessageBox::Yes)
            return;
        QString summary;
        if (const QString why = app_->importDecisions(file, replace, &summary); !why.isEmpty()) {
            QMessageBox::warning(this, "Import choices", "Not imported: " + why);
            return;
        }
        QMessageBox::information(this, "Import choices",
                                 summary + "\n\nPatch plan choices apply now; winners when compiling apply at the "
                                           "next Analyse.");
        reloadKeepingSelection();
    };
    connect(importChoices, &QAction::triggered, this, [importFrom] { importFrom(false); });
    connect(replaceChoices, &QAction::triggered, this, [importFrom] { importFrom(true); });
    acceptAll_ = makeButton("Accept Automatic for All", nullptr, "check");
    acceptAll_->setToolTip("Every change still waiting for your choice keeps the winning plugin's value, as compiling "
                           "does anyway, and stops waiting. Choices you already made are kept.");
    count_ = new QLabel;
    count_->setObjectName("PageSubtitle");
    // What needs the user first: a card that says how many records wait, with the two ways out.
    auto* banner = new QFrame;
    banner->setObjectName("Card");
    auto* bl = new QHBoxLayout(banner);
    bl->setContentsMargins(14, 10, 14, 10);
    reviewIcon_ = new QLabel;
    review_ = new QLabel;
    review_->setWordWrap(true);
    review_->setTextFormat(Qt::RichText);
    reviewThem_ = makeButton("Review Them", "Primary", "review");
    reviewThem_->setToolTip("List only the records waiting for your choice and open the first one.");
    bl->addWidget(reviewIcon_);
    bl->addWidget(review_, 1);
    bl->addWidget(reviewThem_);
    bl->addWidget(acceptAll_);
    l->addWidget(banner);

    // Filters: the chips get a row of their own so their labels are never cut; the plugin filter below.
    l->addWidget(chips_);
    auto* filters = new QHBoxLayout;
    filters->addWidget(new QLabel("Plugin"));
    plugin_->setMinimumWidth(320);
    filters->addWidget(plugin_);
    filters->addWidget(role_);
    filters->addWidget(bulkWinner_);
    filters->addStretch();
    filters->addWidget(clear);
    filters->addWidget(choices);
    l->addLayout(filters);

    auto* split = new QSplitter(Qt::Vertical);
    table_ = new QTableView;
    styleTable(table_, false);
    model_ = new SqlModel(this);
    table_->setModel(model_);
    // Sorting runs in SQL: the view only shows the indicator and reports clicks.
    table_->horizontalHeader()->setSectionsClickable(true);
    table_->horizontalHeader()->setSortIndicatorShown(true);
    table_->horizontalHeader()->setSortIndicator(-1, Qt::AscendingOrder);
    table_->setToolTip("Click a column header to sort, right-click it to show or hide columns. Double-click a row "
                       "to filter by its winning plugin.");
    table_->verticalHeader()->setDefaultSectionSize(30);
    enableColumnChooser(table_, {}, {ColId, ColOriginId, ColObjectId, ColPreserved}, [this](int c, bool hidden) {
        if (hidden)
            hiddenColumns_.insert(c);
        else
            hiddenColumns_.remove(c);
    });
    auto* listPane = new QWidget;
    auto* lp = new QVBoxLayout(listPane);
    lp->setContentsMargins(0, 0, 0, 0);
    lp->setSpacing(4);
    lp->addWidget(table_, 1);
    lp->addWidget(count_);
    split->addWidget(listPane);

    auto* detail = new QWidget;
    auto* dl = new QVBoxLayout(detail);
    dl->setContentsMargins(0, 8, 0, 0);
    title_ = new QLabel;
    title_->setObjectName("SectionTitle");
    chain_ = new QLabel;
    chain_->setWordWrap(true);
    chain_->setTextFormat(Qt::RichText);
    summary_ = new QLabel;
    summary_->setObjectName("PageSubtitle");
    summary_->setWordWrap(true);
    verdict_ = new QLabel;
    verdict_->setWordWrap(true);
    verdict_->setTextFormat(Qt::RichText);
    accept_ = makeButton("Accept Automatic", "Primary", "check");
    accept_->setToolTip("Keep the automatic result for this record: the changes waiting for your choice keep the "
                        "winning plugin's value and stop waiting. You can still change any of them later.");
    next_ = makeButton("Next Waiting", nullptr, "review");
    next_->setToolTip("Select the next record in the list that waits for your choice.");
    auto* decide = new QFrame;
    decide->setObjectName("Card");
    auto* dcl = new QHBoxLayout(decide);
    dcl->setContentsMargins(14, 10, 14, 10);
    dcl->addWidget(verdict_, 1);
    dcl->addWidget(accept_);
    dcl->addWidget(next_);
    dl->addWidget(title_);
    dl->addWidget(chain_);
    dl->addWidget(summary_);
    dl->addWidget(decide);

    fields_ = new QTableWidget;
    fields_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    fields_->setSelectionMode(QAbstractItemView::NoSelection);
    fields_->verticalHeader()->setDefaultSectionSize(26);
    fields_->verticalHeader()->hide();
    fields_->horizontalHeader()->setStretchLastSection(true);
    fields_->setWordWrap(false);

    // The compatibility patch plan for this record: each change the winner lacks, its class, and the choice.
    auto* planPane = new QWidget;
    auto* pl = new QVBoxLayout(planPane);
    pl->setContentsMargins(0, 4, 0, 0);
    planNote_ = new QLabel;
    planNote_->setObjectName("PageSubtitle");
    planNote_->setWordWrap(true);
    plan_ = new QTableWidget;
    plan_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    plan_->setSelectionMode(QAbstractItemView::NoSelection);
    plan_->verticalHeader()->hide();
    plan_->verticalHeader()->setDefaultSectionSize(28);
    plan_->horizontalHeader()->setStretchLastSection(true);
    plan_->setColumnCount(7);
    plan_->setHorizontalHeaderLabels({"Field", "Change", "Made by", "What became of it", "Class", "Why", "In the patch"});
    pl->addWidget(planNote_);
    pl->addWidget(plan_, 1);

    auto* fieldsPane = new QWidget;
    auto* fl = new QVBoxLayout(fieldsPane);
    fl->setContentsMargins(0, 4, 0, 0);
    fl->addWidget(fields_, 1);
    auto* legend = new QLabel("<span style='color:#3ddc84'>■</span> Winning value &nbsp; "
                              "<span style='color:#ff5c5c'>■</span> Replaced value &nbsp; "
                              "<span style='color:#f5c542'>■</span> Merged value &nbsp; "
                              "<span style='color:#5cb8ff'>■</span> Compiled result");
    fl->addWidget(legend);
    tabs_ = new QTabWidget;
    tabs_->addTab(fieldsPane, "Fields");
    tabs_->addTab(planPane, "Your choices (patch plan)");
    dl->addWidget(tabs_, 1);

    auto* bottom = new QHBoxLayout;
    auto* winnerLabel = new QLabel("Winner when compiling:");
    winnerLabel->setToolTip("Optional. Make one plugin's version of the whole record win, whatever the load order.");
    bottom->addWidget(winnerLabel);
    resolution_ = new QComboBox;
    resolution_->setMinimumWidth(320);
    resolution_->setSizeAdjustPolicy(QComboBox::AdjustToContents);
    bottom->addWidget(resolution_);
    bottom->addStretch();
    dl->addLayout(bottom);
    resolutionNote_ = new QLabel;
    resolutionNote_->setObjectName("PageSubtitle");
    dl->addWidget(resolutionNote_);
    // On a short screen it scrolls instead of its rows overlapping.
    auto* detailScroll = new QScrollArea;
    detailScroll->setWidgetResizable(true);
    detailScroll->setFrameShape(QFrame::NoFrame);
    detailScroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    detailScroll->setObjectName("ConflictDetailScroll");
    detailScroll->viewport()->setObjectName("ConflictDetailViewport");
    detail->setObjectName("ConflictDetailPane");
    detailScroll->setStyleSheet("#ConflictDetailScroll, #ConflictDetailViewport, #ConflictDetailPane { background: transparent; }");
    detailScroll->setWidget(detail);
    detailScroll->setMinimumWidth(detail->minimumSizeHint().width());
    split->addWidget(detailScroll);
    // The list gets the larger share: it is where records are found; the detail scrolls within its tabs.
    split->setStretchFactor(0, 1);
    split->setStretchFactor(1, 1);
    split->setChildrenCollapsible(false);
    l->addWidget(split, 1);

    connect(chips_, &FilterChips::changed, this, [this] { reload(); });
    connect(search_, &QLineEdit::textChanged, this, [this] { reload(); });
    connect(signature_, &QComboBox::currentTextChanged, this, [this] { reload(); });
    connect(plugin_, &QComboBox::currentIndexChanged, this, [this] { reload(); });
    // Text left as typed: an exact name picks that plugin, an empty box means any plugin, anything else goes
    // back to the plugin chosen before.
    connect(plugin_->lineEdit(), &QLineEdit::editingFinished, this, [this] {
        const QString text = plugin_->lineEdit()->text().trimmed();
        int i = text.isEmpty() ? 0 : plugin_->findText(text, Qt::MatchFixedString);
        if (i < 0)
            i = plugin_->findData(text, Qt::UserRole, Qt::MatchFixedString);
        if (i >= 0 && i != plugin_->currentIndex())
            plugin_->setCurrentIndex(i);
        else
            plugin_->lineEdit()->setText(plugin_->currentText());
    });
    connect(role_, &QComboBox::currentIndexChanged, this, [this] { reload(); });
    connect(clear, &QPushButton::clicked, this, [this] { clearFilters(); });
    connect(table_->horizontalHeader(), &QHeaderView::sortIndicatorChanged, this, [this](int column, Qt::SortOrder order) {
        sortColumn_ = sortExpression(column).isEmpty() ? -1 : column;
        sortOrder_ = order;
        reload();
    });
    connect(table_, &QTableView::doubleClicked, this, [this](const QModelIndex& index) {
        int i = plugin_->findData(model_->value(index.row(), ColWinner).toString());
        if (i < 0)
            return;
        plugin_->setCurrentIndex(i);
        role_->setCurrentIndex(role_->findData("wins"));
    });
    connect(table_->selectionModel(), &QItemSelectionModel::currentRowChanged, this,
            [this](const QModelIndex& i) { showConflict(i.row()); });
    connect(resolution_, &QComboBox::activated, this, [this] { applyResolution(); });
    connect(reviewThem_, &QPushButton::clicked, this, [this] {
        chips_->setCurrent("Waiting for you");
        reload();
        if (model_->rowCount() > 0)
            table_->selectRow(0);
    });
    connect(next_, &QPushButton::clicked, this, [this] { selectNextWaiting(); });
    connect(accept_, &QPushButton::clicked, this, [this] {
        const int n = app_->acceptAutomatic(originPlugin_, objectId_);
        if (n < 0) {
            resolutionNote_->setText("Not saved: a task is running, or Analyse has not run. Try again when it is "
                                     "finished.");
            return;
        }
        const QString done = n ? tidyPlurals(QString("Accepted: the automatic result is kept for %1 change(s) of the record "
                                         "you were on, saved for the next compilation.").arg(n))
                               : "Nothing was waiting on this record.";
        reloadKeepingSelection();
        // Straight on to the next record that waits, so a list can be worked through with one button.
        if (n > 0 && !currentIsWaiting())
            selectNextWaiting();
        resolutionNote_->setText(done);
    });
    connect(acceptAll_, &QPushButton::clicked, this, [this] {
        auto* p = app_->pipeline();
        const auto* plan = p ? p->patchPlan() : nullptr;
        const size_t waiting = plan ? plan->pending : 0;
        if (!waiting)
            return;
        if (QMessageBox::question(this, "Accept automatic for all",
                                  tidyPlurals(QString("%1 change(s) wait for your choice. Accepting keeps the winning plugin's "
                                          "value for each of them, which is what compiling does anyway, and clears "
                                          "them from the list. Choices you already made are not changed.\n\n"
                                          "Accept automatic for all of them?")
                                      .arg(waiting))) != QMessageBox::Yes)
            return;
        const int n = app_->acceptAutomatic();
        if (n < 0)
            review_->setText("Not saved: a task is running, or Analyse has not run. Try again when it is finished.");
        else
            reloadKeepingSelection();
    });
}

void ConflictsPage::focusRecord(const QString& text)
{
    clearFilters();
    search_->setText(text);
    reload();
    if (model_->rowCount() > 0)
        table_->selectRow(0);
}

void ConflictsPage::refresh()
{
    QString current = signature_->currentText();
    signature_->blockSignals(true);
    signature_->clear();
    signature_->addItem("All types");
    QSqlDatabase db = app_->readDb();
    if (db.isOpen()) {
        QSqlQuery q(db);
        q.exec("SELECT DISTINCT signature FROM Conflicts ORDER BY signature");
        while (q.next())
            signature_->addItem(q.value(0).toString());
    }
    int idx = signature_->findText(current);
    signature_->setCurrentIndex(idx >= 0 ? idx : 0);
    signature_->blockSignals(false);
    reloadPluginFilter();
    reload();
}

void ConflictsPage::reloadPluginFilter()
{
    QString current = plugin_->currentData().toString();
    QSignalBlocker block(plugin_);
    plugin_->clear();
    plugin_->addItem("Any plugin", QString());
    QSqlDatabase db = app_->readDb();
    if (db.isOpen()) {
        // Every plugin that takes part in a conflict, in load order, with how many it wins.
        QSqlQuery q(db);
        q.exec("SELECT p.name, COUNT(*), SUM(CASE WHEN c.winner_plugin_id = p.id THEN 1 ELSE 0 END) "
               "FROM ConflictPlugins cp JOIN Plugins p ON p.id = cp.plugin_id JOIN Conflicts c ON c.id = cp.conflict_id "
               "GROUP BY p.id ORDER BY p.load_order");
        while (q.next())
            plugin_->addItem(QString("%1  (%2 conflicts, wins %3)")
                                 .arg(q.value(0).toString(), formatCount(q.value(1).toLongLong()),
                                      formatCount(q.value(2).toLongLong())),
                             q.value(0).toString());
    }
    int idx = plugin_->findData(current);
    plugin_->setCurrentIndex(idx >= 0 ? idx : 0);
}

void ConflictsPage::clearFilters()
{
    QSignalBlocker b1(chips_), b2(signature_), b3(search_), b4(plugin_), b5(role_), b6(table_->horizontalHeader());
    chips_->setCurrent("All");
    signature_->setCurrentIndex(0);
    search_->clear();
    plugin_->setCurrentIndex(0);
    role_->setCurrentIndex(0);
    table_->horizontalHeader()->setSortIndicator(-1, Qt::AscendingOrder);
    sortColumn_ = -1;
    reload();
}

void ConflictsPage::reload()
{
    QString where = "1=1";
    QVariantList binds;
    QString chip = chips_->current();
    if (chip == "Waiting for you")
        where += " AND r.state = 'waiting'";
    else if (chip == "Your choices")
        where += " AND (ur.object_id IS NOT NULL OR r.state = 'user')";
    else if (chip == "Hard Conflicts")
        where += " AND conflict_type = 3";
    else if (chip == "Compatible Merges")
        where += " AND conflict_type = 2";
    else if (chip == "Simple Overrides")
        where += " AND conflict_type = 1";
    else if (chip == "Not Merged")
        where += " AND preserved <> 0";
    else if (chip == "Critical")
        where += " AND severity = 'Critical'";
    if (signature_->currentIndex() > 0) {
        where += " AND signature = ?";
        binds << signature_->currentText();
    }
    QString s = search_->text().trimmed();
    if (!s.isEmpty()) {
        where += " AND (c.editor_id LIKE ? OR c.form_id LIKE ? OR c.chain LIKE ?)";
        binds << "%" + s + "%" << s + "%" << "%" + s + "%";
    }
    QString plugin = plugin_->currentData().toString();
    if (!plugin.isEmpty()) {
        QString role = role_->currentData().toString();
        QString pid = "(SELECT id FROM Plugins WHERE name = ?)";
        if (role == "wins") {
            where += " AND c.winner_plugin_id = " + pid;
            binds << plugin;
        } else {
            where += " AND EXISTS (SELECT 1 FROM ConflictPlugins cp WHERE cp.conflict_id = c.id AND cp.plugin_id = " + pid + ")";
            binds << plugin;
            if (role == "loses") {
                where += " AND c.winner_plugin_id <> " + pid;
                binds << plugin;
            }
        }
    }

    QString order = kPriority + ", CASE c.severity WHEN 'Critical' THEN 0 ELSE 1 END, c.form_id";
    if (sortColumn_ >= 0)
        order = sortExpression(sortColumn_) + (sortOrder_ == Qt::DescendingOrder ? " DESC" : " ASC") + ", c.form_id";
    const QString from = " FROM Conflicts c LEFT JOIN Plugins p ON p.id = c.winner_plugin_id "
                         "LEFT JOIN Plugins o ON o.id = c.origin_plugin_id "
                         "LEFT JOIN ConflictReview r ON r.origin_plugin_id = c.origin_plugin_id AND r.object_id = c.object_id "
                         "LEFT JOIN UserResolutions ur ON ur.origin_plugin = o.name COLLATE NOCASE AND ur.object_id = c.object_id "
                         "WHERE " + where;
    listFrom_ = from;
    listBinds_ = binds;
    bulkWinner_->setEnabled(!plugin_->currentData().toString().isEmpty());
    QString sql = "SELECT c.form_id AS FormID, c.signature AS Type, c.editor_id AS 'Editor ID', c.type_name AS Conflict, "
                  "CASE c.preserved WHEN 1 THEN 'Not merged' WHEN 2 THEN 'Winner only' ELSE 'Merged' END AS Handling, c.severity AS Severity, " + kReview + " AS Review, p.name AS 'Winning Plugin', (SELECT g.output_plugin FROM "
                  "GeneratedRecords g WHERE g.origin_plugin_id = c.origin_plugin_id AND g.object_id = c.object_id "
                  "LIMIT 1) AS resolved_in, o.name AS 'Origin', c.chain_length AS Plugins, c.chain AS 'Override Chain', "
                  "c.summary AS Summary, c.id, c.origin_plugin_id, c.object_id, c.preserved" +
                  from + " ORDER BY " + order;
    model_->setMonoColumns({ColFormId});
    model_->setStatusColumns({ColSeverity});
    model_->setNumberColumns({ColPlugins});
    model_->load(app_->readDb(), sql, binds);
    model_->setHeaderData(ColResolvedIn, Qt::Horizontal, "Written To");
    for (int c : {ColId, ColOriginId, ColObjectId, ColPreserved})
        table_->hideColumn(c);
    for (int c = 0; c < ColId; ++c)
        table_->setColumnHidden(c, hiddenColumns_.contains(c));
    fitColumns(table_, 260);
    table_->horizontalHeader()->resizeSection(ColChain, 420);

    {
        QSqlDatabase db = app_->readDb();
        QSqlQuery q(db);
        qint64 waiting = 0, chosen = 0;
        if (q.exec("SELECT SUM(state = 'waiting'), SUM(state = 'user') FROM ConflictReview") && q.next()) {
            waiting = q.value(0).toLongLong();
            chosen = q.value(1).toLongLong();
        }
        if (q.exec("SELECT COUNT(*) FROM UserResolutions") && q.next())
            chosen += q.value(0).toLongLong();
        const auto plural = [](qint64 n, const char* one, const char* many) {
            return QString("%1 %2").arg(formatCount(n), n == 1 ? one : many);
        };
        const QString saved = chosen ? " " + plural(chosen, "record has", "records have") + " your choices saved."
                                     : QString();
        review_->setText(
            waiting ? QString("<b>%1 for your choice.</b> Mods changed them in ways the app will not combine on its "
                              "own. Look at each one, or accept the automatic result: the winning plugin's values, "
                              "which is what the game uses today.%2")
                          .arg(plural(waiting, "record waits", "records wait"), saved)
                    : QString("<b>Nothing waits for your choice.</b> Compiling resolves every conflict below on its "
                              "own; browse them if you want to see what wins.%1")
                          .arg(saved));
        reviewIcon_->setPixmap(linePixmap(waiting ? "warning" : "check", waiting ? theme::kYellow : theme::kGreen, 20));
        acceptAll_->setEnabled(waiting > 0);
        acceptAll_->setVisible(waiting > 0);
        reviewThem_->setVisible(waiting > 0 && chips_->current() != "Waiting for you");

        // Counts on the chips, for the whole list (not narrowed by the other filters).
        const QString cs =
            "SELECT COUNT(*), SUM(r.state = 'waiting'), SUM(ur.object_id IS NOT NULL OR r.state = 'user'), "
            "SUM(c.conflict_type = 3), SUM(c.conflict_type = 2), SUM(c.conflict_type = 1), SUM(c.preserved <> 0), "
            "SUM(c.severity = 'Critical') FROM Conflicts c LEFT JOIN Plugins o ON o.id = c.origin_plugin_id "
            "LEFT JOIN ConflictReview r ON r.origin_plugin_id = c.origin_plugin_id AND r.object_id = c.object_id "
            "LEFT JOIN UserResolutions ur ON ur.origin_plugin = o.name COLLATE NOCASE AND ur.object_id = c.object_id";
        if (q.exec(cs) && q.next()) {
            const QStringList chips = {"All", "Waiting for you", "Your choices", "Hard Conflicts", "Compatible Merges",
                                       "Simple Overrides", "Not Merged", "Critical"};
            for (int i = 0; i < chips.size(); ++i)
                chips_->setCount(chips[i], q.value(i).toLongLong());
        }
    }

    qint64 shown = 0, total = 0;
    {
        QSqlDatabase db = app_->readDb();
        QSqlQuery q(db);
        q.prepare("SELECT COUNT(*)" + from);
        for (const auto& b : binds)
            q.addBindValue(b);
        if (q.exec() && q.next())
            shown = q.value(0).toLongLong();
        if (q.exec("SELECT COUNT(*) FROM Conflicts") && q.next())
            total = q.value(0).toLongLong();
    }
    count_->setText(shown == total ? QString("%1 conflicts").arg(formatCount(total))
                                   : QString("Showing %1 of %2 conflicts").arg(formatCount(shown), formatCount(total)));
    conflictId_ = -1;
    title_->setText(model_->rowCount() ? "Select a conflict" : "No conflicts to show");
    verdict_->setText(total == 0 ? "Run Analyse (Dashboard) to find the records more than one mod changes."
                      : model_->rowCount() ? "Select a record above to see who wins it and whether anything needs "
                                             "you."
                                           : "No record matches these filters. Clear Filters shows them all.");
    accept_->hide();
    tabs_->setTabText(1, "Your choices (patch plan)");
    chain_->clear();
    summary_->clear();
    fields_->clear();
    fields_->setRowCount(0);
    fields_->setColumnCount(0);
    resolution_->clear();
    resolution_->setEnabled(false);
    resolutionNote_->clear();
}

void ConflictsPage::reloadKeepingSelection()
{
    const qint64 id = conflictId_;
    const int oldRow = table_->currentIndex().row();
    reload();
    if (id < 0)
        return;
    for (int row = 0;; ++row) {
        while (row >= model_->rowCount() && model_->canFetchMore())
            model_->fetchMore();
        if (row >= model_->rowCount()) {
            // The record left the list (a filter no longer matches it): the one now in its place.
            if (oldRow >= 0 && model_->rowCount() > 0) {
                const int r = std::min(oldRow, model_->rowCount() - 1);
                table_->selectRow(r);
                table_->scrollTo(model_->index(r, 0));
            }
            return;
        }
        if (model_->value(row, ColId).toLongLong() == id) {
            table_->selectRow(row);
            table_->scrollTo(model_->index(row, 0));
            return;
        }
    }
}

bool ConflictsPage::currentIsWaiting() const
{
    const int row = table_->currentIndex().row();
    return row >= 0 && model_->value(row, ColReview).toString() == "Waiting for you";
}

void ConflictsPage::selectNextWaiting()
{
    const int start = table_->currentIndex().row();
    for (int pass = 0; pass < 2; ++pass)
        for (int row = pass == 0 ? start + 1 : 0;; ++row) {
            while (row >= model_->rowCount() && model_->canFetchMore())
                model_->fetchMore();
            if (row >= model_->rowCount() || (pass == 1 && row > start))
                break;
            if (model_->value(row, ColReview).toString() == "Waiting for you") {
                table_->selectRow(row);
                table_->scrollTo(model_->index(row, 0));
                return;
            }
        }
    resolutionNote_->setText(chips_->current() == "All" || chips_->current() == "Waiting for you"
                                 ? "No other record waits for your choice."
                                 : "No other record in this list waits for your choice. Choose All or Waiting for "
                                   "you to see the rest.");
}

void ConflictsPage::showConflict(int row)
{
    if (row < 0)
        return;
    conflictId_ = model_->value(row, ColId).toLongLong();
    accept_->setEnabled(false);
    QSqlDatabase db = app_->readDb();

    QMap<qint64, QString> pluginNames;
    {
        QSqlQuery q(db);
        q.exec("SELECT id, name FROM Plugins");
        while (q.next())
            pluginNames[q.value(0).toLongLong()] = q.value(1).toString();
    }
    originPlugin_ = pluginNames.value(model_->value(row, ColOriginId).toLongLong());
    objectId_ = model_->value(row, ColObjectId).toUInt();

    QString edid = model_->value(row, ColEditorId).toString();
    title_->setText(QString("%1  [%2:%3]").arg(edid.isEmpty() ? "(no editor id)" : edid,
                                              model_->value(row, ColType).toString(),
                                              model_->value(row, ColFormId).toString()));
    QString written = model_->value(row, ColResolvedIn).toString();
    summary_->setText(model_->value(row, ColSummary).toString() +
                      (written.isEmpty() ? QString() : "  ·  Written to " + written));

    // Columns: one per plugin in the chain, then the compiled result.
    QSqlQuery q(db);
    q.prepare("SELECT field_index, field, hard, position, plugin_id, value, status FROM ConflictFields "
              "WHERE conflict_id = ? ORDER BY field_index, position");
    q.addBindValue(conflictId_);
    q.exec();
    std::map<int, QString> fieldNames;
    std::map<int, bool> hard;
    std::map<int, std::map<int, FieldCell>> cells; // field index -> chain position (-1 = result) -> cell
    while (q.next()) {
        int fi = q.value(0).toInt();
        int pos = q.value(3).toInt();
        fieldNames[fi] = q.value(1).toString();
        hard[fi] = q.value(2).toBool();
        cells[fi][pos] = FieldCell{q.value(5).toString(), q.value(6).toString()};
    }
    QStringList chainNames;
    {
        QSqlQuery c(db);
        c.prepare("SELECT chain, winner_plugin_id FROM Conflicts WHERE id = ?");
        c.addBindValue(conflictId_);
        if (c.exec() && c.next())
            chainNames = c.value(0).toString().split(" > ");
    }
    QStringList pretty;
    for (int i = 0; i < chainNames.size(); ++i) {
        bool last = i == chainNames.size() - 1;
        pretty << (last ? "<b style='color:#3ddc84'>" + chainNames[i].toHtmlEscaped() + "</b> (winner)"
                        : chainNames[i].toHtmlEscaped());
    }
    chain_->setText("<span style='color:#8aa196'>Override chain:</span> " + pretty.join(" &nbsp;›&nbsp; "));

    int columns = static_cast<int>(chainNames.size());
    fields_->clear();
    fields_->setColumnCount(columns + 2);
    QStringList headers{"Field"};
    for (const auto& n : chainNames)
        headers << n;
    const int handling = model_->value(row, ColPreserved).toInt(); // 0 merged, 1 kept as is, 2 winner only
    const bool preserved = handling != 0;
    headers << (handling == 1 ? "Used in Game" : handling == 2 ? "Compiled (Winner)" : "Compiled Result");
    fields_->setHorizontalHeaderLabels(headers);
    fields_->setRowCount(static_cast<int>(fieldNames.size()));
    int r = 0;
    for (const auto& [fieldIndex, fieldName] : fieldNames) {
        const auto& row = cells[fieldIndex];
        auto cellAt = [&](int pos) {
            auto c = row.find(pos);
            return c == row.end() ? FieldCell{} : c->second;
        };
        auto* name = new QTableWidgetItem((hard[fieldIndex] ? QStringLiteral("⚠ ") : QString()) + fieldName);
        if (preserved) {
            name->setToolTip("Generic comparison: this record type is not described, so its fields are matched by "
                             "position and are not merged");
        } else if (hard[fieldIndex]) {
            name->setForeground(theme::kRed);
            name->setToolTip("Hard conflict: several plugins changed this field differently");
        }
        fields_->setItem(r, 0, name);
        for (int pos = 0; pos < columns; ++pos) {
            FieldCell c = cellAt(pos);
            auto* item = new QTableWidgetItem(c.value);
            item->setToolTip(c.value + "\n\n" + c.status);
            QColor tint = theme::statusTint(c.status);
            if (tint.isValid())
                item->setBackground(tint);
            if (c.status == "Base" || c.status == "Same" || c.status == "Absent")
                item->setForeground(theme::kMuted);
            fields_->setItem(r, pos + 1, item);
        }
        FieldCell result = cellAt(-1);
        auto* item = new QTableWidgetItem(result.value);
        item->setToolTip(result.value);
        item->setBackground(theme::statusTint("Result"));
        fields_->setItem(r, columns + 1, item);
        ++r;
    }
    fields_->horizontalHeader()->resizeSection(0, 150);
    for (int c = 1; c <= columns + 1; ++c)
        fields_->horizontalHeader()->resizeSection(c, 220);

    showPlan();
    showVerdict(row);

    resolution_->clear();
    resolution_->addItem("Automatic (recommended)");
    for (const auto& n : chainNames)
        resolution_->addItem("Force: " + n, n);
    QSqlQuery res(db);
    res.prepare("SELECT winner_plugin FROM UserResolutions WHERE origin_plugin = ? AND object_id = ?");
    res.addBindValue(originPlugin_);
    res.addBindValue(objectId_);
    if (res.exec() && res.next()) {
        int idx = resolution_->findData(res.value(0).toString());
        resolution_->setCurrentIndex(std::max(0, idx));
        resolutionNote_->setText("A user resolution is stored for this record.");
    } else {
        resolutionNote_->setText("By default compatible edits are merged and hard conflicts go to the last plugin "
                                 "that changed the field.");
    }
    resolution_->setEnabled(!originPlugin_.isEmpty());
    if (preserved) {
        resolution_->setEnabled(false);
        resolutionNote_->setText(
            handling == 2
                ? QString("Winner only: %1 records are compiled as the winning plugin's version, without merging "
                          "fields. Change the load order to choose a different version.")
                      .arg(model_->value(row, ColType).toString())
                : QString("Not merged: %1 records are preserved as they are, so the winning plugin's version is "
                          "used. Change the load order to choose a different version.")
                      .arg(model_->value(row, ColType).toString()));
    }
}

void ConflictsPage::showVerdict(int row)
{
    const QString winner = model_->value(row, ColWinner).toString().toHtmlEscaped();
    const QString review = model_->value(row, ColReview).toString();
    const int handling = model_->value(row, ColPreserved).toInt();
    const QString type = model_->value(row, ColConflict).toString();
    QString text;
    if (review == "Waiting for you") {
        text = tidyPlurals(QString("<b style='color:#f5c542'>Waiting for your choice.</b> %1 change(s) by other mods are not in "
                       "%2's version and the app will not carry them on its own. Choose per change under <i>Your "
                       "choices</i>, or Accept Automatic to keep %2's values (what the game uses today).")
                   .arg(waitingChanges_)
                   .arg(winner));
    } else if (review == "Your choice") {
        text = "<b style='color:#3ddc84'>Your choice is saved.</b> The next compilation uses it. Change it below "
               "at any time.";
    } else if (handling == 1 || handling == 2) {
        text = QString("<b>%1 wins.</b> Records of this type are compiled as the winning version, without merging "
                       "fields. Nothing to decide here; change the load order for another winner.")
                   .arg(winner);
    } else if (type.startsWith("Hard")) {
        text = QString("<b>%1 wins the contested fields.</b> Mods set the same value differently; the last one in "
                       "the load order wins, as in the game. Edits to other fields are merged in. Nothing to decide "
                       "unless you want another winner.")
                   .arg(winner);
    } else if (type.startsWith("Compatible")) {
        text = "<b>Merged.</b> The mods changed different fields; compiling combines them, so no edit is lost. "
               "Nothing to decide.";
    } else {
        text = QString("<b>%1 wins.</b> Only one mod's change is in play; nothing is lost. Nothing to decide.")
                   .arg(winner);
    }
    verdict_->setText(text);
    accept_->setVisible(review == "Waiting for you");
    tabs_->setTabText(1, waitingChanges_ ? QString("Your choices (%1 waiting)").arg(waitingChanges_)
                                         : QString("Your choices (patch plan)"));
    // Open where the decision is made when one waits; otherwise the field comparison.
    tabs_->setCurrentIndex(waitingChanges_ ? 1 : 0);
}

void ConflictsPage::showPlan()
{
    waitingChanges_ = 0;
    plan_->setRowCount(0);
    auto* p = app_->pipeline();
    const fo4mx::PatchPlan* plan = p ? p->patchPlan() : nullptr;
    if (!plan || originPlugin_.isEmpty()) {
        planNote_->setText("Run Analyse to see what a compatibility patch would do with this record's changes.");
        return;
    }
    const auto& s = p->session();
    const auto* origin = s.findPlugin(originPlugin_.toStdString());
    const fo4mx::PlanRecord* rec = nullptr;
    for (const auto& r : plan->records)
        if (origin && r.conflict->key == fo4mx::FormKey{origin->index, objectId_})
            rec = &r;
    if (!rec) {
        planNote_->setText("No change made by another plugin is missing from the winning version of this record.");
        return;
    }
    bool waiting = false;
    for (const auto& pe : rec->entries)
        if (pe.decision == fo4mx::PlanDecision::Pending) {
            waiting = true;
            ++waitingChanges_;
        }
    accept_->setEnabled(waiting);
    QString note = QString("Status: <b>%1</b>. Choose per change in the last column; each choice is saved at once.")
                       .arg(QString::fromStdString(fo4mx::planStatusName(rec->status)));
    planNote_->setToolTip("Green changes are carried by default, Yellow ones wait for your choice, Red and Unknown "
                          "ones are never carried. With \"Apply the compatibility patch plan\" on (Compilation), "
                          "the next compilation writes the record with the changes carried.");
    for (const auto& problem : rec->problems)
        note += "<br><span style='color:#ff5c5c'>" + QString::fromStdString(problem).toHtmlEscaped() + "</span>";
    if (!rec->masters.empty()) {
        QStringList masters;
        for (auto m : rec->masters)
            masters << QString::fromStdString(s.pluginName(m));
        note += "<br>Needs as masters: " + masters.join(", ").toHtmlEscaped();
    }
    planNote_->setTextFormat(Qt::RichText);
    planNote_->setText(note);

    plan_->setRowCount(static_cast<int>(rec->entries.size()));
    int row = 0;
    for (const auto& pe : rec->entries) {
        const auto& t = rec->conflict->changes[pe.change];
        const QString change = QString::fromStdString(
            (t.item.empty() ? t.before + " → " + t.after : std::string(fo4mx::changeOpName(t.op)) + " " + t.item) +
            (t.position.empty() ? std::string() : " (" + t.position + ")"));
        const QString fate = QString::fromStdString(
            std::string(fo4mx::changeStatusName(t.status)) +
            (t.lostAt != fo4mx::kInvalidPlugin ? " (" + s.pluginName(t.lostAt) + ")" : std::string()));
        auto cell = [&](int col, const QString& text) {
            auto* item = new QTableWidgetItem(text);
            item->setToolTip(text);
            plan_->setItem(row, col, item);
            return item;
        };
        cell(0, QString::fromStdString(t.field));
        cell(1, change);
        cell(2, QString::fromStdString(s.pluginName(t.source)));
        cell(3, fate);
        auto* cls = cell(4, QString::fromStdString(fo4mx::compatClassName(t.cls)));
        cls->setForeground(t.cls == fo4mx::CompatClass::Green    ? theme::kGreen
                           : t.cls == fo4mx::CompatClass::Yellow ? QColor("#f5c542")
                           : t.cls == fo4mx::CompatClass::Red    ? theme::kRed
                                                                 : theme::kMuted);
        cell(5, QString::fromStdString(t.rule + (pe.note.empty() ? "" : "; " + pe.note)));

        auto* choice = new QComboBox;
        if (pe.decision == fo4mx::PlanDecision::Locked) {
            choice->addItem("Never carried");
            choice->setEnabled(false);
        } else {
            const bool greenDefault = t.cls == fo4mx::CompatClass::Green;
            choice->addItem(greenDefault ? "Default: carry forward" : "Not decided (winner's value)", -1);
            choice->addItem("Carry forward", 0);
            choice->addItem("Keep the winner's value", 1);
            if (pe.decision == fo4mx::PlanDecision::User)
                choice->setCurrentIndex(pe.action == fo4mx::PlanAction::CarryForward ? 1 : 2);
            const QString changeId = QString::fromStdString(t.changeId);
            connect(choice, &QComboBox::activated, this, [this, choice, changeId] {
                if (!app_->setPlanDecision(originPlugin_, objectId_, changeId, choice->currentData().toInt()))
                    planNote_->setText("The choice could not be saved now (a task is running, or Analyse has "
                                       "not run). Try again when it is finished.");
                else
                    QMetaObject::invokeMethod(this, [this] {
                        reloadKeepingSelection();
                        planNote_->setText(planNote_->text() + "<br><span style='color:#3ddc84'>Your choice is saved "
                                                               "for the next compilation.</span>");
                    }, Qt::QueuedConnection);
            });
        }
        plan_->setCellWidget(row, 6, choice);
        ++row;
    }
    plan_->horizontalHeader()->resizeSection(0, 110);
    plan_->horizontalHeader()->resizeSection(1, 260);
    plan_->horizontalHeader()->resizeSection(2, 160);
    plan_->horizontalHeader()->resizeSection(3, 170);
    plan_->horizontalHeader()->resizeSection(4, 70);
    plan_->horizontalHeader()->resizeSection(5, 220);
    plan_->horizontalHeader()->setMinimumSectionSize(60);
    plan_->setColumnWidth(6, 230);
}

QVector<QPair<QString, quint32>> ConflictsPage::listedRecordsOf(const QString& plugin) const
{
    QVector<QPair<QString, quint32>> out;
    QSqlDatabase db = app_->readDb();
    if (!db.isOpen() || listFrom_.isEmpty())
        return out;
    // Every record of the list (not only the rows loaded so far) that the plugin takes part in.
    QSqlQuery q(db);
    q.prepare("SELECT o.name, c.object_id" + listFrom_ +
              " AND EXISTS (SELECT 1 FROM ConflictPlugins cx WHERE cx.conflict_id = c.id AND cx.plugin_id = "
              "(SELECT id FROM Plugins WHERE name = ?))");
    for (int i = 0; i < listBinds_.size(); ++i)
        q.bindValue(i, listBinds_[i]);
    q.bindValue(listBinds_.size(), plugin);
    if (q.exec())
        while (q.next())
            out.push_back({q.value(0).toString(), q.value(1).toUInt()});
    return out;
}

void ConflictsPage::chooseWinnerForListed(bool automatic)
{
    const QString plugin = plugin_->currentData().toString();
    if (plugin.isEmpty())
        return;
    const auto records = listedRecordsOf(plugin);
    if (records.isEmpty()) {
        QMessageBox::information(this, "Winner for listed records", plugin + " takes part in none of the listed records.");
        return;
    }
    const QString n = formatCount(records.size()) + (records.size() == 1 ? " record" : " records");
    const QString text =
        automatic ? "Put the winner of " + n + " back to automatic? The next compilation decides each winner itself "
                                               "(the load order, merged where it can)."
                  : "Make " + plugin + "'s version win " + n + " when compiling, whatever the load order?\n\n"
                    "Its whole version of each record is used: what the other plugins changed in these records is "
                    "lost, including changes the build would have merged or carried. You can undo it here (Back to "
                    "automatic) or record by record.";
    if (QMessageBox::question(this, "Winner for listed records", text) != QMessageBox::Yes)
        return;
    if (automatic)
        app_->clearResolutions(records);
    else
        app_->saveResolutions(records, plugin);
    reloadKeepingSelection();
    resolutionNote_->setText(automatic ? "Back to automatic for " + n + ": saved."
                                       : plugin + " wins " + n + " in the next compilation: saved.");
}

void ConflictsPage::applyResolution()
{
    if (originPlugin_.isEmpty())
        return;
    if (resolution_->currentIndex() <= 0) {
        app_->clearResolution(originPlugin_, objectId_);
        reloadKeepingSelection();
        resolutionNote_->setText("Back to automatic: saved. The next compilation decides the winner itself.");
    } else {
        const QString winner = resolution_->currentData().toString();
        app_->saveResolution(originPlugin_, objectId_, winner);
        reloadKeepingSelection();
        resolutionNote_->setText("Your choice is saved: " + winner + " wins this record in the next compilation.");
    }
}

} // namespace gui
