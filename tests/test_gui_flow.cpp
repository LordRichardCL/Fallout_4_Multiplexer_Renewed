// GUI: whole flows through the real windows on a small install in a temporary folder: scan and analyse, switching
// redundant plugins off and back on, the test steps' own ticks from Export to Switch Back, Crash Search from the
// first list to the culprit, and what the support bundle holds. Every folder the app looks in is a temporary one.

#ifndef Q_MOC_RUN // moc cannot read the standard headers it brings in
#include "PipelineFixtures.hpp"
#endif

#include "AppController.hpp"
#include "Application.hpp"
#include "Format.hpp"
#include "MainWindow.hpp"
#include "TestSessionState.hpp"
#include "diagnostics/CrashBisect.hpp"
#include "engine/BuildHistory.hpp"
#include "engine/MovedCells.hpp"
#include "engine/SupportBundle.hpp"
#include "pages/CompilationPage.hpp"
#include "pages/DiagnosticsPage.hpp"
#include "pages/PluginsPage.hpp"
#include "util/Zip.hpp"
#include "widgets/Widgets.hpp"

#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QDialog>
#include <QElapsedTimer>
#include <QLabel>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QAction>
#include <QSettings>
#include <QSignalSpy>
#include <QTableWidget>
#include <QTemporaryDir>
#include <QTest>
#include <QThread>
#include <QTimer>

#include <functional>
#include <memory>

using namespace fo4mx::fixtures;

namespace {

// Answers modal windows while it lives: each new one goes to `step` once, and one that is still open 10 s later is
// closed, so a test that goes wrong fails instead of waiting.
class Answers {
public:
    explicit Answers(std::function<void(QWidget*)> step) : step_(std::move(step))
    {
        QObject::connect(&timer_, &QTimer::timeout, [this] {
            QWidget* w = QApplication::activeModalWidget();
            if (!w || !w->isVisible())
                return;
            // A window can reuse the address of the one before it: answered ones are marked.
            if (const auto key = "answered" + QByteArray::number(quintptr(this)); !w->property(key).toBool()) {
                w->setProperty(key, true);
                since_.start();
                // Not from this timer's own call: it could not see a window that `step` opens on top.
                QTimer::singleShot(0, w, [this, w] { step_(w); });
            } else if (since_.elapsed() > 10000) {
                stuck << w->windowTitle();
                w->close();
            }
        });
        timer_.start(20);
    }
    QStringList stuck;

private:
    std::function<void(QWidget*)> step_;
    QTimer timer_;
    QElapsedTimer since_;
};

QPushButton* button(QWidget* parent, const QString& text)
{
    for (auto* b : parent->findChildren<QPushButton*>())
        if (b->text().remove('&') == text)
            return b;
    return nullptr;
}

void press(QWidget* w, const QString& text)
{
    if (auto* b = button(w, text))
        b->click();
    else
        QFAIL(qPrintable("no button \"" + text + "\" in \"" + w->windowTitle() + "\""));
}

std::string readAll(const std::filesystem::path& file)
{
    std::ifstream in(file, std::ios::binary);
    return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

} // namespace

class GuiFlowTest : public QObject {
    Q_OBJECT

    std::filesystem::path root_;
    std::unique_ptr<gui::AppController> app_;
    std::unique_ptr<gui::MainWindow> window_;

    // Runs a task and waits for it; the text of any warning it opened is the failure.
    QString run(void (gui::AppController::*task)())
    {
        QString problem;
        Answers answers([&](QWidget* w) {
            if (auto* box = qobject_cast<QMessageBox*>(w))
                problem += box->text() + "\n";
            w->close();
        });
        QSignalSpy done(app_.get(), &gui::AppController::taskFinished);
        (app_.get()->*task)();
        if (done.isEmpty() && !done.wait(60000))
            return "the task did not finish. " + problem;
        QCoreApplication::processEvents();
        return done.last().at(1).toBool() ? QString() : done.last().at(2).toString() + problem;
    }

private slots:
    void initTestCase()
    {
        QCoreApplication::setOrganizationName("fo4mx-gui-tests");
        QCoreApplication::setApplicationName("flow");
        root_ = buildRedundantInstall("guiflow");
        writeBytes(root_ / "ini" / "Saves" / "Save1_Nora.fos", fakeSave({"Fallout4.esm", "Master.esm", "Copy.esp"}, {}));
        app_ = std::make_unique<gui::AppController>();
        const auto cfg = configFor(root_);
        app_->config().install = cfg.install;
        app_->config().exportOptions.outputDirectory = cfg.exportOptions.outputDirectory;
        app_->config().reportDirectory = cfg.reportDirectory;
        app_->config().databasePath = cfg.databasePath;
        app_->config().scan.threads = 2;
        app_->saveSettings();
        window_ = std::make_unique<gui::MainWindow>(app_.get());
        QCOMPARE(run(&gui::AppController::runScan), QString());
        QCOMPARE(run(&gui::AppController::runAnalyse), QString());
    }

    void cleanupTestCase()
    {
        window_.reset();
        app_.reset();
    }

    // Plugins → Redundant → Switch Off: one that another needs takes it along, the newest save is looked at and backed
    // up, plugins.txt changes only there, and Switch Back On puts it back byte for byte.
    void redundant_plugins_are_switched_off_and_back_on()
    {
        const auto file = root_ / "plugins.txt";
        const auto before = readAll(file);
        window_->showPage("Plugins");
        auto* page = window_->findChild<gui::PluginsPage*>();
        auto* off = page->findChild<QPushButton*>("switchOffRedundant");
        auto* on = page->findChild<QPushButton*>("switchBackOn");
        QVERIFY(off && on && off->isHidden() && on->isHidden()); // only with the Redundant list
        button(page, "Redundant")->click();
        QVERIFY(!off->isHidden() && on->isHidden());
        QCOMPARE(off->text(), QString("Switch Off… (4 can be)"));

        QStringList said;
        auto choose = [&](const std::function<void(QWidget*)>& tick) {
            return [&said, tick](QWidget* w) {
                if (auto* box = qobject_cast<QMessageBox*>(w)) {
                    said << box->text();
                    box->accept();
                } else if (w->objectName() == "switchPluginsDialog") {
                    tick(w);
                    w->findChild<QPushButton*>("switchPluginsGo")->click();
                }
            };
        };
        auto box = [](QWidget* w, const QString& name) {
            for (auto* c : w->findChildren<QCheckBox*>())
                if (c->text() == name)
                    return c;
            return static_cast<QCheckBox*>(nullptr);
        };
        QString note;
        bool together = false, released = false;
        {
            Answers answers(choose([&](QWidget* w) {
                box(w, "Copy.esp")->setChecked(true);
                together = box(w, "CopyPatch.esp")->isChecked(); // it needs Copy.esp
                box(w, "CopyPatch.esp")->setChecked(false);
                released = !box(w, "Copy.esp")->isChecked(); // kept on, so its master is too
                box(w, "Copy.esp")->setChecked(true);
                note = w->findChild<QLabel*>("switchPluginsNote")->text();
                if (const QString shots = qEnvironmentVariable("FO4MX_SHOTS"); !shots.isEmpty())
                    w->grab().save(shots + "/switch_off.png");
            }));
            off->click();
            QVERIFY(answers.stuck.isEmpty());
        }
        QVERIFY(together);
        QVERIFY(released);
        QVERIFY2(note.contains("2 ticked: frees 2 full and 0 light"), qPrintable(note));
        QVERIFY2(note.contains("made with Copy.esp"), qPrintable(note));
        QCOMPARE(said.size(), 1);
        QVERIFY2(said[0].startsWith("2 plugins switched off"), qPrintable(said[0]));
        QVERIFY2(said[0].contains("Backed up first: your 1 newest save, to"), qPrintable(said[0]));
        auto expected = before;
        for (const char* line : {"*Copy.esp\n", "*CopyPatch.esp\n"})
            expected.erase(expected.find(line), 1);
        QCOMPARE(QString::fromStdString(readAll(file)), QString::fromStdString(expected));
        QCOMPARE(app_->pluginsSwitchedOff().size(), 2);
        QVERIFY(app_->keepSwitchedOff().contains("Copy.esp")); // no later build reads it again
        QCOMPARE(off->text(), QString("Switch Off… (2 can be)"));
        QCOMPARE(on->text(), QString("Switch Back On… (2)"));

        // A scan with them off: they are gone from the list, and can still be switched back on.
        QCOMPARE(run(&gui::AppController::runScan), QString());
        QCOMPARE(run(&gui::AppController::runAnalyse), QString());
        QVERIFY(!off->isHidden() && !on->isHidden()); // hidden during a task, back after it
        for (const auto& r : app_->redundantPlugins())
            QVERIFY(app_->pipeline()->session().pluginName(r.plugin) != "Copy.esp");
        QCOMPARE(app_->pluginsSwitchedOff().size(), 2);
        said.clear();
        {
            Answers answers(choose([](QWidget* w) { press(w, "Select All"); }));
            on->click();
            QVERIFY(answers.stuck.isEmpty());
        }
        QCOMPARE(said.size(), 1);
        QVERIFY2(said[0].startsWith("2 plugins switched back on"), qPrintable(said[0]));
        QCOMPARE(QString::fromStdString(readAll(file)), QString::fromStdString(before));
        QVERIFY(app_->pluginsSwitchedOff().isEmpty());
        QVERIFY(app_->keepSwitchedOff().isEmpty());

        // Switched on again elsewhere (a mod manager): the next scan forgets it, and nothing holds it back.
        QString message;
        QVERIFY2(app_->switchPluginsOff({"Loses.esp"}, &message), qPrintable(message));
        writeFile(file, before);
        QCOMPARE(run(&gui::AppController::runScan), QString());
        QVERIFY(app_->keepSwitchedOff().isEmpty());
        QCOMPARE(run(&gui::AppController::runAnalyse), QString());
    }

    // The test steps tick themselves: Export, Ready to Test?, Apply, the game played and closed, the summary read,
    // Switch Back.
    void test_steps_tick_themselves()
    {
        QSettings().remove("testSession");
        const auto file = root_ / "plugins.txt";
        const auto before = readAll(file);
        auto* comp = window_->findChild<gui::CompilationPage*>();
        auto* diag = window_->findChild<gui::DiagnosticsPage*>();
        window_->showPage("Compilation");
        QCOMPARE(run(&gui::AppController::runCompile), QString());
        QCOMPARE(run(&gui::AppController::runExport), QString());
        // Installed as a mod manager would: the package's Data into the game's.
        const auto src = app_->pipeline()->applySource();
        QVERIFY(src);
        std::filesystem::copy(src.exported->directory, root_ / "Game" / "Data",
                              std::filesystem::copy_options::recursive | std::filesystem::copy_options::overwrite_existing);

        QStringList said;
        Answers answers([&](QWidget* w) {
            if (auto* box = qobject_cast<QMessageBox*>(w)) {
                said << box->text();
                if (auto* yes = box->button(QMessageBox::Yes))
                    yes->click();
                else
                    box->accept();
            } else if (w->windowTitle() == "Apply to Game") {
                press(w, button(w, "Apply") ? "Apply" : "Apply Anyway");
            } else if (w->objectName() == "movedCellsDialog") {
                return; // its own steps
            } else {
                w->close(); // the summary, read
            }
        });
        QCOMPARE(button(comp, "Ready to Test?")->objectName(), QString("Primary")); // what comes next stands out
        QVERIFY(button(comp, "Compile")->objectName() != "Primary");
        button(comp, "Ready to Test?")->click();
        QCOMPARE(button(comp, "Apply to Game…")->objectName(), QString("Primary"));
        QVERIFY2(gui::test_session::done("ready"), qPrintable(said.join("\n")));
        QVERIFY(!gui::test_session::done("apply"));
        button(comp, "Apply to Game…")->click();
        QVERIFY2(gui::test_session::done("apply"), qPrintable(said.join("\n")));
        QVERIFY(readAll(file) != before);
        QVERIFY(app_->canSwitchBack());

        // The game runs, and has been closed for 30 s.
        QVERIFY(!diag->followGame(true, 1000));
        QVERIFY(!diag->followGame(false, 2000));
        QVERIFY(!diag->followGame(false, 31000)); // 29 s: its logs may still be written
        QVERIFY(!gui::test_session::done("play"));
        QVERIFY(diag->followGame(false, 32000)); // offered, and read
        QVERIFY(gui::test_session::done("play"));
        QVERIFY(gui::test_session::done("summary"));
        QVERIFY(!diag->followGame(false, 99000)); // once a session

        // The bundle says where the steps are.
        const auto in = diag->supportBundleInputs();
        std::string steps;
        for (const auto& [name, text] : in.readings)
            if (name == "test steps.txt")
                steps = text;
        QVERIFY2(steps.find("[ ] ") != std::string::npos && steps.find("[x] ") != std::string::npos, steps.c_str());
        size_t ticked = 0;
        for (size_t at = 0; (at = steps.find("[x] ", at)) != std::string::npos; ++at)
            ++ticked;
        QCOMPARE(ticked, size_t(5)); // all but the decision

        // A build that moved cells: the list, a note for each, both kept and in the bundle.
        auto* cells = comp->findChild<QAction*>("movedCells");
        QVERIFY(cells && !cells->isVisible());
        fo4mx::MovedCell big{"BigHall", "ModN.esp", "Dummy_Plugin_01.esp", "000F2A", 412, true, {"Commonwealth -3,12"}};
        fo4mx::MovedCell nameless{"", "ModN.esp", "Dummy_Plugin_01.esp", "000F2B", 3, false, {}};
        const auto listFile = src.exported->directory / fo4mx::kMovedCellsFile;
        writeFile(listFile, fo4mx::movedCellsTable({big, nameless}));
        QString copied, progress;
        bool noCommand = false;
        {
            Answers walk([&](QWidget* w) {
                press(w, "Copy Command");
                copied = QApplication::clipboard()->text();
                if (const QString shots = qEnvironmentVariable("FO4MX_SHOTS"); !shots.isEmpty())
                    w->grab().save(shots + "/moved_cells.png");
                press(w, "Looked Right"); // and on to the next
                noCommand = !button(w, "Copy Command")->isEnabled();
                press(w, "Had a Problem");
                progress = w->findChild<QLabel*>("movedCellsProgress")->text();
                w->close();
            });
            cells->trigger();
            QVERIFY(walk.stuck.isEmpty());
        }
        QCOMPARE(copied, QString("coc BigHall"));
        QVERIFY(noCommand);
        QVERIFY2(progress.startsWith("2 of 2 visited, 1 with a problem"), qPrintable(progress));
        std::string moved;
        for (const auto& [name, text] : diag->supportBundleInputs().readings)
            if (name == "moved cells.txt")
                moved = text;
        QVERIFY2(moved.find("[looked right] coc BigHall") != std::string::npos, moved.c_str());
        QVERIFY2(moved.find("[HAD A PROBLEM] (no name) 000F2B") != std::string::npos, moved.c_str());
        std::filesystem::remove(listFile);

        // A newer build: this one's Apply can still be switched back, but says nothing about the new one.
        QVERIFY(app_->appliedTestBuild());
        const auto historyFile = fo4mx::Pipeline::buildHistoryFile(app_->config());
        const auto history = readAll(historyFile);
        fo4mx::BuildHistoryEntry newer;
        newer.time = std::time(nullptr) + 60;
        newer.outcome = "exported";
        fo4mx::build_history::append(historyFile, newer);
        const auto testing = QSettings().value("testSession/build");
        app_->syncTestBuild();
        QVERIFY(app_->canSwitchBack());
        QVERIFY(!app_->appliedTestBuild());
        QVERIFY(!gui::test_session::facts(app_->appliedTestBuild()).applied);
        QVERIFY(!gui::test_session::done("ready"));
        comp->refresh();
        QCOMPARE(button(comp, "Ready to Test?")->objectName(), QString("Primary"));
        writeFile(historyFile, history);
        QSettings().setValue("testSession/build", testing);

        button(comp, "Switch Back…")->click();
        QVERIFY2(!app_->canSwitchBack(), qPrintable(said.join("\n")));
        QCOMPARE(QString::fromStdString(readAll(file)), QString::fromStdString(before));
        QVERIFY(gui::test_session::done("decide"));
        QVERIFY(!gui::test_session::done("kept"));
        QVERIFY(answers.stuck.isEmpty());
        QSettings().remove("testSession");
    }

    // Crash Search through its window: five suspects, the culprit found by answering for each session, the search
    // kept when the window is closed, and in the support bundle while it runs.
    void crash_search_finds_the_culprit()
    {
        namespace dg = fo4mx::diagnostics;
        const auto file = dg::defaultCrashBisectFile();
        QVERIFY(!std::filesystem::exists(file));
        const std::string culprit = "Wins.esp";
        auto* diag = window_->findChild<gui::DiagnosticsPage*>();
        auto* open = diag->findChild<QPushButton*>("crashSearch");
        QVERIFY(open);
        QString few, text;
        bool started = false;
        {
            Answers answers([&](QWidget* w) {
                if (auto* box = qobject_cast<QMessageBox*>(w)) { // one plugin is nothing to search
                    few = box->text();
                    box->accept();
                    return;
                }
                auto* list = w->findChild<QPlainTextEdit*>("crashSearchText");
                list->setPlainText("# suspects\nWins.esp\n");
                press(w, "Start Search");
                list->setPlainText("Loses.esp\nWithIni.esp\nWins.esp\n\nBehind.esp\nwins.esp\nCopy.esp\n");
                press(w, "Start Search");
                started = list->isReadOnly() && button(w, "Start Search")->isHidden();
                press(w, "Close");
            });
            open->click();
            QVERIFY(answers.stuck.isEmpty());
        }
        QVERIFY2(few.contains("at least two"), qPrintable(few));
        QVERIFY(started);
        QCOMPARE(dg::readCrashBisect(file).candidates.size(), size_t(5)); // listed twice counts once
        bool inBundle = false;
        for (const auto& [name, reading] : diag->supportBundleInputs().readings)
            inBundle |= name == "crash search.txt" && reading.find("Wins.esp") != std::string::npos;
        QVERIFY(inBundle);

        int sessions = 0;
        {
            Answers answers([&](QWidget* w) {
                for (; sessions < 10 && !button(w, "It Crashed")->isHidden(); ++sessions) {
                    // It crashes while the culprit is on: not among the ones to switch off this time.
                    press(w, "Copy List");
                    const bool on = !QApplication::clipboard()->text().split('\n').contains(QString::fromStdString(culprit));
                    press(w, on ? "It Crashed" : "No Crash");
                }
                text = w->findChild<QPlainTextEdit*>("crashSearchText")->toPlainText();
                press(w, "Finish");
                press(w, "Close");
            });
            open->click();
            QVERIFY(answers.stuck.isEmpty());
        }
        QVERIFY2(sessions >= 2 && sessions <= 4, qPrintable(QString::number(sessions)));
        QVERIFY2(text.contains("Wins.esp"), qPrintable(text));
        QVERIFY(!dg::readCrashBisect(file).active());
    }

    // An exception from a click is shown and the app goes on; more of them do not pile up windows.
    void unexpected_error_is_shown_and_the_app_goes_on()
    {
        QPushButton broken;
        connect(&broken, &QPushButton::clicked, &broken, [] { throw std::runtime_error("the drive is not ready"); });
        QString text;
        {
            Answers answers([&](QWidget* w) {
                if (auto* box = qobject_cast<QMessageBox*>(w)) {
                    text += box->text();
                    box->close();
                }
            });
            broken.show();
            // As a user's click arrives: through the event loop.
            const auto click = [&] {
                const QPointF at = broken.rect().center();
                for (const auto type : {QEvent::MouseButtonPress, QEvent::MouseButtonRelease})
                    QCoreApplication::postEvent(&broken, new QMouseEvent(type, at, broken.mapToGlobal(at), Qt::LeftButton,
                                                                         type == QEvent::MouseButtonPress ? Qt::LeftButton : Qt::NoButton,
                                                                         Qt::NoModifier));
            };
            click();
            click();
            QTRY_VERIFY(!text.isEmpty());
            QTest::qWait(100);
            QVERIFY(answers.stuck.isEmpty());
        }
        QCOMPARE(text.count("the drive is not ready"), 1);
        QVERIFY(text.contains("Support Bundle"));
        QVERIFY(window_->isEnabled());
    }

    // The same on another thread is only logged: windows belong to the main thread.
    void unexpected_error_on_another_thread_shows_no_window()
    {
        struct Thrower : QObject {
            bool event(QEvent*) override { throw std::runtime_error("from a worker"); }
        };
        std::unique_ptr<QThread> worker(QThread::create([] {
            Thrower t;
            QEvent e(QEvent::User);
            QCoreApplication::sendEvent(&t, &e);
        }));
        worker->start();
        QVERIFY(worker->wait(10000));
        for (auto* w : QApplication::topLevelWidgets())
            QVERIFY(w->objectName() != "unexpectedError");
    }

    // The support bundle written from what the app collected: a sound zip with the readings by name.
    void support_bundle_is_written()
    {
        const auto in = window_->findChild<gui::DiagnosticsPage*>()->supportBundleInputs();
        const auto zip = root_ / "bundle.zip";
        const auto r = fo4mx::writeSupportBundle(in, zip);
        const auto check = fo4mx::verifyZip(zip);
        QVERIFY2(check.ok(), check.problems.empty() ? "" : check.problems[0].c_str());
        QCOMPARE(check.entries, r.included.size());
        for (const char* wanted : {"test steps.txt", "last session.txt", "build history.txt", "recommendations.txt",
                                   "save check.txt", "plugins.txt"})
            QVERIFY2(std::any_of(r.included.begin(), r.included.end(),
                                 [&](const std::string& f) { return f.find(wanted) != std::string::npos; }),
                     wanted);
        for (const auto& f : r.included) // never a mod's file
            QVERIFY2(!f.ends_with(".esp") && !f.ends_with(".esm") && !f.ends_with(".ba2"), f.c_str());
    }

    // Vortex, from export to switched over: Apply to Game puts the zip into the downloads folder and says how to
    // install it; pressed again it does not copy it twice; once installed only the switch over is left.
    void vortex_apply_copies_the_zip_then_says_to_install_it()
    {
        const auto downloads = root_ / "Vortex" / "downloads" / "fallout4";
        std::filesystem::create_directories(downloads);
        // An earlier test installed a build: not installed here.
        std::filesystem::remove(root_ / "Game" / "Data" / "Dummy_Plugin_01.esp");
        app_->config().install.kind = fo4mx::InstallKind::Vortex;
        app_->config().install.vortexDownloads = downloads;
        QCOMPARE(run(&gui::AppController::runScan), QString());
        QCOMPARE(run(&gui::AppController::runAnalyse), QString());
        QCOMPARE(run(&gui::AppController::runCompile), QString());
        QCOMPARE(run(&gui::AppController::runExport), QString());
        window_->showPage("Compilation");
        auto* apply = button(window_.get(), "Apply to Game…");
        QVERIFY(apply && apply->isEnabled());

        struct Seen {
            bool copy = false, go = false;
            QString text, steps, said;
        };
        const auto press = [&](bool accept) {
            Seen seen;
            Answers answers([&](QWidget* w) {
                if (auto* box = qobject_cast<QMessageBox*>(w)) {
                    seen.said += box->text();
                    box->accept();
                    return;
                }
                if (const QString shots = qEnvironmentVariable("FO4MX_SHOTS"); !shots.isEmpty())
                    w->grab().save(shots + (accept ? "/apply_copy.png" : "/apply_again.png"));
                for (auto* l : w->findChildren<QLabel*>())
                    seen.text += l->text() + "\n";
                if (auto* steps = w->findChild<QLabel*>("installSteps"))
                    seen.steps = steps->text();
                auto* copy = w->findChild<QCheckBox*>("copyZip");
                seen.copy = copy && copy->isChecked();
                auto* go = button(w, "Apply");
                seen.go = go && go->isEnabled();
                if (accept && seen.go)
                    go->click();
                else
                    w->close();
            });
            apply->click();
            seen.text += answers.stuck.join(" ");
            return seen;
        };
        // 1. Copied, and what to do next, in order.
        auto seen = press(true);
        QVERIFY2(seen.copy && seen.go, qPrintable(seen.text));
        QVERIFY2(seen.steps.contains("1. In Vortex, open the Downloads page and install Multiplexer Output.zip"),
                 qPrintable(seen.steps));
        QVERIFY(std::filesystem::exists(downloads / "Multiplexer Output.zip"));
        for (const char* part : {"not switched over yet", "1. In Vortex, open the Downloads page", "Deploy",
                                 "4. Close Vortex and press Apply to Game again"})
            QVERIFY2(seen.said.contains(part), qPrintable(seen.said));
        // 2. Not installed yet: nothing to copy again and nothing to apply, only the steps.
        seen = press(false);
        QVERIFY2(!seen.copy && !seen.go && seen.text.contains("already there"), qPrintable(seen.text));
        QVERIFY(!seen.steps.isEmpty());
        // 3. Installed and deployed: only the load order is left.
        const auto& exported = app_->pipeline()->exportResult();
        QVERIFY(exported);
        std::filesystem::copy(exported->directory, app_->pipeline()->session().install.dataPath,
                              std::filesystem::copy_options::recursive | std::filesystem::copy_options::overwrite_existing);
        seen = press(false);
        QVERIFY2(!seen.copy && seen.go && seen.steps.isEmpty() && seen.text.contains("Installed:"), qPrintable(seen.text));
    }
};

int main(int argc, char** argv)
{
    // Before anything reads them: the user's folders, all inside a temporary one.
    QTemporaryDir home;
    for (const char* v : {"HOME", "LOCALAPPDATA", "APPDATA"})
        qputenv(v, home.path().toUtf8());
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, home.path());
    gui::Application app(argc, argv);
    GuiFlowTest test;
    return QTest::qExec(&test, argc, argv);
}

#include "test_gui_flow.moc"
