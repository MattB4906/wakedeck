#include "TailscalePinger.h"

#include <QRegularExpression>
#include <QTimer>
#include <algorithm>
#include <cmath>

#include "TailscaleTool.h"

namespace wakedeck {
namespace {

// The tool prints durations the way Go does: "38ms", "1.204s", "1m2.5s".
std::optional<int> parseDurationMs(const QString& text) {
    static const QRegularExpression whole(QStringLiteral("^(?:\\d+(?:\\.\\d+)?(?:h|ms|m|s|us|\\x{b5}s|\\x{3bc}s|ns))+$"));
    static const QRegularExpression part(QStringLiteral("(\\d+(?:\\.\\d+)?)(h|ms|m|s|us|\\x{b5}s|\\x{3bc}s|ns)"));
    if (!whole.match(text).hasMatch()) return std::nullopt;
    double ms = 0;
    for (auto it = part.globalMatch(text); it.hasNext();) {
        const QRegularExpressionMatch match = it.next();
        const QString unit = match.captured(2);
        double factor = 0;  // "us" and "ns": far below what is shown
        if (unit == QLatin1String("h")) factor = 3600000;
        else if (unit == QLatin1String("m")) factor = 60000;
        else if (unit == QLatin1String("s")) factor = 1000;
        else if (unit == QLatin1String("ms")) factor = 1;
        ms += match.captured(1).toDouble() * factor;
    }
    if (ms > 24 * 3600000.0) return std::nullopt;
    return static_cast<int>(std::lround(ms));
}

TailscalePong parsePath(const QString& via) {
    static const QRegularExpression derp(QStringLiteral("^DERP\\((.*)\\)$"));
    static const QRegularExpression peerRelay(QStringLiteral("^peer-relay\\((.*)\\)$"));
    static const QRegularExpression address(QStringLiteral("^(?:\\d{1,3}(?:\\.\\d{1,3}){3}|\\[[0-9a-fA-F:.]+(?:%\\w+)?\\]):\\d+$"));
    TailscalePong pong;
    if (const auto match = derp.match(via); match.hasMatch()) {
        pong.path = TailscalePath::Derp;
        pong.via = match.captured(1);
    } else if (const auto relayed = peerRelay.match(via); relayed.hasMatch()) {
        pong.path = TailscalePath::PeerRelay;
        pong.via = relayed.captured(1);
    } else {
        if (address.match(via).hasMatch()) pong.path = TailscalePath::Direct;
        pong.via = via;
    }
    return pong;
}

}  // namespace

TailscalePingResult parseTailscalePing(const QByteArray& output) {
    static const QRegularExpression pongLine(QStringLiteral("^pong from .+ via (.+?)(?: in (\\S+).*)?$"));
    static const QRegularExpression timedOut(QStringLiteral("^ping \\S+ timed out$"));
    TailscalePingResult result;
    const QStringList lines = QString::fromUtf8(output).split(QLatin1Char('\n'));
    for (const QString& raw : lines) {
        const QString line = raw.trimmed();
        if (const auto match = pongLine.match(line); match.hasMatch()) {
            TailscalePong pong = parsePath(match.captured(1).trimmed());
            pong.milliseconds = parseDurationMs(match.captured(2));
            result.pongs.push_back(std::move(pong));
        } else if (timedOut.match(line).hasMatch()) {
            ++result.unanswered;
        }
    }
    return result;
}

QStringList ProcessTailscalePinger::arguments(const TailscalePingRequest& request) {
    return {QStringLiteral("ping"),
            QStringLiteral("--c"),
            QString::number(std::max(1, request.count)),  // 0 would mean "forever"
            QStringLiteral("--timeout"),
            QStringLiteral("%1ms").arg(std::max(1, request.timeoutMs)),
            request.untilDirect ? QStringLiteral("--until-direct=true") : QStringLiteral("--until-direct=false"),
            request.host.trimmed()};
}

int ProcessTailscalePinger::defaultLimitMs(const TailscalePingRequest& request) {
    // The tool pauses for a second between pings.
    const qint64 each = static_cast<qint64>(std::max(1, request.timeoutMs)) + 1000;
    return static_cast<int>(std::min<qint64>(std::max(1, request.count) * each + 2000, 10 * 60 * 1000));
}

ProcessTailscalePinger::ProcessTailscalePinger(const TailscalePingRequest& request, QObject* parent, int limitMs)
    : TailscalePinger(parent), request_(request),
      tool_(new TailscaleTool(limitMs > 0 ? limitMs : defaultLimitMs(request), this)) {
    connect(tool_, &TailscaleTool::finished, this, [this](const TailscaleToolOutput& output) {
        // The exit code is not the answer: the tool reports an error, for
        // example, when every reply came through a relay.
        TailscalePingResult result = parseTailscalePing(output.standardOutput + '\n' + output.standardError);
        if (!result.answered() && !result.noReply()) {
            result.error = output.error.isEmpty() ? QStringLiteral("Tailscale's answer was not understood") : output.error;
        }
        emit finished(result);
    });
}

void ProcessTailscalePinger::start() {
    const QString host = request_.host.trimmed();
    // A leading dash would be read as an option of the tool.
    if (host.isEmpty() || host.startsWith(QLatin1Char('-'))) {
        QTimer::singleShot(0, this, [this] {
            TailscalePingResult result;
            result.error = QStringLiteral("there is no address to ping");
            emit finished(result);
        });
        return;
    }
    tool_->start(arguments(request_));
}

TailscalePinger* makeTailscalePinger(const TailscalePingRequest& request, QObject* parent) {
    return new ProcessTailscalePinger(request, parent);
}

}  // namespace wakedeck
