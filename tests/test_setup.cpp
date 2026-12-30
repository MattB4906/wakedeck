// Tests of setting up and editing a computer: the thinking behind the setup
// assistant, the assistant itself, and the editor's fields for the home device,
// the second way to wake, the wake command, the qualities and the SSH user.
// Everything runs on Qt's "offscreen" platform with fake readers, probes and
// wakers; nothing contacts Moonlight, Tailscale or a network.
#include <QtTest>

#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QFile>
#include <QGroupBox>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPushButton>
#include <QRadioButton>
#include <QScrollArea>
#include <QScrollBar>
#include <QSettings>
#include <QSpinBox>
#include <QTemporaryDir>
#include <QTimer>
#include <QToolButton>
#include <QWheelEvent>
#include <functional>
#include <memory>
#include <optional>
#include <utility>
#include <vector>

#include "app/MainWindow.h"
#include "app/ProfileEditorDialog.h"
#include "app/QualitiesEditor.h"
#include "app/SetupAssistant.h"
#include "engine/ArpTable.h"
#include "engine/ComputerSetup.h"
#include "engine/ProfileStore.h"
#include "engine/ProgramApprovals.h"
#include "fake_run.h"
#include "temp_app.h"

using namespace wakedeck;
using wakedeck::app::MainWindow;
using wakedeck::app::ProfileEditorDialog;
using wakedeck::app::QualitiesEditor;
using wakedeck::app::QualityDialog;
using wakedeck::app::SetupAssistant;
using wakedeck::app::SetupReaders;
using Way = SetupAnswers::Wake;

namespace {

const QString kMac = QStringLiteral("00:00:5E:00:53:2A");

MacAddress exampleMac() {
    return *MacAddress::parse("00:00:5E:00:53:2A");
}

MoonlightHost moonlightPc(const QString& name, const QString& local) {
    MoonlightHost host;
    host.name = name;
    host.localAddress = local;
    host.localPort = 47989;
    return host;
}

TailscalePeer peer(const QString& label, const QString& os, bool online = true) {
    TailscalePeer p;
    p.hostName = label.toUpper();
    p.dnsName = label + QStringLiteral(".example-tailnet.ts.net.");
    p.addresses = {QStringLiteral("100.64.0.%1").arg(label.size())};
    p.os = os;
    p.online = online;
    return p;
}

TailscaleStatus tailnet(std::vector<TailscalePeer> peers, const QString& state = QStringLiteral("Running")) {
    TailscaleStatus status;
    status.available = true;
    status.backendState = state;
    status.peers = std::move(peers);
    return status;
}

class FakeArpReader final : public ArpReader {
public:
    FakeArpReader(std::vector<ArpEntry> entries, QObject* parent) : ArpReader(parent), entries_(std::move(entries)) {}
    void start() override {
        QTimer::singleShot(0, this, [this] { emit finished(entries_); });
    }

private:
    std::vector<ArpEntry> entries_;
};

const HomeDeviceOption kAppleTv{QStringLiteral("apple-tv"), QStringLiteral("Apple TV"), QStringLiteral("192.168.1.255"), true, 24};

// What the fake Moonlight, Tailscale and Mac know, and what was asked of them.
struct World {
    std::vector<MoonlightHost> hosts;
    TailscaleStatus tailscale;
    std::vector<HomeDeviceOption> devices;
    std::vector<ArpEntry> arp;
    std::shared_ptr<Script> script = std::make_shared<Script>();
    int arpReads = 0;
    std::vector<Profile> approved;

    SetupReaders readers() {
        SetupReaders r;
        r.moonlight = [this] { return MoonlightReadResult{!hosts.empty(), QString(), hosts}; };
        r.tailscale = [this](QObject* parent) -> TailscaleReader* { return new FakeTailscaleReader(tailscale, parent); };
        r.homeDevices = [this](const TailscaleStatus&) { return devices; };
        r.arp = [this](QObject* parent) -> ArpReader* {
            ++arpReads;
            return new FakeArpReader(arp, parent);
        };
        r.factoriesFor = fakeFactories(script);
        r.approve = [this](const Profile& profile) { approved.push_back(profile); };
        return r;
    }
};

template <typename T>
T* child(QWidget& parent, const char* name) {
    T* found = parent.findChild<T*>(QLatin1String(name));
    if (!found) qFatal("no widget called %s", name);
    return found;
}

QString textOf(QWidget& parent, const char* name) {
    return child<QLabel>(parent, name)->text();
}

void press(QWidget& parent, const char* name) {
    child<QPushButton>(parent, name)->click();
}

void choose(QWidget& parent, const char* name) {
    child<QRadioButton>(parent, name)->click();
}

QString problemOf(SetupAssistant& assistant) {
    auto* label = child<QLabel>(assistant, "problemLabel");
    return label->isHidden() ? QString() : label->text();
}

void settle() {
    QTest::qWait(30);
}

}  // namespace

class SetupTest : public QObject {
    Q_OBJECT

private slots:
    // ---- This Mac's table of neighbours ----

    void arpLinesAreRead() {
        const auto entries = parseArpTable(
            "? (192.168.1.1) at 0:0:5e:0:53:1 on en0 ifscope [ethernet]\n"
            "? (192.168.1.10) at 0:0:5e:0:53:2a on en0 ifscope [ethernet]\n"
            "? (192.168.1.11) at (incomplete) on en0 ifscope [ethernet]\n"
            "? (192.168.1.255) at ff:ff:ff:ff:ff:ff on en0 ifscope [ethernet]\n"
            "? (224.0.0.251) at 1:0:5e:0:0:fb on en0 ifscope permanent [ethernet]\n"
            "? (192.168.1.12) at 0:0:0:0:0:0 on en0 ifscope [ethernet]\n"
            "? (192.168.1.13) at 0:0:5e:0:53 on en0 ifscope [ethernet]\n"
            "garbage\n");
        QCOMPARE(entries.size(), std::size_t{2});
        QCOMPARE(entries[1].address, QStringLiteral("192.168.1.10"));
        QVERIFY(macFromArp(entries, QStringLiteral(" 192.168.1.10 ")) == exampleMac());
        QVERIFY(!macFromArp(entries, QStringLiteral("192.168.1.11")));
        QVERIFY(!macFromArp(entries, QString()));
    }

    void arpIgnoresARouterThatAnswersForOthers() {
        const std::vector<ArpEntry> entries{{QStringLiteral("192.168.1.1"), exampleMac()}, {QStringLiteral("192.168.1.10"), exampleMac()}};
        QVERIFY(!macFromArp(entries, QStringLiteral("192.168.1.10")));
    }

    void arpReaderReportsOnceAndNeverFromInsideStart() {
        QTemporaryDir dir;
        const auto script = [&dir](const QString& name, const QByteArray& body) {
            QFile file(dir.filePath(name));
            if (!file.open(QIODevice::WriteOnly)) return QString();
            file.write("#!/bin/sh\n" + body);
            file.setPermissions(QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
            return file.fileName();
        };
        const auto read = [](const QString& program, int limitMs) {
            ProcessArpReader reader(nullptr, program, limitMs);
            int count = 0;
            std::vector<ArpEntry> got;
            QObject::connect(&reader, &ArpReader::finished, [&](const std::vector<ArpEntry>& entries) {
                ++count;
                got = entries;
            });
            reader.start();
            const bool early = count > 0;
            if (!QTest::qWaitFor([&count] { return count > 0; }, 5000) || early) return -1;
            QTest::qWait(50);
            return count == 1 ? static_cast<int>(got.size()) : -1;
        };
        QCOMPARE(read(script(QStringLiteral("good"), "[ \"$*\" = \"-a -n\" ] && echo '? (192.168.1.10) at 0:0:5e:0:53:2a on en0'\n"), 5000), 1);
        QCOMPARE(read(script(QStringLiteral("bad"), "echo '? (192.168.1.10) at 0:0:5e:0:53:2a on en0'; exit 1\n"), 5000), 0);
        QCOMPARE(read(script(QStringLiteral("slow"), "exec sleep 20\n"), 100), 0);
        QCOMPARE(read(QStringLiteral("/nonexistent/arp"), 5000), 0);
    }

    // ---- Which computers to offer ----

    void moonlightAndTailscaleAreMerged() {
        MoonlightHost living = moonlightPc(QStringLiteral("LIVING-ROOM-PC"), QStringLiteral("192.168.1.10"));
        living.mac = exampleMac();
        living.serverCertificateSaved = true;
        living.apps = QStringList{QStringLiteral("Desktop")};
        living.manualAddress = QStringLiteral("pc.example.net");
        living.manualPort = 50000;  // a router's port, of no use behind Tailscale
        MoonlightHost office = moonlightPc(QStringLiteral("OFFICE-PC"), QStringLiteral("192.168.1.20"));
        office.mac = MacAddress(MacAddress::Bytes{});  // zeros: Moonlight never learned it
        TailscalePeer studio = peer(QStringLiteral("studio"), QStringLiteral("windows"), false);
        studio.curAddr = QStringLiteral("192.168.1.30:41641");
        const auto status = tailnet({peer(QStringLiteral("phone"), QStringLiteral("iOS")), peer(QStringLiteral("apple-tv"), QStringLiteral("tvOS")),
                                     peer(QStringLiteral("laptop"), QStringLiteral("macOS")), peer(QStringLiteral("attic-pi"), QStringLiteral("linux")),
                                     studio, peer(QStringLiteral("living-room-pc"), QStringLiteral("windows"))});

        const auto choices = computerChoices({living, office}, status);
        QStringList names;
        for (const ComputerChoice& choice : choices) names << choice.name;
        QCOMPARE(names, (QStringList{QStringLiteral("LIVING-ROOM-PC"), QStringLiteral("OFFICE-PC"), QStringLiteral("studio"),
                                     QStringLiteral("attic-pi"), QStringLiteral("laptop")}));
        QCOMPARE(choices[0].address, QStringLiteral("living-room-pc.example-tailnet.ts.net"));
        QCOMPARE(choices[0].port, quint16{47989});
        QCOMPARE(choices[0].localAddress, QStringLiteral("192.168.1.10"));
        QVERIFY(choices[0].mac == exampleMac());
        QVERIFY(choices[0].paired);
        QCOMPARE(describe(choices[0]), QStringLiteral("Saved in Moonlight, online in Tailscale"));
        QCOMPARE(choices[1].address, QStringLiteral("192.168.1.20"));
        QVERIFY(!choices[1].mac);
        QCOMPARE(describe(choices[1]), QStringLiteral("Saved in Moonlight"));
        QCOMPARE(choices[2].localAddress, QStringLiteral("192.168.1.30"));
        QCOMPARE(describe(choices[2]), QStringLiteral("Offline in Tailscale"));
    }

    void aNameThatTwoDevicesShareIsNotMerged() {
        const auto status = tailnet({peer(QStringLiteral("pc"), QStringLiteral("windows")), peer(QStringLiteral("pc"), QStringLiteral("linux"))});
        const auto choices = computerChoices({moonlightPc(QStringLiteral("PC"), QStringLiteral("192.168.1.10"))}, status);
        QCOMPARE(choices.size(), std::size_t{3});
        QVERIFY(!choices[0].inTailscale);
    }

    void typedAddresses_data() {
        QTest::addColumn<QString>("typed");
        QTest::addColumn<QString>("address");  // empty: refused
        QTest::addColumn<int>("port");
        QTest::newRow("numbers") << QStringLiteral(" 192.168.1.10 ") << QStringLiteral("192.168.1.10") << 47989;
        QTest::newRow("name") << QStringLiteral("gaming-pc.local") << QStringLiteral("gaming-pc.local") << 47989;
        QTest::newRow("port") << QStringLiteral("pc.example.net:48000") << QStringLiteral("pc.example.net") << 48000;
        QTest::newRow("pasted") << QStringLiteral("https://192.168.1.10:47990/") << QStringLiteral("192.168.1.10") << 47989;
        QTest::newRow("web path") << QStringLiteral("https://192.168.1.10:47990/pin") << QStringLiteral("192.168.1.10") << 47989;
        QTest::newRow("web login") << QStringLiteral("https://user@example.net/") << QString() << 0;
        QTest::newRow("IPv6") << QStringLiteral("fd00::10") << QStringLiteral("fd00::10") << 47989;
        QTest::newRow("IPv6 port") << QStringLiteral("[fd00::10]:48000") << QStringLiteral("fd00::10") << 48000;
        QTest::newRow("bad IPv6") << QStringLiteral("fd00::10::") << QString() << 0;
        QTest::newRow("empty") << QStringLiteral("  ") << QString() << 0;
        QTest::newRow("spaces") << QStringLiteral("my gaming pc") << QString() << 0;
        QTest::newRow("bad port") << QStringLiteral("pc:99999") << QString() << 0;
        QTest::newRow("option") << QStringLiteral("-oProxy") << QString() << 0;
    }
    void typedAddresses() {
        QFETCH(QString, typed);
        QFETCH(QString, address);
        QFETCH(int, port);
        QString error;
        const auto choice = choiceFromTypedAddress(typed, &error);
        QCOMPARE(choice.has_value(), !address.isEmpty());
        if (!choice) {
            QVERIFY(!error.isEmpty());
            return;
        }
        QCOMPARE(choice->address, address);
        QCOMPARE(int{choice->port}, port);
        QCOMPARE(choice->localAddress, isHomeNetworkAddress(address) ? address : QString());
    }

    void homeNetworkAddresses() {
        for (const char* yes : {"10.0.0.5", "172.16.0.1", "172.31.255.1", "192.168.1.10"}) QVERIFY2(isHomeNetworkAddress(QLatin1String(yes)), yes);
        for (const char* no : {"", "172.32.0.1", "100.64.0.1", "203.0.113.5", "10.1", "gaming-pc", "fd00::1"}) QVERIFY2(!isHomeNetworkAddress(QLatin1String(no)), no);
    }

    void firstCheckInPlainWords() {
        ProbeTarget target;
        target.host = QStringLiteral("living-room-pc.example-tailnet.ts.net");
        const auto text = [&target](ProbeStatus status, const TailscaleStatus& tailscale) {
            return explainFirstCheck(target, ProbeResult{status, QString(), 0}, tailscale);
        };
        const TailscaleStatus asleep = tailnet({peer(QStringLiteral("living-room-pc"), QStringLiteral("windows"), false)});
        QVERIFY(text(ProbeStatus::Ready, {}).contains(QStringLiteral("Sunshine is ready")));
        QVERIFY(text(ProbeStatus::Refused, asleep).contains(QStringLiteral("seems to be on")));
        QVERIFY(text(ProbeStatus::TimedOut, asleep).contains(QStringLiteral("probably asleep")));
        QVERIFY(text(ProbeStatus::TimedOut, {}).contains(QStringLiteral("may be asleep")));
        QVERIFY(text(ProbeStatus::ResolveFailed, tailnet({}, QStringLiteral("Stopped"))).contains(QStringLiteral("Turn Tailscale on")));
        QVERIFY(text(ProbeStatus::ResolveFailed, {}).contains(target.host));
    }

    void profileFromAnswersFollowsTheFileRules() {
        SetupAnswers answers;
        QString error;
        QVERIFY(!profileFromAnswers(answers, &error));
        answers.name = QStringLiteral(" Living Room PC ");
        answers.computer.address = QStringLiteral("192.168.1.10");
        answers.mac = MacAddress(MacAddress::Bytes{});
        QVERIFY(!profileFromAnswers(answers, &error));  // zeros are no address
        answers.mac = exampleMac();
        auto profile = profileFromAnswers(answers, &error);
        QVERIFY2(profile.has_value(), qPrintable(error));
        QCOMPARE(profile->name, QStringLiteral("Living Room PC"));
        QCOMPARE(profile->wake->destinationMode, WakeDestination::LocalNetworks);
        QCOMPARE(profile->client.launchMode, QStringLiteral("open"));

        answers.wake = Way::HomeDevice;
        QVERIFY(!profileFromAnswers(answers, &error));
        answers.homeDevice = kAppleTv;
        answers.app = QStringLiteral("Desktop");
        profile = profileFromAnswers(answers, &error);
        QVERIFY2(profile.has_value(), qPrintable(error));
        QCOMPARE(profile->wake->homeDevice, QStringLiteral("apple-tv"));
        QCOMPARE(profile->wake->target.destination, std::string("192.168.1.255"));
        QVERIFY(profile->client.streams());

        answers.wake = Way::Command;
        answers.program = QStringLiteral("ssh");
        QVERIFY(!profileFromAnswers(answers, &error));
        answers.program = QStringLiteral("/usr/bin/ssh");
        profile = profileFromAnswers(answers, &error);
        QVERIFY2(profile.has_value(), qPrintable(error));
        QCOMPARE(profile->wake->method, WakeMethod::Command);
        QCOMPARE(profile->wake->resendSeconds, 0);
        answers.wake = Way::AlwaysOn;
        QVERIFY(!profileFromAnswers(answers, &error)->wake);
    }

    // ---- The assistant ----

    void assistantFillsInWhatIsKnown() {
        World world;
        MoonlightHost pc = moonlightPc(QStringLiteral("LIVING-ROOM-PC"), QStringLiteral("192.168.1.10"));
        pc.mac = exampleMac();
        pc.serverCertificateSaved = true;
        pc.apps = QStringList{QStringLiteral("Steam Big Picture"), QStringLiteral("Desktop")};
        world.hosts = {pc};
        world.tailscale = tailnet({peer(QStringLiteral("living-room-pc"), QStringLiteral("windows"))});
        world.devices = {kAppleTv};
        SetupAssistant assistant(world.readers(), {});
        settle();
        QCOMPARE(child<QLineEdit>(assistant, "nameEdit")->text(), QStringLiteral("LIVING-ROOM-PC"));
        press(assistant, "nextButton");
        QCOMPARE(assistant.page(), 1);
        QVERIFY(child<QRadioButton>(assistant, "wayHomeDevice")->isChecked());
        QCOMPARE(child<QLineEdit>(assistant, "macEdit")->text(), kMac);
        QCOMPARE(world.arpReads, 0);
        QVERIFY(textOf(assistant, "macNote").contains(QStringLiteral("Wi-Fi")));
        press(assistant, "nextButton");
        QCOMPARE(child<QListWidget>(assistant, "openList")->currentItem()->text(), QStringLiteral("Desktop"));
        QVERIFY(child<QLabel>(assistant, "openNote")->isHidden());
        press(assistant, "nextButton");
        QCOMPARE(assistant.page(), 3);
        QTRY_VERIFY(textOf(assistant, "setupCheckLabel").contains(QStringLiteral("Sunshine is ready")));
        QCOMPARE(world.script->wakersCreated, 0);  // nothing is sent without being asked
        press(assistant, "nextButton");
        QCOMPARE(static_cast<QDialog&>(assistant).result(), int{QDialog::Accepted});
        const Profile profile = assistant.result();
        QCOMPARE(profile.check.host, QStringLiteral("living-room-pc.example-tailnet.ts.net"));
        QCOMPARE(profile.wake->homeDevice, QStringLiteral("apple-tv"));
        QCOMPARE(profile.client.appName, QStringLiteral("Desktop"));
    }

    void assistantFindsTheNetworkCardOnTheHomeNetwork() {
        World world;
        world.arp = {{QStringLiteral("192.168.1.10"), exampleMac()}};
        world.script->statuses = {ProbeStatus::Refused};  // any sign of life will do
        SetupAssistant assistant(world.readers(), {});
        settle();
        press(assistant, "nextButton");
        QCOMPARE(assistant.page(), 0);
        QVERIFY(!problemOf(assistant).isEmpty());
        child<QLineEdit>(assistant, "addressEdit")->setText(QStringLiteral("192.168.1.10"));
        press(assistant, "nextButton");
        QCOMPARE(problemOf(assistant), QStringLiteral("Give the PC a name."));
        QTest::keyClicks(child<QLineEdit>(assistant, "nameEdit"), QStringLiteral("Gaming PC"));
        QVERIFY(problemOf(assistant).isEmpty());  // an edit takes the complaint away
        press(assistant, "nextButton");
        QCOMPARE(assistant.page(), 1);
        QTRY_COMPARE(child<QLineEdit>(assistant, "macEdit")->text(), kMac);
        QVERIFY(textOf(assistant, "macNote").contains(QStringLiteral("192.168.1.10")));
        QVERIFY(textOf(assistant, "macNote").contains(QStringLiteral("Compare")));
        QVERIFY(child<QRadioButton>(assistant, "wayThisNetwork")->isChecked());
        QCOMPARE(world.arpReads, 1);
        press(assistant, "backButton");
        press(assistant, "nextButton");
        QCOMPARE(world.arpReads, 1);  // the same PC: the answers stay
    }

    void assistantAsksForTheNetworkCardWhenNobodyKnowsIt() {
        World world;
        MoonlightHost pc = moonlightPc(QStringLiteral("PC"), QStringLiteral("192.168.1.10"));
        pc.mac = MacAddress(MacAddress::Bytes{});
        world.hosts = {pc};
        SetupAssistant assistant(world.readers(), {});
        settle();
        press(assistant, "nextButton");
        QTRY_VERIFY(textOf(assistant, "macNote").contains(QStringLiteral("Physical address (MAC)")));
        QVERIFY(child<QLineEdit>(assistant, "macEdit")->text().isEmpty());
        press(assistant, "nextButton");
        QCOMPARE(assistant.page(), 1);
        QVERIFY(!problemOf(assistant).isEmpty());
        QTest::keyClicks(child<QLineEdit>(assistant, "macEdit"), QStringLiteral("00-00-5e-00-53-2a"));
        press(assistant, "nextButton");
        QCOMPARE(assistant.page(), 2);
        QVERIFY(textOf(assistant, "openNote").contains(QStringLiteral("PIN")));  // not paired yet
    }

    void assistantExplainsHowToGetADeviceAtHome() {
        World world;
        world.hosts = {moonlightPc(QStringLiteral("PC"), QStringLiteral("192.168.1.10"))};
        world.tailscale = tailnet({}, QStringLiteral("Stopped"));
        SetupAssistant assistant(world.readers(), {});
        settle();
        QVERIFY(textOf(assistant, "computerNote").contains(QStringLiteral("not connected")));
        press(assistant, "nextButton");
        choose(assistant, "wayHomeDevice");
        QVERIFY(textOf(assistant, "deviceHelp").contains(QStringLiteral("Turn Tailscale on")));
        world.tailscale = tailnet({});
        press(assistant, "lookAgainButton");
        QTRY_VERIFY(textOf(assistant, "deviceHelp").contains(QStringLiteral("Apple TV")));
        press(assistant, "nextButton");
        QCOMPARE(assistant.page(), 1);
        QVERIFY(problemOf(assistant).contains(QStringLiteral("no device")));
        world.devices = {kAppleTv};
        press(assistant, "lookAgainButton");
        QTRY_COMPARE(child<QListWidget>(assistant, "deviceList")->count(), 1);
        QCOMPARE(child<QListWidget>(assistant, "deviceList")->item(0)->text(),
                 QStringLiteral("apple-tv (Apple TV), online, sends to 192.168.1.255"));
        assistant.back();
        QVERIFY(!textOf(assistant, "computerNote").contains(QStringLiteral("not connected")));
    }

    void assistantKeepsWhatIsBeingTypedWhenTailscaleAnswers() {
        World world;
        world.tailscale = tailnet({peer(QStringLiteral("studio"), QStringLiteral("windows"))});
        SetupAssistant assistant(world.readers(), {});
        child<QLineEdit>(assistant, "addressEdit")->setText(QStringLiteral("192.168.1.10"));
        settle();
        auto* list = child<QListWidget>(assistant, "computerList");
        QCOMPARE(list->count(), 2);
        QCOMPARE(list->currentRow(), 1);

        SetupAssistant untouched(world.readers(), {});
        settle();
        QCOMPARE(child<QListWidget>(untouched, "computerList")->currentRow(), 0);
        QCOMPARE(child<QLineEdit>(untouched, "nameEdit")->text(), QStringLiteral("studio"));
    }

    void lateTailscaleKeepsTheAcceptedMethodAndRefreshesOnBack() {
        World world;
        world.hosts = {moonlightPc(QStringLiteral("PC"), QStringLiteral("192.168.1.10"))};
        world.hosts.front().mac = exampleMac();
        world.tailscale = tailnet({peer(QStringLiteral("pc"), QStringLiteral("windows")),
                                   peer(QStringLiteral("studio"), QStringLiteral("windows"))});
        world.devices = {kAppleTv};
        SetupAssistant assistant(world.readers(), {});
        assistant.next();
        QVERIFY(child<QRadioButton>(assistant, "wayThisNetwork")->isChecked());
        assistant.next();  // take the displayed suggestion before delivery of the queued answer
        QCOMPARE(assistant.page(), 2);
        settle();
        assistant.next();
        QCOMPARE(assistant.result().wake->destinationMode, WakeDestination::LocalNetworks);
        assistant.back();
        assistant.back();
        assistant.back();
        QCOMPARE(child<QListWidget>(assistant, "computerList")->count(), 3);
        QVERIFY(!textOf(assistant, "computerNote").contains(QStringLiteral("Looking")));
        assistant.next();
        assistant.next();
        assistant.next();
        QCOMPARE(assistant.result().check.host, QStringLiteral("pc.example-tailnet.ts.net"));
        QCOMPARE(assistant.result().wake->destinationMode, WakeDestination::LocalNetworks);
    }

    void prefersThePcsNetworkAndKeepsTheApp() {
        World world;
        world.hosts = {moonlightPc(QStringLiteral("PC"), QStringLiteral("192.168.1.10"))};
        world.hosts.front().mac = exampleMac();
        world.hosts.front().apps = {QStringLiteral("Desktop"), QStringLiteral("Steam")};
        world.tailscale = tailnet({});
        auto office = kAppleTv;
        office.broadcastAddress = QStringLiteral("10.0.0.255");
        auto offline = kAppleTv;
        offline.online = false;
        world.devices = {office, offline, kAppleTv};
        SetupAssistant assistant(world.readers(), {});
        settle();
        assistant.next();
        auto* list = child<QListWidget>(assistant, "deviceList");
        QCOMPARE(list->currentRow(), 2);
        QVERIFY(list->item(0)->text() != list->item(2)->text());
        assistant.next();
        child<QListWidget>(assistant, "openList")->setCurrentRow(1);
        assistant.back();
        assistant.next();
        assistant.next();
        QCOMPARE(assistant.result().client.appName, QStringLiteral("Steam"));
        QCOMPARE(assistant.result().wake->target.destination, std::string("192.168.1.255"));
    }

    void homeNetworkRankingUsesTheActualPrefix() {
        auto wide = kAppleTv;
        wide.prefixLength = 23;  // 192.168.0.0 to 192.168.1.255
        auto narrow = kAppleTv;
        narrow.prefixLength = 25;  // 192.168.1.128 to 192.168.1.255
        QCOMPARE(preferredHomeDevice({narrow, wide}, QStringLiteral("192.168.0.10")), 1);
        QCOMPARE(preferredHomeDevice({narrow, kAppleTv}, QStringLiteral("192.168.1.10")), 1);
        QCOMPARE(preferredHomeDevice({}, QStringLiteral("192.168.0.10")), -1);
    }

    void noClaimsAboutUnreadableSettings() {
        World world;
        auto readers = world.readers();
        readers.moonlight = [] { return MoonlightReadResult{false, QStringLiteral("Access denied"), {}}; };
        SetupAssistant assistant(readers, {});
        settle();
        const QString note = textOf(assistant, "computerNote");
        QVERIFY(note.contains(QStringLiteral("Access denied")));
        QVERIFY(note.contains(QStringLiteral("Tailscale")));
        QVERIFY(!note.contains(QStringLiteral("has no saved")));
    }

    void assistantRefusesATakenName() {
        World world;
        world.hosts = {moonlightPc(QStringLiteral("PC"), QStringLiteral("192.168.1.10"))};
        SetupAssistant assistant(world.readers(), {QStringLiteral("pc")});
        settle();
        press(assistant, "nextButton");
        QCOMPARE(assistant.page(), 0);
        QVERIFY(problemOf(assistant).contains(QStringLiteral("already")));
    }

    void wakeTest_data() {
        QTest::addColumn<QList<int>>("statuses");
        QTest::addColumn<bool>("wakeOk");
        QTest::addColumn<QString>("expected");
        QTest::addColumn<int>("sends");
        const int off = int(ProbeStatus::TimedOut);
        const int ready = int(ProbeStatus::Ready);
        // The first status answers the check that the page makes by itself.
        const int refused = int(ProbeStatus::Refused);
        const int notReady = int(ProbeStatus::NotReady);
        const int dns = int(ProbeStatus::ResolveFailed);
        QTest::newRow("fast reply") << QList<int>{off, off, off, ready} << true << QStringLiteral("too soon") << 1;
        QTest::newRow("recently ready") << QList<int>{ready, off, off, ready} << true << QStringLiteral("shortly before") << 1;
        QTest::newRow("one lost check") << QList<int>{ready, off, ready} << true << QStringLiteral("nothing was sent") << 0;
        QTest::newRow("not asleep") << QList<int>{ready} << true << QStringLiteral("nothing was sent") << 0;
        QTest::newRow("on without Sunshine") << QList<int>{off, refused, ready} << true << QStringLiteral("seems to be on") << 0;
        QTest::newRow("reply before send") << QList<int>{off, off, refused} << true << QStringLiteral("seems to be on") << 0;
        QTest::newRow("DNS failed") << QList<int>{off, dns} << true << QStringLiteral("name") << 0;
        QTest::newRow("refused after send") << QList<int>{off, off, off, refused} << true << QStringLiteral("Sunshine") << 1;
        QTest::newRow("other response") << QList<int>{off, off, off, notReady} << true << QStringLiteral("Sunshine") << 1;
        QTest::newRow("no answer") << QList<int>{off} << true << QStringLiteral("Wake-on-LAN") << 1;
        QTest::newRow("not sent") << QList<int>{off} << false << QStringLiteral("could not be sent") << 1;
    }
    void wakeTest() {
        QFETCH(QList<int>, statuses);
        QFETCH(bool, wakeOk);
        QFETCH(QString, expected);
        QFETCH(int, sends);
        World world;
        world.hosts = {moonlightPc(QStringLiteral("PC"), QStringLiteral("192.168.1.10"))};
        world.hosts.front().mac = exampleMac();
        world.script->statuses.clear();
        for (int status : std::as_const(statuses)) world.script->statuses.push_back(static_cast<ProbeStatus>(status));
        world.script->wakeOk = wakeOk;
        int launches = 0;
        world.script->onLaunch = [&launches] { ++launches; };
        SetupAssistant assistant(world.readers(), {});
        assistant.sessionConfigHook = [](SessionConfig& config) {
            config.pollIntervalMs = 5;
            config.overallTimeoutMs = 200;
        };
        settle();
        for (int i = 0; i < 3; ++i) press(assistant, "nextButton");
        QCOMPARE(assistant.page(), 3);
        QTRY_VERIFY(child<QPushButton>(assistant, "setupCheckButton")->isEnabled());
        press(assistant, "setupWakeButton");
        QVERIFY(!child<QPushButton>(assistant, "setupStopButton")->isHidden());
        QTRY_VERIFY(child<QPushButton>(assistant, "setupStopButton")->isHidden());
        QVERIFY2(textOf(assistant, "setupWakeLabel").contains(expected), qPrintable(textOf(assistant, "setupWakeLabel")));
        QVERIFY(!textOf(assistant, "setupWakeLabel").contains(QStringLiteral("It works")));
        QCOMPARE(world.script->wakersCreated, sends);
        QCOMPARE(launches, 0);
        QVERIFY(child<QPushButton>(assistant, "setupCheckButton")->isEnabled());
    }

    void wakeTimeoutAdviceFollowsTheChosenMethod() {
        for (const auto way : {Way::Command, Way::HomeDevice, Way::ThisNetwork}) {
            World world;
            world.hosts = {moonlightPc(QStringLiteral("PC"), QStringLiteral("192.168.1.10"))};
            world.hosts.front().mac = exampleMac();
            world.tailscale = tailnet({});
            world.devices = {kAppleTv};
            world.script->statuses = {ProbeStatus::TimedOut};
            SetupAssistant assistant(world.readers(), {});
            assistant.sessionConfigHook = [](SessionConfig& config) {
                config.pollIntervalMs = 5;
                config.overallTimeoutMs = 100;
            };
            settle();
            assistant.next();
            if (way == Way::Command) {
                choose(assistant, "wayCommand");
                child<QLineEdit>(assistant, "setupProgramEdit")->setText(QStringLiteral("/usr/bin/true"));
            } else if (way == Way::ThisNetwork) {
                choose(assistant, "wayThisNetwork");
            }
            assistant.next();
            assistant.next();
            QCOMPARE(assistant.page(), 3);
            press(assistant, "setupWakeButton");
            QTRY_VERIFY(child<QPushButton>(assistant, "setupStopButton")->isHidden());
            const QString text = textOf(assistant, "setupWakeLabel");
            if (way == Way::Command) {
                QVERIFY(text.contains(QStringLiteral("command")));
                QVERIFY(!text.contains(QStringLiteral("Wake-on-LAN")));
            } else if (way == Way::ThisNetwork) {
                QVERIFY(text.contains(QStringLiteral("same network")));
            } else {
                QVERIFY(text.contains(kAppleTv.name));
            }
        }
    }

    void wakeTestKeepsKeyboardFocusAndStopsBeforeSending() {
        World world;
        world.hosts = {moonlightPc(QStringLiteral("PC"), QStringLiteral("192.168.1.10"))};
        world.hosts.front().mac = exampleMac();
        world.script->statuses = {ProbeStatus::TimedOut};
        SetupAssistant assistant(world.readers(), {});
        assistant.show();
        settle();
        for (int i = 0; i < 3; ++i) assistant.next();
        auto* test = child<QPushButton>(assistant, "setupWakeButton");
        auto* stop = child<QPushButton>(assistant, "setupStopButton");
        test->setFocus();
        QTRY_VERIFY(test->hasFocus());
        QTest::keyClick(test, Qt::Key_Space);
        QVERIFY(stop->hasFocus());
        QTest::keyClick(stop, Qt::Key_Space);
        QVERIFY(test->hasFocus());
        settle();
        QVERIFY(assistant.isVisible());
        QCOMPARE(world.script->wakersCreated, 0);
    }

    void wakeTestOfACommandIsApprovedFirstAndStops() {
        World world;
        world.hosts = {moonlightPc(QStringLiteral("PC"), QStringLiteral("192.168.1.10"))};
        world.script->statuses = {ProbeStatus::TimedOut};
        SetupAssistant assistant(world.readers(), {});
        settle();
        press(assistant, "nextButton");
        choose(assistant, "wayCommand");
        press(assistant, "nextButton");
        QCOMPARE(assistant.page(), 1);
        child<QLineEdit>(assistant, "setupProgramEdit")->setText(QStringLiteral("/usr/bin/true"));
        child<QLineEdit>(assistant, "setupArgumentsEdit")->setText(QStringLiteral("me@example.net \"wake pc\""));
        press(assistant, "nextButton");
        press(assistant, "nextButton");
        QCOMPARE(assistant.page(), 3);
        QVERIFY(world.approved.empty());  // reaching the page runs nothing
        press(assistant, "setupWakeButton");
        QCOMPARE(world.approved.size(), std::size_t{1});
        QCOMPARE(world.approved.front().wake->arguments, (QStringList{QStringLiteral("me@example.net"), QStringLiteral("wake pc")}));
        press(assistant, "setupStopButton");
        QCOMPARE(textOf(assistant, "setupWakeLabel"), QStringLiteral("The test was stopped."));
        press(assistant, "setupWakeButton");
        assistant.reject();  // closing ends a running test
        settle();
    }

    void assistantFromTheWindowSavesAndApproves() {
        QTemporaryDir dir;
        const ProfileStore store(dir.filePath(QStringLiteral("profiles.json")));
        MainWindow window(store, fakeFactories(std::make_shared<Script>()));
        window.setMoonlightReader([] {
            return MoonlightReadResult{true, QString(), {moonlightPc(QStringLiteral("PC"), QStringLiteral("192.168.1.10"))}};
        });
        QTimer driver;
        connect(&driver, &QTimer::timeout, [] {
            auto* assistant = qobject_cast<SetupAssistant*>(QApplication::activeModalWidget());
            if (!assistant) return;
            if (assistant->page() == 1) {
                choose(*assistant, "wayCommand");
                child<QLineEdit>(*assistant, "setupProgramEdit")->setText(QStringLiteral("/usr/bin/true"));
            }
            press(*assistant, "nextButton");
        });
        driver.start(20);
        window.setUpComputer();
        driver.stop();
        QCOMPARE(window.profiles().size(), std::size_t{1});
        QCOMPARE(store.load().profiles.front().wake->program, QStringLiteral("/usr/bin/true"));
        const ProgramApprovals approvals(ProgramApprovals::pathBeside(store.path()));
        QVERIFY(approvals.unapproved(window.profiles().front()).empty());
    }

    // ---- The editor ----

    void editorShowsAndChangesTheNewFields() {
        Profile profile = sampleProfile(QStringLiteral("PC"), true, false);
        ProfileEditorDialog dialog(profile, false);
        QVERIFY(!dialog.moreOptionsShown());
        dialog.applyHomeDevice(kAppleTv);
        child<QGroupBox>(dialog, "backupBox")->setChecked(true);
        child<QComboBox>(dialog, "backupMethodCombo")->setCurrentIndex(1);
        child<QLineEdit>(dialog, "backupProgramEdit")->setText(QStringLiteral("/usr/bin/ssh"));
        child<QLineEdit>(dialog, "backupArgumentsEdit")->setText(QStringLiteral("pi@example.net \"wake pc\""));
        child<QSpinBox>(dialog, "backupTimeoutSpin")->setValue(33);
        child<QLineEdit>(dialog, "sshUserEdit")->setText(QStringLiteral("player"));
        QString error;
        auto collected = dialog.collect(&error);
        QVERIFY2(collected.has_value(), qPrintable(error));
        QCOMPARE(collected->wake->homeDevice, QStringLiteral("apple-tv"));
        QCOMPARE(collected->wake->target.destination, std::string("192.168.1.255"));
        QCOMPARE(collected->wake->backup->arguments, (QStringList{QStringLiteral("pi@example.net"), QStringLiteral("wake pc")}));
        QCOMPARE(collected->wake->backup->timeoutSeconds, 33);
        QCOMPARE(collected->client.sshUser, QStringLiteral("player"));

        ProfileEditorDialog again(*collected, false);
        QVERIFY(again.moreOptionsShown());  // something in there is set
        QCOMPARE(toJson(*again.collect(&error)), toJson(*collected));
        child<QGroupBox>(again, "backupBox")->setChecked(false);
        QVERIFY(!again.collect(&error)->wake->backup);
        child<QLineEdit>(again, "sshUserEdit")->setText(QStringLiteral("-oProxy"));
        QVERIFY(!again.collect(&error));
        QVERIFY2(error.startsWith(QStringLiteral("SSH user")), qPrintable(error));
    }

    void editorBackupPacketKeepsWhatIsNotShown() {
        Profile profile = sampleProfile(QStringLiteral("PC"), false, false);
        profile.wake = WakeConfig::command(QStringLiteral("/usr/bin/true"), {});
        WakeRoute backup;
        backup.mac = exampleMac();
        backup.target.destination = "192.168.1.255";
        backup.target.ports = {4000};
        backup.target.repeat = 2;
        profile.wake->backup = backup;
        ProfileEditorDialog dialog(profile, false);
        QString error;
        auto collected = dialog.collect(&error);
        QVERIFY2(collected.has_value(), qPrintable(error));
        QCOMPARE(toJson(*collected), toJson(profile));
        // The command has no address of its own to lend.
        child<QLineEdit>(dialog, "backupMacEdit")->clear();
        QVERIFY(!dialog.collect(&error));
        QVERIFY2(error.contains(QStringLiteral("Second way")), qPrintable(error));
    }

    void editorSwitchesBetweenPacketAndCommand() {
        ProfileEditorDialog dialog(sampleProfile(QStringLiteral("PC"), true, false), false);
        auto* method = child<QComboBox>(dialog, "wakeMethodCombo");
        method->setCurrentIndex(1);
        QCOMPARE(child<QSpinBox>(dialog, "resendSpin")->value(), 0);  // a command runs once
        QString error;
        QVERIFY(!dialog.collect(&error));
        QVERIFY2(error.startsWith(QStringLiteral("Wake command")), qPrintable(error));
        child<QLineEdit>(dialog, "wakeProgramEdit")->setText(QStringLiteral("ssh"));
        QVERIFY(!dialog.collect(&error));
        QVERIFY2(error.contains(QStringLiteral("full path")), qPrintable(error));
        child<QLineEdit>(dialog, "wakeProgramEdit")->setText(QStringLiteral("/usr/bin/ssh"));
        child<QLineEdit>(dialog, "wakeArgumentsEdit")->setText(QStringLiteral("\"open"));
        QVERIFY(!dialog.collect(&error));
        child<QLineEdit>(dialog, "wakeArgumentsEdit")->setText(QStringLiteral("pi@example.net wake-pc"));
        auto collected = dialog.collect(&error);
        QVERIFY2(collected.has_value(), qPrintable(error));
        QCOMPARE(collected->wake->method, WakeMethod::Command);
        QCOMPARE(collected->wake->arguments.size(), 2);
        method->setCurrentIndex(0);
        QCOMPARE(child<QSpinBox>(dialog, "resendSpin")->value(), 15);
        collected = dialog.collect(&error);
        QCOMPARE(collected->wake->method, WakeMethod::MagicPacket);
        QVERIFY(collected->wake->program.isEmpty());
    }

    void resendIntervalsBelongToTheirWakeMethod() {
        Profile profile = sampleProfile(QStringLiteral("PC"), true, false);
        ProfileEditorDialog dialog(profile, false);
        auto* method = child<QComboBox>(dialog, "wakeMethodCombo");
        auto* resend = child<QSpinBox>(dialog, "resendSpin");
        for (int seconds : {30, 0}) {
            profile.wake->resendSeconds = seconds;
            dialog.setProfile(profile);
            method->setCurrentIndex(1);
            QCOMPARE(resend->value(), 0);
            resend->setValue(10);
            method->setCurrentIndex(0);
            QCOMPARE(resend->value(), seconds);
            method->setCurrentIndex(1);
            QCOMPARE(resend->value(), 10);
        }
    }

    void editorReportsOnlyTheWakeMethodItTested() {
        ProfileEditorDialog dialog(sampleProfile(QStringLiteral("PC"), true, false), false);
        dialog.setWakerFactory([](const WakeConfig&, QObject* parent) -> Waker* { return new FakeWaker(true, parent); });
        child<QComboBox>(dialog, "wakeMethodCombo")->setCurrentIndex(1);
        child<QLineEdit>(dialog, "wakeProgramEdit")->setText(QStringLiteral("/usr/bin/true"));
        press(dialog, "wakeTestButton");
        QTRY_VERIFY(textOf(dialog, "wakeTestLabel").contains(QStringLiteral("command")));
        QVERIFY(!textOf(dialog, "wakeTestLabel").contains(QStringLiteral("packets left")));
        child<QGroupBox>(dialog, "backupBox")->setChecked(true);
        child<QComboBox>(dialog, "backupMethodCombo")->setCurrentIndex(1);
        child<QLineEdit>(dialog, "backupProgramEdit")->setText(QStringLiteral("/usr/bin/false"));
        press(dialog, "wakeTestButton");
        QTRY_VERIFY(textOf(dialog, "wakeTestLabel").contains(QStringLiteral("routes")));
        QVERIFY(!textOf(dialog, "wakeTestLabel").contains(QStringLiteral("packets left")));
    }

    void editorPicksADeviceAtHome() {
        ProfileEditorDialog dialog(sampleProfile(QStringLiteral("PC"), true, false), false);
        TailscaleStatus status = tailnet({}, QStringLiteral("Stopped"));
        dialog.setTailscaleReaderFactory([&status](QObject* parent) -> TailscaleReader* { return new FakeTailscaleReader(status, parent); });
        press(dialog, "findHomeDeviceButton");
        QTRY_VERIFY(textOf(dialog, "wakeTestLabel").contains(QStringLiteral("not connected")));
        status = tailnet({});
        press(dialog, "findHomeDeviceButton");
        QTRY_VERIFY(textOf(dialog, "wakeTestLabel").contains(QStringLiteral("Apple TV")));
        dialog.setHomeDeviceFinder([](const TailscaleStatus&) { return std::vector<HomeDeviceOption>{kAppleTv}; });
        QTimer picker;
        connect(&picker, &QTimer::timeout, [] {
            auto* modal = qobject_cast<QDialog*>(QApplication::activeModalWidget());
            if (modal && modal->objectName() == QLatin1String("homeDevicePicker")) modal->accept();
        });
        picker.start(10);
        press(dialog, "findHomeDeviceButton");
        QTRY_COMPARE(child<QLineEdit>(dialog, "homeDeviceEdit")->text(), QStringLiteral("apple-tv"));
        QCOMPARE(child<QLineEdit>(dialog, "destinationEdit")->text(), QStringLiteral("192.168.1.255"));
    }

    void editorTestWakeUsesTheFactory() {
        ProfileEditorDialog dialog(sampleProfile(QStringLiteral("PC"), true, false), false);
        int made = 0;
        dialog.setWakerFactory([&made](const WakeConfig&, QObject* parent) -> Waker* {
            ++made;
            return new FakeWaker(true, parent);
        });
        press(dialog, "wakeTestButton");
        QVERIFY(!child<QPushButton>(dialog, "wakeTestButton")->isEnabled());
        press(dialog, "wakeTestButton");  // never two tests in flight
        QTRY_VERIFY(textOf(dialog, "wakeTestLabel").startsWith(QStringLiteral("Sent:")));
        QVERIFY(child<QPushButton>(dialog, "wakeTestButton")->isEnabled());
        QCOMPARE(made, 1);
    }

    void editorOpensMoreOptionsForAProblemInside() {
        ProfileEditorDialog dialog(sampleProfile(QStringLiteral("PC"), true, false), false);
        child<QLineEdit>(dialog, "portsEdit")->setText(QStringLiteral("x"));
        QTimer closer;
        connect(&closer, &QTimer::timeout, [] {
            if (auto* modal = qobject_cast<QDialog*>(QApplication::activeModalWidget())) modal->reject();
        });
        closer.start(10);
        child<QDialogButtonBox>(dialog, "buttons")->button(QDialogButtonBox::Ok)->click();
        closer.stop();
        QVERIFY(dialog.moreOptionsShown());
        QVERIFY(static_cast<QDialog&>(dialog).result() != QDialog::Accepted);
    }

    void editorScrollsUpAndDownOnly() {
        ProfileEditorDialog dialog(sampleProfile(QStringLiteral("PC"), true, false), false);
        dialog.show();
        dialog.setMoreOptionsShown(true);
        settle();
        dialog.resize(300, 300);
        settle();
        auto* area = dialog.findChild<QScrollArea*>();
        QVERIFY(area);
        QVERIFY(area->verticalScrollBar()->maximum() > 0);
        QCOMPARE(area->horizontalScrollBar()->maximum(), 0);
    }

    void editorScrollingDoesNotChangeValues() {
        ProfileEditorDialog dialog(sampleProfile(QStringLiteral("PC"), true, false), false);
        auto* spin = child<QSpinBox>(dialog, "resendSpin");
        QWheelEvent wheel(QPointF(5, 5), QPointF(5, 5), QPoint(), QPoint(0, 120), Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase, false);
        QApplication::sendEvent(spin, &wheel);
        QCOMPARE(spin->value(), 15);
    }

    // ---- Picture qualities ----

    void qualitiesListKeepsTheOneInUse() {
        QualitiesEditor editor;
        editor.addPresets();
        QCOMPARE(editor.qualities().size(), std::size_t{2});
        QVERIFY(editor.selected().isEmpty());
        editor.addPresets();
        QCOMPARE(editor.qualities().size(), std::size_t{2});
        editor.setQualities(editor.qualities(), QStringLiteral("away"));
        QCOMPARE(editor.selected(), QStringLiteral("Away"));
        StreamQuality renamed = editor.qualities()[1];
        renamed.name = QStringLiteral("Hotel");
        editor.replace(1, renamed);
        QCOMPARE(editor.selected(), QStringLiteral("Hotel"));
        editor.remove(1);
        QVERIFY(editor.selected().isEmpty());
        while (editor.qualities().size() < static_cast<std::size_t>(ClientConfig::kMaxQualities)) {
            StreamQuality more;
            more.name = QString::number(editor.qualities().size());
            editor.add(more);
        }
        QVERIFY(!child<QPushButton>(editor, "qualityAddButton")->isEnabled());
        editor.add(renamed);
        QCOMPARE(editor.qualities().size(), static_cast<std::size_t>(ClientConfig::kMaxQualities));
    }

    void qualityDialogRoundTripsAndChecks() {
        StreamQuality odd;
        odd.name = QStringLiteral("Odd");
        odd.width = 1720;
        odd.height = 720;
        odd.fps = 90;
        odd.bitrateKbps = 12345;  // shown as 12.3 Mbps
        odd.hdr = QStringLiteral("on");
        odd.codec = QStringLiteral("AV1");
        for (const StreamQuality& quality : {odd, app::presetQualities()[0], app::presetQualities()[1]}) {
            const StreamQuality back = QualityDialog(quality, {}).quality();
            QCOMPARE(describe(back), describe(quality));
            QCOMPARE(back.name, quality.name);
            Profile profile = sampleProfile(QStringLiteral("PC"), false, false);
            profile.client.preset = ClientConfig::Preset::Moonlight;
            profile.client.launchMode = QStringLiteral("stream");
            profile.client.appName = QStringLiteral("Desktop");
            profile.client.qualities = {quality};
            QCOMPARE(clientConfigError(profile.client), QString());
        }
        QualityDialog dialog(odd, app::presetQualities());
        QVERIFY(dialog.problem().isEmpty());
        child<QLineEdit>(dialog, "qualityNameEdit")->setText(QStringLiteral(" away "));
        QVERIFY(dialog.problem().contains(QStringLiteral("already")));
        child<QLineEdit>(dialog, "qualityNameEdit")->setText(QStringLiteral("Slow"));
        child<QSpinBox>(dialog, "qualityFpsSpin")->setValue(5);
        QVERIFY(!dialog.problem().isEmpty());
        child<QSpinBox>(dialog, "qualityFpsSpin")->setValue(30);
        child<QDoubleSpinBox>(dialog, "qualityBitrateSpin")->setValue(0.2);
        QVERIFY(!dialog.problem().isEmpty());
        child<QDoubleSpinBox>(dialog, "qualityBitrateSpin")->setValue(2.5);
        QVERIFY(dialog.problem().isEmpty());
        QCOMPARE(dialog.quality().bitrateKbps, 2500);
    }
};

int main(int argc, char** argv) {
    // Reject a home-folder TMPDIR before creating any temporary fixtures.
    const QString problem = temporaryFolderProblem();
    if (!problem.isEmpty()) {
        qCritical("%s", qPrintable(problem));
        return 1;
    }
    qputenv("QT_QPA_PLATFORM", QByteArrayLiteral("offscreen"));
    qputenv("WAKEDECK_TAILSCALE_CLI", QByteArrayLiteral("/nonexistent/wakedeck-test-tailscale"));
    qputenv("WAKEDECK_MOONLIGHT_PLIST", QByteArrayLiteral("/nonexistent/wakedeck-test-moonlight.plist"));
    QTemporaryDir settingsDir;
    if (!settingsDir.isValid()) return 1;
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settingsDir.path());
    QSettings::setPath(QSettings::IniFormat, QSettings::SystemScope, settingsDir.path());
    QApplication app(argc, argv);
    QCoreApplication::setOrganizationName(QStringLiteral("WakeDeckTests"));
    QCoreApplication::setApplicationName(QStringLiteral("test_setup"));
    SetupTest test;
    return QTest::qExec(&test, argc, argv);
}

#include "test_setup.moc"
