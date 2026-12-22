// Fallout 4 Multiplexer Renewed - desktop application.

#include "AppController.hpp"
#include "Application.hpp"
#include "Format.hpp"
#include "MainWindow.hpp"
#include <spdlog/spdlog.h>
#include <QDialog>
#include "widgets/PluginSelection.hpp"
#include "SetupDialog.hpp"
#include "pages/PluginsPage.hpp"
#include "Theme.hpp"

#include "util/Log.hpp"
#include "util/Platform.hpp"

#include <QApplication>
#include <QCommandLineParser>
#include <QDir>
#include <QFrame>
#include <QEventLoop>
#include <QFile>
#include <QLineEdit>
#include <QListWidget>
#include <QPushButton>
#include <QTableView>
#include <QTabWidget>
#include <QScrollArea>
#include <QMessageBox>
#include <QTimer>
#include <QTreeView>

namespace {

// Developer mode: run every stage against an install and save a screenshot of each page.
int runScreenshots(gui::AppController& controller, gui::MainWindow& window, const QCommandLineParser& args)
{
    auto& cfg = controller.config();
    cfg.install.kind = fo4mx::InstallKind::Standalone;
    if (args.isSet("mo2")) {
        cfg.install.kind = fo4mx::InstallKind::ModOrganizer2;
        cfg.install.mo2Path = gui::toPath(args.value("mo2"));
    }
    cfg.install.gamePath = gui::toPath(args.value("game"));
    cfg.install.pluginsFile = gui::toPath(args.value("plugins"));
    cfg.install.iniDirectory = gui::toPath(args.value("ini-dir"));
    cfg.databasePath = gui::toPath(args.value("db"));
    cfg.exportOptions.outputDirectory = gui::toPath(args.value("out"));
    cfg.compile.outputCount = 10;
    cfg.compile.autoMerge = args.isSet("auto-merge");
    if (args.isSet("archive-loader-dll")) { // the F4SE archive loader, with this DLL in place of the shipped one
        controller.config().f4seArchiveLoader = true;
        controller.config().archiveLoaderDll = gui::toPath(args.value("archive-loader-dll"));
    }
    // Applies the install and results database given (tasks use the settings state; the database in use
    // is the saved one), as the run tasks' own save did before.
    controller.saveSettings();

    QDir outDir(args.value("screenshots"));
    outDir.mkpath(".");
    {
        gui::SetupDialog setup(&controller);
        setup.show();
        setup.validateNow();
        QEventLoop settle;
        QTimer::singleShot(300, &settle, &QEventLoop::quit);
        settle.exec();
        setup.grab().save(outDir.filePath("00-setup.png"));
    }
    auto runAndWait = [&](void (gui::AppController::*fn)()) {
        // A failed task opens a warning dialog that waits for a click; nobody clicks in this mode, so it is
        // closed (and the run goes on to the next task and the screenshots) instead of hanging.
        QTimer closer;
        QObject::connect(&closer, &QTimer::timeout, [] {
            if (auto* d = qobject_cast<QDialog*>(QApplication::activeModalWidget())) {
                spdlog::warn("Screenshot mode: closing \"{}\"", d->windowTitle().toStdString());
                d->reject();
            }
        });
        closer.start(500);
        QEventLoop loop;
        auto c = QObject::connect(&controller, &gui::AppController::taskFinished, &loop, [&] { loop.quit(); });
        (controller.*fn)();
        loop.exec();
        QObject::disconnect(c);
    };
    if (args.isSet("check-only")) {
        // Show the state of an earlier build against the current mod space.
        runAndWait(&gui::AppController::runCheck);
    } else {
        runAndWait(&gui::AppController::runScan);
        runAndWait(&gui::AppController::runAnalyse);
        runAndWait(&gui::AppController::runCompile);
        runAndWait(&gui::AppController::runExport);
        // A second, incremental build so the screenshots show build-system state.
        runAndWait(&gui::AppController::runUpdateBuild);
        runAndWait(&gui::AppController::runCheck);
    }
    // The summary card a finished task shows would cover every screenshot: saved once, then hidden.
    if (auto* toast = window.findChild<QFrame*>("Toast")) {
        if (!toast->isHidden())
            window.grab().save(outDir.filePath("19-task-summary.png"));
        toast->hide();
    }

    const QStringList pages = {"Dashboard", "Changes", "Plugins", "Conflicts", "Assets", "Dependencies",
                               "Compilation", "Validation", "Reports", "Settings", "Advanced Users Auto-Merger",
                               "Diagnostics"};
    for (int i = 0; i < pages.size(); ++i) {
        window.showPage(pages[i]);
        // Select the first row of the main table so detail panes are populated.
        QEventLoop settle;
        QTimer::singleShot(300, &settle, &QEventLoop::quit);
        settle.exec();
        for (auto* view : window.findChildren<QAbstractItemView*>()) {
            if (view->isVisible() && view->model() && view->model()->rowCount() > 0 && !qobject_cast<QListWidget*>(view)) {
                int row = 0;
                for (int r = 0; r < view->model()->rowCount(); ++r)
                    if (view->model()->index(r, 0).data().toString().endsWith(".dds")) {
                        row = r; // prefer a texture so the preview is shown
                        break;
                    }
                view->setCurrentIndex(view->model()->index(row, 0));
                break;
            }
        }
        QTimer::singleShot(300, &settle, &QEventLoop::quit);
        settle.exec();
        window.grab().save(outDir.filePath(QString("%1-%2.png").arg(i + 1, 2, 10, QChar('0')).arg(pages[i].toLower())));
        if (pages[i] == "Compilation") // every option, top to bottom
            for (auto* area : window.findChildren<QScrollArea*>())
                if (area->isVisible() && area->widget() && area->widget()->findChild<gui::PluginSelection*>()) {
                    auto* w = area->widget();
                    w->resize(area->viewport()->width(), w->sizeHint().height());
                    w->grab().save(outDir.filePath("07b-compilation-options.png"));
                }
        if (pages[i] == "Compilation") // the Output Details tab, a generated record selected and traced
            if (auto* tabs = window.findChild<QTabWidget*>("CompilationTabs")) {
                tabs->setCurrentIndex(1);
                QEventLoop wait;
                QTimer::singleShot(300, &wait, &QEventLoop::quit);
                wait.exec();
                window.grab().save(outDir.filePath("07d-compilation-output-details.png"));
                tabs->setCurrentIndex(0);
            }
        if (pages[i] == "Compilation") // the Ready to Test? dialog
            for (auto* b : window.findChildren<QPushButton*>())
                if (b->isVisible() && b->text() == "Ready to Test?") {
                    QTimer::singleShot(300, [&outDir] {
                        if (auto* d = QApplication::activeModalWidget()) {
                            d->grab().save(outDir.filePath("07c-ready-to-test.png"));
                            if (auto* dlg = qobject_cast<QDialog*>(d))
                                dlg->accept();
                        }
                    });
                    b->click();
                    break;
                }
    }

    // Record types that block compilation, with the plugins the first one holds back.
    window.showPage("Plugins");
    for (auto* b : window.findChildren<QPushButton*>())
        if (b->isVisible() && b->text() == "Blocking Types") {
            b->click();
            for (auto* view : window.findChildren<QTableView*>())
                if (view->isVisible() && view->model() && view->model()->rowCount() > 0) {
                    view->setCurrentIndex(view->model()->index(0, 0));
                    break;
                }
            QEventLoop settle;
            QTimer::singleShot(300, &settle, &QEventLoop::quit);
            settle.exec();
            window.grab().save(outDir.filePath("13-blocking-types.png"));
            break;
        }

    // Redundant plugins, the first one selected.
    for (auto* b : window.findChildren<QPushButton*>())
        if (b->isVisible() && b->text() == "Redundant") {
            b->click();
            window.grab().save(outDir.filePath("13b-redundant-plugins.png"));
            for (auto* view : window.findChildren<QTableView*>())
                if (view->isVisible() && view->model() && view->model()->rowCount() > 0) {
                    view->setCurrentIndex(view->model()->index(0, 0));
                    break;
                }
            window.grab().save(outDir.filePath("13c-redundant-plugin.png"));
            break;
        }

    // Record dependency graph with the details panel.
    window.showPage("Dependencies");
    for (auto* tabs : window.findChildren<QTabWidget*>()) {
        if (!tabs->isVisible() || tabs->count() < 2 || tabs->tabText(1) != "Records")
            continue;
        tabs->setCurrentIndex(1);
        for (auto* edit : window.findChildren<QLineEdit*>())
            if (edit->isVisible() && edit->placeholderText().startsWith("Editor ID or load-order")) {
                edit->setText(args.isSet("record") ? args.value("record") : QStringLiteral("Crate"));
                QMetaObject::invokeMethod(edit, "returnPressed");
                break;
            }
        QEventLoop settle;
        QTimer::singleShot(300, &settle, &QEventLoop::quit);
        settle.exec();
        window.grab().save(outDir.filePath("15-record-details.png"));
        break;
    }

    // Cleaning report with the first finding selected.
    window.showPage("Dependencies");
    for (auto* tabs : window.findChildren<QTabWidget*>()) {
        if (!tabs->isVisible() || tabs->count() < 4 || !tabs->tabText(3).startsWith("Cleaning"))
            continue;
        tabs->setCurrentIndex(3);
        QEventLoop settle;
        QTimer::singleShot(300, &settle, &QEventLoop::quit);
        settle.exec();
        for (auto* view : tabs->currentWidget()->findChildren<QTableView*>())
            if (view->model() && view->model()->rowCount() > 0) {
                view->setCurrentIndex(view->model()->index(0, 0));
                break;
            }
        QEventLoop settle2;
        QTimer::singleShot(300, &settle2, &QEventLoop::quit);
        settle2.exec();
        window.grab().save(outDir.filePath("16-cleaning.png"));
        break;
    }

    // The Plugins page's text export.
    for (auto* page : window.findChildren<gui::PluginsPage*>()) {
        QFile f(outDir.filePath("plugin-report.txt"));
        if (f.open(QIODevice::WriteOnly | QIODevice::Text))
            f.write(page->exportText().toUtf8());
    }

    // Record definition check, filtered to its findings.
    {
        QEventLoop loop;
        auto c = QObject::connect(&controller, &gui::AppController::taskFinished, &loop, [&] { loop.quit(); });
        controller.runDefinitionCheck();
        loop.exec();
        QObject::disconnect(c);
        window.showPage("Validation");
        for (auto* b : window.findChildren<QPushButton*>())
            if (b->isVisible() && b->text() == "Definitions") {
                b->click();
                break;
            }
        QEventLoop settle;
        QTimer::singleShot(300, &settle, &QEventLoop::quit);
        settle.exec();
        window.grab().save(outDir.filePath("14-definition-check.png"));
    }

    // Traceability: a compiled weapon traced back to its sources and original assets.
    window.showPage("Compilation");
    if (auto* tabs = window.findChild<QTabWidget*>("CompilationTabs"))
        tabs->setCurrentIndex(1); // Output Details
    for (auto* tabs : window.findChildren<QTabWidget*>()) {
        if (!tabs->isVisible() || tabs->count() < 4 || tabs->tabText(1) != "Generated Records")
            continue;
        tabs->setCurrentIndex(1);
        auto* view = qobject_cast<QAbstractItemView*>(tabs->currentWidget());
        if (!view || !view->model())
            break;
        // The records are grouped by output plugin.
        if (auto* tree = qobject_cast<QTreeView*>(view)) {
            const auto group = view->model()->index(0, 0);
            tree->expand(group);
            for (int r = 0; r < view->model()->rowCount(group); ++r)
                if (view->model()->index(r, 1, group).data().toString() == "WEAP" &&
                    view->model()->index(r, 3, group).data().toString() == "New") {
                    view->setCurrentIndex(view->model()->index(r, 0, group));
                    break;
                }
        }
        QEventLoop settle;
        QTimer::singleShot(300, &settle, &QEventLoop::quit);
        settle.exec();
        window.grab().save(outDir.filePath("11-traceability.png"));
        break;
    }
    return 0;
}

int runApp(gui::Application& app);

} // namespace

int main(int argc, char** argv)
{
    gui::Application app(argc, argv);
    try {
        return runApp(app);
    } catch (const std::exception& e) {
        // Starting up failed (a folder that cannot be read, the settings, ...): say so instead of closing.
        spdlog::error("Could not start: {}", e.what());
        QMessageBox::critical(nullptr, "Fallout 4 Multiplexer Renewed",
                              "The app could not start:\n\n" + QString::fromUtf8(e.what()) +
                                  "\n\nIts log is in " +
                                  gui::toQString(fo4mx::platform::applicationDataDir() / "logs") + ".");
        return 1;
    }
}

namespace {

int runApp(gui::Application& app)
{
    QApplication::setOrganizationName("Romewolf");
    QApplication::setApplicationName("Fallout4MultiplexerRenewed");
    QApplication::setApplicationDisplayName("Fallout 4 Multiplexer Renewed");
    QApplication::setApplicationVersion(FO4MX_VERSION);

    QCommandLineParser args;
    args.addHelpOption();
    args.addVersionOption();
    for (const char* opt : {"screenshots", "game", "mo2", "plugins", "ini-dir", "db", "out", "record", "archive-loader-dll"})
        args.addOption(QCommandLineOption(opt, QString("Developer screenshot mode: %1").arg(opt), "value"));
    args.addOption(QCommandLineOption("check-only", "Developer screenshot mode: only check for changes"));
    args.addOption(QCommandLineOption("auto-merge", "Developer screenshot mode: turn the Auto-Merger on"));
    args.process(app);

    fo4mx::log::init(fo4mx::platform::applicationDataDir() / "logs" / "multiplexer.log");
    gui::theme::apply(app);

    gui::AppController controller;
    // Results from a different build of the app are kept and checked against the install at start-up (only a
    // different results database layout clears them).
    if (!args.isSet("screenshots"))
        controller.clearResultsAfterUpgrade(QStringLiteral(FO4MX_VERSION " " __DATE__ " " __TIME__));
    if (!args.isSet("screenshots") && gui::SetupDialog::shouldShowAtStartup(&controller)) {
        gui::SetupDialog setup(&controller);
        if (setup.exec() != QDialog::Accepted)
            return 0;
    }
    gui::MainWindow window(&controller);
    if (!args.isSet("screenshots") && gui::fitToScreen(&window))
        window.showMaximized();
    else
        window.show();
    if (args.isSet("screenshots"))
        return runScreenshots(controller, window, args);
    if (const QString notice = controller.takeDatabaseNotice(); !notice.isEmpty())
        QMessageBox::warning(&window, "Results database", notice);
    QTimer::singleShot(400, &controller, &gui::AppController::checkOnStartup);
    return app.exec();
}

} // namespace
