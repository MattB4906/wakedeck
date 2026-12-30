#include "HomeRoutes.h"

#include <algorithm>

namespace wakedeck {
namespace {

quint32 maskOf(int prefixLength) {
    return prefixLength <= 0 ? 0u : 0xFFFFFFFFu << (32 - prefixLength);
}

std::optional<QHostAddress> ipv4(const QString& text) {
    QHostAddress address;
    // QHostAddress also reads "10" and "192.168.1"; a destination like that is a name here.
    if (text.count(QLatin1Char('.')) != 3 || !address.setAddress(text) || address.protocol() != QAbstractSocket::IPv4Protocol) {
        return std::nullopt;
    }
    return address;
}

// Tailscale supplies "192.168.1.20:41641" or "[fd12::20]:41641".
// The checked address may also come straight from the profile without a port.
std::optional<QHostAddress> addressOf(const QString& textWithPort) {
    QString text = textWithPort.trimmed();
    if (text.startsWith(QLatin1Char('['))) {
        const auto end = text.indexOf(QLatin1Char(']'));
        if (end < 0) return std::nullopt;
        text = text.mid(1, end - 1);
    }
    if (text.count(QLatin1Char(':')) < 2) return ipv4(text.section(QLatin1Char(':'), 0, 0));
    const QHostAddress ip(text);
    if (ip.protocol() != QAbstractSocket::IPv6Protocol || ip.isLinkLocal()) return std::nullopt;
    return ip;
}

bool isPrivate(quint32 address, int prefixLength) {
    const auto inside = [address, prefixLength](quint32 network, int length) {
        return prefixLength >= length && (address & maskOf(length)) == network;
    };
    return inside(0x0A000000u, 8) || inside(0xAC100000u, 12) || inside(0xC0A80000u, 16);
}

bool usable(const HomeDevice& device) {
    return device.online.value_or(true) && !device.loginExpired;
}

HomeDevice deviceFrom(const TailscalePeer& peer, const QDateTime& now) {
    HomeDevice device;
    device.name = peer.displayName();
    device.kind = deviceKind(peer.os);
    device.host = preferredTailscaleHost(peer);
    device.online = peer.onlineState();
    device.lastSeen = peer.lastSeen;
    device.loginEnds = peer.keyExpiry;
    device.loginExpired = peer.expired.value_or(false) || (peer.keyExpiry.isValid() && peer.keyExpiry <= now);
    device.directAddress = peer.curAddr;
    // The routes in use, and the ones Tailscale would send there: an offline
    // device may no longer have the first.
    for (const QString& route : peer.primaryRoutes + peer.allowedIps) {
        const auto network = parseHomeNetwork(route);
        if (!network) continue;
        const bool known = std::any_of(device.networks.begin(), device.networks.end(),
                                       [&network](const HomeNetwork& n) { return n.text() == network->text(); });
        if (!known) device.networks.push_back(*network);
    }
    return device;
}

const HomeNetwork* networkWith(const HomeDevice& device, const QHostAddress& ip) {
    const HomeNetwork* best = nullptr;
    for (const HomeNetwork& network : device.networks) {
        if (network.contains(ip) && (!best || network.prefixLength > best->prefixLength)) best = &network;
    }
    return best;
}

bool localOnly(const WakeConfig& route) {
    return route.method == WakeMethod::MagicPacket && route.destinationMode == WakeDestination::LocalNetworks;
}

}  // namespace

bool HomeNetwork::contains(const QHostAddress& ip) const {
    if (ip.protocol() != QAbstractSocket::IPv4Protocol) return false;
    return (ip.toIPv4Address() & maskOf(prefixLength)) == address.toIPv4Address();
}

QString HomeNetwork::text() const {
    return QStringLiteral("%1/%2").arg(address.toString()).arg(prefixLength);
}

QString HomeNetwork::broadcast() const {
    return QHostAddress(address.toIPv4Address() | ~maskOf(prefixLength)).toString();
}

std::optional<HomeNetwork> parseHomeNetwork(const QString& route) {
    const QStringList parts = route.trimmed().split(QLatin1Char('/'));
    if (parts.size() != 2) return std::nullopt;
    const auto address = ipv4(parts.at(0));
    bool ok = false;
    const int length = parts.at(1).toInt(&ok);
    // Beyond /30 a network has no broadcast address of its own.
    if (!address || !ok || length < 1 || length > 30 || !isPrivate(address->toIPv4Address(), length)) return std::nullopt;
    return HomeNetwork{QHostAddress(address->toIPv4Address() & maskOf(length)), length};
}

QString deviceKind(const QString& os) {
    const QString known = os.trimmed().toLower();
    if (known == QLatin1String("tvos")) return QStringLiteral("Apple TV");
    if (known == QLatin1String("macos")) return QStringLiteral("Mac");
    if (known == QLatin1String("ios")) return QStringLiteral("iPhone or iPad");
    if (known == QLatin1String("windows")) return QStringLiteral("Windows PC");
    if (known == QLatin1String("linux")) return QStringLiteral("Linux device");
    if (known == QLatin1String("android")) return QStringLiteral("Android device");
    if (known.endsWith(QLatin1String("bsd"))) return QStringLiteral("BSD device");
    return QStringLiteral("device");
}

std::vector<HomeDevice> homeDevices(const TailscaleStatus& status, const QDateTime& now) {
    std::vector<HomeDevice> devices;
    for (const TailscalePeer& peer : status.peers) {
        HomeDevice device = deviceFrom(peer, now);
        if (!device.networks.empty()) devices.push_back(std::move(device));
    }
    return devices;
}

std::vector<HomeDevice> devicesCovering(const std::vector<HomeDevice>& devices, const QString& destination) {
    const auto ip = ipv4(destination.trimmed());
    if (!ip) return {};
    std::vector<HomeDevice> covering;
    for (const HomeDevice& device : devices) {
        if (networkWith(device, *ip)) covering.push_back(device);
    }
    std::stable_sort(covering.begin(), covering.end(), [&ip](const HomeDevice& a, const HomeDevice& b) {
        const int exactA = networkWith(a, *ip)->prefixLength;
        const int exactB = networkWith(b, *ip)->prefixLength;
        return exactA != exactB ? exactA > exactB : usable(a) && !usable(b);
    });
    return covering;
}

QString homeDeviceProblem(const HomeDevice& device, const QDateTime& now) {
    // An expired login also takes the device offline; it is the cause, so it goes first.
    if (device.loginExpired) return QStringLiteral("with an expired login");
    if (device.online.value_or(true)) return {};
    if (!device.lastSeen.isValid()) return QStringLiteral("offline");
    return QStringLiteral("offline, last seen %1").arg(formatAgo(std::max<qint64>(0, device.lastSeen.secsTo(now))));
}

std::optional<HomeRoute> homeRouteOf(const TailscaleStatus& status, const WakeConfig& wake, const QDateTime& now) {
    if (!status.running()) return std::nullopt;
    const auto backup = wake.backupConfig();
    // Naming a home device does not make a local broadcast depend on it.
    if (localOnly(wake) && (!backup || localOnly(*backup))) return std::nullopt;
    const auto devices = homeDevices(status, now);
    const auto routeFor = [&devices](const WakeConfig& route) -> std::optional<HomeRoute> {
        if (route.method != WakeMethod::MagicPacket || localOnly(route)) return std::nullopt;
        const QString destination = QString::fromStdString(route.target.destination).trimmed();
        const auto covering = devicesCovering(devices, destination);
        if (covering.empty()) return std::nullopt;
        return HomeRoute{covering.front(), *networkWith(covering.front(), *ipv4(destination)), destination};
    };
    if (const auto main = routeFor(wake)) return main;
    if (backup) {
        if (const auto second = routeFor(*backup)) return second;
    }
    if (const TailscalePeer* named = findTailscalePeer(status, wake.homeDevice)) {
        return HomeRoute{deviceFrom(*named, now), std::nullopt, QString()};
    }
    return std::nullopt;
}

QString describeHomeProblem(const HomeRoute& route, const QDateTime& now) {
    const QString problem = homeDeviceProblem(route.device, now);
    if (problem.isEmpty()) return {};
    const QString role = route.network
                             ? QStringLiteral("which passes the wake request on to your home network (%1)").arg(route.network->text())
                             : QStringLiteral("your home device");
    return QStringLiteral("Tailscale shows %1 (%2), %3, %4. The wake request may not arrive")
        .arg(route.device.name, route.device.kind, role, problem);
}

std::optional<NetworkClash> findNetworkClash(const HomeNetwork& home, const std::vector<InterfaceDescription>& interfaces,
                                             const QStringList& seenAt) {
    std::optional<NetworkClash> found;
    for (const InterfaceDescription& interface : interfaces) {
        if (!interface.isUp || !interface.isRunning || interface.isLoopback || interface.isPointToPoint) continue;
        for (const InterfaceDescription::Entry& entry : interface.entries) {
            if (entry.ip.protocol() != QAbstractSocket::IPv4Protocol || entry.prefixLength < 1 || entry.prefixLength > 32) continue;
            NetworkClash clash;
            clash.interfaceName = interface.name;
            clash.local = HomeNetwork{QHostAddress(entry.ip.toIPv4Address() & maskOf(entry.prefixLength)), entry.prefixLength};
            if (!clash.local.contains(home.address) && !home.contains(clash.local.address)) continue;
            clash.sentHere = clash.local.prefixLength >= home.prefixLength;
            clash.atHome = std::any_of(seenAt.begin(), seenAt.end(), [&clash, &interface](const QString& text) {
                const auto address = addressOf(text);
                if (!address) return false;
                if (address->protocol() == QAbstractSocket::IPv4Protocol) return clash.local.contains(*address);
                // A direct IPv6 path only counts on the same interface as the
                // overlapping IPv4 network. A link-local prefix proves nothing.
                return std::any_of(interface.entries.begin(), interface.entries.end(), [&address](const auto& other) {
                    return other.ip.protocol() == QAbstractSocket::IPv6Protocol && other.prefixLength > 0 &&
                           other.prefixLength <= 128 && address->isInSubnet(other.ip, other.prefixLength);
                });
            });
            if (clash.atHome) return clash;  // on Wi-Fi and cable at once, one fact is enough
            if (!found || (clash.sentHere && !found->sentHere)) found = clash;
        }
    }
    return found;
}

QString describeClash(const NetworkClash& clash) {
    if (clash.atHome) return {};
    return QStringLiteral("This Mac's network (%1, %2) may be your home network or another one that uses the same addresses. "
                          "If you are away from home, the wake request stays in the network you are on now")
        .arg(clash.interfaceName, clash.local.text());
}

}  // namespace wakedeck
