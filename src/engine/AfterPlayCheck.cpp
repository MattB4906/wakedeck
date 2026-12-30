#include "AfterPlayCheck.h"

#include <QTimer>
#include <algorithm>
#include <utility>

namespace wakedeck {
namespace {

constexpr int kOverdueMarginMs = 1000;  // on top of the check's own time limit

constexpr AfterPlayResult kAllResults[] = {AfterPlayResult::AsleepProbably, AfterPlayResult::SunshineStopped,
                                           AfterPlayResult::StillOn, AfterPlayResult::CannotTell,
                                           AfterPlayResult::Stopped};

}  // namespace

QString afterPlayResultName(AfterPlayResult result) {
    switch (result) {
    case AfterPlayResult::AsleepProbably: return QStringLiteral("asleepProbably");
    case AfterPlayResult::SunshineStopped: return QStringLiteral("sunshineStopped");
    case AfterPlayResult::StillOn: return QStringLiteral("stillOn");
    case AfterPlayResult::CannotTell: return QStringLiteral("cannotTell");
    case AfterPlayResult::Stopped: break;
    }
    return QStringLiteral("stopped");
}

std::optional<AfterPlayResult> afterPlayResultFromName(const QString& name) {
    for (AfterPlayResult result : kAllResults) {
        if (afterPlayResultName(result) == name) return result;
    }
    return std::nullopt;
}

QString shortAfterPlayText(AfterPlayResult result) {
    switch (result) {
    case AfterPlayResult::AsleepProbably: return QStringLiteral("PC probably asleep");
    case AfterPlayResult::SunshineStopped: return QStringLiteral("PC seems on, service not running");
    case AfterPlayResult::StillOn: return QStringLiteral("PC still on");
    case AfterPlayResult::CannotTell: return QStringLiteral("not known whether the PC went to sleep");
    case AfterPlayResult::Stopped: break;
    }
    return QStringLiteral("sleep check stopped");
}

QString describeAfterPlay(AfterPlayResult result, ProbeKind kind) {
    switch (result) {
    case AfterPlayResult::AsleepProbably:
        return QStringLiteral("The PC stopped answering, so it is probably asleep.");
    case AfterPlayResult::SunshineStopped:
        return QStringLiteral("The PC refused the connection. It seems to be on, but %1 is not running.")
            .arg(kind == ProbeKind::Sunshine ? QStringLiteral("Sunshine") : QStringLiteral("its service"));
    case AfterPlayResult::StillOn:
        return QStringLiteral("The PC still answers, so it is still on.");
    case AfterPlayResult::CannotTell:
        return QStringLiteral("WakeDeck cannot tell whether the PC went to sleep. The connection from this Mac was not "
                              "steady enough, or the checks gave different answers.");
    case AfterPlayResult::Stopped: break;
    }
    return QStringLiteral("The check was stopped, so it is not known whether the PC went to sleep.");
}

AfterPlayCheck::AfterPlayCheck(AfterPlayConfig config, ProbeFactory probe, MacOnline macOnline, Clock clock,
                               QObject* parent)
    : QObject(parent),
      config_(std::move(config)),
      probeFactory_(std::move(probe)),
      macOnline_(std::move(macOnline)),
      clock_(std::move(clock)) {
    next_ = new QTimer(this);
    next_->setSingleShot(true);
    connect(next_, &QTimer::timeout, this, [this] { runCheck(); });
    overdue_ = new QTimer(this);
    overdue_->setSingleShot(true);
    connect(overdue_, &QTimer::timeout, this, [this] {
        ProbeResult result;
        result.status = ProbeStatus::TimedOut;
        onProbeFinished(result);
    });
}

void AfterPlayCheck::start() {
    if (started_) return;
    started_ = true;
    if (!clock_) {
        elapsed_.start();
        clock_ = [this] { return elapsed_.elapsed(); };
    }
    startedAt_ = clock_();
    next_->start(0);
}

void AfterPlayCheck::cancel() {
    if (running()) finish(AfterPlayResult::Stopped);
}

void AfterPlayCheck::runCheck() {
    if (finished_) return;
    checkStartedAt_ = clock_();
    onlineBefore_ = online();
    probe_ = probeFactory_ ? probeFactory_(config_.target, this) : nullptr;
    if (!probe_) {
        finish(AfterPlayResult::CannotTell);
        return;
    }
    connect(probe_, &Probe::finished, this, [this](const ProbeResult& result) { onProbeFinished(result); });
    overdue_->start(config_.target.timeoutMs + kOverdueMarginMs);
    probe_->start();
}

void AfterPlayCheck::onProbeFinished(const ProbeResult& result) {
    if (finished_ || !probe_) return;
    overdue_->stop();
    probe_->disconnect(this);
    probe_->deleteLater();
    probe_ = nullptr;

    const bool silent = result.status == ProbeStatus::TimedOut || result.status == ProbeStatus::Unreachable;
    const bool refused = result.status == ProbeStatus::Refused;
    lastAnswered_ = result.status == ProbeStatus::Ready || result.status == ProbeStatus::NotReady;
    // Silence says something about the PC only while this Mac has a connection,
    // before the check as well as after it.
    misses_ = silent && onlineBefore_ && online() ? misses_ + 1 : 0;
    refusals_ = refused ? refusals_ + 1 : 0;

    if (misses_ >= config_.inARow) {
        finish(AfterPlayResult::AsleepProbably);
        return;
    }
    if (refusals_ >= config_.inARow) {
        finish(AfterPlayResult::SunshineStopped);
        return;
    }
    const qint64 now = clock_();
    const qint64 wait = std::max<qint64>(config_.intervalMs - (now - checkStartedAt_), 0);
    if (now - startedAt_ + wait > config_.limitMs) {
        conclude();
        return;
    }
    next_->start(static_cast<int>(wait));
}

void AfterPlayCheck::conclude() {
    finish(lastAnswered_ ? AfterPlayResult::StillOn : AfterPlayResult::CannotTell);
}

void AfterPlayCheck::finish(AfterPlayResult result) {
    if (finished_) return;
    finished_ = true;
    next_->stop();
    overdue_->stop();
    if (probe_) {
        probe_->disconnect(this);
        probe_->deleteLater();
        probe_ = nullptr;
    }
    emit finished(result, describeAfterPlay(result, config_.target.kind));
}

}  // namespace wakedeck
