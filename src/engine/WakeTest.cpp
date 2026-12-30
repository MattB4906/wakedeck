#include "WakeTest.h"

#include <QTimer>
#include <algorithm>
#include <utility>

#include "LocalNetworks.h"
#include "ProgramGuard.h"
#include "RunRecorder.h"

namespace wakedeck {
namespace {

// A tunnel alone is no connection, and neither is an address this Mac gave itself.
bool systemHasNetwork() {
    const std::vector<InterfaceDescription> interfaces = readLocalInterfaces();
    return std::any_of(interfaces.begin(), interfaces.end(), [](const InterfaceDescription& i) {
        return i.isUp && i.isRunning && !i.isLoopback && !i.isPointToPoint &&
               std::any_of(i.entries.begin(), i.entries.end(), [](const InterfaceDescription::Entry& e) { return !e.ip.isLinkLocal(); });
    });
}

// "game-box" or "game-box.local": the PC itself may be the only one who knows
// the name, so a sleeping PC can make it disappear.
bool announcedByThePc(const QString& host) {
    return !host.contains(QLatin1Char('.')) || host.endsWith(QLatin1String(".local"), Qt::CaseInsensitive);
}

struct PreWakeStop {
    WakeTestResult result;
    QString text;
};

// Both the preliminary check and the Session's check just before sending
// must see silence. A refusal is a reply, and a local error proves nothing.
std::optional<PreWakeStop> stopBeforeWake(ProbeStatus status, const QString& detail, const QString& host, const WakeTestConfig& test) {
    if (status == ProbeStatus::Refused || status == ProbeStatus::NotReady) {
        return PreWakeStop{WakeTestResult::AlreadyOn,
                           QStringLiteral("Something at the PC's address answers, so it seems to be on, and it must be asleep first. "
                                          "Put it to sleep, wait a minute, and start the test again.")};
    }
    if (!test.macOnline()) {
        return PreWakeStop{WakeTestResult::CannotTell,
                           QStringLiteral("This Mac has no network connection, so nothing was sent. Connect it, then start the test again.")};
    }
    if (status == ProbeStatus::Error) {
        return PreWakeStop{WakeTestResult::CannotTell,
                           QStringLiteral("The PC could not be checked (%1), so nothing was sent. Check this Mac's connection, then start the test again.")
                               .arg(detail)};
    }
    if (status == ProbeStatus::ResolveFailed && !announcedByThePc(host)) {
        return PreWakeStop{WakeTestResult::CannotTell,
                           QStringLiteral("It is not known whether the PC is asleep, because the name %1 was not found, so nothing was sent. "
                                          "Check this Mac's connection and the address in the computer's settings, then start the test again.")
                               .arg(host)};
    }
    return std::nullopt;
}

}  // namespace

WakeTest::WakeTest(QString computer, SessionConfig config, SessionFactories factories, WakeTestConfig test, QObject* parent)
    : QObject(parent), computer_(std::move(computer)), config_(std::move(config)), factories_(std::move(factories)), test_(test) {
    // A real test checks only the wake route and service. It must never
    // offer to resume an app or invoke either Moonlight launcher.
    factories_.launcher = [](QObject* p) -> Launcher* { return new NoLauncher(p); };
    factories_.openApp = {};
    factories_.launcherForApp = {};
    if (!test_.macOnline) test_.macOnline = systemHasNetwork;
    timer_ = new QTimer(this);
    timer_->setSingleShot(true);
    connect(timer_, &QTimer::timeout, this, &WakeTest::checkAgain);
}

void WakeTest::enter(WakeTestStage stage, const QString& line) {
    stage_ = stage;
    emit stageChanged(stage, line);
}

void WakeTest::finish(WakeTestResult result, const QString& text) {
    if (stage_ == WakeTestStage::Finished) return;
    timer_->stop();
    keepAwake_.reset();
    enter(WakeTestStage::Finished, text);
    emit finished(result, text);
}

void WakeTest::start() {
    if (stage_ != WakeTestStage::Idle) return;
    if (factories_.keepAwake) keepAwake_ = factories_.keepAwake(QString::fromLatin1(kKeepAwakeReason));
    enter(WakeTestStage::CheckingAsleep, QStringLiteral("Checking whether the PC answers"));
    if (stage_ != WakeTestStage::CheckingAsleep) return;
    if (factories_.unapproved) {
        const auto missing = factories_.unapproved(ProgramNeed::Wake);
        if (!missing.empty()) {
            QTimer::singleShot(0, this, [this, missing] {
                finish(WakeTestResult::WakeFailed, approvalRefusal(missing));
            });
            return;
        }
    }
    if (!config_.wake) {
        QTimer::singleShot(0, this, [this] {
            finish(WakeTestResult::NoWake, QStringLiteral("No wake request is set up for this computer, so there is nothing to test."));
        });
        return;
    }
    check([this](const ProbeResult& result) { onFirstCheck(result); });
}

void WakeTest::cancel() {
    if (stage_ == WakeTestStage::Idle || stage_ == WakeTestStage::Finished) return;
    if (session_) {
        session_->cancel();  // reports back through onRunFinished()
        return;
    }
    finish(WakeTestResult::Cancelled, QStringLiteral("The test was cancelled."));
}

void WakeTest::check(std::function<void(const ProbeResult&)> then) {
    Probe* probe = factories_.probe(config_.check, this);
    connect(probe, &Probe::finished, this, [this, probe, then = std::move(then)](const ProbeResult& result) {
        probe->deleteLater();
        if (stage_ != WakeTestStage::Finished) then(result);
    });
    probe->start();
}

QString WakeTest::nameNotFound() const {
    return QStringLiteral("the name %1 was not found").arg(config_.check.host.trimmed());
}

// ---- Asleep first? -------------------------------------------------------------

void WakeTest::onFirstCheck(const ProbeResult& result) {
    const QString sleepFirst = QStringLiteral("Put it to sleep, wait a minute, and start the test again.");
    if (result.ready()) {
        finish(WakeTestResult::AlreadyOn, QStringLiteral("The PC is on already, and it must be asleep first. %1").arg(sleepFirst));
        return;
    }
    if (const auto stop = stopBeforeWake(result.status, result.detail, config_.check.host.trimmed(), test_)) {
        finish(stop->result, stop->text);
        return;
    }
    if (result.status == ProbeStatus::ResolveFailed) {
        wake(QStringLiteral("It is not known whether the PC is asleep, because %1. That can happen while it sleeps. Waking it now").arg(nameNotFound()));
        return;
    }
    const QString probablyAsleep = QStringLiteral("The PC does not answer, so it is probably asleep. Waking it now");
    // Silence can also be a PC that is on without its service; its Tailscale knows.
    TailscalePingRequest request;
    request.host = config_.check.host.trimmed();
    TailscalePinger* pinger =
        looksLikeTailscale(request.host) && factories_.tailscalePinger ? factories_.tailscalePinger(request, this) : nullptr;
    if (!pinger) {
        wake(probablyAsleep);
        return;
    }
    connect(pinger, &TailscalePinger::finished, this, [this, pinger, sleepFirst, probablyAsleep](const TailscalePingResult& answer) {
        pinger->deleteLater();
        if (stage_ != WakeTestStage::CheckingAsleep) return;
        if (answer.answered()) {
            finish(WakeTestResult::AlreadyOn, QStringLiteral("The PC is awake, only %1 is not answering. For this test it must be asleep first. %2")
                                                  .arg(serviceName(config_.check), sleepFirst));
            return;
        }
        wake(probablyAsleep);
    });
    pinger->start();
}

// ---- The wake itself --------------------------------------------------------------

void WakeTest::wake(const QString& line) {
    enter(WakeTestStage::WakingUp, line);
    if (stage_ != WakeTestStage::WakingUp) return;  // cancelled by whoever heard it
    wakeStartedAt_ = QDateTime::currentDateTimeUtc();
    session_ = new Session(config_, factories_, this);
    connect(session_, &Session::timelineEvent, this, [this](const TimelineEvent& event) {
        if (event.type == EventType::CheckNotReady && event.checkNumber == 1 && event.checkStatus) {
            if (const auto stop = stopBeforeWake(*event.checkStatus, event.detail, config_.check.host.trimmed(), test_)) {
                // Session sends immediately after this event. Stop it now, without
                // logging an attempted wake or reporting a user cancellation.
                session_->disconnect(this);
                session_->cancel();
                session_->deleteLater();
                session_ = nullptr;
                finish(stop->result, stop->text);
                return;
            }
        }
        if (event.type != EventType::NothingToLaunch) emit timelineEvent(event);
    });
    connect(session_, &Session::finished, this, &WakeTest::onRunFinished);
    session_->start();
}

void WakeTest::onRunFinished(Outcome outcome, const QString& summary) {
    wakeToReadyMs_ = session_->wakeToReadyMs();
    if (outcome != Outcome::ReadyWithoutWake && outcome != Outcome::ReadyAfterWaiting) {
        record_ = makeRunRecord(computer_, wakeStartedAt_, outcome, summary, *session_);
    }
    session_->deleteLater();
    session_ = nullptr;
    switch (outcome) {
    case Outcome::ReadyAfterWake: {
        triesLeft_ = test_.tries;
        enter(WakeTestStage::StayingAwake, QStringLiteral("The PC answered after %1. Waiting %2 to see whether it still answers")
                                               .arg(formatSpan(wakeToReadyMs_.value_or(0)), formatSpan(test_.stayAwakeMs)));
        if (stage_ == WakeTestStage::StayingAwake) timer_->start(test_.stayAwakeMs);
        return;
    }
    case Outcome::ReadyAfterWaiting:
        finish(WakeTestResult::CannotTell, QStringLiteral("The service answered after the wake command failed. "
                                                        "WakeDeck cannot tell whether the command woke the PC."));
        return;
    case Outcome::ReadyWithoutWake:  // it came up between the two checks
        finish(WakeTestResult::AlreadyOn, QStringLiteral("The PC answered before a wake request was sent, so this says nothing about waking it."));
        return;
    case Outcome::WakeFailed: finish(WakeTestResult::WakeFailed, summary); return;
    case Outcome::TailscaleOff: finish(WakeTestResult::TailscaleOff, summary); return;
    case Outcome::Cancelled: finish(WakeTestResult::Cancelled, QStringLiteral("The test was cancelled.")); return;
    case Outcome::TimedOut:
    case Outcome::LaunchFailed: break;
    }
    finish(WakeTestResult::NoAnswer, summary);
}

// ---- Still there a few minutes later? -------------------------------------------------

void WakeTest::checkAgain() {
    const bool onlineBefore = test_.macOnline();
    check([this, onlineBefore](const ProbeResult& result) {
        if (result.ready()) {
            finish(WakeTestResult::Worked, QStringLiteral("The PC answered %1 after the wake request and again %2 later.")
                                               .arg(formatSpan(wakeToReadyMs_.value_or(0)), formatSpan(test_.stayAwakeMs)));
            return;
        }
        // One check that failed on this side is enough for a doubt: a connection
        // that has just come back may not reach the PC yet.
        if (!onlineBefore || !test_.macOnline()) {
            doubt_ = QStringLiteral("this Mac had no network connection");
        } else if (result.status == ProbeStatus::ResolveFailed) {
            doubt_ = nameNotFound();
        } else if (result.status == ProbeStatus::Error) {
            doubt_ = QStringLiteral("the PC could not be checked (%1)").arg(result.detail);
        }
        if (--triesLeft_ > 0) {
            timer_->start(test_.retryMs);
            return;
        }
        if (result.status == ProbeStatus::Refused || result.status == ProbeStatus::NotReady) {  // an answer, whatever was before
            wentSilent(QStringLiteral("The PC seems to be on, but %1 did not answer as expected %2 later. Check it on the PC.")
                           .arg(serviceName(config_.check), formatSpan(test_.stayAwakeMs)));
            return;
        }
        onSilentAgain();
    });
}

// The PC did not answer any more. Before it is called asleep: was it this Mac?
void WakeTest::onSilentAgain() {
    const auto conclude = [this] {
        if (!doubt_.isEmpty()) {
            cannotTellWhetherItStayed(doubt_);
            return;
        }
        wentSilent(QStringLiteral("The PC answered after the wake request, then stopped answering within %1. It probably went back to sleep: Windows does that after a "
                                  "wake when nobody uses the PC. In its power settings, allow more time before it sleeps.")
                       .arg(formatSpan(test_.stayAwakeMs)));
    };
    const bool ask = doubt_.isEmpty() && looksLikeTailscale(config_.check.host) && factories_.tailscale;
    TailscaleReader* reader = ask ? factories_.tailscale(this) : nullptr;
    if (!reader) {
        conclude();
        return;
    }
    connect(reader, &TailscaleReader::finished, this, [this, reader, conclude](const TailscaleStatus& status) {
        reader->deleteLater();
        if (stage_ != WakeTestStage::StayingAwake) return;  // cancelled meanwhile
        const bool selfOnline = !status.self || status.self->onlineState().value_or(true);
        if (status.available && !(status.running() && selfOnline)) doubt_ = QStringLiteral("Tailscale is not connected on this Mac");
        conclude();
    });
    reader->start();
}

void WakeTest::cannotTellWhetherItStayed(const QString& why) {
    finish(WakeTestResult::CannotTell,
           QStringLiteral("The PC answered after %1. Whether it stays on is not known, because %2. Check this Mac's connection, "
                          "then do the test again.")
               .arg(formatSpan(wakeToReadyMs_.value_or(0)), why));
}

void WakeTest::wentSilent(const QString& text) {
    if (record_) record_->outcome = RunOutcome::WentSilent;  // the run was fine; what it was tested for was not
    finish(WakeTestResult::WentSilent, text);
}

}  // namespace wakedeck
