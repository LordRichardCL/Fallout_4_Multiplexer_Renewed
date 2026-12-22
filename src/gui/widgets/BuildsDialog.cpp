#include "widgets/BuildsDialog.hpp"

#include "AppController.hpp"
#include "Format.hpp"
#include "Theme.hpp"
#include "widgets/Widgets.hpp"

#include "util/Text.hpp"

#include <algorithm>

#include <QDesktopServices>
#include <QDialog>
#include <QDialogButtonBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QMessageBox>
#include <QPushButton>
#include <QSpinBox>
#include <QTableWidget>
#include <QUrl>
#include <QVBoxLayout>

namespace gui {

namespace {

QString bytesText(quint64 b)
{
    return QString::fromStdString(fo4mx::formatBytes(b));
}

} // namespace

void showBuildsDialog(AppController* app, QWidget* parent)
{
    QDialog dlg(parent);
    dlg.setWindowTitle("Builds");
    dlg.resize(760, 460);
    auto* l = new QVBoxLayout(&dlg);
    const auto loc = app->outputLocation();
    auto* intro = new QLabel(
        QString("Every Compile and Export writes a new build into <b>%1</b>: its plugins, archives and reports. Only "
                "the latest build, and the one the game uses, are needed; older ones are kept so you can go back to "
                "one or read its reports, and take up disk space.")
            .arg(toQString(loc.root).toHtmlEscaped()));
    intro->setWordWrap(true);
    l->addWidget(intro);

    auto* table = new QTableWidget;
    table->setColumnCount(4);
    table->setHorizontalHeaderLabels({"Built", "Size", "Status", "Report"});
    table->setSelectionBehavior(QAbstractItemView::SelectRows);
    table->setSelectionMode(QAbstractItemView::SingleSelection);
    table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table->verticalHeader()->hide();
    table->horizontalHeader()->setSectionResizeMode(2, QHeaderView::Stretch);
    l->addWidget(table, 1);

    auto* keepRow = new QHBoxLayout;
    keepRow->addWidget(new QLabel("Keep the newest"));
    auto* keep = new QSpinBox;
    keep->setRange(1, 99);
    keep->setValue(app->keepBuilds());
    keep->setAccessibleName("Builds to keep");
    keepRow->addWidget(keep);
    keepRow->addWidget(new QLabel("builds"));
    auto* summary = new QLabel;
    keepRow->addWidget(summary, 1);
    auto* del = makeButton("Delete older builds", "Primary");
    keepRow->addWidget(del);
    l->addLayout(keepRow);

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Close);
    auto* open = buttons->addButton("Open folder", QDialogButtonBox::ActionRole);
    l->addWidget(buttons);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);

    const auto all = app->builds();
    table->setRowCount(int(all.size()));
    quint64 total = 0;
    for (int r = 0; r < int(all.size()); ++r) {
        const auto& b = all[size_t(r)];
        total += b.bytes;
        QStringList status;
        if (b.latest)
            status << "Latest";
        if (b.inUse)
            status << "In use by the game";
        table->setItem(r, 0, new QTableWidgetItem(b.when));
        table->item(r, 0)->setToolTip(b.name);
        auto* size = new QTableWidgetItem(bytesText(b.bytes));
        size->setTextAlignment(Qt::AlignRight | Qt::AlignVCenter);
        table->setItem(r, 1, size);
        table->setItem(r, 2, new QTableWidgetItem(status.join(", ")));
        table->setItem(r, 3, new QTableWidgetItem(b.hasReport ? "Saved" : "None"));
    }
    table->resizeColumnsToContents();
    table->horizontalHeader()->setSectionResizeMode(2, QHeaderView::Stretch);

    auto update = [&] {
        const auto older = app->olderBuilds(keep->value());
        quint64 freed = 0;
        for (const auto& b : older)
            freed += b.bytes;
        for (int r = 0; r < table->rowCount(); ++r) {
            const bool going = std::any_of(older.begin(), older.end(),
                                           [&](const auto& b) { return b.folder == all[size_t(r)].folder; });
            for (int c = 0; c < table->columnCount(); ++c)
                table->item(r, c)->setForeground(going ? QColor(theme::kMuted) : QColor(theme::kText));
        }
        summary->setText(tidyPlurals(older.empty() ? QString("%1 build(s), %2. Nothing older to delete.")
                                             .arg(all.size())
                                             .arg(bytesText(total))
                                       : QString("Deletes %1 older build(s), freeing %2.")
                                             .arg(older.size())
                                             .arg(bytesText(freed))));
        del->setEnabled(!older.empty() && !app->busy());
    };
    update();
    QObject::connect(keep, qOverload<int>(&QSpinBox::valueChanged), &dlg, [&](int v) {
        app->setKeepBuilds(v);
        update();
    });
    auto openFolder = [&](const std::filesystem::path& p) { QDesktopServices::openUrl(QUrl::fromLocalFile(toQString(p))); };
    QObject::connect(open, &QPushButton::clicked, &dlg, [&] {
        const int r = table->currentRow();
        openFolder(r >= 0 ? all[size_t(r)].folder : loc.root);
    });
    QObject::connect(table, &QTableWidget::cellDoubleClicked, &dlg, [&](int r, int) { openFolder(all[size_t(r)].folder); });
    QObject::connect(del, &QPushButton::clicked, &dlg, [&] {
        const auto older = app->olderBuilds(keep->value());
        if (older.empty())
            return;
        QStringList names;
        quint64 freed = 0;
        for (const auto& b : older) {
            names << QString("  • %1 (%2)").arg(b.when, bytesText(b.bytes));
            freed += b.bytes;
        }
        if (names.size() > 12) {
            const int more = int(names.size()) - 10;
            names = names.mid(0, 10);
            names << QString("  • and %1 more").arg(more);
        }
        if (QMessageBox::question(&dlg, "Delete older builds",
                                  tidyPlurals(QString("Delete these %1 build(s) and free %2? This cannot be undone.\n\n%3\n\nThe "
                                          "newest %4, the latest and the one the game uses are kept. Unfinished "
                                          "builds left by a failed export are deleted too.")
                                      .arg(older.size())
                                      .arg(bytesText(freed))
                                      .arg(names.join("\n"))
                                      .arg(keep->value()))) != QMessageBox::Yes)
            return;
        app->deleteOlderBuilds(keep->value());
        dlg.accept();
    });
    dlg.exec();
}

} // namespace gui
