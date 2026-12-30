#include "ComputerSetup.h"

#include <QHostAddress>
#include <QRegularExpression>
#include <QUrl>
#include <algorithm>
#include <set>

#include "Explain.h"

namespace wakedeck {
namespace {

bool sameText(const QString& a, const QString& b) {
    const QString left = a.trimmed();
    return !left.isEmpty() && left.compare(b.trimmed(), Qt::CaseInsensitive) == 0;
}

// Moonlight may have saved a MAC address of zeros, which means that it never learned it.
std::optional<MacAddress> knownMac(const std::optional<MacAddress>& mac) {
    return mac && *mac != MacAddress(MacAddress::Bytes{}) ? mac : std::nullopt;
}

quint16 usablePort(int port) {
    return port >= 1 && port <= 65535 ? static_cast<quint16>(port) : quint16{47989};
}

// Sunshine runs on Windows, Linux and macOS. An unknown system is offered too.
bool couldBePc(const TailscalePeer& peer) {
    static const QStringList others = {QStringLiteral("ios"), QStringLiteral("ipados"), QStringLiteral("tvos"),
                                       QStringLiteral("android"), QStringLiteral("watchos")};
    return !others.contains(peer.os.trimmed().toLower());
}

// Most gaming PCs run Windows, so those come first.
int systemRank(const TailscalePeer& peer) {
    const QString os = peer.os.trimmed().toLower();
    if (os == QLatin1String("windows")) return 0;
    return os == QLatin1String("macos") ? 2 : 1;
}

bool hasPeerName(const TailscalePeer& peer, const QString& name) {
    return sameText(name, peer.hostName) || sameText(name, peer.dnsName.section(QLatin1Char('.'), 0, 0));
}

// The Tailscale device that is this Moonlight computer: by one of its
// addresses, or by a name that only one possible PC has.
const TailscalePeer* peerOf(const MoonlightHost& host, const TailscaleStatus& status) {
    for (const QString& address : {host.manualAddress, host.localAddress, host.remoteAddress}) {
        if (address.trimmed().isEmpty()) continue;
        if (const TailscalePeer* peer = findTailscalePeer(status, address)) return peer;
    }
    const TailscalePeer* found = nullptr;
    for (const TailscalePeer& peer : status.peers) {
        if (!couldBePc(peer) || !hasPeerName(peer, host.name)) continue;
        if (found) return nullptr;
        found = &peer;
    }
    return found;
}

// Sunshine's port on the PC itself. The one saved with a public address may be
// a router's, so it counts only beside an address that is the PC's own.
quint16 portOnPc(const MoonlightHost& host) {
    const bool own = isHomeNetworkAddress(host.manualAddress) || looksLikeTailscale(host.manualAddress);
    return usablePort(own ? host.manualPort : host.localPort);
}

// A direct path between this Mac and the device shows its address on the home network.
QString homeAddressOf(const TailscalePeer& peer) {
    const QString address = peer.curAddr.section(QLatin1Char(':'), 0, 0);
    return isHomeNetworkAddress(address) ? address : QString();
}

void addTailscale(ComputerChoice& choice, const TailscalePeer& peer) {
    choice.inTailscale = true;
    choice.online = peer.onlineState();
    choice.address = preferredTailscaleHost(peer);
    if (choice.localAddress.isEmpty()) choice.localAddress = homeAddressOf(peer);
}

ComputerChoice fromMoonlight(const MoonlightHost& host) {
    ComputerChoice choice;
    choice.name = host.name;
    choice.address = host.preferredHost();
    choice.port = usablePort(host.preferredPort());
    choice.mac = knownMac(host.mac);
    choice.uuid = host.uuid;
    choice.inMoonlight = true;
    choice.paired = host.serverCertificateSaved;
    choice.apps = host.apps;
    for (const QString& address : {host.localAddress, host.manualAddress}) {
        if (choice.localAddress.isEmpty() && isHomeNetworkAddress(address)) choice.localAddress = address.trimmed();
    }
    return choice;
}

std::optional<WakeConfig> wakeFromAnswers(const SetupAnswers& answers, QString* error) {
    if (answers.wake == SetupAnswers::Wake::Command) return WakeConfig::command(answers.program.trimmed(), answers.arguments);
    if (!knownMac(answers.mac)) {
        *error = QStringLiteral("Enter the PC's network card address, for example 00:00:5E:00:53:2A.");
        return std::nullopt;
    }
    if (answers.wake == SetupAnswers::Wake::ThisNetwork) {
        return WakeConfig(*answers.mac, WakeTarget{}, WakeDestination::LocalNetworks);
    }
    if (!answers.homeDevice || answers.homeDevice->broadcastAddress.isEmpty()) {
        *error = QStringLiteral("Choose the device at home that passes the wake request on.");
        return std::nullopt;
    }
    WakeTarget target;
    target.destination = answers.homeDevice->broadcastAddress.toStdString();
    WakeConfig wake(*answers.mac, target, WakeDestination::Address);
    wake.homeDevice = answers.homeDevice->name;
    return wake;
}

}  // namespace

std::vector<ComputerChoice> computerChoices(const std::vector<MoonlightHost>& hosts, const TailscaleStatus& status) {
    std::vector<ComputerChoice> choices;
    std::set<const TailscalePeer*> used;
    for (const MoonlightHost& host : hosts) {
        ComputerChoice choice = fromMoonlight(host);
        if (const TailscalePeer* peer = peerOf(host, status)) {
            addTailscale(choice, *peer);
            choice.port = portOnPc(host);
            used.insert(peer);
        }
        choices.push_back(std::move(choice));
    }
    std::vector<const TailscalePeer*> others;
    for (const TailscalePeer& peer : status.peers) {
        if (couldBePc(peer) && used.count(&peer) == 0) others.push_back(&peer);
    }
    std::stable_sort(others.begin(), others.end(),
                     [](const TailscalePeer* a, const TailscalePeer* b) { return systemRank(*a) < systemRank(*b); });
    for (const TailscalePeer* peer : others) {
        ComputerChoice choice;
        choice.name = peer->displayName();
        addTailscale(choice, *peer);
        if (!choice.address.isEmpty()) choices.push_back(std::move(choice));
    }
    return choices;
}

QString describe(const ComputerChoice& choice) {
    QStringList parts;
    if (choice.inMoonlight) parts << QStringLiteral("Saved in Moonlight");
    if (choice.inTailscale) {
        const QString state = !choice.online   ? QStringLiteral("in Tailscale")
                              : *choice.online ? QStringLiteral("online in Tailscale")
                                               : QStringLiteral("offline in Tailscale");
        parts << (parts.isEmpty() ? state.left(1).toUpper() + state.mid(1) : state);
    }
    return parts.isEmpty() ? choice.address : parts.join(QStringLiteral(", "));
}

std::optional<ComputerChoice> choiceFromTypedAddress(const QString& text, QString* error) {
    ComputerChoice choice;
    choice.address = text.trimmed();
    const bool web = choice.address.contains(QStringLiteral("://"));
    if (web || choice.address.startsWith(QLatin1Char('['))) {
        const QUrl url(web ? choice.address : QStringLiteral("http://") + choice.address, QUrl::StrictMode);
        if (!url.isValid() || (url.scheme() != QLatin1String("http") && url.scheme() != QLatin1String("https")) ||
            !url.userInfo().isEmpty() || (!web && (!url.path().isEmpty() || url.hasQuery() || url.hasFragment() || url.port() == 0))) {
            *error = QStringLiteral("Enter the PC's name, address or Sunshine web address without a login.");
            return std::nullopt;
        }
        // Sunshine's web page and the service Moonlight checks use different ports.
        choice.address = url.host();
        if (!web && url.port() > 0) choice.port = static_cast<quint16>(url.port());
    } else if (choice.address.count(QLatin1Char(':')) == 1) {
        const auto colon = choice.address.indexOf(QLatin1Char(':'));
        bool ok = false;
        const int port = choice.address.mid(colon + 1).toInt(&ok);
        if (!ok || port < 1 || port > 65535) {
            *error = QStringLiteral("After the colon there must be a number from 1 to 65535, or leave it out.");
            return std::nullopt;
        }
        choice.port = static_cast<quint16>(port);
        choice.address.truncate(colon);
    }
    if (choice.address.contains(QLatin1Char(':'))) {
        QHostAddress ip;
        if (ip.setAddress(choice.address)) return choice;
        *error = QStringLiteral("Check the IPv6 address. To include a port, use brackets, for example [fd00::10]:47989.");
        return std::nullopt;
    }
    if (choice.address.isEmpty()) {
        *error = QStringLiteral("Enter the PC's name or address.");
        return std::nullopt;
    }
    static const QRegularExpression allowed(QStringLiteral("^[\\p{L}\\p{N}_][\\p{L}\\p{N}._-]*$"));
    if (!allowed.match(choice.address).hasMatch()) {
        *error = QStringLiteral("\"%1\" is not a name or address. Examples: 192.168.1.10 or gaming-pc.local.").arg(choice.address);
        return std::nullopt;
    }
    if (isHomeNetworkAddress(choice.address)) choice.localAddress = choice.address;
    return choice;
}

bool isHomeNetworkAddress(const QString& address) {
    const QString text = address.trimmed();
    QHostAddress parsed;
    // Four numbers only: QHostAddress also takes shortened forms such as "10.1".
    if (text.count(QLatin1Char('.')) != 3 || !parsed.setAddress(text)) return false;
    return parsed.isInSubnet(QHostAddress(QStringLiteral("10.0.0.0")), 8) ||
           parsed.isInSubnet(QHostAddress(QStringLiteral("172.16.0.0")), 12) ||
           parsed.isInSubnet(QHostAddress(QStringLiteral("192.168.0.0")), 16);
}

bool HomeDeviceOption::covers(const QString& localAddress) const {
    // The broadcast address has the same network bits as the route.
    return prefixLength > 0 && prefixLength <= 30 &&
           QHostAddress(localAddress).isInSubnet(QHostAddress(broadcastAddress), prefixLength);
}

int preferredHomeDevice(const std::vector<HomeDeviceOption>& devices, const QString& localAddress) {
    auto rank = [&localAddress](const HomeDeviceOption& device) {
        const int online = !device.online ? 1 : *device.online ? 2 : 0;
        return (device.covers(localAddress) ? 3 : 0) + online;
    };
    int best = -1;
    int score = -1;
    for (std::size_t i = 0; i < devices.size(); ++i) {
        const int candidate = rank(devices[i]);
        if (candidate > score) {
            score = candidate;
            best = static_cast<int>(i);
        }
    }
    return best;
}

QString describe(const HomeDeviceOption& device) {
    QString text = device.name;
    if (!device.type.isEmpty()) text += QStringLiteral(" (%1)").arg(device.type);
    if (device.online) text += *device.online ? QStringLiteral(", online") : QStringLiteral(", offline now");
    return text + QStringLiteral(", sends to %1").arg(device.broadcastAddress);
}

QString explainFirstCheck(const ProbeTarget& target, const ProbeResult& result, const TailscaleStatus& tailscale) {
    if (result.ready()) {
        const QString name = result.server ? result.server->hostname : QString();
        return name.isEmpty() ? QStringLiteral("The PC answered, and Sunshine is ready.")
                              : QStringLiteral("The PC answered as \"%1\", and Sunshine is ready.").arg(name);
    }
    if (looksLikeTailscale(target.host) && tailscale.available && !tailscale.running()) {
        return QStringLiteral("Tailscale is not connected on this Mac, and this PC is reached through it. Turn Tailscale on, then "
                              "check again.");
    }
    switch (result.status) {
    case ProbeStatus::Refused:
        return QStringLiteral("The PC seems to be on, but Sunshine is not answering. Start Sunshine on the PC, then check again.");
    case ProbeStatus::NotReady:
        return QStringLiteral("Something answered at this address, but not the way Sunshine does. Go back to the first step and "
                              "make sure that the address is the PC's.");
    case ProbeStatus::ResolveFailed:
        return QStringLiteral("This Mac does not know the name \"%1\". Go back to the first step and check the spelling, or use "
                              "the PC's address in numbers.").arg(target.host);
    default: break;
    }
    const TailscalePeer* peer = tailscale.running() ? findTailscalePeer(tailscale, target.host) : nullptr;
    if (peer && peer->onlineState() == false) {
        return QStringLiteral("No answer. Tailscale shows the PC offline, so it is probably asleep or switched off. That is fine: "
                              "you can test waking it below, or check again when it is on.");
    }
    return QStringLiteral("No answer. The PC may be asleep or switched off, or it cannot be reached from here. If it is on, make "
                          "sure that Sunshine is running, then check again.");
}

std::optional<Profile> profileFromAnswers(const SetupAnswers& answers, QString* error) {
    QString ignored;
    QString* reason = error ? error : &ignored;
    Profile profile;
    profile.name = answers.name.trimmed();
    if (profile.name.isEmpty()) {
        *reason = QStringLiteral("Give the computer a name.");
        return std::nullopt;
    }
    profile.check.host = answers.computer.address;
    profile.check.port = answers.computer.port;
    if (answers.wake != SetupAnswers::Wake::AlwaysOn) {
        profile.wake = wakeFromAnswers(answers, reason);
        if (!profile.wake) return std::nullopt;
    }
    profile.client.preset = ClientConfig::Preset::Moonlight;
    profile.client.appName = answers.app.trimmed();
    if (!profile.client.appName.isEmpty()) profile.client.launchMode = QStringLiteral("stream");
    // The rules of the profiles file: what is accepted here can always be saved.
    return profileFromJson(toJson(profile), reason);
}

}  // namespace wakedeck
