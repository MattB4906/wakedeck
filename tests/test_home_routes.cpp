// Qt Test suite for HomeRoutes: which devices forward to the home network, what
// is said about them, and what a run tells the user before its wake request.
// Everything is invented: no Tailscale, no interfaces of this Mac, no packets.
#include <QtTest>

#include <algorithm>
#include <memory>
#include <optional>
#include <vector>

#include "engine/HomeRoutes.h"
#include "engine/Session.h"

using namespace wakedeck;

namespace {

const QDateTime kNow(QDate(2030, 1, 10), QTime(12, 0), QTimeZone::utc());

TailscalePeer peer(const QString& name, const QString& os, const QStringList& routes, bool online = true) {
    TailscalePeer p;
    p.hostName = name;
    p.dnsName = name + QStringLiteral(".example-tailnet.ts.net.");
    p.os = os;
    p.primaryRoutes = routes;
    p.allowedIps = QStringList{QStringLiteral("100.64.0.20/32"), QStringLiteral("fd7a:115c:a1e0::20/128")} + routes;
    p.online = online;
    return p;
}

TailscalePeer appleTv(bool online = true) {
    return peer(QStringLiteral("apple-tv"), QStringLiteral("tvOS"), {QStringLiteral("192.168.1.0/24")}, online);
}

TailscaleStatus statusWith(std::vector<TailscalePeer> peers) {
    TailscaleStatus status;
    status.available = true;
    status.backendState = QStringLiteral("Running");
    TailscalePeer pc = peer(QStringLiteral("living-room-pc"), QStringLiteral("windows"), {}, false);
    pc.addresses = {QStringLiteral("100.64.0.10")};
    status.peers.push_back(pc);
    for (TailscalePeer& p : peers) status.peers.push_back(std::move(p));
    return status;
}

InterfaceDescription interface(const QString& name, const QString& ip, int prefixLength) {
    InterfaceDescription d;
    d.name = name;
    d.isUp = d.isRunning = d.canBroadcast = true;
    d.entries.push_back({QHostAddress(ip), QHostAddress(), prefixLength});
    return d;
}

WakeConfig packetTo(const char* destination) {
    WakeTarget target;
    target.destination = destination;
    return WakeConfig{*MacAddress::parse("00:00:5E:00:53:2A"), target};
}

HomeNetwork homeNetwork(const char* route = "192.168.1.0/24") { return *parseHomeNetwork(QLatin1String(route)); }

// ---- A run with fakes ----

class FakeReader final : public TailscaleReader {
public:
    FakeReader(TailscaleStatus status, QObject* parent) : TailscaleReader(parent), status_(std::move(status)) {}
    void start() override {
        QTimer::singleShot(0, this, [this] { emit finished(status_); });
    }

private:
    TailscaleStatus status_;
};

class FakeProbe final : public Probe {
public:
    FakeProbe(ProbeStatus status, QObject* parent) : Probe(parent), status_(status) {}
    void start() override {
        QTimer::singleShot(0, this, [this] {
            ProbeResult result;
            result.status = status_;
            result.detail = statusName(status_);
            emit finished(result);
        });
    }

private:
    ProbeStatus status_;
};

class FakeWaker final : public Waker {
public:
    explicit FakeWaker(QObject* parent) : Waker(parent) {}
    void start() override {
        QTimer::singleShot(0, this, [this] { conclude(WakeResult{10, 10, QStringLiteral("10 packets"), {}, 0, 0}); });
    }
};

class FakePinger final : public TailscalePinger {
public:
    FakePinger(TailscalePingResult result, QObject* parent) : TailscalePinger(parent), result_(std::move(result)) {}
    void start() override {
        QTimer::singleShot(0, this, [this] { emit finished(result_); });
    }

private:
    TailscalePingResult result_;
};

struct World {
    TailscaleStatus status;
    std::vector<InterfaceDescription> interfaces{interface(QStringLiteral("en0"), QStringLiteral("10.20.0.7"), 24)};
    TailscalePingResult ping;
    bool readyAtOnce = false;
    ProbeStatus initialStatus = ProbeStatus::TimedOut;
    QString checkHost = QStringLiteral("100.64.0.10");

    QStringList pinged;
    int reads = 0;
    std::vector<std::string> destinations;  // where each wake request was sent
};

struct Told {
    std::vector<TimelineEvent> events;
    std::optional<Outcome> outcome;
    int countOf(EventType type) const {
        return static_cast<int>(std::count_if(events.begin(), events.end(), [type](const TimelineEvent& e) { return e.type == type; }));
    }
    int indexOf(EventType type) const {
        const auto it = std::find_if(events.begin(), events.end(), [type](const TimelineEvent& e) { return e.type == type; });
        return it == events.end() ? -1 : static_cast<int>(it - events.begin());
    }
    QString textOf(EventType type) const {
        const int i = indexOf(type);
        return i < 0 ? QString() : events[static_cast<std::size_t>(i)].text;
    }
};

Told runIn(World& world, const WakeConfig& wake) {
    SessionConfig config;
    config.check.host = world.checkHost;
    config.wake = wake;
    config.pollIntervalMs = 30;
    config.overallTimeoutMs = 5000;
    int probes = 0;
    SessionFactories factories;
    factories.probe = [&](const ProbeTarget&, QObject* parent) -> Probe* {
        return new FakeProbe(world.readyAtOnce || ++probes > 3 ? ProbeStatus::Ready : world.initialStatus, parent);
    };
    factories.waker = [&](const WakeConfig& sent, QObject* parent) -> Waker* {
        world.destinations.push_back(sent.target.destination);
        return new FakeWaker(parent);
    };
    factories.tailscale = [&](QObject* parent) -> TailscaleReader* {
        ++world.reads;
        return new FakeReader(world.status, parent);
    };
    factories.tailscalePinger = [&](const TailscalePingRequest& request, QObject* parent) -> TailscalePinger* {
        world.pinged << request.host;
        return new FakePinger(world.ping, parent);
    };
    factories.interfaces = [&] { return world.interfaces; };
    Session session(config, factories);
    Told told;
    QObject::connect(&session, &Session::timelineEvent, [&told](const TimelineEvent& e) { told.events.push_back(e); });
    QObject::connect(&session, &Session::finished, [&told](Outcome o, const QString&) { told.outcome = o; });
    session.start();
    [[maybe_unused]] const bool ended = QTest::qWaitFor([&told] { return told.outcome.has_value(); }, 5000);
    return told;
}

}  // namespace

class HomeRoutesTest : public QObject {
    Q_OBJECT

private slots:
    void networks_data() {
        QTest::addColumn<QString>("route");
        QTest::addColumn<QString>("text");
        QTest::addColumn<QString>("broadcast");
        QTest::newRow("usual") << "192.168.1.0/24" << "192.168.1.0/24" << "192.168.1.255";
        QTest::newRow("host bits set") << " 192.168.1.7/24 " << "192.168.1.0/24" << "192.168.1.255";
        QTest::newRow("small") << "10.0.0.64/26" << "10.0.0.64/26" << "10.0.0.127";
        QTest::newRow("large") << "172.16.0.0/12" << "172.16.0.0/12" << "172.31.255.255";
        QTest::newRow("one device") << "192.168.1.7/32" << "" << "";
        QTest::newRow("no broadcast") << "192.168.1.6/31" << "" << "";
        QTest::newRow("wider than private") << "192.0.0.0/8" << "" << "";
        QTest::newRow("public") << "203.0.113.0/24" << "" << "";
        QTest::newRow("Tailscale's own") << "100.64.0.0/10" << "" << "";
        QTest::newRow("exit node") << "0.0.0.0/0" << "" << "";
        QTest::newRow("IPv6") << "fd00:1::/64" << "" << "";
        QTest::newRow("no length") << "192.168.1.0" << "" << "";
        QTest::newRow("short address") << "10/8" << "" << "";
        QTest::newRow("nonsense") << "a/b" << "" << "";
    }

    void networks() {
        QFETCH(QString, route);
        QFETCH(QString, text);
        QFETCH(QString, broadcast);
        const auto network = parseHomeNetwork(route);
        QCOMPARE(network.has_value(), !text.isEmpty());
        if (!network) return;
        QCOMPARE(network->text(), text);
        QCOMPARE(network->broadcast(), broadcast);
    }

    void devicesThatForward() {
        TailscalePeer tv = appleTv();
        tv.keyExpiry = kNow.addDays(30);
        tv.curAddr = QStringLiteral("192.168.1.20:41641");
        // Offline, so without a primary route, but Tailscale still knows it.
        TailscalePeer box = peer(QStringLiteral("small-box"), QStringLiteral("linux"), {QStringLiteral("10.0.0.0/24")}, false);
        box.primaryRoutes.clear();
        box.lastSeen = kNow.addSecs(-3 * 3600);
        const TailscalePeer exitNode = peer(QStringLiteral("exit"), QStringLiteral("linux"), {QStringLiteral("0.0.0.0/0"), QStringLiteral("::/0")});
        const std::vector<HomeDevice> devices = homeDevices(statusWith({tv, box, exitNode}), kNow);
        QCOMPARE(devices.size(), std::size_t(2));
        QCOMPARE(devices[0].name, QStringLiteral("apple-tv"));
        QCOMPARE(devices[0].kind, QStringLiteral("Apple TV"));
        QCOMPARE(devices[0].networks.size(), std::size_t(1));  // named twice by Tailscale
        QCOMPARE(devices[0].networks[0].broadcast(), QStringLiteral("192.168.1.255"));
        QCOMPARE(devices[0].loginEnds, kNow.addDays(30));
        QVERIFY(!devices[0].loginExpired);
        QCOMPARE(homeDeviceProblem(devices[0], kNow), QString());
        QCOMPARE(devices[1].kind, QStringLiteral("Linux device"));
        QCOMPARE(devices[1].online, std::optional<bool>(false));
        QCOMPARE(homeDeviceProblem(devices[1], kNow), QStringLiteral("offline, last seen 3 h ago"));
    }

    void kinds() {
        QCOMPARE(deviceKind(QStringLiteral("tvOS")), QStringLiteral("Apple TV"));
        QCOMPARE(deviceKind(QStringLiteral("macOS")), QStringLiteral("Mac"));
        QCOMPARE(deviceKind(QStringLiteral("windows")), QStringLiteral("Windows PC"));
        QCOMPARE(deviceKind(QStringLiteral("freebsd")), QStringLiteral("BSD device"));
        QCOMPARE(deviceKind(QString()), QStringLiteral("device"));
    }

    void loginProblems() {
        HomeDevice device;
        device.online = false;
        QCOMPARE(homeDeviceProblem(device, kNow), QStringLiteral("offline"));
        device.online.reset();  // Tailscale did not say: no problem to report
        QCOMPARE(homeDeviceProblem(device, kNow), QString());
        TailscalePeer tv = appleTv(false);
        tv.keyExpiry = kNow.addSecs(-60);
        QCOMPARE(homeDeviceProblem(homeDevices(statusWith({tv}), kNow).at(0), kNow), QStringLiteral("with an expired login"));
        tv.keyExpiry = QDateTime();
        tv.expired = true;
        QVERIFY(homeDevices(statusWith({tv}), kNow).at(0).loginExpired);
    }

    void covering() {
        const TailscalePeer wide = peer(QStringLiteral("router"), QStringLiteral("linux"), {QStringLiteral("192.168.0.0/16")});
        const TailscalePeer off = peer(QStringLiteral("old-tv"), QStringLiteral("tvOS"), {QStringLiteral("192.168.1.0/24")}, false);
        const std::vector<HomeDevice> devices = homeDevices(statusWith({wide, off, appleTv()}), kNow);
        const std::vector<HomeDevice> covering = devicesCovering(devices, QStringLiteral("192.168.1.255"));
        QCOMPARE(covering.size(), std::size_t(3));
        QCOMPARE(covering[0].name, QStringLiteral("apple-tv"));  // exact, and it works
        QCOMPARE(covering[1].name, QStringLiteral("old-tv"));
        QCOMPARE(covering[2].name, QStringLiteral("router"));
        QVERIFY(devicesCovering(devices, QStringLiteral("10.0.0.255")).empty());
        QVERIFY(devicesCovering(devices, QStringLiteral("home.example.net")).empty());
        QVERIFY(devicesCovering(devices, QString()).empty());
    }

    void routeOfAWake() {
        const TailscaleStatus status = statusWith({appleTv()});
        const auto route = homeRouteOf(status, packetTo("192.168.1.255"), kNow);
        QVERIFY(route && route->network);
        QCOMPARE(route->device.name, QStringLiteral("apple-tv"));
        QCOMPARE(route->destination, QStringLiteral("192.168.1.255"));
        QVERIFY(!homeRouteOf(status, packetTo("203.0.113.9"), kNow));

        WakeConfig local = packetTo("");
        local.destinationMode = WakeDestination::LocalNetworks;
        QVERIFY(!homeRouteOf(status, local, kNow));

        // A command goes its own way, but its packet backup and the named device count.
        WakeConfig command = WakeConfig::command(QStringLiteral("/usr/bin/true"), {});
        QVERIFY(!homeRouteOf(status, command, kNow));
        command.homeDevice = QStringLiteral("Apple-TV");
        const auto named = homeRouteOf(status, command, kNow);
        QVERIFY(named && !named->network);
        command.homeDevice.clear();
        command.mac = *MacAddress::parse("00:00:5E:00:53:2A");
        command.backup = WakeRoute{};
        command.backup->target.destination = "192.168.1.255";
        QVERIFY(homeRouteOf(status, command, kNow).has_value());

        TailscaleStatus stopped = status;
        stopped.backendState = QStringLiteral("Stopped");
        QVERIFY(!homeRouteOf(stopped, packetTo("192.168.1.255"), kNow));
    }

    void clashes() {
        const HomeNetwork home = homeNetwork();
        const auto on = [](const char* ip, int length) {
            return std::vector<InterfaceDescription>{interface(QStringLiteral("en0"), QLatin1String(ip), length)};
        };
        QVERIFY(!findNetworkClash(home, on("10.20.0.7", 24), {}));
        const auto open = findNetworkClash(home, on("192.168.1.50", 24), {});
        QVERIFY(open && open->sentHere && !open->atHome);
        QCOMPARE(open->interfaceName, QStringLiteral("en0"));
        const QString text = describeClash(*open);
        QVERIFY2(text.contains(QStringLiteral("may be your home network or another one that uses the same addresses")), qPrintable(text));

        const auto atHome = findNetworkClash(home, on("192.168.1.50", 24), {QStringLiteral("192.168.1.20:41641")});
        QVERIFY(atHome && atHome->atHome);
        QCOMPARE(describeClash(*atHome), QString());
        // Reached over the internet or a relay, or not at all: no fact.
        for (const QString& seen : {QStringLiteral("203.0.113.5:41641"), QString(), QStringLiteral("[2001:db8::1]:41641")}) {
            const auto away = findNetworkClash(home, on("192.168.1.50", 24), {seen});
            QVERIFY(away && !away->atHome);
        }
        // A wider network of this Mac loses against the more exact forwarded one.
        const auto wider = findNetworkClash(home, on("192.168.3.4", 16), {});
        QVERIFY(wider && !wider->sentHere);

        std::vector<InterfaceDescription> tunnel = on("192.168.1.50", 24);
        tunnel[0].isPointToPoint = true;
        QVERIFY(!findNetworkClash(home, tunnel, {}));
        std::vector<InterfaceDescription> down = on("192.168.1.50", 24);
        down[0].isRunning = false;
        QVERIFY(!findNetworkClash(home, down, {}));
        QVERIFY(!findNetworkClash(home, on("192.168.1.50", -1), {}));  // size unknown
    }

    // ---- What a run says ----

    void awayWithAnAppleTvThatWorks() {
        // The layout this must never disturb: an Apple TV forwards 192.168.1.0/24 and
        // the packets for 192.168.1.255 go out by the Mac's normal routing.
        World world;
        world.status = statusWith({appleTv()});
        const Told told = runIn(world, packetTo("192.168.1.255"));
        QCOMPARE(told.outcome, std::optional<Outcome>(Outcome::ReadyAfterWake));
        QCOMPARE(world.destinations, std::vector<std::string>{"192.168.1.255"});
        QCOMPARE(told.countOf(EventType::HomeDeviceProblem), 0);
        QCOMPARE(told.countOf(EventType::NetworkClash), 0);
        QCOMPARE(world.pinged, QStringList{world.checkHost});  // only the PC path measurement after readiness
    }

    void anOfflineHomeDeviceIsToldOnceAndTheRunGoesOn() {
        World world;
        world.status = statusWith({appleTv(false)});
        const Told told = runIn(world, packetTo("192.168.1.255"));
        QCOMPARE(told.outcome, std::optional<Outcome>(Outcome::ReadyAfterWake));
        QCOMPARE(world.destinations.size(), std::size_t(1));
        QCOMPARE(told.countOf(EventType::HomeDeviceProblem), 1);
        QVERIFY(told.indexOf(EventType::HomeDeviceProblem) < told.indexOf(EventType::WakeSent));
        QCOMPARE(told.textOf(EventType::HomeDeviceProblem),
                 QStringLiteral("Tailscale shows apple-tv (Apple TV), which passes the wake request on to your home network "
                                "(192.168.1.0/24), offline. The wake request may not arrive; sending it anyway"));
    }

    void nothingIsToldWhenNoWakeIsNeeded() {
        World world;
        world.status = statusWith({appleTv(false)});
        world.readyAtOnce = true;
        const Told told = runIn(world, packetTo("192.168.1.255"));
        QCOMPARE(told.outcome, std::optional<Outcome>(Outcome::ReadyWithoutWake));
        QCOMPARE(told.countOf(EventType::HomeDeviceProblem), 0);
    }

    void atHomeNothingIsWrong() {
        // Known from the status, or found out by reaching the device.
        for (const bool alreadyKnown : {true, false}) {
            World world;
            TailscalePeer tv = appleTv();
            if (alreadyKnown) tv.curAddr = QStringLiteral("192.168.1.20:41641");
            world.status = statusWith({tv});
            world.interfaces = {interface(QStringLiteral("en0"), QStringLiteral("192.168.1.50"), 24)};
            world.ping.pongs = {{TailscalePath::Derp, QStringLiteral("fra"), 40},
                                {TailscalePath::Direct, QStringLiteral("192.168.1.20:41641"), 3}};
            const Told told = runIn(world, packetTo("192.168.1.255"));
            QCOMPARE(told.outcome, std::optional<Outcome>(Outcome::ReadyAfterWake));
            QCOMPARE(told.countOf(EventType::NetworkClash), 0);
            QCOMPARE(told.countOf(EventType::HomeDeviceProblem), 0);
            QCOMPARE(world.pinged.size(), alreadyKnown ? 1 : 2);
            QCOMPARE(world.pinged.last(), world.checkHost);
        }
    }

    void backupHomeDeviceIsCheckedEvenWithLocalOrUncoveredPrimary() {
        for (const WakeDestination mode : {WakeDestination::Address, WakeDestination::LocalNetworks}) {
            World world;
            world.status = statusWith({appleTv(false)});
            WakeConfig wake = packetTo(mode == WakeDestination::Address ? "10.0.0.255" : "");
            wake.destinationMode = mode;
            wake.backup = WakeRoute{};
            wake.backup->target.destination = "192.168.1.255";
            const Told told = runIn(world, wake);
            QCOMPARE(told.countOf(EventType::HomeDeviceProblem), 1);
            QVERIFY(told.textOf(EventType::HomeDeviceProblem).contains(QStringLiteral("apple-tv")));
        }
    }

    void aLocalOnlyWakeDoesNotDependOnANamedHomeDevice() {
        World world;
        world.status = statusWith({appleTv(false)});
        WakeConfig local = packetTo("");
        local.destinationMode = WakeDestination::LocalNetworks;
        local.homeDevice = QStringLiteral("apple-tv");
        const Told told = runIn(world, local);
        QCOMPARE(told.countOf(EventType::HomeDeviceProblem), 0);
        QVERIFY(!homeRouteOf(world.status, local));
    }

    void aDirectIPv6AddressOnTheSameInterfaceShowsWeAreAtHome() {
        World world;
        world.status = statusWith({appleTv()});
        world.interfaces = {interface(QStringLiteral("en0"), QStringLiteral("192.168.1.50"), 24)};
        world.interfaces.front().entries.push_back({QHostAddress(QStringLiteral("fd12:3456::1")), {}, 64});
        world.ping.pongs = {{TailscalePath::Direct, QStringLiteral("[fd12:3456::20]:41641"), 2}};
        QCOMPARE(runIn(world, packetTo("192.168.1.255")).countOf(EventType::NetworkClash), 0);
        world.ping.pongs = {{TailscalePath::Direct, QStringLiteral("[fd12:7777::20]:41641"), 2}};
        QCOMPARE(runIn(world, packetTo("192.168.1.255")).countOf(EventType::NetworkClash), 1);
    }

    void aReplyFromTheLocalCheckAddressCountsButSilenceDoesNot() {
        World world;
        world.status = statusWith({appleTv()});
        world.checkHost = QStringLiteral("192.168.1.10");
        world.interfaces = {interface(QStringLiteral("en0"), QStringLiteral("192.168.1.50"), 24)};
        WakeConfig wake = packetTo("192.168.1.255");
        wake.homeDevice = QStringLiteral("apple-tv");
        world.initialStatus = ProbeStatus::Refused;
        QCOMPARE(runIn(world, wake).countOf(EventType::NetworkClash), 0);
        QVERIFY(world.pinged.isEmpty());
        world.initialStatus = ProbeStatus::TimedOut;
        QCOMPARE(runIn(world, wake).countOf(EventType::NetworkClash), 1);
    }

    void anotherNetworkWithTheSameAddresses() {
        World world;
        world.status = statusWith({appleTv()});
        world.interfaces = {interface(QStringLiteral("en0"), QStringLiteral("192.168.1.50"), 24)};
        world.ping.pongs = {{TailscalePath::Direct, QStringLiteral("203.0.113.5:41641"), 30}};
        const Told told = runIn(world, packetTo("192.168.1.255"));
        QCOMPARE(told.outcome, std::optional<Outcome>(Outcome::ReadyAfterWake));
        QCOMPARE(told.countOf(EventType::NetworkClash), 1);
        QCOMPARE(world.pinged, (QStringList{QStringLiteral("apple-tv.example-tailnet.ts.net"), world.checkHost}));
        QCOMPARE(world.destinations.size(), std::size_t(1));
    }

    void aHomeDeviceIsWatchedForAHostOutsideTailscale() {
        World world;
        world.checkHost = QStringLiteral("192.168.1.10");
        world.status = statusWith({appleTv(false)});
        WakeConfig wake = packetTo("192.168.1.255");
        Told told = runIn(world, wake);
        QCOMPARE(world.reads, 0);  // nothing to ask about
        wake.homeDevice = QStringLiteral("apple-tv");
        told = runIn(world, wake);
        QCOMPARE(world.reads, 1);
        QCOMPARE(told.countOf(EventType::HomeDeviceProblem), 1);
        // Tailscale being off here does not stop a run that does not need it.
        world.status.backendState = QStringLiteral("Stopped");
        told = runIn(world, wake);
        QCOMPARE(told.outcome, std::optional<Outcome>(Outcome::ReadyAfterWake));
        QCOMPARE(told.countOf(EventType::TailscaleOff), 0);
    }
};

QTEST_GUILESS_MAIN(HomeRoutesTest)
#include "test_home_routes.moc"
