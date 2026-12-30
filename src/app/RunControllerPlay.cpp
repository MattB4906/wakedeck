// RunController, the part around playing: the app that is already open on the
// PC, and what happens when the client WakeDeck opened closes.
#include <QFileInfo>
#include <QTimer>
#include <algorithm>
#include <utility>

#include "RunController.h"

namespace wakedeck::app {
namespace {

QString shortClientName(const Profile& profile) {
    if (profile.client.preset == ClientConfig::Preset::Moonlight) return QStringLiteral("Moonlight");
    const QString name = QFileInfo(profile.client.path).completeBaseName();
    return name.isEmpty() ? QStringLiteral("The client") : name;
}

QString seconds(qint64 ms) {
    const qint64 count = std::max<qint64>(1, (ms + 500) / 1000);
    return count == 1 ? QStringLiteral("1 second") : QStringLiteral("%1 seconds").arg(count);
}

QString firstLetterUp(QString text) {
    if (!text.isEmpty()) text[0] = text[0].toUpper();
    return text;
}

QString afterPlayTitle(AfterPlayResult result, const QString& computer) {
    switch (result) {
    case AfterPlayResult::AsleepProbably: return QStringLiteral("%1 is probably asleep").arg(computer);
    case AfterPlayResult::SunshineStopped: return QStringLiteral("%1 seems to be on").arg(computer);
    case AfterPlayResult::StillOn: return QStringLiteral("%1 is still on").arg(computer);
    case AfterPlayResult::CannotTell:
    case AfterPlayResult::Stopped: break;
    }
    return QStringLiteral("Not known whether %1 went to sleep").arg(computer);
}

// What to check when the client closed right after it was opened. Nobody can
// tell from here whether the user closed it, so that comes first.
QString shortSessionHelp(const Profile& profile, const QString& client) {
    const QString start = QStringLiteral("If you closed it yourself, there is nothing to do. ");
    if (!profile.client.streams()) {
        return start + QStringLiteral("Otherwise open %1 without WakeDeck and see whether it starts.").arg(client);
    }
    return start + QStringLiteral("If the stream did not start, check these:\n"
                                  "- Moonlight is paired with the PC: open Moonlight and select the PC once.\n"
                                  "- \"%1\" is still in Sunshine's list of applications.\n"
                                  "- Moonlight's log, which often says why it stopped.")
                       .arg(profile.client.appName);
}

}  // namespace

// ---- What to play -----------------------------------------------------------------

QString RunController::optionsError(const Profile& profile, const RunOptions& options) const {
    return applyPlayChoice(profile, {options.app, options.quality}, moonlight_).error;
}

QStringList RunController::appsFor(const Profile& profile) const {
    if (profile.client.preset != ClientConfig::Preset::Moonlight) return {};
    return playableApps(profile, moonlight_ ? moonlight_().hosts : std::vector<MoonlightHost>{});
}

// ---- Another app is open on the PC ---------------------------------------------------

void RunController::wireOpenApp(SessionFactories& factories, const Profile& profile) {
    factories.openApp = [this, profile](const ServerInfo& server) {
        return findOpenApp(server, profile.client, profile.check.host, profile.name, moonlight_);
    };
    factories.launcherForApp = [this, profile](const QString& app) {
        Profile other = profile;
        other.client.appName = app;
        return factoriesFor_(other).launcher;
    };
}

void RunController::onOtherAppOpen() {
    if (!state_.openApp) return;
    const OpenApp app = *state_.openApp;  // a copy: a listener may answer at once
    if (!isActive()) {
        // The run waits for the user, so the Dock icon says so in any case.
        if (notifyWhenReady_) {
            notifier_->notify(QStringLiteral("%1 is ready").arg(state_.computer),
                              QStringLiteral("%1 is open on it. WakeDeck asks what to do.").arg(firstLetterUp(app.shownName())));
        }
        emit attentionRequested();
    }
    emit openAppFound(app);
}

bool RunController::answerOpenApp(OpenAppAnswer answer) {
    if (!sessionIs(SessionState::Choosing) || !state_.openApp) return false;
    const OpenApp app = *state_.openApp;
    if (answer == OpenAppAnswer::Resume) {
        if (!app.canResume) return false;
        state_.app = app.name;
        if (runProfile_) runProfile_->client.appName = app.name;
    }
    activeAtReady_ = isActive();  // the user is here now: no second "is ready" notification
    return session_->answerOpenApp(answer);
}

// ---- The client closed -----------------------------------------------------------------

void RunController::onClientExited(qint64 pid) {
    QString why;
    const bool written = journal_.clientClosed(pid, &why);
    noteLogged(written, why);
    if (!playing_) return;  // a client WakeDeck owned closed after something newer started
    const Playing played = *std::exchange(playing_, std::nullopt);
    const qint64 playedMs = played.clock.elapsed();
    const bool quit = quitArmed_;
    const bool windowGone = shutDown_;
    stopWatchingClient();
    emit clientClosed(played.profile.name, playedMs);
    if (!windowGone && played.justOpened && playedMs < play_.shortSessionMs) {
        explainShortSession(played, playedMs);
        return;
    }
    if (!windowGone && confirmSleep_ && networksAtReady_) {
        startAfterPlay(played, playedMs, quit);
        return;
    }
    note(QStringLiteral("%1 closed (process %2)%3")
             .arg(played.client)
             .arg(pid)
             .arg(quit ? QStringLiteral("; quitting WakeDeck") : QString()));
    publish();
    if (quit) emit quitRequested();
}

void RunController::explainShortSession(const Playing& played, qint64 playedMs) {
    AfterPlay after;
    after.computer = played.profile.name;
    after.client = shortClientName(played.profile);
    after.playedMs = playedMs;
    after.text = QStringLiteral("%1 closed after %2. WakeDeck stays open.").arg(after.client, seconds(playedMs));
    if (played.profile.client.preset == ClientConfig::Preset::Moonlight) shortSessionSince_ = played.since;
    note(after.text);
    if (phase_ == RunPhase::Finished) {  // otherwise another computer is shown by now
        finalHeadline_ = QStringLiteral("%1 closed after %2").arg(after.client, seconds(playedMs));
        state_.explanation = QStringLiteral("%1 closed after %2. ").arg(after.client, seconds(playedMs)) +
                             shortSessionHelp(played.profile, after.client);
    }
    state_.afterPlay = after;
    publish();
}

QString RunController::clientLogPath() const {
    if (!shortSessionSince_) return {};
    const QString log = findMoonlightLog(*shortSessionSince_, play_.logFolder);
    return log.isEmpty() ? play_.logFolder : log;
}

// ---- Did the PC go to sleep? --------------------------------------------------------------

void RunController::setConfirmSleepAfterPlaying(bool on) {
    confirmSleep_ = on;
    if (on || !isCheckingAfterPlay()) return;
    if (state_.afterPlay->willQuit) quitNow();
    else stopAfterPlay();
}

void RunController::startAfterPlay(const Playing& played, qint64 playedMs, bool quit) {
    AfterPlay after;
    after.computer = played.profile.name;
    after.client = shortClientName(played.profile);
    after.playedMs = playedMs;
    after.active = true;
    after.willQuit = quit;
    after.text = QStringLiteral("%1 closed. Checking whether the PC went to sleep…").arg(after.client);
    if (quit) after.text += QStringLiteral(" WakeDeck quits after that.");
    note(after.text);
    if (phase_ == RunPhase::Finished) finalHeadline_ = QStringLiteral("Checking whether the PC went to sleep…");
    state_.afterPlay = after;

    const SessionFactories factories = factoriesFor_(played.profile);
    AfterPlayConfig config;
    config.target = played.profile.check;
    config.target.timeoutMs = std::min(config.target.timeoutMs, play_.checkTimeoutMs);
    config.intervalMs = play_.checkIntervalMs;
    config.limitMs = play_.checkLimitMs;
    const QString homeDevice = played.profile.wake ? played.profile.wake->homeDevice : QString();
    afterPlayWatch_ = new AfterPlayWatch(config, factories.probe, factories.tailscale, *networksAtReady_,
                                         homeDevice, interfaces_, this);
    connect(afterPlayWatch_, &AfterPlayWatch::finished, this, &RunController::onAfterPlayFinished);
    afterPlayWatch_->start();
    publish();
}

void RunController::onAfterPlayFinished(AfterPlayResult result, const QString& text) {
    if (!afterPlayWatch_ || !isCheckingAfterPlay()) return;
    afterPlayWatch_->deleteLater();
    afterPlayWatch_ = nullptr;
    AfterPlay& after = *state_.afterPlay;
    const QString computer = after.computer;
    const bool quit = after.willQuit;
    after.result = result;
    after.text = text;
    after.active = quit;  // the result stays on screen for a moment first
    if (quit) resultTimer_->start(play_.resultShownMs);
    note(text);
    if (result == AfterPlayResult::StillOn) updateBadge(computer, true);
    if (result == AfterPlayResult::AsleepProbably || result == AfterPlayResult::SunshineStopped) updateBadge(computer, false);
    if (phase_ == RunPhase::Finished) {
        finalHeadline_ = firstLetterUp(shortAfterPlayText(result));
        state_.serviceStatus = text;
    }
    publish();
    if (notifyWhenReady_ && !isActive()) notifier_->notify(afterPlayTitle(result, computer), text);
    emit afterPlayFinished(computer, result);
}

bool RunController::quitNow() {
    if (!isCheckingAfterPlay()) return false;
    const QString computer = state_.afterPlay->computer;
    const bool unfinished = !state_.afterPlay->result;
    dropAfterPlay();
    publish();
    if (unfinished) emit afterPlayFinished(computer, AfterPlayResult::Stopped);
    emit quitRequested();
    return true;
}

bool RunController::stopAfterPlay() {
    if (!isCheckingAfterPlay()) return false;
    const AfterPlay before = *state_.afterPlay;
    dropAfterPlay();
    state_.afterPlay = before;
    state_.afterPlay->active = false;
    state_.afterPlay->willQuit = false;
    if (before.result) {  // only the quitting is taken back; the result stays
        note(QStringLiteral("WakeDeck stays open"));
    } else {
        state_.afterPlay->result = AfterPlayResult::Stopped;
        state_.afterPlay->text = QStringLiteral("Sleep check stopped. WakeDeck will stay open.");
        if (phase_ == RunPhase::Finished) finalHeadline_ = firstLetterUp(shortAfterPlayText(AfterPlayResult::Stopped));
        note(QStringLiteral("Check stopped; WakeDeck stays open"));
    }
    publish();
    if (!before.result) emit afterPlayFinished(before.computer, AfterPlayResult::Stopped);
    return true;
}

void RunController::dropAfterPlay() {
    resultTimer_->stop();
    if (afterPlayWatch_) {
        afterPlayWatch_->disconnect(this);
        afterPlayWatch_->deleteLater();
        afterPlayWatch_ = nullptr;
    }
    if (isCheckingAfterPlay()) state_.afterPlay.reset();
}

}  // namespace wakedeck::app
