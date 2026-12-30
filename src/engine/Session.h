// Session: one Wake & Connect run as a small state machine driven by the Qt
// event loop. It checks the service, wakes the computer if needed, keeps
// checking until the service is ready or time runs out, then launches the
// client. Everything it does is reported as timeline events, and the parts that
// touch the network or the system come in through factories so tests can
// replace them with fakes.
#pragma once

#include <QDateTime>
#include <QElapsedTimer>
#include <QObject>
#include <QString>
#include <functional>
#include <optional>

#include "Explain.h"
#include "HomeRoutes.h"
#include "KeepAwake.h"
#include "OpenApp.h"
#include "ProbeResult.h"
#include "ProgramUse.h"
#include "QtWaker.h"
#include "ServiceProbe.h"
#include "Tailscale.h"
#include "TailscalePinger.h"
#include "TailscaleWatch.h"
#include "TimingHistory.h"

class QTimer;

namespace wakedeck {

struct SessionConfig {
    ProbeTarget check;
    std::optional<WakeConfig> wake;  // std::nullopt: never send a wake request
    // While waiting after a wake request, send the whole request again this long
    // after the previous send ended; 0 sends it once. Profiles set it from
    // WakeConfig::resendSeconds; milliseconds so tests can use small values.
    int resendIntervalMs = 0;
    int pollIntervalMs = 3000;
    int overallTimeoutMs = 120000;
    // What WakeDeck has learned about this computer (the window and
    // `connect --profile` fill it from the history): after the wake request the
    // timeline says what is usual, and later whether this run takes longer.
    std::optional<LearnedTiming> learned;
    // How a computer on Tailscale is followed while the run waits.
    TailscaleWatchConfig tailscaleWatch;
    // Around the learned time (from 60% to 160% of it, counted from the wake
    // request) the checks follow each other this closely.
    int fastPollMs = 1000;
    // Another app is open on the PC than the one to stream (see
    // SessionFactories::openApp). true: the run stops in Choosing until
    // answerOpenApp(). false, for callers with nobody to ask: it says so and
    // goes on with the requested app.
    bool askAboutOpenApp = false;
    int choiceFreshMs = 30000;  // after a longer pause, verify before opening the client
};

// Choosing: the service is ready, and the user has to say what to do about the
// app that is open on the PC. No time limit counts, and the run can be cancelled.
enum class SessionState { Idle, Checking, Waking, Waiting, Choosing, Launching, Done, Failed };
// TailscaleOff: the check host is a Tailscale one and Tailscale on this Mac is
// not connected, so the run ended before any check or wake request.
// ReadyWithoutWake: the first check already found the service ready.
// ReadyAfterWaiting: the service came up while waiting without a confirmed wake request.
// WakeFailed: no packets left and no command started.
enum class Outcome {
    ReadyWithoutWake,
    ReadyAfterWake,
    ReadyAfterWaiting,
    TimedOut,
    WakeFailed,
    LaunchFailed,
    Cancelled,
    TailscaleOff
};
QString stateName(SessionState state);
QString outcomeName(Outcome outcome);

// How an event reads: neutral, good or bad news.
enum class EventKind { Info, WakeSent, Ready, Failure };
// What an event is about, so that nobody has to read it out of the sentence.
// After each: the fields of TimelineEvent it fills.
enum class EventType {
    Note,               // a line of its own; only the text
    TailscaleShown,     // detail: what Tailscale on this Mac shows
    TailscaleOff,       // detail: the same; the run ends
    HomeDeviceProblem,  // detail: what may keep the wake request from arriving; the run goes on
    NetworkClash,       // detail: this Mac's network uses the home network's addresses; the run goes on
    CheckStarted,       // detail: what is checked
    CheckNotReady,      // checkStatus, checkNumber, detail: the answer
    ServiceReady,       // checkStatus, checkNumber, detail: the answer
    WakeSent,           // wakeSummary, sendCount
    WakePartlySent,     // the same; some packets did not leave, the summary says which: a warning
    WakeFailed,         // wakeSummary, sendCount; if a command ran, the service may still answer
    WaitStarted,        // detail: what the run waits for
    TailscaleChanged,   // detail: what Tailscale shows now; only when it differs from before
    PcAwake,            // the computer answered a ping while its service does not; holds until a
                        // TailscaleChanged, after which it may come again
    UsualTime,          // detail: what is usual for this computer
    LongerThanUsual,
    OtherAppOpen,       // detail: the name of the app that is open on the PC; empty when not known
    LaunchStarted,      // detail: the client
    Launched,           // detail: what the launcher reported
    NothingToLaunch,    // no client is configured
    ConnectionPath,     // detail: the way to the ready computer; may come after finished(), see pathPending()
    LaunchFailed,       // detail: why
    TimedOut,
    Cancelled
};
struct TimelineEvent {
    QDateTime at;
    EventKind kind = EventKind::Info;
    QString text;
    EventType type = EventType::Note;
    QString wakeSummary = QString();  // what the wake request sent, or why it could not
    int sendCount = 0;                // wake requests sent so far in this run, this one included
    std::optional<ProbeStatus> checkStatus = std::nullopt;
    int checkNumber = 0;              // 1 for the first check of the run
    QString detail = QString();       // the part of the text that varies, as EventType says
};

// An event stamped with the current time.
TimelineEvent makeEvent(EventType type, EventKind kind, const QString& text, const QString& detail = QString());

// Opens the client once the service is ready. ClientLauncher (ClientLauncher.h)
// is the real one; NoLauncher stands in when no client is configured.
class Launcher : public QObject {
    Q_OBJECT
public:
    explicit Launcher(QObject* parent = nullptr) : QObject(parent) {}
    virtual void start() = 0;
    virtual bool configured() const { return true; }      // false: nothing will be launched
    virtual QString describe() const { return QStringLiteral("the client"); }
    // Valid once finished(true, ...) has been emitted; 0 when none or unknown.
    // launchedPid: the process this launcher itself started; 0 when the system
    // only brought an already-running copy of the client to the front.
    // runningPid: the client's process either way, also that already-running copy.
    virtual qint64 launchedPid() const { return 0; }
    virtual qint64 runningPid() const { return launchedPid(); }

signals:
    void finished(bool ok, const QString& summary);
};

class NoLauncher final : public Launcher {
    Q_OBJECT
public:
    explicit NoLauncher(QObject* parent = nullptr) : Launcher(parent) {}
    bool configured() const override { return false; }
    QString describe() const override { return QStringLiteral("no client"); }
    void start() override;
};

using LauncherFactory = std::function<Launcher*(QObject* parent)>;

struct SessionFactories {
    ProbeFactory probe = makeProbe;
    WakerFactory waker = makeWaker;
    LauncherFactory launcher = [](QObject* parent) -> Launcher* { return new NoLauncher(parent); };
    // Used only when the check host looks like a Tailscale address; may return nullptr.
    TailscaleReaderFactory tailscale = makeTailscaleReader;
    // For the same hosts: whether the computer's Tailscale answers, and by which way.
    TailscalePingerFactory tailscalePinger = makeTailscalePinger;
    // This Mac's networks, looked at only when a home device covers the wake destination.
    std::function<std::vector<InterfaceDescription>()> interfaces = readRouteInterfaces;
    // The programs that may not run because the user has not approved them. Ask
    // before starting anything. Empty: nothing needs approval, for parts put
    // together by hand; guardedFactories() (ProgramGuard.h) sets it.
    std::function<std::vector<ProgramUse>(ProgramNeed)> unapproved;
    // Asked once the service is ready: is another app open on the PC than the
    // one to stream? Empty by default: never looked at.
    OpenAppFinder openApp;
    // The launcher that streams the app with this name instead; needed to resume.
    std::function<LauncherFactory(const QString& app)> launcherForApp;
    // Holds off idle system sleep from start() until the run ends or stops to
    // ask something (nobody may be there to answer). Empty by
    // default, so nothing is held (and no test holds a real one); the app and
    // `connect` set makeSystemKeepAwake.
    KeepAwakeFactory keepAwake;
};

// The name of the hold, as `pmset -g assertions` shows it: no host or computer name.
constexpr const char* kKeepAwakeReason = "WakeDeck: Wake & Connect run in progress";

class Session final : public QObject {
    Q_OBJECT
public:
    explicit Session(SessionConfig config, SessionFactories factories = SessionFactories(),
                     QObject* parent = nullptr);

    void start();
    // Ends the run. Once the client is being opened the request is out and
    // cannot be taken back: the run still ends, and says so.
    void cancel();
    // Whether cancelling still stops everything: false before start(), while the
    // client is being opened and after the end. Changes only with stateChanged()
    // and finished().
    bool canCancel() const;
    // "Keep waiting". False, and nothing changes, once the run has finished or
    // has timed out and is only asking Tailscale once more before finishing.
    bool extendTimeout(int extraMs);

    // The answer while the run is in Choosing. False, and nothing changes, at any
    // other time, and for Resume when the app cannot be named to Moonlight.
    bool answerOpenApp(OpenAppAnswer answer);
    // The other app that was found open; stays set after the answer.
    const std::optional<OpenApp>& openApp() const { return openApp_; }

    SessionState state() const { return state_; }
    // Timed out; still in Waiting while Tailscale is read once more, but the
    // wait is over and extendTimeout() is refused.
    bool concluding() const { return concluding_; }
    const Observations& observations() const { return observations_; }
    // After a successful launch: the client's process ids as its launcher reported
    // them (0: none or unknown, see Launcher) and its description of the client.
    qint64 launchedPid() const { return launchedPid_; }
    qint64 runningPid() const { return runningPid_; }
    QString launchedClient() const { return launchedClient_; }
    // From the first wake request to the moment the service answered; empty when no wake
    // request was sent or the service never answered.
    std::optional<qint64> wakeToReadyMs() const { return wakeToReadyMs_; }
    // The way to the ready computer is still being measured, beside the client
    // that opens. The run does not wait for it: a session kept alive after
    // finished() may still send one ConnectionPath event, then pathSettled().
    // Never true after a run that ended badly.
    bool pathPending() const { return watch_ && watch_->measuring(); }

signals:
    void stateChanged(wakedeck::SessionState state);
    void timelineEvent(const wakedeck::TimelineEvent& event);
    void finished(wakedeck::Outcome outcome, const QString& summary);
    void pathSettled();

private:
    void setState(SessionState state);
    void beginChecks();
    void runCheck();
    void onTailscaleRead(const TailscaleStatus& status);
    void startWatch(const TailscaleStatus& status);
    void onPcAnswered(bool atTimeout);
    void concludeTimeout();
    void onProbeFinished(const ProbeResult& result);
    void scheduleNextCheck();
    int nextCheckDelayMs() const;
    void onReady(const ProbeResult& result);
    void verifyChoice();
    void sendWake();
    void onWakeUnderway(const QString& summary);
    void onWakeFinished(Waker* source, bool ok, const QString& summary);
    void noteWakeResult(const Waker* source, const QString& summary);
    TimelineEvent wakeEvent(EventType type, EventKind kind, const QString& text, const QString& summary) const;
    void waitAfterWake(EventType type, const QString& summary);
    void startServiceWait();
    void tellHomeRoute();
    void askWhetherAtHome(const HomeRoute& route);
    void scheduleResend();
    void launch();
    void onLaunchFinished(bool ok, const QString& summary);
    void finish(Outcome outcome, const QString& summary);
    int elapsedMs() const;

    SessionConfig config_;
    SessionFactories factories_;
    SessionState state_ = SessionState::Idle;
    QElapsedTimer elapsed_;
    Observations observations_;
    int checksRun_ = 0;
    int waitStartMs_ = 0;  // a command has a separate time limit before waiting begins
    bool wakeSent_ = false;
    bool wakeUnderway_ = false;  // the first request counts as sent, but one of its routes is still at work
    bool finished_ = false;
    qint64 launchedPid_ = 0;
    qint64 runningPid_ = 0;
    QString launchedClient_;
    Probe* probe_ = nullptr;
    Waker* waker_ = nullptr;
    Launcher* launcher_ = nullptr;
    QTimer* resendTimer_ = nullptr;  // single shot; armed only while waiting with no waker in flight
    // Tailscale: read before the first check. If that answered, the watch follows
    // the computer from the wait on, and is asked once more at a timeout.
    TailscaleReader* tailscale_ = nullptr;
    TailscaleWatch* watch_ = nullptr;
    TailscaleStatus tailscaleKnown_;  // what the first read showed
    bool concluding_ = false;         // timed out; asking Tailscale once more before finishing
    bool pcAnsweredSaid_ = false;     // and nothing has changed since
    // The device that carries the wake request home, as the first read showed it.
    std::optional<HomeRoute> homeRoute_;
    TailscalePinger* homePinger_ = nullptr;
    // Learned timing.
    QElapsedTimer wakeClock_;         // started with the first wake request
    QTimer* longerTimer_ = nullptr;   // "Taking longer than usual"
    std::optional<qint64> wakeToReadyMs_;
    std::optional<OpenApp> openApp_;
    QDateTime choiceAt_;  // wall time includes sleep while the question is open
    QString choiceComputerId_;
    // Held from start() until Choosing or finish(), whatever the outcome, or until the session is destroyed.
    std::unique_ptr<KeepAwake> keepAwake_;
};

// "1st", "2nd", "3rd", "4th", "11th", "21st"
QString ordinal(int n);

}  // namespace wakedeck
