#include "RunController.h"

#include <QTimer>
#include <algorithm>
#include <utility>

#include "engine/BatchChecker.h"
#include "engine/Explain.h"
#include "engine/ProcessWatcher.h"
#include "engine/ProgramGuard.h"
#include "engine/QtWaker.h"
#include "engine/RunRecorder.h"
#include "engine/ServiceProbe.h"
#include "engine/SshHelp.h"
#include "engine/Tailscale.h"

namespace wakedeck::app {
namespace {

constexpr int kKeepWaitingMs = 60000;
constexpr int kProgressIntervalMs = 1000;
constexpr int kCountdownTickMs = 200;

QString stamp(const QDateTime& at) {
    return at.toString(QStringLiteral("HH:mm:ss"));
}

// The first line of a run's text as one sentence, for a notification.
QString oneSentence(const QString& text) {
    QString line = text.section(QLatin1Char('\n'), 0, 0).trimmed();
    if (!line.isEmpty() && !line.endsWith(QLatin1Char('.'))) line += QLatin1Char('.');
    return line;
}

int countdownSeconds(int ms) {
    return std::max(1, (ms + 999) / 1000);
}

bool hasClient(const Profile& profile) {
    return profile.client.preset != ClientConfig::Preset::None;
}

TimelineEvent lineNow(const QString& text, EventKind kind = EventKind::Info) {
    TimelineEvent event;
    event.at = QDateTime::currentDateTime();
    event.kind = kind;
    event.text = text;
    return event;
}

// The steps this computer's run can go through; see StepId.
std::vector<RunStep> stepsFor(RunKind kind, const Profile& profile) {
    std::vector<StepId> ids;
    switch (kind) {
    case RunKind::Connect:
        if (looksLikeTailscale(profile.check.host)) ids.push_back(StepId::Tailscale);
        if (profile.wake) ids.push_back(StepId::Wake);
        ids.push_back(StepId::Waiting);
        ids.push_back(StepId::Ready);
        if (hasClient(profile)) ids.push_back(StepId::Open);
        break;
    case RunKind::Check: ids = {StepId::Ready}; break;
    case RunKind::Wake: ids = {StepId::Wake}; break;
    case RunKind::Open: ids = {StepId::Open}; break;
    case RunKind::CheckAll:
    case RunKind::None: break;
    }
    std::vector<RunStep> steps;
    for (const StepId id : ids) {
        RunStep step;
        step.id = id;
        steps.push_back(step);
    }
    return steps;
}

}  // namespace

QString stepTitle(StepId id) {
    switch (id) {
    case StepId::Tailscale: return QStringLiteral("Tailscale");
    case StepId::Wake: return QStringLiteral("Wake request");
    case StepId::Waiting: return QStringLiteral("Waiting for an answer");
    case StepId::Ready: return QStringLiteral("Ready");
    case StepId::Open: return QStringLiteral("Open the client");
    }
    return {};
}

const RunStep* RunState::step(StepId id) const {
    const auto it = std::find_if(steps.begin(), steps.end(), [id](const RunStep& s) { return s.id == id; });
    return it == steps.end() ? nullptr : &*it;
}

RunController::RunController(FactoriesFor factoriesFor, TimingHistory history, QObject* parent)
    : QObject(parent), factoriesFor_(std::move(factoriesFor)), history_(std::move(history)),
      journal_(RunLog(RunLog::pathBesideHistory(history_.path()))) {
    clientWatcher_ = new ProcessWatcher(this);
    connect(clientWatcher_, &ProcessWatcher::exited, this, &RunController::onClientExited);
    setNotifier(nullptr);
    setDockProgress(nullptr);
    progressTimer_ = new QTimer(this);
    progressTimer_->setInterval(kProgressIntervalMs);
    connect(progressTimer_, &QTimer::timeout, this, [this] {
        updateProgress();
        emit ticked();
    });
    countdownTimer_ = new QTimer(this);
    countdownTimer_->setSingleShot(true);
    countdownTimer_->setTimerType(Qt::PreciseTimer);
    connect(countdownTimer_, &QTimer::timeout, this, &RunController::onCountdownEnded);
    countdownTick_ = new QTimer(this);
    countdownTick_->setInterval(kCountdownTickMs);
    connect(countdownTick_, &QTimer::timeout, this, [this] {
        state_.countdownText = countdownText();
        state_.headline = headline();
        emit ticked();
    });
    resultTimer_ = new QTimer(this);
    resultTimer_->setSingleShot(true);
    connect(resultTimer_, &QTimer::timeout, this, &RunController::quitNow);
    connect(this, &RunController::afterPlayFinished, this, [this](const QString&, AfterPlayResult result) { recordAfterPlay(result); });
    resetState();
    state_.headline = headline();
}

RunController::~RunController() {
    stopProgress();  // emits nothing: whoever listened may be half gone already
}

// ---- What to show -------------------------------------------------------------

RunActions RunController::actionsFor(const Profile* selected) const {
    RunActions can;
    const bool idle = !isRunning();
    can.connect = idle && selected;
    can.check = idle && selected;
    can.wake = idle && selected && selected->wake.has_value();
    can.open = idle && selected && hasClient(*selected);
    can.checkAll = idle;
    // Single steps cannot be cancelled, and neither can a client that is
    // already being opened: it would open all the same.
    can.cancel = isCountingDown() || isCheckingAfterPlay() || (session_ && !sessionIs(SessionState::Launching));
    can.keepWaiting = sessionIs(SessionState::Waiting) && !session_->concluding();
    can.tryAgain = idle && selected && !state_.explanation.isEmpty();
    can.answerOpenApp = sessionIs(SessionState::Choosing);
    can.quitNow = isCheckingAfterPlay() && state_.afterPlay->willQuit;
    can.showClientLog = shortSessionSince_.has_value();
    can.locateClient = idle && clientNotOpened_;
    // About the computer the run was for, whichever is selected now.
    can.copyRestartCommand = state_.awakeButSilent && runProfile_ && runProfile_->check.kind == ProbeKind::Sunshine;
    can.openTerminal = can.copyRestartCommand && sshUrl(runProfile_->client.sshUser, runProfile_->check.host).has_value();
    can.changeComputers = idle;
    return can;
}

void RunController::publish() {
    state_.running = isRunning();
    state_.phase = isCountingDown() ? RunPhase::CountingDown : phase_;
    state_.countdownText = countdownText();
    state_.headline = headline();
    emit changed();
}

// Only what was observed: a wake request that left is not a computer that is awake.
QString RunController::headline() const {
    if (isCountingDown()) return countdownText();
    switch (phase_) {
    case RunPhase::Idle:
    case RunPhase::CountingDown: return QStringLiteral("Not checked yet");
    case RunPhase::Checking: {
        if (state_.kind == RunKind::CheckAll) return QStringLiteral("Checking all computers…");
        const RunStep* tailscale = state_.step(StepId::Tailscale);
        if (tailscale && tailscale->state == StepState::Active) return QStringLiteral("Asking Tailscale…");
        return QStringLiteral("Checking…");
    }
    case RunPhase::Waking: return QStringLiteral("Sending the wake request…");
    case RunPhase::Waiting:
        if (session_ && session_->concluding()) return QStringLiteral("No answer in time");
        if (state_.awakeButSilent) return QStringLiteral("The PC is awake, waiting for %1…").arg(serviceName(runProfile_->check));
        return state_.wakeSends > 0 ? QStringLiteral("Wake request sent, waiting for an answer…")
                                    : QStringLiteral("Waiting for an answer…");
    case RunPhase::Choosing:
        return state_.openApp ? QStringLiteral("Ready, but %1 is open on the PC").arg(state_.openApp->shownName())
                              : QStringLiteral("Ready");
    case RunPhase::Opening:
        if (state_.kind == RunKind::Open) return QStringLiteral("Opening the client…");
        return state_.step(StepId::Open) ? QStringLiteral("Ready, opening the client…") : QStringLiteral("Ready");
    case RunPhase::Finished: return finalHeadline_;
    }
    return {};
}

void RunController::resetState() {
    dropPath();
    RunState fresh;
    fresh.computer = state_.computer;
    fresh.watchedClient = state_.watchedClient;  // the watch does not depend on what is shown
    if (isCheckingAfterPlay()) fresh.afterPlay = state_.afterPlay;  // nor does the check after playing
    fresh.wakeStatus = QStringLiteral("not sent");
    fresh.serviceStatus = QStringLiteral("not checked");
    state_ = std::move(fresh);
    phase_ = RunPhase::Idle;
    finalHeadline_.clear();
    clientNotOpened_ = false;
    approvalRequest_.reset();
    shortSessionSince_.reset();
    timeline_.clear();
    emit timelineCleared();
}

void RunController::clear() {
    if (isRunning()) return;
    resetState();
    publish();
}

void RunController::addLine(const TimelineEvent& event) {
    timeline_.push_back(event);
    emit lineAdded(event);
}

void RunController::note(const QString& text, EventKind kind) {
    addLine(lineNow(text, kind));
}

void RunController::tell(const QString& line, const QString& notice) {
    note(line);
    emit noticed(notice.isEmpty() ? line : notice);
}

// ---- Readable steps -------------------------------------------------------------

RunStep* RunController::findStep(StepId id) {
    return const_cast<RunStep*>(std::as_const(state_).step(id));
}

void RunController::startStep(StepId id) {
    RunStep* step = findStep(id);
    if (!step || step->state != StepState::Pending) return;
    step->state = StepState::Active;
    step->startedAt = QDateTime::currentDateTime();
}

void RunController::finishStep(StepId id, StepState state, const QString& detail) {
    RunStep* step = findStep(id);
    if (!step) return;
    step->state = state;
    step->detail = detail;
    if (state == StepState::Skipped && !step->startedAt.isValid()) return;  // it took no time at all
    step->endedAt = QDateTime::currentDateTime();
    if (!step->startedAt.isValid()) step->startedAt = step->endedAt;
}

void RunController::finishActiveSteps(StepState state, const QString& detail) {
    for (const RunStep& step : state_.steps) {
        if (step.state == StepState::Active) finishStep(step.id, state, detail);
    }
}

// ---- Starting and ending ----------------------------------------------------------

void RunController::beginDisplay(RunKind kind, RunPhase phase, const Profile& profile, const RunOptions& options) {
    // Something new starts: the previous client no longer quits WakeDeck, and
    // whether its PC sleeps no longer matters.
    stopWatchingClient();
    playing_.reset();
    networksAtReady_.reset();
    dropAfterPlay();
    shutDown_ = false;
    std::optional<TimelineEvent> first = options.firstLine;
    if (const auto cancelled = cancelCountdown()) first = cancelled;
    state_.computer = profile.name;
    resetState();
    runProfile_ = profile;
    phase_ = phase;
    state_.kind = kind;
    state_.startedAt = QDateTime::currentDateTime();
    state_.steps = stepsFor(kind, profile);
    if ((kind == RunKind::Connect || kind == RunKind::Open) && profile.client.streams()) {
        state_.app = profile.client.appName;
        state_.quality = profile.client.quality;
    }
    if (first) addLine(*first);
}

void RunController::beginStep(RunKind kind, RunPhase phase, const Profile& profile, const RunOptions& options) {
    beginDisplay(kind, phase, profile, options);
    stepInFlight_ = true;
}

void RunController::endStep(const QString& finalHeadline) {
    stepInFlight_ = false;
    phase_ = RunPhase::Finished;
    finalHeadline_ = finalHeadline;
    state_.endedAt = QDateTime::currentDateTime();
    publish();
    emit stepFinished();
}

// Asked before anything is checked or sent, so that the computer is not woken
// for a client that then may not open.
bool RunController::refusedForApproval(RunKind kind, ProgramNeed need, const SessionFactories& factories, const Profile& profile,
                                       const RunOptions& options) {
    const std::vector<ProgramUse> missing = factories.unapproved ? factories.unapproved(need) : std::vector<ProgramUse>();
    if (missing.empty()) return false;
    // No new run has started. Keep watching any existing client, including
    // when an unapproved link came in while that client was in use.
    auto first = options.firstLine;
    if (const auto cancelled = cancelCountdown()) first = cancelled;
    resetState();
    state_.computer = profile.name;
    state_.kind = kind;
    phase_ = RunPhase::Finished;
    state_.endedAt = state_.startedAt = QDateTime::currentDateTime();
    if (first) addLine(*first);
    state_.explanation = approvalRefusal(missing);
    finalHeadline_ = QStringLiteral("Not started: a program needs your approval");
    approvalRequest_ = ApprovalRequest{profile, kind, options, missing};
    note(finalHeadline_, EventKind::Failure);
    for (const ProgramUse& use : missing) note(describe(use));
    publish();
    emit approvalNeeded();
    return true;
}

bool RunController::startApproved(const ApprovalRequest& request) {
    const ApprovalRequest again = request;  // starting resets approvalRequest()
    switch (again.kind) {
    case RunKind::Connect: return connectTo(again.profile, again.options);
    case RunKind::Wake: return wakeOnly(again.profile, again.options);
    case RunKind::Open: return openClient(again.profile, again.options);
    case RunKind::None:
    case RunKind::Check:
    case RunKind::CheckAll: break;  // these run no program
    }
    return false;
}

// ---- Wake & Connect ----------------------------------------------------------------

bool RunController::connectTo(const Profile& chosen, const RunOptions& options) {
    if (isRunning()) return false;
    const auto choice = applyPlayChoice(chosen, {options.app, options.quality}, moonlight_);
    if (!choice.profile) return false;
    const Profile profile = *choice.profile;  // a copy: a listener may change the saved computers
    SessionFactories factories = factoriesFor_(profile);
    if (refusedForApproval(RunKind::Connect, ProgramNeed::Connect, factories, profile, options)) return false;
    beginDisplay(RunKind::Connect, RunPhase::Checking, profile, options);
    activeAtReady_.reset();
    runClock_.start();
    firstWakeClock_.invalidate();
    progressStartedThisRun_ = false;
    state_.serviceStatus = QStringLiteral("checking…");
    SessionConfig config = profile.toSessionConfig();
    config.learned = history_.learned(profile.name);
    // The learned time runs from the wake request: without one it says nothing.
    progressTypicalMs_ = profile.wake && config.learned ? config.learned->typicalMs : 0;
    progressLongerMs_ = config.learned ? config.learned->longerAfterMs : 0;
    progressLimitMs_ = profile.overallTimeoutMs;
    config.askAboutOpenApp = true;
    if (sessionConfigHook_) sessionConfigHook_(config);
    startStep(StepId::Tailscale);
    wireOpenApp(factories, profile);
    session_ = new Session(config, factories, this);
    connect(session_, &Session::timelineEvent, this, &RunController::onSessionEvent);
    connect(session_, &Session::stateChanged, this, &RunController::onSessionState);
    connect(session_, &Session::finished, this, &RunController::onSessionFinished);
    publish();
    session_->start();
    return true;
}

void RunController::onSessionEvent(const TimelineEvent& event) {
    addLine(event);
    switch (event.type) {
    case EventType::TailscaleShown:
    case EventType::TailscaleOff:
        if (RunStep* step = findStep(StepId::Tailscale)) step->detail = event.detail;
        break;
    case EventType::TailscaleChanged:
        // The ping was answered before this change; the next one will tell.
        state_.awakeButSilent = false;
        if (RunStep* step = findStep(StepId::Tailscale)) step->detail = event.detail;
        break;
    case EventType::PcAwake: state_.awakeButSilent = true; break;
    case EventType::ConnectionPath: state_.connectionPath = event.detail; break;
    case EventType::CheckStarted:
        if (const RunStep* step = findStep(StepId::Tailscale)) {
            // No line before the first check: the tool gave no answer.
            const QString detail = step->detail;
            finishStep(StepId::Tailscale, detail.isEmpty() ? StepState::Skipped : StepState::Done,
                       detail.isEmpty() ? QStringLiteral("no information") : detail);
        }
        break;
    case EventType::CheckNotReady:
        state_.serviceStatus = QStringLiteral("not ready yet, still checking… (%1)").arg(event.detail);
        updateBadge(state_.computer, false);
        break;
    case EventType::WakeSent:
    case EventType::WakePartlySent:
        ++state_.wakeSends;
        if (!firstWakeClock_.isValid()) firstWakeClock_.start();
        if (state_.wakeSends > 1) {
            // Resent while waiting: how often, and when the last one left.
            state_.wakeStatus = QStringLiteral("sent %1 times, last at %2 (%3)")
                                    .arg(state_.wakeSends)
                                    .arg(stamp(event.at), event.wakeSummary);
            if (RunStep* step = findStep(StepId::Wake)) step->detail = state_.wakeStatus;
            break;
        }
        state_.wakeStatus = QStringLiteral("sent at %1 (%2)").arg(stamp(event.at), event.wakeSummary);
        finishStep(StepId::Wake, StepState::Done, state_.wakeStatus);
        break;
    case EventType::WakeFailed:
        if (event.sendCount == 0) {
            state_.wakeStatus = event.wakeSummary;
            finishStep(StepId::Wake, StepState::Failed, event.wakeSummary);
        }
        break;
    case EventType::ServiceReady: {
        state_.awakeButSilent = false;
        networksAtReady_ = interfaces_();
        state_.serviceStatus = QStringLiteral("ready at %1").arg(stamp(event.at));
        // Before the client opens and takes the focus: whether WakeDeck was in
        // front decides the notification for the outcomes that follow.
        activeAtReady_ = isAppActive_ && isAppActive_();
        updateBadge(state_.computer, true);
        const RunStep* waiting = findStep(StepId::Waiting);
        if (waiting && waiting->state == StepState::Active) {
            finishStep(StepId::Waiting, StepState::Done);
        } else if (!waiting || waiting->state == StepState::Pending) {  // ready at the first check
            finishStep(StepId::Wake, StepState::Skipped, QStringLiteral("not needed"));
            finishStep(StepId::Waiting, StepState::Skipped, QStringLiteral("not needed"));
        }
        finishStep(StepId::Ready, StepState::Done, event.detail);
        break;
    }
    case EventType::Cancelled:
        // A late answer may no longer fit the PC. An ordinary Cancel has no
        // check result and needs no explanation or retry button.
        if (event.checkStatus) {
            state_.explanation = event.detail;
            updateBadge(state_.computer, *event.checkStatus == ProbeStatus::Ready);
        }
        break;
    default: break;  // the timeline line says it all
    }
    publish();
}

void RunController::onSessionState(SessionState state) {
    switch (state) {
    case SessionState::Checking:
        state_.openApp.reset();
        phase_ = RunPhase::Checking;
        break;
    case SessionState::Waking:
        phase_ = RunPhase::Waking;
        startStep(StepId::Wake);
        startProgress();
        break;
    case SessionState::Waiting:
        if (runProfile_ && runProfile_->wake && runProfile_->wake->usesCommand()) {
            runClock_.start();  // the command had a separate time limit
            if (state_.wakeSends == 0) progressTypicalMs_ = 0;
        }
        phase_ = RunPhase::Waiting;
        startStep(StepId::Waiting);
        startProgress();  // once per run: a run without a wake starts it here
        break;
    case SessionState::Choosing:
        phase_ = RunPhase::Choosing;
        state_.openApp = session_->openApp();
        stopProgress();
        publish();
        onOtherAppOpen();
        return;
    case SessionState::Launching:
        phase_ = RunPhase::Opening;
        state_.openApp.reset();
        startStep(StepId::Open);
        break;
    case SessionState::Idle:
    case SessionState::Done:
    case SessionState::Failed: return;  // onSessionFinished() follows at once
    }
    publish();
}

void RunController::recordTiming() {
    if (!session_->wakeToReadyMs()) return;
    // The history is disposable, so a failure is only noted.
    QString why;
    if (!history_.record(state_.computer, *session_->wakeToReadyMs(), QDateTime::currentDateTimeUtc(), &why)) {
        note(QStringLiteral("Could not remember how long this took: %1").arg(why));
    }
}

void RunController::onSessionFinished(Outcome outcome, const QString& summary) {
    if (!session_) return;
    // The sample ends when the PC answered. A failed launch or a cancelled
    // app choice afterwards does not invalidate it.
    recordTiming();
    const qint64 launchedPid = session_->launchedPid();
    const qint64 runningPid = session_->runningPid();
    const QString client = session_->launchedClient();
    state_.tailscaleStopped = outcome == Outcome::TimedOut && session_->observations().tailscale == TailscaleAtTimeout::NotRunning;
    const bool awakeOnly = outcome == Outcome::TimedOut && !state_.tailscaleStopped && awakeButSilent(session_->observations());
    QString why;
    const bool written = journal_.runEnded(makeRunRecord(state_.computer, state_.startedAt, outcome, summary, *session_, runProfile_->client), &why);
    if (session_->pathPending()) {
        keepForPath(session_);
    } else {
        session_->deleteLater();
    }
    session_ = nullptr;
    noteLogged(written, why);
    state_.awakeButSilent = awakeOnly;
    stopProgress();
    phase_ = RunPhase::Finished;
    state_.openApp.reset();
    state_.outcome = outcome;
    state_.endedAt = QDateTime::currentDateTime();

    switch (outcome) {
    case Outcome::ReadyWithoutWake:
    case Outcome::ReadyAfterWake:
    case Outcome::ReadyAfterWaiting: {
        const RunStep* ready = findStep(StepId::Ready);
        finalHeadline_ = QStringLiteral("Ready at %1").arg(stamp(ready ? ready->endedAt : state_.endedAt));
        state_.serviceStatus += QStringLiteral(". %1").arg(summary);
        if (!client.isEmpty()) {
            finalHeadline_ += QStringLiteral(", client opened");
            finishStep(StepId::Open, StepState::Done, client);
            watchClient(launchedPid, runningPid, client);
            // Only a process WakeDeck started can be followed to its end.
            if (runningPid > 0 && runningPid == ownedClientPid()) journal_.clientOpened(runningPid);
        }
        break;
    }
    case Outcome::TimedOut:
        finalHeadline_ = state_.tailscaleStopped ? QStringLiteral("Tailscale disconnected on this Mac")
                        : awakeOnly ? QStringLiteral("The PC is awake, but %1 is not answering").arg(serviceName(runProfile_->check))
                                   : QStringLiteral("No answer in time");
        state_.serviceStatus = QStringLiteral("not ready: timed out");
        state_.explanation = summary;
        finishActiveSteps(StepState::Failed, QStringLiteral("no answer in time"));
        break;
    case Outcome::WakeFailed:
        finalHeadline_ = QStringLiteral("The wake request could not be sent");
        state_.wakeStatus = QStringLiteral("failed");
        state_.serviceStatus = QStringLiteral("not ready; no further checks because the wake request failed");
        state_.explanation = summary;
        finishActiveSteps(StepState::Failed, QStringLiteral("could not be sent"));
        break;
    case Outcome::LaunchFailed:
        finalHeadline_ = QStringLiteral("Ready, but the client could not be opened");
        state_.explanation = QStringLiteral("The service is ready, but the client could not be opened.\n%1").arg(summary);
        clientNotOpened_ = runProfile_ && hasClient(*runProfile_);
        finishActiveSteps(StepState::Failed, summary);
        break;
    case Outcome::Cancelled:
        finalHeadline_ = QStringLiteral("Cancelled");
        state_.serviceStatus = QStringLiteral("cancelled");
        finishActiveSteps(StepState::Cancelled, QStringLiteral("cancelled"));
        break;
    case Outcome::TailscaleOff: {
        finalHeadline_ = QStringLiteral("Tailscale is off on this Mac");
        state_.serviceStatus = QStringLiteral("not checked: Tailscale is off on this Mac");
        state_.explanation = summary;
        const RunStep* step = findStep(StepId::Tailscale);
        finishActiveSteps(StepState::Failed, step ? step->detail : QString());
        updateBadge(state_.computer, std::nullopt);  // nothing is known about it any more
        break;
    }
    }
    publish();
    notifyRunEnded(outcome, summary);
    emit runFinished(outcome);
}

// ---- After a run ----------------------------------------------------------------------

// The client opened before the way to the computer was measured: the finished
// session stays until that answer, unless something else starts first.
void RunController::keepForPath(Session* session) {
    pathSession_ = session;
    connect(session, &Session::pathSettled, this, &RunController::dropPath);
}

void RunController::dropPath() {
    if (!pathSession_) return;
    pathSession_->disconnect(this);
    pathSession_->deleteLater();
    pathSession_ = nullptr;
}

void RunController::noteLogged(bool written, const QString& why) {
    // Like the timing history it is disposable, so a failure is only noted.
    if (!written) note(QStringLiteral("Could not write the list of recent runs: %1").arg(why));
    emit runLogChanged();
}

void RunController::recordAfterPlay(AfterPlayResult result) {
    QString why;
    const bool written = journal_.afterPlay(result, &why);
    noteLogged(written, why);
}

bool RunController::openTerminal() {
    if (!actionsFor(nullptr).openTerminal) return false;
    const QString host = runProfile_->check.host.trimmed();
    const bool opened = openUrl_ && openUrl_(*sshUrl(runProfile_->client.sshUser, host));
    note(opened ? QStringLiteral("Asked macOS to open an SSH connection to %1").arg(host)
                : QStringLiteral("An SSH connection to %1 could not be opened: macOS refused it").arg(host),
         opened ? EventKind::Info : EventKind::Failure);
    return opened;
}

bool RunController::copyRestartCommand() {
    if (!actionsFor(nullptr).copyRestartCommand || !copyText_ || !copyText_(restartSunshineCommand())) return false;
    note(QStringLiteral("Copied the command that restarts Sunshine; run it on the PC as an administrator"));
    return true;
}

ReadinessCheck* RunController::newReadinessCheck(const Profile& profile, QObject* parent) const {
    ReadinessFactories factories = readinessFactories(journal_.log(), history_);
    const SessionFactories run = factoriesFor_(profile);
    factories.probe = run.probe;
    factories.tailscale = run.tailscale;
    factories.interfaces = run.interfaces;
    return new ReadinessCheck(profile, factories, parent);
}

WakeTest* RunController::newWakeTest(const Profile& profile, QObject* parent, const WakeTestConfig& testConfig, QString* refusal) {
    if (isRunning()) return nullptr;
    const SessionFactories factories = factoriesFor_(profile);
    if (factories.unapproved) {
        const auto missing = factories.unapproved(ProgramNeed::Wake);
        if (!missing.empty()) {
            if (refusal) *refusal = approvalRefusal(missing);
            return nullptr;
        }
    }
    SessionConfig config = profile.toSessionConfig();
    if (sessionConfigHook_) sessionConfigHook_(config);
    auto* test = new WakeTest(profile.name, config, factories, testConfig, parent);
    const auto busy = std::make_shared<bool>(false);
    const auto setBusy = [this, busy](bool on) {
        if (*busy == on) return;
        *busy = on;
        stepInFlight_ = on;
        publish();
    };
    connect(test, &WakeTest::stageChanged, this, [this, setBusy](WakeTestStage stage) {
        if (stage == WakeTestStage::CheckingAsleep) {
            cancelCountdown();
            stopWatchingClient();
            playing_.reset();
            networksAtReady_.reset();
            dropAfterPlay();
        }
        setBusy(stage != WakeTestStage::Finished);
    });
    connect(test, &QObject::destroyed, this, [setBusy] { setBusy(false); });
    connect(test, &WakeTest::finished, this, [this, test, name = profile.name](WakeTestResult) {
        QString why;
        if (test->wakeToReadyMs()) history_.record(name, *test->wakeToReadyMs());
        if (!test->record()) return;
        const bool written = journal_.log().record(*test->record(), &why);
        noteLogged(written, why);
    });
    return test;
}

bool RunController::keepWaiting() {
    if (!session_) return false;
    const bool extended = session_->extendTimeout(kKeepWaitingMs);  // false: timed out already, only finishing
    if (extended) {
        note(QStringLiteral("Waiting one more minute"));
        progressLimitMs_ += kKeepWaitingMs;
        updateProgress();
    }
    publish();
    return extended;
}

bool RunController::cancel() {
    const bool counting = cancelCountdown().has_value();
    if (stopAfterPlay()) return true;
    if (!session_ || sessionIs(SessionState::Launching)) return counting;
    session_->cancel();
    return true;
}

void RunController::shutDown() {
    shutDown_ = true;
    cancelCountdown();
    dropAfterPlay();
    if (session_) session_->cancel();
    stopProgress();
    publish();
}

// ---- Single steps --------------------------------------------------------------------

bool RunController::checkOnly(const Profile& chosen, const RunOptions& options) {
    if (isRunning()) return false;
    const Profile profile = chosen;
    beginStep(RunKind::Check, RunPhase::Checking, profile, options);
    state_.serviceStatus = QStringLiteral("checking…");
    startStep(StepId::Ready);
    publish();
    note(QStringLiteral("Checking %1").arg(describe(profile.check)));
    const SessionFactories factories = factoriesFor_(profile);
    Probe* probe = factories.probe(profile.check, this);
    const QString host = profile.check.host;
    connect(probe, &Probe::finished, this, [this, probe, host, tailscale = factories.tailscale](const ProbeResult& result) {
        probe->deleteLater();
        showCheckResult(result);
        const QString final = result.ready() ? QStringLiteral("Ready at %1").arg(stamp(QDateTime::currentDateTime()))
                                             : QStringLiteral("Not ready: %1").arg(statusName(result.status));
        // Not ready on a Tailscale host: one more line with what Tailscale shows,
        // as `check` prints it; nothing when the tool gives no answer.
        TailscaleReader* reader = !result.ready() && looksLikeTailscale(host) && tailscale ? tailscale(this) : nullptr;
        if (!reader) {
            endStep(final);
            emit checkFinished(result.ready());
            return;
        }
        publish();
        connect(reader, &TailscaleReader::finished, this, [this, reader, host, final](const TailscaleStatus& status) {
            reader->deleteLater();
            const QString line = describeTailscale(status, host);
            if (!line.isEmpty()) tell(line);
            endStep(final);
            emit checkFinished(false);
        });
        reader->start();
    });
    probe->start();
    return true;
}

void RunController::showCheckResult(const ProbeResult& result) {
    const bool ready = result.ready();
    const QString why = QStringLiteral("%1 (%2)").arg(statusName(result.status), result.detail);
    TimelineEvent event = lineNow(ready ? QStringLiteral("Ready: %1").arg(result.detail) : QStringLiteral("Not ready: %1").arg(why),
                                  ready ? EventKind::Ready : EventKind::Info);
    event.type = ready ? EventType::ServiceReady : EventType::CheckNotReady;
    event.checkStatus = result.status;
    event.checkNumber = 1;
    event.detail = result.detail;
    addLine(event);
    state_.serviceStatus = ready ? QStringLiteral("ready at %1 (%2)").arg(stamp(event.at), result.detail)
                                 : QStringLiteral("not ready: %1").arg(why);
    finishStep(StepId::Ready, ready ? StepState::Done : StepState::Failed, ready ? result.detail : why);
    updateBadge(state_.computer, ready);
}

bool RunController::wakeOnly(const Profile& chosen, const RunOptions& options) {
    if (isRunning() || !chosen.wake) return false;
    const Profile profile = chosen;
    const SessionFactories factories = factoriesFor_(profile);
    if (refusedForApproval(RunKind::Wake, ProgramNeed::Wake, factories, profile, options)) return false;
    beginStep(RunKind::Wake, RunPhase::Waking, profile, options);
    state_.wakeStatus = QStringLiteral("sending…");
    startStep(StepId::Wake);
    publish();
    Waker* waker = factories.waker(*profile.wake, this);
    connect(waker, &Waker::finished, this, [this, waker](bool allSent, const QString& summary) {
        waker->deleteLater();
        showWakeResult(allSent, summary, waker->result());
        const bool ran = waker->result() && waker->result()->commandRan;
        endStep(allSent ? QStringLiteral("Wake request sent, not checked yet")
                        : ran ? QStringLiteral("The wake command failed. Check whether the PC answers.")
                              : QStringLiteral("The wake request could not be sent"));
    });
    waker->start();
    return true;
}

void RunController::showWakeResult(bool sent, const QString& summary, const std::optional<WakeResult>& result) {
    const TimelineEvent event = lineNow((sent ? QStringLiteral("Wake request sent: %1") : QStringLiteral("Wake request failed: %1")).arg(summary),
                                        sent ? EventKind::WakeSent : EventKind::Failure);
    addLine(event);
    if (sent) ++state_.wakeSends;
    state_.wakeStatus = sent ? QStringLiteral("sent at %1 (%2)").arg(stamp(event.at), summary) : QStringLiteral("failed: %1").arg(summary);
    finishStep(StepId::Wake, sent ? StepState::Done : StepState::Failed, state_.wakeStatus);
    if (!sent) return;
    if (result && result->commands > 0) {  // a command proves something else than packets do
        note(QStringLiteral("This confirms %1. Use Check now or Connect to find out.").arg(wakeConfirms(*result)));
        return;
    }
    note(QStringLiteral("This confirms the packets left this Mac, not that the computer is awake. Use Check now or Connect to find out."));
}

bool RunController::openClient(const Profile& chosen, const RunOptions& options) {
    if (isRunning() || !hasClient(chosen)) return false;
    const auto choice = applyPlayChoice(chosen, {options.app, options.quality}, moonlight_);
    if (!choice.profile) return false;
    const Profile profile = *choice.profile;
    SessionFactories factories = factoriesFor_(profile);
    if (refusedForApproval(RunKind::Open, ProgramNeed::Open, factories, profile, options)) return false;
    beginStep(RunKind::Open, RunPhase::Opening, profile, options);
    startStep(StepId::Open);
    publish();
    Launcher* launcher = factories.launcher(this);
    note(QStringLiteral("Launching %1").arg(launcher->describe()));
    connect(launcher, &Launcher::finished, this, [this, launcher](bool ok, const QString& summary) {
        launcher->deleteLater();
        note(summary, ok ? EventKind::Info : EventKind::Failure);
        finishStep(StepId::Open, ok ? StepState::Done : StepState::Failed, ok ? launcher->describe() : summary);
        if (ok) {
            watchClient(launcher->launchedPid(), launcher->runningPid(), launcher->describe());
            if (launcher->launchedPid() > 0) journal_.forgetRun();  // another client than the last run's
        } else {
            state_.explanation = summary;
            clientNotOpened_ = true;
        }
        endStep(ok ? QStringLiteral("Client opened") : QStringLiteral("The client could not be opened"));
    });
    launcher->start();
    return true;
}

bool RunController::checkAll(const std::vector<Profile>& profiles, const RunOptions& options) {
    if (isRunning()) return false;
    if (profiles.empty()) {
        cancelCountdown();
        state_.serviceStatus = QStringLiteral("checked all: 0 of 0 ready");
        publish();
        emit checkAllFinished(0, 0);
        return true;
    }
    Profile everyone;
    everyone.name.clear();  // the timeline belongs to no single computer
    beginStep(RunKind::CheckAll, RunPhase::Checking, everyone, options);
    publish();
    note(QStringLiteral("Checking all %1 computers…").arg(profiles.size()));

    auto* checker = new BatchChecker(
        profiles, [this](const Profile& p, QObject* parent) -> Probe* { return factoriesFor_(p).probe(p.check, parent); }, 0, this);
    connect(checker, &BatchChecker::itemFinished, this, [this](int, const BatchCheckEntry& entry) {
        const bool ready = entry.result.ready();
        setBadge(entry.profileName, ready);
        note(QStringLiteral("%1: %2 (%3, %4 ms)")
                 .arg(entry.profileName, ready ? QStringLiteral("ready") : QStringLiteral("not ready"), entry.result.detail)
                 .arg(entry.result.elapsedMs),
             ready ? EventKind::Ready : EventKind::Failure);
    });
    connect(checker, &BatchChecker::finished, this, [this, checker](const std::vector<BatchCheckEntry>& entries) {
        const int total = static_cast<int>(entries.size());
        const int ready = static_cast<int>(
            std::count_if(entries.begin(), entries.end(), [](const BatchCheckEntry& e) { return e.result.ready(); }));
        state_.serviceStatus = QStringLiteral("checked all: %1 of %2 ready").arg(ready).arg(total);
        note(QStringLiteral("Checked %1 computer(s): %2 ready, %3 not ready").arg(total).arg(ready).arg(total - ready));
        checker->deleteLater();
        endStep(QStringLiteral("%1 of %2 computers ready").arg(ready).arg(total));
        emit checkAllFinished(ready, total);
    });
    checker->start();
    return true;
}

// ---- Labels and records of the saved computers ------------------------------------------

std::optional<CheckBadge> RunController::badge(const QString& computer) const {
    for (const auto& [name, badge] : badges_) {
        if (sameProfileName(name, computer)) return badge;
    }
    return std::nullopt;
}

void RunController::setBadge(const QString& computer, bool ready) {
    for (auto it = badges_.begin(); it != badges_.end();) {
        it = sameProfileName(it->first, computer) ? badges_.erase(it) : std::next(it);
    }
    badges_[computer] = CheckBadge{ready, QDateTime::currentDateTime()};
    emit badgeChanged(computer);
    emit observed(computer, ready);
}

// A later result for one computer. Only Check All hands out labels, so a
// computer without one stays without. nullopt: nothing is known now.
void RunController::updateBadge(const QString& computer, std::optional<bool> ready) {
    if (!badge(computer)) {
        emit observed(computer, ready);
        return;
    }
    if (ready) {
        setBadge(computer, *ready);
    } else {
        clearBadge(computer);
        emit observed(computer, ready);
    }
}

void RunController::clearBadge(const QString& computer) {
    bool had = false;
    for (auto it = badges_.begin(); it != badges_.end();) {
        const bool same = sameProfileName(it->first, computer);
        had = had || same;
        it = same ? badges_.erase(it) : std::next(it);
    }
    if (had) emit badgeChanged(computer);
}

void RunController::computerChanged(const QString& oldName, const QString& newName) {
    clearBadge(oldName);
    clearBadge(newName);
    if (sameProfileName(oldName, newName)) return;
    QString why;
    if (!history_.rename(oldName, newName, &why)) note(QStringLiteral("Could not move the timing history to %1: %2").arg(newName, why));
    if (!journal_.computerRenamed(oldName, newName, &why)) note(QStringLiteral("Could not move the recent runs to %1: %2").arg(newName, why));
    emit runLogChanged();
}

void RunController::computerRemoved(const QString& name) {
    clearBadge(name);
    QString why;
    if (!history_.remove(name, &why)) note(QStringLiteral("Could not remove the timing history of %1: %2").arg(name, why));
    if (!journal_.computerRemoved(name, &why)) note(QStringLiteral("Could not remove the recent runs of %1: %2").arg(name, why));
    emit runLogChanged();
}

// ---- The client WakeDeck opened -----------------------------------------------------------

bool RunController::isWatchingClient() const {
    return quitArmed_ && clientWatcher_->isWatching();
}

qint64 RunController::watchedClientPid() const {
    return isWatchingClient() ? clientWatcher_->pid() : 0;
}

qint64 RunController::ownedClientPid() const {
    return clientWatcher_->pid();
}

void RunController::setQuitWhenClientCloses(bool on) {
    quitWhenClientCloses_ = on;
    if (!on && isCheckingAfterPlay() && state_.afterPlay->willQuit) {
        // The check goes on, but WakeDeck stays open; with the result already
        // shown, nothing is left to do.
        if (state_.afterPlay->result) {
            stopAfterPlay();
            return;
        }
        state_.afterPlay->willQuit = false;
        state_.afterPlay->text = QStringLiteral("%1 closed. Checking whether the PC went to sleep…").arg(state_.afterPlay->client);
        note(QStringLiteral("WakeDeck stays open when the check is over"));
        publish();
        return;
    }
    if (on || !isWatchingClient()) return;
    const QString client = state_.watchedClient;
    stopWatchingClient();
    note(QStringLiteral("No longer watching %1; WakeDeck stays open when it closes").arg(client));
    publish();
}

void RunController::stopWatchingClient() {
    quitArmed_ = false;
    state_.watchedClient.clear();
}

void RunController::watchClient(qint64 launchedPid, qint64 runningPid, const QString& client) {
    stopWatchingClient();
    qint64 pid = 0;
    bool reused = false;
    if (launchedPid > 0) {
        // A process WakeDeck started: from now on it is the one WakeDeck owns,
        // whether or not the option is on.
        if (!clientWatcher_->watch(launchedPid)) {
            if (quitWhenClientCloses_) {
                tell(QStringLiteral("Could not watch %1 (process %2); WakeDeck stays open when it closes").arg(client).arg(launchedPid),
                     QStringLiteral("WakeDeck stays open after you play: it could not follow the app it opened."));
            }
            return;
        }
        pid = launchedPid;
    } else if (runningPid > 0 && runningPid == clientWatcher_->pid()) {
        // The system brought a copy to the front that WakeDeck started earlier and
        // that has been running ever since: still WakeDeck's own.
        pid = runningPid;
        reused = true;
    }
    if (pid > 0 && runProfile_) {
        Playing playing{*runProfile_, client, !reused, QDateTime::currentDateTime(), {}};
        playing.clock.start();
        playing_ = playing;
    }
    if (!quitWhenClientCloses_) return;
    if (pid <= 0) {
        // Only a process WakeDeck started itself is watched; a copy the user had
        // opened, which the system just brought to the front, is left alone.
        tell(QStringLiteral("Not watching %1: WakeDeck did not start the running copy (it was open already), "
                            "so WakeDeck stays open")
                 .arg(client),
             QStringLiteral("WakeDeck stays open after you play: the app was open already."));
        return;
    }
    quitArmed_ = true;
    state_.watchedClient = client;
    note(QStringLiteral("Watching %1 (process %2%3) — WakeDeck will quit when it closes")
             .arg(client)
             .arg(pid)
             .arg(reused ? QStringLiteral(", opened by WakeDeck earlier") : QString()));
}

// ---- Notification ----------------------------------------------------------------------------

void RunController::setNotifier(std::unique_ptr<Notifier> notifier) {
    notifier_ = notifier ? std::move(notifier) : std::make_unique<NoNotifier>();
    connect(notifier_.get(), &Notifier::refused, this, &RunController::onNotificationsRefused);
}

void RunController::notifyRunEnded(Outcome outcome, const QString& summary) {
    if (!notifyWhenReady_) return;
    // A ready service is judged by the moment it answered (the client opened
    // afterwards takes the focus); every other ending by the state now.
    const bool afterReady =
        outcome == Outcome::ReadyWithoutWake || outcome == Outcome::ReadyAfterWake ||
        outcome == Outcome::ReadyAfterWaiting || outcome == Outcome::LaunchFailed;
    const bool active = afterReady && activeAtReady_ ? *activeAtReady_ : (isAppActive_ && isAppActive_());
    if (active) return;
    const QString name = state_.computer;
    QString title;
    QString body;
    switch (outcome) {
    case Outcome::ReadyWithoutWake:
    case Outcome::ReadyAfterWake:
    case Outcome::ReadyAfterWaiting:
        title = QStringLiteral("%1 is ready").arg(name);
        body = oneSentence(summary);
        break;
    case Outcome::TimedOut:
        title = QStringLiteral("%1 did not answer").arg(name);
        body = state_.tailscaleStopped ? QStringLiteral("Reconnect Tailscale on this Mac, then try again.")
               : state_.awakeButSilent ? QStringLiteral("The PC is awake, but %1 is not answering.").arg(serviceName(runProfile_->check))
               : runProfile_ ? QStringLiteral("No answer from %1 within %2.")
                                 .arg(describe(runProfile_->check), formatDuration(static_cast<int>(progressLimitMs_)))
                           : QStringLiteral("No answer within the time limit.");
        break;
    case Outcome::WakeFailed:
        title = QStringLiteral("Could not wake %1").arg(name);
        body = oneSentence(summary);
        break;
    case Outcome::LaunchFailed:
        title = QStringLiteral("%1 is ready, but the client did not open").arg(name);
        body = oneSentence(QStringLiteral("The service answered, but the client could not be opened: %1").arg(summary));
        break;
    case Outcome::TailscaleOff:
        title = QStringLiteral("%1 cannot be reached").arg(name);
        body = summary;
        break;
    case Outcome::Cancelled: return;
    }
    notifier_->notify(title, body);
    emit attentionRequested();
}

void RunController::onNotificationsRefused() {
    if (refusalNoted_) return;
    refusalNoted_ = true;
    tell(QStringLiteral("Notifications are switched off for WakeDeck (System Settings ▸ Notifications)"));
}

// ---- Progress ----------------------------------------------------------------------------------

void RunController::setDockProgress(std::unique_ptr<DockProgress> dock) {
    if (dock_ && waitClock_.isValid()) dock_->clear();
    dock_ = dock ? std::move(dock) : std::make_unique<NoDockProgress>();
    updateProgress();
}

void RunController::setProgressIntervalMs(int ms) {
    progressTimer_->setInterval(ms > 0 ? ms : kProgressIntervalMs);
}

void RunController::startProgress() {
    if (waitClock_.isValid() || progressStartedThisRun_) return;
    progressStartedThisRun_ = true;
    waitClock_.start();
    progressTimer_->start();
    updateProgress();
}

void RunController::updateProgress() {
    if (!waitClock_.isValid()) return;
    // Without a learned time the bar runs against the limit, which counts from
    // the start of the run; with one, from the first wake request, as the
    // history measures it.
    qint64 elapsed = runClock_.elapsed();
    if (progressTypicalMs_ > 0) elapsed = firstWakeClock_.isValid() ? firstWakeClock_.elapsed() : 0;
    state_.progress = waitProgress(elapsed, progressTypicalMs_, progressLimitMs_, progressLongerMs_);
    dock_->setProgress(state_.progress->fraction);
}

void RunController::stopProgress() {
    progressTimer_->stop();
    if (!waitClock_.isValid()) return;
    waitClock_.invalidate();
    state_.progress.reset();
    dock_->clear();
}

// ---- Connect on Launch countdown ------------------------------------------------------------------

void RunController::startCountdown(const QString& computer, int ms) {
    if (isRunning() || computer.isEmpty()) return;
    cancelCountdown();
    state_.computer = computer;
    countdownName_ = computer;
    countdownMs_ = std::max(0, ms);
    const int seconds = countdownSeconds(countdownMs_);
    countdownLine_ = lineNow(QStringLiteral("Connect on launch: %1 in %2 (Cancel to stay in WakeDeck)")
                                 .arg(computer, seconds == 1 ? QStringLiteral("1 second") : QStringLiteral("%1 seconds").arg(seconds)));
    addLine(countdownLine_);
    countdownTimer_->start(countdownMs_);
    countdownTick_->start();
    publish();
}

QString RunController::countdownText() const {
    if (!isCountingDown()) return {};
    const int remaining = countdownTimer_->isActive() ? countdownTimer_->remainingTime() : 0;
    const int seconds = std::min(countdownSeconds(remaining), countdownSeconds(countdownMs_));
    return QStringLiteral("Connecting to %1 in %2 s…").arg(countdownName_).arg(seconds);
}

void RunController::stopCountdown() {
    countdownTimer_->stop();
    countdownTick_->stop();
    countdownName_.clear();
    publish();
}

std::optional<TimelineEvent> RunController::cancelCountdown() {
    if (!isCountingDown()) return std::nullopt;
    stopCountdown();
    const TimelineEvent line = lineNow(QStringLiteral("Connect on launch cancelled"));
    addLine(line);
    return line;
}

void RunController::onCountdownEnded() {
    if (!isCountingDown()) return;  // ended by the user before this tick was delivered
    const QString name = countdownName_;
    const TimelineEvent line = countdownLine_;
    stopCountdown();
    if (!isRunning()) emit countdownEnded(name, line);
}

}  // namespace wakedeck::app
