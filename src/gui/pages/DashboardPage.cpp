#include "pages/DashboardPage.hpp"
#include "TestSessionState.hpp"
#include "diagnostics/CrashBisect.hpp"

#include "Format.hpp"
#include "Theme.hpp"
#include "widgets/FlowLayout.hpp"
#include "widgets/ScanDialog.hpp"
#include "widgets/BuildsDialog.hpp"
#include "widgets/Widgets.hpp"

#include <QDateTime>
#include <QDesktopServices>
#include <QUrl>
#include <QDialog>
#include <QDialogButtonBox>
#include <QTextBrowser>
#include <QGridLayout>
#include <QLabel>
#include <QScrollArea>
#include <QSqlQuery>
#include <QStyle>
#include <QVBoxLayout>

namespace gui {

static void showRecommendations(const std::vector<fo4mx::Recommendation>& list, QWidget* parent);

namespace {

QString when(qint64 secs)
{
    if (secs <= 0)
        return "never";
    const auto t = QDateTime::fromSecsSinceEpoch(secs);
    const auto now = QDateTime::currentDateTime();
    if (t.date() == now.date())
        return "today at " + t.toString("HH:mm");
    if (t.date() == now.date().addDays(-1))
        return "yesterday at " + t.toString("HH:mm");
    return t.toString("d MMM yyyy HH:mm");
}

QFrame* card()
{
    auto* f = new QFrame;
    f->setObjectName("Card");
    return f;
}

} // namespace

DashboardPage::DashboardPage(AppController* app, QWidget* parent) : Page(app, parent)
{
    auto* outer = new QVBoxLayout(this);
    outer->setContentsMargins(0, 0, 0, 0);
    auto* scroll = new QScrollArea(this);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    outer->addWidget(scroll);
    auto* body = new QWidget;
    scroll->setWidget(body);
    auto* l = new QVBoxLayout(body);
    l->setContentsMargins(28, 22, 28, 22);
    l->setSpacing(14);

    // Header. The actions are the steps below (click one) and the button in the status card: one place each.
    auto* header = makePageHeader("Dashboard", "");
    subtitle_ = header->findChild<QLabel*>("PageSubtitle");
    l->addWidget(header);

    // Status card: where the build stands, and the one thing to do next.
    auto* hero = new QFrame;
    hero->setObjectName("Hero");
    auto* hh = new QHBoxLayout(hero);
    hh->setContentsMargins(22, 18, 22, 18);
    hh->setSpacing(18);
    heroIcon_ = new QLabel;
    heroIcon_->setFixedSize(54, 54);
    heroIcon_->setAlignment(Qt::AlignCenter);
    hh->addWidget(heroIcon_);
    auto* ht = new QVBoxLayout;
    ht->setSpacing(3);
    heroTitle_ = new QLabel;
    heroTitle_->setObjectName("HeroTitle");
    heroDetail_ = new QLabel;
    heroDetail_->setObjectName("PageSubtitle");
    heroDetail_->setWordWrap(true);
    ht->addWidget(heroTitle_);
    ht->addWidget(heroDetail_);
    hh->addLayout(ht, 1);
    review_ = makeButton("Review Changes");
    checkNow_ = makeButton("Pre-Check");
    checkNow_->setIcon(lineIcon("refresh", theme::kText, 15));
    rebuild_ = makeButton("Update Build", "Big");
    fullRebuild_ = makeButton("Full Rebuild");
    updateApply_ = makeButton("Update and Apply");
    rebuild_->setIcon(lineIcon("compile", QColor(0xea, 0xff, 0xf2), 17));
    scanBig_ = makeButton("Scan my mods", "Big");
    scanBig_->setIcon(lineIcon("scan", QColor(0xea, 0xff, 0xf2), 17));
    // Under the text, the main one first, and on to a second line in a narrow window: beside it, five buttons made
    // the page wider than the window and cut the main one off.
    auto* actions = new QWidget;
    actions->setObjectName("heroActions");
    auto* row = new FlowLayout(actions, 10);
    for (auto* b : {scanBig_, rebuild_, updateApply_, review_, checkNow_, fullRebuild_})
        row->addWidget(b);
    ht->addSpacing(8);
    ht->addWidget(actions);
    updateApply_->setToolTip("An Update Build, then Apply to Game's review as soon as it finishes: one click for mods "
                             "added since the last build. It stops for the usual questions, and when the build stops.");
    connect(updateApply_, &QPushButton::clicked, app_, &AppController::updateAndApply);
    review_->setToolTip("See what changed in your mods since the last build");
    checkNow_->setToolTip("Check whether the installed mods still match the last build");
    rebuild_->setToolTip("Scan, analyse, compile and export again, reusing cached work and keeping your build's "
                         "FormIDs, so saves keep working. For mods added or updated since the last build.");
    fullRebuild_->setToolTip("Build everything again from scratch: no cached work, and FormIDs are assigned anew, so "
                             "saves made with the current build may not load. For a new playthrough, or when "
                             "something looks wrong.");
    connect(fullRebuild_, &QPushButton::clicked, app_, &AppController::fullRebuild);
    connect(review_, &QPushButton::clicked, this, [this] { emit navigate("Changes"); });
    connect(checkNow_, &QPushButton::clicked, app_, &AppController::runCheck);
    connect(rebuild_, &QPushButton::clicked, app_, &AppController::updateBuild);
    connect(scanBig_, &QPushButton::clicked, this, [this] { requestScan(); });
    for (auto* b : {checkNow_, fullRebuild_, updateApply_, rebuild_, scanBig_})
        connect(app_, &AppController::busyChanged, b, [b](bool busy) { b->setEnabled(!busy); });
    l->addWidget(hero);

    // The steps from scanning to playing.
    auto* jc = card();
    auto* jl = new QVBoxLayout(jc);
    jl->setContentsMargins(16, 16, 16, 10);
    journey_ = new JourneyView;
    journey_->setAccessibleName("Steps: click one to run it or open its page");
    jl->addWidget(journey_);
    connect(journey_, &JourneyView::stepActivated, this, [this](int i) {
        if (i < 0 || i >= stepKeys_.size() || app_->busy())
            return;
        const QString key = stepKeys_[i];
        if (key == "scan")
            requestScan();
        else if (key == "analyse")
            app_->runAnalyse();
        else if (key == "review")
            emit navigate("Conflicts");
        else if (key == "compile" || key == "install")
            emit navigate("Compilation");
        else if (key == "play")
            emit navigate("Diagnostics");
    });
    l->addWidget(jc);

    // Four headline numbers.
    auto* tiles = new QHBoxLayout;
    tiles->setSpacing(14);
    const struct {
        const char* key;
        const char* icon;
        QColor accent;
    } tileDefs[] = {{"plugins", "plugins", theme::kGreen},
                    {"outputs", "compile", theme::kBlue},
                    {"slots", "dashboard", theme::kBlue},
                    {"conflicts", "conflicts", theme::kYellow},
                    {"validation", "validation", theme::kGreen}};
    for (const auto& t : tileDefs) {
        auto* tile = new IconTile(t.icon, t.accent);
        tiles_[t.key] = tile;
        tiles->addWidget(tile, 1);
    }
    l->addLayout(tiles);

    // What needs the user, and the load order at a glance.
    auto* lower = new QHBoxLayout;
    lower->setSpacing(14);
    auto* attentionCard = card();
    auto* al = new QVBoxLayout(attentionCard);
    al->setContentsMargins(16, 14, 16, 12);
    al->setSpacing(4);
    auto* ah = new QHBoxLayout;
    auto* at = new QLabel("Needs your attention");
    at->setObjectName("SectionCardTitle");
    attentionCount_ = new QLabel;
    attentionCount_->setObjectName("Pill");
    attentionCount_->setStyleSheet("background:#2a2614; color:#f5c542;");
    ah->addWidget(at);
    ah->addWidget(attentionCount_);
    ah->addStretch();
    al->addLayout(ah);
    attention_ = new QVBoxLayout;
    attention_->setSpacing(0);
    al->addLayout(attention_);
    al->addStretch();
    lower->addWidget(attentionCard, 3);

    auto* orderCard = card();
    auto* ol = new QVBoxLayout(orderCard);
    ol->setContentsMargins(16, 14, 16, 12);
    ol->setSpacing(4);
    auto* ot = new QLabel("Your load order");
    ot->setObjectName("SectionCardTitle");
    ol->addWidget(ot);
    auto* el = new QLabel("HOW PLUGINS ARE HANDLED");
    el->setObjectName("CardLabel");
    ol->addWidget(el);
    eligibilityBar_ = new StackedBar;
    ol->addWidget(eligibilityBar_);
    auto* cl = new QLabel("CONFLICTS");
    cl->setObjectName("CardLabel");
    ol->addWidget(cl);
    conflictBar_ = new StackedBar;
    ol->addWidget(conflictBar_);
    ol->addStretch();
    totals_ = new QLabel;
    totals_->setObjectName("OptionDescription");
    totals_->setWordWrap(true);
    ol->addWidget(totals_);
    lower->addWidget(orderCard, 2);
    l->addLayout(lower);

    // Every number the earlier dashboard showed.
    allNumbers_ = new CollapsibleSection("records", "All numbers");
    auto* grid = new QGridLayout;
    grid->setSpacing(12);
    const QStringList names = {"Mods Installed", "Total Plugins", "ESM Count",       "ESP Count",
                               "ESL Count",      "Archive Count", "Loose File Count", "Records",
                               "Conflicts",      "Asset Conflicts", "Eligible Plugins", "Output Plugins"};
    for (int i = 0; i < names.size(); ++i) {
        auto* c = new StatCard(names[i]);
        cards_[names[i]] = c;
        grid->addWidget(c, i / 4, i % 4);
    }
    cards_["Conflicts"]->setAccent(theme::kYellow);
    cards_["Output Plugins"]->setAccent(theme::kBlue);
    allNumbers_->body()->addLayout(grid);
    l->addWidget(allNumbers_);
    l->addStretch();
}

// Patch choices waiting: from the analysis in memory, or (after the app reopened) the review state it saved.
qint64 DashboardPage::pendingChoices()
{
    if (const auto* plan = app_->pipeline() ? app_->pipeline()->patchPlan() : nullptr)
        return qint64(plan->pending);
    return scalar("SELECT COUNT(*) FROM ConflictReview WHERE state = 'waiting'").toLongLong();
}

void DashboardPage::fillHero(bool have)
{
    const QString status = meta("build_status");
    QString title, detail, icon = "check";
    QColor color = theme::kGreen;
    if (!have) {
        title = "Let's get started";
        detail = "Set up your installation in Settings, then scan your mods.";
        icon = "scan";
        color = theme::kMuted;
    } else if (status.isEmpty() || status == "Not Built") {
        title = "Ready to compile";
        detail = "Your mods are scanned. Compile and export to create the first build.";
        icon = "compile";
        color = theme::kBlue;
    } else if (status == "Up To Date") {
        title = "Your game is up to date";
        detail = QString("Last build %1 · checked %2 · nothing has changed since")
                     .arg(when(meta("build_reference").toLongLong()), when(meta("build_checked").toLongLong()));
        // Patch choices still waiting do not make the build out of date, but are worth saying here too.
        if (const qint64 pending = pendingChoices())
            detail += tidyPlurals(QString(" · %1 patch choice(s) waiting (Review)").arg(formatCount(pending)));
    } else if (status == "Changes Detected") {
        title = "Some files changed";
        detail = QString("Assets changed since the build %1. The compiled records are still valid.")
                     .arg(when(meta("build_reference").toLongLong()));
        icon = "warning";
        color = theme::kYellow;
    } else {
        title = "Your mods changed: Update Build needed";
        const QString why = meta("changes_reasons").split('\n').mid(0, 2).join("; ");
        detail = QString("The build from %1 no longer matches your mods.%2")
                     .arg(when(meta("build_reference").toLongLong()), why.isEmpty() ? QString() : " " + why);
        icon = "warning";
        color = theme::kRed;
    }
    heroIcon_->setPixmap(linePixmap(icon, color, 26));
    heroIcon_->setStyleSheet(QString("border: 2px solid %1; border-radius: 27px; background: #102018;").arg(color.name()));
    heroTitle_->setText(title);
    heroTitle_->setStyleSheet(QString("color:%1;").arg(color.name()));
    if (const auto saves = meta("changes_save_warnings").split('\n', Qt::SkipEmptyParts); !saves.isEmpty())
        detail += QString(" ⚠ %1 mod%2 compiled into the build you are playing with %3 removed or updated: your saves "
                          "may lose records (Mod Space Changes says which).")
                      .arg(saves.size())
                      .arg(saves.size() == 1 ? "" : "s")
                      .arg(saves.size() == 1 ? "was" : "were");
    heroDetail_->setText(detail);
    const bool built = have && !status.isEmpty() && status != "Not Built";
    scanBig_->setVisible(!have);
    rebuild_->setVisible(have);
    rebuild_->setText(built ? "Update Build" : "Compile");
    fullRebuild_->setVisible(built);
    updateApply_->setVisible(built && status != "Up To Date" && status != "Changes Detected");
    if (!built && have) {
        disconnect(rebuild_, nullptr, nullptr, nullptr);
        connect(rebuild_, &QPushButton::clicked, this, [this] { emit navigate("Compilation"); });
    } else if (built) {
        disconnect(rebuild_, nullptr, nullptr, nullptr);
        connect(rebuild_, &QPushButton::clicked, app_, &AppController::updateBuild);
    }
    checkNow_->setVisible(built);
    review_->setVisible(built && status != "Up To Date");
    // The highlighted button is the one the situation calls for: Update Build only when the mods changed (or
    // Compile before the first build); when the game is up to date, nothing needs doing.
    const bool urgent = !built || (status != "Up To Date" && status != "Changes Detected");
    rebuild_->setObjectName(urgent ? "Primary" : "");
    rebuild_->setText(!built ? "Compile" : urgent ? "Update Build" : "Update Build anyway");
    rebuild_->setIcon(lineIcon("compile", urgent ? QColor(0xea, 0xff, 0xf2) : theme::kText, urgent ? 17 : 15));
    rebuild_->style()->unpolish(rebuild_);
    rebuild_->style()->polish(rebuild_);
}

void DashboardPage::fillAttention(bool have)
{
    while (auto* item = attention_->takeAt(0)) {
        if (auto* w = item->widget())
            w->deleteLater();
        delete item;
    }
    int count = 0;
    auto add = [&](const QString& icon, const QColor& c, const QString& title, const QString& text,
                   const QString& button, const QString& page) {
        auto* b = makeButton(button);
        connect(b, &QPushButton::clicked, this, [this, page] { emit navigate(page); });
        attention_->addWidget(makeAttentionRow(icon, c, title, text, b));
        ++count;
    };
    if (!have) {
        attention_->addWidget(makeAttentionRow("info", theme::kBlue, "Nothing scanned yet",
                                               "Choose your game folder and mod manager in Settings, then press Scan.",
                                               nullptr));
        attentionCount_->hide();
        return;
    }
    // Results restored from an earlier session: whether they still describe the mods.
    {
        const auto* p = app_->pipeline();
        const bool inMemory = p && p->scanned();
        const auto* ws = p ? &p->workspace() : nullptr;
        const QString version = app_->resultsFromEarlierVersion()
                                    ? " They were made by an earlier version of the app; Scan to redo them with this one."
                                    : QString();
        if (!inMemory && ws && ws->checked && ws->hasScan) {
            auto* scan = makeButton("Scan");
            connect(scan, &QPushButton::clicked, this, [this] { requestScan(); });
            if (!ws->recordsCurrent) {
                QStringList what;
                for (size_t i = 0; i < ws->sinceScan.size() && what.size() < 3; ++i)
                    if (ws->sinceScan[i].category == "Plugin" || ws->sinceScan[i].category == "Load Order")
                        what << QString::fromStdString(ws->sinceScan[i].kind + " " + ws->sinceScan[i].name);
                attention_->addWidget(makeAttentionRow(
                    "changes", theme::kYellow,
                    QString("Your plugins changed since the scan of %1").arg(when(ws->scannedAt)),
                    QString("%1 change(s)%2. The plugin, conflict and dependency results shown are from before; Scan "
                            "to update them.")
                        .arg(ws->sinceScan.size())
                        .arg(what.isEmpty() ? QString() : " (" + what.join(", ") + ")"),
                    scan));
                ++count;
            } else if (!ws->assetsCurrent) {
                attention_->addWidget(makeAttentionRow(
                    "changes", theme::kYellow, QString("Files changed since the scan of %1").arg(when(ws->scannedAt)),
                    "Plugins and conflicts still hold; the asset results are from before. Scan to update them.", scan));
                ++count;
            } else if (ws->hasAnalysis && !ws->analysisCurrent) {
                auto* analyse = makeButton("Analyse");
                connect(analyse, &QPushButton::clicked, app_, &AppController::runAnalyse);
                attention_->addWidget(makeAttentionRow(
                    "changes", theme::kYellow, "The analysis is out of date",
                    QString("The scan of %1 still holds, but %2. Analyse again to update conflicts and dependencies.")
                        .arg(when(ws->scannedAt), QString::fromStdString(ws->analysisNote)),
                    analyse));
                ++count;
            } else {
                attention_->addWidget(makeAttentionRow(
                    "check", theme::kGreen, "Your earlier results are still valid",
                    QString("Restored the scan of %1%2: nothing they were made from has changed. Browse them as "
                            "they are.%3")
                        .arg(when(ws->scannedAt),
                             ws->hasAnalysis ? QString(" and the analysis of %1").arg(when(ws->analysedAt)) : QString(),
                             version),
                    nullptr));
            }
        } else if (!inMemory && (!ws || !ws->checked)) {
            attention_->addWidget(makeAttentionRow("info", theme::kBlue, "Earlier results restored",
                                                   "Checking whether your mods changed since they were made…" + version,
                                                   nullptr));
        }
    }
    const QString status = meta("build_status");
    if (status == "Requires Rebuild" || status == "Changes Detected")
        add("changes", theme::kYellow, "Your mods changed since the last build",
            status == "Requires Rebuild" ? "Run an Update Build so the game gets the same data again." : "Only assets changed.",
            "Review", "Changes");
    if (const qint64 pending = pendingChoices())
        add("conflicts", theme::kYellow, QString("%1 patch choice(s) are waiting").arg(formatCount(pending)),
            "Two mods changed the same thing differently. Pick which to keep.", "Review", "Conflicts");
    const int errors = meta("validation_pre-export_errors").toInt();
    if (errors > 0)
        add("block", theme::kRed, QString("%1 validation error(s)").arg(errors), "Export waits until they are fixed.",
            "Open", "Validation");
    const int keptOut = scalar("SELECT COUNT(*) FROM AutoMergePlugins WHERE status LIKE 'Kept out%'").toInt();
    if (keptOut > 0)
        add("block", theme::kRed, QString("%1 plugin(s) kept out of compiling").arg(formatCount(qint64(keptOut))),
            "Another file needs their name. They stay in your load order.", "See why", "Advanced Users Auto-Merger");
    {
        const QString after = meta("slots_full_after");
        const int fullNow = meta("slots_full_now").toInt();
        const int fullAfter = after.toInt();
        const int limitNow = fullLimit("slots_medium_now"), limitAfter = fullLimit("slots_medium_after");
        if (!after.isEmpty() && fullAfter > limitAfter)
            add("warning", theme::kRed, QString("Still %1 full plugins after the build").arg(fullAfter),
                QString("The game loads at most %1. See what keeps plugins in the load order.").arg(limitAfter),
                "Holding Back", "Plugins");
        else if (after.isEmpty() && fullNow > limitNow)
            add("warning", theme::kRed, QString("%1 full plugins: over the game's %2").arg(fullNow).arg(limitNow),
                "Compile to free slots; the game cannot load this load order as it is.", "Compile", "Compilation");
    }
    const int missing = scalar("SELECT COUNT(*) FROM Plugins WHERE active = 1 AND status = 'Missing Masters'").toInt();
    if (missing > 0)
        add("warning", theme::kRed, QString("%1 plugin(s) are missing masters").arg(missing),
            "The game cannot load them as they are.", "Open", "Plugins");
    const int largeRefs = scalar("SELECT COUNT(*) FROM ValidationResults WHERE category = 'Large References' AND "
                                 "severity = 'Warning'")
                              .toInt();
    if (largeRefs > 0)
        add("info", theme::kBlue, QString("%1 worldspace(s) left as they are").arg(largeRefs),
            "Large references could not be kept exactly. Check distant objects in game.", "Open", "Validation");
    // Older builds pile up (each holds its plugins, archives and reports): suggest keeping the newest few.
    if (!app_->busy()) {
        const int keep = app_->keepBuilds();
        const auto older = app_->olderBuilds(keep);
        if (!older.empty()) {
            quint64 bytes = 0;
            for (const auto& b : older)
                bytes += b.bytes;
            auto* manage = makeButton("Manage builds");
            connect(manage, &QPushButton::clicked, this, [this] {
                showBuildsDialog(app_, this);
                refresh();
            });
            attention_->addWidget(makeAttentionRow(
                "info", theme::kBlue,
                QString("You have %1 older build(s) using %2")
                    .arg(older.size())
                    .arg(formatBytes(bytes)),
                QString("Only the latest build is needed. We recommend deleting the older ones and keeping the newest "
                        "%1; you choose how many in Manage builds.")
                    .arg(keep),
                manage));
            ++count;
        }
    }
    // Rules applied to the scanned load order: masters in the wrong place, plugins that do nothing, patches
    // that overlap, large overwrites.
    if (const auto& recs = app_->recommendations(); !recs.empty()) {
        size_t serious = 0, fix = 0;
        for (const auto& r : recs) {
            serious += r.severity >= 2;
            fix += r.severity >= 3;
        }
        auto* show = makeButton("Show");
        show->setObjectName("showRecommendations");
        connect(show, &QPushButton::clicked, this, [this] { showRecommendations(app_->recommendations(), this); });
        const QString first = QString::fromStdString(recs.front().title);
        attention_->addWidget(makeAttentionRow(
            fix ? "warning" : serious ? "conflicts" : "info", fix ? theme::kRed : serious ? theme::kYellow : theme::kBlue,
            QString("%1 recommendation%2 for your load order").arg(recs.size()).arg(recs.size() == 1 ? "" : "s"),
            recs.size() == 1 ? first : QString("%1, and %2 more.").arg(first).arg(recs.size() - 1), show));
        count += serious ? 1 : 0;
    }
    if (!count)
        attention_->addWidget(makeAttentionRow("check", theme::kGreen, "Nothing needs you right now",
                                               "Everything the last run found is handled.", nullptr));
    // Plugins allowed back into the load order stay allowed until reviewed: a reminder, not a task.
    if (const auto& allowed = app_->config().compile.allowReturn; !allowed.empty()) {
        auto* review = makeButton("Review");
        connect(review, &QPushButton::clicked, this, [this] {
            emit navigate("Compilation");
            emit app_->allowedBackReviewRequested();
        });
        attention_->addWidget(makeAttentionRow(
            "info", theme::kBlue,
            QString("%1 plugin%2 allowed back into the load order").arg(allowed.size()).arg(allowed.size() == 1 ? "" : "s"),
            "Plugins your last build compiled that you allowed to return. Saves made with that build lose what they "
            "used of them. Review shows what each costs and lets you stop allowing some.",
            review));
    }
    // A build that made loading clearly slower (the Load Monitor's load times): a reminder.
    if (!app_->busy())
        if (const auto note = app_->slowerBuildNote(); !note.empty()) {
            auto* history = makeButton("Build History");
            connect(history, &QPushButton::clicked, this, [this] { emit app_->buildHistoryRequested(); });
            attention_->addWidget(makeAttentionRow("warning", theme::kYellow, "Loading got slower with a recent build",
                                                   QString::fromStdString(note), history));
        }
    // A crash search under way: what to switch off next.
    if (const auto search = fo4mx::diagnostics::readCrashBisect(fo4mx::diagnostics::defaultCrashBisectFile());
        search.active()) {
        auto* go = makeButton(search.finished() ? "Read Result" : "Continue");
        go->setObjectName("continueCrashSearch");
        connect(go, &QPushButton::clicked, this, [this] { emit app_->crashSearchRequested(); });
        attention_->addWidget(makeAttentionRow(
            "conflicts", theme::kYellow, "Crash search under way",
            search.found() ? QString("Found: %1. Switch everything back on, then deal with that plugin.")
                                 .arg(QString::fromStdString(search.candidates.front()))
            : search.ruledOut ? QString("None of the suspects is behind the crash. Read Result says where to look next.")
                           : QString("%1 still suspected after %2 session%3. Continue says what to switch off next.")
                                 .arg(search.candidates.size() == 1 ? QString("1 plugin")
                                                                    : QString("%1 plugins").arg(search.candidates.size()))
                                 .arg(search.round)
                                 .arg(search.round == 1 ? "" : "s"),
            go));
    }
    // Test steps begun for the latest build (past exporting) and not finished: where they are.
    {
        const auto f = test_session::facts(app_->appliedTestBuild());
        const auto steps = fo4mx::diagnostics::testSessionSteps(f);
        if (f.exported && (f.ready || f.applied) && !f.decided) {
            auto* go = makeButton("Test Steps");
            go->setObjectName("continueTestSteps");
            connect(go, &QPushButton::clicked, this, [this] { emit app_->testStepsRequested(); });
            attention_->addWidget(makeAttentionRow(
                "validation", theme::kBlue, "Testing this build",
                QString::fromStdString(fo4mx::diagnostics::testSessionProgress(steps)) + ".", go));
        }
    }
    // After playing: the game's own logs, read by Diagnostics.
    auto* d = makeButton("Diagnostics");
    connect(d, &QPushButton::clicked, this, [this] { emit navigate("Diagnostics"); });
    attention_->addWidget(makeAttentionRow("play", theme::kMuted, "After you play",
                                           "A crash, script errors or a save to check before loading: Diagnostics finds the mod behind it.", d));
    attentionCount_->setText(QString::number(count));
    attentionCount_->setVisible(count > 0);
}

// Every recommendation, most serious first, in one window.
static void showRecommendations(const std::vector<fo4mx::Recommendation>& list, QWidget* parent)
{
    QDialog dlg(parent);
    dlg.setObjectName("recommendationsDialog");
    dlg.setWindowTitle("Recommendations");
    dlg.resize(760, 560);
    auto* layout = new QVBoxLayout(&dlg);
    auto* intro = new QLabel("What to look at in your load order before you build, from the last scan. These are "
                             "rules applied to what the mods change, not guesses about what they are for: check a "
                             "mod's page before you switch it off.");
    intro->setWordWrap(true);
    layout->addWidget(intro);
    auto* text = new QTextBrowser;
    text->setObjectName("recommendationsText");
    QString html;
    for (const auto& r : list) {
        const QString level = r.severity >= 3 ? "Fix" : r.severity == 2 ? "Check" : "Note";
        const QString colour = (r.severity >= 3 ? theme::kRed : r.severity == 2 ? theme::kYellow : theme::kBlue).name();
        html += QString("<p><b style='color:%1'>%2</b> &nbsp;<b>%3</b><br>%4<br><i>What to do:</i> %5</p>")
                    .arg(colour, level, QString::fromStdString(r.title).toHtmlEscaped(),
                         QString::fromStdString(r.detail).toHtmlEscaped(),
                         QString::fromStdString(r.action).toHtmlEscaped());
    }
    text->setHtml(html);
    layout->addWidget(text, 1);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Close);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
    layout->addWidget(buttons);
    dlg.exec();
}

void DashboardPage::requestScan()
{
    if (app_->busy())
        return;
    if (confirmScan(app_, this, [this] { emit navigate("Compilation"); }))
        app_->runScan();
}

void DashboardPage::refresh()
{
    QSqlDatabase db = app_->readDb();
    const bool have = db.isOpen() && scalar("SELECT COUNT(*) FROM Plugins").toInt() > 0;

    const QString kind = meta("install_kind");
    const QString game = meta("game_path");
    subtitle_->setText(have ? QString("%1 · Fallout 4 %2 · %3").arg(kind, meta("game_version"), meta("runtime_profile"))
                            : QString("Load order compiler for Fallout 4 (Old Gen 1.10.163; Next Gen experimental)"));
    subtitle_->setToolTip(game);

    qint64 esm = 0, esp = 0, esl = 0, medium = 0, total = 0;
    QMap<QString, qint64> eligibility;
    if (have) {
        QSqlQuery q(db);
        q.exec("SELECT type, COUNT(*) FROM Plugins WHERE active = 1 GROUP BY type");
        while (q.next()) {
            const QString t = q.value(0).toString();
            const qint64 n = q.value(1).toLongLong();
            total += n;
            if (t == "ESM")
                esm += n;
            else if (t == "ESP")
                esp += n;
            else if (t.startsWith("Medium"))
                medium += n;
            else
                esl += n;
        }
        q.exec("SELECT eligibility, COUNT(*) FROM Plugins WHERE active = 1 GROUP BY eligibility");
        while (q.next())
            eligibility[q.value(0).toString()] = q.value(1).toLongLong();
    }
    fillHero(have);

    // Steps.
    const QString conflicts = meta("conflicts_total");
    const QString compiled = meta("compiled_plugins");
    const QString outputs = meta("output_plugins");
    const QString status = meta("build_status");
    const qint64 pending = pendingChoices();
    // Restored results that no longer hold are shown as such, not as done.
    const auto* ws = app_->pipeline() && !app_->pipeline()->scanned() ? &app_->pipeline()->workspace() : nullptr;
    const bool scanStale = ws && ws->checked && ws->hasScan && !(ws->recordsCurrent && ws->assetsCurrent);
    const bool analysisStale = ws && ws->checked && ws->hasAnalysis && !ws->analysisCurrent;
    using S = JourneyView::State;
    std::vector<JourneyView::Step> steps;
    steps.push_back({"scan", "Scan",
                     !have       ? "find your mods"
                     : scanStale ? "mods changed since"
                                 : QString("%1 plugins found").arg(formatCount(total)),
                     have && !scanStale ? S::Done : S::Attention});
    steps.push_back({"analyse", "Analyse",
                     conflicts.isEmpty() ? "find conflicts"
                     : analysisStale     ? "out of date"
                                         : QString("%1 conflicts sorted").arg(formatCount(conflicts.toLongLong())),
                     conflicts.isEmpty() ? (have ? S::Attention : S::Pending) : analysisStale ? S::Attention : S::Done});
    if (pending)
        steps.push_back({"review", "Review", tidyPlurals(QString("%1 choice(s) waiting").arg(formatCount(pending))), S::Attention});
    else
        steps.push_back({"review", "Review", conflicts.isEmpty() ? "your choices" : "nothing waiting",
                         conflicts.isEmpty() ? S::Pending : S::Done});
    const bool rebuild = status == "Requires Rebuild";
    steps.push_back({"compile", "Compile",
                     rebuild             ? "update needed"
                     : compiled.isEmpty() ? "make the outputs"
                                          : tidyPlurals(QString("%1 output plugin(s)").arg(outputs)),
                     rebuild ? S::Attention : compiled.isEmpty() ? (conflicts.isEmpty() ? S::Pending : S::Attention) : S::Done});
    const bool exported = !meta("export_written").isEmpty() || (!status.isEmpty() && status != "Not Built");
    steps.push_back({"install", "Install", exported ? "exported" : "export and apply", exported ? S::Done : S::Pending});
    steps.push_back({"play", "Play & check", "read the game's logs", S::Pending});
    const QMap<QString, QString> actions = {
        {"scan", "Scan: read the load order, plugins, archives and loose files again"},
        {"analyse", "Analyse: find conflicts, dependencies and what can be compiled"},
        {"review", "Open the Conflict Centre to review patch choices"},
        {"compile", "Open the Compilation page"},
        {"install", "Open the Compilation page: Export, Ready to Test? and Apply to Game"},
        {"play", "Open Diagnostics: crash and Papyrus logs, save check, support bundle"}};
    stepKeys_.clear();
    for (auto& st : steps) {
        stepKeys_ << st.icon;
        st.action = actions.value(st.icon);
    }
    journey_->setSteps(std::move(steps));

    // Headline numbers.
    auto n = [](const QString& v) { return v.isEmpty() ? QString("—") : formatCount(v.toLongLong()); };
    tiles_["plugins"]->setValue(have ? formatCount(total) : "—",
                                have ? (compiled.isEmpty() ? QString("plugins") : QString("plugins · %1 compiled").arg(n(compiled)))
                                     : "plugins");
    const qint64 bytes = scalar("SELECT SUM(size_bytes) FROM CompilationGroups").toLongLong();
    tiles_["outputs"]->setValue(n(outputs), outputs.isEmpty() ? QString("output plugins · after Compile")
                                                              : QString(n(outputs) == "1" ? "output plugin · %1" : "output plugins · %1")
                                                                    .arg(formatBytes(bytes)));
    {
        // Plugin slots: the game loads at most 254 full plugins; light ones have 4,096 of their own.
        const QString fullNow = meta("slots_full_now"), fullAfter = meta("slots_full_after");
        const QString lightNow = meta("slots_light_now"), lightAfter = meta("slots_light_after");
        const int mediumNow = meta("slots_medium_now").toInt();
        const QString mediumNote =
            mediumNow ? QString("\n\nMedium plugins (MediumMasters.dll): %1 of 256 now. Together they take one full "
                                "slot, which leaves 253.")
                            .arg(mediumNow)
                      : QString();
        if (fullNow.isEmpty())
            tiles_["slots"]->setValue("—", "plugin slots · after Scan");
        else if (fullAfter.isEmpty())
            tiles_["slots"]->setValue(QString("%1 / %2").arg(fullNow).arg(fullLimit("slots_medium_now")),
                                      "plugin slots used now");
        else
            tiles_["slots"]->setValue(QString("%1 / %2").arg(fullAfter).arg(fullLimit("slots_medium_after")),
                                      QString("plugin slots after the build · now %1").arg(fullNow));
        tiles_["slots"]->setToolTip(QString("Fallout 4 loads at most 254 full plugins, and 4,096 light (ESL) plugins "
                                            "besides. Compiling frees the slots of the plugins it compiles; the "
                                            "outputs take a few.\n\nLight plugins: %1 of 4,096 now%2.")
                                        .arg(lightNow.isEmpty() ? QString("—") : n(lightNow),
                                             lightAfter.isEmpty() ? QString() : ", " + n(lightAfter) + " after the build") +
                                    mediumNote);
    }
    tiles_["conflicts"]->setValue(n(conflicts),
                                  conflicts.isEmpty() ? QString("conflicts · after Analyse")
                                  : pending
                                      ? QString("conflicts · %1 need you").arg(formatCount(pending))
                                      : QString("conflicts · %1 hard").arg(n(meta("conflicts_type3"))));
    const QString errors = meta("validation_pre-export_errors");
    tiles_["validation"]->setValue(errors.isEmpty() ? QString("—") : QString("%1 errors").arg(n(errors)),
                                   errors.isEmpty() ? QString("validation · after Compile")
                                                    : QString("validation · %1 warnings").arg(n(meta("validation_pre-export_warnings"))));

    fillAttention(have);

    // Load order at a glance.
    eligibilityBar_->setSegments({{"Compiled", double(eligibility.value("Eligible")), theme::kGreen},
                                  {"Stay", double(eligibility.value("Retained")), theme::kBlue},
                                  {"Can't compile", double(eligibility.value("Ineligible")), theme::kYellow},
                                  {"Error", double(eligibility.value("Error")), theme::kRed}});
    conflictBar_->setSegments({{"Simple", meta("conflicts_type1").toDouble(), theme::kBlue},
                               {"Merged", meta("conflicts_type2").toDouble(), theme::kGreen},
                               {"Not merged", meta("conflicts_type4").toDouble(), theme::kYellow},
                               {"Hard", meta("conflicts_type3").toDouble(), theme::kRed}});
    totals_->setText(have ? QString("ESM %1 · ESP %2 · ESL %3 · %4 archives · %5 loose files")
                                .arg(formatCount(esm), formatCount(esp),
                                     formatCount(esl) + (medium ? " · Medium " + formatCount(medium) : QString()),
                                     n(meta("archive_count")), n(meta("loose_file_count")))
                          : QString());

    // All numbers.
    auto setCard = [&](const QString& name, const QVariant& v, const QString& hint = {}) {
        cards_[name]->setValue(v.isValid() && !v.toString().isEmpty() ? formatCount(v.toLongLong()) : QString("—"), hint);
    };
    setCard("Mods Installed", have ? meta("mods_enabled") : QVariant());
    setCard("Total Plugins", have ? QVariant(total) : QVariant(),
            have ? QString("%1 installed").arg(formatCount(scalar("SELECT COUNT(*) FROM Plugins").toLongLong())) : "");
    setCard("ESM Count", have ? QVariant(esm) : QVariant());
    setCard("ESP Count", have ? QVariant(esp) : QVariant());
    setCard("ESL Count", have ? QVariant(esl) : QVariant(), have ? "including ESL-flagged plugins" : "");
    setCard("Archive Count", have ? meta("archive_count") : QVariant());
    setCard("Loose File Count", have ? meta("loose_file_count") : QVariant());
    setCard("Records", have ? meta("total_records") : QVariant(),
            have ? QString("%1 unique forms").arg(formatCount(meta("unique_forms").toLongLong())) : "");
    setCard("Conflicts", conflicts.isEmpty() ? QVariant() : QVariant(conflicts),
            conflicts.isEmpty() ? "run Analyse" : QString("%1 hard").arg(formatCount(meta("conflicts_type3").toLongLong())));
    setCard("Asset Conflicts", have ? meta("asset_conflicts") : QVariant());
    setCard("Eligible Plugins", have ? QVariant(eligibility.value("Eligible")) : QVariant(),
            have ? QString("%1 records").arg(formatCount(meta("eligible_records").toLongLong())) : "");
    const QString reuse = meta("merges_reused").isEmpty()
                              ? QString()
                              : QString(" · %1 chains reused, %2 rebuilt").arg(meta("merges_reused"), meta("merges_computed"));
    setCard("Output Plugins", outputs.isEmpty() ? QVariant() : QVariant(outputs),
            outputs.isEmpty() ? QString("estimated after Compile (max %1)").arg(app_->config().compile.outputCount)
                              : QString("from %1 compiled plugins%2").arg(compiled, reuse));
    allNumbers_->setSummary(have ? QString("%1 plugins · %2 records · %3 archives")
                                       .arg(formatCount(total), n(meta("total_records")), n(meta("archive_count")))
                                 : QString());
}

} // namespace gui
