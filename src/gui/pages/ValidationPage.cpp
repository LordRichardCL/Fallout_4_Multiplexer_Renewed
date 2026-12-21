#include "pages/ValidationPage.hpp"
#include <algorithm>
#include <QUrl>

#include "Format.hpp"
#include "engine/ValidationActions.hpp"
#include <QLabel>
#include <QSqlQuery>
#include "Theme.hpp"
#include "models/SqlModel.hpp"
#include "widgets/Widgets.hpp"

#include <QApplication>
#include <QClipboard>
#include <QFile>
#include <QFileDialog>
#include <QHBoxLayout>
#include <QStandardPaths>
#include <QHeaderView>
#include <QLineEdit>
#include <QSplitter>
#include <QTextBrowser>
#include <QTableView>
#include <QVBoxLayout>

namespace gui {

ValidationPage::ValidationPage(AppController* app, QWidget* parent) : Page(app, parent)
{
    auto* l = new QVBoxLayout(this);
    l->setContentsMargins(28, 24, 28, 18);
    l->setSpacing(10);
    auto* run = makeButton("Run Validation", "Primary", "validation");
    connect(run, &QPushButton::clicked, app_, &AppController::runCompile);
    connect(app_, &AppController::busyChanged, run, [run](bool b) { run->setEnabled(!b); });
    auto* defs = makeButton("Check Record Definitions", nullptr, "records");
    defs->setToolTip("Decode every record of the supported types in your load order (base game included) and report "
                     "field layouts that look wrong. Results appear under Definitions.");
    connect(defs, &QPushButton::clicked, app_, &AppController::runDefinitionCheck);
    connect(app_, &AppController::busyChanged, defs, [defs](bool b) { defs->setEnabled(!b); });
    l->addWidget(makePageHeader("Validation Centre", "Checks on the compiled output before anything is written.",
                                {defs, run}, "validation",
                                "Missing references, broken FormIDs, duplicate IDs, missing masters, circular "
                                "dependencies and orphaned records. Errors and critical failures block export; "
                                "warnings and info are for you to read. Run Validation compiles again and checks the "
                                "result. Check Record Definitions decodes every record of the supported types and lists "
                                "layouts that look wrong (under Definitions)."));
    auto* cards = new QHBoxLayout;
    checks_ = new StatCard("Checks");
    passed_ = new StatCard("Passed");
    warnings_ = new StatCard("Warnings");
    errors_ = new StatCard("Errors");
    warnings_->setAccent(theme::kYellow);
    errors_->setAccent(theme::kRed);
    for (auto* c : {checks_, passed_, warnings_, errors_})
        cards->addWidget(c);
    l->addLayout(cards);
    bar_ = new StackedBar;
    l->addWidget(bar_);
    // What to do, in plain language: the findings by action, with the most common checks in each.
    actions_ = new QLabel;
    actions_->setObjectName("validationActions");
    actions_->setWordWrap(true);
    actions_->setTextFormat(Qt::RichText);
    actions_->hide();
    l->addWidget(actions_);

    auto* filterRow = new QHBoxLayout;
    chips_ = new FilterChips({"All", "Errors", "Warnings", "Info", "Definitions"});
    search_ = new QLineEdit;
    search_->setPlaceholderText("Filter messages…");
    search_->setClearButtonEnabled(true);
    auto* copy = makeButton("Copy", nullptr, "export");
    copy->setToolTip("Copy the rows shown (with the current filter) to the clipboard");
    auto* save = makeButton("Save…", nullptr, "folder");
    save->setToolTip("Save the rows shown (with the current filter) to a text file");
    filterRow->addWidget(chips_, 1);
    filterRow->addWidget(search_);
    filterRow->addWidget(copy);
    filterRow->addWidget(save);
    connect(copy, &QPushButton::clicked, this, [this] { QApplication::clipboard()->setText(shownRowsAsText()); });
    connect(save, &QPushButton::clicked, this, [this] {
        QString name = chips_->current() == "Definitions" ? "DefinitionCheck.txt" : "Validation.txt";
        QString path = QFileDialog::getSaveFileName(
            this, "Save validation results",
            QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation) + "/" + name, "Text (*.txt)");
        if (path.isEmpty())
            return;
        QFile f(path);
        if (f.open(QIODevice::WriteOnly | QIODevice::Text))
            f.write(shownRowsAsText().toUtf8());
    });
    l->addLayout(filterRow);

    table_ = new QTableView;
    styleTable(table_);
    model_ = new SqlModel(this);
    model_->setStatusColumns({0});
    model_->setMonoColumns({5});
    table_->setModel(model_);
    details_ = new QTextBrowser;
    details_->setMaximumHeight(170);
    details_->setHtml("<p style='color:#8aa196'>Select a row to see the full message and its likely cause.</p>");
    auto* split = new QSplitter(Qt::Vertical);
    split->addWidget(table_);
    split->addWidget(details_);
    split->setStretchFactor(0, 4);
    split->setStretchFactor(1, 1);
    l->addWidget(split, 1);
    connect(table_->selectionModel(), &QItemSelectionModel::currentRowChanged, this, [this](const QModelIndex& i) {
        if (i.row() < 0)
            return;
        auto v = [&](int c) { return model_->value(i.row(), c).toString().toHtmlEscaped(); };
        const std::string severity = model_->value(i.row(), 0).toString().toStdString();
        const std::string category = model_->value(i.row(), 1).toString().toStdString();
        QString html = QString("<p><b>%1 · %2</b>%3</p><p>%4</p><p><b>Likely cause:</b> %5</p><p><b>%6:</b> %7</p>")
                           .arg(v(0), v(1),
                                v(4).isEmpty() ? QString() : " · " + v(4) + (v(5).isEmpty() ? QString() : " " + v(5)),
                                v(2), v(3).isEmpty() ? "—" : v(3),
                                fo4mx::validationActionName(fo4mx::validationAction(severity, category)),
                                QString::fromStdString(fo4mx::validationActionHint(severity, category))
                                    .toHtmlEscaped());
        // A cell's precombined meshes and previs file: vis\<plugin>\<00 + object ID>.uvd and
        // meshes\precombined\<plugin>\<00 + object ID>_<mesh>_OC.nif (no plugin folder for Fallout4.esm).
        const QString check = model_->value(i.row(), 1).toString();
        const QString plugin = model_->value(i.row(), 4).toString();
        const QString formId = model_->value(i.row(), 5).toString().trimmed();
        if ((check == "Previs Check" || check == "Precombined Cell Check") && !plugin.isEmpty() &&
            formId.size() == 8) {
            const QString id = formId.startsWith("FE", Qt::CaseInsensitive) ? "00000" + formId.right(3)
                                                                             : "00" + formId.right(6);
            const QString search = plugin.compare("Fallout4.esm", Qt::CaseInsensitive) == 0 ? id : plugin + "\\" + id;
            html += "<p><a href=\"assets:" + QString::fromUtf8(QUrl::toPercentEncoding(search)) +
                    "\">Show the cell's precombined meshes and previs file in Assets</a></p>";
        }
        details_->setHtml(html);
    });

    details_->setOpenLinks(false);
    connect(details_, &QTextBrowser::anchorClicked, this, [this](const QUrl& url) {
        if (url.scheme() == "assets")
            emit showAssets(QUrl::fromPercentEncoding(url.path().toUtf8()));
    });
    connect(chips_, &FilterChips::changed, this, [this] { reload(); });
    connect(search_, &QLineEdit::textChanged, this, [this] { reload(); });
}

void ValidationPage::refresh()
{
    qint64 checks = 0, passed = 0, warnings = 0, errors = 0;
    for (const char* stage : {"pre-export", "post-export"}) {
        QString s = stage;
        checks += meta("validation_" + s + "_checks").toLongLong();
        passed += meta("validation_" + s + "_passed").toLongLong();
        warnings += meta("validation_" + s + "_warnings").toLongLong();
        errors += meta("validation_" + s + "_errors").toLongLong();
    }
    bool have = checks > 0;
    checks_->setValue(have ? formatCount(checks) : "—");
    passed_->setValue(have ? formatCount(passed) : "—");
    warnings_->setValue(have ? formatCount(warnings) : "—");
    errors_->setValue(have ? formatCount(errors) : "—", have ? (errors ? "export blocked" : "no critical failures") : "");
    bar_->setSegments({{"Passed", double(passed), theme::kGreen},
                       {"Warnings", double(warnings), theme::kYellow},
                       {"Errors", double(errors), theme::kRed}});
    std::vector<fo4mx::ValidationCount> counts;
    {
        QSqlDatabase db = app_->readDb();
        QSqlQuery q(db);
        if (db.isOpen() && q.exec("SELECT severity, category, COUNT(*) FROM ValidationResults WHERE stage <> "
                                  "'definitions' GROUP BY severity, category"))
            while (q.next())
                counts.push_back({q.value(0).toString().toStdString(), q.value(1).toString().toStdString(),
                                  static_cast<size_t>(q.value(2).toLongLong())});
    }
    QString html;
    const char* colours[] = {"#ff6b6b", "#f2c94c", "#8a93a6"};
    for (const auto& g : fo4mx::groupValidationByAction(counts)) {
        const int i = static_cast<int>(g.action);
        html += QString("<p style='margin:2px 0'><b style='color:%1'>%2: %3</b>")
                    .arg(colours[i], fo4mx::validationActionName(g.action), formatCount(qint64(g.findings)));
        if (g.action == fo4mx::ValidationAction::NothingToDo || g.categories.empty()) {
            html += "</p>";
            continue;
        }
        html += "<br>";
        QStringList lines;
        for (size_t c = 0; c < g.categories.size() && c < 4; ++c)
            lines << QString("%1 (%2): %3")
                         .arg(QString::fromStdString(g.categories[c].name).toHtmlEscaped(),
                              formatCount(qint64(g.categories[c].findings)),
                              QString::fromStdString(g.categories[c].hint).toHtmlEscaped());
        if (g.categories.size() > 4)
            lines << QString("and %1 more kinds: select a row for what to do.").arg(g.categories.size() - 4);
        html += lines.join("<br>") + "</p>";
    }
    actions_->setText(html);
    actions_->setVisible(!counts.empty());
    reload();
}

QString ValidationPage::shownRowsAsText()
{
    while (model_->canFetchMore())
        model_->fetchMore();
    QStringList lines;
    QStringList header;
    for (int c = 0; c < model_->columnCount(); ++c)
        header << model_->headerData(c, Qt::Horizontal).toString();
    lines << header.join('\t');
    for (int r = 0; r < model_->rowCount(); ++r) {
        QStringList cells;
        for (int c = 0; c < model_->columnCount(); ++c)
            cells << model_->value(r, c).toString();
        lines << cells.join('\t');
    }
    return lines.join('\n') + '\n';
}

void ValidationPage::reload()
{
    QString where = "1=1";
    QVariantList binds;
    QString chip = chips_->current();
    if (chip == "Errors")
        where += " AND severity = 'Error'";
    else if (chip == "Warnings")
        where += " AND severity = 'Warning'";
    else if (chip == "Info")
        where += " AND severity = 'Info'";
    else if (chip == "Definitions")
        where += " AND stage = 'definitions'";
    if (!search_->text().trimmed().isEmpty()) {
        where += " AND (message LIKE ? OR category LIKE ? OR plugin LIKE ?)";
        QString like = "%" + search_->text().trimmed() + "%";
        binds << like << like << like;
    }
    model_->load(app_->readDb(),
                 "SELECT severity AS Severity, category AS Check_, message AS Message, cause AS 'Likely Cause', "
                 "plugin AS Plugin, form_id AS FormID, stage AS Stage FROM ValidationResults WHERE " + where +
                     " ORDER BY CASE severity WHEN 'Error' THEN 0 WHEN 'Warning' THEN 1 ELSE 2 END, id LIMIT 200000",
                 binds);
    model_->setHeaderData(1, Qt::Horizontal, "Check");
    fitColumns(table_, 640);
    // Message and Likely Cause share what the other columns leave, so both are in view without scrolling
    // sideways (the details panel below shows them in full).
    {
        auto* h = table_->horizontalHeader();
        const int avail = table_->viewport()->width();
        int others = 0;
        for (int c = 0; c < h->count(); ++c)
            if (c != 2 && c != 3 && !h->isSectionHidden(c))
                others += h->sectionSize(c);
        const int room = avail - others - 4;
        const int both = h->sectionSize(2) + h->sectionSize(3);
        if (room > 300 && both > room) {
            const int message = std::max(200, room * 3 / 5);
            h->resizeSection(2, message);
            h->resizeSection(3, std::max(160, room - message));
        }
    }
}

} // namespace gui
