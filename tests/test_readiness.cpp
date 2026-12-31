// Qt Test suite for "ready to leave": the judgement over invented facts, the
// object that collects them, and the guided wake test with scripted parts.
// Nothing here opens a socket, runs a tool or reads a real file of the user.
#include <QtTest>

#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTimer>
#include <algorithm>
#include <memory>
#include <optional>
#include <vector>

#include "engine/ReadinessCheck.h"
#include "engine/RunRecorder.h"
#include "engine/TimingHistory.h"
#include "engine/WakeTest.h"

using namespace wakedeck;

namespace {

using State = ReadinessState;
using Topic = ReadinessTopic;

const QString kHost = QStringLiteral("living-room-pc.example-tailnet.ts.net");
const QDateTime kNow(QDate(2026, 5, 4), QTime(12, 0), QTimeZone::utc());

InterfaceDescription network(const QString& ip, const QString& broadcast, int prefixLength = 24) {
    InterfaceDescription interface;
    interface.name = QStringLiteral("en0");
    interface.isUp = interface.isRunning = interface.canBroadcast = true;
    interface.entries.push_back({QHostAddress(ip), QHostAddress(broadcast), prefixLength});
    return interface;
}

Profile goodProfile() {
    Profile profile;
    profile.name = QStringLiteral("Living Room PC");
    profile.check.host = kHost;
    WakeTarget target;
    target.destination = "192.168.1.255";
    WakeConfig wake{*MacAddress::parse("00:00:5E:00:53:2A"), target};
    wake.homeDevice = QStringLiteral("apple-tv");
    WakeRoute backup;
    backup.method = WakeMethod::Command;
    backup.program = QStringLiteral("/usr/bin/true");
    wake.backup = backup;
    profile.wake = wake;
    profile.client.preset = ClientConfig::Preset::Moonlight;
    return profile;
}

TailscalePeer device(const QString& name, const QString& address, bool online) {
    TailscalePeer peer;
    peer.hostName = name;
    peer.dnsName = name + QStringLiteral(".example-tailnet.ts.net.");
    peer.addresses = {address};
    peer.online = online;
    peer.keyExpiry = kNow.addDays(120);
    return peer;
}

ReadinessFacts goodFacts() {
    ReadinessFacts facts;
    facts.now = kNow;
    facts.tailscale.available = true;
    facts.tailscale.backendState = QStringLiteral("Running");
    facts.tailscale.self = device(QStringLiteral("this-mac"), QStringLiteral("100.64.0.1"), true);
    facts.tailscale.peers = {device(QStringLiteral("living-room-pc"), QStringLiteral("100.64.0.10"), false),
                             device(QStringLiteral("apple-tv"), QStringLiteral("100.64.0.11"), true)};
    facts.tailscale.peers[1].primaryRoutes = {QStringLiteral("0.0.0.0/0"), QStringLiteral("192.168.1.0/24")};
    facts.interfaces = {network(QStringLiteral("10.20.0.7"), QStringLiteral("10.20.0.255"))};
    MoonlightReadResult moonlight;
    moonlight.ok = true;
    MoonlightHost host;
    host.name = QStringLiteral("LIVING-ROOM-PC");
    host.uuid = QStringLiteral("ABCD");
    host.manualAddress = kHost;
    host.serverCertificateSaved = true;
    moonlight.hosts = {host};
    facts.moonlight = moonlight;
    ProbeResult service;
    service.status = ProbeStatus::Ready;
    service.server = ServerInfo();
    service.server->uniqueId = QStringLiteral("ABCD");
    facts.service = service;
    RunRecord run;
    run.computer = QStringLiteral("Living Room PC");
    run.startedAt = kNow.addDays(-3);
    run.outcome = RunOutcome::ReadyAfterWake;
    run.wakeRequests = 1;
    run.readyMs = 23000;
    facts.runs = {run};
    return facts;
}

const ReadinessItem* find(const std::vector<ReadinessItem>& items, Topic topic) {
    const auto it = std::find_if(items.begin(), items.end(), [topic](const ReadinessItem& i) { return i.topic == topic; });
    return it == items.end() ? nullptr : &*it;
}

// "good: detail | advice", or "missing".
QString look(const Profile& profile, const ReadinessFacts& facts, Topic topic) {
    const std::vector<ReadinessItem> items = judgeReadiness(profile, facts);
    const ReadinessItem* item = find(items, topic);
    if (!item) return QStringLiteral("missing");
    const QString state = item->state == State::Good ? QStringLiteral("good") : item->state == State::Attention ? QStringLiteral("attention") : QStringLiteral("unknown");
    return QStringLiteral("%1: %2").arg(state, item->detail);
}

// ---- The wake test's scripted parts ----

struct Script {
    std::vector<ProbeStatus> checks;  // the last one repeats
    int checksDone = 0;
    int wakes = 0;
    bool wakeOk = true;
    bool refused = false;
    std::optional<TailscalePingResult> ping;
    QString tailscaleState = QStringLiteral("Running");
    QString laterState;  // from the second read on; empty: the same
    int reads = 0;
    std::vector<bool> macOnline{true};  // one for each time it is asked; the last one repeats
    std::size_t onlineAsked = 0;
    int held = 0;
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
    FakeWaker(bool ok, bool command, QObject* parent) : Waker(parent), ok_(ok), command_(command) {}
    void start() override {
        QTimer::singleShot(0, this, [this] {
            if (command_) {
                WakeResult result;
                result.commandRan = true;
                result.commands = ok_ ? 1 : 0;
                result.commandsTotal = 1;
                result.summary = ok_ ? QStringLiteral("command finished") : QStringLiteral("command failed");
                conclude(result);
                return;
            }
            emit finished(ok_, ok_ ? QStringLiteral("10 packets") : QStringLiteral("cannot open a socket"));
        });
    }

private:
    bool ok_;
    bool command_;
};

class FakeReader final : public TailscaleReader {
public:
    FakeReader(TailscaleStatus status, QObject* parent) : TailscaleReader(parent), status_(std::move(status)) {}
    void start() override {
        QTimer::singleShot(0, this, [this] { emit finished(status_); });
    }

private:
    TailscaleStatus status_;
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

class Hold final : public KeepAwake {
public:
    explicit Hold(std::shared_ptr<Script> script) : script_(std::move(script)) { ++script_->held; }
    ~Hold() override { --script_->held; }

private:
    std::shared_ptr<Script> script_;
};

struct Test {
    explicit Test(std::vector<ProbeStatus> checks, const QString& host = QStringLiteral("192.0.2.10"), bool withWake = true) {
        script->checks = std::move(checks);
        config.check.host = host;
        config.pollIntervalMs = 5;
        // Leave time for the event loop to deliver the scripted replies on a busy runner.
        config.overallTimeoutMs = 2000;
        if (withWake) {
            WakeTarget target;
            target.destination = "192.0.2.255";
            config.wake = WakeConfig{*MacAddress::parse("00:00:5E:00:53:2A"), target};
        }
    }
    bool run() {
        SessionFactories factories;
        if (script->refused) {
            factories.unapproved = [](ProgramNeed need) {
                if (need == ProgramNeed::Wake) {
                    return std::vector<ProgramUse>{{ProgramUse::Role::BackupWake, QStringLiteral("/usr/bin/true"), {}}};
                }
                return std::vector<ProgramUse>{};
            };
        }
        factories.probe = [s = script](const ProbeTarget&, QObject* parent) -> Probe* {
            const std::size_t index = std::min(static_cast<std::size_t>(s->checksDone++), s->checks.size() - 1);
            return new FakeProbe(s->checks[index], parent);
        };
        factories.waker = [s = script](const WakeConfig& wake, QObject* parent) -> Waker* {
            ++s->wakes;
            return new FakeWaker(s->wakeOk, wake.method == WakeMethod::Command, parent);
        };
        factories.launcher = [this](QObject* parent) -> Launcher* {
            launcherAsked = true;
            return new NoLauncher(parent);
        };
        factories.tailscale = [s = script](QObject* parent) -> TailscaleReader* {
            TailscaleStatus status;
            status.available = true;
            status.backendState = ++s->reads > 1 && !s->laterState.isEmpty() ? s->laterState : s->tailscaleState;
            return new FakeReader(status, parent);
        };
        factories.tailscalePinger = [s = script](const TailscalePingRequest&, QObject* parent) -> TailscalePinger* {
            return s->ping ? new FakePinger(*s->ping, parent) : nullptr;
        };
        factories.keepAwake = [s = script](const QString&) -> std::unique_ptr<KeepAwake> { return std::make_unique<Hold>(s); };
        WakeTestConfig times;
        times.stayAwakeMs = stayAwakeMs;
        times.retryMs = 5;
        times.macOnline = [s = script] { return s->macOnline[std::min(s->onlineAsked++, s->macOnline.size() - 1)]; };
        test = std::make_unique<WakeTest>(QStringLiteral("PC"), config, factories, times);
        QObject::connect(test.get(), &WakeTest::stageChanged, [this](WakeTestStage stage, const QString& line) {
            stages.push_back(stage);
            lines << line;
            if (cancelAt == stage) QTimer::singleShot(0, test.get(), &WakeTest::cancel);
        });
        QObject::connect(test.get(), &WakeTest::finished, [this](WakeTestResult r, const QString& t) {
            ++endings;
            result = r;
            text = t;
        });
        test->start();
        if (endings > 0) return false;  // never from inside start()
        return QTest::qWaitFor([this] { return endings > 0; }, 5000);
    }

    std::shared_ptr<Script> script = std::make_shared<Script>();
    SessionConfig config;
    int stayAwakeMs = 20;
    std::unique_ptr<WakeTest> test;
    std::vector<WakeTestStage> stages;
    QStringList lines;
    std::optional<WakeTestStage> cancelAt;
    bool launcherAsked = false;
    int endings = 0;
    WakeTestResult result = WakeTestResult::Cancelled;
    QString text;
};

}  // namespace

class ReadinessTest : public QObject {
    Q_OBJECT

private slots:
    void initTestCase() {
        qputenv("WAKEDECK_TAILSCALE_CLI", QByteArrayLiteral("/nonexistent/wakedeck-test-tailscale"));
        qputenv("WAKEDECK_MOONLIGHT_PLIST", QByteArrayLiteral("/nonexistent/wakedeck-test-moonlight.plist"));
    }

    // ---- The judgement ----

    void everythingInOrder() {
        const std::vector<ReadinessItem> items = judgeReadiness(goodProfile(), goodFacts());
        QVERIFY2(countReadiness(items, State::Good) == static_cast<int>(items.size()), qPrintable(formatReadiness(items)));
        std::vector<Topic> topics;
        for (const ReadinessItem& item : items) {
            topics.push_back(item.topic);
            QVERIFY(!item.title.isEmpty() && item.detail.endsWith(QLatin1Char('.')) && item.advice.isEmpty());
        }
        QVERIFY(topics == (std::vector<Topic>{Topic::Address, Topic::Tailscale, Topic::MacLogin, Topic::PcLogin, Topic::HomeLogin, Topic::HomeDevice,
                                             Topic::WakeRoute, Topic::NetworkClash, Topic::Pairing, Topic::Service, Topic::BackupRoute, Topic::LastWake}));
        QCOMPARE(summarizeReadiness(items), QStringLiteral("Nothing needs attention."));
        QCOMPARE(find(items, Topic::WakeRoute)->detail, QStringLiteral("apple-tv forwards it to your home network (192.168.1.0/24)."));
    }

    void anythingNotGoodComesWithAdvice() {
        ReadinessFacts nothing;
        nothing.now = kNow;
        for (const ReadinessItem& item : judgeReadiness(goodProfile(), nothing)) {
            QVERIFY2(item.state == State::Good || !item.advice.isEmpty(), qPrintable(item.title));
        }
        // What could not be read is unknown, never "bad".
        QCOMPARE(look(goodProfile(), nothing, Topic::Tailscale), QStringLiteral("unknown: Tailscale gave WakeDeck no answer."));
        QVERIFY(look(goodProfile(), nothing, Topic::WakeRoute).startsWith(QStringLiteral("unknown: Without Tailscale's answer")));
        QCOMPARE(look(goodProfile(), nothing, Topic::Pairing), QStringLiteral("unknown: WakeDeck could not read which PCs Moonlight knows."));
        QCOMPARE(look(goodProfile(), nothing, Topic::Service), QStringLiteral("unknown: It was not checked."));
        QCOMPARE(look(goodProfile(), nothing, Topic::MacLogin), QStringLiteral("missing"));
    }

    void loginsThatEnd() {
        ReadinessFacts facts = goodFacts();
        facts.tailscale.self->keyExpiry = kNow.addDays(13);
        facts.tailscale.peers[0].keyExpiry = kNow.addDays(45);
        facts.tailscale.peers[1].keyExpiry = kNow.addDays(-1);
        QCOMPARE(look(goodProfile(), facts, Topic::MacLogin), QStringLiteral("attention: The login ends on 17 May 2026, in 13 days."));
        QCOMPARE(look(goodProfile(), facts, Topic::PcLogin), QStringLiteral("good: The login ends on 18 June 2026."));
        QCOMPARE(look(goodProfile(), facts, Topic::HomeLogin), QStringLiteral("attention: The login has ended."));
        facts.tailscale.peers[0].keyExpiry = QDateTime();
        QCOMPARE(look(goodProfile(), facts, Topic::PcLogin), QStringLiteral("good: Tailscale shows no end date for it."));
        facts.tailscale.peers[0].expired = true;
        QCOMPARE(look(goodProfile(), facts, Topic::PcLogin), QStringLiteral("attention: The login has ended."));
    }

    void theDeviceAtHome() {
        ReadinessFacts facts = goodFacts();
        facts.tailscale.peers[1].online = false;
        facts.tailscale.peers[1].lastSeen = kNow.addSecs(-3 * 3600);
        QCOMPARE(look(goodProfile(), facts, Topic::HomeDevice), QStringLiteral("attention: Tailscale shows it offline, last seen 3 h ago."));
        facts.tailscale.peers[1].onlineUnknown = true;
        QVERIFY(look(goodProfile(), facts, Topic::HomeDevice).startsWith(QStringLiteral("unknown: ")));

        // Not named in the profile: the one that forwards is the one that matters.
        Profile unnamed = goodProfile();
        unnamed.wake->homeDevice.clear();
        QCOMPARE(look(unnamed, goodFacts(), Topic::HomeDevice), QStringLiteral("good: Tailscale shows it online."));

        Profile wrong = goodProfile();
        wrong.wake->homeDevice = QStringLiteral("old-box");
        QCOMPARE(look(wrong, goodFacts(), Topic::HomeDevice), QStringLiteral("attention: old-box is not one of the devices Tailscale shows."));

        // Offline and no longer listed as forwarding.
        ReadinessFacts gone = goodFacts();
        gone.tailscale.peers[1].online = false;
        gone.tailscale.peers[1].primaryRoutes.clear();
        QCOMPARE(look(goodProfile(), gone, Topic::WakeRoute), QStringLiteral("attention: Nothing forwards to 192.168.1.255 while apple-tv is offline."));
        gone.tailscale.peers[1].allowedIps = {QStringLiteral("100.64.0.11/32"), QStringLiteral("192.168.1.0/24")};
        QCOMPARE(look(goodProfile(), gone, Topic::WakeRoute),
                 QStringLiteral("attention: apple-tv forwards to your home network (192.168.1.0/24), but Tailscale shows it offline."));
    }

    void theForwarderIsLookedAtWhoeverItIs() {
        // The device named in the profile is fine and forwards nothing; another one does.
        ReadinessFacts facts = goodFacts();
        facts.tailscale.peers[1].primaryRoutes.clear();
        TailscalePeer box = device(QStringLiteral("old-box"), QStringLiteral("100.64.0.12"), false);
        box.allowedIps = {QStringLiteral("100.64.0.12/32"), QStringLiteral("192.168.1.0/24")};
        facts.tailscale.peers.push_back(box);
        QVERIFY(look(goodProfile(), facts, Topic::HomeDevice).startsWith(QStringLiteral("good: ")));
        QCOMPARE(look(goodProfile(), facts, Topic::WakeRoute),
                 QStringLiteral("attention: old-box forwards to your home network (192.168.1.0/24), but Tailscale shows it offline."));
        // A PC addressed through that network is as unreachable.
        Profile inside = goodProfile();
        inside.check.host = QStringLiteral("192.168.1.20");
        QCOMPARE(look(inside, facts, Topic::Address), QStringLiteral("attention: 192.168.1.20 is reached through old-box, but Tailscale shows it offline."));

        TailscalePeer& forwarder = facts.tailscale.peers.back();
        forwarder.onlineUnknown = true;
        QVERIFY(look(goodProfile(), facts, Topic::WakeRoute).startsWith(QStringLiteral("unknown: old-box forwards")));
        forwarder.onlineUnknown = false;
        forwarder.online = true;
        QVERIFY(look(goodProfile(), facts, Topic::WakeRoute).startsWith(QStringLiteral("good: old-box forwards it")));
        forwarder.expired = true;
        QCOMPARE(look(goodProfile(), facts, Topic::WakeRoute),
                 QStringLiteral("attention: old-box forwards to your home network (192.168.1.0/24), but its Tailscale login has ended."));
        // Its login is looked at too, beside that of the named device.
        const std::vector<ReadinessItem> items = judgeReadiness(goodProfile(), facts);
        QCOMPARE(std::count_if(items.begin(), items.end(), [](const ReadinessItem& i) { return i.topic == Topic::HomeLogin; }), 2);
        QVERIFY2(formatReadiness(items).contains(QStringLiteral("CHECK    Tailscale login of old-box: The login has ended.")), qPrintable(formatReadiness(items)));

        // Of two that could, the one that works is meant.
        TailscalePeer spare = device(QStringLiteral("spare"), QStringLiteral("100.64.0.13"), true);
        spare.allowedIps = {QStringLiteral("192.168.1.0/24")};
        facts.tailscale.peers.push_back(spare);
        QVERIFY(look(goodProfile(), facts, Topic::WakeRoute).startsWith(QStringLiteral("good: spare forwards it")));
    }

    void whereTheWakeRequestGoes() {
        const auto route = [](const char* destination) {
            Profile profile = goodProfile();
            profile.wake->target.destination = destination;
            profile.wake->homeDevice.clear();
            return look(profile, goodFacts(), Topic::WakeRoute);
        };
        QVERIFY(route("192.168.2.255").startsWith(QStringLiteral("attention: No device on Tailscale forwards to 192.168.2.255")));
        QVERIFY(route("255.255.255.255").startsWith(QStringLiteral("attention: No device on Tailscale forwards")));
        QVERIFY(route("100.64.0.10").startsWith(QStringLiteral("attention: The wake request goes to a Tailscale address")));
        QVERIFY(route("home.example.net").startsWith(QStringLiteral("unknown: WakeDeck cannot tell whether home.example.net")));
        QVERIFY(route("203.0.113.5").startsWith(QStringLiteral("unknown: ")));

        Profile everywhere = goodProfile();
        everywhere.wake->destinationMode = WakeDestination::LocalNetworks;
        everywhere.wake->target.destination.clear();
        QVERIFY(look(everywhere, goodFacts(), Topic::WakeRoute).startsWith(QStringLiteral("unknown: The main route is local")));
        everywhere.wake->backup.reset();
        QCOMPARE(look(everywhere, goodFacts(), Topic::WakeRoute), QStringLiteral("attention: The wake request goes only to the network this Mac is in."));

        Profile command = goodProfile();
        command.wake = WakeConfig::command(QStringLiteral("/usr/bin/true"), {});
        QVERIFY(look(command, goodFacts(), Topic::WakeRoute).startsWith(QStringLiteral("unknown: Your own command")));

        Profile always = goodProfile();
        always.wake.reset();
        QCOMPARE(look(always, goodFacts(), Topic::WakeRoute), QStringLiteral("unknown: No wake request is set up for this computer."));
        QCOMPARE(look(always, goodFacts(), Topic::BackupRoute), QStringLiteral("missing"));
        QCOMPARE(look(always, goodFacts(), Topic::LastWake), QStringLiteral("missing"));
    }

    void backupRouteWithAHomeDevice() {
        Profile profile = goodProfile();
        profile.wake->destinationMode = WakeDestination::LocalNetworks;
        profile.wake->target.destination.clear();
        profile.wake->homeDevice.clear();
        profile.wake->backup = WakeRoute{};
        profile.wake->backup->target.destination = "192.168.1.255";
        ReadinessFacts facts = goodFacts();
        QCOMPARE(look(profile, facts, Topic::WakeRoute), QStringLiteral("good: apple-tv forwards it to your home network (192.168.1.0/24)."));
        facts.tailscale.peers[1].online = false;
        QVERIFY(look(profile, facts, Topic::WakeRoute).startsWith(QStringLiteral("attention: apple-tv")));
        QVERIFY(look(profile, facts, Topic::HomeDevice).startsWith(QStringLiteral("attention: ")));
        profile.wake->backup.reset();
        profile.wake->homeDevice = QStringLiteral("apple-tv");
        QCOMPARE(look(profile, facts, Topic::HomeDevice), QStringLiteral("missing"));
    }

    void directIpv6AndTheCheckedAddressCountAsLocalEvidence() {
        ReadinessFacts facts = goodFacts();
        facts.interfaces = {network(QStringLiteral("192.168.1.50"), QStringLiteral("192.168.1.255"))};
        facts.interfaces.front().entries.push_back({QHostAddress(QStringLiteral("fd12:3456::1")), {}, 64});
        facts.tailscale.peers[1].curAddr = QStringLiteral("[fd12:3456::20]:41641");
        QCOMPARE(look(goodProfile(), facts, Topic::NetworkClash), QStringLiteral("good: This Mac is in your home network now."));
        facts.tailscale.peers[1].curAddr.clear();
        Profile profile = goodProfile();
        profile.check.host = QStringLiteral("192.168.1.10");
        QCOMPARE(look(profile, facts, Topic::NetworkClash), QStringLiteral("good: This Mac is in your home network now."));
        facts.service->status = ProbeStatus::TimedOut;
        QVERIFY(look(profile, facts, Topic::NetworkClash).startsWith(QStringLiteral("unknown: ")));
    }

    void sameAddressesHereAndAtHome() {
        ReadinessFacts facts = goodFacts();
        facts.interfaces = {network(QStringLiteral("192.168.1.50"), QStringLiteral("192.168.1.255"))};
        QVERIFY(look(goodProfile(), facts, Topic::NetworkClash).startsWith(QStringLiteral("unknown: This Mac's network may be your home network")));
        // A direct path to a device at its home address: this is home.
        facts.tailscale.peers[1].curAddr = QStringLiteral("192.168.1.20:41641");
        QCOMPARE(look(goodProfile(), facts, Topic::NetworkClash), QStringLiteral("good: This Mac is in your home network now."));
        // A direct path over the internet is not.
        facts.tailscale.peers[1].curAddr = QStringLiteral("203.0.113.5:41641");
        QVERIFY(look(goodProfile(), facts, Topic::NetworkClash).startsWith(QStringLiteral("unknown: ")));
        // A larger network around the home one, seen from an address before it.
        facts.interfaces = {network(QStringLiteral("192.168.0.9"), QStringLiteral("192.168.3.255"), 22)};
        QVERIFY(look(goodProfile(), facts, Topic::NetworkClash).startsWith(QStringLiteral("unknown: ")));
        // Tunnels and interfaces that are down do not count.
        InterfaceDescription tunnel = network(QStringLiteral("192.168.1.50"), QStringLiteral("192.168.1.255"));
        tunnel.isPointToPoint = true;
        InterfaceDescription down = network(QStringLiteral("192.168.1.51"), QStringLiteral("192.168.1.255"));
        down.isUp = false;
        facts.interfaces = {tunnel, down};
        QVERIFY(look(goodProfile(), facts, Topic::NetworkClash).startsWith(QStringLiteral("good: ")));
    }

    void theAddressOfThePc() {
        const auto address = [](const char* host) {
            Profile profile = goodProfile();
            profile.check.host = QString::fromLatin1(host);
            return look(profile, goodFacts(), Topic::Address);
        };
        QVERIFY(address("100.64.0.10").startsWith(QStringLiteral("good: ")));
        QVERIFY(address("living-room-pc").startsWith(QStringLiteral("good: ")));  // a short Tailscale name
        QVERIFY(address("100.64.0.99").startsWith(QStringLiteral("attention: 100.64.0.99 is not one of the devices")));
        QVERIFY(address("192.168.1.20").startsWith(QStringLiteral("good: ")));  // through the forwarded network
        QVERIFY(address("192.168.7.20").startsWith(QStringLiteral("attention: 192.168.7.20 works only inside")));
        QVERIFY(address("game-box.local").startsWith(QStringLiteral("attention: ")));
        QVERIFY(address("pc.example.net").startsWith(QStringLiteral("unknown: ")));

        // Nothing to do with Tailscale: no lines about it.
        Profile local = goodProfile();
        local.check.host = QStringLiteral("10.20.0.30");
        local.wake->target.destination = "10.20.0.255";
        local.wake->homeDevice.clear();
        QCOMPARE(look(local, goodFacts(), Topic::Tailscale), QStringLiteral("missing"));
        QCOMPARE(look(local, goodFacts(), Topic::MacLogin), QStringLiteral("missing"));
    }

    void moonlightAndTheService() {
        ReadinessFacts facts = goodFacts();
        facts.moonlight->hosts.front().serverCertificateSaved = false;
        QCOMPARE(look(goodProfile(), facts, Topic::Pairing), QStringLiteral("attention: Moonlight knows this PC but is not paired with it."));
        facts.moonlight->hosts.clear();
        QCOMPARE(look(goodProfile(), facts, Topic::Pairing), QStringLiteral("attention: Moonlight does not know this PC."));
        Profile other = goodProfile();
        other.client.preset = ClientConfig::Preset::Custom;
        QCOMPARE(look(other, facts, Topic::Pairing), QStringLiteral("missing"));

        facts.service->status = ProbeStatus::TimedOut;
        QCOMPARE(look(goodProfile(), facts, Topic::Service), QStringLiteral("unknown: It does not answer now, which is normal while the PC sleeps."));
        facts.service->status = ProbeStatus::Refused;
        QVERIFY(look(goodProfile(), facts, Topic::Service).startsWith(QStringLiteral("attention: ")));
        facts.service->status = ProbeStatus::ResolveFailed;
        QVERIFY(look(goodProfile(), facts, Topic::Service).startsWith(QStringLiteral("attention: The name")));
    }

    void backupAndLastWake() {
        Profile single = goodProfile();
        single.wake->backup.reset();
        QCOMPARE(look(single, goodFacts(), Topic::BackupRoute), QStringLiteral("good: One route is set up. A backup is optional."));
        QCOMPARE(countReadiness(judgeReadiness(single, goodFacts()), State::Attention), 0);

        ReadinessFacts facts = goodFacts();
        QCOMPARE(look(goodProfile(), facts, Topic::LastWake), QStringLiteral("good: The last one was on 1 May 2026."));
        RunRecord failed = facts.runs.front();
        failed.startedAt = kNow.addDays(-1);
        failed.outcome = RunOutcome::TimedOut;
        failed.readyMs.reset();
        facts.runs.insert(facts.runs.begin(), failed);
        QCOMPARE(look(goodProfile(), facts, Topic::LastWake), QStringLiteral("attention: The latest try, on 3 May 2026, did not work."));
        facts.runs.clear();
        QCOMPARE(look(goodProfile(), facts, Topic::LastWake), QStringLiteral("attention: No wake of this PC is on record yet."));
        facts.lastTimed = kNow.addDays(-40);  // from before the run log existed
        QCOMPARE(look(goodProfile(), facts, Topic::LastWake), QStringLiteral("attention: The last one was on 25 March 2026."));

        // A wake test that found the PC silent again: its time is in the history
        // all the same, and must not count as a wake that worked.
        facts = goodFacts();
        RunRecord silent = facts.runs.front();
        silent.startedAt = kNow.addDays(-1);
        silent.outcome = RunOutcome::WentSilent;
        facts.runs.insert(facts.runs.begin(), silent);
        facts.lastTimed = silent.startedAt.addSecs(200);
        QCOMPARE(look(goodProfile(), facts, Topic::LastWake), QStringLiteral("attention: The latest try, on 3 May 2026, woke the PC, but it did not stay ready."));
        facts.runs.pop_back();
        QVERIFY(look(goodProfile(), facts, Topic::LastWake).startsWith(QStringLiteral("attention: The latest try")));
    }

    void inWords() {
        const std::vector<ReadinessItem> items = {{Topic::Tailscale, State::Good, QStringLiteral("A"), QStringLiteral("Fine."), {}},
                                                  {Topic::Service, State::Attention, QStringLiteral("B"), QStringLiteral("Bad."), QStringLiteral("Fix it.")},
                                                  {Topic::LastWake, State::Unknown, QStringLiteral("C"), QStringLiteral("Who knows."), QStringLiteral("Look.")}};
        QCOMPARE(formatReadiness(items), QStringLiteral("OK       A: Fine.\nCHECK    B: Bad.\n         Fix it.\nUNKNOWN  C: Who knows.\n         Look."));
        QCOMPARE(summarizeReadiness(items), QStringLiteral("1 thing needs attention, 1 cannot be known from here."));
    }

    // ---- Collecting ----

    void collectsThroughItsFactories() {
        const ReadinessFacts facts = goodFacts();
        ReadinessFactories factories;
        factories.tailscale = [&facts](QObject* parent) -> TailscaleReader* { return new FakeReader(facts.tailscale, parent); };
        factories.probe = [](const ProbeTarget&, QObject* parent) -> Probe* { return new FakeProbe(ProbeStatus::Ready, parent); };
        factories.interfaces = [&facts] { return facts.interfaces; };
        factories.moonlight = [&facts] { return *facts.moonlight; };
        factories.runs = [&facts](const QString&) { return facts.runs; };
        factories.now = [] { return kNow; };
        ReadinessCheck check(goodProfile(), factories);
        std::vector<ReadinessItem> items;
        int endings = 0;
        connect(&check, &ReadinessCheck::finished, &check, [&](const std::vector<ReadinessItem>& result) {
            items = result;
            ++endings;
        });
        check.start();
        check.start();
        QCOMPARE(endings, 0);
        QVERIFY(QTest::qWaitFor([&] { return endings > 0; }, 5000));
        QTest::qWait(20);
        QCOMPARE(endings, 1);
        QVERIFY2(countReadiness(items, State::Good) == 12, qPrintable(formatReadiness(items)));

        // Nothing can be read at all: still an answer.
        ReadinessFactories none;
        none.tailscale = nullptr;
        none.probe = nullptr;
        none.interfaces = nullptr;
        none.moonlight = nullptr;
        none.now = nullptr;
        ReadinessCheck blind(goodProfile(), none);
        QSignalSpy spy(&blind, &ReadinessCheck::finished);
        blind.start();
        QCOMPARE(spy.count(), 0);
        QVERIFY(spy.wait(5000));
    }

    void readsTheRecordsBesideTheStore() {
        QTemporaryDir dir;
        const QString store = dir.filePath(QStringLiteral("profiles.json"));
        const ReadinessFactories factories = readinessFactoriesFor(store);
        QVERIFY(factories.runs(QStringLiteral("PC")).empty());
        QVERIFY(!factories.lastTimed(QStringLiteral("PC")));
        QVERIFY(TimingHistory(TimingHistory::pathBeside(store)).record(QStringLiteral("PC"), 20000, kNow));
        RunRecord run;
        run.computer = QStringLiteral("PC");
        run.startedAt = kNow;
        QVERIFY(RunLog(RunLog::pathBeside(store)).record(run));
        QCOMPARE(factories.runs(QStringLiteral("pc")).size(), std::size_t(1));
        QCOMPARE(*factories.lastTimed(QStringLiteral("pc")), kNow);
    }

    // ---- The wake test ----

    void aWakeTestRefusesUnapprovedProgramsBeforeProbing() {
        Test t({ProbeStatus::TimedOut});
        t.script->refused = true;
        QVERIFY(t.run());
        QCOMPARE(t.result, WakeTestResult::WakeFailed);
        QCOMPARE(t.script->checksDone, 0);
        QCOMPARE(t.script->wakes, 0);
        QVERIFY(!t.launcherAsked);
        QVERIFY(t.text.contains(QStringLiteral("/usr/bin/true")));
        QVERIFY(t.text.contains(QStringLiteral("approve")));
        QCOMPARE(t.endings, 1);
    }

    void anAnswerAfterAFailedCommandDoesNotProveItWorked() {
        Test t({ProbeStatus::TimedOut, ProbeStatus::TimedOut, ProbeStatus::Ready});
        t.config.wake = WakeConfig::command(QStringLiteral("/usr/bin/false"), {});
        t.script->wakeOk = false;
        QVERIFY(t.run());
        QCOMPARE(t.result, WakeTestResult::CannotTell);
        QCOMPARE(t.script->wakes, 1);
        QVERIFY(!t.test->wakeToReadyMs());
        QVERIFY(t.text.contains(QStringLiteral("after the wake command failed")));
        QVERIFY(!t.test->record());  // no confirmed wake to count
    }

    void aWakeThatWorks() {
        Test t({ProbeStatus::TimedOut, ProbeStatus::TimedOut, ProbeStatus::TimedOut, ProbeStatus::Ready});
        QVERIFY(t.run());
        QCOMPARE(t.result, WakeTestResult::Worked);
        QVERIFY2(t.text.startsWith(QStringLiteral("The PC answered ")), qPrintable(t.text));
        QVERIFY(t.stages == (std::vector<WakeTestStage>{WakeTestStage::CheckingAsleep, WakeTestStage::WakingUp, WakeTestStage::StayingAwake, WakeTestStage::Finished}));
        QCOMPARE(t.script->wakes, 1);
        QVERIFY(!t.launcherAsked);
        QVERIFY(t.test->wakeToReadyMs().has_value());
        QVERIFY(t.test->record().has_value());
        QCOMPARE(t.test->record()->outcome, RunOutcome::ReadyAfterWake);
        QCOMPARE(t.test->record()->computer, QStringLiteral("PC"));
        QCOMPARE(t.test->record()->wakeRequests, 1);
        QCOMPARE(t.script->held, 0);
        QTest::qWait(40);
        QCOMPARE(t.endings, 1);
    }

    void aSecondProbeCanStillPreventAWakeCommand() {
        for (const ProbeStatus second : {ProbeStatus::Ready, ProbeStatus::Refused, ProbeStatus::NotReady,
                                         ProbeStatus::Error, ProbeStatus::ResolveFailed, ProbeStatus::TimedOut}) {
            Test t({ProbeStatus::TimedOut, second}, QStringLiteral("pc.example.net"));
            t.config.wake = WakeConfig::command(QStringLiteral("/usr/bin/true"), {});
            if (second == ProbeStatus::TimedOut) t.script->macOnline = {true, false};
            QVERIFY(t.run());
            const bool replied = second == ProbeStatus::Ready || second == ProbeStatus::Refused || second == ProbeStatus::NotReady;
            QCOMPARE(t.result, replied ? WakeTestResult::AlreadyOn : WakeTestResult::CannotTell);
            QCOMPARE(t.script->checksDone, 2);
            QCOMPARE(t.script->wakes, 0);
            QVERIFY(!t.launcherAsked);
            QVERIFY(!t.test->wakeToReadyMs());
            QVERIFY(!t.test->record());
            QCOMPARE(t.script->held, 0);
            QCOMPARE(t.endings, 1);
        }
    }

    void aPcThatIsOnAlreadyIsNotTested() {
        for (const ProbeStatus status : {ProbeStatus::Ready, ProbeStatus::Refused, ProbeStatus::NotReady}) {
            Test t({status});
            QVERIFY(t.run());
            QCOMPARE(t.result, WakeTestResult::AlreadyOn);
            QVERIFY2(t.text.contains(QStringLiteral("must be asleep first")), qPrintable(t.text));
            QCOMPARE(t.script->wakes, 0);
            QVERIFY(!t.test->record());
        }
        // Its service is silent, but the PC itself answers through Tailscale.
        Test awake({ProbeStatus::TimedOut}, QStringLiteral("100.64.0.10"));
        TailscalePingResult pong;
        pong.pongs.push_back({TailscalePath::Direct, QStringLiteral("192.0.2.7:41641"), 5});
        awake.script->ping = pong;
        QVERIFY(awake.run());
        QCOMPARE(awake.result, WakeTestResult::AlreadyOn);
        QVERIFY(awake.text.contains(QStringLiteral("only Sunshine is not answering")));
        QCOMPARE(awake.script->wakes, 0);
    }

    void aPcThatFallsAsleepAgain() {
        Test t({ProbeStatus::TimedOut, ProbeStatus::TimedOut, ProbeStatus::Ready, ProbeStatus::TimedOut});
        QVERIFY(t.run());
        QCOMPARE(t.result, WakeTestResult::WentSilent);
        QVERIFY(t.text.contains(QStringLiteral("probably went back to sleep")));
        QCOMPARE(t.script->checksDone, 6);  // three tries at the end
        QCOMPARE(t.test->record()->outcome, RunOutcome::WentSilent);  // the log keeps the test's verdict
        QVERIFY(t.test->record()->readyMs.has_value());

        // One lost answer is forgiven.
        Test lost({ProbeStatus::TimedOut, ProbeStatus::TimedOut, ProbeStatus::Ready, ProbeStatus::TimedOut, ProbeStatus::Ready});
        QVERIFY(lost.run());
        QCOMPARE(lost.result, WakeTestResult::Worked);
    }

    void troubleOnThisMacIsNotTakenForSleep() {
        const auto silentAgain = [](ProbeStatus last) {
            return std::vector<ProbeStatus>{ProbeStatus::TimedOut, ProbeStatus::TimedOut, ProbeStatus::Ready, last};
        };
        // The name is gone, or the check itself fails.
        for (const ProbeStatus status : {ProbeStatus::ResolveFailed, ProbeStatus::Error}) {
            Test t(silentAgain(status), QStringLiteral("pc.example.net"));
            QVERIFY(t.run());
            QCOMPARE(t.result, WakeTestResult::CannotTell);
            QVERIFY2(!t.text.contains(QStringLiteral("back to sleep")) && t.text.contains(QStringLiteral("not known")), qPrintable(t.text));
            QCOMPARE(t.test->record()->outcome, RunOutcome::ReadyAfterWake);  // the wake itself worked
        }
        // Offline, also when only one of the last checks was hit. Asked twice
        // before the wake, then before and after each of the three checks.
        for (const std::vector<bool>& online : {std::vector<bool>{true, true, false}, std::vector<bool>{true, true, true, false, true}}) {
            Test t(silentAgain(ProbeStatus::TimedOut));
            t.script->macOnline = online;
            QVERIFY(t.run());
            QCOMPARE(t.result, WakeTestResult::CannotTell);
            QVERIFY2(t.text.contains(QStringLiteral("this Mac had no network connection")), qPrintable(t.text));
        }
        // Tailscale was switched off on this Mac meanwhile.
        Test off(silentAgain(ProbeStatus::TimedOut), QStringLiteral("100.64.0.10"));
        off.script->laterState = QStringLiteral("Stopped");
        QVERIFY(off.run());
        QCOMPARE(off.result, WakeTestResult::CannotTell);
        QVERIFY2(off.text.contains(QStringLiteral("Tailscale is not connected on this Mac")), qPrintable(off.text));
        Test on(silentAgain(ProbeStatus::TimedOut), QStringLiteral("100.64.0.10"));
        QVERIFY(on.run());
        QCOMPARE(on.result, WakeTestResult::WentSilent);
        // A refusal is an answer: the PC is on, whatever went wrong before.
        Test refused({ProbeStatus::TimedOut, ProbeStatus::TimedOut, ProbeStatus::Ready, ProbeStatus::Error, ProbeStatus::Refused});
        QVERIFY(refused.run());
        QCOMPARE(refused.result, WakeTestResult::WentSilent);
        QVERIFY(refused.text.contains(QStringLiteral("seems to be on")));
    }

    void aTestThatCannotBeJudgedSendsNothing() {
        Test offline({ProbeStatus::TimedOut});
        offline.script->macOnline = {false};
        QVERIFY(offline.run());
        QCOMPARE(offline.result, WakeTestResult::CannotTell);
        Test unknown({ProbeStatus::ResolveFailed}, QStringLiteral("pc.example.net"));
        QVERIFY(unknown.run());
        QCOMPARE(unknown.result, WakeTestResult::CannotTell);
        QVERIFY2(unknown.text.contains(QStringLiteral("the name pc.example.net was not found")), qPrintable(unknown.text));
        Test failed({ProbeStatus::Error});
        QVERIFY(failed.run());
        QCOMPARE(failed.result, WakeTestResult::CannotTell);
        for (const Test* t : {&offline, &unknown, &failed}) {
            QCOMPARE(t->script->wakes, 0);
            QVERIFY(!t->test->record());
            QVERIFY2(!t->text.contains(QStringLiteral("probably asleep")), qPrintable(t->text));
        }
        // A name only the PC itself announces disappears while it sleeps: go on, and say so.
        Test local({ProbeStatus::ResolveFailed, ProbeStatus::ResolveFailed, ProbeStatus::Ready}, QStringLiteral("game-box.local"));
        QVERIFY(local.run());
        QCOMPARE(local.result, WakeTestResult::Worked);
        QCOMPARE(local.script->wakes, 1);
        QVERIFY(!local.lines.filter(QStringLiteral("It is not known whether the PC is asleep")).isEmpty());
        QVERIFY(local.lines.filter(QStringLiteral("probably asleep")).isEmpty());
    }

    void otherEndings() {
        Test silent({ProbeStatus::TimedOut});
        silent.config.overallTimeoutMs = 80;  // only this case needs to run out the clock
        QVERIFY(silent.run());
        QCOMPARE(silent.result, WakeTestResult::NoAnswer);
        QCOMPARE(silent.test->record()->outcome, RunOutcome::TimedOut);
        QVERIFY(silent.text.contains(QStringLiteral("What happened")));

        Test unsent({ProbeStatus::TimedOut});
        unsent.script->wakeOk = false;
        QVERIFY(unsent.run());
        QCOMPARE(unsent.result, WakeTestResult::WakeFailed);

        Test none({ProbeStatus::TimedOut}, QStringLiteral("192.0.2.10"), false);
        QVERIFY(none.run());
        QCOMPARE(none.result, WakeTestResult::NoWake);
        QCOMPARE(none.script->checksDone, 0);

        Test off({ProbeStatus::TimedOut}, QStringLiteral("100.64.0.10"));
        off.script->tailscaleState = QStringLiteral("Stopped");
        QVERIFY(off.run());
        QCOMPARE(off.result, WakeTestResult::TailscaleOff);
        QCOMPARE(off.script->wakes, 0);
    }

    void cancelAtEveryStage() {
        for (const WakeTestStage stage : {WakeTestStage::CheckingAsleep, WakeTestStage::WakingUp, WakeTestStage::StayingAwake}) {
            Test t({ProbeStatus::TimedOut, ProbeStatus::TimedOut, ProbeStatus::Ready});
            t.cancelAt = stage;
            t.stayAwakeMs = 100000;
            QVERIFY(t.run());
            QCOMPARE(t.result, WakeTestResult::Cancelled);
            QCOMPARE(t.script->held, 0);
            QTest::qWait(20);
            QCOMPARE(t.endings, 1);
        }
    }

    void theOpenedAppInWords() {
        ClientConfig client;
        QVERIFY(openedAppName(client).isEmpty());
        client.preset = ClientConfig::Preset::Moonlight;
        QCOMPARE(openedAppName(client), QStringLiteral("Moonlight"));
        client.launchMode = QStringLiteral("stream");
        client.appName = QStringLiteral("Desktop");
        QCOMPARE(openedAppName(client), QStringLiteral("Desktop"));
        client.preset = ClientConfig::Preset::Custom;
        client.path = QStringLiteral("/Applications/Some Client.app");
        QCOMPARE(openedAppName(client), QStringLiteral("Some Client"));
    }
};

QTEST_GUILESS_MAIN(ReadinessTest)
#include "test_readiness.moc"
