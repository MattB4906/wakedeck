#include "RunRecorder.h"

#include <QFileInfo>

namespace wakedeck {

RunOutcome runOutcomeFor(Outcome outcome) {
    switch (outcome) {
    case Outcome::ReadyWithoutWake: return RunOutcome::ReadyWithoutWake;
    case Outcome::ReadyAfterWaiting: return RunOutcome::ReadyAfterWaiting;
    case Outcome::ReadyAfterWake: return RunOutcome::ReadyAfterWake;
    case Outcome::TimedOut: return RunOutcome::TimedOut;
    case Outcome::WakeFailed: return RunOutcome::WakeFailed;
    case Outcome::LaunchFailed: return RunOutcome::LaunchFailed;
    case Outcome::Cancelled: return RunOutcome::Cancelled;
    case Outcome::TailscaleOff: return RunOutcome::TailscaleOff;
    }
    return RunOutcome::Other;
}

QString openedAppName(const ClientConfig& client) {
    switch (client.preset) {
    case ClientConfig::Preset::Moonlight: return client.streams() ? client.appName : QStringLiteral("Moonlight");
    case ClientConfig::Preset::Custom: return QFileInfo(client.path).completeBaseName();
    case ClientConfig::Preset::None: break;
    }
    return {};
}

RunRecord makeRunRecord(const QString& computer, const QDateTime& startedAt, Outcome outcome, const QString& summary,
                        const Session& session, const ClientConfig& client) {
    RunRecord run;
    run.computer = computer;
    run.startedAt = startedAt;
    run.outcome = runOutcomeFor(outcome);
    const Observations& seen = session.observations();
    run.wakeRequests = seen.wakeSends;
    run.readyMs = session.wakeToReadyMs();
    // The other endings speak for themselves, and the explanation of a time-out
    // is far too long for one line.
    switch (outcome) {
    case Outcome::ReadyAfterWaiting:
        run.readyMs = seen.elapsedMs;
        run.summary = cleanRunSummary(summary);
        run.app = openedAppName(client);
        break;
    case Outcome::ReadyWithoutWake:
    case Outcome::ReadyAfterWake: run.app = openedAppName(client); break;
    case Outcome::TimedOut:
        if (seen.tailscale == TailscaleAtTimeout::NotRunning) run.summary = QStringLiteral("Tailscale disconnected on this Mac.");
        else if (awakeButSilent(seen)) run.summary = QStringLiteral("The PC was awake, but %1 did not answer.").arg(serviceName(seen.check));
        break;
    case Outcome::WakeFailed:
    case Outcome::LaunchFailed: run.summary = cleanRunSummary(summary); break;
    case Outcome::Cancelled:
    case Outcome::TailscaleOff: break;
    }
    return run;
}

}  // namespace wakedeck
