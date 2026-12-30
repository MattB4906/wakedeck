// Around playing: the choice for one run, the options Moonlight gets, an app
// that is already open on the PC, closer checks around the usual time, and what
// happens when the client closes. Everything runs on fakes; Moonlight's saved
// computers are invented.
#include <QtTest>

#include <QAction>
#include <QApplication>
#include <QDialog>
#include <QComboBox>
#include <QMenu>
#include <QDir>
#include <QFile>
#include <QLabel>
#include <QPushButton>
#include <QSettings>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <memory>
#include <optional>

#include "app/MainWindow.h"
#include "app/PlayPanel.h"
#include "app/RunController.h"
#include "engine/AfterPlayWatch.h"
#include "engine/ClientLauncher.h"
#include "engine/MoonlightLog.h"
#include "engine/PlayChoice.h"
#include "engine/StreamArguments.h"
#include "engine/UrlCommand.h"
#include "fake_run.h"

using namespace wakedeck::app;

namespace {

constexpr int kDesktopId = 101;
constexpr int kSteamId = 202;
constexpr int kUnknownId = 999;

StreamQuality quality(const QString& name, int width = 0, int height = 0, int fps = 0, int bitrate = 0) {
    StreamQuality q;
    q.name = name;
    q.width = width;
    q.height = height;
    q.fps = fps;
    q.bitrateKbps = bitrate;
    return q;
}

Profile streamingProfile() {
    Profile profile = sampleProfile(QStringLiteral("PC"), true, false);
    profile.client.preset = ClientConfig::Preset::Moonlight;
    profile.client.path = QStringLiteral("/usr/bin/true");
    profile.client.launchMode = QStringLiteral("stream");
    profile.client.appName = QStringLiteral("Desktop");
    profile.client.qualities = {quality(QStringLiteral("Home"), 2560, 1440, 120, 80000), quality(QStringLiteral("Away"), 1920, 1080, 60)};
    profile.client.quality = QStringLiteral("Home");
    return profile;
}

MoonlightReadResult savedHosts() {
    MoonlightHost host;
    host.name = QStringLiteral("Some other name");
    host.uuid = QStringLiteral("EXAMPLE-ID");
    host.manualAddress = QStringLiteral("192.0.2.10");
    host.appList = {MoonlightApp{kDesktopId, QStringLiteral("Desktop"), false}, MoonlightApp{kSteamId, QStringLiteral("Steam & Co"), false},
                    MoonlightApp{303, QStringLiteral("Private"), true}};
    host.apps = {QStringLiteral("Desktop"), QStringLiteral("Steam & Co")};
    return {true, QString(), {host}};
}

ServerInfo serverWith(int currentGame) {
    ServerInfo server;
    server.uniqueId = QStringLiteral("example-id");
    server.state = currentGame ? QStringLiteral("busy") : QStringLiteral("free");
    server.currentGame = currentGame;
    return server;
}

InterfaceDescription interfaceWith(const char* address, bool tunnel = false) {
    InterfaceDescription interface;
    interface.isUp = interface.isRunning = true;
    interface.canBroadcast = !tunnel;
    interface.isPointToPoint = tunnel;
    interface.entries.push_back({QHostAddress(QString::fromLatin1(address)), QHostAddress()});
    return interface;
}

PlaySettings quickSettings() {
    PlaySettings settings;
    settings.shortSessionMs = 0;
    settings.checkIntervalMs = 5;
    settings.checkLimitMs = 200;
    settings.resultShownMs = 50;
    return settings;
}

struct Bench {
    explicit Bench(std::vector<ProbeStatus> statuses = {ProbeStatus::Ready}) {
        script->statuses = std::move(statuses);
        runs.setMoonlightReader([this] {
            ++reads;
            return savedHosts();
        });
        runs.setInterfacesReader([this] { return interfaces; });
        runs.setPlaySettings(quickSettings());
        runs.setNotifier(std::make_unique<FakeNotifier>(log));
        runs.setAppActivePredicate([this] { return log->active; });
        QObject::connect(&runs, &RunController::runFinished, &runs, [this](Outcome o) { outcome = o; });
        QObject::connect(&runs, &RunController::quitRequested, &runs, [this] { ++quits; });
        QObject::connect(&runs, &RunController::afterPlayFinished, &runs,
                         [this](const QString&, AfterPlayResult result) { results.push_back(result); });
        QObject::connect(&runs, &RunController::clientClosed, &runs, [this] { ++closed; });
    }
    // Connects to a computer whose client, a real process, lives for a second.
    bool play(const Profile& profile = streamingProfile()) {
        script->launchPid = startSleeper(1);
        outcome.reset();
        return script->launchPid > 0 && runs.connectTo(profile) && waitForOutcome() && *outcome == Outcome::ReadyWithoutWake;
    }
    bool waitForOutcome() {
        return QTest::qWaitFor([this] { return outcome.has_value(); }, 5000);
    }
    bool waitUntilClosed() {
        return QTest::qWaitFor([this] { return closed > 0; }, 5000);
    }
    bool waitForChoice() {
        return QTest::qWaitFor([this] { return runs.state().openApp.has_value(); }, 5000);
    }
    QStringList lines() const {
        QStringList out;
        for (const TimelineEvent& event : runs.timeline()) out << event.text;
        return out;
    }

    QTemporaryDir dir;
    std::shared_ptr<Script> script = std::make_shared<Script>();
    std::shared_ptr<SystemLog> log = std::make_shared<SystemLog>();
    std::vector<InterfaceDescription> interfaces{interfaceWith("192.168.1.20")};
    int reads = 0;
    int quits = 0;
    int closed = 0;
    std::optional<Outcome> outcome;
    std::vector<AfterPlayResult> results;
    RunController runs{fakeFactories(script), TimingHistory(dir.filePath(QStringLiteral("history.json")))};
};

class FakeAppsDock final : public DockMenu {
public:
    FakeAppsDock(QString* computer, QStringList* apps) : computer_(computer), apps_(apps) {}
    void setState(const QStringList&, bool, const QString&, bool) override {}
    bool wantsApps() const override { return true; }
    void setApps(const QString& computer, const QStringList& apps) override {
        *computer_ = computer;
        *apps_ = apps;
    }

private:
    QString* computer_;
    QStringList* apps_;
};

}  // namespace

class PlayTest : public QObject {
    Q_OBJECT

private slots:
    void initTestCase() {
        QStandardPaths::setTestModeEnabled(true);
        // Settings go to a folder of this test, never to the user's preferences.
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settingsDir_.path());
        QVERIFY(QSettings().fileName().startsWith(settingsDir_.path()));
    }
    void cleanup() { QSettings().clear(); }

    // ---- What Moonlight gets ----

    void usualBitrateIsMoonlightsOwn() {
        QCOMPARE(usualBitrateKbps(1280, 720, 60), 10000);
        QCOMPARE(usualBitrateKbps(1920, 1080, 60), 20000);
        QCOMPARE(usualBitrateKbps(1920, 1080, 30), 10000);
        QCOMPARE(usualBitrateKbps(3840, 2160, 60), 80000);
        QCOMPARE(usualBitrateKbps(2560, 1440, 120), 57000);  // grows more slowly above 60 fps
        QCOMPARE(usualBitrateKbps(7680, 4320, 60), 80000);   // beyond the table
        QCOMPARE(usualBitrateKbps(640, 360, 30), 1000);
        const int between = usualBitrateKbps(2240, 1260, 60);
        QVERIFY(between > 20000 && between < 40000);
    }

    void streamArguments_data() {
        QTest::addColumn<QString>("name");
        QTest::addColumn<QStringList>("options");
        QTest::newRow("Moonlight's own settings") << QString() << QStringList();
        QTest::newRow("nothing set") << QStringLiteral("Empty") << QStringList();
        QTest::newRow("everything") << QStringLiteral("Full")
                                    << QStringList{QStringLiteral("--resolution"), QStringLiteral("2560x1440"), QStringLiteral("--fps"),
                                                   QStringLiteral("120"), QStringLiteral("--bitrate"), QStringLiteral("80000"),
                                                   QStringLiteral("--hdr"), QStringLiteral("--video-codec"), QStringLiteral("HEVC")};
        QTest::newRow("no bitrate given") << QStringLiteral("Picture")
                                          << QStringList{QStringLiteral("--resolution"), QStringLiteral("1920x1080"),
                                                         QStringLiteral("--fps"), QStringLiteral("60"),
                                                         QStringLiteral("--bitrate"), QStringLiteral("20000"), QStringLiteral("--no-hdr")};
        QTest::newRow("only a resolution") << QStringLiteral("Size")
                                           << QStringList{QStringLiteral("--resolution"), QStringLiteral("1920x1080")};
        QTest::newRow("only a frame rate") << QStringLiteral("Smooth")
                                           << QStringList{QStringLiteral("--fps"), QStringLiteral("30"),
                                                          QStringLiteral("--video-codec"), QStringLiteral("auto")};
        QTest::newRow("only a bitrate") << QStringLiteral("Slow") << QStringList{QStringLiteral("--bitrate"), QStringLiteral("5000")};
    }
    void streamArguments() {
        QFETCH(QString, name);
        QFETCH(QStringList, options);
        ClientConfig client = streamingProfile().client;
        StreamQuality full = quality(QStringLiteral("Full"), 2560, 1440, 120, 80000);
        full.hdr = QStringLiteral("on");
        full.codec = QStringLiteral("HEVC");
        StreamQuality picture = quality(QStringLiteral("Picture"), 1920, 1080, 60);
        picture.hdr = QStringLiteral("off");
        StreamQuality smooth = quality(QStringLiteral("Smooth"), 0, 0, 30);
        smooth.codec = QStringLiteral("auto");
        client.qualities = {quality(QStringLiteral("Empty")), full, picture, smooth, quality(QStringLiteral("Size"), 1920, 1080),
                            quality(QStringLiteral("Slow"), 0, 0, 0, 5000)};
        client.quality = name;
        QCOMPARE(clientConfigError(client), QString());
        const QStringList expected = QStringList{QStringLiteral("stream"), QStringLiteral("pc.example.net"), QStringLiteral("Desktop")} + options;
        QCOMPARE(moonlightStreamArguments(client, QStringLiteral("pc.example.net")), expected);

        const LaunchResolution resolution = resolveLaunch(client, QStringLiteral("pc.example.net"));
        QVERIFY2(resolution.plan.has_value(), qPrintable(resolution.error));
        QCOMPARE(resolution.plan->arguments, expected);
        QCOMPARE(resolution.plan->description.contains(QStringLiteral("quality")), !name.isEmpty());
        client.launchMode = QStringLiteral("open");  // no stream, no options
        const LaunchResolution open = resolveLaunch(client, QStringLiteral("pc.example.net"));
        QVERIFY(open.plan && open.plan->arguments.isEmpty());
    }

    void bitrateNoteOnlyWhenOneIsAdded() {
        QVERIFY(bitrateNote(quality(QStringLiteral("A"), 1920, 1080, 60)).contains(QStringLiteral("20 Mbps")));
        QVERIFY(bitrateNote(quality(QStringLiteral("A"), 1920, 1080)).contains(QStringLiteral("Moonlight chooses")));
        QCOMPARE(passedBitrateKbps(quality(QStringLiteral("A"), 0, 0, 30, 20000)), 20000);
        QVERIFY(bitrateNote(quality(QStringLiteral("A"), 1920, 1080, 60, 5000)).isEmpty());
        QVERIFY(bitrateNote(quality(QStringLiteral("A"))).isEmpty());
    }

    // ---- The choice for one run ----

    void choiceMustBeKnown() {
        int reads = 0;
        const MoonlightReader reader = [&reads] {
            ++reads;
            return savedHosts();
        };
        const Profile profile = streamingProfile();
        QCOMPARE(playableApps(profile, savedHosts().hosts), (QStringList{QStringLiteral("Desktop"), QStringLiteral("Steam & Co")}));

        const PlayChoiceResult same = applyPlayChoice(profile, {QStringLiteral(" desktop "), std::nullopt}, reader);
        QVERIFY(same.profile);
        QCOMPARE(same.profile->client.appName, QStringLiteral("Desktop"));
        QCOMPARE(reads, 0);  // its own app needs no list

        const PlayChoiceResult steam = applyPlayChoice(profile, {QStringLiteral("steam & co"), QStringLiteral("away")}, reader);
        QVERIFY(steam.profile);
        QCOMPARE(steam.profile->client.appName, QStringLiteral("Steam & Co"));
        QCOMPARE(steam.profile->client.quality, QStringLiteral("Away"));
        QCOMPARE(profile.client.quality, QStringLiteral("Home"));

        const PlayChoiceResult own = applyPlayChoice(profile, {QString(), QString()}, reader);
        QVERIFY(own.profile);
        QCOMPARE(own.profile->client.quality, QString());

        const PlayChoiceResult unknown = applyPlayChoice(profile, {QStringLiteral("Notepad"), std::nullopt}, reader);
        QVERIFY(!unknown.profile);
        QVERIFY2(unknown.error.contains(QStringLiteral("Known apps: Desktop, Steam & Co.")), qPrintable(unknown.error));
        QVERIFY(!unknown.error.contains(QStringLiteral("Private")));  // hidden in Moonlight
        const PlayChoiceResult badQuality = applyPlayChoice(profile, {QString(), QStringLiteral("Best")}, reader);
        QVERIFY(!badQuality.profile);
        QVERIFY2(badQuality.error.contains(QStringLiteral("Home, Away")), qPrintable(badQuality.error));
        const PlayChoiceResult noList = applyPlayChoice(profile, {QStringLiteral("Steam & Co"), std::nullopt}, {});
        QVERIFY(noList.error.contains(QStringLiteral("open Moonlight once")));

        const PlayChoiceResult custom = applyPlayChoice(sampleProfile(QStringLiteral("Own"), false, true), {QStringLiteral("Desktop"), std::nullopt}, reader);
        QVERIFY(custom.error.contains(QStringLiteral("does not open Moonlight")));
        Profile opens = profile;  // only opens Moonlight: an app makes it stream this once
        opens.client.launchMode = QStringLiteral("open");
        opens.client.appName.clear();
        opens.client.qualities.clear();
        opens.client.quality.clear();
        const PlayChoiceResult streams = applyPlayChoice(opens, {QStringLiteral("Desktop"), std::nullopt}, reader);
        QVERIFY(streams.profile && streams.profile->client.streams());
    }

    void neverPassesAnAppNameAsAnOption() {
        Profile profile = streamingProfile();
        const QString app = QStringLiteral("--quit-after");
        const auto reader = [&] {
            auto hosts = savedHosts();
            hosts.hosts[0].appList.push_back({kUnknownId, app, false});
            hosts.hosts[0].apps << app;
            return hosts;
        };
        QVERIFY(!playableApps(profile, reader().hosts).contains(app));
        QVERIFY(!applyPlayChoice(profile, {app, std::nullopt}, reader).profile);
        const auto open = findOpenApp(serverWith(kUnknownId), profile.client, profile.check.host, profile.name, reader);
        QVERIFY(open && !open->canResume);
        QVERIFY(!resolveLaunch(profile.client, app).plan);
        profile.client.appName = app;
        QVERIFY(!clientConfigError(profile.client).isEmpty());
        QVERIFY(!applyPlayChoice(profile, {}, reader).profile);
        QVERIFY(!resolveLaunch(profile.client, profile.check.host).plan);
    }

    void controllerUsesTheChoiceForOneRun() {
        Bench bench;
        const Profile profile = streamingProfile();
        RunOptions unknown;
        unknown.app = QStringLiteral("Notepad");
        QVERIFY(!bench.runs.optionsError(profile, unknown).isEmpty());
        QVERIFY(!bench.runs.connectTo(profile, unknown));
        QVERIFY(!bench.runs.openClient(profile, unknown));
        QVERIFY(!bench.runs.isRunning());
        QCOMPARE(bench.runs.state().phase, RunPhase::Idle);

        RunOptions options;
        options.app = QStringLiteral("Steam & Co");
        options.quality = QStringLiteral("Away");
        QCOMPARE(bench.runs.optionsError(profile, options), QString());
        QVERIFY(bench.runs.connectTo(profile, options));
        QCOMPARE(bench.runs.state().app, QStringLiteral("Steam & Co"));
        QCOMPARE(bench.runs.state().quality, QStringLiteral("Away"));
        QVERIFY(bench.waitForOutcome());
        QSignalSpy step(&bench.runs, &RunController::stepFinished);
        QVERIFY(bench.runs.openClient(profile, options));
        QTRY_COMPARE(step.count(), 1);
        QVERIFY(bench.runs.openClient(profile));
        QTRY_COMPARE(step.count(), 2);
        QCOMPARE(bench.script->launched.size(), std::size_t(3));
        QCOMPARE(bench.script->launched[0].appName, QStringLiteral("Steam & Co"));
        QCOMPARE(bench.script->launched[0].quality, QStringLiteral("Away"));
        QCOMPARE(bench.script->launched[1].appName, QStringLiteral("Steam & Co"));
        QCOMPARE(bench.script->launched[2].appName, QStringLiteral("Desktop"));
        QCOMPARE(bench.script->launched[2].quality, QStringLiteral("Home"));
        QCOMPARE(bench.runs.appsFor(profile), (QStringList{QStringLiteral("Desktop"), QStringLiteral("Steam & Co")}));
    }

    void linksCarryAppAndQuality() {
        const auto parsed = parseWakeDeckUrl(QUrl(QStringLiteral("wakedeck://connect/PC?app=Steam%20%26%20Co&quality=Away")));
        QVERIFY(parsed);
        QCOMPARE(parsed->profileName, QStringLiteral("PC"));
        QCOMPARE(parsed->app, QStringLiteral("Steam & Co"));
        QCOMPARE(parsed->quality, QStringLiteral("Away"));
        QString error;
        QVERIFY(!parseWakeDeckUrl(QUrl(QStringLiteral("wakedeck://wake/PC?app=Desktop")), &error));
        QVERIFY(!error.isEmpty());
        QVERIFY(!parseWakeDeckUrl(QUrl(QStringLiteral("wakedeck://check/PC?quality=Away"))));
        for (const QString& name : {QStringLiteral("Living Room PC"), QStringLiteral("a/b 100% & more")}) {
            for (const QString& app : {QString(), QStringLiteral("R&D = 50% / #1 + ü")}) {
                const auto back = parseWakeDeckUrl(formatWakeDeckUrl(UrlAction::Open, name, app, QStringLiteral("At home?")));
                QVERIFY(back);
                QCOMPARE(back->profileName, name);
                QCOMPARE(back->app, app);
                QCOMPARE(back->quality, QStringLiteral("At home?"));
            }
        }
    }

    void windowUsesOneTimeChoicesAndProtectsDialogs() {
        QTemporaryDir dir;
        const ProfileStore store(dir.filePath(QStringLiteral("profiles.json")));
        Profile pc = streamingProfile();
        pc.pollIntervalMs = 1000;
        pc.overallTimeoutMs = 5000;
        pc.client.quality = QStringLiteral("away");
        QVERIFY(store.save({pc}, nullptr));
        auto script = std::make_shared<Script>();
        script->statuses = {ProbeStatus::Ready};
        MainWindow window(store, fakeFactories(script));
        window.setMoonlightReader([] { return savedHosts(); });
        window.resize(720, 480);
        window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        auto* quality = window.findChild<QComboBox*>(QStringLiteral("qualityPicker"));
        QVERIFY(quality && quality->isVisible());
        QCOMPARE(quality->currentText(), QStringLiteral("Away"));
        auto* menu = window.findChild<QMenu*>(QStringLiteral("connectMenu"));
        QVERIFY(menu && menu->actions().size() == 1);
        QCOMPARE(menu->actions().front()->text(), QStringLiteral("Steam && Co"));
        quality->setCurrentText(QStringLiteral("Home"));
        QSignalSpy finished(&window, &MainWindow::runFinished);
        menu->actions().front()->trigger();
        QTRY_COMPARE(finished.count(), 1);
        QCOMPARE(script->launched.back().appName, QStringLiteral("Steam & Co"));
        QCOMPARE(script->launched.back().quality, QStringLiteral("Home"));
        QCOMPARE(quality->currentText(), QStringLiteral("Away"));
        QCOMPARE(window.size(), QSize(720, 480));
        script->server = serverWith(kSteamId);
        window.startWakeAndConnect();
        auto* resume = window.findChild<QPushButton*>(QStringLiteral("resumeAppButton"));
        QVERIFY(resume);
        QTRY_VERIFY(resume->isVisible());
        QCOMPARE(window.runs().state().phase, RunPhase::Choosing);
        resume->click();
        QTRY_COMPARE(finished.count(), 2);
        QCOMPARE(script->launched.back().appName, QStringLiteral("Steam & Co"));
        QCOMPARE(script->launched.back().quality, QStringLiteral("Away"));
        QCOMPARE(store.load().profiles.front().client.appName, QStringLiteral("Desktop"));
        QString name;
        QStringList apps;
        auto dock = std::make_unique<FakeAppsDock>(&name, &apps);
        auto* raw = dock.get();
        window.setDockMenu(std::move(dock));
        QDialog editor(&window);
        editor.setModal(true);
        editor.show();
        QTRY_COMPARE(QApplication::activeModalWidget(), &editor);
        QString error;
        QVERIFY(!window.openUrl(QUrl(QStringLiteral("wakedeck://connect/PC")), &error));
        QVERIFY(!error.isEmpty());
        emit raw->connectRequested(QStringLiteral("PC"));
        emit raw->appRequested(QStringLiteral("PC"), QStringLiteral("Steam & Co"));
        QVERIFY(!window.isRunning());
        QCOMPARE(script->probesCreated, 2);
    }

    void windowOpensLinksAndDockItemsWithAnApp() {
        QTemporaryDir dir;
        const ProfileStore store(dir.filePath(QStringLiteral("profiles.json")));
        Profile saved = streamingProfile();
        saved.pollIntervalMs = 1000;
        saved.overallTimeoutMs = 5000;
        QVERIFY(store.save({saved}, nullptr));
        QSettings().setValue(QLatin1String(MainWindow::kConnectOnLaunchKey), QStringLiteral("PC"));
        auto script = std::make_shared<Script>();
        MainWindow window(store, fakeFactories(script));
        window.setMoonlightReader([] { return savedHosts(); });
        QString error;
        QVERIFY(!window.openUrl(QUrl(QStringLiteral("wakedeck://connect/PC?app=Notepad")), &error));
        QVERIFY2(error.contains(QStringLiteral("Known apps")), qPrintable(error));
        QVERIFY(!window.openUrl(QUrl(QStringLiteral("wakedeck://connect/PC?quality=Best")), &error));
        QVERIFY(!window.isRunning());
        QSignalSpy finished(&window, &MainWindow::runFinished);
        QVERIFY(window.openUrl(QUrl(QStringLiteral("wakedeck://connect/PC?app=steam%20%26%20co&quality=away")), &error));
        QTRY_COMPARE(finished.count(), 1);
        QCOMPARE(script->launched.back().appName, QStringLiteral("Steam & Co"));
        QCOMPARE(script->launched.back().quality, QStringLiteral("Away"));

        QString dockComputer;
        QStringList dockApps;
        auto dock = std::make_unique<FakeAppsDock>(&dockComputer, &dockApps);
        FakeAppsDock* raw = dock.get();
        window.setDockMenu(std::move(dock));
        QCOMPARE(dockComputer, QStringLiteral("PC"));
        QCOMPARE(dockApps, QStringList{QStringLiteral("Steam & Co")});  // its own app is the computer's own item
        emit raw->appRequested(QStringLiteral("PC"), QStringLiteral("Steam & Co"));
        QTRY_COMPARE(finished.count(), 2);
        QCOMPARE(script->launched.back().appName, QStringLiteral("Steam & Co"));
        QCOMPARE(script->launched.back().quality, QStringLiteral("Home"));
        QVERIFY(window.setConnectOnLaunch(QString()));
        QVERIFY(dockApps.isEmpty());
    }

    // ---- An app is already open on the PC ----

    void findsOnlyAnotherApp() {
        const ClientConfig client = streamingProfile().client;
        const auto find = [&client](int id, const ClientConfig* other = nullptr, MoonlightReader reader = savedHosts) {
            return findOpenApp(serverWith(id), other ? *other : client, QStringLiteral("198.51.100.1"), QStringLiteral("PC"), reader);
        };
        QVERIFY(!find(0));
        QVERIFY(!find(kDesktopId));
        const auto steam = find(kSteamId);  // the PC is recognised by its id alone
        QVERIFY(steam);
        QCOMPARE(steam->name, QStringLiteral("Steam & Co"));
        QCOMPARE(steam->requested, QStringLiteral("Desktop"));
        QVERIFY(steam->canResume);
        const auto unknown = find(kUnknownId);
        QVERIFY(unknown && unknown->name.isEmpty() && !unknown->canResume);
        QVERIFY(!find(kSteamId, nullptr, {}));  // nothing to compare with: Moonlight asks itself
        ClientConfig unsaved = client;
        unsaved.appName = QStringLiteral("Not saved");
        const auto despiteMissing = find(kSteamId, &unsaved);
        QVERIFY(despiteMissing && despiteMissing->canResume);
        QVERIFY(!find(kUnknownId, nullptr, [] {
            MoonlightReadResult hosts = savedHosts();
            hosts.hosts[0].appList.push_back({kUnknownId, QStringLiteral("desktop"), false});
            return hosts;
        }));
        ClientConfig opens = client;
        opens.launchMode = QStringLiteral("open");
        QVERIFY(!find(kSteamId, &opens));
        const ClientConfig custom = sampleProfile(QStringLiteral("Own"), false, true).client;
        QVERIFY(!find(kSteamId, &custom));
        // Two apps with the same name: Moonlight would take the first one.
        const auto twice = find(kSteamId, nullptr, [] {
            MoonlightReadResult hosts = savedHosts();
            hosts.hosts[0].appList.insert(hosts.hosts[0].appList.begin(), MoonlightApp{7, QStringLiteral("Steam & Co"), false});
            return hosts;
        });
        QVERIFY(twice && !twice->canResume);
    }

    void theRunAsksAndResumes() {
        Bench bench;
        bench.script->server = serverWith(kSteamId);
        Profile profile = streamingProfile();
        profile.overallTimeoutMs = 60;
        QSignalSpy asked(&bench.runs, &RunController::openAppFound);
        QSignalSpy attention(&bench.runs, &RunController::attentionRequested);
        QVERIFY(bench.runs.connectTo(profile));
        QVERIFY(bench.waitForChoice());
        QCOMPARE(asked.count(), 1);
        QCOMPARE(attention.count(), 1);
        QCOMPARE(bench.log->notifications.size(), std::size_t(1));
        QCOMPARE(bench.log->notifications[0].second, QStringLiteral("\"Steam & Co\" is open on it. WakeDeck asks what to do."));
        QCOMPARE(bench.runs.state().phase, RunPhase::Choosing);
        QCOMPARE(bench.runs.state().headline, QStringLiteral("Ready, but \"Steam & Co\" is open on the PC"));
        const RunActions can = bench.runs.actionsFor(&profile);
        QVERIFY(can.answerOpenApp && can.cancel && !can.connect && !can.keepWaiting);
        QCOMPARE(bench.script->awakeHeld, 0);  // the Mac may sleep while nobody answers
        QTest::qWait(150);                     // longer than the time limit
        QVERIFY(bench.runs.isRunning());
        QVERIFY(bench.script->launched.empty());

        bench.log->active = true;
        QVERIFY(bench.runs.answerOpenApp(OpenAppAnswer::Resume));
        QVERIFY(!bench.runs.answerOpenApp(OpenAppAnswer::Resume));
        QVERIFY(bench.waitForOutcome());
        QCOMPARE(*bench.outcome, Outcome::ReadyWithoutWake);
        QCOMPARE(bench.script->launched.size(), std::size_t(1));
        QCOMPARE(bench.script->launched[0].appName, QStringLiteral("Steam & Co"));
        QCOMPARE(bench.script->launched[0].quality, QStringLiteral("Home"));
        QCOMPARE(bench.runs.state().app, QStringLiteral("Steam & Co"));
        QVERIFY(!bench.runs.state().openApp);
        QCOMPARE(bench.log->notifications.size(), std::size_t(1));  // the user was there to answer
    }

    void theRunAsksAndOpensOrCancels() {
        Bench bench;
        bench.log->active = true;
        bench.script->server = serverWith(kUnknownId);
        QVERIFY(bench.runs.connectTo(streamingProfile()));
        QVERIFY(bench.waitForChoice());
        QVERIFY(bench.log->notifications.empty());
        QCOMPARE(bench.runs.state().headline, QStringLiteral("Ready, but another app is open on the PC"));
        QVERIFY(!bench.runs.answerOpenApp(OpenAppAnswer::Resume));  // it has no name to resume
        QVERIFY(bench.runs.answerOpenApp(OpenAppAnswer::OpenRequested));
        QVERIFY(bench.waitForOutcome());
        QCOMPARE(bench.script->launched.size(), std::size_t(1));
        QCOMPARE(bench.script->launched[0].appName, QStringLiteral("Desktop"));

        for (const bool answer : {true, false}) {  // the question's Cancel, and the run's
            bench.outcome.reset();
            QVERIFY(bench.runs.connectTo(streamingProfile()));
            QVERIFY(bench.waitForChoice());
            QVERIFY(answer ? bench.runs.answerOpenApp(OpenAppAnswer::Cancel) : bench.runs.cancel());
            QVERIFY(bench.waitForOutcome());
            QCOMPARE(*bench.outcome, Outcome::Cancelled);
            QVERIFY(!bench.runs.state().openApp);
        }
        QCOMPARE(bench.script->launched.size(), std::size_t(1));
        QVERIFY(!bench.runs.answerOpenApp(OpenAppAnswer::Cancel));
    }

    void cancellingTheQuestionKeepsTheWakeTime() {
        Bench bench({ProbeStatus::TimedOut, ProbeStatus::Ready});
        bench.script->server = serverWith(kSteamId);
        const auto profile = streamingProfile();
        QVERIFY(bench.runs.connectTo(profile));
        QVERIFY(bench.waitForChoice());
        QVERIFY(bench.runs.cancel());
        QVERIFY(bench.waitForOutcome());
        QCOMPARE(*bench.outcome, Outcome::Cancelled);
        const auto learned = bench.runs.history().learned(profile.name);
        QVERIFY(learned && learned->entries == 1);
    }

    void lateAnswersRecheckThePC_data() {
        QTest::addColumn<bool>("answered");
        QTest::addColumn<int>("currentGame");
        QTest::addColumn<bool>("launch");
        QTest::newRow("no reply") << false << 0 << false;
        QTest::newRow("same app") << true << kSteamId << true;
        QTest::newRow("different app") << true << kUnknownId << false;
        QTest::newRow("no longer open") << true << 0 << false;
    }

    void lateAnswersRecheckThePC() {
        QFETCH(bool, answered);
        QFETCH(int, currentGame);
        QFETCH(bool, launch);
        Bench bench({ProbeStatus::Ready, answered ? ProbeStatus::Ready : ProbeStatus::TimedOut});
        bench.runs.setSessionConfigHook([](SessionConfig& config) { config.choiceFreshMs = 0; });
        bench.script->server = serverWith(kSteamId);
        const Profile profile = streamingProfile();
        QVERIFY(bench.runs.connectTo(profile));
        QVERIFY(bench.waitForChoice());
        bench.script->server = serverWith(currentGame);
        QVERIFY(bench.runs.answerOpenApp(OpenAppAnswer::Resume));
        QVERIFY(!bench.runs.answerOpenApp(OpenAppAnswer::Resume));
        QVERIFY(bench.waitForOutcome());
        QCOMPARE(bench.script->probesCreated, 2);
        QCOMPARE(*bench.outcome, launch ? Outcome::ReadyWithoutWake : Outcome::Cancelled);
        QCOMPARE(bench.script->launched.size(), launch ? std::size_t(1) : std::size_t(0));
        if (launch) QCOMPARE(bench.script->launched.back().appName, QStringLiteral("Steam & Co"));
        else QVERIFY(bench.runs.actionsFor(&profile).tryAgain && !bench.runs.state().explanation.isEmpty());
    }

    void theSameAppIsNotAQuestion() {
        Bench bench;
        bench.script->server = serverWith(kDesktopId);
        QVERIFY(bench.runs.connectTo(streamingProfile()));
        QVERIFY(bench.waitForOutcome());
        QCOMPARE(bench.script->launched.size(), std::size_t(1));
        bench.reads = 0;
        bench.outcome.reset();
        bench.script->server = serverWith(0);
        QVERIFY(bench.runs.connectTo(streamingProfile()));
        QVERIFY(bench.waitForOutcome());
        QCOMPARE(bench.reads, 0);  // nothing open: Moonlight's file is not even read
    }

    void withNobodyToAskTheRunGoesOn() {
        auto script = std::make_shared<Script>();
        script->server = serverWith(kSteamId);
        const Profile profile = streamingProfile();
        SessionFactories factories = fakeFactories(script)(profile);
        factories.openApp = [&profile](const ServerInfo& server) {
            return findOpenApp(server, profile.client, profile.check.host, profile.name, savedHosts);
        };
        Session session(profile.toSessionConfig(), factories);
        QStringList lines;
        std::optional<Outcome> outcome;
        connect(&session, &Session::timelineEvent, this, [&lines](const TimelineEvent& event) {
            if (event.type == EventType::OtherAppOpen) lines << event.text;
        });
        connect(&session, &Session::finished, this, [&outcome](Outcome o) { outcome = o; });
        session.start();
        QTRY_VERIFY(outcome.has_value());
        QCOMPARE(*outcome, Outcome::ReadyWithoutWake);
        QCOMPARE(lines, QStringList{QStringLiteral("\"Steam & Co\" is open on the PC; going on with \"Desktop\". Moonlight asks "
                                                   "before it closes the other app")});
        QCOMPARE(script->launched[0].appName, QStringLiteral("Desktop"));
    }

    // ---- Closer checks around the usual time ----

    void checksAreCloserAroundTheUsualTime() {
        const auto checkTimes = [this](std::optional<LearnedTiming> learned) {
            auto script = std::make_shared<Script>();
            script->statuses = {ProbeStatus::TimedOut};
            SessionConfig config = sampleProfile(QStringLiteral("PC"), true, false).toSessionConfig();
            config.pollIntervalMs = 400;
            config.fastPollMs = 20;
            config.overallTimeoutMs = 1500;
            config.learned = learned;
            Session session(config, fakeFactories(script)(sampleProfile(QStringLiteral("PC"), true, false)));
            std::vector<qint64> times;
            QElapsedTimer clock;
            connect(&session, &Session::timelineEvent, this, [&](const TimelineEvent& event) {
                if (event.type == EventType::WakeSent) clock.start();
                if (event.type == EventType::CheckNotReady && clock.isValid()) times.push_back(clock.elapsed());
            });
            bool done = false;
            connect(&session, &Session::finished, this, [&done] { done = true; });
            session.start();
            [&] { QTRY_VERIFY(done); }();
            return times;
        };
        const auto countBetween = [](const std::vector<qint64>& times, qint64 from, qint64 to) {
            return std::count_if(times.begin(), times.end(), [&](qint64 t) { return t >= from && t < to; });
        };
        LearnedTiming learned;
        learned.entries = 3;
        learned.typicalMs = 500;  // closer from 300 to 800 ms
        const std::vector<qint64> close = checkTimes(learned);
        QCOMPARE(countBetween(close, 0, 290), 0);
        QVERIFY2(countBetween(close, 290, 420) >= 1, "the closer checks begin on time");
        QVERIFY2(countBetween(close, 290, 830) >= 8, qPrintable(QString::number(close.size())));
        QVERIFY(countBetween(close, 850, 1600) <= 3);
        QVERIFY(checkTimes(std::nullopt).size() <= 4);
    }

    // ---- After playing ----

    void networkOfThisMac() {
        QVERIFY(!macHasNetwork({}));
        QVERIFY(macHasNetwork({interfaceWith("192.168.1.20")}));
        QVERIFY(!macHasNetwork({interfaceWith("169.254.7.7")}));
        QVERIFY(!macHasNetwork({interfaceWith("100.64.0.5", true)}));  // a tunnel alone carries nothing
        InterfaceDescription loopback = interfaceWith("127.0.0.1");
        loopback.isLoopback = true;
        InterfaceDescription down = interfaceWith("192.168.1.20");
        down.isRunning = false;
        QVERIFY(!macHasNetwork({loopback, down}));
        QVERIFY(macHasTailscaleTunnel({interfaceWith("192.168.1.20"), interfaceWith("100.64.0.5", true)}));
        QVERIFY(!macHasTailscaleTunnel({interfaceWith("100.64.0.5"), interfaceWith("10.0.0.2", true)}));
    }

    void theRealNumbersKeepThePromise() {
        const PlaySettings real;
        QCOMPARE(real.shortSessionMs, 20000);
        QVERIFY(real.checkLimitMs + real.checkTimeoutMs + real.resultShownMs <= 120000);
        QVERIFY(2 * real.checkIntervalMs + real.checkTimeoutMs <= 15000);  // three misses of a sleeping PC
    }

    void asleepAfterPlayingThenQuits() {
        Bench bench({ProbeStatus::Ready, ProbeStatus::TimedOut});
        QVERIFY(bench.play());
        QVERIFY(bench.waitUntilClosed());
        const std::optional<AfterPlay> checking = bench.runs.state().afterPlay;
        QVERIFY(checking && checking->active && checking->willQuit && !checking->result);
        QCOMPARE(checking->client, QStringLiteral("Moonlight"));
        QVERIFY(checking->playedMs > 500);
        QVERIFY(bench.runs.isRunning());
        const Profile profile = streamingProfile();
        const auto can = bench.runs.actionsFor(&profile);
        QVERIFY(can.quitNow && can.cancel && !can.connect && !can.changeComputers && !can.checkAll);
        QVERIFY(!bench.runs.connectTo(profile) && !bench.runs.openClient(profile) && !bench.runs.wakeOnly(profile));
        QVERIFY(!bench.runs.checkOnly(profile) && !bench.runs.checkAll({profile}));
        bench.runs.startCountdown(profile.name, 5);
        QVERIFY(!bench.runs.isCountingDown());
        QCOMPARE(bench.quits, 0);
        QTRY_COMPARE(bench.results.size(), std::size_t(1));
        QCOMPARE(bench.results[0], AfterPlayResult::AsleepProbably);
        QCOMPARE(bench.quits, 0);  // the result can be read first
        QCOMPARE(bench.runs.state().headline, QStringLiteral("PC probably asleep"));
        QCOMPARE(bench.log->notifications.back().first, QStringLiteral("PC is probably asleep"));
        QTRY_COMPARE(bench.quits, 1);
        QTest::qWait(100);
        QCOMPARE(bench.quits, 1);
        QCOMPARE(bench.closed, 1);
        const auto recorded = bench.runs.runLog().runs();
        QCOMPARE(recorded.size(), std::size_t(1));
        QVERIFY(recorded.front().playMs && *recorded.front().playMs > 500);
        QVERIFY(recorded.front().afterPlay == AfterPlayResult::AsleepProbably);
    }

    void otherResultsQuitToo_data() {
        QTest::addColumn<int>("status");
        QTest::addColumn<int>("result");
        QTest::newRow("still on") << int(ProbeStatus::Ready) << int(AfterPlayResult::StillOn);
        QTest::newRow("refused") << int(ProbeStatus::Refused) << int(AfterPlayResult::SunshineStopped);
        QTest::newRow("odd") << int(ProbeStatus::Error) << int(AfterPlayResult::CannotTell);
    }
    void otherResultsQuitToo() {
        QFETCH(int, status);
        QFETCH(int, result);
        Bench bench({ProbeStatus::Ready, ProbeStatus(status)});
        bench.log->active = true;
        QVERIFY(bench.play());
        QTRY_COMPARE_WITH_TIMEOUT(bench.quits, 1, 5000);
        QCOMPARE(bench.results, std::vector<AfterPlayResult>{AfterPlayResult(result)});
        QVERIFY(bench.log->notifications.empty());  // WakeDeck is in front
    }

    void silenceNeedsAWorkingConnection() {
        {
            Bench bench({ProbeStatus::Ready, ProbeStatus::TimedOut});
            bench.interfaces.clear();
            QVERIFY(bench.play());
            QTRY_COMPARE_WITH_TIMEOUT(bench.quits, 1, 5000);
            QCOMPARE(bench.results, std::vector<AfterPlayResult>{AfterPlayResult::CannotTell});
        }
        Profile overTailscale = streamingProfile();
        overTailscale.check.host = QStringLiteral("100.64.0.10");
        for (const bool stopped : {false, true}) {
            Bench bench({ProbeStatus::Ready, ProbeStatus::TimedOut});
            bench.script->tailscaleState = QStringLiteral("Running");
            QVERIFY(bench.play(overTailscale));
            if (stopped) bench.script->tailscaleState = QStringLiteral("Stopped");
            QTRY_COMPARE_WITH_TIMEOUT(bench.quits, 1, 5000);
            QCOMPARE(bench.results,
                     std::vector<AfterPlayResult>{stopped ? AfterPlayResult::CannotTell : AfterPlayResult::AsleepProbably});
        }
    }

    void homeNetworkNeedsAWorkingTunnel_data() {
        QTest::addColumn<QString>("host");
        QTest::addColumn<QString>("device");
        QTest::addColumn<bool>("ask");
        QTest::newRow("home device") << QStringLiteral("pc.example.net") << QStringLiteral("home-router") << true;
        QTest::newRow("private address away") << QStringLiteral("192.168.1.50") << QString() << true;
        QTest::newRow("local address") << QStringLiteral("172.20.10.3") << QString() << false;
    }

    void homeNetworkNeedsAWorkingTunnel() {
        QFETCH(QString, host);
        QFETCH(QString, device);
        QFETCH(bool, ask);
        Bench bench({ProbeStatus::Ready, ProbeStatus::TimedOut});
        Profile profile = streamingProfile();
        profile.check.host = host;
        profile.wake->homeDevice = device;
        bench.interfaces = {interfaceWith("172.20.10.2")};
        bench.interfaces[0].entries[0].prefixLength = 28;
        bench.script->tailscaleState = QStringLiteral("Running");
        QVERIFY(bench.play(profile));
        const int before = bench.script->readersAsked;
        bench.script->tailscaleState = QStringLiteral("Stopped");
        QTRY_COMPARE_WITH_TIMEOUT(bench.quits, 1, 5000);
        QCOMPARE(bench.script->readersAsked - before, ask ? 1 : 0);
        QCOMPARE(bench.results, std::vector<AfterPlayResult>{ask ? AfterPlayResult::CannotTell : AfterPlayResult::AsleepProbably});
    }

    void missingSubnetRouterIsNotSleep() {
        Bench bench({ProbeStatus::Ready, ProbeStatus::TimedOut});
        Profile profile = streamingProfile();
        profile.check.host = QStringLiteral("192.168.1.50");
        profile.wake->homeDevice = QStringLiteral("home-router");
        bench.interfaces = {interfaceWith("172.20.10.2")};
        bench.interfaces[0].entries[0].prefixLength = 28;
        bench.script->tailscaleState = QStringLiteral("Running");  // only the PC appears
        QVERIFY(bench.play(profile));
        QTRY_COMPARE_WITH_TIMEOUT(bench.quits, 1, 5000);
        QCOMPARE(bench.results, std::vector<AfterPlayResult>{AfterPlayResult::CannotTell});
    }

    void leavingWifiIsNotSleep() {
        auto bridge = interfaceWith("192.168.64.1");
        bridge.name = QStringLiteral("bridge100");
        QVERIFY(!macHasNetwork({bridge}));
        for (const bool hotspot : {false, true}) {
            Bench bench({ProbeStatus::Ready, ProbeStatus::TimedOut});
            bench.interfaces.push_back(bridge);
            QVERIFY(bench.play());
            bench.interfaces = {bridge};
            if (hotspot) bench.interfaces.push_back(interfaceWith("172.20.10.2"));
            QTRY_COMPARE_WITH_TIMEOUT(bench.quits, 1, 5000);
            QCOMPARE(bench.results, std::vector<AfterPlayResult>{AfterPlayResult::CannotTell});
        }
    }

    void openingAloneCannotShowAPCStoppedAnswering() {
        Bench bench({ProbeStatus::TimedOut});
        bench.script->launchPid = startSleeper(1);
        QVERIFY(bench.script->launchPid > 0);
        QVERIFY(bench.runs.openClient(streamingProfile()));
        QTRY_COMPARE_WITH_TIMEOUT(bench.quits, 1, 5000);
        QVERIFY(bench.results.empty());
        QCOMPARE(bench.script->probesCreated, 0);
        QVERIFY(!bench.runs.state().afterPlay);
    }

    void windowProtectsEditsDuringAutomaticQuit_data() {
        QTest::addColumn<bool>("modal");
        QTest::newRow("no editor") << false;
        QTest::newRow("editor already open") << true;
    }

    void windowProtectsEditsDuringAutomaticQuit() {
        QFETCH(bool, modal);
        QTemporaryDir dir;
        const ProfileStore store(dir.filePath(QStringLiteral("profiles.json")));
        Profile profile = streamingProfile();
        profile.pollIntervalMs = 1000;
        profile.overallTimeoutMs = 5000;
        QVERIFY(store.save({profile}, nullptr));
        auto script = std::make_shared<Script>();
        script->launchPid = startSleeper(1);
        QVERIFY(script->launchPid > 0);
        int quits = 0;
        MainWindow window(store, fakeFactories(script));
        window.setQuitHook([&quits] { ++quits; });
        window.setPlaySettings(quickSettings());
        QVERIFY(window.runs().quitWhenClientCloses() && window.runs().confirmSleepAfterPlaying());
        auto* edit = window.findChild<QAction*>(QStringLiteral("editAction"));
        QVERIFY(edit && edit->isEnabled());
        window.startWakeAndConnect();
        QTRY_VERIFY(window.isWatchingClient());
        QDialog editor(&window);
        if (modal) {
            editor.open();
            QVERIFY(QApplication::activeModalWidget());
        }
        QTRY_VERIFY_WITH_TIMEOUT(window.runs().isCheckingAfterPlay(), 5000);
        QVERIFY(!edit->isEnabled());
        QVERIFY(!window.openUrl(QUrl(QStringLiteral("wakedeck://connect/PC"))));
        QTRY_VERIFY(!window.runs().isCheckingAfterPlay());
        QCOMPARE(script->launched.size(), std::size_t(1));
        QCOMPARE(quits, modal ? 0 : 1);
        QVERIFY(edit->isEnabled());
        if (modal) QVERIFY(editor.isVisible());
    }

    void withoutQuittingItOnlyReports() {
        Bench bench({ProbeStatus::Ready, ProbeStatus::TimedOut});
        bench.runs.setQuitWhenClientCloses(false);
        QVERIFY(bench.play());
        QVERIFY(bench.waitUntilClosed());
        QVERIFY(!bench.runs.actionsFor(nullptr).quitNow);
        QTRY_COMPARE(bench.results.size(), std::size_t(1));
        QVERIFY(!bench.runs.isCheckingAfterPlay());
        QVERIFY(bench.runs.state().afterPlay && bench.runs.state().afterPlay->result);
        QTest::qWait(150);
        QCOMPARE(bench.quits, 0);
    }

    void switchedOffItQuitsAtOnce() {
        Bench bench;
        bench.runs.setConfirmSleepAfterPlaying(false);
        QVERIFY(bench.play());
        QTRY_COMPARE_WITH_TIMEOUT(bench.quits, 1, 5000);
        QCOMPARE(bench.closed, 1);
        QVERIFY(bench.results.empty());
        QVERIFY(!bench.runs.state().afterPlay);
        QVERIFY(bench.lines().last().endsWith(QStringLiteral("; quitting WakeDeck")));
    }

    void theUserDecidesDuringTheCheck_data() {
        QTest::addColumn<QString>("does");
        QTest::addColumn<int>("quits");
        QTest::newRow("quit now") << QStringLiteral("quit") << 1;
        QTest::newRow("cancel") << QStringLiteral("cancel") << 0;
        QTest::newRow("option off") << QStringLiteral("option") << 0;
        QTest::newRow("new check refused") << QStringLiteral("check") << 1;
        QTest::newRow("check after playing off") << QStringLiteral("off") << 1;
        QTest::newRow("window closes") << QStringLiteral("close") << 0;
        QTest::newRow("another computer is selected") << QStringLiteral("clear") << 1;
    }
    void theUserDecidesDuringTheCheck() {
        QFETCH(QString, does);
        QFETCH(int, quits);
        Bench bench;  // the PC keeps answering
        QVERIFY(bench.play());
        QVERIFY(bench.waitUntilClosed());
        if (does == QLatin1String("quit")) QVERIFY(bench.runs.quitNow());
        if (does == QLatin1String("cancel")) {
            QVERIFY(bench.runs.cancel());
            QVERIFY(bench.runs.state().afterPlay);
            QCOMPARE(bench.runs.state().afterPlay->result.value(), AfterPlayResult::Stopped);
            QVERIFY(!bench.runs.state().running);
        }
        if (does == QLatin1String("option")) bench.runs.setQuitWhenClientCloses(false);
        if (does == QLatin1String("check")) QVERIFY(!bench.runs.checkOnly(streamingProfile()));
        if (does == QLatin1String("off")) {
            bench.runs.setConfirmSleepAfterPlaying(false);
            QVERIFY(!bench.runs.isCheckingAfterPlay());
            QCOMPARE(bench.quits, 1);
        }
        if (does == QLatin1String("close")) bench.runs.shutDown();
        if (does == QLatin1String("clear")) {
            const QString before = bench.runs.state().headline;
            bench.runs.clear();
            QVERIFY(bench.runs.isCheckingAfterPlay());
            QCOMPARE(bench.runs.state().headline, before);
        }
        if (does == QLatin1String("quit")) QCOMPARE(bench.quits, 1);
        QTest::qWait(500);  // past the limit and the time the result shows
        QCOMPARE(bench.quits, quits);
        QVERIFY(!bench.runs.quitNow());
        QVERIFY(!bench.runs.isCheckingAfterPlay());
        const bool ended = does == QLatin1String("quit") || does == QLatin1String("cancel");
        if (ended) QCOMPARE(bench.results, std::vector<AfterPlayResult>{AfterPlayResult::Stopped});
    }

    void stayingOpenAfterTheResult() {
        Bench bench({ProbeStatus::Ready, ProbeStatus::TimedOut});
        PlaySettings settings = quickSettings();
        settings.resultShownMs = 300;
        bench.runs.setPlaySettings(settings);
        QVERIFY(bench.play());
        QTRY_COMPARE_WITH_TIMEOUT(bench.results.size(), std::size_t(1), 5000);
        QVERIFY(bench.runs.cancel());
        QTest::qWait(400);
        QCOMPARE(bench.quits, 0);
        QCOMPARE(bench.results.size(), std::size_t(1));
        QVERIFY(bench.runs.state().afterPlay->result);
    }

    void aVeryShortSessionIsExplained() {
        Bench bench;
        PlaySettings settings = quickSettings();
        settings.shortSessionMs = 20000;
        settings.logFolder = bench.dir.path();
        bench.runs.setPlaySettings(settings);
        QVERIFY(bench.play());
        QCOMPARE(bench.runs.clientLogPath(), QString());
        QVERIFY(bench.waitUntilClosed());
        const Profile profile = streamingProfile();
        const RunActions can = bench.runs.actionsFor(&profile);
        QVERIFY(can.showClientLog && can.tryAgain && !can.quitNow && !can.cancel);
        QVERIFY(bench.runs.state().headline.startsWith(QStringLiteral("Moonlight closed after 1 second")));
        QVERIFY(bench.runs.state().explanation.contains(QStringLiteral("paired")));
        QCOMPARE(bench.runs.clientLogPath(), bench.dir.path());  // no log of that time: the folder
        const QString log = QStringLiteral("%1/Moonlight-%2.log").arg(bench.dir.path()).arg(QDateTime::currentSecsSinceEpoch());
        QVERIFY(QFile(log).open(QIODevice::WriteOnly));
        QCOMPARE(bench.runs.clientLogPath(), log);
        QTest::qWait(150);
        QCOMPARE(bench.quits, 0);
        QVERIFY(bench.results.empty());
        bench.runs.clear();
        QVERIFY(!bench.runs.actionsFor(&profile).showClientLog);
    }

    void aCopyFoundRunningIsNotAShortSession() {
        Bench bench({ProbeStatus::Ready, ProbeStatus::Ready, ProbeStatus::TimedOut});
        QVERIFY(bench.play());
        PlaySettings settings = quickSettings();
        settings.shortSessionMs = 20000;
        bench.runs.setPlaySettings(settings);
        bench.script->runningPid = std::exchange(bench.script->launchPid, 0);
        bench.outcome.reset();
        QVERIFY(bench.runs.connectTo(streamingProfile()));
        QVERIFY(bench.waitForOutcome());
        QTRY_COMPARE_WITH_TIMEOUT(bench.quits, 1, 5000);
        QCOMPARE(bench.results, std::vector<AfterPlayResult>{AfterPlayResult::AsleepProbably});
    }

    void findsTheLogOfOneStart() {
        QTemporaryDir dir;
        const QDateTime openedAt = QDateTime::fromSecsSinceEpoch(1700000000);
        const auto touch = [&dir](const QString& name) { return QFile(dir.filePath(name)).open(QIODevice::WriteOnly); };
        QCOMPARE(findMoonlightLog(openedAt, dir.path()), QString());
        QVERIFY(touch(QStringLiteral("Moonlight-1699999000.log")) && touch(QStringLiteral("Moonlight-notes.log")));
        QCOMPARE(findMoonlightLog(openedAt, dir.path()), QString());
        QVERIFY(QFile::link(dir.filePath(QStringLiteral("Moonlight-notes.log")), dir.filePath(QStringLiteral("Moonlight-1700000000.log"))));
        QCOMPARE(findMoonlightLog(openedAt, dir.path()), QString());  // never a link
        QVERIFY(touch(QStringLiteral("Moonlight-1700000009.log")) && touch(QStringLiteral("Moonlight-1699999998.log")));
        QCOMPARE(findMoonlightLog(openedAt, dir.path()), dir.filePath(QStringLiteral("Moonlight-1699999998.log")));
    }

    // ---- The panel ----

    void panelAsksAndPassesTheAnswerOn() {
        Bench bench({ProbeStatus::Ready, ProbeStatus::Ready});
        bench.script->server = serverWith(kSteamId);
        PlayPanel panel(&bench.runs);
        const auto button = [&panel](const char* name) { return panel.findChild<QPushButton*>(QLatin1String(name)); };
        QVERIFY(panel.isHidden());
        QVERIFY(bench.runs.connectTo(streamingProfile()));
        QVERIFY(bench.waitForChoice());
        QVERIFY(!panel.isHidden() && !button("resumeAppButton")->isHidden() && button("quitNowButton")->isHidden());
        QCOMPARE(button("resumeAppButton")->text(), QStringLiteral("Resume \"Steam && Co\""));
        QCOMPARE(button("openRequestedAppButton")->text(), QStringLiteral("Open \"Desktop\""));
        QVERIFY(panel.findChild<QLabel*>(QStringLiteral("playText"))->text().contains(QStringLiteral("\"Steam & Co\" is open")));
        bench.script->launchPid = startSleeper(1);
        button("resumeAppButton")->click();
        QVERIFY(bench.waitForOutcome());
        QCOMPARE(bench.script->launched.back().appName, QStringLiteral("Steam & Co"));
        QVERIFY(panel.isHidden());
        QVERIFY(bench.waitUntilClosed());
        QVERIFY(!panel.isHidden() && !button("quitNowButton")->isHidden() && !button("stayOpenButton")->isHidden());
        QVERIFY(button("showClientLogButton")->isHidden());
        button("quitNowButton")->click();
        QCOMPARE(bench.quits, 1);
        QVERIFY(panel.isHidden());
    }

    void panelShowsTheLog() {
        Bench bench;
        PlaySettings settings = quickSettings();
        settings.shortSessionMs = 20000;
        settings.logFolder = bench.dir.path();
        bench.runs.setPlaySettings(settings);
        PlayPanel panel(&bench.runs);
        QString opened;
        panel.setOpener([&opened](const QString& path) { opened = path; });
        QVERIFY(bench.play());
        QVERIFY(bench.waitUntilClosed());
        auto* button = panel.findChild<QPushButton*>(QStringLiteral("showClientLogButton"));
        QVERIFY(!panel.isHidden() && !button->isHidden());
        button->click();
        QCOMPARE(opened, bench.dir.path());
    }

    void theSettingIsRemembered() {
        QTemporaryDir dir;
        const ProfileStore store(dir.filePath(QStringLiteral("profiles.json")));
        {
            MainWindow window(store, fakeFactories(std::make_shared<Script>()));
            QVERIFY(window.runs().confirmSleepAfterPlaying());  // on by default
            window.setConfirmSleepAfterPlaying(false);
            QVERIFY(!window.runs().confirmSleepAfterPlaying());
        }
        MainWindow window(store, fakeFactories(std::make_shared<Script>()));
        QVERIFY(!window.runs().confirmSleepAfterPlaying());
    }

private:
    QTemporaryDir settingsDir_;
};

int main(int argc, char** argv) {
    qputenv("WAKEDECK_MOONLIGHT_PLIST", QByteArrayLiteral("/nonexistent/wakedeck-test-moonlight.plist"));
    qputenv("WAKEDECK_TAILSCALE_CLI", QByteArrayLiteral("/nonexistent/wakedeck-test-tailscale"));
    QApplication app(argc, argv);
    QCoreApplication::setOrganizationName(QStringLiteral("WakeDeckPlayTest"));
    QCoreApplication::setApplicationName(QStringLiteral("WakeDeckPlayTest"));
    PlayTest test;
    return QTest::qExec(&test, argc, argv);
}

#include "test_play.moc"
