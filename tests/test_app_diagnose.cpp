// The app side of diagnosis and records, without a window: what RunController
// publishes when the PC is awake without Sunshine, the list of recent runs, the
// readiness check and wake test it hands out, the search for updates and the
// copy of the PC check script. Fakes, temporary files and 127.0.0.1 only.
#include <QtTest>

#include <QCoreApplication>
#include <QSettings>
#include <QSignalSpy>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <memory>
#include <optional>

#include "app/PcCheckScript.h"
#include "app/RunController.h"
#include "app/RunJournal.h"
#include "app/UpdateService.h"
#include "engine/SshHelp.h"
#include "fake_run.h"

using namespace wakedeck::app;

namespace {

struct Bench {
    explicit Bench(std::shared_ptr<Script> s = std::make_shared<Script>())
        : script(std::move(s)), runs(fakeFactories(script), TimingHistory(dir.filePath(QStringLiteral("history.json")))) {
        QObject::connect(&runs, &RunController::runFinished, &runs, [this](Outcome o) { outcome = o; });
        runs.setNotifier(std::make_unique<FakeNotifier>(system));
        runs.setUrlOpener([this](const QUrl& url) {
            opened << QString::fromLatin1(url.toEncoded());
            return openOk;
        });
        runs.setTextCopier([this](const QString& text) {
            copied << text;
            return true;
        });
    }
    bool run(const Profile& profile) {
        outcome.reset();
        return runs.connectTo(profile) && QTest::qWaitFor([this] { return outcome.has_value(); }, 5000);
    }
    QStringList lines() const {
        QStringList out;
        for (const TimelineEvent& event : runs.timeline()) out << event.text;
        return out;
    }

    QTemporaryDir dir;
    std::shared_ptr<Script> script;
    std::shared_ptr<SystemLog> system = std::make_shared<SystemLog>();
    QStringList opened;
    QStringList copied;
    bool openOk = true;
    RunController runs;
    std::optional<Outcome> outcome;
};

Profile tailscaleProfile(bool withClient = true) {
    Profile profile = sampleProfile(QStringLiteral("PC"), true, withClient);
    profile.check.host = QStringLiteral("100.64.0.10");
    profile.client.sshUser = QStringLiteral("player");
    profile.overallTimeoutMs = 80;
    return profile;
}

std::shared_ptr<Script> awakeWithoutSunshine() {
    auto script = std::make_shared<Script>();
    script->statuses = {ProbeStatus::Refused};
    script->tailscaleState = QStringLiteral("Running");
    script->ping = pongs(TailscalePath::Direct, QStringLiteral("192.0.2.7:41641"), 12);
    return script;
}

// Answers every request on 127.0.0.1 with one fixed release.
class FakeGitHub {
public:
    explicit FakeGitHub(const QByteArray& tag, int status = 200) {
        server_.listen(QHostAddress::LocalHost, 0);
        const QByteArray body = "{\"tag_name\": \"" + tag + "\", \"html_url\": \"https://github.com/MattB4906/wakedeck/releases/tag/" + tag + "\"}";
        QObject::connect(&server_, &QTcpServer::newConnection, [this, body, status] {
            while (QTcpSocket* socket = server_.nextPendingConnection()) {
                QObject::connect(socket, &QTcpSocket::readyRead, socket, [this, socket, body, status] {
                    if (!socket->peek(64 * 1024).contains("\r\n\r\n")) return;
                    socket->readAll();
                    ++requests;
                    socket->write("HTTP/1.1 " + QByteArray::number(status) + " X\r\nContent-Length: " + QByteArray::number(body.size()) +
                                  "\r\nConnection: close\r\n\r\n" + body);
                    socket->disconnectFromHost();
                });
                QObject::connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
            }
        });
    }
    QUrl url() const { return QUrl(QStringLiteral("http://127.0.0.1:%1").arg(server_.serverPort())); }
    int requests = 0;

private:
    QTcpServer server_;
};

struct Updates {
    explicit Updates(FakeGitHub& github)
        : service([url = github.url()](QObject* parent) { return new UpdateChecker(QStringLiteral("2.0.0"), url, 3000, parent); },
                  std::make_unique<QSettings>(dir.filePath(QStringLiteral("settings.ini")), QSettings::IniFormat), [this] { return now; }),
          answered(&service, &UpdateService::answered),
          newer(&service, &UpdateService::newerFound) {}
    bool settle() {
        return QTest::qWaitFor([this] { return !service.checking(); }, 5000);
    }

    QTemporaryDir dir;
    QDateTime now = QDateTime(QDate(2026, 5, 4), QTime(12, 0), QTimeZone::utc());
    UpdateService service;
    QSignalSpy answered;
    QSignalSpy newer;
};

}  // namespace

class AppDiagnoseTest : public QObject {
    Q_OBJECT

private slots:
    void initTestCase() {
        qputenv("WAKEDECK_TAILSCALE_CLI", QByteArrayLiteral("/nonexistent/wakedeck-test-tailscale"));
        qputenv("WAKEDECK_MOONLIGHT_PLIST", QByteArrayLiteral("/nonexistent/wakedeck-test-moonlight.plist"));
    }

    // ---- Awake, without Sunshine ----

    void anAwakePcWithoutSunshineOffersTheRescue() {
        Bench bench(awakeWithoutSunshine());
        QStringList headlines;
        connect(&bench.runs, &RunController::changed, &bench.runs, [&] { headlines << bench.runs.state().headline; });
        QVERIFY(!bench.runs.openTerminal());
        QVERIFY(!bench.runs.copyRestartCommand());
        Profile profile = tailscaleProfile();
        profile.overallTimeoutMs = 800;  // room for the missed checks before the ping, on a busy Mac too
        QVERIFY(bench.run(profile));
        QCOMPARE(*bench.outcome, Outcome::TimedOut);
        const RunState& state = bench.runs.state();
        QVERIFY(state.awakeButSilent);
        QCOMPARE(state.headline, QStringLiteral("The PC is awake, but Sunshine is not answering"));
        QVERIFY2(headlines.contains(QStringLiteral("The PC is awake, waiting for Sunshine…")), qPrintable(headlines.join(QLatin1Char('\n')) + bench.lines().join(QLatin1Char('\n'))));
        QVERIFY(state.explanation.startsWith(QStringLiteral("The PC is awake, but Sunshine is not answering.")));
        QCOMPARE(bench.system->notifications.back().second, QStringLiteral("The PC is awake, but Sunshine is not answering."));

        const RunActions can = bench.runs.actionsFor(nullptr);
        QVERIFY(can.openTerminal && can.copyRestartCommand);
        QVERIFY(bench.runs.openTerminal());
        QCOMPARE(bench.lines().constLast(), QStringLiteral("Asked macOS to open an SSH connection to 100.64.0.10"));  // no more is known
        QCOMPARE(bench.opened, QStringList{QStringLiteral("ssh://player@100.64.0.10")});  // the connection, no command
        QVERIFY(bench.runs.copyRestartCommand());
        QCOMPARE(bench.copied, QStringList{restartSunshineCommand()});
        bench.openOk = false;
        QVERIFY(!bench.runs.openTerminal());
        QVERIFY(bench.lines().constLast().contains(QStringLiteral("could not be opened")));

        bench.runs.clear();
        QVERIFY(!bench.runs.actionsFor(nullptr).copyRestartCommand);
        QVERIFY(!bench.runs.openTerminal());
    }

    void awakeIsClaimedOnlyUntilTailscaleShowsAChange() {
        for (const bool macOff : {false, true}) {
            // Online until the ping was answered; then the PC goes offline, or Tailscale here is switched off.
            auto script = awakeWithoutSunshine();
            const auto changed = std::make_shared<bool>(false);
            QTemporaryDir dir;
            RunController runs([base = fakeFactories(script), changed, macOff](const Profile& p) {
                SessionFactories factories = base(p);
                factories.tailscale = [changed, macOff](QObject* parent) -> TailscaleReader* {
                    TailscaleStatus status;
                    status.available = true;
                    status.backendState = *changed && macOff ? QStringLiteral("Stopped") : QStringLiteral("Running");
                    TailscalePeer peer;
                    peer.dnsName = QStringLiteral("living-room-pc.example-tailnet.ts.net.");
                    peer.addresses = {QStringLiteral("100.64.0.10")};
                    peer.online = !*changed;
                    status.peers.push_back(peer);
                    return new FakeTailscaleReader(status, parent);
                };
                return factories;
            }, TimingHistory(dir.filePath(QStringLiteral("history.json"))));
            runs.setSessionConfigHook([](SessionConfig& config) { config.tailscaleWatch.statusIntervalMs = 20; });
            Profile profile = tailscaleProfile();
            profile.overallTimeoutMs = 100000;
            QVERIFY(runs.connectTo(profile));
            QVERIFY(QTest::qWaitFor([&] { return runs.state().awakeButSilent; }, 5000));
            QVERIFY(runs.actionsFor(nullptr).copyRestartCommand);
            script->ping = TailscalePingResult();
            *changed = true;
            QVERIFY(QTest::qWaitFor([&] { return !runs.state().awakeButSilent; }, 5000));
            QCOMPARE(runs.state().headline, QStringLiteral("Wake request sent, waiting for an answer…"));
            QVERIFY(!runs.actionsFor(nullptr).copyRestartCommand && !runs.actionsFor(nullptr).openTerminal);
            runs.shutDown();
        }
    }

    void withoutAnSshUserOnlyTheCommandIsOffered() {
        Bench bench(awakeWithoutSunshine());
        Profile profile = tailscaleProfile();
        profile.client.sshUser.clear();
        QVERIFY(bench.run(profile));
        QVERIFY(bench.runs.actionsFor(nullptr).copyRestartCommand);
        QVERIFY(!bench.runs.actionsFor(nullptr).openTerminal);
        QVERIFY(!bench.runs.openTerminal());
        QVERIFY(bench.opened.isEmpty());

        // Another service than Sunshine: the command would restart the wrong one.
        profile.check.kind = ProbeKind::Tcp;
        profile.client.sshUser = QStringLiteral("player");
        QVERIFY(bench.run(profile));
        QVERIFY(bench.runs.state().awakeButSilent);
        QVERIFY(!bench.runs.actionsFor(nullptr).copyRestartCommand);
        QVERIFY(!bench.runs.actionsFor(nullptr).openTerminal);
    }

    void aSilentPcIsNotCalledAwake() {
        auto script = awakeWithoutSunshine();
        script->ping = TailscalePingResult();
        Bench bench(script);
        QVERIFY(bench.run(tailscaleProfile()));
        QVERIFY(!bench.runs.state().awakeButSilent);
        QCOMPARE(bench.runs.state().headline, QStringLiteral("No answer in time"));
        QVERIFY(!bench.runs.actionsFor(nullptr).copyRestartCommand);
    }

    // ---- The way to the computer ----

    void theWayMayArriveAfterTheRun() {
        auto script = awakeWithoutSunshine();
        script->statuses = {ProbeStatus::Ready};
        script->pingDelayMs = 80;
        Bench bench(script);
        QVERIFY(bench.run(tailscaleProfile()));
        QVERIFY(bench.runs.state().connectionPath.isEmpty());
        QVERIFY(!bench.runs.isRunning());
        QVERIFY(QTest::qWaitFor([&] { return !bench.runs.state().connectionPath.isEmpty(); }, 5000));
        QCOMPARE(bench.runs.state().connectionPath, QStringLiteral("Connected directly, 12 ms"));
        QVERIFY(bench.lines().contains(QStringLiteral("Connected directly, 12 ms")));
        QVERIFY(bench.runs.state().headline.startsWith(QStringLiteral("Ready at")));
    }

    void aLateWayIsNotMixedIntoWhatFollows() {
        auto script = awakeWithoutSunshine();
        script->statuses = {ProbeStatus::Ready};
        script->pingDelayMs = 80;
        Bench bench(script);
        QVERIFY(bench.run(tailscaleProfile()));
        bench.runs.clear();
        QTest::qWait(150);
        QVERIFY(bench.runs.state().connectionPath.isEmpty());
        QVERIFY(bench.runs.timeline().empty());
    }

    // ---- Recent runs ----

    void everyRunIsRecordedWithItsEnding() {
        Bench bench;
        QSignalSpy changed(&bench.runs, &RunController::runLogChanged);
        QCOMPARE(bench.runs.runLog().path(), bench.dir.filePath(QStringLiteral("runs.json")));
        bench.script->statuses = {ProbeStatus::TimedOut, ProbeStatus::Ready};
        QVERIFY(bench.run(sampleProfile(QStringLiteral("PC"), true, true)));
        bench.script->statuses = {ProbeStatus::TimedOut};
        Profile silent = sampleProfile(QStringLiteral("PC"), true, true);
        silent.overallTimeoutMs = 40;
        QVERIFY(bench.run(silent));
        bench.script->wakeOk = false;
        QVERIFY(bench.run(silent));
        const std::vector<RunRecord> runs = bench.runs.runLog().runs(QStringLiteral("PC"));
        QCOMPARE(runs.size(), std::size_t(3));
        QCOMPARE(changed.count(), 3);
        QCOMPARE(runs[2].outcome, RunOutcome::ReadyAfterWake);
        QCOMPARE(runs[2].wakeRequests, 1);
        QCOMPARE(runs[2].app, QStringLiteral("true"));
        QVERIFY(runs[2].readyMs.has_value());
        QVERIFY(!runs[2].playMs && !runs[2].afterPlay);
        QCOMPARE(runs[1].outcome, RunOutcome::TimedOut);
        QVERIFY(runs[1].app.isEmpty());
        QCOMPARE(runs[0].outcome, RunOutcome::WakeFailed);
        QVERIFY2(!runs[0].summary.isEmpty() && !runs[0].summary.contains(QStringLiteral("192.0.2.255")), qPrintable(runs[0].summary));

        bench.runs.computerChanged(QStringLiteral("PC"), QStringLiteral("Den PC"));
        QVERIFY(bench.runs.runLog().runs(QStringLiteral("PC")).empty());
        QCOMPARE(bench.runs.runLog().runs(QStringLiteral("Den PC")).size(), std::size_t(3));
        bench.runs.computerRemoved(QStringLiteral("Den PC"));
        QVERIFY(bench.runs.runLog().runs().empty());
    }

    void singleStepsAreNotRuns() {
        Bench bench;
        QSignalSpy done(&bench.runs, &RunController::stepFinished);
        QVERIFY(bench.runs.wakeOnly(sampleProfile(QStringLiteral("PC"), true, true)));
        QVERIFY(done.wait(5000));
        QVERIFY(bench.runs.checkOnly(sampleProfile(QStringLiteral("PC"), true, true)));
        QVERIFY(done.wait(5000));
        QVERIFY(bench.runs.runLog().runs().empty());
    }

    void playTimeAndSleepAreAddedLater() {
        for (const bool quitOption : {true, false}) {  // the time is measured either way
            Bench bench;
            bench.runs.setQuitWhenClientCloses(quitOption);
            const qint64 client = startSleeper(1);
            QVERIFY(client > 0);
            bench.script->launchPid = client;
            QVERIFY(bench.run(sampleProfile(QStringLiteral("PC"), true, true)));
            bench.runs.recordAfterPlay(AfterPlayResult::StillOn);  // still playing: not about this run yet
            QVERIFY(!bench.runs.runLog().runs().front().afterPlay);
            QVERIFY(QTest::qWaitFor([&] { return bench.runs.runLog().runs().front().playMs.has_value(); }, 10000));
            bench.runs.recordAfterPlay(AfterPlayResult::AsleepProbably);
            const std::vector<RunRecord> runs = bench.runs.runLog().runs();
            QCOMPARE(runs.size(), std::size_t(1));
            QVERIFY(*runs.front().playMs > 100 && *runs.front().playMs < 10000);
            QVERIFY(runs.front().afterPlay == AfterPlayResult::AsleepProbably);
        }
    }

    void theJournalFollowsOnlyItsOwnClient() {
        QTemporaryDir dir;
        RunJournal journal{RunLog(dir.filePath(QStringLiteral("runs.json")))};
        QString why;
        journal.clientOpened(100);  // no run yet
        QVERIFY(journal.clientClosed(100, &why));
        QVERIFY(journal.log().runs().empty());
        RunRecord run;
        run.computer = QStringLiteral("PC");
        run.startedAt = QDateTime::currentDateTimeUtc();
        QVERIFY(journal.runEnded(run, &why));
        journal.clientOpened(100);
        QVERIFY(journal.clientClosed(101, &why));
        QVERIFY(!journal.log().runs().front().playMs);
        journal.forgetRun();
        QVERIFY(journal.clientClosed(100, &why));
        QVERIFY(!journal.log().runs().front().playMs);
        QCOMPARE(RunLog::pathBesideHistory(QStringLiteral("/tmp/a/history.json")), QStringLiteral("/tmp/a/runs.json"));
        QCOMPARE(RunLog::pathBesideHistory(TimingHistory::pathBeside(QStringLiteral("/tmp/a/games.v2.json"))), RunLog::pathBeside(QStringLiteral("/tmp/a/games.v2.json")));
    }

    void aRenamedOrDeletedComputerIsNotWrittenAgain() {
        for (const bool remove : {false, true}) {
            Bench bench;
            bench.runs.setQuitWhenClientCloses(false);
            const qint64 client = startSleeper(1);
            QVERIFY(client > 0);
            bench.script->launchPid = client;
            QVERIFY(bench.run(sampleProfile(QStringLiteral("PC"), true, true)));
            QVERIFY(bench.runs.actionsFor(nullptr).changeComputers);  // possible while the client is open
            if (remove) {
                bench.runs.computerRemoved(QStringLiteral("PC"));
            } else {
                bench.runs.computerChanged(QStringLiteral("PC"), QStringLiteral("Den PC"));
            }
            QVERIFY(QTest::qWaitFor([&] { return bench.runs.ownedClientPid() == 0; }, 10000));
            bench.runs.recordAfterPlay(AfterPlayResult::AsleepProbably);
            const std::vector<RunRecord> runs = bench.runs.runLog().runs();
            QCOMPARE(runs.size(), std::size_t(remove ? 0 : 1));
            if (remove) continue;
            QCOMPARE(runs.front().computer, QStringLiteral("Den PC"));
            QVERIFY(runs.front().playMs.has_value() && runs.front().afterPlay == AfterPlayResult::AsleepProbably);
        }
    }

    void theJournalFollowsNamesAndKeepsTheOpenClientsRun() {
        QTemporaryDir dir;
        RunJournal journal{RunLog(dir.filePath(QStringLiteral("runs.json")))};
        QString why;
        const auto run = [](const char* computer, int minute) {
            RunRecord record;
            record.computer = QString::fromLatin1(computer);
            record.startedAt = QDateTime(QDate(2026, 5, 4), QTime(12, minute), QTimeZone::utc());
            return record;
        };
        // Another run ends while the client of the first one is open.
        QVERIFY(journal.runEnded(run("PC", 0), &why));
        journal.clientOpened(100);
        QVERIFY(journal.runEnded(run("Other", 1), &why));
        QVERIFY(journal.clientClosed(100, &why));
        QVERIFY(journal.afterPlay(AfterPlayResult::StillOn, &why));
        QVERIFY(journal.log().runs(QStringLiteral("PC")).front().playMs.has_value());
        QVERIFY(journal.log().runs(QStringLiteral("PC")).front().afterPlay == AfterPlayResult::StillOn);
        QVERIFY(!journal.log().runs(QStringLiteral("Other")).front().playMs);

        // Renamed after the client closed, before the sleep check has an answer.
        QVERIFY(journal.computerRenamed(QStringLiteral("pc"), QStringLiteral("Den PC"), &why));
        QVERIFY(journal.afterPlay(AfterPlayResult::AsleepProbably, &why));
        QCOMPARE(journal.log().runs().size(), std::size_t(2));
        QVERIFY(journal.log().runs(QStringLiteral("Den PC")).front().afterPlay == AfterPlayResult::AsleepProbably);
        // A computer that takes the name of another replaces its runs, here as in the log.
        QVERIFY(journal.computerRenamed(QStringLiteral("Other"), QStringLiteral("Den PC"), &why));
        QVERIFY(journal.afterPlay(AfterPlayResult::StillOn, &why));
        QCOMPARE(journal.log().runs().size(), std::size_t(1));
        QVERIFY(!journal.log().runs().front().afterPlay);
    }

    void aLogThatCannotBeWrittenIsOnlyNoted() {
        Bench bench;
        QVERIFY(QDir(bench.dir.path()).mkdir(QStringLiteral("runs.json")));  // a folder in its place
        QFile inside(bench.dir.filePath(QStringLiteral("runs.json/x")));
        QVERIFY(inside.open(QIODevice::WriteOnly));
        QVERIFY(QDir(bench.dir.path()).mkpath(QStringLiteral("runs.unreadable.json/x")));
        QVERIFY(bench.run(sampleProfile(QStringLiteral("PC"), true, true)));
        QCOMPARE(*bench.outcome, Outcome::ReadyWithoutWake);
        QVERIFY2(!bench.lines().filter(QStringLiteral("Could not write the list of recent runs")).isEmpty(), qPrintable(bench.lines().join(QLatin1Char('\n'))));
    }

    // ---- Readiness and the wake test, from the controller ----

    void theReadinessCheckUsesTheControllersParts() {
        Bench bench(awakeWithoutSunshine());
        QObject owner;
        ReadinessCheck* check = bench.runs.newReadinessCheck(tailscaleProfile(), &owner);
        std::vector<ReadinessItem> items;
        connect(check, &ReadinessCheck::finished, &owner, [&](const std::vector<ReadinessItem>& result) { items = result; });
        check->start();
        QVERIFY(QTest::qWaitFor([&] { return !items.empty(); }, 5000));
        QCOMPARE(bench.script->readersAsked, 1);
        QCOMPARE(bench.script->probesCreated, 1);
        QCOMPARE(bench.script->wakersCreated, 0);
        QVERIFY(!bench.runs.isRunning());
    }

    void aWakeTestKeepsEverythingElseWaiting() {
        Bench bench;
        bench.script->statuses = {ProbeStatus::TimedOut};
        Profile profile = sampleProfile(QStringLiteral("PC"), true, true);
        profile.overallTimeoutMs = 60;
        QObject owner;
        WakeTestConfig config;
        config.macOnline = [] { return true; };  // whatever this Mac's own connection is
        WakeTest* test = bench.runs.newWakeTest(profile, &owner, config);
        QVERIFY(test);
        QVERIFY(!bench.runs.isRunning());
        std::optional<WakeTestResult> result;
        connect(test, &WakeTest::finished, &owner, [&](WakeTestResult r) { result = r; });
        test->start();
        QVERIFY(bench.runs.isRunning());
        QVERIFY(!bench.runs.connectTo(profile));
        QVERIFY(!bench.runs.newWakeTest(profile, &owner));
        QVERIFY(QTest::qWaitFor([&] { return result.has_value(); }, 5000));
        QCOMPARE(*result, WakeTestResult::NoAnswer);
        QVERIFY(!bench.runs.isRunning());
        QCOMPARE(bench.runs.runLog().runs().size(), std::size_t(1));
        QCOMPARE(bench.runs.runLog().runs().front().outcome, RunOutcome::TimedOut);

        // A closed dialog takes its test along, and the controller is free again.
        auto dialog = std::make_unique<QObject>();
        bench.runs.newWakeTest(profile, dialog.get())->start();
        QVERIFY(bench.runs.isRunning());
        dialog.reset();
        QVERIFY(!bench.runs.isRunning());
    }

    // ---- Updates ----

    void updatesAreOffUntilSwitchedOn() {
        FakeGitHub github("wakedeck-v2.1.0");
        Updates updates(github);
        QVERIFY(!updates.service.automatic());
        updates.service.begin();
        QVERIFY(!updates.service.checking());
        QTest::qWait(30);
        QCOMPARE(github.requests, 0);

        updates.service.setAutomatic(true);
        QVERIFY(updates.service.checking());
        QVERIFY(updates.settle());
        QCOMPARE(updates.newer.count(), 1);
        QCOMPARE(updates.answered.count(), 0);
        QCOMPARE(updates.newer.front().front().value<UpdateResult>().version, QStringLiteral("2.1.0"));
        QCOMPARE(updates.service.lastLook(), updates.now);
    }

    void switchedOffMeanwhileItStaysQuiet() {
        FakeGitHub github("wakedeck-v2.1.0");
        Updates updates(github);
        updates.service.begin();
        updates.service.setAutomatic(true);
        QVERIFY(updates.service.checking());
        updates.service.setAutomatic(false);
        QVERIFY(updates.settle());
        QCOMPARE(updates.newer.count() + updates.answered.count(), 0);
        // The user's own question is answered all the same.
        updates.service.checkNow();
        QVERIFY(updates.settle());
        QCOMPARE(updates.answered.count(), 1);
    }

    void onlyOnceADayByItself() {
        FakeGitHub github("wakedeck-v2.0.0");
        Updates updates(github);
        updates.service.setAutomatic(true);
        QVERIFY(!updates.service.checking());  // the app has not begun yet
        updates.service.begin();
        QVERIFY(updates.settle());
        QCOMPARE(github.requests, 1);
        QCOMPARE(updates.newer.count(), 0);  // up to date: quiet
        updates.now = updates.now.addSecs(23 * 3600);
        updates.service.begin();
        QVERIFY(!updates.service.checking());
        updates.now = updates.now.addSecs(3600);
        updates.service.begin();
        QVERIFY(updates.settle());
        QCOMPARE(github.requests, 2);
    }

    void askingAlwaysLooksAndAnswers() {
        FakeGitHub github("wakedeck-v2.0.0");
        Updates updates(github);
        updates.service.checkNow();
        updates.service.checkNow();  // a second click while it looks
        QVERIFY(updates.settle());
        QCOMPARE(github.requests, 1);
        QCOMPARE(updates.answered.count(), 1);
        QCOMPARE(updates.answered.front().front().value<UpdateResult>().status, UpdateStatus::UpToDate);
        updates.service.checkNow();
        QVERIFY(updates.settle());
        QCOMPARE(github.requests, 2);

        FakeGitHub broken("x", 500);
        Updates failing(broken);
        failing.service.setAutomatic(true);
        failing.service.begin();
        QVERIFY(failing.settle());
        QCOMPARE(failing.newer.count() + failing.answered.count(), 0);  // by itself: not a word
        failing.service.checkNow();
        QVERIFY(failing.settle());
        QCOMPARE(failing.answered.count(), 1);
        QCOMPARE(failing.answered.front().front().value<UpdateResult>().status, UpdateStatus::CouldNotCheck);
    }

    // ---- The script for the PC ----

    void theScriptIsCopiedExactly() {
        QTemporaryDir dir;
        const QString source = QStringLiteral(WAKEDECK_PC_CHECK_SCRIPT);
        const QString target = dir.filePath(pcCheckScriptName());
        QCOMPARE(QFileInfo(source).fileName(), pcCheckScriptName());
        QString why;
        QVERIFY2(savePcCheckScript(target, &why, source), qPrintable(why));
        QVERIFY(savePcCheckScript(target, &why, source));  // again, over the first copy
        QFile a(source);
        QFile b(target);
        QVERIFY(a.open(QIODevice::ReadOnly) && b.open(QIODevice::ReadOnly));
        QCOMPARE(b.readAll(), a.readAll());

        QVERIFY(pcCheckScriptPath().isEmpty());  // a test is not the app
        QVERIFY(!savePcCheckScript(target, &why));
        QVERIFY(why.contains(QStringLiteral("missing from this copy")));
        QVERIFY(!savePcCheckScript(QStringLiteral("/dev/null/nowhere.ps1"), &why, source));
        QVERIFY(!why.isEmpty());
    }
};

QTEST_GUILESS_MAIN(AppDiagnoseTest)
#include "test_app_diagnose.moc"
