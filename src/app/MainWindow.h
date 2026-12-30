// MainWindow: the WakeDeck window. Saved computers on the left; on the right the
// selected one: its state in one line, the large Connect button, the steps of
// the run, what happened when something went wrong, and the exact details behind
// a toggle. Each part is a small widget of its own in window/ that only shows.
// Everything WakeDeck does to a computer goes through the RunController; the
// window owns the saved computers and the selection, and hands the parts what
// the controller says.
#pragma once

#include <QAction>
#include <QMainWindow>
#include <QString>
#include <QStringList>
#include <QUrl>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <utility>
#include <vector>

#include "ApprovalPrompt.h"
#include "RunController.h"
#include "SystemServices.h"
#include "UrlCommand.h"
#include "window/Outside.h"
#include "window/WhatHappened.h"
#include "engine/ComputerSetup.h"
#include "engine/Moonlight.h"
#include "engine/Profile.h"
#include "engine/ProfileStore.h"
#include "engine/Session.h"
#include "engine/TimingHistory.h"

class QCloseEvent;
class QKeyEvent;
class QLabel;
class QListWidget;
class QMenu;
class QScrollArea;
class QWidget;

namespace wakedeck::app {

class ComputerListPanel;
class DetailsView;
class Hairline;
class ExplanationPanel;
class QuestionPanel;
class RunHeader;
class StepsView;
class StoreWatch;
class WelcomeView;

class MainWindow final : public QMainWindow {
    Q_OBJECT
public:
    // Produces the factories for one run. Tests hand in fakes; the default uses
    // the real probes and waker and the profile's own client.
    using FactoriesFor = RunController::FactoriesFor;

    explicit MainWindow(ProfileStore store, FactoriesFor factoriesFor = nullptr, QWidget* parent = nullptr);
    // The approvals that decide which programs may run are the ones beside `storePath`.
    static FactoriesFor defaultFactories(const QString& storePath = ProfileStore::defaultPath());

    // Asks before a computer runs a program that was never approved; tests
    // replace the dialog with setQuestion().
    ApprovalPrompt& approvalPrompt() { return *approvalPrompt_; }

    // Called when the client WakeDeck launched has closed and "Quit When Client
    // Closes" is on. The default asks the application to quit on the next turn
    // of the event loop; tests replace it so the test runner keeps running.
    using QuitHook = std::function<void()>;
    void setQuitHook(QuitHook hook) { quitHook_ = std::move(hook); }

    // Adjusts the configuration of each Wake & Connect run before it starts.
    // Tests use it for millisecond intervals a profile cannot hold (resends).
    using SessionConfigHook = RunController::SessionConfigHook;
    void setSessionConfigHook(SessionConfigHook hook) { runs_->setSessionConfigHook(std::move(hook)); }

    // "Quit When Client Closes" (Run menu): on by default, remembered with
    // QSettings under kQuitWhenClientClosesKey for the application's
    // organization and name. Turning it off stops a current watch.
    static constexpr const char* kQuitWhenClientClosesKey = "quitWhenClientCloses";
    bool quitWhenClientCloses() const;
    void setQuitWhenClientCloses(bool on);
    // "Check After Playing" (Run menu): on by default, remembered under this key.
    // See RunController::setConfirmSleepAfterPlaying().
    static constexpr const char* kConfirmSleepAfterPlayingKey = "confirmSleepAfterPlaying";
    void setConfirmSleepAfterPlaying(bool on) { confirmSleepAction_->setChecked(on); }
    void setPlaySettings(const PlaySettings& settings) { runs_->setPlaySettings(settings); }  // tests
    bool isWatchingClient() const;    // WakeDeck will quit when the watched client closes
    qint64 watchedClientPid() const;  // 0 when not watching
    qint64 ownedClientPid() const;    // the live client process WakeDeck itself started, or 0

    // The "ready" notification and the Dock progress. The defaults are the
    // system's on macOS (cocoa) and do nothing elsewhere; tests hand in fakes.
    // The predicate says whether WakeDeck is the active application (default:
    // QGuiApplication::applicationState() == Qt::ApplicationActive).
    ~MainWindow() override;
    void setNotifier(std::unique_ptr<Notifier> notifier);
    void setDockProgress(std::unique_ptr<DockProgress> dock);
    void setDockMenu(std::unique_ptr<DockMenu> dockMenu);
    using ActivePredicate = RunController::ActivePredicate;
    void setAppActivePredicate(ActivePredicate isActive) { runs_->setAppActivePredicate(std::move(isActive)); }

    // Opens a wakedeck:// link (connect, check, wake, open).
    bool openUrl(const QUrl& url, QString* error = nullptr);
    // File ▸ Copy Link: puts the selected computer's link for `action` on the
    // clipboard and says so in the timeline. False (and why) with no computer
    // selected, or for Wake Only / Open Client when it has no wake / no client.
    bool copyLink(UrlAction action, QString* error = nullptr);

    // "Notify When Ready" (Run menu): on by default, remembered with QSettings
    // under kNotifyWhenReadyKey. When a Wake & Connect run ends (ready, timed
    // out, wake failed, client not opened) while WakeDeck is not the active
    // application, one notification and a Dock bounce say so.
    static constexpr const char* kNotifyWhenReadyKey = "notifyWhenReady";
    bool notifyWhenReady() const;
    void setNotifyWhenReady(bool on);

    // "Connect on Launch" (File menu): one computer can be marked, by name, in
    // QSettings under kConnectOnLaunchKey. main() calls beginConnectOnLaunch()
    // once, right after show(): after a countdown of kLaunchCountdownMs, which
    // the user can cancel and during which nothing is checked or sent, Wake &
    // Connect starts for that computer. Building a window never starts it.
    static constexpr const char* kConnectOnLaunchKey = "connectOnLaunch";  // the marked computer's name
    static constexpr int kLaunchCountdownMs = 3000;
    QString connectOnLaunchName() const;                 // empty: none marked
    bool setConnectOnLaunch(const QString& name);        // empty clears; false when no such computer
    void beginConnectOnLaunch();                         // once per window; later calls do nothing
    bool isCountingDown() const;
    void cancelLaunchCountdown();                        // cancelRun() also ends a countdown
    QString launchCountdownText() const;                 // "Connecting to <name> in 3 s…", empty when idle
    QString onLaunchDetailsText() const;                 // the details pane's "On launch:" line, empty when not marked
    void setLaunchCountdownMs(int ms);                   // tests
    // Holding Option (⌥) while WakeDeck opens skips the countdown. The default
    // asks QGuiApplication::queryKeyboardModifiers(); tests replace it.
    using SkipPredicate = std::function<bool()>;
    void setLaunchSkipPredicate(SkipPredicate held) { launchSkipHeld_ = std::move(held); }

    // "Show details" is remembered with QSettings under kShowDetailsKey; closed by default.
    static constexpr const char* kShowDetailsKey = "showDetails";
    bool detailsShown() const;
    void setDetailsShown(bool shown);

    // The parts that other features fill: a question with its buttons, the menu
    // beside Connect and the quality picker.
    QuestionPanel* questionPanel() const { return question_; }
    RunHeader* runHeader() const { return header_; }

    // What buttons open outside WakeDeck: web pages, the Finder, Tailscale.
    void setOutside(Outside outside) { outside_ = std::move(outside); }
    // Tests: how long after a change of the store by someone else the list is
    // read again, and how often to ask again while something is going on.
    void setStoreWatchDelaysMs(int settle, int retry);

    // The wait progress among the steps (and on the Dock icon). It is updated
    // every second; tests may shorten that.
    void setProgressIntervalMs(int ms);
    bool progressVisible() const;
    QString progressText() const;
    int progressPermille() const;  // the bar's value, 0 to 1000

    // State, for tests and scripting.
    const RunController& runs() const { return *runs_; }
    const std::vector<Profile>& profiles() const { return profiles_; }
    const Profile* currentProfile() const;
    QString profileNameAt(int row) const;
    // True while a Wake & Connect run or a single step (check, wake, open) is in flight.
    bool isRunning() const { return runs_->isRunning(); }
    int listCount() const;
    // Set when the profiles file could not be loaded and was left in place (for
    // example written by a newer WakeDeck): nothing is written to it then, and
    // every change is refused with this explanation, until a load succeeds.
    QString storeRefusal() const { return storeRefusal_; }
    QString pendingWarningText() const { return pendingWarnings_; }
    QStringList timelineTexts() const;
    QString wakeStatusText() const;
    QString serviceStatusText() const;
    // The exact explanation of what went wrong, as the details show it; the
    // panel says it in plain words (whatHappenedText()).
    QString explanationText() const;
    QString whatHappenedText() const;
    QString noticeText() const;  // the line under the state, see RunController::tell()
    bool explanationVisible() const;
    bool locateOffered() const;
    QString wakeDetailsText() const;  // the selected computer's "Wake:" line in the details pane
    static QString howWakingWorksText();  // Help ▸ How Waking Works
    // How long each computer took from the wake request to ready, in the file
    // beside the profiles store (TimingHistory::pathBeside).
    TimingHistory timingHistory() const;

    // Actions, also bound to the buttons and menus.
    bool addProfile(Profile profile, QString* error = nullptr);  // adds or replaces, then saves
    bool removeCurrentProfile(QString* error = nullptr);
    // Saves an edited computer that was called `oldName`; a new name replaces any
    // computer already called that, and the learned timing moves with it.
    bool updateProfile(const QString& oldName, Profile edited, QString* error = nullptr);
    bool duplicateProfile(const QString& sourceName, const QString& newName = {}, QString* error = nullptr);
    bool moveCurrentProfile(int delta, QString* error = nullptr);
    bool loadExample(QString* error = nullptr);

    using MoonlightReaderFn = std::function<MoonlightReadResult()>;
    void setMoonlightReader(MoonlightReaderFn reader) { moonlightReader_ = std::move(reader); refreshPlayChoices(); updateDockApps(); }
    // Finds the devices at home that pass a wake request on, for the setup
    // assistant and the editor. Until one is set, none is ever found.
    void setHomeDeviceFinder(HomeDeviceFinder finder) { homeDeviceFinder_ = std::move(finder); }
    void setUpComputer();  // File ▸ Set Up a Computer…: the assistant, then adds what it describes
    int importMoonlightHosts(const std::vector<MoonlightHost>& hosts, bool replaceExisting, QString* error = nullptr);

    void startCheckAll();
    QString profileCheckBadge(const QString& name) const;

    void selectProfile(const QString& name);
    void startWakeAndConnect();
    void startCheckOnly();
    void startWakeOnly();
    void startOpenClient();
    void keepWaiting();
    void cancelRun();
    void quitApplication();

signals:
    void runFinished(wakedeck::Outcome outcome);
    void checkFinished(bool ready);
    void stepFinished();
    void checkAllFinished(int readyCount, int totalCount);

protected:
    void showEvent(QShowEvent* event) override;
    void closeEvent(QCloseEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;  // Return: the primary action; Esc: cancel

private:
    void buildUi();
    QWidget* buildSidebar();
    QWidget* buildComputerView();
    void buildMenus();
    // What the user has to be told about it is said in the window or, with
    // `quietly`, by the caller.
    void reloadFromStore(bool quietly = false);
    void onStoreChangedOutside();
    // The finished run stays on show only if asked to, for a list that was only read again.
    void refreshList(bool keepRun = false);
    void refreshDetails();
    void connectRuns();
    void refreshActions();
    void drawRun();     // everything the controller's state() says
    void drawClocks();  // only the countdown and the progress
    void drawExplanation();
    void drawStateLine();
    void drawIntro();
    void offerMoreTime();
    void refreshClientNames();
    void refreshPlayChoices();
    void startFromWindow(UrlAction action, const QString& app = {});
    RunFacts facts() const;  // of the selected computer and what is shown about it
    void onExplanationAction(const QString& id);
    // The last answer, or missing answer, of a computer since WakeDeck opened.
    std::optional<CheckBadge> seen(const QString& name) const;
    void rememberSeen(const QString& name, std::optional<CheckBadge> result);
    void forgetResults(const QString& oldName, const QString& newName);
    void forgetChangedSince(const std::vector<Profile>& before);
    void onSelectionChanged();
    void onListReordered();
    void copyDetails();
    void scrollTo(QWidget* part);
    void start(UrlAction action, const RunOptions& options = {});  // for the selected computer
    void onQuitOptionToggled(bool on);
    void addNew();
    void editCurrent();
    void deleteCurrent();
    void duplicateCurrent();
    void importProfile();
    void importMoonlight();
    void exportCurrent();
    void locateClient();
    void showHowWakingWorks();
    void showAbout();
    enum class Saved { Yes, No, Conflict };
    // Conflict: someone else changed the store meanwhile; it has been read again
    // and nothing is said yet. No: the user has been told why.
    Saved trySave(QString* error);
    bool saveProfiles(QString* error);  // a conflict is explained; the change has to be made again
    // After a conflict: what the user typed goes into the list as it is now. As
    // the same change where that computer is still what it was, otherwise as a
    // computer of its own, so that nobody's changes are lost.
    bool keepTyped(Profile typed, const QString& replaced, const std::vector<Profile>& before, QString* error);
    ProgramApprovals approvals() const { return ProgramApprovals(ProgramApprovals::pathBeside(store_.path())); }
    // After saving what the user typed or chose; `before` as in ProgramApprovals::approveTyped().
    void approveTyped(const Profile* before, const Profile& after);
    bool storeWritable(QString* error);  // false (and says why) while storeRefusal_ is set
    void showError(const QString& title, const QString& text);
    void updateDockMenu();
    void updateDockApps();  // the marked computer's other apps
    // Connect on Launch.
    bool isLaunchMarked(const QString& name) const;
    void storeLaunchMark(const QString& name);                    // empty removes the setting
    void forgetLaunchMark(const QString& name);                   // a computer was deleted
    void moveLaunchMark(const QString& from, const QString& to);  // a computer was renamed
    QString listText(const QString& name) const;                  // the sidebar text: name, mark, badge
    void refreshListTexts();
    void onCountdownEnded(const QString& name, const TimelineEvent& line);

    ProfileStore store_;
    std::unique_ptr<RunController> runs_;  // never null while the window lives
    ApprovalPrompt* approvalPrompt_ = nullptr;
    std::vector<Profile> profiles_;
    QString pendingWarnings_;     // load warnings to show once the window is visible
    QString storeRefusal_;        // why the profiles file must not be written (see storeRefusal())
    bool storeIsNewer_ = false;   // the reason: a newer WakeDeck wrote it
    StoreWatch* storeWatch_ = nullptr;
    Outside outside_ = systemOutside();
    bool clientMissing_ = false;  // looked up once, when opening the client failed
    QuitHook quitHook_;
    QAction* quitWhenClientClosesAction_ = nullptr;
    QAction* confirmSleepAction_ = nullptr;

    // The parts of the window, see window/.
    ComputerListPanel* sidebar_ = nullptr;
    QListWidget* list_ = nullptr;  // the sidebar's
    WelcomeView* welcome_ = nullptr;
    QWidget* computerView_ = nullptr;
    RunHeader* header_ = nullptr;
    QuestionPanel* question_ = nullptr;
    QScrollArea* scroll_ = nullptr;
    QLabel* intro_ = nullptr;  // what Connect is going to do, until something runs
    StepsView* steps_ = nullptr;
    ExplanationPanel* explanation_ = nullptr;
    QWidget* notesRow_ = nullptr;
    QLabel* notes_ = nullptr;
    DetailsView* details_ = nullptr;
    std::map<QString, CheckBadge> seen_;  // by the computer's name, see seen()

    std::unique_ptr<DockMenu> dockMenu_;
    QAction* notifyWhenReadyAction_ = nullptr;
    MoonlightReaderFn moonlightReader_ = [] { return readMoonlightFile(); };
    HomeDeviceFinder homeDeviceFinder_;
    QAction* setUpAction_ = nullptr;
    QAction* newAction_ = nullptr;
    QAction* editAction_ = nullptr;
    QAction* duplicateAction_ = nullptr;
    QAction* deleteAction_ = nullptr;
    QAction* moveUpAction_ = nullptr;
    QAction* moveDownAction_ = nullptr;
    QAction* importProfileAction_ = nullptr;
    QAction* importMoonlightAction_ = nullptr;
    QAction* exportProfileAction_ = nullptr;
    QAction* loadExampleAction_ = nullptr;
    QAction* wakeConnectAction_ = nullptr;
    QAction* checkNowAction_ = nullptr;
    QAction* checkAllAction_ = nullptr;
    QAction* wakeOnlyAction_ = nullptr;
    QAction* openClientAction_ = nullptr;
    QAction* howWakingWorksAction_ = nullptr;
    QAction* readinessAction_ = nullptr;
    QAction* quitAction_ = nullptr;

    // Connect on Launch.
    QAction* connectOnLaunchAction_ = nullptr;
    QMenu* copyLinkMenu_ = nullptr;
    QAction* copyLinkWakeAction_ = nullptr;
    QAction* copyLinkOpenAction_ = nullptr;
    QAction* cancelRunAction_ = nullptr;
    int launchCountdownMs_ = kLaunchCountdownMs;
    SkipPredicate launchSkipHeld_;
    bool launchBegun_ = false;              // beginConnectOnLaunch() runs once per window
    bool linkHandled_ = false;              // a wakedeck:// link came first: it replaces the countdown
    bool storeMessage_ = false;             // the last load had a warning or was refused
    bool listHadFocus_ = false;             // before a run locked it; it gets the focus back
    bool rebuildingList_ = false;           // refreshList() is rebuilding: selection changes are not the user's
};

}  // namespace wakedeck::app
