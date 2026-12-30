#include "Tailscale.h"

#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <algorithm>
#include <utility>

#include "TailscaleTool.h"

namespace wakedeck {
namespace {

QString withoutTrailingDot(const QString& name) {
    QString out = name.trimmed();
    while (out.endsWith(QLatin1Char('.'))) out.chop(1);
    return out;
}

QString firstLabel(const QString& name) {
    return withoutTrailingDot(name).section(QLatin1Char('.'), 0, 0);
}

// Tailscale writes RFC 3339 times with up to nine fraction digits; Qt's ISO
// parser is given the time without the fraction. The zero time (year 1) means
// "never" and is returned as invalid, like anything unparsable.
QDateTime parseTime(const QString& text) {
    static const QRegularExpression pattern(
        QStringLiteral("^(\\d{4}-\\d\\d-\\d\\dT\\d\\d:\\d\\d:\\d\\d)(\\.\\d+)?(Z|[+-]\\d\\d:\\d\\d)$"));
    const QRegularExpressionMatch match = pattern.match(text.trimmed());
    if (!match.hasMatch()) return {};
    const QDateTime at = QDateTime::fromString(match.captured(1) + match.captured(3), Qt::ISODate);
    if (!at.isValid() || at.date().year() <= 1) return {};
    return at;
}

QStringList textList(const QJsonValue& value) {
    QStringList out;
    for (const QJsonValue& item : value.toArray()) {
        if (item.isString()) out << item.toString().trimmed();
    }
    return out;
}

std::optional<bool> yesOrNo(const QJsonValue& value) {
    return value.isBool() ? std::make_optional(value.toBool()) : std::nullopt;
}

TailscalePeer parsePeer(const QJsonObject& entry) {
    const auto text = [&entry](const char* key) { return entry.value(QLatin1String(key)).toString().trimmed(); };
    TailscalePeer peer;
    peer.hostName = entry.value(QLatin1String("HostName")).toString();
    peer.dnsName = entry.value(QLatin1String("DNSName")).toString();
    peer.addresses = textList(entry.value(QLatin1String("TailscaleIPs")));
    const std::optional<bool> online = yesOrNo(entry.value(QLatin1String("Online")));
    peer.online = online.value_or(false);
    peer.onlineUnknown = !online.has_value();
    peer.lastSeen = parseTime(text("LastSeen"));
    peer.os = text("OS");
    peer.keyExpiry = parseTime(text("KeyExpiry"));
    peer.expired = yesOrNo(entry.value(QLatin1String("Expired")));
    peer.primaryRoutes = textList(entry.value(QLatin1String("PrimaryRoutes")));
    peer.allowedIps = textList(entry.value(QLatin1String("AllowedIPs")));
    peer.active = yesOrNo(entry.value(QLatin1String("Active")));
    peer.curAddr = text("CurAddr");
    peer.relay = text("Relay");
    peer.peerRelay = text("PeerRelay");
    const qint64 userId = entry.value(QLatin1String("UserID")).toInteger(0);
    if (userId != 0) peer.userId = userId;
    peer.tags = textList(entry.value(QLatin1String("Tags")));
    return peer;
}

TailscaleStatus unavailable(const QString& why) {
    TailscaleStatus status;
    status.error = why;
    return status;
}

}  // namespace

QString TailscalePeer::displayName() const {
    const QString label = firstLabel(dnsName);
    return label.isEmpty() ? hostName.trimmed() : label;
}

QString preferredTailscaleHost(const TailscalePeer& peer) {
    const QString dns = withoutTrailingDot(peer.dnsName).trimmed();
    if (!dns.isEmpty()) return dns;
    for (const QString& addr : peer.addresses) {
        const QString trimmed = addr.trimmed();
        if (!trimmed.isEmpty() && !trimmed.contains(QLatin1Char(':'))) {
            return trimmed;
        }
    }
    if (!peer.addresses.isEmpty()) {
        return peer.addresses.front().trimmed();
    }
    return peer.hostName.trimmed();
}

TailscaleStatus parseTailscaleStatus(const QByteArray& json) {
    QJsonParseError parseError;
    const QJsonDocument document = QJsonDocument::fromJson(json, &parseError);
    if (document.isNull() || !document.isObject()) {
        return unavailable(QStringLiteral("the answer is not a JSON object"));
    }
    const QJsonObject root = document.object();
    const QJsonValue state = root.value(QLatin1String("BackendState"));
    if (!state.isString() || state.toString().trimmed().isEmpty()) {
        return unavailable(QStringLiteral("the answer has no BackendState"));
    }
    TailscaleStatus status;
    status.available = true;
    status.backendState = state.toString().trimmed();
    const QJsonValue self = root.value(QLatin1String("Self"));
    if (self.isObject()) status.self = parsePeer(self.toObject());
    const QJsonObject peers = root.value(QLatin1String("Peer")).toObject();
    for (auto it = peers.begin(); it != peers.end(); ++it) {
        if (!it.value().isObject()) continue;
        status.peers.push_back(parsePeer(it.value().toObject()));
    }
    return status;
}

const TailscalePeer* findTailscalePeer(const TailscaleStatus& status, const QString& host) {
    const QString wanted = withoutTrailingDot(host);
    if (wanted.isEmpty()) return nullptr;
    const bool bare = !wanted.contains(QLatin1Char('.')) && !wanted.contains(QLatin1Char(':'));
    for (const TailscalePeer& peer : status.peers) {
        for (const QString& address : peer.addresses) {
            if (address.compare(wanted, Qt::CaseInsensitive) == 0) return &peer;
        }
        if (!peer.dnsName.isEmpty() && withoutTrailingDot(peer.dnsName).compare(wanted, Qt::CaseInsensitive) == 0) {
            return &peer;
        }
        if (bare) {
            if (!peer.dnsName.isEmpty() && firstLabel(peer.dnsName).compare(wanted, Qt::CaseInsensitive) == 0) return &peer;
            if (!peer.hostName.isEmpty() && peer.hostName.trimmed().compare(wanted, Qt::CaseInsensitive) == 0) return &peer;
        }
    }
    return nullptr;
}

QString formatAgo(qint64 seconds) {
    if (seconds < 60) return QStringLiteral("less than a minute ago");
    if (seconds < 3600) return QStringLiteral("%1 min ago").arg(seconds / 60);
    if (seconds < 48 * 3600) return QStringLiteral("%1 h ago").arg(seconds / 3600);
    return QStringLiteral("%1 days ago").arg(seconds / 86400);
}

QString describeTailscale(const TailscaleStatus& status, const QString& host, const QDateTime& now) {
    if (!status.available) return {};
    if (!status.running()) {
        return QStringLiteral("Tailscale is not connected on this Mac (state: %1)").arg(status.backendState);
    }
    const TailscalePeer* peer = findTailscalePeer(status, host);
    if (!peer) return QStringLiteral("Tailscale is connected; %1 is not one of its devices").arg(host.trimmed());
    if (peer->onlineUnknown) {
        return QStringLiteral("Tailscale is connected; it knows %1 but does not say whether it is online").arg(peer->displayName());
    }
    if (peer->online) return QStringLiteral("Tailscale is connected; it shows %1 online").arg(peer->displayName());
    if (peer->lastSeen.isValid()) {
        return QStringLiteral("Tailscale is connected; it shows %1 offline, last seen %2")
            .arg(peer->displayName(), formatAgo(std::max<qint64>(0, peer->lastSeen.secsTo(now))));
    }
    return QStringLiteral("Tailscale is connected; it shows %1 offline").arg(peer->displayName());
}

QStringList tailscaleCliCandidates() {
    const QByteArray chosen = qgetenv("WAKEDECK_TAILSCALE_CLI");
    if (!chosen.isEmpty()) return {QString::fromLocal8Bit(chosen)};
    return {QStringLiteral("/Applications/Tailscale.app/Contents/MacOS/Tailscale"), QStringLiteral("/usr/local/bin/tailscale"),
            QStringLiteral("/opt/homebrew/bin/tailscale")};
}

QString findTailscaleCli() {
    for (const QString& candidate : tailscaleCliCandidates()) {
        const QFileInfo info(candidate);
        if (info.isFile() && info.isExecutable()) return info.absoluteFilePath();
    }
    return {};
}

ProcessTailscaleReader::ProcessTailscaleReader(QObject* parent, int limitMs)
    : TailscaleReader(parent), tool_(new TailscaleTool(limitMs, this)) {
    connect(tool_, &TailscaleTool::finished, this, [this](const TailscaleToolOutput& output) {
        if (output.end == TailscaleToolOutput::End::NotFound || output.end == TailscaleToolOutput::End::NotStarted ||
            output.end == TailscaleToolOutput::End::TimeLimit) {
            emit finished(unavailable(output.error));
            return;
        }
        TailscaleStatus status = parseTailscaleStatus(output.standardOutput);
        if (!status.available && !output.error.isEmpty()) status.error = output.error;
        emit finished(status);
    });
}

void ProcessTailscaleReader::start() {
    tool_->start({QStringLiteral("status"), QStringLiteral("--json")});
}

TailscaleReader* makeTailscaleReader(QObject* parent) {
    return new ProcessTailscaleReader(parent);
}

}  // namespace wakedeck
