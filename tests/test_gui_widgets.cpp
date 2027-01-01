// GUI: the reading aids added to the pages (sortable tables, the column chooser, plain status words, quick
// search, the glossary, plugin selection and the summary card after a task). Drives the real widgets
// offscreen against a small results database in a temporary folder; nothing of the user's is touched.

#include "AppController.hpp"
#include "Format.hpp"
#include "MainWindow.hpp"
#include "SetupDialog.hpp"
#include "Application.hpp"
#include "pages/SettingsPage.hpp"
#include "SettingsProfiles.hpp"
#include <QPlainTextEdit>
#include "diagnostics/CrashBisect.hpp"
#include "widgets/LoadTimeline.hpp"
#include "pages/DiagnosticsPage.hpp"
#include "pages/ConflictsPage.hpp"
#include "pages/DashboardPage.hpp"
#include "pages/ReportsPage.hpp"
#include "engine/OutputRuns.hpp"
#include "engine/BuildHistory.hpp"
#include "engine/Pipeline.hpp"
#include <QTableWidget>
#include <QLabel>
#include <QDateTime>
#include <QSettings>
#include <QScrollBar>
#include <QScrollArea>
#include <QMessageBox>
#include <QAction>
#include <QComboBox>
#include <QCompleter>
#include "db/Database.hpp"
#include "db/Schema.hpp"
#include "models/SqlModel.hpp"
#include "Theme.hpp"
#include "pages/CompilationPage.hpp"
#include "pages/PluginsPage.hpp"
#include "pages/AssetsPage.hpp"
#include "pages/ValidationPage.hpp"
#include "widgets/Glossary.hpp"
#include "widgets/PluginSelection.hpp"
#include "widgets/QuickSearch.hpp"
#include "widgets/ScanDialog.hpp"
#include "widgets/Widgets.hpp"

#include <QApplication>
#include <QCheckBox>
#include <QRadioButton>
#include <QCoreApplication>
#include <QDialog>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHeaderView>
#include <QLabel>
#include <QLayout>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QPushButton>
#include <QSettings>
#include <QSignalSpy>
#include <QSqlDatabase>
#include <QSqlQuery>
#include <QStackedWidget>
#include <QTableView>
#include <QTableWidget>
#include <QTemporaryDir>
#include <QTest>
#include <QTextBrowser>
#include <QTimer>

#include <functional>
#include <memory>

namespace {

// Runs `step` on the next modal dialog or popup menu once it is open (the code under test blocks in exec()).
// A second timer closes anything left open, so a failed step cannot hang the test.
void whenOpen(const std::function<void(QWidget*)>& step)
{
    QTimer::singleShot(0, [step] {
        QWidget* w = QApplication::activePopupWidget();
        if (!w)
            w = QApplication::activeModalWidget();
        if (w)
            step(w);
    });
    QTimer::singleShot(5000, [] {
        if (auto* p = QApplication::activePopupWidget())
            p->close();
        if (auto* d = qobject_cast<QDialog*>(QApplication::activeModalWidget()))
            d->reject();
    });
}

template <class T>
T* childWithText(QWidget* parent, const QString& text)
{
    for (auto* w : parent->findChildren<T*>())
        if (w->text() == text)
            return w;
    return nullptr;
}

} // namespace

class GuiWidgetsTest : public QObject {
    Q_OBJECT

    QTemporaryDir dir_;
    std::unique_ptr<gui::AppController> app_;
    std::unique_ptr<gui::MainWindow> window_;

    QString dbPath() const { return dir_.filePath("results.sqlite"); }

    // Four plugins: two compile, one stays (it holds back a master), one is switched off by the user.
    void writeResults()
    {
        QFile::remove(dbPath());
        fo4mx::db::Database db(gui::toPath(dbPath()));
        db.exec(fo4mx::db::kSchema);
        db.exec("INSERT INTO Plugins (id, name, type, load_order, active, base_game, creation_club, record_count, "
                "eligibility, eligibility_reason, record_types) VALUES "
                "(1, 'Fallout4.esm', 'ESM', 0, 1, 1, 0, 900, 'Blocked', 'Base game', 'WEAP'),"
                "(2, 'Weapons.esp', 'ESP', 1, 1, 0, 0, 30, 'Eligible', '', 'WEAP,KYWD'),"
                "(3, 'Armour.esp', 'ESP', 2, 1, 0, 0, 20, 'Eligible', '', 'ARMO'),"
                "(4, 'Quest.esp', 'ESP', 3, 1, 0, 0, 50, 'Blocked', 'Uses scripts that name plugins', 'QUST'),"
                "(5, 'Mine.esp', 'ESP', 4, 1, 0, 0, 10, 'Blocked', 'Excluded by user', 'MISC'),"
                "(6, 'Off.esp', 'ESP', -1, 0, 0, 0, 5, 'Inactive', '', 'MISC')");
    }
    void start()
    {
        window_.reset();
        app_ = std::make_unique<gui::AppController>();
        window_ = std::make_unique<gui::MainWindow>(app_.get());
    }
    QWidget* currentPage() { return window_->findChild<QStackedWidget*>()->currentWidget(); }

private slots:
    void plurals_follow_their_number()
    {
        QCOMPARE(gui::tidyPlurals("1 patch choice(s) are waiting"), QString("1 patch choice is waiting"));
        QCOMPARE(gui::tidyPlurals("You have 3 older build(s) using 213.5 KB"), QString("You have 3 older builds using 213.5 KB"));
        QCOMPARE(gui::tidyPlurals("Up To Date — 0 change(s) since"), QString("Up To Date — 0 changes since"));
        QCOMPARE(gui::tidyPlurals("Validation: 1 error(s), 21 warning(s)."), QString("Validation: 1 error, 21 warnings."));
        QCOMPARE(gui::tidyPlurals("1,201 plugin(s)"), QString("1,201 plugins"));
    }

    // A laptop at 150% scaling has 1280 x 720 with the taskbar: the windows get smaller than they ask for, and
    // the setup screen's buttons and every page still have room.
    void windows_fit_a_small_laptop_screen()
    {
        const QSize largest = gui::largestWindow({1280, 672});
        const QString shots = qEnvironmentVariable("FO4MX_SHOTS");
        gui::theme::apply(*qobject_cast<QApplication*>(QCoreApplication::instance())); // the sizes the app has
        gui::SetupDialog dialog(app_.get());
        gui::fitToSize(&dialog, largest);
        dialog.show();
        QTest::qWait(50);
        // Wrapped text takes more lines in a narrow window: its height at that width counts, not the shortest one.
        QStringList tooSmall;
        const auto check = [&](const QWidget* w, const QString& name, QSize room) {
            const QSize need = w->minimumSizeHint();
            const int tall = w->layout() && w->layout()->hasHeightForWidth()
                                 ? w->layout()->totalMinimumHeightForWidth(room.width()) : need.height();
            if (std::max(need.height(), tall) > room.height() || need.width() > room.width())
                tooSmall << QString("%1 needs %2 x %3 (%4 high at this width), has %5 x %6").arg(name)
                                .arg(need.width()).arg(need.height()).arg(tall).arg(room.width()).arg(room.height());
        };
        if (dialog.height() > largest.height())
            tooSmall << QString("the setup screen is %1 x %2, at least %3 x %4").arg(dialog.width()).arg(dialog.height())
                            .arg(dialog.minimumWidth()).arg(dialog.minimumHeight());
        for (int width : {1240, 1040})
            check(&dialog, "the setup screen", {width, largest.height()});
        auto* go = childWithText<QPushButton>(&dialog, "Save and Continue");
        QVERIFY(go);
        const QRect goAt(go->mapTo(&dialog, QPoint(0, 0)), go->size());
        QVERIFY2(dialog.rect().contains(goAt), qPrintable(QString("the button ends at %1, %2 in a screen of %3 x %4")
                                                              .arg(goAt.right()).arg(goAt.bottom())
                                                              .arg(dialog.width()).arg(dialog.height())));
        if (!shots.isEmpty())
            dialog.grab().save(shots + "/setup-small.png");
        dialog.close();

        QVERIFY(gui::fitToSize(window_.get(), largest));
        window_->show();
        QTest::qWait(50);
        QVERIFY2(window_->width() <= largest.width() && window_->height() <= largest.height(),
                 qPrintable(QString("%1 x %2").arg(window_->width()).arg(window_->height())));
        auto* pages = window_->findChild<QStackedWidget*>();
        for (int i = 0; i < pages->count(); ++i) {
            pages->setCurrentIndex(i);
            QCoreApplication::processEvents();
            // The room at the size asked for: Windows keeps a window within its screen, which can be smaller still.
            const QSize room = pages->size() + (largest - window_->size());
            check(pages->widget(i), pages->widget(i)->metaObject()->className(), room);
            if (!shots.isEmpty())
                window_->grab().save(shots + QString("/small-%1.png").arg(i));
        }
        QVERIFY2(tooSmall.isEmpty(), qPrintable(tooSmall.join("; ")));
        QVERIFY(!gui::fitToSize(window_.get(), {4000, 3000})); // a large screen changes nothing
    }

    // Moving precombined cells needs their previs files translated: neither switch leaves the other doing nothing.
    void moving_cells_turns_previs_translation_on()
    {
        gui::AppController app;
        gui::CompilationPage page(&app);
        auto* move = page.findChild<QCheckBox*>("movePrecombinedCells");
        QVERIFY(move);
        app.config().compile.translatePrevis = false;
        move->setChecked(false);
        move->setChecked(true);
        QVERIFY(app.config().compile.translatePrevis);
        QVERIFY(app.config().compile.movePrecombinedCells);
    }

    void initTestCase()
    {
        QVERIFY(dir_.isValid());
        QCoreApplication::setOrganizationName("fo4mx-gui-tests");
        QCoreApplication::setApplicationName("widgets");
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, dir_.path());
        QSettings().clear();
        QSettings().setValue("advanced/database", dbPath());
        writeResults();
    }

    void init() { start(); }

    void cleanup()
    {
        window_.reset();
        app_.reset();
    }

    // The start-up screen with Vortex: its downloads folder is asked for (exports go there as a zip), its staging
    // folder is not, and one set in Settings stays set.
    void setup_screen_asks_for_the_downloads_folder_only()
    {
        const QString game = dir_.filePath("SetupGame");
        QDir().mkpath(game + "/Data");
        QFile esm(game + "/Data/Fallout4.esm");
        QVERIFY(esm.open(QIODevice::WriteOnly));
        esm.close();
        QFile plugins(dir_.filePath("setup_plugins.txt"));
        QVERIFY(plugins.open(QIODevice::WriteOnly));
        plugins.write("*Weapons.esp\n");
        plugins.close();
        const QString staging = dir_.filePath("Vortex staging");
        QDir().mkpath(staging);
        auto& in = app_->config().install;
        in.kind = fo4mx::InstallKind::Vortex;
        in.gamePath = gui::toPath(game);
        in.pluginsFile = gui::toPath(dir_.filePath("setup_plugins.txt"));
        in.vortexStaging = gui::toPath(staging);

        const QString shots = qEnvironmentVariable("FO4MX_SHOTS");
        if (!shots.isEmpty())
            gui::theme::apply(*qobject_cast<QApplication*>(QCoreApplication::instance()));
        gui::SetupDialog dialog(app_.get());
        dialog.validateNow();
        auto radio = [&](const QString& prefix) -> QRadioButton* {
            for (auto* r : dialog.findChildren<QRadioButton*>())
                if (r->text().startsWith(prefix))
                    return r;
            return nullptr;
        };
        QLineEdit* downloads = nullptr;
        for (auto* e : dialog.findChildren<QLineEdit*>()) {
            QVERIFY(!e->placeholderText().contains("deployment names")); // the staging folder
            if (e->placeholderText().startsWith("Vortex downloads folder"))
                downloads = e;
        }
        QVERIFY(downloads);
        for (auto* c : dialog.findChildren<QComboBox*>())
            QVERIFY(c->findText("mod manager", Qt::MatchContains) < 0);
        if (!shots.isEmpty()) {
            dialog.resize(1100, 820);
            dialog.show();
            QCoreApplication::processEvents();
            dialog.grab().save(shots + "/setup-vortex.png");
        }
        QVERIFY(radio("Vortex"));
        QVERIFY(radio("Vortex")->isChecked());
        const auto save = [&]() -> QPushButton* {
            for (auto* b : dialog.findChildren<QPushButton*>())
                if (b->text().contains("Save and Continue"))
                    return b;
            return nullptr;
        }();
        QVERIFY(save);
        save->click();
        QCOMPARE(QDir::fromNativeSeparators(gui::toQString(app_->config().install.vortexStaging)),
                 QDir::fromNativeSeparators(staging));
        in = {};
    }

    // The status words the tables show (an SQL expression) and the ones the detail panes show (C++) agree.
    void plain_status_words_match_their_sql()
    {
        QSqlDatabase db = app_->readDb();
        QVERIFY(db.isOpen());
        QSqlQuery q(db);
        QVERIFY(q.exec("SELECT name, eligibility, eligibility_reason, base_game, " + gui::plainStatusSql() +
                       " FROM Plugins ORDER BY id"));
        QStringList words;
        while (q.next()) {
            QCOMPARE(q.value(4).toString(),
                     gui::plainStatus(q.value(1).toString(), q.value(2).toString(), q.value(3).toBool()));
            words << q.value(4).toString();
        }
        QCOMPARE(words, (QStringList{"Base game", "Will compile", "Will compile", "Stays in load order", "Kept by you",
                                     "Not enabled"}));
        QCOMPARE(gui::plainStatus("Blocked", "Not chosen for compilation (only chosen plugins)", false),
                 QString("Kept by you"));
        // Master Redirection: stays as a copy pointing at the outputs.
        const QString reason = "Uses scripts that name plugins; Redirected (Master Redirection): it stays";
        QCOMPARE(gui::plainStatus("Blocked", reason, false), QString("Stays, redirected"));
        QVERIFY(q.exec("SELECT " + gui::plainStatusSql() +
                       " FROM (SELECT 'Blocked' AS eligibility, '" + reason + "' AS eligibility_reason, 0 AS base_game)"));
        QVERIFY(q.next());
        QCOMPARE(q.value(0).toString(), QString("Stays, redirected"));
    }

    // Clicking a header sorts by running the query again; LIKE patterns (% signs) and bindings survive it, and
    // column -1 goes back to the query's own order.
    void sorting_runs_the_query_again()
    {
        gui::SqlModel model;
        QVERIFY(model.load(app_->readDb(),
                           "SELECT name, record_count FROM Plugins WHERE name LIKE '%o%' AND active = ? ORDER BY id",
                           {1}));
        auto names = [&] {
            QStringList out;
            for (int r = 0; r < model.rowCount(); ++r)
                out << model.value(r, 0).toString();
            return out;
        };
        QCOMPARE(names(), (QStringList{"Fallout4.esm", "Weapons.esp", "Armour.esp"}));
        model.sort(1, Qt::DescendingOrder);
        QCOMPARE(names(), (QStringList{"Fallout4.esm", "Weapons.esp", "Armour.esp"}));
        model.sort(1, Qt::AscendingOrder);
        QCOMPARE(names(), (QStringList{"Armour.esp", "Weapons.esp", "Fallout4.esm"}));
        QCOMPARE(model.value(0, 1).toInt(), 20); // rows keep their columns
        model.sort(0, Qt::AscendingOrder);
        QCOMPARE(names(), (QStringList{"Armour.esp", "Fallout4.esm", "Weapons.esp"}));
        model.sort(-1);
        QCOMPARE(names(), (QStringList{"Fallout4.esm", "Weapons.esp", "Armour.esp"}));
    }

    // The header's right-click menu lists the columns except the key ones, shows each hidden or not, and
    // switching one on shows it and reports the change.
    void column_chooser_shows_and_hides_columns()
    {
        gui::SqlModel model;
        QVERIFY(model.load(app_->readDb(), "SELECT id, name, record_count FROM Plugins"));
        QTableView view;
        view.setModel(&model);
        QList<std::pair<int, bool>> changes;
        gui::enableColumnChooser(&view, {2}, {0}, [&](int c, bool hidden) { changes.push_back({c, hidden}); });
        QVERIFY(view.isColumnHidden(2));
        QVERIFY(!view.isColumnHidden(1));
        QStringList offered;
        bool nameShown = false, countShown = true;
        whenOpen([&](QWidget* w) {
            auto* menu = qobject_cast<QMenu*>(w);
            if (!menu)
                return;
            for (auto* a : menu->actions()) {
                offered << a->text();
                if (a->text() == "name")
                    nameShown = a->isChecked();
                if (a->text() == "record_count") {
                    countShown = a->isChecked();
                    a->setChecked(true);
                }
            }
            menu->close();
        });
        emit view.horizontalHeader()->customContextMenuRequested(QPoint(2, 2));
        QCOMPARE(offered, (QStringList{"name", "record_count"}));
        QVERIFY(nameShown);
        QVERIFY(!countShown);
        QVERIFY(!view.isColumnHidden(2));
        QCOMPARE(changes.size(), 1);
        QCOMPARE(changes[0].first, 2);
        QVERIFY(!changes[0].second);
    }

    // Quick search: Enter opens the first result for the text typed, even when typed faster than the results
    // refresh; plugins are found by part of their name.
    void quick_search_opens_what_was_typed()
    {
        const std::vector<std::pair<QString, QString>> pages = {{"Dashboard", "Dashboard"}, {"Settings", "Settings"}};
        auto run = [&](const QString& text) {
            gui::QuickSearchTarget picked;
            whenOpen([&](QWidget* w) {
                auto* field = w->findChild<QLineEdit*>();
                if (!field)
                    return;
                QTest::keyClicks(field, text);
                QTest::keyClick(field, Qt::Key_Return);
            });
            gui::showQuickSearch(window_.get(), app_.get(), pages, [&](const gui::QuickSearchTarget& t) { picked = t; });
            return std::pair{picked.kind, picked.value};
        };
        QCOMPARE(run("sett"), (std::pair<QString, QString>{"page", "Settings"}));
        QCOMPARE(run("weap"), (std::pair<QString, QString>{"plugin", "Weapons.esp"}));
    }

    // A plugin picked in quick search (or a plugin name clicked in a reason) is shown and selected on the
    // Plugins page.
    void focusing_a_plugin_selects_it()
    {
        auto* page = window_->findChild<gui::PluginsPage*>();
        QVERIFY(page);
        window_->showPage("Plugins");
        page->focusPlugin("armour.esp");
        bool found = false;
        for (auto* view : page->findChildren<QTableView*>()) {
            auto* model = qobject_cast<gui::SqlModel*>(view->model());
            if (!model || !view->selectionModel()->hasSelection())
                continue;
            const int row = view->selectionModel()->selectedRows().value(0).row();
            found = model->value(row, 1).toString() == "Armour.esp";
        }
        QVERIFY(found);
    }

    // Medium plugins (MediumMasters.dll): their own row and slot limit, and nothing about them without any.
    void medium_plugins_are_shown_only_when_there_are_any()
    {
        auto results = [&](const char* type, const char* medium) {
            fo4mx::db::Database db(gui::toPath(dbPath()));
            db.exec("UPDATE Plugins SET type = '" + std::string(type) + "' WHERE name = 'Quest.esp'");
            db.exec("INSERT OR REPLACE INTO Meta (key, value) VALUES ('slots_full_now', '200'), ('slots_light_now', '3'), "
                    "('slots_medium_now', '" + std::string(medium) + "')");
        };
        auto shown = [&](const char* label) { // labels with that text, not hidden, on the open page
            int n = 0;
            for (auto* l : currentPage()->findChildren<QLabel*>())
                n += l->text() == label && !l->isHidden();
            return n;
        };
        results("Medium ESP", "1");
        start();
        window_->resize(1500, 900);
        window_->showPage("Plugins");
        window_->findChild<gui::PluginsPage*>()->refresh();
        QCOMPARE(shown("Medium"), 1); // on the card of the plugins that stay; the one of those that compile has none
        const QString shots = qEnvironmentVariable("FO4MX_SHOTS");
        if (!shots.isEmpty())
            window_->grab().save(shots + "/medium_plugins.png");
        window_->showPage("Dashboard");
        QCOMPARE(shown("200 / 253"), 1);
        if (!shots.isEmpty())
            window_->grab().save(shots + "/medium_dashboard.png");

        results("ESP", "0");
        start();
        window_->showPage("Plugins");
        window_->findChild<gui::PluginsPage*>()->refresh();
        QCOMPARE(shown("Medium"), 0);
        window_->showPage("Dashboard");
        QCOMPARE(shown("200 / 254"), 1);
        fo4mx::db::Database db(gui::toPath(dbPath()));
        db.exec("DELETE FROM Meta WHERE key LIKE 'slots_%'");
    }

    // Reopening the app shows the page that was open, with its search text and the selected row as they were.
    void the_view_is_restored_when_the_app_reopens()
    {
        QSettings().remove("view");
        start();
        auto* page = window_->findChild<gui::PluginsPage*>();
        QVERIFY(page);
        window_->showPage("Plugins");
        QLineEdit* search = nullptr;
        for (auto* e : page->findChildren<QLineEdit*>())
            if (!e->isReadOnly() && !search)
                search = e;
        QVERIFY(search);
        page->focusPlugin("armour.esp"); // shows it by name in the search box and selects it
        QCloseEvent close;
        QApplication::sendEvent(window_.get(), &close);
        QVERIFY(close.isAccepted());

        start();
        page = window_->findChild<gui::PluginsPage*>();
        QCOMPARE(currentPage(), static_cast<QWidget*>(page));
        search = nullptr;
        for (auto* e : page->findChildren<QLineEdit*>())
            if (!e->isReadOnly() && !search)
                search = e;
        const QString restored = search->text();
        QSettings().remove("view"); // the other tests start on the Dashboard with no search
        QCOMPARE(restored, QString("armour.esp"));
        bool selected = false;
        for (auto* view : page->findChildren<QTableView*>()) {
            auto* model = qobject_cast<gui::SqlModel*>(view->model());
            if (model && view->currentIndex().isValid())
                selected |= model->value(view->currentIndex().row(), 1).toString() == "Armour.esp";
        }
        QVERIFY(selected);
        start();
    }

    // Past builds: their saved reports can be read without a session, and older ones are offered for deletion,
    // keeping the newest few.
    void past_builds_show_their_reports_and_older_ones_can_be_deleted()
    {
        QSettings().remove("builds");
        const auto out = gui::toPath(dir_.filePath("Out"));
        app_->config().exportOptions.outputDirectory = out;
        const fo4mx::output::Location loc{out, fo4mx::output::Layout::Package};
        std::vector<std::filesystem::path> folders;
        for (const char* stamp : {"011126 100000", "021126 100000", "031126 100000", "041126 100000", "291126 220432"}) {
            auto r = fo4mx::output::beginRun(loc, stamp);
            std::filesystem::create_directories(r.dataDir());
            std::filesystem::create_directories(r.folder / "Multiplexer Reports");
            QFile f(gui::toQString(r.folder / "Multiplexer Reports" / "Multiplexer Report.html"));
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write(QByteArray("<html><head><style>p{}</style></head><body><section id=\"conflict\"><p>Conflicts of ") +
                    stamp + "</p></section></body></html>");
            f.close();
            fo4mx::output::finishRun(r);
            fo4mx::output::setLatest(r);
            folders.push_back(r.folder);
        }
        QCOMPARE(int(app_->builds().size()), 5);
        QCOMPARE(app_->builds().front().when, QString("29 Nov 2026 22:04"));
        QVERIFY(app_->builds().front().latest);

        // No session: the Reports page shows the latest build's saved report.
        auto* reports = window_->findChild<gui::ReportsPage*>();
        QVERIFY(reports);
        window_->showPage("Reports");
        reports->refresh();
        auto* list = reports->findChild<QListWidget*>();
        list->setCurrentRow(0); // Conflict Report
        auto* preview = reports->findChild<QTextBrowser*>();
        QVERIFY(preview->toPlainText().contains("Conflicts of 291126 220432"));
        QComboBox* source = nullptr;
        for (auto* c : reports->findChildren<QComboBox*>())
            if (c->accessibleName() == "Reports from")
                source = c;
        QVERIFY(source);
        QCOMPARE(source->count(), 5);
        source->setCurrentIndex(2);
        QVERIFY(preview->toPlainText().contains("Conflicts of 031126 100000"));
        list->setCurrentRow(3); // Compilation: none saved in that build
        QVERIFY(preview->toPlainText().contains("has no Compilation report"));

        // Keeping the newest 3: two older builds are offered, and deleting them leaves the rest.
        app_->setKeepBuilds(3);
        QCOMPARE(int(app_->olderBuilds(3).size()), 2);
        auto* dash = window_->findChild<gui::DashboardPage*>();
        dash->refresh();
        QVERIFY(childWithText<QPushButton>(dash, "Manage builds"));
        bool said = false;
        for (auto* l : dash->findChildren<QLabel*>())
            said |= l->text().startsWith("You have 2 older build");
        QVERIFY(said);
        QSignalSpy done(app_.get(), &gui::AppController::taskFinished);
        app_->deleteOlderBuilds(3);
        QVERIFY(done.wait(10000));
        QVERIFY(!std::filesystem::exists(folders[0]));
        QVERIFY(!std::filesystem::exists(folders[1]));
        for (size_t i = 2; i < folders.size(); ++i)
            QVERIFY(std::filesystem::exists(folders[i]));
        QVERIFY(app_->olderBuilds(3).empty());

        // Before any scan, the Compilation page works on the last export: Open Folder, Ready to Test? and Apply
        // to Game are available (the last two scan first); Export needs a compilation.
        QCOMPARE(app_->latestExportFolder(), folders.back());
        auto* comp = window_->findChild<gui::CompilationPage*>();
        QVERIFY(comp);
        comp->refresh();
        QVERIFY(!app_->pipeline() || !app_->pipeline()->scanned());
        auto* openFolder = childWithText<QAction>(comp, "Open Folder");
        QVERIFY(openFolder && openFolder->isEnabled());
        // It is under More, with Build History; the way through is on the bar itself.
        auto* more = comp->findChild<QPushButton*>("moreActions");
        QVERIFY(more && more->menu() && more->menu()->actions().contains(openFolder));
        QVERIFY(childWithText<QPushButton>(comp, "Ready to Test?")->isEnabled());
        QVERIFY(childWithText<QPushButton>(comp, "Apply to Game…")->isEnabled());
        QVERIFY(!childWithText<QPushButton>(comp, "Export")->isEnabled());

        // The test steps: for the newest exported build; ticking a later step by hand ticks the ones before it,
        // and they are kept.
        QSettings().remove("testSession");
        const auto historyFile = fo4mx::Pipeline::buildHistoryFile(app_->config());
        std::filesystem::remove(historyFile);
        for (std::time_t t : {std::time_t(1000), std::time_t(2000)}) {
            fo4mx::BuildHistoryEntry e;
            e.time = t;
            e.outcome = "exported";
            fo4mx::build_history::append(historyFile, e);
        }
        bool seen = false;
        whenOpen([&](QWidget* w) {
            seen = w->objectName() == "testStepsDialog";
            auto ticks = w->findChildren<QCheckBox*>();
            QCOMPARE(ticks.size(), qsizetype(6));
            ticks[3]->setChecked(true); // played
            QApplication::processEvents();
            for (auto* b : w->findChildren<QPushButton*>())
                if (b->objectName() == "testStepsNext")
                    QCOMPARE(b->text(), QString("Read Summary"));
            static_cast<QDialog*>(w)->accept();
        });
        comp->findChild<QPushButton*>("testSteps")->click();
        QVERIFY(seen);
        QVERIFY(QSettings().value("testSession/play").toBool());
        QCOMPARE(QSettings().value("testSession/build").toLongLong(), qint64(2000));
        std::filesystem::remove(historyFile);
        QSettings().remove("testSession");
        QSettings().remove("builds");
    }

    // The Plugins page lists what the game loads; inactive plugins only with the switch on (or asked for by
    // name), with what the preview says each would bring.
    void inactive_plugins_are_hidden_until_asked_for()
    {
        {
            fo4mx::db::Database db(gui::toPath(dbPath()));
            db.exec("INSERT INTO InactivePreview VALUES ('Off.esp', 5, 4, 1, 1, 'Weapons.esp (1)', '', 1, "
                    "'Likely to compile: its masters are active.')");
        }
        start();
        auto* page = window_->findChild<gui::PluginsPage*>();
        window_->showPage("Plugins");
        page->refresh();
        gui::SqlModel* model = nullptr;
        for (auto* view : page->findChildren<QTableView*>())
            if (auto* m = qobject_cast<gui::SqlModel*>(view->model()))
                model = m;
        QVERIFY(model);
        auto names = [&] {
            QStringList out;
            for (int r = 0; r < model->rowCount(); ++r)
                out << model->value(r, 1).toString();
            return out;
        };
        QVERIFY(!names().contains("Off.esp"));
        QVERIFY(names().contains("Weapons.esp"));
        auto* toggle = childWithText<QCheckBox>(page, "Show inactive plugins");
        QVERIFY(toggle);
        toggle->setChecked(true);
        QVERIFY(names().contains("Off.esp"));
        const int off = static_cast<int>(names().indexOf("Off.esp"));
        QCOMPARE(model->value(off, 3).toString(), QString("If enabled: likely compiles, conflicts on 1 record(s)"));
        QVERIFY(QSettings().value("plugins/showInactive").toBool());
        toggle->setChecked(false);
        QVERIFY(!names().contains("Off.esp"));

        // Asked for by name: shown, with the preview in its details.
        page->focusPlugin("Off.esp");
        QVERIFY(names().contains("Off.esp"));
        auto* details = page->findChild<QTextBrowser*>();
        QVERIFY(details->toPlainText().contains("If you enabled it (preview)"));
        QVERIFY(details->toPlainText().contains("Weapons.esp (1)"));
        {
            fo4mx::db::Database db(gui::toPath(dbPath()));
            db.exec("DELETE FROM InactivePreview");
        }
        page->focusPlugin("Off.esp");
        QVERIFY(details->toPlainText().contains("Also preview inactive plugins"));
    }

    // Scan asks what to read, with counts; the choice is saved, and "don't ask" skips the question.
    void scan_asks_what_to_read()
    {
        QVERIFY(app_->askBeforeScan());
        QVERIFY(!app_->previewInactive());
        {
            gui::ScanDialog d(app_.get());
            auto* game = childWithText<QRadioButton>(&d, "What the game loads (recommended)");
            QVERIFY(game && game->isChecked());
            QVERIFY(childWithText<QRadioButton>(&d, "Also preview inactive plugins"));
            QVERIFY(childWithText<QCheckBox>(&d, "Ask me before each scan")->isChecked());
        }
        bool asked = false, chose = false;
        QTimer::singleShot(0, [&] {
            auto* d = qobject_cast<gui::ScanDialog*>(QApplication::activeModalWidget());
            asked = d != nullptr;
            if (!d)
                return;
            childWithText<QRadioButton>(d, "Also preview inactive plugins")->setChecked(true);
            childWithText<QCheckBox>(d, "Ask me before each scan")->setChecked(false);
            QTest::mouseClick(childWithText<QPushButton>(d, "Scan"), Qt::LeftButton);
        });
        QVERIFY(gui::confirmScan(app_.get(), window_.get(), [&] { chose = true; }));
        QVERIFY(asked);
        QVERIFY(!chose);
        QVERIFY(app_->previewInactive());
        QVERIFY(QSettings().value("scan/previewInactive").toBool());
        QVERIFY(!app_->askBeforeScan());
        // Not asked again.
        QVERIFY(gui::confirmScan(app_.get(), window_.get()));

        // "Choose Plugins to Compile…" does not scan; it hands over to the caller.
        app_->setAskBeforeScan(true);
        QTimer::singleShot(0, [&] {
            if (auto* d = qobject_cast<gui::ScanDialog*>(QApplication::activeModalWidget()))
                QTest::mouseClick(childWithText<QPushButton>(d, "Choose Plugins to Compile…"), Qt::LeftButton);
        });
        QVERIFY(!gui::confirmScan(app_.get(), window_.get(), [&] { chose = true; }));
        QVERIFY(chose);
        app_->setPreviewInactive(false);
    }

    // Update Build asks which plugins to read with this load order's counts; Full Rebuild's confirmation says
    // what happens to saves. Both cancelled: nothing starts.
    void build_questions_show_counts_and_saves()
    {
        const QString game = dir_.filePath("CountsGame");
        QDir().mkpath(game + "/Data");
        // A plugin header only: TES4 with HEDR (version, record count, next object ID).
        auto plugin = [&](const QString& name) {
            QByteArray b("TES4");
            auto u32 = [&](quint32 v) { b.append(reinterpret_cast<const char*>(&v), 4); };
            auto u16 = [&](quint16 v) { b.append(reinterpret_cast<const char*>(&v), 2); };
            u32(18), u32(0), u32(0), u32(0), u16(131), u16(0);
            b.append("HEDR", 4), u16(12);
            const float version = 1.0f;
            b.append(reinterpret_cast<const char*>(&version), 4), u32(0), u32(0x800);
            QFile f(game + "/Data/" + name);
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write(b);
        };
        for (const char* name : {"Fallout4.esm", "Weapons.esp", "Armour.esp", "NewMod.esp", "Later.esp"})
            plugin(name);
        QFile plugins(dir_.filePath("counts_plugins.txt"));
        QVERIFY(plugins.open(QIODevice::WriteOnly));
        plugins.write("*Weapons.esp\n*Armour.esp\nNewMod.esp\nLater.esp\n");
        plugins.close();
        auto& in = app_->config().install;
        in.kind = fo4mx::InstallKind::Standalone;
        in.gamePath = gui::toPath(game);
        in.pluginsFile = gui::toPath(dir_.filePath("counts_plugins.txt"));
        app_->setPluginChoice(gui::AppController::PluginChoice::Ask);

        const QString shots = qEnvironmentVariable("FO4MX_SHOTS");
        if (!shots.isEmpty())
            gui::theme::apply(*qobject_cast<QApplication*>(QCoreApplication::instance()));
        QString text, details;
        QStringList buttons;
        auto readAndCancel = [&](const QString& shot) {
            return [&, shot](QWidget* w) {
                auto* box = qobject_cast<QMessageBox*>(w);
                if (!box)
                    return;
                text = box->text() + "\n" + box->informativeText();
                details = box->detailedText();
                buttons.clear();
                for (auto* b : box->buttons())
                    buttons << b->text();
                if (!shots.isEmpty())
                    box->grab().save(shots + "/" + shot);
                box->button(QMessageBox::Cancel)->click();
            };
        };
        whenOpen(readAndCancel("question-plugins.png"));
        app_->updateBuild();
        QVERIFY2(text.contains("All plugins in the load order: 4 plugins — 2 enabled, 2 listed but switched off: "
                               "NewMod.esp and Later.esp"),
                 qPrintable(text));
        QVERIFY2(text.contains("Enabled plugins only: 2 plugins."), qPrintable(text));
        QVERIFY(details.contains("NewMod.esp") && details.contains("Later.esp"));
        QVERIFY(buttons.contains("All Plugins") && buttons.contains("Enabled Only"));
        QVERIFY(!app_->busy());

        whenOpen(readAndCancel("confirm-full-rebuild.png"));
        app_->fullRebuild();
        QVERIFY2(text.contains("assigns FormIDs anew") && text.contains("may not load"), qPrintable(text));
        QVERIFY(buttons.contains("Start Full Rebuild")); // no saves found: no backup offered
        QVERIFY(!app_->busy());
    }

    // The glossary's filter narrows the terms, and says so when none matches.
    void glossary_filter_narrows_the_terms()
    {
        QString light, none;
        whenOpen([&](QWidget* w) {
            auto* filter = w->findChild<QLineEdit*>();
            auto* text = w->findChild<QTextBrowser*>();
            if (!filter || !text)
                return;
            filter->setText("light plugin");
            light = text->toPlainText();
            filter->setText("zzzz");
            none = text->toPlainText();
            static_cast<QDialog*>(w)->reject();
        });
        gui::showGlossary(window_.get());
        QVERIFY(light.contains("Light plugin (ESL flag)"));
        QVERIFY(!light.contains("Winner"));
        QVERIFY(none.contains("No term matches"));
    }

    // Plugins to compile: the list holds the plugins that could be compiled (not the base game or inactive
    // ones), and switching one off excludes it.
    void plugin_selection_lists_and_switches_plugins()
    {
        auto* sel = window_->findChild<gui::PluginSelection*>();
        QVERIFY(sel);
        sel->refresh();
        auto* table = sel->findChild<QTableWidget*>();
        QVERIFY(table);
        QStringList names;
        int weapons = -1;
        for (int r = 0; r < table->rowCount(); ++r) {
            names << table->item(r, 1)->text();
            if (names.back() == "Weapons.esp")
                weapons = r;
        }
        QCOMPARE(names, (QStringList{"Weapons.esp", "Armour.esp", "Quest.esp", "Mine.esp"}));
        QCOMPARE(table->item(weapons, 0)->checkState(), Qt::Checked);
        QCOMPARE(table->item(3, 2)->text(), QString("Switched off"));
        table->item(weapons, 0)->setCheckState(Qt::Unchecked);
        QVERIFY(app_->excludedPlugins().contains("Weapons.esp"));
        app_->setExcluded("Weapons.esp", false);
        QVERIFY(!app_->excludedPlugins().contains("Weapons.esp"));
    }

    // "Compile more plugins" says what each switch would change on this load order, from the last analysis.
    void compile_more_plugins_says_what_it_would_free()
    {
        {
            fo4mx::db::Database db(gui::toPath(dbPath()));
            db.exec("UPDATE Plugins SET holds_back = 2, redirect_note = 'Would free them: turn on Master Redirection' "
                    "WHERE name = 'Quest.esp'");
        }
        auto* page = window_->findChild<gui::CompilationPage*>();
        QVERIFY(page);
        page->refresh();
        auto said = [&](const QString& start) {
            for (auto* l : page->findChildren<QLabel*>())
                if (!l->isHidden() && l->text().startsWith(start))
                    return true;
            return false;
        };
        QVERIFY(said("Your load order: 1 plugin could be redirected, freeing 2 plugins they hold back."));
        {
            fo4mx::db::Database db(gui::toPath(dbPath()));
            db.exec("UPDATE Plugins SET holds_back = NULL, redirect_note = NULL WHERE name = 'Quest.esp'");
        }
        page->refresh();
        QVERIFY(!said("Your load order: 1 plugin could be redirected"));
    }

    // Plugins allowed back into the load order: a button with their count opens the list; unticking one stops
    // allowing it.
    void allowed_back_plugins_can_be_reviewed()
    {
        auto& allowed = app_->config().compile.allowReturn;
        allowed = {"Weapons.esp", "Quest.esp"};
        auto* page = window_->findChild<gui::CompilationPage*>();
        QVERIFY(page);
        page->refresh();
        auto* button = childWithText<QAction>(page, "Allowed Back (2)…");
        QVERIFY(button && button->isVisible());
        bool listed = false;
        whenOpen([&](QWidget* w) {
            auto* d = qobject_cast<QDialog*>(w);
            if (!d)
                return;
            auto* quest = childWithText<QCheckBox>(d, "Quest.esp");
            listed = quest && quest->isChecked() && childWithText<QCheckBox>(d, "Weapons.esp");
            if (quest)
                quest->setChecked(false);
            QTest::mouseClick(childWithText<QPushButton>(d, "Save"), Qt::LeftButton);
        });
        button->trigger();
        QVERIFY(listed);
        QVERIFY(allowed == std::vector<std::string>{"Weapons.esp"});
        QCOMPARE(button->text(), QString("Allowed Back (1)…"));
        allowed.clear();
        page->refresh();
        QVERIFY(!button->isVisible());
    }

    // The build history lists each build, newest first; the FormID Stability guide offers its choices; the
    // Dashboard reminds of plugins allowed back; the build questions say how long the last build took.
    void build_history_guide_and_reminders()
    {
        auto* page = window_->findChild<gui::CompilationPage*>();
        QVERIFY(page);
        const auto file = fo4mx::Pipeline::buildHistoryFile(app_->config());
        QVERIFY(!file.empty());
        std::filesystem::remove(file);
        fo4mx::BuildHistoryEntry first;
        first.time = 1765570000;
        first.kind = "Update Build";
        first.outcome = "exported";
        first.exportName = "Multiplexer Output 121226 210500";
        first.records = 1000;
        fo4mx::build_history::append(file, first);
        auto second = first;
        second.time += 86400 * 5;
        second.outcome = "stopped";
        second.blockingErrors = 1;
        second.compared = true;
        second.moved = 357571;
        second.newlyCompiled = 1;
        second.newlyCompiledNames = {"TheSewers.esm"};
        second.pluginsUpdated = {"Weapons.esp"};
        second.pluginsUpdatedCount = 1;
        fo4mx::build_history::append(file, second);
        page->refresh();
        auto* history = childWithText<QAction>(page, "Build History…");
        QVERIFY(history && history->isVisible());
        int rows = -1;
        QString newest, moved, plugins, startupHeader, startup;
        whenOpen([&](QWidget* w) {
            if (auto* p = w->findChild<QLabel*>("buildHistoryPlugins"))
                plugins = p->text();
            if (const QString shots = qEnvironmentVariable("FO4MX_SHOTS"); !shots.isEmpty())
                w->grab().save(shots + "/build_history.png");
            if (auto* t = w->findChild<QTableWidget*>()) {
                rows = t->rowCount();
                newest = t->item(0, 2)->text();
                moved = t->item(0, 9)->text();
                startupHeader = t->horizontalHeaderItem(13)->text();
                startup = t->item(1, 13)->text();
            }
            if (auto* d = qobject_cast<QDialog*>(w))
                d->reject();
        });
        history->trigger();
        QCOMPARE(rows, 2);
        QCOMPARE(newest, QString("Stopped (1 blocking)"));
        QCOMPARE(moved, gui::formatCount(357571));
        QCOMPARE(startupHeader, QString("Start-up"));
        QVERIFY(!startup.isEmpty()); // "—" without Load Monitor load times
        QVERIFY2(plugins.contains("Compiled for the first time (1): TheSewers.esm") &&
                     plugins.contains("Plugins updated (1): Weapons.esp"),
                 qPrintable(plugins));

        bool offered = false;
        whenOpen([&](QWidget* w) {
            if (const QString shots = qEnvironmentVariable("FO4MX_SHOTS"); !shots.isEmpty())
                w->grab().save(shots + "/formid_guide.png");
            offered = w->objectName() == "formIdStability" && childWithText<QPushButton>(w, "Full Rebuild…") &&
                      childWithText<QPushButton>(w, "Accept for This Build") &&
                      !childWithText<QPushButton>(w, "Review Allowed Back (0)…");
            if (auto* b = childWithText<QPushButton>(w, "Not Now"))
                QTest::mouseClick(b, Qt::LeftButton);
        });
        page->reviewFormIdStability("303,210 records of the build in use are no longer in this one");
        QVERIFY(offered);

        app_->config().compile.allowReturn = {"Weapons.esp"};
        auto* dash = window_->findChild<gui::DashboardPage*>();
        QVERIFY(dash);
        dash->refresh();
        QVERIFY(childWithText<QLabel>(dash, "1 plugin allowed back into the load order"));
        app_->config().compile.allowReturn.clear();

        QSettings s;
        s.setValue("progress/Update Build/ms", QVariantList{qint64(60000), qint64(120000)});
        s.setValue("progress/Update Build/finished", QDateTime(QDate(2026, 12, 12), QTime(21, 0)));
        QVERIFY(gui::AppController::lastTaskText("Update Build").startsWith("The last Update Build took about 3 min ("));
        s.remove("progress/Update Build");
        QVERIFY(gui::AppController::lastTaskText("Update Build").isEmpty());
        std::filesystem::remove(file);
    }

    // The Last build card's output rows keep their height in a small window and scroll, and a large window
    // shows them all without scrolling.
    void last_build_outputs_scroll_in_a_small_window()
    {
        {
            fo4mx::db::Database db(gui::toPath(dbPath()));
            db.exec("DELETE FROM CompilationGroups");
            for (int i = 0; i < 20; ++i)
                db.exec(QString("INSERT INTO CompilationGroups (output_index, output_name, record_count, size_bytes, "
                                "light) VALUES (%1, 'Dummy_Plugin_%2.esp', %3, %4, %5)")
                            .arg(i)
                            .arg(i + 1, 2, 10, QChar('0'))
                            .arg(1000 + i * 500)
                            .arg(100000 + i * 70000)
                            .arg(i % 3 == 0 ? 1 : 0)
                            .toStdString());
        }
        window_->showPage("Compilation");
        auto* page = window_->findChild<gui::CompilationPage*>();
        QVERIFY(page);
        page->refresh();
        auto* scroll = page->findChild<QScrollArea*>("OutputsScroll");
        QVERIFY(scroll);
        auto rowsKeepTheirHeight = [&] {
            QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete); // an earlier refresh's rows
            const auto rows = scroll->widget()->findChildren<QWidget*>("AttentionRow");
            if (rows.size() != 20)
                return false;
            for (auto* r : rows)
                if (r->height() < r->sizeHint().height())
                    return false;
            return true;
        };
        const QString shots = qEnvironmentVariable("FO4MX_SHOTS");
        if (!shots.isEmpty()) // screenshots in the app's own theme, as main() applies it
            gui::theme::apply(*qobject_cast<QApplication*>(QCoreApplication::instance()));
        window_->resize(1000, 620);
        window_->show();
        QCoreApplication::processEvents();
        QVERIFY(scroll->isVisible());
        QVERIFY(rowsKeepTheirHeight());
        if (window_->height() <= 620) // the window may not go that small on every desktop
            QVERIFY(scroll->verticalScrollBar()->maximum() > 0); // the rest scrolls
        if (!shots.isEmpty())
            window_->grab().save(shots + "/last-build-small.png");
        // On a small laptop screen the page still fits with its buttons, however many outputs there are.
        const int tall = page->layout()->hasHeightForWidth() ? page->layout()->totalMinimumHeightForWidth(1044)
                                                             : page->minimumSizeHint().height();
        QVERIFY2(tall <= 595, qPrintable(QString::number(tall)));
        auto* column = page->findChild<QScrollArea*>("ResultsScroll");
        QVERIFY(column);
        QVERIFY(column->widget()->width() <= column->viewport()->width()); // nothing cut off on its right
        // What the layout is asked for: every row where there is room, about six at least.
        const int full = scroll->widget()->sizeHint().height();
        const int rowHeight = scroll->widget()->findChildren<QWidget*>("AttentionRow").first()->sizeHint().height();
        QVERIFY(scroll->sizeHint().height() >= full);
        QVERIFY(scroll->minimumSizeHint().height() >= 6 * rowHeight);
        QVERIFY(scroll->minimumSizeHint().height() < full);
        window_->resize(1600, 1400);
        QCoreApplication::processEvents();
        QVERIFY(rowsKeepTheirHeight());
        if (window_->height() >= 1400) // a desktop smaller than that keeps the window smaller (Windows CI)
            QCOMPARE(scroll->verticalScrollBar()->maximum(), 0); // all shown
        if (!shots.isEmpty())
            window_->grab().save(shots + "/last-build-large.png");
        {
            fo4mx::db::Database db(gui::toPath(dbPath()));
            db.exec("DELETE FROM CompilationGroups");
        }
    }

    // After Analyse, a card says what will compile in plain words and its buttons open the pages.
    void summary_card_after_analysis()
    {
        emit app_->taskFinished("Analyse", true, "done");
        QFrame* toast = nullptr;
        for (auto* f : window_->findChildren<QFrame*>())
            if (f->objectName() == "Toast")
                toast = f;
        QVERIFY(toast);
        QVERIFY(!toast->isHidden());
        bool said = false;
        for (auto* l : toast->findChildren<QLabel*>())
            said = said || l->text().startsWith("2 of 5 plugins will compile; 3 stay in the load order.");
        QVERIFY(said);
        QVERIFY(childWithText<QPushButton>(toast, "Compile"));
        auto* plugins = childWithText<QPushButton>(toast, "Plugins");
        QVERIFY(plugins);
        QTest::mouseClick(plugins, Qt::LeftButton);
        QVERIFY(qobject_cast<gui::PluginsPage*>(currentPage()));
        QVERIFY(toast->isHidden());
        // A failed task shows no card.
        emit app_->taskFinished("Scan", false, "Cancelled");
        QVERIFY(toast->isHidden());
    }

    // The Conflict Centre says which records wait for the user's choice and which have one saved (a plan
    // choice or a chosen winner), and its chips list them.
    void conflict_centre_shows_what_waits_for_the_user()
    {
        {
            fo4mx::db::Database db(gui::toPath(dbPath()));
            db.exec("INSERT INTO Conflicts (id, origin_plugin_id, object_id, form_id, signature, editor_id, conflict_type, "
                    "type_name, severity, winner_plugin_id, chain_length, chain, summary, preserved) VALUES "
                    "(1, 1, 16, '00000010', 'WEAP', 'Pistol', 3, 'Hard Conflict', 'High', 3, 3, 'a, b, c', '', 0),"
                    "(2, 1, 17, '00000011', 'WEAP', 'Rifle', 2, 'Compatible Merge', 'Low', 2, 2, 'a, b', '', 0),"
                    "(3, 1, 18, '00000012', 'WEAP', 'Knife', 1, 'Simple Override', 'Low', 2, 2, 'a, b', '', 0)");
            db.exec("INSERT INTO ConflictReview VALUES (1, 16, 'waiting')");
            db.exec("INSERT INTO UserResolutions VALUES ('fallout4.esm', 17, 'Weapons.esp')");
        }
        start();
        auto* page = window_->findChild<gui::ConflictsPage*>();
        QVERIFY(page);
        page->refresh();
        QAbstractItemModel* model = page->findChild<gui::SqlModel*>();
        QVERIFY(model);
        int review = -1;
        for (int c = 0; c < model->columnCount(); ++c)
            if (model->headerData(c, Qt::Horizontal).toString() == "Review")
                review = c;
        QVERIFY(review >= 0);
        QMap<QString, QString> states;
        for (int r = 0; r < model->rowCount(); ++r)
            states[model->index(r, 2).data().toString()] = model->index(r, review).data().toString();
        QCOMPARE(states.value("Pistol"), QString("Waiting for you"));
        QCOMPARE(states.value("Rifle"), QString("Your choice")); // the winner chosen, plugin name in any case
        QCOMPARE(states.value("Knife"), QString());
        bool told = false;
        for (auto* l : page->findChildren<QLabel*>())
            told = told || l->text().contains("1 record waits for your choice");
        QVERIFY(told);
        QVERIFY(childWithText<QPushButton>(page, "Accept Automatic for All")->isEnabled());

        // The chips carry their counts; Review Them lists the waiting records and opens the first.
        QVERIFY(childWithText<QPushButton>(page, "Waiting for you  1"));
        QVERIFY(childWithText<QPushButton>(page, "Hard Conflicts  1"));
        QTest::mouseClick(childWithText<QPushButton>(page, "Review Them"), Qt::LeftButton);
        QCOMPARE(model->rowCount(), 1);
        bool verdict = false;
        for (auto* l : page->findChildren<QLabel*>())
            verdict = verdict || l->text().contains("Waiting for your choice.");
        QVERIFY(verdict);

        auto* chips = page->findChild<gui::FilterChips*>();
        chips->setCurrent("Waiting for you");
        page->refresh();
        QCOMPARE(model->rowCount(), 1);
        QCOMPARE(model->index(0, 2).data().toString(), QString("Pistol"));
        chips->setCurrent("Your choices");
        page->refresh();
        QCOMPARE(model->rowCount(), 1);
        QCOMPARE(model->index(0, 2).data().toString(), QString("Rifle"));

        // Nothing waits: the bulk button is off. No pipeline: accepting cannot run and says so.
        QCOMPARE(app_->acceptAutomatic(), -1);
        {
            fo4mx::db::Database db(gui::toPath(dbPath()));
            db.exec("DELETE FROM Conflicts; DELETE FROM ConflictReview; DELETE FROM UserResolutions");
        }
        page->refresh();
        QVERIFY(!childWithText<QPushButton>(page, "Accept Automatic for All")->isEnabled());
    }

    // The first start of a new build clears what Scan and Analyse compute, and nothing else: the build cache
    // (it checks its own parts against the new code), the last build's manifest, the user's conflict resolutions
    // and the patch plan decisions stay.
    void app_update_keeps_the_cache_and_the_build_record()
    {
        const QString dir = QFileInfo(dbPath()).absolutePath();
        const QString cache = dir + "/results.cache.sqlite";
        const QString decisions = dir + "/patch_plan_decisions.json";
        for (const auto& f : {cache, decisions}) {
            QFile file(f);
            QVERIFY(file.open(QIODevice::WriteOnly));
            file.write("kept");
        }
        {
            fo4mx::db::Database db(gui::toPath(dbPath()));
            db.exec("INSERT OR REPLACE INTO Snapshots VALUES ('build', 1, '{}')");
            db.exec("INSERT OR REPLACE INTO UserResolutions VALUES ('Fallout4.esm', 16, 'Weapons.esp')");
            db.exec("INSERT INTO ValidationResults (stage, severity, category, message) VALUES ('x', 'Error', 'c', 'm')");
        }
        // A new build of the app keeps the earlier results (checked against the install, not thrown away), and
        // says they came from an earlier version until a scan redoes them.
        QSettings().setValue("app/build", "0.1.0 earlier");
        QSettings().setValue("results/build", "0.1.0 earlier");
        QVERIFY(!app_->clearResultsAfterUpgrade("0.2.0 now"));
        QVERIFY(app_->resultsFromEarlierVersion());
        {
            fo4mx::db::Database db(gui::toPath(dbPath()));
            QCOMPARE(db.scalar("SELECT COUNT(*) FROM ValidationResults").value_or(-1), qint64(1));
            QVERIFY(db.scalar("SELECT COUNT(*) FROM Plugins").value_or(0) > 0);
        }
        // A results database of another layout is cleared: everything but the resolutions and snapshots.
        {
            fo4mx::db::Database db(gui::toPath(dbPath()));
            db.exec("INSERT OR REPLACE INTO Meta (key, value) VALUES ('schema_version', '0')");
        }
        QSettings().setValue("app/build", "0.2.0 now");
        QVERIFY(app_->clearResultsAfterUpgrade("0.3.0 later"));
        QVERIFY(!app_->clearResultsAfterUpgrade("0.3.0 later")); // once per build
        QVERIFY(QFile::exists(cache));
        QVERIFY(QFile::exists(decisions));
        {
            fo4mx::db::Database db(gui::toPath(dbPath()));
            QCOMPARE(db.scalar("SELECT COUNT(*) FROM Snapshots").value_or(-1), qint64(1));
            QCOMPARE(db.scalar("SELECT COUNT(*) FROM UserResolutions").value_or(-1), qint64(1));
            QCOMPARE(db.scalar("SELECT COUNT(*) FROM ValidationResults").value_or(-1), qint64(0));
            QCOMPARE(db.scalar("SELECT COUNT(*) FROM Plugins").value_or(-1), qint64(0));
            db.exec("DELETE FROM Snapshots");
        }
        QFile::remove(cache);
        QFile::remove(decisions);
        // As the other tests expect. The app holds the database open (Windows cannot replace an open file).
        window_.reset();
        app_.reset();
        writeResults();
        start();
    }

    // The changes check that runs when a watched file changes is quiet: no summary card, no dialog, a line in
    // the status bar.
    void auto_check_is_quiet()
    {
        emit app_->taskFinished(gui::AppController::kAutoCheck, true, "Requires Rebuild — 1 change(s)");
        for (auto* f : window_->findChildren<QFrame*>())
            if (f->objectName() == "Toast")
                QVERIFY(f->isHidden());
        emit app_->taskFinished(gui::AppController::kAutoCheck, false, "no install");
        QVERIFY(!QApplication::activeModalWidget());
    }

    // Editing plugins.txt while the app is open starts the changes check a few seconds later, once a build
    // exists; nothing happens before there is one.
    // By default a change only offers Pre-Check (the status bar button); with the setting on it checks by itself.
    void editing_the_load_order_starts_a_check()
    {
        QDir root(dir_.filePath("install"));
        root.mkpath("Game/Data");
        QFile esm(root.filePath("Game/Data/Fallout4.esm"));
        QVERIFY(esm.open(QIODevice::WriteOnly));
        esm.close();
        const QString plugins = root.filePath("plugins.txt");
        auto write = [&](const QByteArray& text) {
            QFile f(plugins);
            QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
            f.write(text);
        };
        write("*Weapons.esp\n");
        auto& cfg = app_->config();
        cfg.install.kind = fo4mx::InstallKind::Standalone;
        cfg.install.gamePath = gui::toPath(root.filePath("Game"));
        cfg.install.pluginsFile = gui::toPath(plugins);
        app_->watchInstall();
        QStringList started;
        connect(app_.get(), &gui::AppController::taskStarted, this, [&](const QString& t) { started << t; });
        QList<bool> suggested;
        connect(app_.get(), &gui::AppController::preCheckSuggested, this, [&](bool on) { suggested << on; });
        app_->setAutoPreCheck(false);

        write("*Weapons.esp\n*Armour.esp\n"); // no build yet: no check
        QTest::qWait(5500);
        QVERIFY(!started.contains(gui::AppController::kAutoCheck));
        QVERIFY(!suggested.contains(true));

        {
            fo4mx::db::Database db(gui::toPath(dbPath()));
            db.exec("INSERT INTO Snapshots (kind, created, data) VALUES ('build', 1, '{}')");
        }
        // Start-up with a build: Pre-Check is offered, not run.
        app_->checkOnStartup();
        QTRY_VERIFY_WITH_TIMEOUT(suggested.contains(true), 2000);
        QTest::qWait(300);
        QVERIFY(started.isEmpty());
        suggested.clear();
        // The app's own write (Apply to Game, Switch Back): not offered.
        write("*Weapons.esp\n*Own.esp\n");
        app_->noteOwnWrites();
        QTest::qWait(5500);
        QVERIFY(!suggested.contains(true));
        // Off (the default): Pre-Check is offered, nothing runs.
        write("*Weapons.esp\n");
        QTRY_VERIFY_WITH_TIMEOUT(suggested.contains(true), 10000);
        QTest::qWait(500);
        QVERIFY(started.isEmpty());
        // Pressing Pre-Check runs the check and withdraws the offer.
        app_->runCheck();
        QTRY_VERIFY_WITH_TIMEOUT(!app_->busy(), 20000);
        QVERIFY(started.contains("Check"));
        QCOMPARE(suggested.last(), false);

        // On: the change starts the check by itself.
        app_->setAutoPreCheck(true);
        write("*Weapons.esp\n*Armour.esp\n");
        QTRY_VERIFY_WITH_TIMEOUT(started.contains(gui::AppController::kAutoCheck), 10000);
        QTRY_VERIFY_WITH_TIMEOUT(!app_->busy(), 20000);
        app_->setAutoPreCheck(false);
        {
            fo4mx::db::Database db(gui::toPath(dbPath()));
            db.exec("DELETE FROM Snapshots");
        }
    }

    // A Precombined Cell Check row links to the cell's files in Assets: <plugin>\<00 + object ID>.
    void precombined_cell_check_opens_its_files_in_assets()
    {
        {
            fo4mx::db::Database db(gui::toPath(dbPath()));
            db.exec("INSERT INTO ValidationResults (stage, severity, category, message, plugin, form_id) VALUES "
                    "('pre-export', 'Info', 'Precombined Cell Check', 'New cell ModNCell: interior.', 'ModN.esp', "
                    "'05000801')");
        }
        window_->showPage("Validation");
        auto* page = qobject_cast<gui::ValidationPage*>(currentPage());
        QVERIFY(page);
        page->refresh();
        auto* table = page->findChild<QTableView*>();
        QVERIFY(table);
        int row = -1;
        for (int r = 0; r < table->model()->rowCount(); ++r)
            if (table->model()->index(r, 1).data().toString() == "Precombined Cell Check")
                row = r;
        QVERIFY(row >= 0);
        table->setCurrentIndex(table->model()->index(row, 0));
        auto* details = page->findChild<QTextBrowser*>();
        QVERIFY(details);
        QVERIFY(details->toHtml().contains("Show the cell's precombined meshes and previs file in Assets"));
        QVERIFY(details->toPlainText().contains("Nothing to do: For your information"));
        auto* actions = page->findChild<QLabel*>("validationActions");
        QVERIFY(actions && actions->isVisibleTo(page) && actions->text().contains("Nothing to do: 1"));
        emit details->anchorClicked(QUrl("assets:" + QString::fromUtf8(QUrl::toPercentEncoding("ModN.esp\\00000801"))));
        auto* assets = qobject_cast<gui::AssetsPage*>(currentPage());
        QVERIFY(assets);
        bool searched = false;
        for (auto* e : assets->findChildren<QLineEdit*>())
            searched |= e->text() == "ModN.esp\\00000801";
        QVERIFY(searched);
        {
            fo4mx::db::Database db(gui::toPath(dbPath()));
            db.exec("DELETE FROM ValidationResults");
        }
    }

    // Plugins → Redundant lists nothing it has not checked: before a scan it says what to run.
    void redundant_plugins_need_a_scan()
    {
        window_->show(); // only a window on screen is laid out in full
        window_->showPage("Plugins");
        auto* chip = childWithText<QPushButton>(currentPage(), "Redundant");
        QVERIFY(chip);
        QCoreApplication::processEvents(); // the page just shown is laid out
        for (auto* c : chip->parentWidget()->findChildren<QPushButton*>("Chip")) // no label is cut
            QTRY_VERIFY2(c->width() >= c->sizeHint().width(),
                         qPrintable(QString("%1: %2 of %3 in %4").arg(c->text()).arg(c->width()).arg(c->sizeHint().width()).arg(c->parentWidget()->width())));
        chip->click();
        auto* table = currentPage()->findChild<QTableView*>();
        QCOMPARE(table->model()->rowCount(), 0);
        QVERIFY(currentPage()->findChild<QTextBrowser*>()->toPlainText().contains("Run Scan and Analyse"));
        childWithText<QPushButton>(currentPage(), "All")->click();
    }

    // The Dashboard's steps are its actions: Review opens the Conflict Centre, Play & check Diagnostics.
    // The Dashboard reminds of a crash search under way and of test steps begun, each opening its window.
    void dashboard_reminds_of_crash_search_and_test_steps()
    {
        const auto file = fo4mx::diagnostics::defaultCrashBisectFile();
        if (std::filesystem::exists(file))
            QSKIP("a crash search of this user is under way");
        fo4mx::diagnostics::writeCrashBisect(file, fo4mx::diagnostics::startCrashBisect({"A.esp", "B.esp"}));
        QSettings().remove("testSession");
        QSettings().setValue("testSession/build", 1000);
        QSettings().setValue("testSession/ready", true);
        auto* dash = window_->findChild<gui::DashboardPage*>();
        QVERIFY(dash);
        dash->refresh();
        auto* search = dash->findChild<QPushButton*>("continueCrashSearch");
        auto* steps = dash->findChild<QPushButton*>("continueTestSteps");
        std::filesystem::remove(file);
        QSettings().remove("testSession");
        QVERIFY(search);
        QVERIFY(steps);
        bool opened = false;
        whenOpen([&](QWidget* w) {
            opened = w->findChild<QPlainTextEdit*>("crashSearchText") != nullptr;
            static_cast<QDialog*>(w)->accept();
        });
        search->click();
        QVERIFY(opened);
    }

    // With an update needed the banner has five buttons: all in view in the smallest window, the main one first.
    void dashboard_buttons_fit_the_smallest_window()
    {
        window_->resize(window_->minimumSize());
        window_->show();
        window_->showPage("Dashboard");
        auto* actions = currentPage()->findChild<QWidget*>("heroActions");
        auto* scroll = currentPage()->findChild<QScrollArea*>();
        QVERIFY(actions && scroll);
        for (auto* b : actions->findChildren<QPushButton*>())
            b->setVisible(b->text() != "Scan my mods");
        QTRY_COMPARE(scroll->horizontalScrollBar()->maximum(), 0);
        for (auto* b : actions->findChildren<QPushButton*>()) {
            if (b->isHidden())
                continue;
            QTRY_VERIFY2(b->width() >= b->sizeHint().width() && actions->rect().contains(b->geometry()),
                         qPrintable(b->text()));
        }
        auto* main = childWithText<QPushButton>(actions, "Update Build");
        if (!main)
            main = childWithText<QPushButton>(actions, "Compile"); // what it says before the first build
        QVERIFY(main && main->pos() == QPoint(0, 0));
    }

    void dashboard_steps_open_their_pages()
    {
        window_->showPage("Dashboard");
        auto* journey = currentPage()->findChild<gui::JourneyView*>();
        QVERIFY(journey);
        emit journey->stepActivated(2); // Scan, Analyse, Review, Compile, Install, Play & check
        QCOMPARE(currentPage()->objectName().isEmpty() ? QString(currentPage()->metaObject()->className())
                                                       : currentPage()->objectName(),
                 QString("gui::ConflictsPage"));
        window_->showPage("Dashboard");
        emit journey->stepActivated(5);
        QCOMPARE(QString(currentPage()->metaObject()->className()), QString("gui::DiagnosticsPage"));
        // No duplicate Scan/Analyse buttons in the header any more.
        window_->showPage("Dashboard");
        QVERIFY(!childWithText<QPushButton>(currentPage(), "Validate"));
    }

    // Diagnostics offers the startup check (popups and MCM menus) beside the Papyrus reader.
    void diagnostics_offers_the_startup_check()
    {
        window_->resize(1400, 900);
        window_->showPage("Diagnostics");
        QVERIFY(qobject_cast<gui::DiagnosticsPage*>(currentPage()));
        auto* button = childWithText<QPushButton>(currentPage(), "Check Startup");
        QVERIFY(button);
        QVERIFY(button->toolTip().contains("MCM"));
        QVERIFY(childWithText<QPushButton>(currentPage(), "Read Papyrus Log"));
        auto* mod = childWithText<QPushButton>(currentPage(), "Check a Mod…");
        QVERIFY(mod);
        QVERIFY(mod->toolTip().contains("later plugins"));
        // The Load Monitor: its log reader and its status.
        QVERIFY(currentPage()->findChild<QPushButton*>("readLoadMonitorLog"));
        QVERIFY(currentPage()->findChild<QPushButton*>("lastSessionSummary"));
        QVERIFY(currentPage()->findChild<QPushButton*>("crashSearch"));
        QVERIFY(!currentPage()->findChild<QPushButton*>("prepareLoadMonitor")); // a mod of its own: never packaged here
        QVERIFY(currentPage()->findChild<QPushButton*>("compareLoadMonitorSessions"));
        QVERIFY(currentPage()->findChild<QPushButton*>("removeOldLoadMonitors"));
        auto* lmStatus = currentPage()->findChild<QLabel*>("loadMonitorStatus");
        QVERIFY(lmStatus);
        static_cast<gui::Page*>(currentPage())->refresh();
        QVERIFY2(lmStatus->text().contains("Installed") || lmStatus->text().contains("installed"),
                 qPrintable(lmStatus->text()));
        // xEdit: start it, read its log, and the status line says what was found.
        QVERIFY(currentPage()->findChild<QPushButton*>("startXEdit"));
        QVERIFY(currentPage()->findChild<QPushButton*>("readXEditLog"));
        auto* xe = currentPage()->findChild<QLabel*>("xEditStatus");
        QVERIFY(xe && !xe->text().isEmpty());
        window_->grab().save(QDir::temp().filePath("fo4mx_diagnostics_page.png"));
    }

    // Diagnostics in a small window: the tool cards go to 2 and then 1 column, the page scrolls, and every
    // card shows its whole description and button.
    void diagnostics_cards_stay_whole_in_a_small_window()
    {
        QCOMPARE(gui::DiagnosticsPage::toolColumnsFor(1300), 3);
        QCOMPARE(gui::DiagnosticsPage::toolColumnsFor(900), 2);
        QCOMPARE(gui::DiagnosticsPage::toolColumnsFor(600), 1);
        QSettings().remove("diagnostics/moreChecksOpen");
        QSettings().remove("diagnostics/optionalToolsOpen");
        {
            // To start with: the six usual tools; the rest one click away, left open or closed as you left it.
            gui::DiagnosticsPage first(app_.get());
            auto* checks = first.findChild<gui::CollapsibleSection*>("moreChecks");
            auto* tools = first.findChild<gui::CollapsibleSection*>("optionalTools");
            QVERIFY(checks && tools && !checks->expanded() && !tools->expanded());
            for (auto* section : {checks, tools})
                section->findChild<QPushButton*>("SectionToggle")->click();
            QVERIFY(checks->expanded() && tools->expanded());
        }
        gui::DiagnosticsPage page(app_.get());
        QVERIFY(page.findChild<gui::CollapsibleSection*>("moreChecks")->expanded());
        // Not on the screen: a real window (Windows CI) is fitted to the screen, smaller than 1,300 px.
        page.setAttribute(Qt::WA_DontShowOnScreen);
        const QString shots = qEnvironmentVariable("FO4MX_SHOTS");
        for (const QSize size : {QSize(1300, 900), QSize(900, 600), QSize(620, 480)}) {
            page.resize(size);
            page.show();
            for (int i = 0; i < 3; ++i)
                QCoreApplication::processEvents(); // the resize, then the layouts it asks for
            QCOMPARE(page.width(), size.width());
            QCOMPARE(page.toolColumns(), gui::DiagnosticsPage::toolColumnsFor(size.width()));
            auto* scroll = page.findChild<QScrollArea*>("diagnosticsScroll");
            QVERIFY(scroll);
            // Nothing is wider than the window: the rows of buttons wrap.
            QVERIFY2(scroll->widget()->width() <= scroll->viewport()->width(),
                     qPrintable(QString("%1 > %2").arg(scroll->widget()->width()).arg(scroll->viewport()->width())));
            int cards = 0;
            for (auto* card : page.findChildren<QFrame*>("Card")) {
                auto* button = card->findChild<QPushButton*>();
                auto* text = card->findChild<QLabel*>("OptionDescription");
                if (!button || !text)
                    continue;
                ++cards;
                QVERIFY2(button->height() >= button->sizeHint().height(), qPrintable(button->text()));
                QVERIFY2(text->height() >= text->heightForWidth(text->width()), qPrintable(button->text()));
                QVERIFY(button->geometry().bottom() <= card->contentsRect().bottom());
            }
            QVERIFY(cards >= 11); // every tool card, in both groups
            if (!shots.isEmpty())
                scroll->widget()->grab().save(shots + QString("/diagnostics-%1.png").arg(size.width()));
        }
        // "How to check" and "How to record" are the size of the text, not section titles.
        QVERIFY(page.findChildren<QLabel*>("HelpLink").size() >= 2);
        page.hide();
        QSettings().remove("diagnostics/moreChecksOpen");
        QSettings().remove("diagnostics/optionalToolsOpen");
        if (!shots.isEmpty()) {
            gui::DiagnosticsPage closed(app_.get());
            closed.setAttribute(Qt::WA_DontShowOnScreen);
            closed.resize(1300, 900);
            closed.show();
            for (int i = 0; i < 3; ++i)
                QCoreApplication::processEvents();
            closed.grab().save(shots + "/diagnostics-closed.png");
        }
    }

    // The Load Monitor time line: drawn from a session, with what is under the pointer as its tooltip.
    void load_monitor_timeline_draws_a_session()
    {
        fo4mx::diagnostics::LoadMonitorReading r;
        r.lastLineAt = 300;
        r.stages = {{"Opening plugin files", 5, ""}, {"Game data ready", 140, ""}, {"Main menu reached", 175, ""}};
        fo4mx::diagnostics::LoadMonitorReading::Silence s;
        s.at = 95;
        s.ms = 35000;
        s.lastObserved = "Reading Big.esp";
        r.silences.push_back(s);
        r.playLoads.push_back({280, 14000, 340, "SomeMod - Main.ba2 300.0 MB"});
        for (int t = 5; t <= 170; t += 5)
            if (t < 60 || t > 95) {
                r.points.push_back({double(t), 20.0 + (t * 37) % 100, -1});
                r.points.push_back({t + 0.1, -1, 1.2 + t / 100.0});
            }
        gui::LoadTimeline w(fo4mx::diagnostics::loadMonitorTimeline(r));
        w.resize(900, 190);
        const QImage img = w.grab().toImage();
        QVERIFY(!img.isNull());
        img.save(QDir::temp().filePath("fo4mx_load_timeline.png"));
        // x for a time: 8 px margins either side.
        auto x = [&](double sec) { return int(8 + (900 - 16) * sec / 300.0); };
        QVERIFY(w.describeAt(QPoint(x(20), 10)).startsWith("Opening plugin files"));
        QVERIFY(w.describeAt(QPoint(x(75), 36)).contains("silent, last: Reading Big.esp"));
        QVERIFY(w.describeAt(QPoint(x(275), 50)).startsWith("Loading during play"));
        QVERIFY(w.describeAt(QPoint(x(23), 150)).contains("MB read in the 5 s before"));
        gui::LoadTimeline empty(fo4mx::diagnostics::LoadMonitorTimeline{});
        empty.resize(400, 190);
        QVERIFY(!empty.grab().isNull());
    }

    // Text size: the sizes in a style sheet scale, and Settings stores the choice (shown after a restart).
    // A settings profile keeps the build choices: using it brings them back; export and import keep them too.
    void settings_profiles_keep_build_choices()
    {
        auto* settings = window_->findChild<gui::SettingsPage*>();
        QVERIFY(settings && settings->findChild<QComboBox*>("settingsProfiles"));
        QSettings().remove("profiles");
        QSettings().setValue("compile/movePrecombinedCells", true);
        QSettings().setValue("compile/rules", QStringList{"A*.esp=2"});
        app_->loadSettings();
        QVERIFY(gui::profiles::save(" Testing/One "));
        QCOMPARE(gui::profiles::names(), QStringList{"Testing-One"});
        QSettings().setValue("compile/movePrecombinedCells", false);
        QSettings().remove("compile/rules");
        app_->loadSettings();
        QVERIFY(!app_->config().compile.movePrecombinedCells);
        QString msg;
        QVERIFY(app_->applyProfile("Testing-One", &msg));
        QVERIFY(app_->config().compile.movePrecombinedCells);
        QCOMPARE(app_->config().compile.rules.size(), size_t(1));
        QCOMPARE(gui::profiles::inUse(), QString("Testing-One"));
        QVERIFY(!gui::profiles::changedSinceUse());
        settings->refresh();
        QCOMPARE(settings->findChild<QLabel*>("profileInUse")->text(), QString("In use: Testing-One."));
        QSettings().setValue("compile/movePrecombinedCells", false);
        QVERIFY(gui::profiles::changedSinceUse());
        QSettings().setValue("compile/movePrecombinedCells", true);
        const QString file = dir_.filePath("profile.json");
        QVERIFY(gui::profiles::exportTo("Testing-One", file, &msg));
        QCOMPARE(gui::profiles::importFrom(file, &msg, "Copy"), QString("Copy"));
        QCOMPARE(QSettings().value("profiles/Copy/compile/rules").toStringList(), QStringList{"A*.esp=2"});
        QVERIFY(!QSettings().contains("profiles/Copy/install/gamePath"));
        QVERIFY(!gui::profiles::load("Missing"));
        QVERIFY(gui::profiles::importFrom(dir_.filePath("none.json"), &msg).isEmpty());
        gui::profiles::remove("Testing-One");
        QVERIFY(gui::profiles::inUse().isEmpty());
        QSettings().remove("profiles");
        QSettings().remove("compile/movePrecombinedCells");
        QSettings().remove("compile/rules");
        app_->loadSettings();
    }

    void text_size_scales_the_style_sheet()
    {
        QCOMPARE(gui::theme::scaled("QWidget { font-size: 10pt; } #T { font-size:12.5pt; }", 1.3),
                 QString("QWidget { font-size: 13pt; } #T { font-size:16.3pt; }"));
        QCOMPARE(gui::theme::scaled("padding: 4px; font-size: 9pt;", 1.0), QString("padding: 4px; font-size: 9pt;"));
        QSettings().remove("appearance/textScale");
        QCOMPARE(gui::theme::textScale(), 1.0);
        auto* settings = window_->findChild<gui::SettingsPage*>();
        QVERIFY(settings);
        auto* size = settings->findChild<QComboBox*>("textSize");
        QVERIFY(size);
        size->setCurrentIndex(2);
        QCOMPARE(gui::theme::textScale(), 1.3);
        auto* note = settings->findChild<QLabel*>("textSizeNote");
        QVERIFY(note && note->text().contains("restart"));
        size->setCurrentIndex(0);
        QCOMPARE(gui::theme::textScale(), 1.0);
        QVERIFY(note->text().isEmpty());
        QSettings().remove("appearance/textScale");
    }

    // The Conflicts page's plugin filter is a search: typing part of a name (anywhere in it, any case) suggests
    // the plugins that match; picking one filters the list; clearing the text shows every plugin again.
    void conflict_plugin_filter_searches_by_name()
    {
        {
            fo4mx::db::Database db(gui::toPath(dbPath()));
            db.exec("INSERT INTO Conflicts (id, origin_plugin_id, object_id, form_id, signature, editor_id, conflict_type, "
                    "type_name, severity, winner_plugin_id, chain_length, chain, summary, preserved) VALUES "
                    "(1, 1, 16, '00000010', 'WEAP', 'Pistol', 3, 'Hard Conflict', 'High', 2, 2, 'a, b', '', 0),"
                    "(2, 1, 17, '00000011', 'ARMO', 'Vest', 2, 'Compatible Merge', 'Low', 3, 2, 'a, b', '', 0)");
            db.exec("INSERT INTO ConflictPlugins VALUES (1, 1), (1, 2), (2, 1), (2, 3)");
        }
        start();
        window_->showPage("Conflicts");
        auto* page = window_->findChild<gui::ConflictsPage*>();
        QVERIFY(page);
        page->refresh();
        QAbstractItemModel* model = page->findChild<gui::SqlModel*>();
        QCOMPARE(model->rowCount(), 2);
        QComboBox* plugin = nullptr;
        for (auto* c : page->findChildren<QComboBox*>())
            if (c->toolTip().startsWith("Only show conflicts involving this plugin"))
                plugin = c;
        QVERIFY(plugin && plugin->isEditable() && plugin->completer());
        QCOMPARE(plugin->completer()->filterMode(), Qt::MatchContains);

        // "pons" is in the middle of Weapons.esp: suggested, and nothing else is.
        plugin->completer()->setCompletionPrefix("PONS");
        QCOMPARE(plugin->completer()->completionCount(), 1);
        QVERIFY(plugin->completer()->currentCompletion().startsWith("Weapons.esp"));
        emit plugin->completer()->activated(plugin->completer()->currentCompletion());
        QCOMPARE(plugin->currentData().toString(), QString("Weapons.esp"));
        QCOMPARE(model->rowCount(), 1);
        QCOMPARE(model->index(0, 2).data().toString(), QString("Pistol"));

        // Typing a plugin's exact name picks it; clearing the text shows every plugin; other text is undone.
        plugin->lineEdit()->setText("armour.esp");
        emit plugin->lineEdit()->editingFinished();
        QCOMPARE(plugin->currentData().toString(), QString("Armour.esp"));
        QCOMPARE(model->rowCount(), 1);
        plugin->lineEdit()->setText("no such plugin");
        emit plugin->lineEdit()->editingFinished();
        QCOMPARE(plugin->currentData().toString(), QString("Armour.esp"));
        plugin->lineEdit()->clear();
        emit plugin->lineEdit()->editingFinished();
        QCOMPARE(plugin->currentIndex(), 0);
        QCOMPARE(model->rowCount(), 2);
        window_->grab().save(QDir::temp().filePath("fo4mx_conflicts_search.png"));

        // Winner for Listed: off until a plugin is picked; then Weapons.esp wins every listed record it takes part
        // in (only Pistol), after a confirmation, and Back to automatic undoes it.
        auto* bulk = childWithText<QPushButton>(page, "Winner for Listed…");
        QVERIFY(bulk && !bulk->isEnabled());
        plugin->lineEdit()->setText("Weapons.esp");
        emit plugin->lineEdit()->editingFinished();
        QVERIFY(bulk->isEnabled());
        auto yes = [](QWidget* w) {
            if (auto* box = qobject_cast<QMessageBox*>(w))
                box->button(QMessageBox::Yes)->click();
        };
        auto savedWinners = [&] {
            QMap<quint32, QString> m;
            fo4mx::db::Database db(gui::toPath(dbPath()));
            auto st = db.prepare("SELECT object_id, winner_plugin FROM UserResolutions");
            while (st.step())
                m[quint32(st.columnInt(0))] = QString::fromStdString(st.columnText(1));
            return m;
        };
        whenOpen(yes);
        bulk->menu()->actions().at(0)->trigger();
        auto winners = savedWinners();
        QCOMPARE(winners.size(), 1);
        QCOMPARE(winners.value(16), QString("Weapons.esp"));
        whenOpen(yes);
        bulk->menu()->actions().at(1)->trigger();
        QVERIFY(savedWinners().isEmpty());
        {
            fo4mx::db::Database db(gui::toPath(dbPath()));
            db.exec("DELETE FROM Conflicts; DELETE FROM ConflictPlugins");
        }
    }

    // The status bar says a step is still working after its count is done, with a clock that keeps going.
    void status_bar_shows_a_step_still_working()
    {
        emit app_->taskStarted("Analyse");
        emit app_->stageStarted("Analysing dependencies");
        emit app_->progressChanged(100, 100, "record references");
        QLabel* status = nullptr;
        for (auto* l : window_->findChildren<QLabel*>())
            if (l->text().startsWith("Step 1"))
                status = l;
        QVERIFY(status);
        QVERIFY(status->text().contains("100 / 100"));
        QVERIFY(status->text().contains("finishing this step"));
        QVERIFY(status->text().contains("s in this step"));
        QTest::qWait(1200); // the clock ticks without new progress
        QVERIFY(status->text().contains("in this step"));
        emit app_->taskFinished("Analyse", false, "Cancelled");
    }
};

QTEST_MAIN(GuiWidgetsTest)
#include "test_gui_widgets.moc"
