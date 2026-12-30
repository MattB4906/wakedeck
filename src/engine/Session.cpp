#include "Session.h"

#include <QTimer>
#include <algorithm>
#include <limits>
#include <utility>

namespace wakedeck {

QString stateName(SessionState state) {
    switch (state) {
    case SessionState::Idle: return QStringLiteral("idle");
    case SessionState::Checking: return QStringLiteral("checking");
    case SessionState::Waking: return QStringLiteral("waking");
    case SessionState::Waiting: return QStringLiteral("waiting");
    case SessionState::Choosing: return QStringLiteral("choosing");
    case SessionState::Launching: return QStringLiteral("launching");
    case SessionState::Done: return QStringLiteral("done");
    case SessionState::Failed: break;
    }
    return QStringLiteral("failed");
}

QString outcomeName(Outcome outcome) {
    switch (outcome) {
    case Outcome::ReadyWithoutWake: return QStringLiteral("ready, no wake needed");
    case Outcome::ReadyAfterWake: return QStringLiteral("ready after wake");
    case Outcome::ReadyAfterWaiting: return QStringLiteral("ready after waiting");
    case Outcome::TimedOut: return QStringLiteral("timed out");
    case Outcome::WakeFailed: return QStringLiteral("wake request failed");
    case Outcome::LaunchFailed: return QStringLiteral("client not launched");
    case Outcome::TailscaleOff: return QStringLiteral("Tailscale not connected");
    case Outcome::Cancelled: break;
    }
    return QStringLiteral("cancelled");
}

QString ordinal(int n) {
    const int lastTwo = n % 100;
    const int last = n % 10;
    const char* suffix = "th";
    if (lastTwo < 11 || lastTwo > 13) {
        if (last == 1) suffix = "st";
        if (last == 2) suffix = "nd";
        if (last == 3) suffix = "rd";
    }
    return QString::number(n) + QLatin1String(suffix);
}

TimelineEvent makeEvent(EventType type, EventKind kind, const QString& text, const QString& detail) {
    TimelineEvent event;
    event.at = QDateTime::currentDateTime();
    event.kind = kind;
    event.text = text;
    event.type = type;
    event.detail = detail;
    return event;
}

void NoLauncher::start() {
    QTimer::singleShot(0, this, [this] {
        emit finished(true, QStringLiteral("No client configured for this computer; nothing launched."));
    });
}

Session::Session(SessionConfig config, SessionFactories factories, QObject* parent)
    : QObject(parent), config_(std::move(config)), factories_(std::move(factories)) {
    observations_.check = config_.check;
    observations_.wakeConfigured = config_.wake.has_value();
}

void Session::start() {
    if (state_ != SessionState::Idle) return;
    // The Mac must not fall asleep while the run waits; the display may.
    if (factories_.keepAwake) keepAwake_ = factories_.keepAwake(QString::fromLatin1(kKeepAwakeReason));
    elapsed_.start();
    setState(SessionState::Checking);
    // A Tailscale host, or a home device to watch: first ask Tailscale on this
    // Mac, without blocking. Otherwise, or without an answer from the tool, go
    // straight to the checks.
    const bool watchHome = config_.wake && !config_.wake->homeDevice.isEmpty();
    if ((looksLikeTailscale(config_.check.host) || watchHome) && factories_.tailscale) {
        tailscale_ = factories_.tailscale(this);
        if (tailscale_) {
            connect(tailscale_, &TailscaleReader::finished, this, &Session::onTailscaleRead);
            tailscale_->start();
            return;
        }
    }
    beginChecks();
}

void Session::beginChecks() {
    const QString target = describe(config_.check);
    emit timelineEvent(makeEvent(EventType::CheckStarted, EventKind::Info, QStringLiteral("Checking %1").arg(target), target));
    runCheck();
}

void Session::onTailscaleRead(const TailscaleStatus& status) {
    if (tailscale_) {
        tailscale_->deleteLater();
        tailscale_ = nullptr;
    }
    if (finished_) return;

    if (config_.wake) homeRoute_ = homeRouteOf(status, *config_.wake);
    // Missing, failing or slow tool: exactly as without Tailscale. The same for a
    // host outside Tailscale, which was asked about only because of the home device.
    if (!status.available || !looksLikeTailscale(config_.check.host)) {
        beginChecks();
        return;
    }
    if (!status.running()) {
        const QString line = describeTailscale(status, config_.check.host);
        emit timelineEvent(makeEvent(EventType::TailscaleOff, EventKind::Failure, line, line));
        finish(Outcome::TailscaleOff, QStringLiteral("%1, so %2 cannot be reached. Turn Tailscale on and try again.")
                                          .arg(line, config_.check.host.trimmed()));
        return;
    }
    const QString line = describeTailscale(status, config_.check.host);
    emit timelineEvent(makeEvent(EventType::TailscaleShown, EventKind::Info, line, line));
    startWatch(status);
    beginChecks();
}

void Session::startWatch(const TailscaleStatus& status) {
    tailscaleKnown_ = status;
    watch_ = new TailscaleWatch(config_.check.host, factories_.tailscale, factories_.tailscalePinger, config_.tailscaleWatch, this);
    connect(watch_, &TailscaleWatch::changed, this, [this](const QString& line, bool bad) {
        if (finished_ || concluding_) return;
        pcAnsweredSaid_ = false;  // the answer was given before this change
        emit timelineEvent(makeEvent(EventType::TailscaleChanged, bad ? EventKind::Failure : EventKind::Info, line, line));
    });
    connect(watch_, &TailscaleWatch::answered, this, [this] {
        if (!finished_ && !concluding_) onPcAnswered(false);
    });
    connect(watch_, &TailscaleWatch::concluded, this, [this](TailscaleAtTimeout shown, PingAtTimeout ping) {
        if (finished_) return;
        observations_.tailscale = shown;
        observations_.ping = ping;
        if (ping == PingAtTimeout::Answered) onPcAnswered(true);
        finish(Outcome::TimedOut, explainTimeout(observations_));
    });
    connect(watch_, &TailscaleWatch::pathMeasured, this, [this](const TailscalePong& pong) {
        const QString line = describePath(pong);
        if (!line.isEmpty()) emit timelineEvent(makeEvent(EventType::ConnectionPath, EventKind::Info, line, line));
    });
    connect(watch_, &TailscaleWatch::pathSettled, this, &Session::pathSettled);
}

// The computer's own Tailscale answered, so the computer is awake, whatever its service does.
void Session::onPcAnswered(bool atTimeout) {
    observations_.pingAnsweredAt = QDateTime::currentDateTime();
    if (pcAnsweredSaid_ || (atTimeout && !awakeButSilent(observations_))) return;
    pcAnsweredSaid_ = true;
    const QString service = serviceName(config_.check);
    emit timelineEvent(makeEvent(EventType::PcAwake, EventKind::Info,
                                 atTimeout ? QStringLiteral("The PC is awake: it answered through Tailscale, but %1 did not").arg(service)
                                           : QStringLiteral("The PC is awake: it answers through Tailscale, but %1 does not yet").arg(service)));
}

void Session::concludeTimeout() {
    observations_.elapsedMs = elapsedMs();
    // Set before the line goes out, so whoever shows it already sees that the
    // run is over: no more checks, resends or "Keep waiting".
    if (watch_) concluding_ = true;
    emit timelineEvent(makeEvent(EventType::TimedOut, EventKind::Failure,
                                 QStringLiteral("Timed out after %1").arg(formatDuration(elapsedMs()))));
    if (concluding_) {
        // Ask Tailscale once more, then finish.
        if (resendTimer_) resendTimer_->stop();
        watch_->conclude();
        return;
    }
    finish(Outcome::TimedOut, explainTimeout(observations_));
}

void Session::cancel() {
    if (finished_) return;
    QString text = QStringLiteral("Cancelled after %1").arg(formatDuration(elapsedMs()));
    // The system was already asked to open the client; nothing can call that back.
    if (launcher_ && launcher_->configured()) {
        text += QStringLiteral(" while %1 was being opened; it may still open").arg(launcher_->describe());
    }
    emit timelineEvent(makeEvent(EventType::Cancelled, EventKind::Failure, text));
    finish(Outcome::Cancelled, text + QLatin1Char('.'));
}

bool Session::canCancel() const {
    return !finished_ && state_ != SessionState::Idle && state_ != SessionState::Launching;
}

bool Session::extendTimeout(int extraMs) {
    if (finished_ || concluding_ || extraMs <= 0) return false;  // too late: the run has timed out
    config_.overallTimeoutMs += extraMs;
    return true;
}

int Session::elapsedMs() const {
    return elapsed_.isValid() ? static_cast<int>(elapsed_.elapsed()) : 0;
}

void Session::setState(SessionState state) {
    if (state_ == state) return;
    state_ = state;
    emit stateChanged(state);
}

void Session::runCheck() {
    if (finished_) return;
    ++checksRun_;
    probe_ = factories_.probe(config_.check, this);
    connect(probe_, &Probe::finished, this, &Session::onProbeFinished);
    probe_->start();
}

void Session::onProbeFinished(const ProbeResult& result) {
    if (probe_) {
        probe_->deleteLater();
        probe_ = nullptr;
    }
    if (finished_) return;

    observations_.checks.push_back(Observation{QDateTime::currentDateTime(), result});
    observations_.elapsedMs = elapsedMs();

    const auto checkEvent = [this, &result](EventType type, EventKind kind, const QString& text) {
        TimelineEvent event = makeEvent(type, kind, text, result.detail);
        event.checkStatus = result.status;
        event.checkNumber = checksRun_;
        return event;
    };

    if (result.ready()) {
        if (wakeSent_ && wakeClock_.isValid()) wakeToReadyMs_ = wakeClock_.elapsed();
        emit timelineEvent(checkEvent(EventType::ServiceReady, EventKind::Ready,
                                      QStringLiteral("%1 ready: %2 (after %3)")
                                          .arg(describe(config_.check), result.detail, formatDuration(elapsedMs()))));
        // Beside the client that opens now, never in its way.
        if (watch_ && !finished_) watch_->measurePath();
        onReady(result);
        return;
    }

    if (state_ == SessionState::Checking) {
        emit timelineEvent(checkEvent(EventType::CheckNotReady, EventKind::Info,
                                      QStringLiteral("Not ready: %1 (%2)").arg(statusName(result.status), result.detail)));
        if (config_.wake) {
            sendWake();
            return;
        }
        const QString target = describe(config_.check);
        emit timelineEvent(makeEvent(EventType::WaitStarted, EventKind::Info,
                                     QStringLiteral("No wake request configured; waiting for %1 (up to %2)")
                                         .arg(target, formatDuration(config_.overallTimeoutMs)),
                                     target));
        if (finished_) return;
        setState(SessionState::Waiting);
        if (watch_ && !finished_) watch_->begin(tailscaleKnown_);
        scheduleNextCheck();
        return;
    }

    if (watch_ && result.status != ProbeStatus::NotReady) watch_->checkMissed();  // "not ready" is an answer
    emit timelineEvent(checkEvent(EventType::CheckNotReady, EventKind::Info,
                                  QStringLiteral("Check %1: %2 (waiting %3 of %4)")
                                      .arg(checksRun_)
                                      .arg(statusName(result.status), formatDuration(elapsedMs() - waitStartMs_),
                                           formatDuration(config_.overallTimeoutMs))));
    scheduleNextCheck();
}

void Session::scheduleNextCheck() {
    if (finished_) return;
    const int remaining = config_.overallTimeoutMs - (elapsedMs() - waitStartMs_);
    if (remaining <= 0) {
        concludeTimeout();
        return;
    }
    const int wait = std::min(nextCheckDelayMs(), remaining);
    QTimer::singleShot(wait, this, [this] { runCheck(); });
}

// Before the first wake request: whether its way home looks open. Only told,
// never acted on, because the packets may get there all the same.
void Session::tellHomeRoute() {
    if (!homeRoute_) return;
    const HomeRoute route = *homeRoute_;
    if (route.network && factories_.interfaces) {
        QStringList seenAt{route.device.directAddress};
        if (!observations_.checks.empty()) {
            const ProbeStatus reply = observations_.checks.back().result.status;
            if (reply == ProbeStatus::Refused || reply == ProbeStatus::NotReady) seenAt << config_.check.host;
        }
        const auto clash = findNetworkClash(*route.network, factories_.interfaces(), seenAt);
        if (clash && clash->sentHere && clash->local.contains(QHostAddress(route.destination))) {
            // The packets go out on this Mac's own network, so the home device
            // does not matter. At home that is just right.
            if (!clash->atHome) askWhetherAtHome(route);
            return;
        }
    }
    const QString problem = describeHomeProblem(route);
    if (problem.isEmpty()) return;
    emit timelineEvent(makeEvent(EventType::HomeDeviceProblem, EventKind::Info, problem + QStringLiteral("; sending it anyway"), problem));
}

// Tailscale names a direct address only for a device it talked to a moment ago.
// So reach the home device once: an answer from inside this Mac's own network
// proves that this is home. The wake request does not wait for it.
void Session::askWhetherAtHome(const HomeRoute& route) {
    const auto tell = [this, route](const TailscalePingResult& result) {
        if (homePinger_) {
            homePinger_->deleteLater();
            homePinger_ = nullptr;
        }
        if (finished_ || concluding_ || state_ == SessionState::Launching) return;
        QStringList seenAt;
        for (const TailscalePong& pong : result.pongs) {
            if (pong.path == TailscalePath::Direct) seenAt << pong.via;
        }
        const auto clash = findNetworkClash(*route.network, factories_.interfaces(), seenAt);
        const QString text = clash ? describeClash(*clash) : QString();
        if (!text.isEmpty()) emit timelineEvent(makeEvent(EventType::NetworkClash, EventKind::Info, text, text));
    };
    TailscalePingRequest request;
    request.host = route.device.host;
    request.count = 3;  // the first answers may come through a relay
    homePinger_ = factories_.tailscalePinger ? factories_.tailscalePinger(request, this) : nullptr;
    if (!homePinger_) {
        tell({});
        return;
    }
    connect(homePinger_, &TailscalePinger::finished, this, tell);
    homePinger_->start();
}

// The computer's own interval, but closer together around the moment it is
// expected, so that an answer is not noticed several seconds late.
int Session::nextCheckDelayMs() const {
    const int usual = config_.pollIntervalMs;
    if (!wakeClock_.isValid() || !config_.learned || config_.learned->entries <= 0 || config_.learned->typicalMs <= 0) return usual;
    const qint64 since = wakeClock_.elapsed();
    const qint64 from = config_.learned->typicalMs * 6 / 10;
    const qint64 until = config_.learned->typicalMs * 16 / 10;
    if (since > until) return usual;
    // Before that time: not so long a pause that its beginning is missed.
    const qint64 wait = std::max<qint64>(from - since, config_.fastPollMs);
    return static_cast<int>(std::min<qint64>(usual, wait));
}

void Session::sendWake() {
    if (finished_) return;  // cancelled by whoever heard the last event
    // The first request moves the run to Waking; a resend happens while it
    // waits, and the checks go on meanwhile.
    if (!wakeSent_) {
        tellHomeRoute();
        if (finished_) return;
        setState(SessionState::Waking);
        if (finished_) return;
    }
    waker_ = factories_.waker(wakeSent_ ? config_.wake->forResend() : *config_.wake, this);
    connect(waker_, &Waker::underway, this, &Session::onWakeUnderway);
    connect(waker_, &Waker::finished, this, [this, source = waker_](bool ok, const QString& summary) {
        onWakeFinished(source, ok, summary);
    });
    waker_->start();
}

// One route has sent, another is still at work, for example a command that waits
// for a device that does not answer: start waiting for the computer already.
void Session::onWakeUnderway(const QString& summary) {
    if (finished_ || wakeSent_) return;
    ++observations_.wakeSends;
    observations_.lastWakeAt = QDateTime::currentDateTime();
    noteWakeResult(waker_, summary);
    const auto& result = waker_->result();
    const bool partly = result && !result->allSent();
    // A backup command runs only once. Leave it owned by this session, but
    // release the resend slot once every route in forResend() has finished.
    if (result && result->onlyBackupPending && config_.wake->backup &&
        config_.wake->backup->method == WakeMethod::Command) {
        waker_ = nullptr;
    } else {
        wakeUnderway_ = true;
    }
    waitAfterWake(partly ? EventType::WakePartlySent : EventType::WakeSent, summary);
}

// What the last request sent and what that proves.
void Session::noteWakeResult(const Waker* source, const QString& summary) {
    observations_.wakeSummary = summary;
    observations_.lastWakePartial = false;
    observations_.wakeConfirms.clear();
    if (!source->result()) return;  // a waker that keeps no counts is taken at its word
    observations_.lastWakePartial = source->result()->sent < source->result()->total;
    observations_.wakeConfirms = wakeConfirms(*source->result());
}

void Session::onWakeFinished(Waker* source, bool ok, const QString& summary) {
    const bool partly = ok && source->result() && !source->result()->allSent();
    const bool commandRan = source->result() && source->result()->commandRan;
    const bool backupOnly = source != waker_;
    const bool wasUnderway = backupOnly || std::exchange(wakeUnderway_, false);
    const bool resend = wakeSent_;  // the first request already went out
    // A request still in flight when the wait ended (the service answered, or the
    // run timed out) no longer matters: no line, no count.
    const bool late = finished_ || (resend && (state_ != SessionState::Waiting || concluding_));
    if (ok && !late) {
        if (!wasUnderway) {
            ++observations_.wakeSends;
            observations_.lastWakeAt = QDateTime::currentDateTime();
        }
        // A late backup must never replace a newer send's summary or time.
        if (!backupOnly || observations_.wakeSends == 1) noteWakeResult(source, summary);
    }
    source->deleteLater();
    if (!backupOnly) waker_ = nullptr;
    if (late) return;

    if (wasUnderway) {  // it counts as sent already; only say how it ended
        emit timelineEvent(makeEvent(EventType::Note, EventKind::Info, QStringLiteral("Wake request finished: %1").arg(summary), summary));
        if (!backupOnly) scheduleResend();
        return;
    }
    if (!ok) {
        if (resend) {
            // The first request did leave this Mac; a failed repeat does not end the run.
            emit timelineEvent(wakeEvent(EventType::WakeFailed, EventKind::Failure,
                                         (commandRan ? QStringLiteral("The repeated wake command failed: %1")
                                                     : QStringLiteral("Could not send the wake request again: %1")).arg(summary), summary));
            scheduleResend();
            return;
        }
        emit timelineEvent(wakeEvent(EventType::WakeFailed, EventKind::Failure,
                                     QStringLiteral("Wake request failed: %1").arg(summary), summary));
        if (commandRan) {
            // A script can send its packet before returning a nonzero exit
            // code or reaching its limit. Check without counting a success.
            observations_.wakeSummary = summary;
            startServiceWait();
            return;
        }
        finish(Outcome::WakeFailed, QStringLiteral("The wake request could not be sent: %1").arg(summary));
        return;
    }
    // Some packets out of ten, or one route out of two, are usually enough, so a
    // partly sent request is worth a warning, not the end of the run.
    const EventType type = partly ? EventType::WakePartlySent : EventType::WakeSent;
    if (resend) {
        const QString sent = partly ? QStringLiteral("partly sent") : QStringLiteral("sent");
        emit timelineEvent(wakeEvent(type, EventKind::WakeSent,
                                     QStringLiteral("Wake request %1 again (%2 time): %3")
                                         .arg(sent, ordinal(observations_.wakeSends), summary),
                                     summary));
        scheduleResend();
        return;
    }
    waitAfterWake(type, summary);
}

TimelineEvent Session::wakeEvent(EventType type, EventKind kind, const QString& text, const QString& summary) const {
    TimelineEvent event = makeEvent(type, kind, text, summary);
    event.wakeSummary = summary;
    event.sendCount = observations_.wakeSends;
    return event;
}

// The first wake request is out: from here on the run waits for the service.
void Session::waitAfterWake(EventType type, const QString& summary) {
    wakeSent_ = true;
    observations_.wakeSent = true;
    observations_.wakeAt = observations_.lastWakeAt;
    wakeClock_.start();
    const QString sent = type == EventType::WakePartlySent ? QStringLiteral("partly sent") : QStringLiteral("sent");
    emit timelineEvent(wakeEvent(type, EventKind::WakeSent, QStringLiteral("Wake request %1: %2").arg(sent, summary), summary));
    if (config_.learned && config_.learned->entries > 0) {
        const QString usual = describeLearnedTiming(*config_.learned);
        emit timelineEvent(makeEvent(EventType::UsualTime, EventKind::Info, usual, usual));
    }
    if (config_.learned && config_.learned->entries > 0 && config_.learned->longerAfterMs > 0) {
        longerTimer_ = new QTimer(this);
        longerTimer_->setSingleShot(true);
        connect(longerTimer_, &QTimer::timeout, this, [this] {
            if (finished_ || concluding_ || state_ != SessionState::Waiting) return;
            emit timelineEvent(makeEvent(EventType::LongerThanUsual, EventKind::Info, QStringLiteral("Taking longer than usual")));
        });
        const qint64 after = config_.learned->longerAfterMs;
        longerTimer_->start(static_cast<int>(std::min<qint64>(after, std::numeric_limits<int>::max())));
    }
    startServiceWait();
}

void Session::startServiceWait() {
    if (finished_) return;
    const bool command = config_.wake->usesCommand();
    if (command) waitStartMs_ = elapsedMs();
    const QString target = describe(config_.check);
    emit timelineEvent(makeEvent(EventType::WaitStarted, EventKind::Info,
                                 QStringLiteral("Waiting for %1 (up to %2)").arg(target, formatDuration(config_.overallTimeoutMs)),
                                 target));
    if (finished_) return;
    setState(SessionState::Waiting);
    if (watch_ && !finished_) watch_->begin(tailscaleKnown_);
    if (command) runCheck();  // the service may already have answered while the command was running
    else scheduleNextCheck();
    if (wakeSent_) scheduleResend();
}

void Session::scheduleResend() {
    // Measured from the end of the previous send, and never while one is in flight.
    if (finished_ || concluding_ || !config_.wake || config_.resendIntervalMs <= 0) return;
    if (state_ != SessionState::Waiting || waker_) return;
    if (!resendTimer_) {
        resendTimer_ = new QTimer(this);
        resendTimer_->setSingleShot(true);
        connect(resendTimer_, &QTimer::timeout, this, [this] {
            if (finished_ || concluding_ || state_ != SessionState::Waiting || waker_) return;
            sendWake();
        });
    }
    resendTimer_->start(config_.resendIntervalMs);
}

void Session::onReady(const ProbeResult& result) {
    if (finished_) return;  // cancelled by whoever heard that the service is ready
    if (result.server && factories_.openApp) openApp_ = factories_.openApp(*result.server);
    if (!openApp_) {
        launch();
        return;
    }
    QString text = QStringLiteral("%1 is open on the PC").arg(openApp_->name.isEmpty() ? QStringLiteral("Another app")
                                                                                       : openApp_->shownName());
    if (!config_.askAboutOpenApp) {
        text += QStringLiteral("; going on with \"%1\". Moonlight asks before it closes the other app").arg(openApp_->requested);
    }
    emit timelineEvent(makeEvent(EventType::OtherAppOpen, EventKind::Info, text, openApp_->name));
    if (!config_.askAboutOpenApp) {
        launch();
        return;
    }
    if (finished_) return;
    keepAwake_.reset();
    choiceAt_ = QDateTime::currentDateTimeUtc();
    choiceComputerId_ = result.server->uniqueId;
    setState(SessionState::Choosing);
}

bool Session::answerOpenApp(OpenAppAnswer answer) {
    if (state_ != SessionState::Choosing || finished_ || !openApp_) return false;
    switch (answer) {
    case OpenAppAnswer::Cancel: cancel(); return true;
    case OpenAppAnswer::OpenRequested: break;
    case OpenAppAnswer::Resume:
        if (!openApp_->canResume || !factories_.launcherForApp) return false;
        factories_.launcher = factories_.launcherForApp(openApp_->name);
        break;
    }
    const bool resume = answer == OpenAppAnswer::Resume;
    emit timelineEvent(makeEvent(EventType::Note, EventKind::Info,
                                 QStringLiteral("Your choice: %1 \"%2\"")
                                     .arg(resume ? QStringLiteral("resume") : QStringLiteral("open"),
                                          resume ? openApp_->name : openApp_->requested)));
    const qint64 age = choiceAt_.msecsTo(QDateTime::currentDateTimeUtc());
    if (age < 0 || age >= config_.choiceFreshMs) verifyChoice();
    else launch();
    return true;
}

// The Mac may have slept while the question was open. Verify the exact
// situation the user agreed to before asking Moonlight to change anything.
// A fresh Connect can wake the computer again if needed.
void Session::verifyChoice() {
    if (finished_) return;
    if (factories_.keepAwake) keepAwake_ = factories_.keepAwake(QString::fromLatin1(kKeepAwakeReason));
    setState(SessionState::Checking);
    emit timelineEvent(makeEvent(EventType::Note, EventKind::Info, QStringLiteral("Checking the PC again before opening Moonlight")));
    if (finished_) return;
    probe_ = factories_.probe(config_.check, this);
    connect(probe_, &Probe::finished, this, [this](const ProbeResult& result) {
        probe_->deleteLater();
        probe_ = nullptr;
        if (finished_) return;
        observations_.checks.push_back({QDateTime::currentDateTime(), result});
        const bool same = result.ready() && result.server && choiceComputerId_ == result.server->uniqueId &&
                          result.server->currentGame == openApp_->id;
        if (same) {
            auto ready = makeEvent(EventType::ServiceReady, EventKind::Ready, QStringLiteral("The PC is still ready"), result.detail);
            ready.checkStatus = result.status;
            ready.checkNumber = checksRun_ + 1;
            emit timelineEvent(ready);
            launch();
            return;
        }
        const QString why = result.ready()
            ? QStringLiteral("The open app or PC changed while you were choosing. Connect again to see what is open now.")
            : QStringLiteral("The PC was no longer ready when WakeDeck checked again. Connect again to try waking it.");
        auto event = makeEvent(EventType::Cancelled, EventKind::Failure, why, why);
        event.checkStatus = result.status;
        event.checkNumber = checksRun_ + 1;
        emit timelineEvent(event);
        finish(Outcome::Cancelled, why);
    });
    probe_->start();
}

void Session::launch() {
    if (!finished_) setState(SessionState::Launching);
    if (finished_) return;  // cancelled by whoever heard the last event: open nothing
    launcher_ = factories_.launcher(this);
    connect(launcher_, &Launcher::finished, this, &Session::onLaunchFinished);
    if (launcher_->configured()) {
        const QString client = launcher_->describe();
        emit timelineEvent(makeEvent(EventType::LaunchStarted, EventKind::Info, QStringLiteral("Launching %1").arg(client), client));
    }
    launcher_->start();
}

void Session::onLaunchFinished(bool ok, const QString& summary) {
    const bool configured = launcher_ && launcher_->configured();
    if (launcher_) {
        if (ok && !finished_ && configured) {
            launchedPid_ = launcher_->launchedPid();
            runningPid_ = launcher_->runningPid();
            launchedClient_ = launcher_->describe();
        }
        launcher_->deleteLater();
        launcher_ = nullptr;
    }
    if (finished_) return;

    if (!ok) {
        emit timelineEvent(makeEvent(EventType::LaunchFailed, EventKind::Failure,
                                     QStringLiteral("Could not launch the client: %1").arg(summary), summary));
        finish(Outcome::LaunchFailed, summary);
        return;
    }
    emit timelineEvent(makeEvent(configured ? EventType::Launched : EventType::NothingToLaunch, EventKind::Info, summary, summary));
    // Both times are the computer's: they end when the service answered, not
    // when the client had opened.
    if (wakeSent_) {
        finish(Outcome::ReadyAfterWake, QStringLiteral("Service ready %1 after the wake request.")
                                            .arg(formatDuration(static_cast<int>(wakeToReadyMs_.value_or(0)))));
    } else if (checksRun_ > 1 && config_.wake) {
        finish(Outcome::ReadyAfterWaiting, QStringLiteral("The service answered despite the wake command failure."));
    } else if (checksRun_ > 1) {
        finish(Outcome::ReadyAfterWaiting,
               QStringLiteral("Service ready after waiting %1; no wake request is configured, so none was sent.")
                   .arg(formatDuration(observations_.elapsedMs)));
    } else {
        finish(Outcome::ReadyWithoutWake, QStringLiteral("Service was already ready; no wake request was needed."));
    }
}

void Session::finish(Outcome outcome, const QString& summary) {
    if (finished_) return;
    finished_ = true;
    keepAwake_.reset();  // let go before anyone hears that the run ended
    if (resendTimer_) resendTimer_->stop();
    if (longerTimer_) longerTimer_->stop();
    const bool good = outcome == Outcome::ReadyWithoutWake || outcome == Outcome::ReadyAfterWake ||
                      outcome == Outcome::ReadyAfterWaiting;
    if (watch_ && !good) watch_->stop();  // a measured path is still worth a line after a good run
    setState(good ? SessionState::Done : SessionState::Failed);
    emit finished(outcome, summary);
}

}  // namespace wakedeck
