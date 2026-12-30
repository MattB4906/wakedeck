#include "StateWords.h"

#include <QFileInfo>
#include <QLocale>

namespace wakedeck::app {
namespace {

QString clock(const QDateTime& at) {
    return QLocale().toString(at.time(), QLocale::ShortFormat);
}

bool endedReady(const RunState& state) {
    return state.outcome == Outcome::ReadyWithoutWake || state.outcome == Outcome::ReadyAfterWake ||
           state.outcome == Outcome::ReadyAfterWaiting;
}

bool stepDone(const RunState& state, StepId id) {
    const RunStep* step = state.step(id);
    return step && step->state == StepState::Done;
}

// Red only when a run failed: a computer that does not answer a check is normal.
Glyph finishedGlyph(const RunState& state) {
    if (state.kind == RunKind::Connect) {
        if (!state.outcome || *state.outcome == Outcome::Cancelled) return Glyph::Skipped;
        return endedReady(state) ? Glyph::Done : Glyph::Failed;
    }
    if (state.kind == RunKind::Check) return stepDone(state, StepId::Ready) ? Glyph::Done : Glyph::Silent;
    if (state.kind == RunKind::Wake && stepDone(state, StepId::Wake)) return Glyph::Unknown;  // sent, but nothing is known about the computer
    const bool done = !state.steps.empty() && state.steps.back().state == StepState::Done;
    return done || state.kind == RunKind::CheckAll ? Glyph::Done : Glyph::Failed;
}

QString readyAt(const RunState& state) {
    const RunStep* ready = state.step(StepId::Ready);
    return QStringLiteral("Ready at %1").arg(clock(ready && ready->endedAt.isValid() ? ready->endedAt : state.endedAt));
}

QString finishedText(const RunState& state, const RunFacts& facts) {
    if (state.steps.empty()) return state.headline;
    const QString client = facts.client.isEmpty() ? QStringLiteral("the app") : facts.client;
    const QString notOpened = facts.clientMissing ? QStringLiteral("%1 was not found").arg(client) : QStringLiteral("%1 could not be opened").arg(client);
    if (state.kind == RunKind::Connect && endedReady(state)) {
        return stepDone(state, StepId::Open) ? QStringLiteral("%1, %2 opened").arg(readyAt(state), client) : readyAt(state);
    }
    if (state.kind == RunKind::Connect && state.outcome == Outcome::LaunchFailed) return QStringLiteral("Ready, but %1").arg(notOpened);
    if (state.kind == RunKind::Open) {
        QString text = stepDone(state, StepId::Open) ? QStringLiteral("%1 opened").arg(client) : notOpened;
        text[0] = text[0].toUpper();
        return text;
    }
    if (state.kind == RunKind::Check) {
        if (stepDone(state, StepId::Ready)) return readyAt(state);
        return (isSilence(facts.lastCheck) ? QStringLiteral("No answer at %1") : QStringLiteral("Not ready at %1")).arg(clock(state.endedAt));
    }
    return state.headline;
}

QString runningWord(RunKind kind) {
    switch (kind) {
    case RunKind::Connect: return QStringLiteral("Connecting…");
    case RunKind::Wake: return QStringLiteral("Sending the wake request…");
    case RunKind::Open: return QStringLiteral("Opening…");
    case RunKind::Check:
    case RunKind::CheckAll:
    case RunKind::None: break;
    }
    return QStringLiteral("Checking…");
}

}  // namespace

QString clientName(const Profile& profile) {
    switch (profile.client.preset) {
    case ClientConfig::Preset::Moonlight: return QStringLiteral("Moonlight");
    case ClientConfig::Preset::Custom: return QFileInfo(profile.client.path).completeBaseName();
    case ClientConfig::Preset::None: break;
    }
    return {};
}

QString checkedService(const Profile& profile) {
    return profile.check.kind == ProbeKind::Sunshine ? QStringLiteral("Sunshine") : QString();
}

QString connectSentence(const Profile& profile) {
    QString text = profile.wake ? QStringLiteral("Connect wakes this computer if it does not answer, waits until it is ready")
                                : QStringLiteral("Connect waits until this computer is ready");
    const ClientConfig& client = profile.client;
    const QString name = clientName(profile);
    if (client.preset == ClientConfig::Preset::None) {
        if (profile.wake) text = QStringLiteral("Connect wakes this computer if it does not answer and waits until it is ready");
        return text + QLatin1Char('.');
    }
    text += profile.wake ? QStringLiteral(", then ") : QStringLiteral(" and then ");
    if (client.preset == ClientConfig::Preset::Moonlight && client.launchMode == QLatin1String("stream") && !client.appName.isEmpty()) {
        return text + QStringLiteral("opens %1 in Moonlight.").arg(client.appName);
    }
    return text + QStringLiteral("opens %1.").arg(name.isEmpty() ? QStringLiteral("the app") : name);
}

StateLine stateLine(const RunState& state, const std::optional<CheckBadge>& seen, const RunFacts& facts) {
    // "2 of 3 computers ready" would read oddly under the name of one of them:
    // after Check All each computer shows its own result.
    const bool nothingOfItsOwn = state.phase == RunPhase::Finished && state.kind == RunKind::CheckAll && seen;
    switch (nothingOfItsOwn ? RunPhase::Idle : state.phase) {
    case RunPhase::Idle:
        if (!seen) return {Glyph::Unknown, state.headline};
        return seen->ready ? StateLine{Glyph::Done, QStringLiteral("Ready when last checked, at %1").arg(clock(seen->at))}
                           : StateLine{Glyph::Silent, QStringLiteral("Not ready when last checked, at %1").arg(clock(seen->at))};
    case RunPhase::Finished: return {finishedGlyph(state), finishedText(state, facts)};
    case RunPhase::Choosing: return {Glyph::Choice, state.headline};
    case RunPhase::Opening: {
        const QString opening = QStringLiteral("pening %1…").arg(facts.client.isEmpty() ? QStringLiteral("the app") : facts.client);
        if (state.kind == RunKind::Open) return {Glyph::Busy, QLatin1Char('O') + opening};
        if (state.step(StepId::Open)) return {Glyph::Busy, QStringLiteral("Ready, o") + opening};
        break;
    }
    default: break;
    }
    return {Glyph::Busy, state.headline};
}

ComputerStatus computerStatus(const QString& computer, const RunState& state, const std::optional<CheckBadge>& seen, bool onLaunch) {
    ComputerStatus status{Glyph::Unknown, QStringLiteral("Not checked yet"), onLaunch};
    const bool all = state.kind == RunKind::CheckAll;
    const bool pendingInAll = all && !(seen && seen->at >= state.startedAt);
    if (state.running && (pendingInAll || (!all && sameProfileName(computer, state.computer)))) {
        status.glyph = Glyph::Busy;
        status.text = state.phase == RunPhase::Choosing ? QStringLiteral("Ready, waiting for your choice")
                    : state.afterPlay ? QStringLiteral("Checking after play…") : runningWord(state.kind);
    } else if (seen) {
        status.glyph = seen->ready ? Glyph::Done : Glyph::Silent;
        status.text = (seen->ready ? QStringLiteral("Ready at %1") : QStringLiteral("Not ready at %1")).arg(clock(seen->at));
    }
    return status;
}

}  // namespace wakedeck::app
