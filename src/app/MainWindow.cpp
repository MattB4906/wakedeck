#include "MainWindow.h"

#include <QAction>
#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QCloseEvent>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileDialog>
#include <QFrame>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QJsonObject>
#include <QKeyEvent>
#include <QLabel>
#include <QListWidget>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QPushButton>
#include <QScrollArea>
#include <QScrollBar>
#include <QSettings>
#include <QShowEvent>
#include <QStandardPaths>
#include <QTimer>
#include <QVBoxLayout>
#include <algorithm>
#include <utility>

#include "PlayPanel.h"
#include "ProfileEditorDialog.h"
#include "StoreWatch.h"
#include "RunDialogs.h"
#include "PcCheckScript.h"
#include "UpdateService.h"
#include "SetupAssistant.h"
#include "UrlCommand.h"
#include "engine/Explain.h"
#include "engine/Moonlight.h"
#include "engine/ProgramGuard.h"
#include "engine/HomeRoutes.h"
#include "engine/QtWaker.h"
#include "engine/ServiceProbe.h"
#include "window/ComputerListPanel.h"
#include "window/DetailsView.h"
#include "window/ExplanationPanel.h"
#include "window/Look.h"
#include "window/PanelAction.h"
#include "window/QuestionPanel.h"
#include "window/RunHeader.h"
#include "window/StateWords.h"
#include "window/StepsView.h"
#include "window/WelcomeView.h"

namespace wakedeck::app {
namespace {

constexpr const char* kExampleResource = ":/examples/example-profile.json";

constexpr int kColumnWidth = 96 * kGrid;

// What the explanation offers to do about it; see onExplanationAction().
constexpr QLatin1String kLocate("locate");
constexpr QLatin1String kGetMoonlight("getMoonlight");
constexpr QLatin1String kOpenTailscale("openTailscale");
constexpr QLatin1String kCopyDetails("copy");

bool sameSettings(const Profile* a, const Profile* b) {
    return a == b || (a && b && toJson(*a) == toJson(*b));
}

}  // namespace

MainWindow::FactoriesFor MainWindow::defaultFactories(const QString& storePath) {
    return [approvals = ProgramApprovals(ProgramApprovals::pathBeside(storePath))](const Profile& profile) {
        return guardedFactories(profile, approvals);
    };
}

MainWindow::MainWindow(ProfileStore store, FactoriesFor factoriesFor, QWidget* parent)
    : QMainWindow(parent), store_(std::move(store)),
      runs_(std::make_unique<RunController>(factoriesFor ? std::move(factoriesFor) : defaultFactories(store_.path()),
                                            TimingHistory(TimingHistory::pathBeside(store_.path())))) {
    quitHook_ = [] {
        // Queued, so the timeline line and the current signal finish first.
        QTimer::singleShot(0, QCoreApplication::instance(), [] { QCoreApplication::quit(); });
    };
    setNotifier(makeDefaultNotifier());
    setDockProgress(makeDefaultDockProgress());
    setDockMenu(makeDefaultDockMenu());
    setAppActivePredicate([] { return QGuiApplication::applicationState() == Qt::ApplicationActive; });
    // Option is Qt's Alt modifier on macOS; asked at the moment of launch, not from a key event.
    launchSkipHeld_ = [] { return QGuiApplication::queryKeyboardModifiers().testFlag(Qt::AltModifier); };
    setHomeDeviceFinder([](const TailscaleStatus& status) {
        std::vector<HomeDeviceOption> choices;
        for (const HomeDevice& device : homeDevices(status)) {
            for (const HomeNetwork& network : device.networks) {
                choices.push_back({device.name, device.kind, network.broadcast(), device.online, network.prefixLength});
            }
        }
        return choices;
    });
    setWindowTitle(QStringLiteral("WakeDeck"));
    resize(110 * kGrid, 82 * kGrid);
    buildUi();
    buildMenus();
    connectRuns();
    drawRun();
    reloadFromStore();
    // Reading the list again would pull it from under whatever is going on.
    storeWatch_ = new StoreWatch(store_, [this] {
        return !isRunning() && !isCountingDown() && !question_->isAsking() && !QApplication::activeModalWidget();
    }, this);
    connect(storeWatch_, &StoreWatch::changed, this, &MainWindow::onStoreChangedOutside);
}

// The controller does the work and says what changed; the window draws it.
void MainWindow::connectRuns() {
    RunController* runs = runs_.get();
    approvalPrompt_ = new ApprovalPrompt(runs, approvals(), this);
    runs->setQuitWhenClientCloses(quitWhenClientCloses());
    runs->setNotifyWhenReady(notifyWhenReady());
    runs->setConfirmSleepAfterPlaying(confirmSleepAction_->isChecked());
    runs->setMoonlightReader([this] { return moonlightReader_ ? moonlightReader_() : readMoonlightFile(); });
    connect(runs, &RunController::changed, this, &MainWindow::drawRun);
    connect(runs, &RunController::ticked, this, &MainWindow::drawClocks);
    connect(runs, &RunController::lineAdded, details_, &DetailsView::addLine);
    connect(runs, &RunController::timelineCleared, details_, &DetailsView::clearTimeline);
    connect(runs, &RunController::timelineCleared, this, [this] { header_->setNotice({}); });
    connect(runs, &RunController::noticed, this, [this](const QString& text) { header_->setNotice(text); });
    connect(runs, &RunController::badgeChanged, this, [this](const QString& name) { rememberSeen(name, runs_->badge(name)); });
    // As it is observed, not when the run ends: a cancelled run has seen something too.
    connect(runs, &RunController::observed, this, [this](const QString& name, std::optional<bool> ready) {
        rememberSeen(name, ready ? std::optional<CheckBadge>(CheckBadge{*ready, QDateTime::currentDateTime()}) : std::nullopt);
    });
    connect(runs, &RunController::countdownEnded, this, &MainWindow::onCountdownEnded);
    connect(runs, &RunController::quitRequested, this, [this] {
        // A dialog could already be open when the client closed. Never throw
        // away edits because the check finished while the user was typing.
        if (QApplication::activeModalWidget()) {
            runs_->note(QStringLiteral("WakeDeck stays open because a dialog is open."));
            return;
        }
        if (quitHook_) quitHook_();
    });
    connect(runs, &RunController::attentionRequested, this, [this] { QApplication::alert(this); });
    connect(runs, &RunController::runFinished, this, &MainWindow::runFinished);
    connect(runs, &RunController::checkFinished, this, &MainWindow::checkFinished);
    connect(runs, &RunController::stepFinished, this, &MainWindow::stepFinished);
    connect(runs, &RunController::checkAllFinished, this, &MainWindow::checkAllFinished);
}

// ---- Building the window ----------------------------------------------------

void MainWindow::buildUi() {
    setMinimumSize(80 * kGrid, 50 * kGrid);
    auto* splitter = new FaintSplitter(this);
    setCentralWidget(splitter);
    splitter->addWidget(buildSidebar());

    auto* right = new QWidget(splitter);
    right->setAutoFillBackground(true);
    right->setBackgroundRole(QPalette::Base);
    auto* rightLayout = new QVBoxLayout(right);
    rightLayout->setContentsMargins(0, 0, 0, 0);
    welcome_ = new WelcomeView(right);
    rightLayout->addWidget(welcome_, 1);
    connect(welcome_, &WelcomeView::setUpRequested, this, &MainWindow::setUpComputer);
    connect(welcome_, &WelcomeView::importRequested, this, &MainWindow::importMoonlight);
    connect(welcome_, &WelcomeView::exampleRequested, this, [this] { loadExampleAction_->trigger(); });
    connect(welcome_, &WelcomeView::latestVersionRequested, this, [this] { outside_.open(kLatestVersionPage); });
    connect(welcome_, &WelcomeView::revealRequested, this, [this] { outside_.showInFinder(store_.path()); });
    connect(welcome_, &WelcomeView::retryRequested, this, [this] { reloadFromStore(); });
    rightLayout->addWidget(buildComputerView(), 1);
    splitter->addWidget(right);
    splitter->setStretchFactor(0, 0);  // a larger window gives its room to the computer
    splitter->setStretchFactor(1, 1);
    splitter->setSizes({30 * kGrid, 80 * kGrid});
}

QWidget* MainWindow::buildSidebar() {
    sidebar_ = new ComputerListPanel(this);
    sidebar_->setMinimumWidth(22 * kGrid);
    list_ = sidebar_->list();
    connect(sidebar_, &ComputerListPanel::addRequested, this, &MainWindow::setUpComputer);
    connect(list_->model(), &QAbstractItemModel::rowsMoved, this, &MainWindow::onListReordered);
    connect(list_, &QListWidget::currentRowChanged, this, &MainWindow::onSelectionChanged);
    connect(list_, &QListWidget::itemDoubleClicked, this, [this](QListWidgetItem*) { startWakeAndConnect(); });
    return sidebar_;
}

QWidget* MainWindow::buildComputerView() {
    computerView_ = new QWidget(this);
    auto* outer = new QVBoxLayout(computerView_);
    outer->setContentsMargins(0, 0, 0, 0);
    outer->setSpacing(0);

    // Lines of text stay readable in a very large window.
    auto addColumn = [](QWidget* parent) {
        auto* sides = new QHBoxLayout(parent);
        sides->setContentsMargins(3 * kGrid, 0, 3 * kGrid, 0);
        auto* column = new QWidget(parent);
        column->setMaximumWidth(kColumnWidth);
        sides->addStretch(1);
        sides->addWidget(column, 1000);
        sides->addStretch(1);
        auto* layout = new QVBoxLayout(column);
        layout->setSpacing(2 * kGrid);
        return layout;
    };

    // Always in view: the computer, its state, what can be done, and a question.
    auto* top = new QWidget(computerView_);
    QVBoxLayout* topLayout = addColumn(top);
    topLayout->setContentsMargins(0, 3 * kGrid, 0, 2 * kGrid);
    header_ = new RunHeader(top);
    topLayout->addWidget(header_);
    question_ = new QuestionPanel(top);
    topLayout->addWidget(question_);
    connect(question_, &QuestionPanel::changed, this, [this] {
        header_->setActionsShown(question_->question().escapeButton.isEmpty());
        drawStateLine();
        drawIntro();
        drawExplanation();
    });
    outer->addWidget(top);
    // Shown while something has scrolled under the header.
    auto* edge = new Hairline(computerView_);
    edge->setShown(false);
    outer->addWidget(edge);
    connect(header_, &RunHeader::connectRequested, this, &MainWindow::startWakeAndConnect);
    connect(header_, &RunHeader::connectChoiceRequested, this, [this](const QString& name) {
        startFromWindow(UrlAction::Connect, name);
    });
    connect(header_, &RunHeader::cancelRequested, this, &MainWindow::cancelRun);
    connect(header_, &RunHeader::keepWaitingRequested, this, &MainWindow::keepWaiting);

    // The rest scrolls as one when the window is small; nothing in it is cut off.
    scroll_ = new QScrollArea(computerView_);
    scroll_->setFrameShape(QFrame::NoFrame);
    scroll_->setWidgetResizable(true);
    scroll_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    scroll_->setFocusPolicy(Qt::NoFocus);
    scroll_->viewport()->setAutoFillBackground(false);
    connect(scroll_->verticalScrollBar(), &QScrollBar::valueChanged, edge, [edge](int value) { edge->setShown(value > 0); });
    auto* content = new QWidget(scroll_);
    content->setAutoFillBackground(false);
    QVBoxLayout* layout = addColumn(content);
    layout->setContentsMargins(0, 0, 0, 2 * kGrid);
    auto* play = new PlayPanel(runs_.get(), content);
    layout->addWidget(play);
    connect(runs_.get(), &RunController::changed, this, [this, play] {
        if (!play->isHidden() && (runs_->state().openApp || runs_->state().afterPlay)) scrollTo(play);
    });
    intro_ = new SecondaryLabel(content);
    intro_->setObjectName(QStringLiteral("introText"));
    intro_->setTextFormat(Qt::PlainText);
    intro_->setWordWrap(true);
    layout->addWidget(intro_);
    steps_ = new StepsView(content);
    layout->addWidget(steps_);
    // Above what happened: "the power strip must be on" is what helps then.
    notesRow_ = new QWidget(content);
    auto* notesLayout = new QHBoxLayout(notesRow_);
    notesLayout->setContentsMargins(0, 0, 0, 0);
    notesLayout->setSpacing(kGrid);
    auto* notesTitle = new SecondaryLabel(notesRow_);
    notesTitle->setText(QStringLiteral("Your note:"));
    notesLayout->addWidget(notesTitle, 0, Qt::AlignTop);
    notes_ = new QLabel(notesRow_);
    notes_->setObjectName(QStringLiteral("notesText"));
    notes_->setTextFormat(Qt::PlainText);
    notes_->setWordWrap(true);
    notes_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    notesLayout->addWidget(notes_, 1);
    layout->addWidget(notesRow_);
    explanation_ = new ExplanationPanel(content);
    layout->addWidget(explanation_);
    connect(explanation_, &ExplanationPanel::triggered, this, &MainWindow::onExplanationAction);
    details_ = new DetailsView(content);
    details_->setOpen(QSettings().value(QLatin1String(kShowDetailsKey), false).toBool());
    layout->addWidget(details_, 1);  // open, the timeline takes the free height
    layout->addStretch();
    connect(details_, &DetailsView::openChanged, this, [this](bool open) {
        QSettings().setValue(QLatin1String(kShowDetailsKey), open);
        if (open) scrollTo(details_);
    });
    scroll_->setWidget(content);
    outer->addWidget(scroll_, 1);
    return computerView_;
}

// Once the layout has made room for it.
void MainWindow::scrollTo(QWidget* part) {
    QTimer::singleShot(0, this, [this, part] {
        if (!part->isVisible()) return;
        const int top = part->mapTo(scroll_->widget(), QPoint(0, 0)).y();
        QScrollBar* bar = scroll_->verticalScrollBar();
        // No further than needed, so what stands above it stays in view; from
        // its first line when it does not fit.
        const int room = scroll_->viewport()->height();
        if (top + part->height() > bar->value() + room) bar->setValue(std::min(top, top + part->height() + kGrid - room));
    });
}

void MainWindow::onListReordered() {
    if (isRunning() || !storeRefusal_.isEmpty()) return;
    std::vector<Profile> reordered;
    reordered.reserve(profiles_.size());
    for (int i = 0; i < list_->count(); ++i) {
        if (const Profile* p = findProfile(profiles_, profileNameAt(i))) reordered.push_back(*p);
    }
    if (reordered.size() != profiles_.size()) return;
    profiles_ = std::move(reordered);
    saveProfiles(nullptr);
    updateDockMenu();
    refreshDetails();
}

void MainWindow::onSelectionChanged() {
    if (rebuildingList_) return;  // refreshList() draws once, at its end
    // The steps and the explanation belong to one computer; selecting another
    // one must not leave them, or the Locate button, in place.
    const Profile* selected = currentProfile();
    // Choosing another computer ends a Connect on Launch countdown as well.
    if (!isRunning() && (!selected || !sameProfileName(selected->name, runs_->state().computer))) runs_->clear();
    if (isCountingDown() && (!selected || !sameProfileName(selected->name, runs_->countdownComputer()))) {
        cancelLaunchCountdown();
    }
    refreshDetails();
}

void MainWindow::buildMenus() {
    QMenu* file = menuBar()->addMenu(QStringLiteral("&File"));
    setUpAction_ = file->addAction(QStringLiteral("&Set Up a Computer…"), this, &MainWindow::setUpComputer);
    setUpAction_->setObjectName(QStringLiteral("setUpAction"));
    setUpAction_->setMenuRole(QAction::NoRole);
    newAction_ = file->addAction(QStringLiteral("&New Computer…"), this, &MainWindow::addNew);
    newAction_->setObjectName(QStringLiteral("newAction"));
    newAction_->setShortcut(QKeySequence::New);
    newAction_->setMenuRole(QAction::NoRole);
    editAction_ = file->addAction(QStringLiteral("&Edit Computer…"), this, &MainWindow::editCurrent);
    editAction_->setObjectName(QStringLiteral("editAction"));
    editAction_->setMenuRole(QAction::NoRole);
    duplicateAction_ = file->addAction(QStringLiteral("&Duplicate Computer…"), this, &MainWindow::duplicateCurrent);
    duplicateAction_->setObjectName(QStringLiteral("duplicateAction"));
    duplicateAction_->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_D));
    duplicateAction_->setMenuRole(QAction::NoRole);
    deleteAction_ = file->addAction(QStringLiteral("&Delete Computer"), this, &MainWindow::deleteCurrent);
    deleteAction_->setObjectName(QStringLiteral("deleteAction"));
    deleteAction_->setMenuRole(QAction::NoRole);
    file->addSeparator();
    moveUpAction_ = file->addAction(QStringLiteral("Move &Up"), this, [this] {
        cancelLaunchCountdown();
        moveCurrentProfile(-1);
    });
    moveUpAction_->setObjectName(QStringLiteral("moveUpAction"));
    moveUpAction_->setShortcut(QKeySequence(Qt::CTRL | Qt::ALT | Qt::Key_Up));
    moveUpAction_->setMenuRole(QAction::NoRole);
    moveDownAction_ = file->addAction(QStringLiteral("Move &Down"), this, [this] {
        cancelLaunchCountdown();
        moveCurrentProfile(1);
    });
    moveDownAction_->setObjectName(QStringLiteral("moveDownAction"));
    moveDownAction_->setShortcut(QKeySequence(Qt::CTRL | Qt::ALT | Qt::Key_Down));
    moveDownAction_->setMenuRole(QAction::NoRole);
    file->addSeparator();
    connectOnLaunchAction_ = file->addAction(QStringLiteral("Connect on &Launch"));
    connectOnLaunchAction_->setObjectName(QStringLiteral("connectOnLaunchAction"));
    connectOnLaunchAction_->setMenuRole(QAction::NoRole);
    connectOnLaunchAction_->setCheckable(true);
    connectOnLaunchAction_->setToolTip(
        QStringLiteral("When WakeDeck opens, it connects to this computer after a short countdown that you can "
                       "cancel. Hold Option while it opens to skip it once."));
    connect(connectOnLaunchAction_, &QAction::triggered, this, [this](bool checked) {
        const Profile* profile = currentProfile();
        if (!profile) return;
        setConnectOnLaunch(checked ? profile->name : QString());
    });
    copyLinkMenu_ = file->addMenu(QStringLiteral("Copy &Link"));
    copyLinkMenu_->setObjectName(QStringLiteral("copyLinkMenu"));
    copyLinkMenu_->menuAction()->setObjectName(QStringLiteral("copyLinkMenuAction"));
    copyLinkMenu_->menuAction()->setMenuRole(QAction::NoRole);
    copyLinkMenu_->setToolTipsVisible(true);
    auto addCopyLink = [this](const QString& text, const QString& object, UrlAction action) {
        QAction* item = copyLinkMenu_->addAction(text, this, [this, action] {
            QString error;
            if (!copyLink(action, &error)) showError(QStringLiteral("Could not copy the link"), error);
        });
        item->setObjectName(object);
        item->setMenuRole(QAction::NoRole);
        item->setToolTip(QStringLiteral("Puts a wakedeck:// link for this computer on the clipboard, for a Shortcut, a "
                                        "Stream Deck button or a bookmark."));
        return item;
    };
    addCopyLink(QStringLiteral("Connect"), QStringLiteral("copyLinkConnectAction"), UrlAction::Connect);
    addCopyLink(QStringLiteral("Check"), QStringLiteral("copyLinkCheckAction"), UrlAction::Check);
    copyLinkWakeAction_ = addCopyLink(QStringLiteral("Wake Only"), QStringLiteral("copyLinkWakeAction"), UrlAction::Wake);
    copyLinkOpenAction_ = addCopyLink(QStringLiteral("Open App"), QStringLiteral("copyLinkOpenAction"), UrlAction::Open);
    file->addSeparator();
    importProfileAction_ = file->addAction(QStringLiteral("&Import Profile…"), this, &MainWindow::importProfile);
    importProfileAction_->setObjectName(QStringLiteral("importProfileAction"));
    importProfileAction_->setMenuRole(QAction::NoRole);
    importMoonlightAction_ = file->addAction(QStringLiteral("Import from &Moonlight…"), this, &MainWindow::importMoonlight);
    importMoonlightAction_->setObjectName(QStringLiteral("importMoonlightAction"));
    importMoonlightAction_->setMenuRole(QAction::NoRole);
    exportProfileAction_ = file->addAction(QStringLiteral("E&xport Profile…"), this, &MainWindow::exportCurrent);
    exportProfileAction_->setObjectName(QStringLiteral("exportProfileAction"));
    exportProfileAction_->setMenuRole(QAction::NoRole);
    loadExampleAction_ = file->addAction(QStringLiteral("Load E&xample"), this, [this] {
        cancelLaunchCountdown();
        if (isRunning()) return;
        QString error;
        if (!loadExample(&error)) showError(QStringLiteral("Could not load the example"), error);
    });
    loadExampleAction_->setObjectName(QStringLiteral("loadExampleAction"));
    loadExampleAction_->setMenuRole(QAction::NoRole);
    file->addSeparator();
    quitAction_ = file->addAction(QStringLiteral("&Quit WakeDeck"), this, &MainWindow::quitApplication);
    quitAction_->setObjectName(QStringLiteral("quitAction"));
    quitAction_->setMenuRole(QAction::QuitRole);
    quitAction_->setShortcut(QKeySequence::Quit);

    QMenu* run = menuBar()->addMenu(QStringLiteral("&Run"));
    wakeConnectAction_ = run->addAction(QStringLiteral("&Connect"), this, &MainWindow::startWakeAndConnect);
    wakeConnectAction_->setObjectName(QStringLiteral("wakeConnectAction"));
    wakeConnectAction_->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_Return));
    wakeConnectAction_->setMenuRole(QAction::NoRole);
    checkNowAction_ = run->addAction(QStringLiteral("&Check Now"), this, &MainWindow::startCheckOnly);
    checkNowAction_->setObjectName(QStringLiteral("checkNowAction"));
    checkNowAction_->setMenuRole(QAction::NoRole);
    checkAllAction_ = run->addAction(QStringLiteral("Check &All Computers"), this, &MainWindow::startCheckAll);
    checkAllAction_->setObjectName(QStringLiteral("checkAllAction"));
    checkAllAction_->setShortcut(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_K));
    checkAllAction_->setMenuRole(QAction::NoRole);
    wakeOnlyAction_ = run->addAction(QStringLiteral("Wake &Only"), this, &MainWindow::startWakeOnly);
    wakeOnlyAction_->setObjectName(QStringLiteral("wakeOnlyAction"));
    wakeOnlyAction_->setMenuRole(QAction::NoRole);
    openClientAction_ = run->addAction(QStringLiteral("&Open App"), this, &MainWindow::startOpenClient);
    openClientAction_->setObjectName(QStringLiteral("openClientAction"));
    openClientAction_->setMenuRole(QAction::NoRole);
    run->addSeparator();
    cancelRunAction_ = run->addAction(QStringLiteral("Cancel"), this, &MainWindow::cancelRun);
    cancelRunAction_->setObjectName(QStringLiteral("cancelRunAction"));
    cancelRunAction_->setMenuRole(QAction::NoRole);
    run->addSeparator();
    quitWhenClientClosesAction_ = run->addAction(QStringLiteral("&Quit When Client Closes"));
    quitWhenClientClosesAction_->setObjectName(QStringLiteral("quitWhenClientClosesAction"));
    quitWhenClientClosesAction_->setMenuRole(QAction::NoRole);
    quitWhenClientClosesAction_->setCheckable(true);
    quitWhenClientClosesAction_->setChecked(QSettings().value(QLatin1String(kQuitWhenClientClosesKey), true).toBool());
    quitWhenClientClosesAction_->setToolTip(
        QStringLiteral("When the client WakeDeck opened closes, for example because the stream ended, WakeDeck quits too. "
                       "A client you opened yourself is never watched."));
    connect(quitWhenClientClosesAction_, &QAction::toggled, this, &MainWindow::onQuitOptionToggled);
    confirmSleepAction_ = run->addAction(QStringLiteral("Check After &Playing"));
    confirmSleepAction_->setObjectName(QStringLiteral("confirmSleepAction"));
    confirmSleepAction_->setMenuRole(QAction::NoRole);
    confirmSleepAction_->setCheckable(true);
    confirmSleepAction_->setChecked(QSettings().value(QLatin1String(kConfirmSleepAfterPlayingKey), true).toBool());
    confirmSleepAction_->setToolTip(
        QStringLiteral("When the client WakeDeck opened closes, WakeDeck checks for up to two minutes whether the PC went to "
                       "sleep and tells you. Then it quits, if Quit When Client Closes is on."));
    connect(confirmSleepAction_, &QAction::toggled, this, [this](bool on) {
        QSettings().setValue(QLatin1String(kConfirmSleepAfterPlayingKey), on);
        runs_->setConfirmSleepAfterPlaying(on);
    });
    notifyWhenReadyAction_ = run->addAction(QStringLiteral("&Notify When Ready"));
    notifyWhenReadyAction_->setObjectName(QStringLiteral("notifyWhenReadyAction"));
    notifyWhenReadyAction_->setMenuRole(QAction::NoRole);
    notifyWhenReadyAction_->setCheckable(true);
    notifyWhenReadyAction_->setChecked(QSettings().value(QLatin1String(kNotifyWhenReadyKey), true).toBool());
    notifyWhenReadyAction_->setToolTip(
        QStringLiteral("When connecting ends while you are in another application, a notification says how it "
                       "ended and the Dock icon bounces."));
    connect(notifyWhenReadyAction_, &QAction::toggled, this, [this](bool on) {
        QSettings().setValue(QLatin1String(kNotifyWhenReadyKey), on);
        runs_->setNotifyWhenReady(on);
    });

    run->addSeparator();
    readinessAction_ = run->addAction(QStringLiteral("Ready to Leave…"), this, [this] {
        cancelLaunchCountdown();
        if (currentProfile() && !isRunning()) showReadiness(this, *runs_, *currentProfile());
    });
    readinessAction_->setObjectName(QStringLiteral("readinessAction"));
    readinessAction_->setMenuRole(QAction::NoRole);
    auto* recent = run->addAction(QStringLiteral("Recent Runs…"), this, [this] {
        cancelLaunchCountdown();
        showRecentRuns(this, *runs_);
    });
    recent->setObjectName(QStringLiteral("recentRunsAction"));
    recent->setMenuRole(QAction::NoRole);

    // The same items where the hand is: beside the big button and under the list.
    header_->setMoreActions({checkNowAction_, wakeOnlyAction_, openClientAction_, nullptr, readinessAction_, recent});
    sidebar_->setMenuActions({editAction_, duplicateAction_, deleteAction_, nullptr, moveUpAction_, moveDownAction_, nullptr,
                              connectOnLaunchAction_, nullptr, checkAllAction_});

    QMenu* help = menuBar()->addMenu(QStringLiteral("&Help"));
    howWakingWorksAction_ = help->addAction(QStringLiteral("How Waking &Works"), this, &MainWindow::showHowWakingWorks);
    howWakingWorksAction_->setObjectName(QStringLiteral("howWakingWorksAction"));
    howWakingWorksAction_->setMenuRole(QAction::NoRole);
    auto* saveScript = help->addAction(QStringLiteral("Save Windows PC Check…"), this, [this] {
        cancelLaunchCountdown();
        QString error;
        const QString path = askAndSavePcCheckScript(this, &error);
        if (!error.isEmpty()) showError(QStringLiteral("Could not save Windows PC Check"), error);
        else if (!path.isEmpty()) runs_->tell(QStringLiteral("Saved %1").arg(path), QStringLiteral("Windows PC Check saved."));
    });
    saveScript->setObjectName(QStringLiteral("savePcCheckAction"));
    saveScript->setMenuRole(QAction::NoRole);
    help->addSeparator();
    addUpdateActions(this, help, new UpdateService(QCoreApplication::applicationVersion(), this));
    QAction* aboutAction = help->addAction(QStringLiteral("&About WakeDeck"), this, &MainWindow::showAbout);
    aboutAction->setObjectName(QStringLiteral("aboutAction"));
    aboutAction->setMenuRole(QAction::AboutRole);
}

// ---- Profiles ---------------------------------------------------------------

void MainWindow::reloadFromStore(bool quietly) {
    const ProfileStore::LoadResult loaded = store_.load();
    QString warning;
    if (!loaded.ok) {
        // The file is still there and was not read: it must not be replaced.
        warning = loaded.error;
        storeRefusal_ = loaded.error;
        storeIsNewer_ = loaded.schemaVersion > Profile::kSchemaVersion;
        profiles_.clear();
    } else {
        storeRefusal_.clear();
        profiles_ = loaded.profiles;
        warning = loaded.warning;
        // What WakeDeck 1.x ran without asking goes on without asking.
        QString why;
        if (!approvals().approveExisting(loaded.schemaVersion, profiles_, &why)) {
            runs_->note(QStringLiteral("Could not remember the programs your computers already use: %1").arg(why), EventKind::Failure);
        }
    }
    storeMessage_ = !warning.isEmpty();
    if (storeWatch_) storeWatch_->rearm();
    // A refusal needs no message box: the whole window explains it.
    if (loaded.ok && !quietly && !warning.isEmpty()) {
        if (isVisible()) {
            showError(QStringLiteral("About your saved computers"), warning);
        } else {
            pendingWarnings_ = warning;  // shown as soon as the window appears, see showEvent
        }
    }
    refreshList(quietly);
}

// Someone else wrote the store, and nothing is going on here.
void MainWindow::onStoreChangedOutside() {
    const std::vector<Profile> before = profiles_;
    const bool wasRefused = !storeRefusal_.isEmpty();
    reloadFromStore(true);
    forgetChangedSince(before);
    if (!storeRefusal_.isEmpty() || wasRefused) return;  // the window has changed altogether and says why
    const QString line = QStringLiteral("The saved computers were changed outside WakeDeck; the list was read again");
    if (storeMessage_) {
        runs_->tell(line, QStringLiteral("Your computers were changed outside WakeDeck. Some could not be read; a copy of the file was kept."));
    } else {
        runs_->tell(line, QStringLiteral("Your computers were changed outside WakeDeck. This is the new list."));
    }
}

// What was seen of a computer that is a different one now says nothing any more.
void MainWindow::forgetChangedSince(const std::vector<Profile>& before) {
    for (const Profile& old : before) {
        if (sameSettings(&old, findProfile(profiles_, old.name))) continue;
        runs_->computerChanged(old.name, old.name);
        rememberSeen(old.name, std::nullopt);
    }
}

void MainWindow::showEvent(QShowEvent* event) {
    QMainWindow::showEvent(event);
    if (pendingWarnings_.isEmpty()) return;
    const QString text = pendingWarnings_;
    pendingWarnings_.clear();
    refreshDetails();
    QTimer::singleShot(0, this, [this, text] { QMessageBox::warning(this, QStringLiteral("About your saved computers"), text); });
}

void MainWindow::refreshList(bool keepRun) {
    const QString previous = profileNameAt(list_->currentRow());
    const bool hadRows = list_->count() > 0;
    rebuildingList_ = true;
    list_->clear();
    for (const Profile& profile : profiles_) {
        auto* item = new QListWidgetItem(list_);
        item->setData(Qt::UserRole, profile.name);
    }
    refreshListTexts();
    int row = 0;
    for (int i = 0; i < list_->count(); ++i) {
        if (sameProfileName(profileNameAt(i), previous)) row = i;
    }
    if (list_->count() > 0) list_->setCurrentRow(row);
    rebuildingList_ = false;
    const Profile* now = currentProfile();
    const bool stillAbout = keepRun && now && sameProfileName(now->name, runs_->state().computer);
    if (!stillAbout && !isRunning() && (hadRows || now)) runs_->clear();
    refreshDetails();
    updateDockMenu();
    updateDockApps();
}

QString MainWindow::profileNameAt(int row) const {
    if (row < 0 || row >= list_->count()) return {};
    auto* item = list_->item(row);
    if (!item) return {};
    const QVariant data = item->data(Qt::UserRole);
    return data.isValid() && !data.toString().isEmpty() ? data.toString() : item->text();
}

void MainWindow::refreshDetails() {
    const Profile* profile = currentProfile();
    const bool have = profile != nullptr;
    computerView_->setVisible(have);
    welcome_->setVisible(!have);
    sidebar_->setVisible(have);  // an empty list beside a welcome would only ask questions
    if (!have) {
        if (storeRefusal_.isEmpty()) {
            welcome_->showWelcome(pendingWarnings_);
        } else {
            QString path = store_.path();
            const QString home = QDir::homePath() + QLatin1Char('/');
            if (path.startsWith(home)) path = QStringLiteral("~/") + path.mid(home.size());
            welcome_->showRefusal(storeIsNewer_, path, storeRefusal_);
        }
        refreshClientNames();
        refreshActions();
        return;
    }
    header_->setComputer(profile->name);
    refreshPlayChoices();
    refreshClientNames();
    details_->setSettings(QStringLiteral("%1, every %2 s for up to %3")
                              .arg(describe(profile->check), QString::number(profile->pollIntervalMs / 1000.0),
                                   formatDuration(profile->overallTimeoutMs)),
                          profile->wake ? QStringLiteral("%1; %2").arg(describe(*profile->wake), describeResend(*profile->wake))
                                        : QStringLiteral("none configured (always-on computer)"),
                          describe(profile->client), isLaunchMarked(profile->name));
    intro_->setText(connectSentence(*profile));
    notes_->setText(profile->notes);
    notesRow_->setVisible(!profile->notes.trimmed().isEmpty());
    drawRun();
}

// "Open Moonlight" wherever the item stands; without a computer or a client, "Open App".
void MainWindow::refreshClientNames() {
    const Profile* profile = currentProfile();
    const QString client = profile ? clientName(*profile) : QString();
    const QString text = QStringLiteral("Open %1").arg(client.isEmpty() ? QStringLiteral("App") : escapedForButton(client));
    openClientAction_->setText(QLatin1Char('&') + text);
    copyLinkOpenAction_->setText(text);
}

const Profile* MainWindow::currentProfile() const {
    const int row = list_->currentRow();
    if (row < 0 || row >= list_->count()) return nullptr;
    return findProfile(profiles_, profileNameAt(row));
}

int MainWindow::listCount() const {
    return list_->count();
}

bool MainWindow::storeWritable(QString* error) {
    if (storeRefusal_.isEmpty()) return true;
    const QString why = QStringLiteral("Nothing was changed, because the saved computers could not be read: %1").arg(storeRefusal_);
    if (error) *error = why;
    showError(QStringLiteral("Could not save the computers"), why);
    return false;
}

MainWindow::Saved MainWindow::trySave(QString* error) {
    QString why;
    const std::vector<Profile> mine = profiles_;
    const ProfileStore::SaveResult result = store_.save(profiles_, &why);
    if (result) {
        if (storeWatch_) storeWatch_->rearm();
        return Saved::Yes;
    }
    if (error) *error = why;
    if (result.conflict()) {
        reloadFromStore(true);
        forgetChangedSince(mine);
        return Saved::Conflict;
    }
    showError(QStringLiteral("Could not save the computers"), why);
    reloadFromStore();  // memory and list go back to what the file really holds
    return Saved::No;
}

bool MainWindow::saveProfiles(QString* error) {
    const Saved saved = trySave(error);
    if (saved == Saved::Conflict) {
        const QString why = QStringLiteral("Your computers were changed outside WakeDeck at the same time, so this was not done. "
                                           "The list is up to date now: please try again.");
        if (error) *error = why;
        showError(QStringLiteral("Your computers had changed"), why);
    }
    return saved == Saved::Yes;
}

bool MainWindow::keepTyped(Profile typed, const QString& replaced, const std::vector<Profile>& before, QString* error) {
    if (!storeWritable(error)) return false;
    // The computer the change replaces, and one that already has its new name.
    const auto asBefore = [this, &before](const QString& name) { return sameSettings(findProfile(before, name), findProfile(profiles_, name)); };
    const QString wanted = typed.name;
    const bool sameChange = asBefore(replaced) && asBefore(wanted);
    if (sameChange) {
        const bool kept = findProfile(profiles_, replaced) ? updateProfile(replaced, std::move(typed), error) : addProfile(std::move(typed), error);
        if (kept) {
            runs_->tell(QStringLiteral("The saved computers had been changed outside WakeDeck; %1 was saved into the new list").arg(wanted),
                        QStringLiteral("Your computers had been changed outside WakeDeck too. Both changes were kept."));
        }
        return kept;
    }
    if (findProfile(profiles_, wanted)) typed.name = suggestedDuplicateName(profiles_, wanted);
    const QString name = typed.name;
    if (!addProfile(std::move(typed), error)) return false;
    runs_->tell(QStringLiteral("%1 had been changed outside WakeDeck too; what was typed here was saved as %2").arg(wanted, name),
                QStringLiteral("This computer had been changed outside WakeDeck too. What you typed was saved as \"%1\".").arg(name));
    return true;
}

bool MainWindow::addProfile(Profile profile, QString* error) {
    if (!storeWritable(error)) return false;
    const QString name = profile.name;
    const bool replacing = findProfile(profiles_, name) != nullptr;
    const std::vector<Profile> before = profiles_;
    upsertProfile(profiles_, profile);
    const Saved saved = trySave(error);
    if (saved == Saved::Conflict) return keepTyped(std::move(profile), name, before, error);
    if (saved != Saved::Yes) return false;
    if (replacing) {
        forgetResults(name, name);
        moveLaunchMark(name, name);
    }
    refreshList();
    selectProfile(name);
    return true;
}

bool MainWindow::removeCurrentProfile(QString* error) {
    const Profile* profile = currentProfile();
    if (!profile || !storeWritable(error)) return false;
    const QString name = profile->name;  // a copy: the element itself is about to go
    removeProfile(profiles_, name);
    if (!saveProfiles(error)) return false;
    runs_->computerRemoved(name);
    rememberSeen(name, std::nullopt);
    forgetLaunchMark(name);
    refreshList();
    return true;
}

bool MainWindow::loadExample(QString* error) {
    if (!storeWritable(error)) return false;
    QString why;
    const auto example = ProfileStore::readProfileFile(QLatin1String(kExampleResource), &why);
    if (!example) {
        if (error) *error = why;
        return false;
    }
    return addProfile(*example, error);
}

void MainWindow::selectProfile(const QString& name) {
    for (int i = 0; i < list_->count(); ++i) {
        if (sameProfileName(profileNameAt(i), name)) {
            list_->setCurrentRow(i);
            return;
        }
    }
}

void MainWindow::approveTyped(const Profile* before, const Profile& after) {
    QString why;
    if (!approvals().approveTyped(before, after, &why)) {
        runs_->tell(QStringLiteral("Could not remember that you allow its programs: %1").arg(why));
    }
}

void MainWindow::setUpComputer() {
    cancelLaunchCountdown();
    if (isRunning()) return;
    if (!storeWritable(nullptr)) return;
    SetupReaders readers;
    readers.moonlight = moonlightReader_;
    readers.homeDevices = homeDeviceFinder_;
    readers.factoriesFor = runs_->factories();
    // The user typed the wake command in the assistant, so testing or saving it
    // means yes. If this cannot be written, WakeDeck asks at the first run.
    readers.approve = [this](const Profile& pc) { approveTyped(nullptr, pc); };
    QStringList names;
    for (const Profile& profile : profiles_) names << profile.name;
    SetupAssistant assistant(std::move(readers), names, this);
    if (assistant.exec() != QDialog::Accepted) return;
    if (addProfile(assistant.result())) approveTyped(nullptr, assistant.result());
}

void MainWindow::addNew() {
    cancelLaunchCountdown();
    if (isRunning()) return;
    if (!storeWritable(nullptr)) return;
    Profile blank;
    ProfileEditorDialog dialog(blank, true, this);
    dialog.setMoonlightReader(moonlightReader_);
    dialog.setApprovals(approvals());
    dialog.setHomeDeviceFinder(homeDeviceFinder_);
    if (dialog.exec() == QDialog::Accepted && addProfile(dialog.result())) approveTyped(nullptr, dialog.result());
}

void MainWindow::editCurrent() {
    cancelLaunchCountdown();
    const Profile* profile = currentProfile();
    if (!profile || isRunning()) return;
    const QString oldName = profile->name;
    const Profile before = *profile;
    ProfileEditorDialog dialog(before, false, this);
    dialog.setApprovals(approvals());
    dialog.setMoonlightReader(moonlightReader_);
    dialog.setHomeDeviceFinder(homeDeviceFinder_);
    if (dialog.exec() != QDialog::Accepted) return;
    Profile edited = dialog.result();
    if (!sameProfileName(edited.name, oldName)) {
        if (findProfile(profiles_, edited.name)) {
            const auto answer = QMessageBox::question(
                this, QStringLiteral("Replace computer"),
                QStringLiteral("Another computer is already called \"%1\". Replace it?").arg(edited.name));
            if (answer != QMessageBox::Yes) return;
        }
    }
    if (updateProfile(oldName, edited)) approveTyped(&before, edited);
}

void MainWindow::duplicateCurrent() {
    cancelLaunchCountdown();
    const Profile* current = currentProfile();
    if (!current || !storeWritable(nullptr) || isRunning()) return;
    Profile clone = *current;
    clone.name = suggestedDuplicateName(profiles_, current->name);
    ProfileEditorDialog dialog(clone, false, this);
    dialog.setApprovals(approvals());
    dialog.setMoonlightReader(moonlightReader_);
    dialog.setHomeDeviceFinder(homeDeviceFinder_);
    if (dialog.exec() == QDialog::Accepted) {
        Profile edited = dialog.result();
        if (findProfile(profiles_, edited.name)) {
            const auto answer = QMessageBox::question(
                this, QStringLiteral("Computer already exists"),
                QStringLiteral("A computer called \"%1\" already exists. Replace it?").arg(edited.name));
            if (answer != QMessageBox::Yes) return;
        }
        if (addProfile(edited)) approveTyped(&clone, edited);
    }
}

bool MainWindow::duplicateProfile(const QString& sourceName, const QString& newName, QString* error) {
    if (!storeWritable(error)) return false;
    const Profile* source = findProfile(profiles_, sourceName);
    if (!source) {
        if (error) *error = QStringLiteral("Computer \"%1\" was not found").arg(sourceName);
        return false;
    }
    const QString targetName = newName.isEmpty() ? suggestedDuplicateName(profiles_, sourceName) : newName;
    Profile copy = *source;
    copy.name = targetName;
    return addProfile(std::move(copy), error);
}

bool MainWindow::moveCurrentProfile(int delta, QString* error) {
    if (!storeWritable(error) || isRunning()) return false;
    const int row = list_->currentRow();
    if (row < 0 || row >= static_cast<int>(profiles_.size())) return false;
    const int targetRow = row + delta;
    if (targetRow < 0 || targetRow >= static_cast<int>(profiles_.size())) return false;
    const QString name = profileNameAt(row);
    if (!moveProfile(profiles_, name, static_cast<std::size_t>(targetRow))) return false;
    if (!saveProfiles(error)) return false;
    refreshList();
    selectProfile(name);
    return true;
}

bool MainWindow::updateProfile(const QString& oldName, Profile edited, QString* error) {
    if (!storeWritable(error)) return false;
    const auto it = std::find_if(profiles_.begin(), profiles_.end(),
                                 [&oldName](const Profile& p) { return sameProfileName(p.name, oldName); });
    if (it == profiles_.end()) {
        if (error) *error = QStringLiteral("Computer \"%1\" was not found").arg(oldName);
        return false;
    }
    const std::vector<Profile> before = profiles_;
    std::size_t oldIndex = static_cast<std::size_t>(std::distance(profiles_.begin(), it));
    const QString newName = edited.name;
    if (!sameProfileName(newName, oldName)) {
        const auto rep = std::find_if(profiles_.begin(), profiles_.end(),
                                      [&newName](const Profile& p) { return sameProfileName(p.name, newName); });
        if (rep != profiles_.end()) {
            const std::size_t repIndex = static_cast<std::size_t>(std::distance(profiles_.begin(), rep));
            profiles_.erase(rep);
            if (repIndex < oldIndex) {
                --oldIndex;
            }
        }
    }
    profiles_[oldIndex] = edited;
    const Saved saved = trySave(error);
    if (saved == Saved::Conflict) return keepTyped(std::move(edited), oldName, before, error);
    if (saved != Saved::Yes) return false;
    forgetResults(oldName, newName);
    moveLaunchMark(oldName, newName);  // also a change of case only
    refreshList();
    selectProfile(newName);
    return true;
}

void MainWindow::deleteCurrent() {
    cancelLaunchCountdown();
    const Profile* profile = currentProfile();
    if (!profile || isRunning()) return;
    const auto answer = QMessageBox::question(this, QStringLiteral("Delete computer"),
                                              QStringLiteral("Delete \"%1\"? This cannot be undone.").arg(profile->name));
    if (answer == QMessageBox::Yes) removeCurrentProfile();
}

void MainWindow::importProfile() {
    cancelLaunchCountdown();
    if (isRunning()) return;
    if (!storeWritable(nullptr)) return;
    const QString file = QFileDialog::getOpenFileName(this, QStringLiteral("Import a profile"), QString(),
                                                      QStringLiteral("WakeDeck profiles (*.json);;All files (*)"));
    if (file.isEmpty()) return;
    QString error;
    const auto profile = ProfileStore::readProfileFile(file, &error);
    if (!profile) {
        showError(QStringLiteral("Could not import the profile"), error);
        return;
    }
    if (findProfile(profiles_, profile->name)) {
        const auto answer = QMessageBox::question(this, QStringLiteral("Replace computer"),
                                                  QStringLiteral("\"%1\" already exists. Replace it?").arg(profile->name));
        if (answer != QMessageBox::Yes) return;
    }
    addProfile(*profile);
}

void MainWindow::exportCurrent() {
    cancelLaunchCountdown();
    if (isRunning()) return;
    const Profile* profile = currentProfile();
    if (!profile) return;
    const QString suggested = QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation) + QLatin1Char('/') +
                              profile->name + QStringLiteral(".json");
    const QString file = QFileDialog::getSaveFileName(this, QStringLiteral("Export the profile"), suggested,
                                                      QStringLiteral("WakeDeck profiles (*.json)"));
    if (file.isEmpty()) return;
    QString error;
    if (!ProfileStore::writeProfileFile(*profile, file, &error)) showError(QStringLiteral("Could not export the profile"), error);
}

int MainWindow::importMoonlightHosts(const std::vector<MoonlightHost>& hosts, bool replaceExisting, QString* error) {
    if (!storeWritable(error)) return -1;
    int imported = 0;
    QStringList replacedNames;
    for (const auto& h : hosts) {
        Profile p = h.toProfile();
        auto it = std::find_if(profiles_.begin(), profiles_.end(),
                               [&p](const Profile& existing) { return sameProfileName(existing.name, p.name); });
        if (it != profiles_.end()) {
            if (replaceExisting) {
                replacedNames.append(p.name);
                *it = std::move(p);
                ++imported;
            }
        } else {
            profiles_.push_back(std::move(p));
            ++imported;
        }
    }
    if (imported > 0) {
        if (!saveProfiles(error)) return -1;
        for (const QString& name : replacedNames) {
            forgetResults(name, name);
            moveLaunchMark(name, name);
        }
        refreshList();
    }
    return imported;
}

void MainWindow::importMoonlight() {
    cancelLaunchCountdown();
    if (isRunning()) return;
    if (!storeWritable(nullptr)) return;
    const auto result = moonlightReader_ ? moonlightReader_() : readMoonlightFile();
    if (!result.ok || result.hosts.empty()) {
        showError(QStringLiteral("Could not import from Moonlight"),
                  result.error.isEmpty() ? QStringLiteral("No computers found in Moonlight preferences.") : result.error);
        return;
    }

    QDialog dlg(this);
    dlg.setWindowTitle(QStringLiteral("Import from Moonlight"));
    auto* layout = new QVBoxLayout(&dlg);
    auto* hint = new QLabel(QStringLiteral("Select computers to import from Moonlight:"), &dlg);
    layout->addWidget(hint);

    auto* list = new QListWidget(&dlg);
    for (std::size_t i = 0; i < result.hosts.size(); ++i) {
        const auto& h = result.hosts[i];
        QString desc = h.name + QStringLiteral(" (") + h.preferredHost() + QStringLiteral(")");
        auto* item = new QListWidgetItem(desc, list);
        item->setFlags(item->flags() | Qt::ItemIsUserCheckable);
        item->setCheckState(Qt::Checked);
        item->setData(Qt::UserRole, static_cast<int>(i));
    }
    layout->addWidget(list);

    auto* replaceCheck = new QCheckBox(QStringLiteral("Replace existing computers with the same name"), &dlg);
    replaceCheck->setChecked(false);
    layout->addWidget(replaceCheck);

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dlg);
    connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
    layout->addWidget(buttons);

    if (dlg.exec() == QDialog::Accepted) {
        std::vector<MoonlightHost> selected;
        for (int row = 0; row < list->count(); ++row) {
            auto* item = list->item(row);
            if (item && item->checkState() == Qt::Checked) {
                const int idx = item->data(Qt::UserRole).toInt();
                if (idx >= 0 && idx < static_cast<int>(result.hosts.size())) {
                    selected.push_back(result.hosts[static_cast<std::size_t>(idx)]);
                }
            }
        }
        if (!selected.empty()) {
            QString error;
            const int imported = importMoonlightHosts(selected, replaceCheck->isChecked(), &error);
            if (imported < 0) {
                showError(QStringLiteral("Could not import"), error);
            } else {
                runs_->tell(QStringLiteral("Imported %1 computer(s) from Moonlight").arg(imported),
                            imported == 1 ? QStringLiteral("1 computer was imported from Moonlight.")
                                          : QStringLiteral("%1 computers were imported from Moonlight.").arg(imported));
            }
        }
    }
}

void MainWindow::setDockMenu(std::unique_ptr<DockMenu> dockMenu) {
    dockMenu_ = std::move(dockMenu);
    if (dockMenu_) {
        connect(dockMenu_.get(), &DockMenu::connectRequested, this, [this](const QString& name) {
            if (QApplication::activeModalWidget()) return;
            const RunOptions options{runs_->cancelCountdown()};
            if (isRunning() || !findProfile(profiles_, name)) return;
            selectProfile(name);
            start(UrlAction::Connect, options);
        });
        connect(dockMenu_.get(), &DockMenu::appRequested, this, [this](const QString& name, const QString& app) {
            if (QApplication::activeModalWidget()) return;
            const RunOptions options{runs_->cancelCountdown(), app};
            const Profile* profile = findProfile(profiles_, name);
            if (isRunning() || !profile) return;
            const QString refused = runs_->optionsError(*profile, options);
            if (!refused.isEmpty()) {
                showError(QStringLiteral("Cannot open this app"), refused);
                return;
            }
            selectProfile(name);
            start(UrlAction::Connect, options);
        });
        updateDockApps();
        connect(dockMenu_.get(), &DockMenu::cancelRequested, this, [this] {
            cancelRun();
        });
        updateDockMenu();
    }
}

void MainWindow::updateDockApps() {
    if (!dockMenu_ || !dockMenu_->wantsApps()) return;
    const Profile* profile = findProfile(profiles_, connectOnLaunchName());
    QStringList apps = profile ? runs_->appsFor(*profile) : QStringList();
    if (profile && profile->client.streams()) apps.removeAll(profile->client.appName);  // the computer's own item opens it
    dockMenu_->setApps(profile ? profile->name : QString(), apps);
}

void MainWindow::updateDockMenu() {
    if (!dockMenu_) return;
    QStringList names;
    names.reserve(static_cast<int>(profiles_.size()));
    for (const auto& p : profiles_) names << p.name;
    dockMenu_->setState(names, isRunning(), runs_->state().computer, isRunning() && runs_->actionsFor(nullptr).cancel);
}

bool MainWindow::openUrl(const QUrl& url, QString* error) {
    // A link wins over Connect on Launch: it ends a countdown, and one that
    // arrives first means the countdown never starts.
    linkHandled_ = true;
    if (QApplication::activeModalWidget()) {
        const QString why = QStringLiteral("Close the dialog before opening a WakeDeck link.");
        if (error) *error = why;
        runs_->tell(why);
        return false;
    }
    RunOptions options{runs_->cancelCountdown()};
    QString parseError;
    const auto cmd = parseWakeDeckUrl(url, &parseError);
    if (!cmd) {
        if (error) *error = parseError;
        showError(QStringLiteral("Could not open link"), parseError);
        return false;
    }
    if (isRunning()) {
        const QString busyMsg = QStringLiteral("Another run is already in progress. Cancel it or wait for it to finish.");
        if (error) *error = busyMsg;
        showError(QStringLiteral("WakeDeck is busy"), busyMsg);
        return false;
    }
    const Profile* profile = findProfile(profiles_, cmd->profileName);
    if (!profile) {
        const QString notFound = QStringLiteral("Computer \"%1\" was not found.").arg(cmd->profileName);
        if (error) *error = notFound;
        showError(QStringLiteral("Computer not found"), notFound);
        return false;
    }
    if (cmd->action == UrlAction::Wake && !profile->wake.has_value()) {
        const QString noWake = QStringLiteral("Computer \"%1\" has waking switched off.").arg(cmd->profileName);
        if (error) *error = noWake;
        showError(QStringLiteral("Cannot wake"), noWake);
        return false;
    }
    if (cmd->action == UrlAction::Open && profile->client.preset == ClientConfig::Preset::None) {
        const QString noClient = QStringLiteral("Computer \"%1\" has no client configured.").arg(cmd->profileName);
        if (error) *error = noClient;
        showError(QStringLiteral("Cannot open client"), noClient);
        return false;
    }
    options.app = cmd->app;
    if (!cmd->quality.isEmpty()) options.quality = cmd->quality;
    const QString refused = runs_->optionsError(*profile, options);
    if (!refused.isEmpty()) {
        if (error) *error = refused;
        showError(QStringLiteral("Could not open link"), refused);
        return false;
    }
    selectProfile(profile->name);
    start(cmd->action, options);
    return true;
}

QString MainWindow::profileCheckBadge(const QString& name) const {
    const auto badge = runs_->badge(name);
    return badge ? badge->text() : QString();
}

// ---- Runs -------------------------------------------------------------------

// The one place that enables, disables and shows the buttons and menu items.
void MainWindow::refreshActions() {
    const Profile* profile = currentProfile();
    const RunActions can = runs_->actionsFor(profile);
    const bool have = profile != nullptr;
    const bool canEdit = can.changeComputers && storeRefusal_.isEmpty();
    header_->setActions(can);
    header_->setActionsShown(!can.answerOpenApp && !can.quitNow && question_->question().escapeButton.isEmpty());
    offerMoreTime();
    sidebar_->addButton()->setEnabled(canEdit);
    // A locked list would hand its focus to whatever comes next. It gets it
    // back afterwards, unless the user has moved on meanwhile.
    if (!can.changeComputers && focusWidget() == list_) {
        listHadFocus_ = true;
        list_->clearFocus();
    }
    list_->setEnabled(can.changeComputers);
    if (can.changeComputers && listHadFocus_) {
        listHadFocus_ = false;
        if (!focusWidget()) list_->setFocus();
    }
    list_->setDragDropMode(canEdit ? QAbstractItemView::InternalMove : QAbstractItemView::NoDragDrop);

    const int row = list_->currentRow();
    setUpAction_->setEnabled(canEdit);
    newAction_->setEnabled(canEdit);
    editAction_->setEnabled(canEdit && have);
    duplicateAction_->setEnabled(canEdit && have);
    deleteAction_->setEnabled(canEdit && have);
    moveUpAction_->setEnabled(canEdit && have && row > 0);
    moveDownAction_->setEnabled(canEdit && have && row >= 0 && row < list_->count() - 1);
    importProfileAction_->setEnabled(canEdit);
    importMoonlightAction_->setEnabled(canEdit);
    exportProfileAction_->setEnabled(can.changeComputers && have);
    loadExampleAction_->setEnabled(canEdit);
    wakeConnectAction_->setEnabled(can.connect);
    checkNowAction_->setEnabled(can.check);
    readinessAction_->setEnabled(can.check);
    checkAllAction_->setEnabled(can.checkAll && !profiles_.empty());
    wakeOnlyAction_->setEnabled(can.wake);
    openClientAction_->setEnabled(can.open);
    cancelRunAction_->setEnabled(can.cancel);
    connectOnLaunchAction_->setEnabled(have);
    connectOnLaunchAction_->setChecked(have && isLaunchMarked(profile->name));
    // The same two cases in which opening such a link is refused.
    copyLinkMenu_->setEnabled(have);
    copyLinkMenu_->menuAction()->setEnabled(have);
    copyLinkWakeAction_->setEnabled(have && profile->wake.has_value());
    copyLinkOpenAction_->setEnabled(have && profile->client.preset != ClientConfig::Preset::None);
    updateDockMenu();
}

void MainWindow::drawRun() {
    const RunState& state = runs_->state();
    details_->setFacts(state.wakeStatus, state.serviceStatus);
    const bool notOpened = runs_->actionsFor(currentProfile()).locateClient;
    if (!notOpened) {
        clientMissing_ = false;
    } else if (explanation_->isHidden() && currentProfile()) {
        clientMissing_ = outside_.clientMissing(*currentProfile());
    }
    steps_->showRun(state, facts());
    drawIntro();
    drawStateLine();
    drawExplanation();
    refreshListTexts();
    refreshActions();
}

RunFacts MainWindow::facts() const {
    const Profile* profile = currentProfile();
    RunFacts known = profile ? runFacts(*profile, runs_->timeline(), clientMissing_) : RunFacts{};
    known.awakeWithoutService = runs_->state().awakeButSilent;
    return known;
}

// What Connect is going to do, until there is something to say about what it did.
void MainWindow::drawIntro() {
    intro_->setVisible(steps_->isHidden() && !question_->isAsking() && !runs_->state().afterPlay);
}

// Not from the start: most waits need no more time.
void MainWindow::offerMoreTime() {
    const std::optional<WaitProgress>& progress = runs_->state().progress;
    header_->setMoreTimeOffered(runs_->actionsFor(currentProfile()).keepWaiting && progress && progress->late);
}

void MainWindow::drawClocks() {
    offerMoreTime();
    drawStateLine();
    steps_->showClocks(runs_->state());
}

void MainWindow::drawStateLine() {
    if (question_->isAsking() && !question_->question().stateText.isEmpty()) {
        header_->setStateLine(question_->question().stateGlyph, question_->question().stateText);
        return;
    }
    const RunState& state = runs_->state();
    if (state.afterPlay && state.phase == RunPhase::Finished) {
        const Glyph glyph = state.afterPlay->active && !state.afterPlay->result ? Glyph::Busy
                          : state.afterPlay->result == AfterPlayResult::AsleepProbably ? Glyph::Done : Glyph::Attention;
        header_->setStateLine(glyph, state.headline);
        return;
    }
    const Profile* profile = currentProfile();
    const StateLine line = stateLine(runs_->state(), profile ? seen(profile->name) : std::nullopt, facts());
    header_->setStateLine(line.glyph, line.text);
}

void MainWindow::drawExplanation() {
    const RunState& state = runs_->state();
    const RunActions can = runs_->actionsFor(currentProfile());
    const RunFacts known = facts();
    std::vector<PanelAction> actions;
    if ((state.outcome == Outcome::TailscaleOff || state.tailscaleStopped) && !outside_.tailscaleApp().isEmpty()) {
        actions.push_back({kOpenTailscale, QStringLiteral("Open Tailscale"), QStringLiteral("Opens the Tailscale app, where you can turn it on"), true});
    }
    if (can.locateClient) {
        const Profile* profile = currentProfile();
        actions.push_back({kLocate, QStringLiteral("Locate %1…").arg(known.client.isEmpty() ? QStringLiteral("the app") : known.client),
                           QStringLiteral("Choose the application to open"), known.clientMissing});
        if (known.clientMissing && profile && profile->client.preset == ClientConfig::Preset::Moonlight) {
            actions.push_back({kGetMoonlight, QStringLiteral("Get Moonlight"), QStringLiteral("Opens Moonlight's web page in your browser")});
        }
    }
    if (can.openTerminal) {
        actions.push_back({QStringLiteral("terminal"), QStringLiteral("Open Terminal"),
                           QStringLiteral("Open an SSH connection to this PC without running a command")});
    }
    if (can.copyRestartCommand) {
        actions.push_back({QStringLiteral("restart"), QStringLiteral("Copy command"),
                           QStringLiteral("Copy the PowerShell command to restart Sunshine as an administrator")});
    }
    actions.push_back({kCopyDetails, QStringLiteral("Copy details"), QStringLiteral("Copies this text and the timeline, to ask someone for help")});
    const QString text = whatHappened(state, known);
    const bool appears = explanation_->isHidden() && !text.isEmpty();
    explanation_->setContent(text, actions);
    details_->setExplanation(state.explanation);
    // One large button, which says what it does now, and quiet while another one is the way on.
    header_->setRetrying(can.tryAgain && state.kind == RunKind::Connect);
    header_->setConnectQuiet(question_->isAsking() || (!text.isEmpty() && actions.front().prominent));
    if (appears) scrollTo(explanation_);
}

void MainWindow::onExplanationAction(const QString& id) {
    if (id == kLocate) locateClient();
    if (id == kGetMoonlight) outside_.open(kMoonlightPage);
    if (id == kOpenTailscale) outside_.open(QUrl::fromLocalFile(outside_.tailscaleApp()));
    if (id == QLatin1String("terminal") && !runs_->openTerminal()) header_->setNotice(QStringLiteral("Could not open the SSH connection."));
    if (id == QLatin1String("restart")) {
        header_->setNotice(runs_->copyRestartCommand() ? QStringLiteral("Command copied. Run it in PowerShell as an administrator on the PC.")
                                                       : QStringLiteral("Could not copy the command."));
    }
    if (id == kCopyDetails) copyDetails();
}

void MainWindow::copyDetails() {
    QApplication::clipboard()->setText(whatHappenedText() + QStringLiteral("\n\n") + timelineTexts().join(QLatin1Char('\n')) +
                                       QStringLiteral("\n\n") + explanationText());
}

// The computer was edited, replaced or renamed: what was seen may not hold any more.
void MainWindow::forgetResults(const QString& oldName, const QString& newName) {
    runs_->computerChanged(oldName, newName);
    rememberSeen(oldName, std::nullopt);
    rememberSeen(newName, std::nullopt);
}

std::optional<CheckBadge> MainWindow::seen(const QString& name) const {
    for (const auto& [computer, result] : seen_) {
        if (sameProfileName(computer, name)) return result;
    }
    return std::nullopt;
}

void MainWindow::rememberSeen(const QString& name, std::optional<CheckBadge> result) {
    for (auto it = seen_.begin(); it != seen_.end();) it = sameProfileName(it->first, name) ? seen_.erase(it) : std::next(it);
    if (result) seen_[name] = *result;
    refreshListTexts();
    drawStateLine();
}

// Every way to start something for the selected computer ends here. When it
// cannot start, a Connect on Launch countdown still ends: the user chose to act.
void MainWindow::start(UrlAction action, const RunOptions& options) {
    const Profile* profile = currentProfile();
    bool started = false;
    if (profile) {
        switch (action) {
        case UrlAction::Connect: started = runs_->connectTo(*profile, options); break;
        case UrlAction::Check: started = runs_->checkOnly(*profile, options); break;
        case UrlAction::Wake: started = runs_->wakeOnly(*profile, options); break;
        case UrlAction::Open: started = runs_->openClient(*profile, options); break;
        }
    }
    if (!started) cancelLaunchCountdown();
}

void MainWindow::refreshPlayChoices() {
    const Profile* pc = currentProfile();
    std::vector<PanelAction> choices;
    QStringList qualities;
    if (pc && pc->client.preset == ClientConfig::Preset::Moonlight) {
        for (const QString& name : runs_->appsFor(*pc)) {
            if (pc->client.streams() && name.compare(pc->client.appName, Qt::CaseInsensitive) == 0) continue;
            choices.push_back({name, name, QStringLiteral("Connect and stream %1 this time").arg(name)});
        }
        for (const auto& quality : pc->client.qualities) qualities << quality.name;
    }
    header_->setConnectChoices(choices);
    const auto* selected = pc ? pc->client.selectedQuality() : nullptr;
    header_->setQualities(qualities, selected ? selected->name : QString());
}

void MainWindow::startFromWindow(UrlAction action, const QString& app) {
    const Profile* pc = currentProfile();
    if (!pc || isRunning()) return;
    RunOptions options;
    options.app = app;
    if (!pc->client.qualities.empty()) options.quality = header_->selectedQuality();
    const QString error = runs_->optionsError(*pc, options);
    if (!error.isEmpty()) {
        cancelLaunchCountdown();
        runs_->tell(error);
        refreshPlayChoices();
        return;
    }
    start(action, options);
    // Leave the triggering menu action alive until Qt has finished dispatching it.
    header_->resetQuality();
}

void MainWindow::startWakeAndConnect() { startFromWindow(UrlAction::Connect); }
void MainWindow::startCheckOnly() { start(UrlAction::Check); }
void MainWindow::startWakeOnly() { start(UrlAction::Wake); }
void MainWindow::startOpenClient() { startFromWindow(UrlAction::Open); }
void MainWindow::startCheckAll() { runs_->checkAll(profiles_); }

// ---- Quit when the client closes ----------------------------------------------

bool MainWindow::quitWhenClientCloses() const {
    return quitWhenClientClosesAction_->isChecked();
}

void MainWindow::setQuitWhenClientCloses(bool on) {
    quitWhenClientClosesAction_->setChecked(on);  // toggled() saves it and stops a watch
}

bool MainWindow::isWatchingClient() const { return runs_->isWatchingClient(); }
qint64 MainWindow::watchedClientPid() const { return runs_->watchedClientPid(); }
qint64 MainWindow::ownedClientPid() const { return runs_->ownedClientPid(); }

void MainWindow::onQuitOptionToggled(bool on) {
    QSettings().setValue(QLatin1String(kQuitWhenClientClosesKey), on);
    runs_->setQuitWhenClientCloses(on);
}

void MainWindow::setStoreWatchDelaysMs(int settle, int retry) { storeWatch_->setDelaysMs(settle, retry); }
void MainWindow::keepWaiting() { runs_->keepWaiting(); }
void MainWindow::cancelRun() { runs_->cancel(); }

void MainWindow::quitApplication() {
    runs_->stopWatchingClient();
    runs_->shutDown();
    close();
    if (quitHook_) quitHook_();
}

void MainWindow::locateClient() {
    cancelLaunchCountdown();
    const Profile* profile = findProfile(profiles_, runs_->state().computer);  // the computer whose launch failed, never another one
    if (!profile || isRunning()) return;
    const QString start = profile->client.path.isEmpty() ? QStringLiteral("/Applications") : profile->client.path;
    const QString chosen = QFileDialog::getOpenFileName(this, QStringLiteral("Locate %1").arg(clientName(*profile)), start,
                                                        QStringLiteral("Applications (*.app);;All files (*)"));
    if (chosen.isEmpty()) return;
    Profile updated = *profile;
    updated.client.path = chosen;
    if (updated.client.preset == ClientConfig::Preset::None) updated.client.preset = ClientConfig::Preset::Custom;
    const Profile before = *profile;
    const QString client = clientName(updated);
    if (addProfile(updated)) {
        approveTyped(&before, updated);
        runs_->tell(QStringLiteral("Client path saved: %1").arg(chosen),
                    QStringLiteral("WakeDeck now knows where %1 is. Choose More ▸ Open %1 to try it.").arg(client));
    }
}

// ---- Notification and progress ------------------------------------------------

MainWindow::~MainWindow() {
    dockMenu_.reset();
    runs_.reset();  // before the widgets it is drawn on; the Dock icon goes back to normal
}

void MainWindow::closeEvent(QCloseEvent* event) {
    QMainWindow::closeEvent(event);
    if (!event->isAccepted()) return;
    runs_->shutDown();
}

void MainWindow::setNotifier(std::unique_ptr<Notifier> notifier) { runs_->setNotifier(std::move(notifier)); }
void MainWindow::setDockProgress(std::unique_ptr<DockProgress> dock) { runs_->setDockProgress(std::move(dock)); }

bool MainWindow::notifyWhenReady() const {
    return notifyWhenReadyAction_->isChecked();
}

void MainWindow::setNotifyWhenReady(bool on) {
    notifyWhenReadyAction_->setChecked(on);  // toggled() saves it
}

TimingHistory MainWindow::timingHistory() const { return runs_->history(); }

void MainWindow::setProgressIntervalMs(int ms) { runs_->setProgressIntervalMs(ms); }

bool MainWindow::progressVisible() const {
    return steps_->progressVisible();
}

QString MainWindow::progressText() const {
    return steps_->progressText();
}

int MainWindow::progressPermille() const {
    return steps_->progressPermille();
}

bool MainWindow::copyLink(UrlAction action, QString* error) {
    cancelLaunchCountdown();
    const Profile* profile = currentProfile();
    QString why;
    if (!profile) {
        why = QStringLiteral("Select a computer first.");
    } else if (action == UrlAction::Wake && !profile->wake) {
        why = QStringLiteral("Computer \"%1\" has waking switched off.").arg(profile->name);
    } else if (action == UrlAction::Open && profile->client.preset == ClientConfig::Preset::None) {
        why = QStringLiteral("Computer \"%1\" has no client configured.").arg(profile->name);
    }
    if (!why.isEmpty()) {
        if (error) *error = why;
        return false;
    }
    const QString link = formatWakeDeckUrl(action, profile->name).toString(QUrl::FullyEncoded);
    QApplication::clipboard()->setText(link);
    runs_->tell(QStringLiteral("Copied link: %1").arg(link), QStringLiteral("The link is on the clipboard."));
    return true;
}

// ---- Connect on Launch ----------------------------------------------------------

QString MainWindow::connectOnLaunchName() const {
    return QSettings().value(QLatin1String(kConnectOnLaunchKey)).toString();
}

bool MainWindow::isLaunchMarked(const QString& name) const {
    const QString marked = connectOnLaunchName();
    return !marked.isEmpty() && !name.isEmpty() && sameProfileName(marked, name);
}

bool MainWindow::setConnectOnLaunch(const QString& name) {
    if (name.trimmed().isEmpty()) {
        storeLaunchMark(QString());
        return true;
    }
    const Profile* profile = findProfile(profiles_, name.trimmed());
    if (!profile) return false;
    storeLaunchMark(profile->name);  // the computer's own spelling
    return true;
}

void MainWindow::storeLaunchMark(const QString& name) {
    QSettings settings;
    if (name.isEmpty()) {
        settings.remove(QLatin1String(kConnectOnLaunchKey));
    } else {
        settings.setValue(QLatin1String(kConnectOnLaunchKey), name);
    }
    // A countdown for a computer that is no longer the marked one ends here.
    if (isCountingDown() && !isLaunchMarked(runs_->countdownComputer())) cancelLaunchCountdown();
    refreshListTexts();
    refreshDetails();
    updateDockApps();
}

void MainWindow::forgetLaunchMark(const QString& name) {
    if (isLaunchMarked(name)) storeLaunchMark(QString());
}

void MainWindow::moveLaunchMark(const QString& from, const QString& to) {
    if (isLaunchMarked(from) && connectOnLaunchName() != to) storeLaunchMark(to);
}

QString MainWindow::listText(const QString& name) const {
    QString text = name;
    if (isLaunchMarked(name)) text += QStringLiteral(" · on launch");
    const QString badge = profileCheckBadge(name);
    if (!badge.isEmpty()) text += QStringLiteral(" — %1").arg(badge);
    return text;
}

void MainWindow::refreshListTexts() {
    for (int row = 0; row < list_->count(); ++row) {
        QListWidgetItem* item = list_->item(row);
        const QString name = profileNameAt(row);
        item->setText(listText(name));
        sidebar_->setStatus(item, computerStatus(name, runs_->state(), seen(name), isLaunchMarked(name)));
    }
}

QString MainWindow::onLaunchDetailsText() const {
    const Profile* profile = currentProfile();
    return profile && isLaunchMarked(profile->name) ? details_->onLaunchText() : QString();
}

void MainWindow::beginConnectOnLaunch() {
    if (launchBegun_) return;  // once per start of the app
    launchBegun_ = true;
    if (linkHandled_ || isRunning()) return;  // a wakedeck:// link came first: its action replaces the countdown
    const QString marked = connectOnLaunchName();
    if (marked.isEmpty()) return;
    if (storeMessage_) {
        // The saved computers need the user's attention first; the mark stays.
        runs_->tell(QStringLiteral("Connect on launch skipped: WakeDeck has a message about your saved computers"));
        return;
    }
    const Profile* profile = findProfile(profiles_, marked);
    if (!profile) {
        storeLaunchMark(QString());
        runs_->tell(QStringLiteral("Connect on launch: \"%1\" no longer exists; the mark was removed").arg(marked));
        return;
    }
    if (launchSkipHeld_ && launchSkipHeld_()) {
        runs_->tell(QStringLiteral("Connect on launch skipped (Option key held)"));
        return;
    }
    const QString name = profile->name;
    selectProfile(name);  // before the countdown: selecting another computer ends it
    runs_->startCountdown(name, launchCountdownMs_);
}

bool MainWindow::isCountingDown() const { return runs_->isCountingDown(); }
void MainWindow::cancelLaunchCountdown() { runs_->cancelCountdown(); }
QString MainWindow::launchCountdownText() const { return runs_->countdownText(); }

void MainWindow::onCountdownEnded(const QString& name, const TimelineEvent& line) {
    if (!isLaunchMarked(name) || !findProfile(profiles_, name)) return;
    selectProfile(name);
    start(UrlAction::Connect, RunOptions{line});
}

void MainWindow::setLaunchCountdownMs(int ms) {
    launchCountdownMs_ = std::max(0, ms);
}

// Return is the primary action of what is shown, Esc the way out of it. Both
// arrive here only when the control with the focus had no use for them.
void MainWindow::keyPressEvent(QKeyEvent* event) {
    const bool plain = (event->modifiers() & ~Qt::KeypadModifier) == Qt::NoModifier;
    bool used = false;
    if (plain && event->key() == Qt::Key_Escape) {
        used = question_->choose(question_->question().escapeButton) || runs_->cancel();
    } else if (plain && !event->isAutoRepeat() && (event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter)) {
        if (question_->isAsking()) {
            used = question_->choose(question_->question().returnButton);
        } else if (currentProfile()) {
            used = runs_->actionsFor(currentProfile()).connect;
            if (used) startWakeAndConnect();
        } else if (setUpAction_->isEnabled()) {
            used = true;
            setUpComputer();
        }
    }
    if (used) {
        event->accept();
    } else {
        QMainWindow::keyPressEvent(event);
    }
}

bool MainWindow::detailsShown() const { return details_->isOpen(); }
void MainWindow::setDetailsShown(bool shown) { details_->setOpen(shown); }

// ---- State for tests ----------------------------------------------------------

QStringList MainWindow::timelineTexts() const { return details_->timelineTexts(); }
QString MainWindow::wakeStatusText() const { return details_->wakeFact(); }
QString MainWindow::serviceStatusText() const { return details_->serviceFact(); }
QString MainWindow::explanationText() const { return runs_->state().explanation; }
QString MainWindow::whatHappenedText() const { return explanation_->text(); }
QString MainWindow::noticeText() const { return header_->notice(); }
bool MainWindow::explanationVisible() const { return !explanation_->isHidden(); }
bool MainWindow::locateOffered() const { return explanation_->offers(kLocate); }
QString MainWindow::wakeDetailsText() const { return details_->wakeSetting(); }

// ---- Help -------------------------------------------------------------------

QString MainWindow::howWakingWorksText() {
    QStringList paragraphs;
    paragraphs << QStringLiteral(
        "A wake request is a \"magic packet\": a small UDP message that holds the computer's MAC address sixteen "
        "times. A sleeping computer has no working network address, so the packet has to reach its own network "
        "segment, normally as a broadcast on that LAN, where the network card recognises it and powers the machine on.");
    paragraphs << QStringLiteral(
        "Same network: send to the network's broadcast address, for example 192.168.1.255, or choose \"Every local "
        "network this Mac is on\": WakeDeck then reads this Mac's network connections each time it sends and uses the "
        "broadcast address of every one that can broadcast, leaving out VPN tunnels. Most Wi-Fi adapters cannot wake a "
        "powered-off computer; Ethernet usually can.");
    paragraphs << QStringLiteral(
        "Sending again: while WakeDeck waits for the service it sends the whole wake request again every %1 seconds by "
        "default (\"Send again every\" in the editor), in case the first packets were missed, until the service "
        "answers, the time limit is reached or you cancel.")
                      .arg(WakeConfig::kDefaultResendSeconds);
    paragraphs << QStringLiteral(
        "From elsewhere: the internet and VPNs route packets to running hosts and do not carry LAN broadcasts, and a "
        "sleeping computer is not on your VPN at all. Something always on inside the home network has to emit the "
        "broadcast for you: a router with a wake feature or a port forward, or a small always-on device that relays "
        "the packet. WakeDeck sends to whatever destination you configure.");
    paragraphs << QStringLiteral(
        "Tailscale: when the address to check is a Tailscale one, WakeDeck runs Tailscale's own status command on this "
        "Mac and reads its answer; nothing is stored or sent anywhere. If Tailscale is off on this Mac, the run stops "
        "at once and says so. Otherwise the timeline says what Tailscale shows about the computer, and at a time-out "
        "the explanation adds what it shows then, in Tailscale's name: it can take a while to notice that a computer "
        "went to sleep.");
    paragraphs << QStringLiteral(
        "Learned time: WakeDeck remembers how long each computer took from the wake request to the service answering, "
        "and from then on says how long it usually takes, shows the progress against that time and notes when a run "
        "takes longer than usual. Only names and times are kept, beside your saved computers.");
    paragraphs << QStringLiteral(
        "WakeDeck always shows two separate facts: whether the wake request left this Mac, and whether the service "
        "answered. Only the second one means the computer is ready.");
    return paragraphs.join(QStringLiteral("\n\n"));
}

void MainWindow::showHowWakingWorks() {
    cancelLaunchCountdown();
    QMessageBox::information(this, QStringLiteral("How waking works"), howWakingWorksText());
}

void MainWindow::showAbout() {
    cancelLaunchCountdown();
    QMessageBox::about(this, QStringLiteral("About WakeDeck"),
                       QStringLiteral("<b>WakeDeck %1</b><br>Wake a computer, wait until its service is ready, open your "
                                      "client.<br><br>MIT License. Uses the Qt framework %2 under the GNU LGPL v3, "
                                      "linked dynamically. The licence texts and the notice on how to obtain Qt's "
                                      "source and replace its libraries are in WakeDeck.app/Contents/Resources/Licenses. "
                                      "Source code: <a href=\"https://github.com/MattB4906/wakedeck\">"
                                      "github.com/MattB4906/wakedeck</a>.")
                           .arg(QCoreApplication::applicationVersion(), QString::fromLatin1(qVersion())));
}

void MainWindow::showError(const QString& title, const QString& text) {
    if (!isVisible()) {
        // Tests and scripts: keep errors in the timeline instead of a modal box.
        runs_->note(QStringLiteral("%1: %2").arg(title, text), EventKind::Failure);
        return;
    }
    QMessageBox::warning(this, title, text);
}

}  // namespace wakedeck::app
