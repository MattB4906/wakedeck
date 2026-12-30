#include "Explain.h"

#include <QHostAddress>
#include <QStringList>
#include <map>

#include "SshHelp.h"

namespace wakedeck {

QString formatDuration(int ms) {
    const int totalSeconds = ms < 0 ? 0 : ms / 1000;
    return QStringLiteral("%1:%2").arg(totalSeconds / 60).arg(totalSeconds % 60, 2, 10, QLatin1Char('0'));
}

bool looksLikeTailscale(const QString& host) {
    const QString lower = host.trimmed().toLower();
    if (lower.endsWith(QLatin1String(".ts.net"))) return true;
    QHostAddress address;
    if (!address.setAddress(lower) || address.protocol() != QAbstractSocket::IPv4Protocol) return false;
    const quint32 value = address.toIPv4Address();
    return (value & 0xFFC00000u) == 0x64400000u;  // 100.64.0.0/10
}

QString serviceName(const ProbeTarget& target) {
    return target.kind == ProbeKind::Sunshine ? QStringLiteral("Sunshine") : QStringLiteral("the service on port %1").arg(target.port);
}

bool awakeButSilent(const Observations& o) {
    if (o.ping != PingAtTimeout::Answered || o.checks.empty()) return false;
    // A wrong answer is an answer, and a name that cannot be resolved says
    // nothing about the service.
    const ProbeStatus last = o.checks.back().result.status;
    return last == ProbeStatus::TimedOut || last == ProbeStatus::Unreachable || last == ProbeStatus::Refused;
}

namespace {

// What to do when the PC is awake and its service is not answering.
QStringList awakeAdvice(const ProbeTarget& check) {
    const QString port = QString::number(check.port);
    if (check.kind != ProbeKind::Sunshine) {
        return {QStringLiteral("- Give it a little longer: the service can start a while after the PC. Then try again."),
                QStringLiteral("- On the PC, check that the service runs, uses port %1 and is allowed through the firewall.").arg(port)};
    }
    return {QStringLiteral("- Give it a little longer: Sunshine can start a while after the PC. Then try again."),
            QStringLiteral("- On the PC, open the Services app and start or restart Sunshine (SunshineService)."),
            QStringLiteral("- If you can reach the PC with SSH, connect in Terminal as an administrator and run there: %1")
                .arg(restartSunshineCommand()),
            QStringLiteral("- If Sunshine is running, check that it uses port %1 and is allowed through the PC's firewall.").arg(port)};
}

}  // namespace

QString explainTimeout(const Observations& o) {
    const bool awake = awakeButSilent(o);
    std::map<ProbeStatus, int> counts;
    for (const Observation& check : o.checks) ++counts[check.result.status];

    const ProbeStatus order[] = {ProbeStatus::TimedOut, ProbeStatus::Unreachable, ProbeStatus::Refused,
                                 ProbeStatus::NotReady, ProbeStatus::ResolveFailed, ProbeStatus::Error};
    QStringList observed;
    for (ProbeStatus status : order) {
        const int n = counts[status];
        if (n > 0) observed << QStringLiteral("%1 %2").arg(n).arg(statusName(status));
    }

    QStringList lines;
    if (awake) {
        lines << QStringLiteral("The PC is awake, but %1 is not answering.").arg(serviceName(o.check));
        lines << QString();
    }
    lines << QStringLiteral("What happened");
    lines << QStringLiteral("- Checked %1 for %2: %3 check%4, %5.")
                 .arg(describe(o.check), formatDuration(o.elapsedMs))
                 .arg(o.checks.size())
                 .arg(o.checks.size() == 1 ? QString() : QStringLiteral("s"))
                 .arg(observed.isEmpty() ? QStringLiteral("no result") : observed.join(QStringLiteral(", ")));
    if (!o.checks.empty() && !o.checks.back().result.detail.isEmpty()) {
        lines << QStringLiteral("  Last answer: %1.").arg(o.checks.back().result.detail);
    }
    // A command proves something else than packets do, so the waker says what.
    const QString confirms = !o.wakeConfirms.isEmpty() ? o.wakeConfirms
                                                       : QStringLiteral("%1 left this computer, not that the PC received them")
                                                             .arg(o.lastWakePartial ? QStringLiteral("some packets") : QStringLiteral("the packets"));
    if (o.wakeSent && o.wakeSends > 1) {
        lines << QStringLiteral("- Wake request sent %1 times between %2 and %3: %4. That confirms %5.")
                     .arg(o.wakeSends)
                     .arg(o.wakeAt.toString(QStringLiteral("HH:mm:ss")), o.lastWakeAt.toString(QStringLiteral("HH:mm:ss")),
                          o.wakeSummary, confirms);
    } else if (o.wakeSent) {
        lines << QStringLiteral("- Wake request sent at %1: %2. That confirms %3.")
                     .arg(o.wakeAt.toString(QStringLiteral("HH:mm:ss")), o.wakeSummary, confirms);
    } else if (!o.wakeSummary.isEmpty()) {
        lines << QStringLiteral("- The wake command failed. It may still have sent a request. %1").arg(o.wakeSummary);
    } else if (!o.wakeConfigured) {
        lines << QStringLiteral("- No wake request is configured for this computer, so nothing was sent to wake it.");
    }
    const QString answeredAt = o.pingAnsweredAt.toString(QStringLiteral("HH:mm:ss"));
    if (o.ping == PingAtTimeout::Answered) {
        lines << QStringLiteral("- The PC answered a Tailscale ping at %1, so it is awake.").arg(answeredAt);
    } else if (o.pingAnsweredAt.isValid()) {
        lines << QStringLiteral("- The PC answered a Tailscale ping at %1, but not at the end.").arg(answeredAt);
    }

    lines << QString();
    if (awake) {
        lines << QStringLiteral("What to do") << awakeAdvice(o.check);
        return lines.join(QLatin1Char('\n'));
    }
    lines << QStringLiteral("Likely causes");
    const int silent = counts[ProbeStatus::TimedOut] + counts[ProbeStatus::Unreachable];
    const bool allSilent = !o.checks.empty() && !o.pingAnsweredAt.isValid() && silent == static_cast<int>(o.checks.size());
    const QString port = QString::number(o.check.port);

    // What Tailscale itself showed at the end, attributed to it.
    switch (o.tailscale) {
    case TailscaleAtTimeout::DeviceOnline:
        if (o.ping == PingAtTimeout::Answered) break;  // the ping has settled that
        if (o.ping == PingAtTimeout::NoReply) {
            lines << QStringLiteral("- Tailscale shows the computer online, but it did not answer a ping. It may be asleep: "
                                    "Tailscale can take a while to notice that.");
            break;
        }
        lines << QStringLiteral("- Tailscale shows the computer online. If that is current (Tailscale can take a while "
                                "to notice that a computer went to sleep), the computer is awake and the service on "
                                "port %1 is what did not answer: check that it is running.")
                     .arg(port);
        break;
    case TailscaleAtTimeout::DeviceOffline:
        lines << QStringLiteral("- Tailscale still shows the computer offline, so it most likely did not wake up, or "
                                "woke up without Tailscale.");
        break;
    case TailscaleAtTimeout::NotRunning:
        lines << QStringLiteral("- Tailscale is no longer connected on this Mac, so %1 cannot be reached through it. "
                                "Turn Tailscale on and try again.")
                     .arg(o.check.host);
        break;
    case TailscaleAtTimeout::NotRead: break;
    }

    if (o.pingAnsweredAt.isValid() && o.ping != PingAtTimeout::Answered) {
        lines << QStringLiteral("- The computer was awake for a while and then stopped answering. It may have gone back to sleep, "
                                "or lost its connection.");
    }
    if (counts[ProbeStatus::ResolveFailed] > 0) {
        lines << QStringLiteral("- The name %1 could not be resolved. Check the spelling, or whether the VPN that "
                                "provides this name is connected on this computer.")
                     .arg(o.check.host);
    }
    if (counts[ProbeStatus::Refused] > 0) {
        lines << QStringLiteral("- Something at that address refused the connection on port %1. Usually that is the "
                                "computer itself, awake but with the service not listening there yet; a router or "
                                "VPN endpoint can answer the same way. Give it more time, or check that the service "
                                "runs and uses this port.")
                     .arg(port);
    }
    if (counts[ProbeStatus::NotReady] > 0) {
        lines << QStringLiteral("- Something answered on port %1, but not with the reply WakeDeck expects. Check the "
                                "port and the kind of check.")
                     .arg(port);
    }
    if (allSilent) {
        lines << QStringLiteral("- The computer never answered. Either it is still off, because the wake request did "
                                "not reach it or Wake-on-LAN is disabled in its firmware or network adapter, or it "
                                "is on but not reachable from here.");
        if (looksLikeTailscale(o.check.host)) {
            lines << QStringLiteral("- %1 looks like a Tailscale address: Tailscale must be connected on this computer "
                                    "and running on the PC before it can answer.")
                         .arg(o.check.host);
        }
        if (!o.wakeConfigured) {
            lines << QStringLiteral("- No wake request was sent. If the computer is asleep, configure how to wake it.");
        }
    } else if (counts[ProbeStatus::Unreachable] > 0) {
        lines << QStringLiteral("- Some checks found no route to the computer from here: check this computer's "
                                "network or VPN connection.");
    }
    if (counts[ProbeStatus::Error] > 0) {
        lines << QStringLiteral("- Some checks failed for another reason; the last answer above says what.");
    }
    return lines.join(QLatin1Char('\n'));
}

}  // namespace wakedeck
