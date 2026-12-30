#include "QtWaker.h"

#include <QHostAddress>
#include <QHostInfo>
#include <QTimer>
#include <QtEndian>
#include <algorithm>
#include <optional>

#include "ArgumentText.h"
#include "LocalNetworks.h"

namespace wakedeck {
namespace {

QString portsOf(const WakeTarget& target) {
    QStringList ports;
    for (std::uint16_t port : target.ports) {
        ports << QStringLiteral("%1 x%2").arg(port).arg(target.repeat);
    }
    return ports.join(QStringLiteral(", "));
}

IPv4Address fromQHostAddress(const QHostAddress& address) {
    IPv4Address out;
    out.dotted = address.toString().toStdString();
    out.networkOrder = qToBigEndian<quint32>(address.toIPv4Address());
    return out;
}

}  // namespace

QString destinationModeName(WakeDestination mode) {
    return mode == WakeDestination::LocalNetworks ? QStringLiteral("localNetworks") : QStringLiteral("address");
}

QString wakeMethodName(WakeMethod method) {
    return method == WakeMethod::Command ? QStringLiteral("command") : QStringLiteral("magicPacket");
}

WakeConfig WakeConfig::command(QString program, QStringList arguments, int timeoutSeconds, int resend) {
    WakeConfig config(MacAddress(MacAddress::Bytes{}), WakeTarget{}, WakeDestination::Address, resend);
    config.method = WakeMethod::Command;
    config.program = std::move(program);
    config.arguments = std::move(arguments);
    config.timeoutSeconds = timeoutSeconds;
    return config;
}

std::optional<WakeConfig> WakeConfig::backupConfig() const {
    if (!backup) return std::nullopt;
    if (backup->method == WakeMethod::Command) {
        return command(backup->program, backup->arguments, backup->timeoutSeconds);
    }
    return WakeConfig(backup->mac.value_or(mac), backup->target, backup->destinationMode, 0);
}

WakeConfig WakeConfig::forResend() const {
    WakeConfig again = *this;
    if (again.backup && again.backup->method == WakeMethod::Command) again.backup.reset();
    return again;
}

QString wakeConfirms(const WakeResult& result) {
    const QString packets = result.sent < result.total ? QStringLiteral("some packets") : QStringLiteral("the packets");
    if (result.commands == 0) return QStringLiteral("%1 left this computer, not that the PC received them").arg(packets);
    if (result.sent == 0) return QStringLiteral("the wake command finished, not that the PC is awake");
    return QStringLiteral("%1 left this computer and the wake command finished, not that the PC is awake").arg(packets);
}

QString wakeCommandError(const QString& program, const QStringList& arguments, int timeoutSeconds) {
    if (program.isEmpty()) return QStringLiteral("a command needs a program to run");
    // A relative path would mean a different program depending on where WakeDeck is started from.
    if (!program.startsWith(QLatin1Char('/'))) {
        return QStringLiteral("the program must be a full path (start with /), not \"%1\"").arg(program);
    }
    // A program sees its arguments only up to a NUL, so what runs would not be what is shown.
    if ((QStringList{program} + arguments).join(QString()).contains(QChar(u'\0'))) {
        return QStringLiteral("the program and its arguments must not contain a NUL character");
    }
    if (timeoutSeconds < 1 || timeoutSeconds > WakeRoute::kMaxTimeoutSeconds) {
        return QStringLiteral("the time limit must be a whole number of seconds from 1 to %1").arg(WakeRoute::kMaxTimeoutSeconds);
    }
    return QString();
}

QString resendSecondsError(int seconds) {
    if (seconds == 0 || (seconds >= WakeConfig::kMinResendSeconds && seconds <= WakeConfig::kMaxResendSeconds)) {
        return QString();
    }
    return QStringLiteral("must be 0 (send once) or a whole number of seconds from %1 to %2")
        .arg(WakeConfig::kMinResendSeconds)
        .arg(WakeConfig::kMaxResendSeconds);
}

QString describe(const WakeConfig& config) {
    if (config.method == WakeMethod::Command) {
        return QStringLiteral("command %1 (up to %2 s)")
            .arg(describeCommand(config.program, config.arguments), QString::number(config.timeoutSeconds));
    }
    const WakeTarget& target = config.target;
    const unsigned total = static_cast<unsigned>(target.ports.size()) * target.repeat;
    if (config.destinationMode == WakeDestination::LocalNetworks) {
        return QStringLiteral("%1 packets to every local network of this Mac (ports %2)").arg(total).arg(portsOf(target));
    }
    return QStringLiteral("%1 packets to %2 (ports %3)")
        .arg(total)
        .arg(QString::fromStdString(target.destination), portsOf(target));
}

QString describeResend(const WakeConfig& config) {
    if (config.resendSeconds <= 0) return QStringLiteral("sent once");
    return QStringLiteral("again every %1 s while waiting").arg(config.resendSeconds);
}

QtWaker::QtWaker(const WakeConfig& config, QObject* parent)
    : QtWaker(config, [] { return localBroadcastAddresses(); }, parent) {}

QtWaker::QtWaker(const WakeConfig& config, BroadcastAddressProvider provider, QObject* parent)
    : Waker(parent), config_(config), provider_(std::move(provider)), packet_(config.mac),
      plan_(expandWakePlan(config.target)) {}

void QtWaker::start() {
    if (config_.method == WakeMethod::Command) {
        // Sending a packet to nowhere would look like a wake request that was made.
        QTimer::singleShot(0, this, [this] {
            errors_ << QStringLiteral("this computer is woken by a command, not by a magic packet");
            finish();
        });
        return;
    }
    if (config_.destinationMode == WakeDestination::LocalNetworks) {
        // Read on the next turn of the event loop, so finished() never fires
        // from inside start(), exactly like the lookup path below.
        QTimer::singleShot(0, this, [this] { startLocalNetworks(); });
        return;
    }
    const QString destination = QString::fromStdString(config_.target.destination);
    // Asynchronous lookup: a slow DNS answer must never freeze the caller.
    QHostInfo::lookupHost(destination, this, [this, destination](const QHostInfo& info) {
        if (info.error() != QHostInfo::NoError) {
            errors_ << QStringLiteral("cannot resolve %1: %2").arg(destination, info.errorString());
            finish();
            return;
        }
        std::optional<QHostAddress> ipv4;
        for (const QHostAddress& address : info.addresses()) {
            if (address.protocol() == QAbstractSocket::IPv4Protocol) {
                ipv4 = address;
                break;
            }
        }
        if (!ipv4) {
            errors_ << QStringLiteral("%1 has no IPv4 address").arg(destination);
            finish();
            return;
        }
        destinations_.push_back(fromQHostAddress(*ipv4));
        openAndSend();
    });
}

void QtWaker::startLocalNetworks() {
    const QStringList addresses = provider_ ? provider_() : QStringList();
    for (const QString& text : addresses) {
        QHostAddress address;
        if (address.setAddress(text) && address.protocol() == QAbstractSocket::IPv4Protocol) {
            destinations_.push_back(fromQHostAddress(address));
        }
    }
    if (destinations_.empty()) {
        errors_ << QStringLiteral("this Mac is not connected to a local network that supports broadcast");
        finish();
        return;
    }
    openAndSend();
}

void QtWaker::openAndSend() {
    sender_ = std::make_unique<UdpSender>();
    if (!sender_->isOpen()) {
        errors_ << QStringLiteral("cannot open a UDP socket: %1").arg(QString::fromStdString(sender_->openError()));
        finish();
        return;
    }
    sendNext();
}

void QtWaker::sendNext() {
    if (done_) return;
    if (next_ >= plan_.size()) {
        finish();
        return;
    }
    const WakeStep step = plan_[next_++];
    // One step goes to every destination at once; the pause is between steps.
    for (const IPv4Address& destination : destinations_) {
        const auto error = sender_->send(destination, step.port, packet_.data(), packet_.size());
        if (error) {
            const QString where = destinations_.size() > 1 || config_.destinationMode == WakeDestination::LocalNetworks
                                      ? QStringLiteral("%1, ").arg(QString::fromStdString(destination.dotted))
                                      : QString();
            errors_ << QStringLiteral("%1port %2, attempt %3: %4")
                           .arg(where)
                           .arg(step.port)
                           .arg(step.attempt)
                           .arg(QString::fromStdString(*error));
        } else {
            ++sent_;
        }
    }
    if (next_ >= plan_.size()) {
        finish();
        return;
    }
    QTimer::singleShot(static_cast<int>(config_.target.interval.count()), this, [this] { sendNext(); });
}

QString QtWaker::portsText() const {
    return portsOf(config_.target);
}

void QtWaker::finish() {
    if (done_) return;
    done_ = true;
    if (plan_.empty()) errors_ << QStringLiteral("nothing to send: no ports or zero repeats configured");
    const std::size_t total = plan_.size() * std::max<std::size_t>(destinations_.size(), 1);
    const bool allSent = !plan_.empty() && !destinations_.empty() && errors_.isEmpty() && sent_ == total;
    QString summary;
    if (config_.destinationMode == WakeDestination::LocalNetworks) {
        QStringList addresses;
        for (const IPv4Address& destination : destinations_) addresses << QString::fromStdString(destination.dotted);
        const QString networks = destinations_.size() == 1
                                     ? QStringLiteral("1 local network (%1)").arg(addresses.join(QStringLiteral(", ")))
                                     : QStringLiteral("%1 local networks (%2)")
                                           .arg(destinations_.size())
                                           .arg(addresses.join(QStringLiteral(", ")));
        if (allSent) {
            summary = destinations_.size() == 1
                          ? QStringLiteral("%1 packets to %2, ports %3").arg(plan_.size()).arg(networks, portsText())
                          : QStringLiteral("%1 packets to each of %2, ports %3").arg(plan_.size()).arg(networks, portsText());
        } else if (destinations_.empty()) {
            summary = QStringLiteral("0 packets to local networks");
        } else {
            summary = QStringLiteral("%1 of %2 packets to %3").arg(sent_).arg(total).arg(networks);
        }
    } else {
        const QString requested = QString::fromStdString(config_.target.destination);
        const QString resolved = destinations_.empty() ? QString() : QString::fromStdString(destinations_.front().dotted);
        const QString where = resolved.isEmpty() || resolved == requested
                                  ? requested
                                  : QStringLiteral("%1 (%2)").arg(requested, resolved);
        summary = allSent ? QStringLiteral("%1 packets to %2 (ports %3)").arg(sent_).arg(where, portsText())
                          : QStringLiteral("%1 of %2 packets to %3").arg(sent_).arg(total).arg(where);
    }
    if (!errors_.isEmpty()) summary += QStringLiteral("; ") + errors_.join(QStringLiteral("; "));
    WakeResult result;
    result.sent = static_cast<int>(sent_);
    result.total = static_cast<int>(total);
    result.summary = summary;
    result.errors = errors_;
    conclude(std::move(result));
}

}  // namespace wakedeck
