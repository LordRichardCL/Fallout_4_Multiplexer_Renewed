#include "pages/ReportsPage.hpp"

#include "Format.hpp"
#include "widgets/BuildsDialog.hpp"
#include "widgets/Widgets.hpp"

#include "engine/OutputRuns.hpp"
#include "report/ReportGenerator.hpp"

#include <algorithm>

#include <QComboBox>
#include <QDesktopServices>
#include <QLabel>
#include <QFile>
#include <QSignalBlocker>
#include <QFileDialog>
#include <QHBoxLayout>
#include <QListWidget>
#include <QMessageBox>
#include <QPageSize>
#include <QPdfWriter>
#include <QSplitter>
#include <QTextBrowser>
#include <QTextDocument>
#include <QUrl>
#include <QVBoxLayout>

namespace gui {

using fo4mx::ReportKind;

namespace {

fo4mx::ReportContext contextFor(AppController* app)
{
    fo4mx::ReportContext ctx;
    if (auto* p = app->pipeline(); p && p->scanned()) {
        ctx.session = &p->session();
        ctx.conflicts = p->conflicts();
        ctx.dependencies = p->dependencies();
        ctx.compiled = p->compiledOutput();
        ctx.validation = p->reportValidation();
        ctx.autoMerge = p->autoMerge();
        ctx.comparison = p->comparison();
    }
    ctx.maxRows = 2000;
    return ctx;
}

// "Conflict" -> "conflict", as the saved report's section ids are written.
QByteArray anchorOf(ReportKind kind)
{
    QByteArray id = QByteArray(fo4mx::reportKindName(kind)).toLower();
    id.replace(' ', '-');
    return id;
}

// A preview holds at most this much of a saved report's section: the whole of a large report (tens of MB)
// would stall the preview. "Open full report" shows all of it in the browser.
constexpr qsizetype kPreviewBytes = 1500 * 1024;

} // namespace

ReportsPage::ReportsPage(AppController* app, QWidget* parent) : Page(app, parent)
{
    auto* l = new QVBoxLayout(this);
    l->setContentsMargins(28, 24, 28, 18);
    l->setSpacing(10);
    html_ = makeButton("HTML", nullptr, "export");
    json_ = makeButton("JSON", nullptr, "export");
    txt_ = makeButton("TXT", nullptr, "export");
    pdf_ = makeButton("PDF", nullptr, "export");
    for (auto [b, f] : {std::pair{html_, "HTML"}, {json_, "JSON"}, {txt_, "TXT"}, {pdf_, "PDF"}}) {
        b->setToolTip(QString("Export the report shown as %1").arg(f));
        b->setAccessibleName(QString("Export %1").arg(f));
    }
    all_ = makeButton("Export All…", "Primary", "export");
    all_->setToolTip("Write every report in every format to a folder");
    l->addWidget(makePageHeader("Reports", "Every report, ready to read or export.", {html_, json_, txt_, pdf_, all_},
                                "reports",
                                "Conflict, asset, dependency, compilation, validation and Auto-Merger reports. Pick one "
                                "on the left to preview it; the buttons export the report shown as HTML, JSON, TXT or "
                                "PDF. Reports need a scan and analysis from this session; the compilation and "
                                "validation reports also need a compile. Every build also saves its reports: "
                                "choose it under Showing to read them without scanning again."));
    // Which results the reports show: this session's, or the report a past build saved.
    auto* sourceRow = new QHBoxLayout;
    sourceRow->addWidget(new QLabel("Showing"));
    source_ = new QComboBox;
    source_->setAccessibleName("Reports from");
    source_->setToolTip("This session's results, or the reports a past build saved with it");
    source_->setMinimumWidth(320);
    sourceRow->addWidget(source_);
    openFull_ = makeButton("Open full report", nullptr, "export");
    openFull_->setToolTip("Open the build's saved report in your browser");
    sourceRow->addWidget(openFull_);
    builds_ = makeButton("Manage builds…");
    builds_->setToolTip("See every build with its size, and delete older ones");
    sourceRow->addWidget(builds_);
    sourceRow->addStretch(1);
    l->addLayout(sourceRow);

    auto* split = new QSplitter(Qt::Horizontal);
    list_ = new QListWidget;
    list_->setMaximumWidth(280);
    const std::pair<const char*, const char*> items[] = {
        {"Conflict Report", "Override chains, winners, hard conflicts"},
        {"Asset Report", "Asset conflicts, archive load order"},
        {"Dependency Report", "Masters, eligibility, missing requirements"},
        {"Compilation Report", "Output plugins and FormID mappings"},
        {"Validation Report", "Every check that failed or warned"},
        {"Auto-Merger Report", "Advanced: relinked scripts and configs"}};
    for (auto [t, d] : items) {
        auto* it = new QListWidgetItem(QString("%1\n%2").arg(t, d));
        it->setSizeHint(QSize(240, 54));
        list_->addItem(it);
    }
    split->addWidget(list_);
    preview_ = new QTextBrowser;
    split->addWidget(preview_);
    split->setStretchFactor(1, 1);
    l->addWidget(split, 1);

    connect(list_, &QListWidget::currentRowChanged, this, [this] { showReport(); });
    connect(source_, &QComboBox::currentIndexChanged, this, [this] { showReport(); });
    connect(openFull_, &QPushButton::clicked, this, [this] {
        const auto files = fo4mx::output::reportFiles(chosenBuild());
        if (!files.empty())
            QDesktopServices::openUrl(QUrl::fromLocalFile(toQString(files.front())));
    });
    connect(builds_, &QPushButton::clicked, this, [this] {
        showBuildsDialog(app_, this);
        refresh();
    });
    connect(html_, &QPushButton::clicked, this, [this] { exportReport("html"); });
    connect(json_, &QPushButton::clicked, this, [this] { exportReport("json"); });
    connect(txt_, &QPushButton::clicked, this, [this] { exportReport("txt"); });
    connect(pdf_, &QPushButton::clicked, this, [this] { exportReport("pdf"); });
    connect(all_, &QPushButton::clicked, this, [this] { exportAll(); });
}

void ReportsPage::refresh()
{
    fillSources();
    if (list_->currentRow() < 0)
        list_->setCurrentRow(0);
    else
        showReport();
}

void ReportsPage::fillSources()
{
    const QString before = source_->currentData().toString();
    const bool session = app_->hasSession();
    QSignalBlocker block(source_);
    source_->clear();
    if (session)
        source_->addItem("This session's results", QString());
    int latestWithReport = -1;
    for (const auto& b : app_->builds()) {
        if (!b.hasReport)
            continue;
        QString text = "Build of " + b.when;
        if (b.latest)
            text += " (latest)";
        if (b.inUse)
            text += " (in use by the game)";
        source_->addItem(text, toQString(b.folder));
        if (latestWithReport < 0)
            latestWithReport = source_->count() - 1;
    }
    if (!session && source_->count() == 0)
        source_->addItem("This session's results", QString());
    int pick = source_->findData(before);
    if (pick < 0 || (before.isEmpty() && !session))
        pick = session ? 0 : std::max(0, latestWithReport); // no results in memory: the latest build's report
    source_->setCurrentIndex(pick);
}

std::filesystem::path ReportsPage::chosenBuild() const
{
    const QString folder = source_->currentData().toString();
    return folder.isEmpty() ? std::filesystem::path() : toPath(folder);
}

void ReportsPage::showSaved(int row)
{
    const auto build = chosenBuild();
    for (auto* b : {html_, json_, txt_, pdf_, all_})
        b->setEnabled(false);
    openFull_->setVisible(true);
    if (build != savedFor_) {
        saved_.clear();
        savedFor_ = build;
        for (const auto& f : fo4mx::output::reportFiles(build))
            if (f.extension() == ".html") {
                QFile file(toQString(f));
                if (file.open(QIODevice::ReadOnly))
                    saved_ = file.readAll();
                break;
            }
    }
    if (saved_.isEmpty()) {
        preview_->setHtml("<p style='color:#8aa196'>This build saved no HTML report. Open its folder from Manage "
                          "builds.</p>");
        return;
    }
    // The section of the report chosen on the left, with the page's styles.
    QByteArray style;
    if (const auto a = saved_.indexOf("<style>"), b = saved_.indexOf("</style>"); a >= 0 && b > a)
        style = saved_.mid(a, b - a + 8);
    const QByteArray open = "<section id=\"" + anchorOf(static_cast<ReportKind>(row)) + "\">";
    const auto start = saved_.indexOf(open);
    if (start < 0) {
        preview_->setHtml("<p style='color:#8aa196'>This build's report has no " +
                          QString(fo4mx::reportKindName(static_cast<ReportKind>(row))).toHtmlEscaped() +
                          " report: it had nothing to report there.</p>");
        return;
    }
    auto end = saved_.indexOf("</section>", start);
    if (end < 0)
        end = saved_.size();
    QByteArray body = saved_.mid(start, end - start);
    QString note;
    if (body.size() > kPreviewBytes) {
        auto cut = body.lastIndexOf("</tr>", kPreviewBytes);
        body = body.left(cut > 0 ? cut + 5 : kPreviewBytes) + "</table>";
        note = "<p style='color:#f5c542'>The preview shows the start of this report. Open full report shows all "
               "of it.</p>";
    }
    preview_->setHtml("<html><head>" + QString::fromUtf8(style) + "</head><body>" + note + QString::fromUtf8(body) +
                      "</body></html>");
}

void ReportsPage::showReport()
{
    int row = list_->currentRow();
    currentHtml_.clear();
    if (!chosenBuild().empty()) {
        if (row >= 0)
            showSaved(row);
        return;
    }
    openFull_->setVisible(false);
    auto ctx = contextFor(app_);
    if (row >= 0)
        currentHtml_ = qs(fo4mx::ReportGenerator::html(static_cast<ReportKind>(row), ctx));
    ctx.style = fo4mx::ReportStyle::Preview;
    QString preview = row >= 0 ? qs(fo4mx::ReportGenerator::html(static_cast<ReportKind>(row), ctx)) : QString();
    bool have = !currentHtml_.isEmpty();
    for (auto* b : {html_, json_, txt_, pdf_})
        b->setEnabled(have);
    all_->setEnabled(ctx.session != nullptr);
    if (!have) {
        preview_->setHtml(source_->count() > 1 || !app_->builds().empty()
                              ? "<p style='color:#8aa196'>This report needs results from the current session. Run "
                                "Scan and Analyse (and Compile for the compilation and validation reports), or choose "
                                "a past build under Showing to read the reports it saved.</p>"
                              : "<p style='color:#8aa196'>This report needs results from the current session. Run "
                                "Scan and Analyse (and Compile for the compilation and validation reports).</p>");
        return;
    }
    preview_->setHtml(preview);
}

void ReportsPage::exportReport(const QString& format)
{
    int row = list_->currentRow();
    if (row < 0 || currentHtml_.isEmpty())
        return;
    auto kind = static_cast<ReportKind>(row);
    QString base = QString("%1Report.%2").arg(fo4mx::reportKindName(kind), format);
    QString path = QFileDialog::getSaveFileName(this, "Export report", base,
                                                format == "pdf"    ? "PDF (*.pdf)"
                                                : format == "json" ? "JSON (*.json)"
                                                : format == "txt"  ? "Text (*.txt)"
                                                                   : "HTML (*.html)");
    if (path.isEmpty())
        return;
    if (format == "pdf") {
        QPdfWriter writer(path);
        writer.setPageSize(QPageSize(QPageSize::A4));
        writer.setResolution(110);
        writer.setTitle(QString("%1 Report").arg(fo4mx::reportKindName(kind)));
        auto ctx = contextFor(app_);
        ctx.style = fo4mx::ReportStyle::Print;
        QTextDocument doc;
        doc.setHtml(qs(fo4mx::ReportGenerator::html(kind, ctx)));
        doc.print(&writer);
    } else {
        QString content = format == "json"  ? qs(fo4mx::ReportGenerator::json(kind, contextFor(app_)))
                          : format == "txt" ? qs(fo4mx::ReportGenerator::text(kind, contextFor(app_)))
                                            : currentHtml_;
        QFile f(path);
        if (!f.open(QIODevice::WriteOnly)) {
            QMessageBox::warning(this, "Export", "Cannot write " + path);
            return;
        }
        f.write(content.toUtf8());
    }
    QDesktopServices::openUrl(QUrl::fromLocalFile(path));
}

void ReportsPage::exportAll()
{
    QString dir = QFileDialog::getExistingDirectory(this, "Export all reports to");
    if (dir.isEmpty() || !app_->pipeline())
        return;
    auto files = app_->pipeline()->writeReports(toPath(dir));
    QMessageBox::information(this, "Reports", QString("Wrote %1 files to %2").arg(files.size()).arg(dir));
}

} // namespace gui
