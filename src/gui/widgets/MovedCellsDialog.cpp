#include "widgets/MovedCellsDialog.hpp"

#include "Format.hpp"
#include "Theme.hpp"
#include "util/Text.hpp"
#include "widgets/Widgets.hpp"

#include <QApplication>
#include <QClipboard>
#include <QDialog>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QSettings>
#include <QTableWidget>
#include <QVBoxLayout>

namespace gui {

namespace {
constexpr const char* kGroup = "testSession/movedCells";
}

std::map<std::string, std::string> movedCellResults()
{
    std::map<std::string, std::string> out;
    const auto map = QSettings().value(kGroup).toMap();
    for (auto it = map.begin(); it != map.end(); ++it)
        out[ss(it.key())] = ss(it.value().toString());
    return out;
}

void showMovedCells(QWidget* parent, const std::vector<fo4mx::MovedCell>& cells)
{
    QDialog dlg(parent);
    dlg.setObjectName("movedCellsDialog");
    dlg.setWindowTitle("Cells to walk through");
    dlg.resize(940, 620);
    auto* v = new QVBoxLayout(&dlg);
    auto* intro = new QLabel(
        "<p>This build moved these interior cells into its outputs with their precombined meshes and previs files. "
        "The ones with the most meshes are first: start there.</p>"
        "<p><b>For each:</b> save, open the console (the key left of 1), type the command shown, press Enter and close the console again. Walk "
        "through every room, turn around in doorways, and go out and back in. <b>A problem is:</b> walls, floors or "
        "objects missing or flickering as you turn, two copies of something in one place, purple surfaces, falling "
        "through the floor, or a much lower frame rate than before. If you see one, use <b>Switch Back</b> and look at "
        "the same cell again: if it is still there, it is the mod's own.</p>");
    intro->setWordWrap(true);
    v->addWidget(intro);
    auto* table = new QTableWidget(int(cells.size()), 5);
    table->setObjectName("movedCellsTable");
    table->setHorizontalHeaderLabels({"Result", "Console command", "Mod", "Meshes", "Door in from"});
    table->verticalHeader()->hide();
    table->setSelectionBehavior(QAbstractItemView::SelectRows);
    table->setSelectionMode(QAbstractItemView::SingleSelection);
    table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    for (int r = 0; r < int(cells.size()); ++r) {
        const auto& c = cells[size_t(r)];
        const QStringList text = {QString(),
                                  c.editorId.empty() ? "No name: use its door (" + qs(c.formId) + ")" : qs(c.command()),
                                  qs(c.plugin), QString::number(c.meshes),
                                  c.doorsIn.empty() ? QString("—") : qs(fo4mx::join(c.doorsIn, "; "))};
        for (int i = 0; i < text.size(); ++i) {
            auto* item = new QTableWidgetItem(text[i]);
            item->setToolTip(text[i]);
            table->setItem(r, i, item);
        }
    }
    table->setColumnWidth(0, 130);
    table->setColumnWidth(1, 270);
    table->setColumnWidth(2, 210);
    table->setColumnWidth(3, 80);
    table->horizontalHeader()->setStretchLastSection(true);
    v->addWidget(table, 1);
    auto* progress = new QLabel;
    progress->setObjectName("movedCellsProgress");
    v->addWidget(progress);
    auto* buttons = new QHBoxLayout;
    auto* copy = makeButton("Copy Command", nullptr, "export");
    copy->setToolTip("The selected cell's console command, for notes or a console mod that can paste (the game's own cannot).");
    auto* ok = makeButton("Looked Right", nullptr, "check");
    auto* bad = makeButton("Had a Problem", nullptr, "warning");
    auto* all = makeButton("Copy List");
    all->setToolTip("Every cell with its result, to send with a report. The Support Bundle includes it too.");
    auto* close = makeButton("Close");
    for (auto* b : {copy, ok, bad})
        buttons->addWidget(b);
    buttons->addStretch();
    buttons->addWidget(all);
    buttons->addWidget(close);
    v->addLayout(buttons);

    auto refresh = [&] {
        const auto results = movedCellResults();
        size_t seen = 0, problems = 0;
        for (int r = 0; r < int(cells.size()); ++r) {
            const auto it = results.find(fo4mx::cellKey(cells[size_t(r)]));
            const std::string res = it == results.end() ? std::string() : it->second;
            seen += !res.empty();
            problems += res == "problem";
            auto* item = table->item(r, 0);
            item->setText(res == "ok" ? "✓ Looked right" : res == "problem" ? "✗ Problem" : "Not visited");
            item->setForeground(res == "ok" ? theme::kGreen : res == "problem" ? theme::kRed : theme::kMuted);
        }
        progress->setText(QString("%1 of %2 visited%3").arg(seen).arg(cells.size()).arg(
            problems ? QString(", %1 with a problem. Send a Support Bundle (Diagnostics) and they can be looked into.")
                           .arg(problems)
                     : QString(".")));
        const int row = table->currentRow();
        copy->setEnabled(row >= 0 && !cells[size_t(row)].editorId.empty());
        ok->setEnabled(row >= 0);
        bad->setEnabled(row >= 0);
    };
    auto note = [&](const char* result) {
        const int row = table->currentRow();
        if (row < 0)
            return;
        auto map = QSettings().value(kGroup).toMap();
        map[qs(fo4mx::cellKey(cells[size_t(row)]))] = result;
        QSettings().setValue(kGroup, map);
        if (row + 1 < table->rowCount())
            table->selectRow(row + 1); // on to the next
        refresh();
    };
    QObject::connect(table, &QTableWidget::itemSelectionChanged, &dlg, refresh);
    QObject::connect(copy, &QPushButton::clicked, &dlg, [&] {
        QApplication::clipboard()->setText(qs(cells[size_t(table->currentRow())].command()));
    });
    QObject::connect(ok, &QPushButton::clicked, &dlg, [&] { note("ok"); });
    QObject::connect(bad, &QPushButton::clicked, &dlg, [&] { note("problem"); });
    QObject::connect(all, &QPushButton::clicked, &dlg, [&] {
        QApplication::clipboard()->setText(qs(fo4mx::formatMovedCells(cells, movedCellResults())));
    });
    QObject::connect(close, &QPushButton::clicked, &dlg, &QDialog::accept);
    // The first one not visited yet.
    int first = 0;
    const auto results = movedCellResults();
    while (first < int(cells.size()) && results.count(fo4mx::cellKey(cells[size_t(first)])))
        ++first;
    if (!cells.empty())
        table->selectRow(first < int(cells.size()) ? first : 0);
    refresh();
    dlg.exec();
}

} // namespace gui
