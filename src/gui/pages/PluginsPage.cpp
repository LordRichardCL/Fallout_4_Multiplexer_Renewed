#include "pages/PluginsPage.hpp"

#include "Format.hpp"
#include "Theme.hpp"
#include "models/SqlModel.hpp"
#include "widgets/Widgets.hpp"

#include "engine/PluginSummary.hpp"

#include <QScrollArea>
#include <QMessageBox>
#include <QDialog>
#include <QClipboard>
#include <QApplication>
#include <QEvent>
#include <QFile>
#include <QFrame>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QSettings>
#include <QCheckBox>
#include <QLabel>
#include <QFileDialog>
#include <QHeaderView>
#include <QStandardPaths>
#include <QLineEdit>
#include <QRegularExpression>
#include <QSet>
#include <QSplitter>
#include <QSqlQuery>
#include <QTableView>
#include <QTextBrowser>
#include <QUrl>
#include <QVBoxLayout>

#include <algorithm>
#include <functional>

namespace gui {

PluginsPage::PluginsPage(AppController* app, QWidget* parent) : Page(app, parent)
{
    auto* l = new QVBoxLayout(this);
    l->setContentsMargins(28, 24, 28, 18);
    l->setSpacing(10);
    search_ = new QLineEdit;
    search_->setPlaceholderText("Search plugins…");
    search_->setClearButtonEnabled(true);
    search_->setMinimumWidth(260);
    auto* exportBtn = makeButton("Export…", nullptr, "export");
    exportBtn->setToolTip("Save the blocking record types and every plugin's type, flags, record types, masters and "
                          "eligibility to a text file");
    l->addWidget(makePageHeader("Plugin Explorer", "Every plugin, and whether it can be compiled.", {search_, exportBtn},
                                "plugins",
                                "Every installed plugin with its type, records, masters and eligibility. Select one to "
                                "see why it can or cannot be compiled, the files that name it, and its record types. "
                                "\"Exclude from compilation\" keeps a plugin in the load order as it is (saved with Save "
                                "Settings)."));
    connect(exportBtn, &QPushButton::clicked, this, [this] {
        QString path = QFileDialog::getSaveFileName(
            this, "Export plugin report",
            QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation) + "/PluginReport.txt", "Text (*.txt)");
        if (path.isEmpty())
            return;
        QFile f(path);
        if (f.open(QIODevice::WriteOnly | QIODevice::Text))
            f.write(exportText().toUtf8());
    });
    chips_ = new FilterChips({"All", "ESM", "ESP", "ESL", "Generated", "Conflicting", "Disabled", "Will compile", "Stays",
                             "Holding Back", "Redundant", "Blocking Types"},
                             nullptr, true);
    chips_->setToolTip("Holding Back: plugins that stay in the load order and keep others there as their masters, "
                       "most first (those others would compile if they did). Redundant: plugins none of whose "
                       "records reach the game, and whether they can be switched off to free a slot. Blocking Types: record types the "
                       "compiler does not support yet, and how many plugins supporting each one would make "
                       "compilable");
    // The game loads the active plugins; the others are listed only when asked for.
    showInactive_ = new ToggleSwitch("Show inactive plugins");
    showInactive_->setToolTip("Plugins in Data that are not enabled. They are never compiled. Scan with \"Also "
                              "preview inactive plugins\" (Settings → Scan) to see what each would bring if enabled.");
    showInactive_->setChecked(QSettings().value("plugins/showInactive", false).toBool());
    auto* chipRow = new QHBoxLayout;
    chipRow->addWidget(chips_, 1);
    auto* inactiveLabel = new QLabel("Show inactive plugins");
    inactiveLabel->setToolTip(showInactive_->toolTip());
    chipRow->addWidget(inactiveLabel);
    chipRow->addWidget(showInactive_);
    l->addLayout(chipRow);
    connect(showInactive_, &QCheckBox::toggled, this, [this](bool on) {
        QSettings().setValue("plugins/showInactive", on);
        reload();
    });
    chips_->setToolTip(chips_->toolTip() + "\nStays: every plugin that will not be compiled (it cannot be, you kept it, "
                                           "base game, not enabled or unreadable), so Will compile + Stays = all plugins");

    // Plugin analysis summary: every analysed plugin, eligible or not, by file type. Clicking a card
    // filters the table through the chips above.
    summary_ = new QWidget;
    auto* sumRow = new QHBoxLayout(summary_);
    sumRow->setContentsMargins(0, 0, 0, 0);
    sumRow->setSpacing(10);
    total_ = makeSummaryCard("Total Plugins", "All", theme::kText, false);
    eligible_ = makeSummaryCard("Will compile", "Will compile", theme::kGreen, true);
    ineligible_ = makeSummaryCard("Stays in load order", "Stays", theme::kYellow, true);
    sumRow->addWidget(total_.frame, 2);
    sumRow->addWidget(eligible_.frame, 3);
    sumRow->addWidget(ineligible_.frame, 3);
    l->addWidget(summary_);

    auto* split = new QSplitter(Qt::Horizontal);
    table_ = new QTableView;
    styleTable(table_);
    model_ = new SqlModel(this);
    table_->setModel(model_);
    enableColumnChooser(table_, {}, {10}, [this](int c, bool hidden) {
        if (!generatedMode_ && !blockersMode_) {
            if (hidden)
                hiddenColumns_.insert(c);
            else
                hiddenColumns_.remove(c);
        }
    });
    split->addWidget(table_);

    auto* side = new QWidget;
    auto* sl = new QVBoxLayout(side);
    sl->setContentsMargins(8, 0, 0, 0);
    details_ = new QTextBrowser;
    details_->setOpenExternalLinks(false);
    details_->setOpenLinks(false);
    // A plugin named in the details opens it.
    connect(details_, &QTextBrowser::anchorClicked, this, [this](const QUrl& url) {
        if (url.scheme() == "plugin")
            focusPlugin(QUrl::fromPercentEncoding(url.path().toUtf8()));
    });
    sl->addWidget(details_, 1);
    exclude_ = makeButton("Exclude from compilation", nullptr, "block");
    exclude_->setEnabled(false);
    sl->addWidget(exclude_);
    redirect_ = makeButton("Keep as it is (no redirection)", nullptr, "block");
    redirect_->setToolTip("Master Redirection: never copy this plugin with its masters pointing at the outputs. "
                          "Its compiled masters then stay in the load order with it.");
    redirect_->setEnabled(false);
    sl->addWidget(redirect_);
    keepOff_ = makeButton("Keep switched off", nullptr, "block");
    keepOff_->setToolTip(
        "For a plugin an earlier build compiled (Apply to Game switched it off, and a build that no longer compiles it "
        "switches it back on), or one switched off in your load order that a build of all plugins reads: keep it "
        "switched off instead. It is no longer read as a source, and Apply leaves it off. Takes effect at the next "
        "Update Build.");
    keepOff_->setVisible(false);
    sl->addWidget(keepOff_);
    switchOff_ = makeButton("Switch Off…", nullptr, "block");
    switchOff_->setObjectName("switchOffRedundant");
    switchOff_->setToolTip("Choose which of these plugins to switch off in your load order. Your newest saves and the "
                           "load order file are backed up first, and Switch Back On undoes it.");
    switchOff_->hide();
    connect(switchOff_, &QPushButton::clicked, this, [this] { chooseSwitch(false); });
    sl->addWidget(switchOff_);
    switchOn_ = makeButton("Switch Back On…", nullptr, "refresh");
    switchOn_->setObjectName("switchBackOn");
    switchOn_->setToolTip("The plugins switched off here that are still off: choose which to switch on again.");
    switchOn_->hide();
    connect(switchOn_, &QPushButton::clicked, this, [this] { chooseSwitch(true); });
    connect(app_, &AppController::busyChanged, this, [this] { updateSwitchButtons(); }); // not during a task
    sl->addWidget(switchOn_);
    split->addWidget(side);
    split->setStretchFactor(0, 3);
    split->setStretchFactor(1, 2);
    l->addWidget(split, 1);

    connect(chips_, &FilterChips::changed, this, [this] { reload(); });
    connect(search_, &QLineEdit::textChanged, this, [this] { reload(); });
    connect(table_, &QTableView::clicked, this, [this](const QModelIndex& i) { showDetails(i.row()); });
    connect(table_->selectionModel(), &QItemSelectionModel::currentRowChanged, this,
            [this](const QModelIndex& i) { showDetails(i.row()); });
    connect(exclude_, &QPushButton::clicked, this, [this] {
        if (selectedPlugin_.isEmpty())
            return;
        bool excluded = app_->excludedPlugins().contains(selectedPlugin_, Qt::CaseInsensitive);
        app_->setExcluded(selectedPlugin_, !excluded);
    });
    connect(keepOff_, &QPushButton::clicked, this, [this] {
        if (selectedPlugin_.isEmpty())
            return;
        const bool off = app_->keepSwitchedOff().contains(selectedPlugin_, Qt::CaseInsensitive);
        app_->setKeepSwitchedOff(selectedPlugin_, !off);
    });
    connect(redirect_, &QPushButton::clicked, this, [this] {
        if (selectedPlugin_.isEmpty())
            return;
        const bool kept = app_->notRedirected().contains(selectedPlugin_, Qt::CaseInsensitive);
        app_->setRedirect(selectedPlugin_, kept);
    });
}

QString PluginsPage::linked(const QString& escaped) const
{
    // Whole names only, longest first, never inside another match.
    struct Hit {
        int at, length;
        QString name;
    };
    std::vector<Hit> hits;
    auto boundary = [&](int i) {
        return i < 0 || i >= escaped.size() || !(escaped[i].isLetterOrNumber() || escaped[i] == '_' || escaped[i] == '-');
    };
    for (const auto& n : linkNames_)
        for (int from = 0;;) {
            const int at = static_cast<int>(escaped.indexOf(n, from, Qt::CaseInsensitive));
            if (at < 0)
                break;
            from = at + 1;
            if (!boundary(at - 1) || !boundary(at + static_cast<int>(n.size())))
                continue;
            const bool overlaps = std::any_of(hits.begin(), hits.end(), [&](const Hit& h) {
                return at < h.at + h.length && h.at < at + static_cast<int>(n.size());
            });
            if (!overlaps)
                hits.push_back({at, static_cast<int>(n.size()), n});
        }
    std::sort(hits.begin(), hits.end(), [](const Hit& a, const Hit& b) { return a.at < b.at; });
    QString out;
    int pos = 0;
    for (const auto& h : hits) {
        out += escaped.mid(pos, h.at - pos);
        const QString shown = escaped.mid(h.at, h.length);
        out += "<a href=\"plugin:" + QString::fromUtf8(QUrl::toPercentEncoding(h.name)) +
               "\" style='color:#5cb8ff'>" + shown + "</a>";
        pos = h.at + h.length;
    }
    return out + escaped.mid(pos);
}

void PluginsPage::focusPlugin(const QString& name)
{
    chips_->setCurrent("All");
    search_->blockSignals(true);
    search_->setText(name);
    search_->blockSignals(false);
    {
        // An inactive plugin asked for by name is shown, whatever the switch says.
        QSqlQuery q(app_->readDb());
        q.prepare("SELECT active FROM Plugins WHERE name = ? COLLATE NOCASE");
        q.addBindValue(name);
        if (q.exec() && q.next() && !q.value(0).toBool() && !showInactive_->isChecked()) {
            QSignalBlocker b(showInactive_);
            showInactive_->setChecked(true);
        }
    }
    reload();
    for (int r = 0; r < model_->rowCount(); ++r)
        if (model_->value(r, 1).toString().compare(name, Qt::CaseInsensitive) == 0) {
            table_->selectRow(r);
            showDetails(r);
            break;
        }
}

void PluginsPage::refresh()
{
    reload();
}

PluginsPage::SummaryCard PluginsPage::makeSummaryCard(const QString& title, const QString& chip, const QColor& accent,
                                                      bool breakdown)
{
    SummaryCard c;
    c.frame = new QFrame;
    c.frame->setObjectName("Card");
    c.frame->setProperty("chip", chip);
    c.frame->setCursor(Qt::PointingHandCursor);
    c.frame->setToolTip(chip == "All" ? "Show every plugin" : "Show only " + chip.toLower() + " plugins in the table");
    // A subtle accent: a thin coloured edge and the number in the accent colour.
    const QString edge = QString("rgba(%1,%2,%3,%4)").arg(accent.red()).arg(accent.green()).arg(accent.blue());
    c.frame->setStyleSheet(QString("QFrame#Card { border-left: 3px solid %1; }").arg(edge.arg(breakdown ? "0.55" : "0.25")));
    c.frame->installEventFilter(this);

    auto* outer = new QHBoxLayout(c.frame);
    outer->setContentsMargins(16, 10, 16, 10);
    outer->setSpacing(18);
    auto* head = new QVBoxLayout;
    head->setSpacing(2);
    auto* label = new QLabel(title.toUpper());
    label->setObjectName("CardLabel");
    c.value = new QLabel(QStringLiteral("—"));
    c.value->setObjectName("CardValue");
    c.value->setStyleSheet(QString("color: %1;").arg(accent.name()));
    c.hint = new QLabel(QStringLiteral(" "));
    c.hint->setObjectName("CardHint");
    c.hint->setWordWrap(true);
    head->addWidget(label);
    head->addWidget(c.value);
    head->addWidget(c.hint);
    head->addStretch();
    outer->addLayout(head);
    if (breakdown) {
        auto* grid = new QGridLayout;
        grid->setHorizontalSpacing(14);
        grid->setVerticalSpacing(1);
        int row = 0;
        for (auto [name, slot] : {std::pair<const char*, QLabel**>{"ESL", &c.esl},
                                  {"ESL-flagged ESP", &c.eslFlaggedEsp},
                                  {"ESP", &c.esp},
                                  {"ESM", &c.esm},
                                  {"Medium", &c.medium}}) {
            auto* n = new QLabel(name);
            n->setObjectName("CardHint");
            *slot = new QLabel(QStringLiteral("—"));
            (*slot)->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
            (*slot)->setStyleSheet("font-weight: 600;");
            grid->addWidget(n, row, 0);
            grid->addWidget(*slot, row, 1);
            if (slot == &c.medium) {
                c.mediumName = n;
                n->hide();
                (*slot)->hide();
            }
            ++row;
        }
        outer->addSpacing(12);
        outer->addLayout(grid);
    }
    outer->addStretch(1);
    c.frame->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    return c;
}

bool PluginsPage::eventFilter(QObject* watched, QEvent* event)
{
    if (event->type() == QEvent::MouseButtonRelease)
        for (const auto* c : {&total_, &eligible_, &ineligible_})
            if (watched == c->frame) {
                chips_->setCurrent(c->frame->property("chip").toString());
                return true;
            }
    return Page::eventFilter(watched, event);
}

// Counts from the analysis results the table shows (Plugins.type and Plugins.eligibility), with the
// rules of fo4mx::PluginSummary.
void PluginsPage::updateSummary()
{
    fo4mx::PluginSummary s;
    QSqlDatabase db = app_->readDb();
    if (db.isOpen()) {
        QSqlQuery q(db);
        if (q.exec("SELECT type, eligibility, COUNT(*) FROM Plugins GROUP BY type, eligibility"))
            while (q.next())
                s.add(q.value(0).toString().toStdString(), q.value(1).toString().toStdString(),
                      static_cast<size_t>(q.value(2).toLongLong()));
    }
    auto n = [&](size_t v) { return s.total ? formatCount(qint64(v)) : QStringLiteral("—"); };
    total_.value->setText(n(s.total));
    total_.hint->setText(s.total ? "analysed in this load order" : "Run Scan and Analyse");
    for (auto [card, counts] : {std::pair<SummaryCard*, const fo4mx::PluginTypeCounts*>{&eligible_, &s.eligible},
                                {&ineligible_, &s.ineligible}}) {
        card->value->setText(n(counts->total));
        card->esl->setText(n(counts->esl));
        card->eslFlaggedEsp->setText(n(counts->eslFlaggedEsp));
        card->esp->setText(n(counts->esp));
        card->esm->setText(n(counts->esm));
        card->medium->setText(n(counts->medium));
        card->medium->setVisible(counts->medium != 0);
        card->mediumName->setVisible(counts->medium != 0);
        card->esm->setToolTip(counts->eslFlaggedEsm
                                  ? QString("including %1 ESM files with the ESL flag").arg(counts->eslFlaggedEsm)
                                  : QString());
    }
    eligible_.hint->setText(s.total ? "will be compiled" : " ");
    QStringList why;
    if (s.notEligibleIneligible)
        why << QString("%1 cannot compile").arg(formatCount(qint64(s.notEligibleIneligible)));
    if (s.retained)
        why << QString("%1 base game or kept by you").arg(formatCount(qint64(s.retained)));
    if (s.inactive)
        why << QString("%1 not enabled").arg(formatCount(qint64(s.inactive)));
    if (s.error)
        why << QString("%1 unreadable").arg(formatCount(qint64(s.error)));
    if (s.otherStatus)
        why << QString("%1 other").arg(formatCount(qint64(s.otherStatus)));
    ineligible_.hint->setText(why.isEmpty() ? QStringLiteral(" ") : why.join(" · "));
    ineligible_.hint->setToolTip("Cannot compile: holds something the compiler cannot reproduce, or another plugin "
                                 "that stays needs it as a master. Base game or kept by you: base game, Creation Club, "
                                 "excluded or not chosen. Not enabled: switched off. Unreadable: damaged or missing "
                                 "masters.");
    // The card matching the current filter is raised slightly.
    const QString chip = chips_->current();
    for (auto* c : {&total_, &eligible_, &ineligible_}) {
        const bool on = c->frame->property("chip").toString() == chip;
        QString sheet = c->frame->styleSheet();
        sheet.remove(QRegularExpression(" background: [^;]*;"));
        if (on)
            sheet.replace("QFrame#Card {", "QFrame#Card { background: #1c2420;");
        c->frame->setStyleSheet(sheet);
    }
}

void PluginsPage::reload()
{
    linkNames_.clear();
    {
        QSqlQuery n(app_->readDb());
        if (n.exec("SELECT name FROM Plugins"))
            while (n.next())
                linkNames_ << n.value(0).toString().toHtmlEscaped();
        std::sort(linkNames_.begin(), linkNames_.end(), [](const QString& a, const QString& b) { return a.size() > b.size(); });
    }
    QString chip = chips_->current();
    generatedMode_ = chip == "Generated";
    blockersMode_ = chip == "Blocking Types";
    QVariantList binds;
    QString sql;
    QString like = "%" + search_->text().trimmed() + "%";
    if (blockersMode_) {
        sql = "SELECT signature AS Type, unlocks AS 'Would Unlock', sole_blocker AS 'Only Blocker In', "
              "plugins AS 'Found In', records AS Records, name AS Name, category AS Category, support AS Support "
              "FROM EligibilityBlockers WHERE signature LIKE ? OR name LIKE ? OR category LIKE ? "
              "ORDER BY unlocks DESC, plugins DESC, signature";
        binds << like << like << like;
        model_->setNumberColumns({1, 2, 3, 4});
        model_->setBytesColumns({});
        model_->setStatusColumns({});
    } else if (generatedMode_) {
        sql = "SELECT output_index + 1 AS '#', output_name AS 'Plugin Name', CASE light WHEN 1 THEN 'ESL Flagged ESP' "
              "ELSE 'ESP' END AS Type, record_count AS Records, new_records AS 'New', overrides AS Overrides, "
              "size_bytes AS Size, masters AS Masters FROM CompilationGroups WHERE record_count > 0 AND output_name LIKE ? "
              "ORDER BY output_index";
        binds << like;
        model_->setNumberColumns({3, 4, 5});
        model_->setBytesColumns({6});
        model_->setStatusColumns({});
    } else {
        QString where = "name LIKE ?";
        binds << like;
        if (chip == "ESM")
            where += " AND type IN ('ESM', 'Medium ESM')";
        else if (chip == "ESP")
            where += " AND type IN ('ESP', 'Medium ESP')";
        else if (chip == "ESL")
            where += " AND type IN ('ESL', 'ESL Flagged ESP', 'ESL Flagged ESM')";
        else if (chip == "Conflicting")
            where += " AND conflict_count > 0";
        else if (chip == "Disabled")
            where += " AND active = 0";
        else if (chip == "Will compile")
            where += " AND eligibility = 'Eligible'";
        else if (chip == "Stays")
            where += " AND eligibility <> 'Eligible'"; // as the summary: everything that will not be compiled
        else if (chip == "Redundant") {
            QStringList marks;
            for (const auto& r : app_->redundantPlugins()) {
                binds << QString::fromStdString(app_->pipeline()->session().pluginName(r.plugin));
                marks << "?";
            }
            where += " AND name IN (" + marks.join(",") + ")";
        }
        const bool holding = chip == "Holding Back";
        if (holding)
            where += " AND holds_back > 0";
        // "Disabled" lists them whatever the switch says: that is what it is for.
        if (!showInactive_->isChecked() && chip != "Disabled")
            where += " AND active = 1";
        // Whether it compiles comes first, in plain words, with the first reason beside it.
        sql = "SELECT load_order_hex AS '#', name AS 'Plugin', " + plainStatusSql() +
              " AS 'Compiles?', CASE WHEN eligibility = 'Eligible' THEN '' WHEN active = 0 AND ip.plugin IS NOT NULL "
              "THEN 'If enabled: ' || CASE ip.likely_compiles WHEN 1 THEN 'likely compiles' ELSE 'likely stays' END || "
              "CASE WHEN ip.conflicts > 0 THEN ', conflicts on ' || ip.conflicts || ' record(s)' ELSE '' END "
              "WHEN instr(eligibility_reason, '; ') > 0 "
              "THEN substr(eligibility_reason, 1, instr(eligibility_reason, '; ') - 1) ELSE eligibility_reason END AS "
              "Why, type AS Type, record_count AS Records, conflict_count AS Conflicts, master_count AS Masters, " +
              QString(holding ? "redirect_note AS 'Master Redirection'" : "source_mod AS Mod") + ", " +
              QString(holding ? "holds_back AS 'Would Also Compile'" : "support AS Support") + ", id FROM Plugins LEFT JOIN InactivePreview ip ON ip.plugin = Plugins.name WHERE " +
              where +
              (holding ? " ORDER BY holds_back DESC, name"
                       : " ORDER BY active DESC, CASE WHEN load_order < 0 THEN 99999 ELSE load_order END, name");
        model_->setNumberColumns(holding ? QSet<int>{5, 6, 7, 9} : QSet<int>{5, 6, 7});
        model_->setBytesColumns({});
        model_->setStatusColumns({2});
    }
    model_->setMonoColumns({0});
    model_->load(app_->readDb(), sql, binds);
    summary_->setVisible(!generatedMode_ && !blockersMode_);
    updateSummary();
    // The plugin list hides the id and the columns you chose to hide (never "Would Also Compile", the point of
    // Holding Back); the other lists show every column.
    const bool holdingNow = chips_->current() == "Holding Back";
    for (int c = 0; c < model_->columnCount(); ++c)
        table_->setColumnHidden(c, !generatedMode_ && !blockersMode_ &&
                                       (c == 10 || (hiddenColumns_.contains(c) && !(holdingNow && c == 9))));
    fitColumns(table_);
    if (blockersMode_) {
        QString held = meta("blocked_by_types"), all = meta("unlocked_by_all_types");
        details_->setHtml(QString("<h3 style='color:#3ddc84'>What blocks compilation</h3>"
                                  "<p>%1 plugins are held back only by record types the compiler does not support yet. "
                                  "Supporting every type listed would make %2 more plugins compilable.</p>"
                                  "<p><b>Would Unlock</b>: plugins that become compilable if only this type is added, "
                                  "including plugins kept in the load order because something depends on them.<br>"
                                  "<b>Only Blocker In</b>: plugins where this is the only unsupported type.<br>"
                                  "<b>Found In</b>: plugins that contain the type.</p>"
                                  "<p style='color:#8aa196'>Select a type to see the plugins it blocks.</p>")
                              .arg(held.isEmpty() ? "0" : held, all.isEmpty() ? "0" : all));
        exclude_->setEnabled(false);
        redirect_->setEnabled(false);
        keepOff_->setVisible(false);
        return;
    }
    updateSwitchButtons();
    details_->setHtml(chip == "Redundant" ? redundantHtml()
                                          : "<p style='color:#8aa196'>Select a plugin to see its details.</p>");
    exclude_->setEnabled(false);
    redirect_->setEnabled(false);
    keepOff_->setVisible(false);
}

void PluginsPage::updateSwitchButtons()
{
    const bool shown = chips_->current() == "Redundant" && !app_->busy();
    const QStringList off = shown ? app_->pluginsSwitchedOff() : QStringList();
    size_t can = 0;
    if (shown)
        for (const auto& r : app_->redundantPlugins())
            can += r.canSwitchOff() &&
                   !off.contains(QString::fromStdString(app_->pipeline()->session().pluginName(r.plugin)), Qt::CaseInsensitive);
    switchOff_->setVisible(can > 0);
    switchOff_->setText(QString("Switch Off… (%1 can be)").arg(can));
    switchOn_->setVisible(!off.isEmpty());
    switchOn_->setText(QString("Switch Back On… (%1)").arg(off.size()));
}

void PluginsPage::chooseSwitch(bool on)
{
    auto* p = app_->pipeline();
    if (!p || !p->scanned() || app_->busy())
        return;
    const auto& session = p->session();
    const QStringList already = app_->pluginsSwitchedOff();
    struct Row {
        QString name, about;
        QStringList together; // off with it, as they need it
        bool light = false;
        QCheckBox* box = nullptr;
    };
    std::vector<Row> rows;
    if (on) {
        for (const auto& n : already)
            rows.push_back({n, {}, {}, false, nullptr});
    } else {
        for (const auto& r : app_->redundantPlugins()) {
            const QString name = QString::fromStdString(session.pluginName(r.plugin));
            if (!r.canSwitchOff() || already.contains(name, Qt::CaseInsensitive))
                continue;
            const auto& info = session.plugins[r.plugin];
            Row row{name, QString::fromStdString(fo4mx::describeRedundant(r)), {}, info.isLight(), nullptr};
            if (r.undoes)
                row.about += " Off, other mods' changes it undoes return.";
            if (info.eligibility == fo4mx::Eligibility::Eligible)
                row.about += " Will compile, so its slot goes with your next build anyway.";
            for (auto d : r.together)
                row.together << QString::fromStdString(session.pluginName(d));
            rows.push_back(std::move(row));
        }
    }
    if (rows.empty())
        return;
    const QString title = on ? "Switch back on" : "Switch off redundant plugins";
    QDialog dlg(this);
    dlg.setObjectName("switchPluginsDialog");
    dlg.setWindowTitle(title);
    dlg.resize(720, 560);
    auto* v = new QVBoxLayout(&dlg);
    auto* intro = new QLabel(
        on ? "Tick the plugins to switch on again in your load order. Close your mod manager first."
           : "Tick the plugins to switch off in your load order. None of their records reach the game, but a mod can "
             "matter in ways no file shows, so check its page if you are not sure. Close your mod manager first; your "
             "newest saves and the load order file are backed up.");
    intro->setWordWrap(true);
    v->addWidget(intro);
    auto* scroll = new QScrollArea;
    scroll->setWidgetResizable(true);
    auto* list = new QWidget;
    auto* lv = new QVBoxLayout(list);
    for (auto& r : rows) {
        r.box = new QCheckBox(r.name);
        r.box->setChecked(r.name.compare(selectedPlugin_, Qt::CaseInsensitive) == 0);
        lv->addWidget(r.box);
        if (!r.about.isEmpty()) {
            auto* about = new QLabel(r.about);
            about->setObjectName("OptionDescription");
            about->setWordWrap(true);
            about->setContentsMargins(26, 0, 0, 4);
            lv->addWidget(about);
        }
    }
    lv->addStretch();
    scroll->setWidget(list);
    v->addWidget(scroll, 1);
    auto* note = new QLabel;
    note->setObjectName("switchPluginsNote");
    note->setWordWrap(true);
    note->setAlignment(Qt::AlignLeft | Qt::AlignTop);
    note->setMinimumHeight(on ? 0 : note->fontMetrics().lineSpacing() * 5); // room for the save's part at any time
    v->addWidget(note);
    auto* buttons = new QHBoxLayout;
    auto* all = makeButton("Select All");
    auto* copy = makeButton("Copy List", nullptr, "export");
    copy->setToolTip("The ticked plugins' names, one per line, to do it in your mod manager yourself.");
    auto* go = makeButton(on ? "Switch On" : "Switch Off", "Primary");
    go->setObjectName("switchPluginsGo");
    auto* cancel = makeButton("Cancel");
    buttons->addWidget(all);
    buttons->addWidget(copy);
    buttons->addStretch();
    buttons->addWidget(cancel);
    buttons->addWidget(go);
    v->addLayout(buttons);
    auto ticked = [&] {
        QStringList names;
        for (const auto& r : rows)
            if (r.box->isChecked())
                names << r.name;
        return names;
    };
    auto update = [&] {
        const QStringList names = ticked();
        size_t full = 0, light = 0;
        for (const auto& r : rows)
            if (r.box->isChecked())
                (r.light ? light : full)++;
        go->setEnabled(!names.isEmpty());
        copy->setEnabled(!names.isEmpty());
        if (on || names.isEmpty())
            note->setText(on ? QString() : QString("Nothing ticked."));
        else
            note->setText(QString("%1 ticked: frees %2 full and %3 light plugin slots. ").arg(names.size()).arg(full).arg(light) +
                          app_->newestSaveNote(names));
    };
    // Several boxes can change at once (Select All, one that takes others along): the text follows once, after them.
    int changing = 0;
    auto change = [&](const std::function<void()>& boxes) {
        ++changing;
        boxes();
        if (--changing == 0)
            update();
    };
    // One that is needed by another goes off only with it.
    for (auto& r : rows)
        connect(r.box, &QCheckBox::toggled, &dlg, [&, name = r.name, together = r.together](bool checked) {
            change([&] {
                for (auto& other : rows)
                    if (checked ? together.contains(other.name) : other.together.contains(name))
                        other.box->setChecked(checked);
            });
        });
    for (auto& r : rows) // the plugin selected in the table, with what goes along
        if (r.box->isChecked())
            for (auto& other : rows)
                if (r.together.contains(other.name))
                    other.box->setChecked(true);
    connect(all, &QPushButton::clicked, &dlg, [&] {
        change([&] {
            for (auto& r : rows)
                r.box->setChecked(true);
        });
    });
    connect(copy, &QPushButton::clicked, &dlg, [&] { QApplication::clipboard()->setText(ticked().join("\n")); });
    connect(cancel, &QPushButton::clicked, &dlg, &QDialog::reject);
    connect(go, &QPushButton::clicked, &dlg, &QDialog::accept);
    update();
    if (dlg.exec() != QDialog::Accepted)
        return;
    QString message;
    const bool ok = on ? app_->switchPluginsBackOn(ticked(), &message) : app_->switchPluginsOff(ticked(), &message);
    if (ok)
        QMessageBox::information(this, title, message);
    else
        QMessageBox::warning(this, title, message);
    updateSwitchButtons();
}

// What the Redundant list is and what it adds up to; `plugin` given: that plugin's own line (empty when it is
// not redundant).
QString PluginsPage::redundantHtml(const QString& plugin) const
{
    const auto& list = app_->redundantPlugins();
    if (!plugin.isEmpty()) {
        for (const auto& r : list) {
            const auto& s = app_->pipeline()->session();
            if (QString::fromStdString(s.pluginName(r.plugin)).compare(plugin, Qt::CaseInsensitive) != 0)
                continue;
            return QString("<p><b style='color:%1'>Redundant.</b> %2 %3</p>")
                .arg(r.canSwitchOff() ? "#3ddc84" : "#f2c94c",
                     linked(QString::fromStdString(fo4mx::describeRedundant(r)).toHtmlEscaped()),
                     linked(QString::fromStdString(fo4mx::redundantAction(s, r)).toHtmlEscaped()));
        }
        return {};
    }
    auto* p = app_->pipeline();
    if (!p || !p->scanned() || !p->conflicts())
        return "<h3 style='color:#3ddc84'>Redundant plugins</h3><p>Run Scan and Analyse to look for them.</p>";
    const QString total = QString::fromStdString(fo4mx::redundantTotal(p->session(), list));
    return "<h3 style='color:#3ddc84'>Redundant plugins</h3><p><b>" +
           (!total.isEmpty() ? total : list.empty() ? QString("None found.") : QString("None can be switched off as they are.")) +
           "</b></p><p>None of these plugins' records reach the game: they are copies of the original, or later "
           "plugins replace them. Select one to see why, and what still needs it (a master, its archives, scripts "
           "or settings files naming it). A plugin can matter in ways no file shows, so check its mod page, and "
           "use <b>Switch Off…</b> below, or your mod manager; then Scan again.</p><p>Plugins marked <b>Will compile</b> give up "
           "their slot with your next build anyway; the ones that stay in the load order gain you the most.</p>";
}

QString PluginsPage::exportText()
{
    QSqlDatabase db = app_->readDb();
    QStringList out;
    out << "Fallout 4 Multiplexer Renewed - plugin report"
        << QString("Plugins held back only by record types: %1; supporting every blocking type would unlock %2")
               .arg(meta("blocked_by_types"), meta("unlocked_by_all_types"))
        << "";

    // Blocking types, each with the plugins it blocks and what else those plugins need.
    QSet<QString> unsupported;
    out << "[Blocking record types]"
        << "Type\tName\tWould Unlock\tOnly Blocker In\tFound In\tRecords\tCategory\tSupport";
    QSqlQuery b(db);
    b.exec("SELECT signature, name, unlocks, sole_blocker, plugins, records, category, support FROM EligibilityBlockers "
           "ORDER BY unlocks DESC, plugins DESC, signature");
    QList<QStringList> blockers;
    while (b.next()) {
        QStringList row;
        for (int c = 0; c < 8; ++c)
            row << b.value(c).toString();
        unsupported.insert(row[0]);
        blockers << row;
        out << row.join('\t');
    }
    out << "";
    QList<QPair<QString, QString>> plugins; // name, record types
    QSqlQuery pl(db);
    pl.exec("SELECT name, record_types FROM Plugins WHERE active = 1 AND eligibility IN ('Eligible', 'Ineligible') "
            "ORDER BY load_order");
    while (pl.next())
        plugins.append({pl.value(0).toString(), pl.value(1).toString()});
    for (const auto& row : blockers) {
        out << "[" + row[0] + " - " + row[1] + " blocks]" << "Plugin\tAll unsupported types it contains";
        for (const auto& [name, types] : plugins) {
            QStringList needs;
            bool has = false;
            for (const auto& t : types.split(", ", Qt::SkipEmptyParts)) {
                QString sig = t.section(' ', 0, 0);
                if (unsupported.contains(sig))
                    needs << t;
                has |= sig == row[0];
            }
            if (has)
                out << name + "\t" + needs.join(", ");
        }
        out << "";
    }

    // Every plugin.
    out << "[Plugins]"
        << "Load Order\tPlugin\tType\tHeader Flags\tActive\tEligibility\tReason\tRecords\tNew\tOverrides\t"
           "Record Types\tMod\tMasters\tAuthor\tSupport";
    QSqlQuery all(db);
    all.exec("SELECT p.load_order_hex, p.name, p.type, printf('0x%08X', p.flags), p.active, p.eligibility, "
             "p.eligibility_reason, p.record_count, p.new_records, p.override_count, p.record_types, p.source_mod, "
             "(SELECT group_concat(master_name, ', ') FROM Masters m WHERE m.plugin_id = p.id), p.author, p.support "
             "FROM Plugins p ORDER BY p.active DESC, CASE WHEN p.load_order < 0 THEN 99999 ELSE p.load_order END, "
             "p.name");
    while (all.next()) {
        QStringList row;
        for (int c = 0; c < 15; ++c) {
            QString v = all.value(c).toString();
            if (c == 4)
                v = all.value(c).toInt() ? "yes" : "no";
            row << v.replace('\t', ' ').replace('\n', ' ');
        }
        out << row.join('\t');
    }
    return out.join('\n') + '\n';
}

void PluginsPage::showBlocker(int row)
{
    QString sig = model_->value(row, 0).toString();
    QSet<QString> unsupported;
    {
        QSqlQuery b(app_->readDb());
        b.exec("SELECT signature FROM EligibilityBlockers");
        while (b.next())
            unsupported.insert(b.value(0).toString());
    }
    QSqlQuery q(app_->readDb());
    q.prepare("SELECT name, record_types, eligibility FROM Plugins WHERE active = 1 AND eligibility IN ('Eligible', "
              "'Ineligible') AND (', ' || record_types) LIKE ? ORDER BY load_order");
    q.addBindValue("%, " + sig + " %");
    q.exec();
    QStringList rows;
    while (q.next()) {
        QStringList blockers;
        for (const auto& t : q.value(1).toString().split(", ")) {
            QString type = t.section(' ', 0, 0);
            if (unsupported.contains(type))
                blockers << (type == sig ? "<b>" + type + "</b>" : type);
        }
        rows << QString("%1 <span style='color:#8aa196'>— needs %2</span>")
                    .arg(q.value(0).toString().toHtmlEscaped(), blockers.join(", "));
    }
    details_->setHtml(QString("<h3 style='color:#3ddc84'>%1 — %2</h3><p style='color:#8aa196'>%5 · %6</p>"
                              "<p>%3 active plugins contain this type. Each line lists every "
                              "unsupported type that plugin needs.</p><p>%4</p>")
                          .arg(sig.toHtmlEscaped(), model_->value(row, 5).toString().toHtmlEscaped())
                          .arg(rows.size())
                          .arg(rows.join("<br>"))
                          .arg(model_->value(row, 6).toString().toHtmlEscaped(),
                               model_->value(row, 7).toString().toHtmlEscaped()));
    exclude_->setEnabled(false);
    redirect_->setEnabled(false);
}

void PluginsPage::showDetails(int row)
{
    if (row < 0)
        return;
    if (blockersMode_) {
        showBlocker(row);
        return;
    }
    if (generatedMode_) {
        QString name = model_->value(row, 1).toString();
        QString html = QString("<h2 style='color:#3ddc84'>%1</h2><p>Generated by Fallout 4 Multiplexer Renewed.</p>"
                               "<p><b>Records:</b> %2<br><b>New FormIDs:</b> %3<br><b>Overrides:</b> %4</p>"
                               "<p><b>Masters:</b><br>%5</p>")
                           .arg(name.toHtmlEscaped(), model_->data(model_->index(row, 3)).toString(),
                                model_->data(model_->index(row, 4)).toString(), model_->data(model_->index(row, 5)).toString(),
                                model_->value(row, 7).toString().toHtmlEscaped().replace(", ", "<br>"));
        details_->setHtml(html);
        exclude_->setEnabled(false);
        redirect_->setEnabled(false);
        return;
    }
    qint64 id = model_->value(row, 10).toLongLong();
    QSqlDatabase db = app_->readDb();
    QSqlQuery q(db);
    q.prepare("SELECT name, type, author, description, source_mod, path, record_count, new_records, override_count, "
              "injected_count, itm_count, deleted_count, conflict_count, hard_conflict_count, eligibility, "
              "eligibility_reason, archives, record_types, load_order_hex, active, file_size, localized, base_game, "
              "holds_back, holds_back_names, held_by FROM Plugins WHERE id = ?");
    q.addBindValue(id);
    if (!q.exec() || !q.next())
        return;
    selectedPlugin_ = q.value(0).toString();
    auto v = [&](int i) { return q.value(i).toString().toHtmlEscaped(); };
    const QString elig = plainStatus(q.value(14).toString(), q.value(15).toString(), q.value(22).toInt() != 0);
    QColor ec = theme::statusText(elig);
    QString html;
    html += QString("<h2 style='color:#3ddc84;margin-bottom:2px'>%1</h2>").arg(v(0));
    html += QString("<p style='color:#8aa196;margin-top:0'>%1 · load order %2 · %3%4</p>")
                .arg(v(1), v(18).isEmpty() ? "inactive" : v(18), formatBytes(q.value(20).toLongLong()),
                     q.value(21).toInt() ? " · localized" : "");
    if (!q.value(3).toString().isEmpty())
        html += "<p>" + v(3) + "</p>";
    html += QString("<p><b>Author:</b> %1<br><b>Mod:</b> %2<br><b>Path:</b> <span style='font-family:monospace'>%3</span></p>")
                .arg(v(2), v(4), v(5));
    html += QString("<p><b>Records:</b> %1 (new %2, overrides %3, injected %4, ITM %5, deleted %6)<br>"
                    "<b>Conflicts:</b> %7 (%8 hard)</p>")
                .arg(formatCount(q.value(6).toLongLong()), formatCount(q.value(7).toLongLong()),
                     formatCount(q.value(8).toLongLong()), formatCount(q.value(9).toLongLong()),
                     formatCount(q.value(10).toLongLong()), formatCount(q.value(11).toLongLong()),
                     formatCount(q.value(12).toLongLong()), formatCount(q.value(13).toLongLong()));
    html += QString("<p><b>Compiles?</b> <span style='color:%1'>%2</span><br>%3</p>")
                .arg(ec.isValid() ? ec.name() : "#d7e4dc", elig.toHtmlEscaped(),
                     linked(v(15)).replace("; ", "<br>"));
    html += redundantHtml(selectedPlugin_);
    if (q.value(23).toLongLong() > 0)
        html += QString("<p><b>Holds back %1:</b> they stay in the load order only as its masters (or theirs), and "
                        "would compile if it did:<br>%2</p>")
                    .arg(q.value(23).toLongLong() == 1 ? QString("1 plugin")
                                                       : formatCount(q.value(23).toLongLong()) + " plugins",
                         linked(v(24)).replace(", ", "<br>"));
    if (!q.value(25).toString().isEmpty())
        html += "<p><b>Kept by:</b> " + linked(v(25)) +
                ", which stays in the load order and lists it as a master: compiling it would need that one first.</p>";
    if (!q.value(19).toInt() && !q.value(22).toInt()) {
        QSqlQuery pv(db);
        pv.prepare("SELECT records, new_records, overrides, conflicts, conflicts_with, missing_masters, "
                   "likely_compiles, reason FROM InactivePreview WHERE plugin = ?");
        pv.addBindValue(q.value(0).toString());
        if (pv.exec() && pv.next()) {
            auto t = [&](int i) { return pv.value(i).toString().toHtmlEscaped(); };
            html += QString("<h3 style='color:#5cb8ff'>If you enabled it (preview)</h3>"
                            "<p><b>%1</b><br>%2</p><p><b>Records:</b> %3 (new %4, overrides %5)<br>"
                            "<b>Would conflict with active mods on:</b> %6 record(s)%7%8</p>"
                            "<p style='color:#8aa196'>An estimate from its masters and record types. Not part of the "
                            "build: enable it and scan for the full check.</p>")
                        .arg(pv.value(6).toInt() ? "Likely to compile" : "Likely to stay in the load order", t(7),
                             formatCount(pv.value(0).toLongLong()), formatCount(pv.value(1).toLongLong()),
                             formatCount(pv.value(2).toLongLong()), formatCount(pv.value(3).toLongLong()),
                             pv.value(4).toString().isEmpty() ? QString() : "<br>With (today's winners): " + linked(t(4)),
                             pv.value(5).toString().isEmpty()
                                 ? QString()
                                 : "<br><span style='color:#ff5c5c'>Masters not active: " + t(5) + "</span>");
        } else {
            html += "<p style='color:#8aa196'>Not enabled: its records are not read. Turn on <b>Also preview "
                    "inactive plugins</b> (Settings → Scan, or when Scan asks) and scan to see whether it would "
                    "compile and which active mods it would conflict with.</p>";
        }
    }
    if (!q.value(17).toString().isEmpty())
        html += "<p><b>Record types:</b><br><span style='font-family:monospace'>" + v(17) + "</span></p>";
    if (!q.value(16).toString().isEmpty())
        html += "<p><b>Archives:</b> " + v(16) + "</p>";

    QSqlQuery m(db);
    m.prepare("SELECT master_name, missing FROM Masters WHERE plugin_id = ? ORDER BY position");
    m.addBindValue(id);
    m.exec();
    QStringList masters;
    while (m.next())
        masters << (m.value(1).toInt() ? "<span style='color:#ff5c5c'>" + m.value(0).toString().toHtmlEscaped() + " (missing)</span>"
                                        : m.value(0).toString().toHtmlEscaped());
    html += "<p><b>Masters (" + QString::number(masters.size()) + "):</b><br>" + (masters.isEmpty() ? "none" : linked(masters.join("<br>"))) + "</p>";

    QSqlQuery d(db);
    d.prepare("SELECT p.name FROM Masters m JOIN Plugins p ON p.id = m.plugin_id WHERE m.master_plugin_id = ? "
              "AND p.active = 1 ORDER BY p.load_order");
    d.addBindValue(id);
    d.exec();
    QStringList dependents;
    while (d.next())
        dependents << d.value(0).toString().toHtmlEscaped();
    html += "<p><b>Required by (" + QString::number(dependents.size()) + "):</b><br>" +
            (dependents.isEmpty() ? "none" : linked(dependents.mid(0, 50).join("<br>"))) +
            (dependents.size() > 50 ? QString("<br>… and %1 more (the Dependencies page lists them all)")
                                          .arg(dependents.size() - 50)
                                    : QString()) +
            "</p>";

    // Every place the plugin's file name appears, with its classification.
    QSqlQuery n(db);
    n.prepare("SELECT asset_path, kind, context, location, class, reason FROM NameReferences WHERE plugin_id = ? "
              "ORDER BY CASE class WHEN 'Safe' THEN 1 ELSE 0 END, asset_path");
    n.addBindValue(id);
    n.exec();
    QStringList refs;
    while (n.next()) {
        if (refs.size() >= 50) {
            refs << "…";
            break;
        }
        const QString cls = n.value(4).toString();
        refs << QString("<span style='font-family:monospace'>%1</span> · %2 · %3%4 · <span style='color:%5'>%6</span>"
                        "<br><span style='color:#8aa196'>%7</span>")
                    .arg(n.value(0).toString().toHtmlEscaped(), n.value(1).toString().toHtmlEscaped(),
                         n.value(2).toString().toHtmlEscaped(),
                         n.value(3).toString().isEmpty() ? QString() : " (" + n.value(3).toString().toHtmlEscaped() + ")",
                         cls == "Safe" ? "#3ddc84" : cls == "Rewritable" ? "#e0b84c" : "#ff5c5c", cls.toHtmlEscaped(),
                         n.value(5).toString().toHtmlEscaped());
    }
    if (!refs.isEmpty())
        html += "<p><b>Filename references:</b><br>" + refs.join("<br>") + "</p>";
    details_->setHtml(html);

    bool excluded = app_->excludedPlugins().contains(selectedPlugin_, Qt::CaseInsensitive);
    exclude_->setText(excluded ? "Allow compilation" : "Exclude from compilation");
    exclude_->setEnabled(!app_->busy() && q.value(19).toInt() && !q.value(22).toInt());
    const bool kept = app_->notRedirected().contains(selectedPlugin_, Qt::CaseInsensitive);
    redirect_->setVisible(app_->config().compile.redirectMasters || kept);
    redirect_->setText(kept ? "Allow Master Redirection" : "Keep as it is (no redirection)");
    redirect_->setEnabled(!app_->busy() && q.value(19).toInt() && !q.value(22).toInt());
    // Plugins an earlier build compiled (switched off by Apply, read again as sources), switched-off plugins a build
    // of all plugins reads, or kept off already.
    const bool keptOff = app_->keepSwitchedOff().contains(selectedPlugin_, Qt::CaseInsensitive);
    bool compiledBefore = false;
    if (auto* p = app_->pipeline(); p && p->scanned())
        if (const auto* info = p->session().findPlugin(selectedPlugin_.toStdString()))
            compiledBefore = info->reactivated || info->includedOff;
    keepOff_->setVisible(keptOff || compiledBefore);
    keepOff_->setText(keptOff ? "Allow switching back on" : "Keep switched off");
    keepOff_->setEnabled(!app_->busy());
}

} // namespace gui
