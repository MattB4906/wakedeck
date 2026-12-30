// RunController: everything WakeDeck does to a computer, without a window. It
// owns the Wake & Connect run, the single steps (check, wake only, open client),
// Check All, the Connect on Launch countdown, the watch on the client it opened,
// the progress clocks, the notification at the end and the record of how long a
// computer took, and what happens around playing: an app that is already open on
// the PC, and whether the PC went to sleep afterwards. It publishes all of that as plain values and signals, and knows
// nothing about widgets or about which computer is selected: whoever shows it
// passes the computer in and draws state().
//
// One thing happens at a time: a start function returns false, and changes
// nothing, while a run or a step is in flight.
#pragma once

#include <QDateTime>
#include <QElapsedTimer>
#include <QObject>
#include <QString>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <vector>

#include "RunJournal.h"
#include "SystemServices.h"
#include "WaitProgress.h"
#include "engine/AfterPlayWatch.h"
#include "engine/MoonlightLog.h"
#include "engine/PlayChoice.h"
#include "engine/Profile.h"
#include "engine/ReadinessCheck.h"
#include "engine/Session.h"
#include "engine/TimingHistory.h"
#include "engine/WakeTest.h"

class QTimer;

namespace wakedeck {
class ProcessWatcher;
}

namespace wakedeck::app {

enum class RunKind { None, Connect, Check, Wake, Open, CheckAll };

// What is happening now. Finished stays until the next start or clear().
// Choosing: the PC is ready but another app is open on it; see RunState::openApp.
enum class RunPhase { Idle, CountingDown, Checking, Waking, Waiting, Choosing, Opening, Finished };

// The readable steps of a run, in this order. A step that cannot happen for the
// computer (no wake configured, no client, not a Tailscale host) is not listed.
// The first check of a run belongs to no step: the phase says Checking then.
enum class StepId { Tailscale, Wake, Waiting, Ready, Open };
// Pending: not reached (yet). Skipped: it was not needed, or gave no information.
enum class StepState { Pending, Active, Done, Skipped, Failed, Cancelled };

struct RunStep {
    StepId id = StepId::Ready;
    StepState state = StepState::Pending;
    QDateTime startedAt;  // invalid until the step starts
    QDateTime endedAt;    // invalid while pending or active
    QString detail;       // what was observed, in a few words; may be empty
};
QString stepTitle(StepId id);  // "Wake request", "Waiting for an answer", ...

// What WakeDeck does and finds out after the client it opened has closed. It is
// about the computer that was played on, whichever one is selected now.
struct AfterPlay {
    QString computer;
    QString client;
    qint64 playedMs = 0;     // how long the client was open
    bool active = false;     // still checking, or showing the result before it quits
    bool willQuit = false;   // WakeDeck quits when this ends; "Quit now" does it at once
    std::optional<AfterPlayResult> result;
    QString text;            // what to show, in one or two sentences
};

struct RunState {
    RunKind kind = RunKind::None;
    RunPhase phase = RunPhase::Idle;
    bool running = false;             // a run, a step, or a check with automatic quit is in flight
    QString computer;                 // whom it is about, kept after clear(); empty for Check All
    QDateTime startedAt;
    QDateTime endedAt;                // invalid while running
    std::optional<Outcome> outcome;   // how a Wake & Connect run ended
    QString headline;                 // one honest line about where things stand
    QString wakeStatus;               // "not sent", "sent at 18:02:11 (...)", ...
    QString serviceStatus;            // "not checked", "ready at 18:02:40", ...
    int wakeSends = 0;                // wake requests sent in this run, resends included
    std::vector<RunStep> steps;       // empty for Check All and when nothing ran
    std::optional<WaitProgress> progress;  // while a run waits; text and fraction
    QString countdownText;            // "Connecting to <name> in 3 s…"; empty when not counting down
    QString explanation;              // what happened and what to try; empty when there is nothing to explain
    // The PC answers through Tailscale and its service does not: known during the
    // wait already, until Tailscale shows a change. The explanation then says
    // what to do; see RunActions.
    bool awakeButSilent = false;
    bool tailscaleStopped = false;  // lost the Mac connection at the time limit
    QString connectionPath;           // "Connected directly, 24 ms", once the service was ready; may stay empty
    QString watchedClient;            // WakeDeck quits when this client closes; empty when not watching
    QString app;                      // the app this run streams; empty when it streams none
    QString quality;                  // the quality it streams with; empty: Moonlight's own settings
    std::optional<OpenApp> openApp;   // set while the run waits for answerOpenApp()
    std::optional<AfterPlay> afterPlay;

    const RunStep* step(StepId id) const;  // nullptr when the run has no such step
};

// Everything the user may do now, decided in one place.
struct RunActions {
    bool connect = false;
    bool check = false;
    bool wake = false;
    bool open = false;
    bool checkAll = false;      // provided there is any computer
    bool cancel = false;        // a run that can still be stopped, a countdown, or the check after playing
    bool keepWaiting = false;
    bool tryAgain = false;      // something went wrong and is explained
    bool answerOpenApp = false;  // the run asks what to do about the app open on the PC
    bool quitNow = false;       // the check after playing is all that keeps WakeDeck open
    bool showClientLog = false; // Moonlight closed very soon: its log may say why
    bool locateClient = false;  // the client could not be opened: choosing its path may help
    bool openTerminal = false;  // the PC is awake without Sunshine, and an SSH user is saved for it
    bool copyRestartCommand = false;  // the same, with or without a user
    bool changeComputers = false;  // select, add, edit, delete, reorder, import: not during a run or step
};

// The label Check All gives a computer in the list. Every later answer, or
// missing answer, from that computer updates it.
struct CheckBadge {
    bool ready = false;
    QDateTime at;
    QString text() const { return ready ? QStringLiteral("ready") : QStringLiteral("not ready"); }
};

// Choices for one start only.
struct RunOptions {
    std::optional<TimelineEvent> firstLine = std::nullopt;  // opens the new timeline, e.g. the countdown that led here
    // For connectTo() and openClient(); see PlayChoice.
    QString app = QString();
    std::optional<QString> quality = std::nullopt;
};

// The numbers of the check after playing. Together they keep WakeDeck open for
// at most two minutes: the limit, one last check and the time the result shows.
struct PlaySettings {
    int shortSessionMs = 20000;    // a client that closed sooner probably never started a stream
    int checkIntervalMs = 5000;
    int checkLimitMs = 107000;     // also leave room for the Tailscale status read and probe safety margin
    int checkTimeoutMs = 4000;     // at most, so that three misses never take long
    int resultShownMs = 4000;      // before quitting: to read it, and for the notification to leave
    QString logFolder = QString::fromLatin1(kMoonlightLogFolder);
};

// A start that was refused because the user has not approved a program it runs.
struct ApprovalRequest {
    Profile profile;  // as it was then: what is approved is what will run
    RunKind kind = RunKind::None;  // Connect, Wake or Open
    RunOptions options;
    std::vector<ProgramUse> programs;
};

class RunController final : public QObject {
    Q_OBJECT
public:
    // Produces the probes, waker and launcher for one run; tests hand in fakes.
    using FactoriesFor = std::function<SessionFactories(const Profile&)>;
    RunController(FactoriesFor factoriesFor, TimingHistory history, QObject* parent = nullptr);
    const FactoriesFor& factories() const { return factoriesFor_; }  // for the setup assistant's own tests
    ~RunController() override;  // ends everything quietly and gives the Dock icon back

    // ---- What to show ----
    const RunState& state() const { return state_; }
    const std::vector<TimelineEvent>& timeline() const { return timeline_; }
    RunActions actionsFor(const Profile* selected) const;  // nullptr: no computer selected
    // A scheduled quit must not interrupt a new run or unsaved edits.
    bool isRunning() const {
        return session_ != nullptr || stepInFlight_ || (isCheckingAfterPlay() && state_.afterPlay->willQuit);
    }
    std::optional<CheckBadge> badge(const QString& computer) const;
    const TimingHistory& history() const { return history_; }

    // ---- Actions ----
    bool connectTo(const Profile& profile, const RunOptions& options = {});  // Wake & Connect
    bool checkOnly(const Profile& profile, const RunOptions& options = {});
    bool wakeOnly(const Profile& profile, const RunOptions& options = {});   // false without a wake
    bool openClient(const Profile& profile, const RunOptions& options = {}); // false without a client
    // connectTo() and openClient() also refuse an app or a quality that is not
    // known for the computer. This says why; empty when the options are fine.
    QString optionsError(const Profile& profile, const RunOptions& options) const;
    QStringList appsFor(const Profile& profile) const;  // to offer for one run, its own app first
    bool answerOpenApp(OpenAppAnswer answer);           // while state().openApp is set
    bool checkAll(const std::vector<Profile>& profiles, const RunOptions& options = {});
    bool keepWaiting();  // one more minute; false when the wait is already over
    // Ends the countdown, the run and the check after playing (WakeDeck then
    // stays open). False when there was nothing to stop, or while the client is
    // being opened: that cannot be stopped any more.
    bool cancel();
    // The window is closing: ends the countdown and the run in whatever state it is.
    void shutDown();
    void clear();  // forgets the finished run, e.g. because another computer was selected
    void note(const QString& text, EventKind kind = EventKind::Info);  // a timeline line stamped now
    // Something the user should see without opening the timeline: the line, and
    // noticed() with `notice` (the line itself when empty). The next start or
    // clear() ends it, with timelineCleared().
    void tell(const QString& line, const QString& notice = {});

    // ---- The PC is awake, Sunshine is not answering ----
    // Asks macOS to open the SSH connection, normally in Terminal, and nothing
    // else: WakeDeck runs no command on the PC, and does not learn whether the
    // connection worked. False when it is not offered now or was refused.
    bool openTerminal();
    bool copyRestartCommand();  // for the user to paste there

    // ---- Records and readiness ----
    const RunLog& runLog() const { return journal_.log(); }  // "runs.json" beside the timing history
    // What the check after playing found, for the run whose client closed last.
    void recordAfterPlay(AfterPlayResult result);
    // Ready to start(); the caller owns it through `parent`.
    ReadinessCheck* newReadinessCheck(const Profile& profile, QObject* parent) const;
    // A real wake test, recorded like a run. nullptr while something else runs;
    // from its start to its end nothing else can be started. Start it at once, and
    // only on the user's request.
    WakeTest* newWakeTest(const Profile& profile, QObject* parent, const WakeTestConfig& test = {}, QString* refusal = nullptr);

    // ---- Programs that need approval ----
    // Connect, wake and open return false and start nothing while a program they
    // would run is not approved (SessionFactories::unapproved). The state then
    // explains it, and approvalNeeded() goes out.
    const std::optional<ApprovalRequest>& approvalRequest() const { return approvalRequest_; }  // until the next start
    // The same start again, after the user said yes and the approval was saved.
    bool startApproved(const ApprovalRequest& request);

    // ---- Connect on Launch countdown ----
    // Nothing is checked or sent while it runs. At its end countdownEnded() is
    // emitted; whoever receives it decides whether to call connectTo().
    void startCountdown(const QString& computer, int ms);
    bool isCountingDown() const { return !countdownName_.isEmpty(); }
    QString countdownComputer() const { return countdownName_; }
    QString countdownText() const;
    std::optional<TimelineEvent> cancelCountdown();  // the line that says so; nullopt when none was running

    // ---- The client WakeDeck opened ----
    void setQuitWhenClientCloses(bool on);  // on by default; off ends a current watch
    bool quitWhenClientCloses() const { return quitWhenClientCloses_; }
    bool isWatchingClient() const;    // quitRequested() follows when the client closes
    qint64 watchedClientPid() const;  // 0 when not watching
    qint64 ownedClientPid() const;    // the live client process WakeDeck itself started, or 0
    void stopWatchingClient();        // ends the promise to quit, not the ownership

    // ---- After playing (RunControllerPlay.cpp) ----
    // When the client WakeDeck opened closes, checks for up to two minutes
    // whether the PC went to sleep, says so, and only then quits. On by default.
    void setConfirmSleepAfterPlaying(bool on);
    bool confirmSleepAfterPlaying() const { return confirmSleep_; }
    bool isCheckingAfterPlay() const { return state_.afterPlay && state_.afterPlay->active; }
    bool quitNow();  // ends the check and asks to quit; false when there is none
    // After a very short session: Moonlight's log of it, or else the folder
    // with its logs. Empty when there is nothing to show.
    QString clientLogPath() const;

    // ---- Saved computers changed ----
    void computerChanged(const QString& oldName, const QString& newName);  // edited, replaced or renamed
    void computerRemoved(const QString& name);

    // ---- Surroundings ----
    void setNotifyWhenReady(bool on) { notifyWhenReady_ = on; }  // on by default
    void setNotifier(std::unique_ptr<Notifier> notifier);        // default: none
    void setDockProgress(std::unique_ptr<DockProgress> dock);    // default: none
    using ActivePredicate = std::function<bool()>;
    void setAppActivePredicate(ActivePredicate isActive) { isAppActive_ = std::move(isActive); }
    using SessionConfigHook = std::function<void(SessionConfig&)>;
    void setSessionConfigHook(SessionConfigHook hook) { sessionConfigHook_ = std::move(hook); }
    void setProgressIntervalMs(int ms);
    void setUrlOpener(std::function<bool(const QUrl&)> open) { openUrl_ = std::move(open); }          // default: openInSystem
    void setTextCopier(std::function<bool(const QString&)> copy) { copyText_ = std::move(copy); }  // default: copyToClipboard
    void setMoonlightReader(MoonlightReader reader) { moonlight_ = std::move(reader); }  // default: none, no saved apps
    void setInterfacesReader(AfterPlayWatch::InterfacesReader reader) { interfaces_ = std::move(reader); }
    void setPlaySettings(PlaySettings settings) { play_ = std::move(settings); }

signals:
    void changed();         // state() or the possible actions changed: draw again
    void ticked();          // only the progress or the countdown text moved on
    void lineAdded(const wakedeck::TimelineEvent& event);
    void timelineCleared();
    void badgeChanged(const QString& computer);
    void noticed(const QString& text);  // see tell()
    // Every single answer (true), missing answer (false) or loss of knowledge
    // (nullopt) of a computer, at the moment it is observed, also in the middle of a run.
    void observed(const QString& computer, std::optional<bool> ready);
    void countdownEnded(const QString& computer, const wakedeck::TimelineEvent& line);
    void approvalNeeded();      // a start was refused, see approvalRequest()
    void quitRequested();       // the watched client closed, and the check after playing is over
    void attentionRequested();  // a run ended, or asks something, while WakeDeck was in the background
    void openAppFound(const wakedeck::OpenApp& app);  // the run waits for answerOpenApp()
    void clientClosed(const QString& computer, qint64 playedMs);  // the client WakeDeck opened for the last run
    // Stopped when the user ended the check. Not emitted when the client closed
    // very soon, or when the check is switched off.
    void afterPlayFinished(const QString& computer, wakedeck::AfterPlayResult result);

    void runFinished(wakedeck::Outcome outcome);
    void checkFinished(bool ready);
    void stepFinished();
    void checkAllFinished(int readyCount, int totalCount);
    void runLogChanged();  // a run was added or completed

private:
    // Starting and ending.
    void beginDisplay(RunKind kind, RunPhase phase, const Profile& profile, const RunOptions& options);
    void beginStep(RunKind kind, RunPhase phase, const Profile& profile, const RunOptions& options);
    void endStep(const QString& finalHeadline);
    bool refusedForApproval(RunKind kind, ProgramNeed need, const SessionFactories& factories, const Profile& profile,
                            const RunOptions& options);
    void resetState();
    void publish();
    QString headline() const;
    // The run.
    void onSessionEvent(const TimelineEvent& event);
    void onSessionState(SessionState state);
    void onSessionFinished(Outcome outcome, const QString& summary);
    void recordTiming();
    void noteLogged(bool written, const QString& why);
    void keepForPath(Session* session);
    void dropPath();
    void notifyRunEnded(Outcome outcome, const QString& summary);
    void onNotificationsRefused();
    bool sessionIs(SessionState state) const { return session_ && session_->state() == state; }
    // Single steps.
    void showCheckResult(const ProbeResult& result);
    void showWakeResult(bool sent, const QString& summary, const std::optional<WakeResult>& result);
    // Readable steps.
    RunStep* findStep(StepId id);
    void startStep(StepId id);
    void finishStep(StepId id, StepState state, const QString& detail = {});
    void finishActiveSteps(StepState state, const QString& detail);
    // Timeline, labels, client.
    void addLine(const TimelineEvent& event);
    void setBadge(const QString& computer, bool ready);
    void updateBadge(const QString& computer, std::optional<bool> ready);
    void clearBadge(const QString& computer);
    void watchClient(qint64 launchedPid, qint64 runningPid, const QString& client);
    void onClientExited(qint64 pid);
    // Around playing (RunControllerPlay.cpp).
    struct Playing;
    void wireOpenApp(SessionFactories& factories, const Profile& profile);
    void onOtherAppOpen();
    void explainShortSession(const Playing& played, qint64 playedMs);
    void startAfterPlay(const Playing& played, qint64 playedMs, bool quit);
    void onAfterPlayFinished(AfterPlayResult result, const QString& text);
    bool stopAfterPlay();   // the user's wish: says that WakeDeck stays open
    void dropAfterPlay();   // silently, e.g. because something new starts
    bool isActive() const { return isAppActive_ && isAppActive_(); }
    // Progress and countdown.
    void startProgress();
    void updateProgress();
    void stopProgress();
    void stopCountdown();
    void onCountdownEnded();

    FactoriesFor factoriesFor_;
    TimingHistory history_;
    RunJournal journal_;
    std::function<bool(const QUrl&)> openUrl_ = openInSystem;
    std::function<bool(const QString&)> copyText_ = copyToClipboard;
    SessionConfigHook sessionConfigHook_;
    RunState state_;
    RunPhase phase_ = RunPhase::Idle;  // without the countdown, which covers it
    QString finalHeadline_;            // the headline once finished
    bool clientNotOpened_ = false;     // the last thing that went wrong was opening the client
    std::vector<TimelineEvent> timeline_;
    std::map<QString, CheckBadge> badges_;  // by the computer's name as it was checked

    Session* session_ = nullptr;   // child of this object while a run is active
    Session* pathSession_ = nullptr;  // a finished run that still measures the way to the computer
    bool stepInFlight_ = false;    // a single check, wake, open or Check All is in progress
    std::optional<Profile> runProfile_;     // the computer as it was when the run started
    std::optional<ApprovalRequest> approvalRequest_;
    std::optional<bool> activeAtReady_;     // was WakeDeck active when the service answered (this run)?

    // Follows the client process WakeDeck itself started last, for as long as it
    // lives, so that a later launch that only finds it running can watch it again.
    ProcessWatcher* clientWatcher_ = nullptr;
    bool quitWhenClientCloses_ = true;
    bool quitArmed_ = false;       // its exit leads to quitting (option on, no newer run or step)

    // The last client WakeDeck opened itself, until it closes or something newer starts.
    struct Playing {
        Profile profile;
        QString client;
        bool justOpened = false;  // by this run, not found running from an earlier one
        QDateTime since;
        QElapsedTimer clock;
    };
    std::optional<Playing> playing_;
    bool confirmSleep_ = true;
    bool shutDown_ = false;        // the window is gone: nothing may start any more
    PlaySettings play_;
    MoonlightReader moonlight_;
    AfterPlayWatch::InterfacesReader interfaces_ = readLocalInterfaces;
    // Empty after Open client: this run never saw the PC answer.
    std::optional<std::vector<InterfaceDescription>> networksAtReady_;
    AfterPlayWatch* afterPlayWatch_ = nullptr;
    QTimer* resultTimer_ = nullptr;     // single shot: the result was shown long enough
    std::optional<QDateTime> shortSessionSince_;  // a Moonlight that closed very soon was opened then

    std::unique_ptr<Notifier> notifier_;
    std::unique_ptr<DockProgress> dock_;
    ActivePredicate isAppActive_;
    bool notifyWhenReady_ = true;
    bool refusalNoted_ = false;    // the "switched off" line is shown once

    QTimer* progressTimer_ = nullptr;
    QElapsedTimer waitClock_;      // valid while the progress is shown
    QElapsedTimer runClock_;       // since the run started (the limit counts from there)
    QElapsedTimer firstWakeClock_; // since the run's first wake request (the learned time counts from there)
    bool progressStartedThisRun_ = false;  // shown once per run; closing the window ends it for good
    qint64 progressLongerMs_ = 0;  // from when on the wait takes longer than usual
    qint64 progressTypicalMs_ = 0; // learned time from the wake request; 0: unknown, run against the limit
    qint64 progressLimitMs_ = 0;   // the run's limit, plus "Keep waiting"

    QTimer* countdownTimer_ = nullptr;  // single shot: the end of the countdown
    QTimer* countdownTick_ = nullptr;   // refreshes the "Connecting to … in 3 s…" text
    int countdownMs_ = 0;
    QString countdownName_;             // the computer it runs for; empty when idle
    TimelineEvent countdownLine_;       // the line that announced it
};

}  // namespace wakedeck::app
