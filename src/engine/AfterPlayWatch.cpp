#include "AfterPlayWatch.h"

#include "Explain.h"

#include <utility>

namespace wakedeck {
namespace {

bool isWorking(const InterfaceDescription& interface) {
    return interface.isUp && interface.isRunning && !interface.isLoopback && !interface.entries.empty();
}

bool isNetwork(const InterfaceDescription& interface) {
    // These can stay up without a working link to the outside world.
    return isWorking(interface) && !interface.isPointToPoint && !interface.name.startsWith(QLatin1String("bridge")) &&
           !interface.name.startsWith(QLatin1String("vmnet")) && !interface.name.startsWith(QLatin1String("vmenet"));
}

bool usable(const QHostAddress& ip) {
    return ip.protocol() == QAbstractSocket::IPv4Protocol && !ip.isInSubnet(QHostAddress(QStringLiteral("169.254.0.0")), 16);
}

// A private PC away from the local network may be reached through a subnet
// router even though the saved check address is not a Tailscale address.
bool privateAndRemote(const QString& host, const std::vector<InterfaceDescription>& networks) {
    const QHostAddress address(host);
    if (!address.isInSubnet(QHostAddress(QStringLiteral("10.0.0.0")), 8) &&
        !address.isInSubnet(QHostAddress(QStringLiteral("172.16.0.0")), 12) &&
        !address.isInSubnet(QHostAddress(QStringLiteral("192.168.0.0")), 16)) return false;
    for (const auto& network : networks) {
        if (!isNetwork(network)) continue;
        for (const auto& entry : network.entries) {
            if (entry.prefixLength > 0 && address.isInSubnet(entry.ip, entry.prefixLength)) return false;
        }
    }
    return true;
}

bool sameConnection(const std::vector<InterfaceDescription>& before, const std::vector<InterfaceDescription>& now) {
    for (const auto& old : before) {
        if (!isNetwork(old)) continue;
        for (const auto& current : now) {
            if (!isNetwork(current) || old.name != current.name) continue;
            for (const auto& entry : old.entries) {
                if (!usable(entry.ip)) continue;
                for (const auto& candidate : current.entries) {
                    if (candidate.ip == entry.ip && candidate.prefixLength == entry.prefixLength) return true;
                }
            }
        }
    }
    return false;
}

}  // namespace

bool macHasNetwork(const std::vector<InterfaceDescription>& interfaces) {
    return sameConnection(interfaces, interfaces);
}

bool macHasTailscaleTunnel(const std::vector<InterfaceDescription>& interfaces) {
    const QHostAddress tailscale(QStringLiteral("100.64.0.0"));
    for (const auto& network : interfaces) {
        if (!isWorking(network) || !network.isPointToPoint) continue;
        for (const auto& entry : network.entries) {
            if (entry.ip.isInSubnet(tailscale, 10)) return true;
        }
    }
    return false;
}

AfterPlayWatch::AfterPlayWatch(AfterPlayConfig config, ProbeFactory probe, TailscaleReaderFactory tailscale,
                               std::vector<InterfaceDescription> whenReady, QString homeDevice,
                               InterfacesReader interfaces, QObject* parent)
    : QObject(parent), config_(std::move(config)), tailscale_(std::move(tailscale)), interfaces_(std::move(interfaces)),
      whenReady_(std::move(whenReady)), homeDevice_(std::move(homeDevice)) {
    check_ = new AfterPlayCheck(
        config_, std::move(probe), [this] { return sameConnection(whenReady_, interfaces_()); }, {}, this);
    connect(check_, &AfterPlayCheck::finished, this, &AfterPlayWatch::onChecked);
}

void AfterPlayWatch::start() {
    check_->start();
}

void AfterPlayWatch::onChecked(AfterPlayResult result, const QString& text) {
    // Only silence can come from Tailscale being off on this Mac.
    if (result != AfterPlayResult::AsleepProbably ||
        (homeDevice_.isEmpty() && !looksLikeTailscale(config_.target.host) && !privateAndRemote(config_.target.host, whenReady_))) {
        emit finished(result, text);
        return;
    }
    TailscaleReader* reader = tailscale_ ? tailscale_(this) : nullptr;
    if (!reader) {
        onTailscaleRead({}, text);
        return;
    }
    connect(reader, &TailscaleReader::finished, this, [this, reader, text](const TailscaleStatus& status) {
        reader->deleteLater();
        onTailscaleRead(status, text);
    });
    reader->start();
}

void AfterPlayWatch::onTailscaleRead(const TailscaleStatus& status, const QString& text) {
    const auto now = interfaces_();
    const auto offline = [](const TailscalePeer& peer) {
        return !peer.onlineState().value_or(true) || peer.expired.value_or(false);
    };
    const bool connected = status.available ? status.running() && (!status.self || !offline(*status.self))
                                            : macHasTailscaleTunnel(now);
    const auto* router = homeDevice_.isEmpty() ? nullptr : findTailscalePeer(status, homeDevice_);
    const bool lostRouter = status.available && !homeDevice_.isEmpty() && !router &&
                            privateAndRemote(config_.target.host, whenReady_);
    if (connected && !lostRouter && (!router || !offline(*router)) && sameConnection(whenReady_, now)) {
        emit finished(AfterPlayResult::AsleepProbably, text);
    } else {
        emit finished(AfterPlayResult::CannotTell, describeAfterPlay(AfterPlayResult::CannotTell, config_.target.kind));
    }
}

}  // namespace wakedeck
