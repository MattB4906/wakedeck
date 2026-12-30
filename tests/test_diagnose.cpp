// Qt Test suite for what WakeDeck finds out while and after it waits: the
// computer followed through Tailscale, the ping when its service stays silent,
// the way to it, the explanations and the SSH help. Everything is scripted; no
// Tailscale tool runs and no socket is opened.
#include <QtTest>

#include <QTimer>
#include <algorithm>
#include <memory>
#include <optional>
#include <vector>

#include "engine/Explain.h"
#include "engine/Session.h"
#include "engine/SshHelp.h"
#include "engine/TailscaleWatch.h"

using namespace wakedeck;

namespace {

const QString kHost = QStringLiteral("100.64.0.10");

struct Script {
    std::vector<ProbeStatus> checks{ProbeStatus::TimedOut};  // the last one repeats, here as below
    std::vector<TailscaleStatus> reads;                      // empty: the tool gives no reader
    std::vector<TailscalePingResult> pings;                  // empty: no information
    int pingDelayMs = 0;
    int launchDelayMs = 0;
    bool launchOk = true;
    int checksDone = 0;
    int readsDone = 0;
    int readsInFlight = 0;
    bool readsOverlapped = false;
    std::vector<TailscalePingRequest> asked;
    bool launched = false;
};

template <typename T>
T at(const std::vector<T>& values, int index) {
    return values[std::min(static_cast<std::size_t>(index), values.size() - 1)];
}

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
    using Waker::Waker;
    void start() override {
        QTimer::singleShot(0, this, [this] { emit finished(true, QStringLiteral("10 packets")); });
    }
};

class FakeReader final : public TailscaleReader {
public:
    FakeReader(std::shared_ptr<Script> script, TailscaleStatus status, QObject* parent)
        : TailscaleReader(parent), script_(std::move(script)), status_(std::move(status)) {}
    void start() override {
        if (++script_->readsInFlight > 1) script_->readsOverlapped = true;
        QTimer::singleShot(0, this, [this] {
            --script_->readsInFlight;
            emit finished(status_);
        });
    }

private:
    std::shared_ptr<Script> script_;
    TailscaleStatus status_;
};

class FakePinger final : public TailscalePinger {
public:
    FakePinger(TailscalePingResult result, int delayMs, QObject* parent)
        : TailscalePinger(parent), result_(std::move(result)), delayMs_(delayMs) {}
    void start() override {
        QTimer::singleShot(delayMs_, this, [this] { emit finished(result_); });
    }

private:
    TailscalePingResult result_;
    int delayMs_;
};

class FakeLauncher final : public Launcher {
public:
    FakeLauncher(std::shared_ptr<Script> script, QObject* parent) : Launcher(parent), script_(std::move(script)) {}
    void start() override {
        QTimer::singleShot(script_->launchDelayMs, this, [this] {
            script_->launched = true;
            emit finished(script_->launchOk, script_->launchOk ? QStringLiteral("opened") : QStringLiteral("not found"));
        });
    }

private:
    std::shared_ptr<Script> script_;
};

SessionFactories factoriesFor(const std::shared_ptr<Script>& script) {
    SessionFactories factories;
    factories.probe = [script](const ProbeTarget&, QObject* parent) -> Probe* {
        return new FakeProbe(at(script->checks, script->checksDone++), parent);
    };
    factories.waker = [](const WakeConfig&, QObject* parent) -> Waker* { return new FakeWaker(parent); };
    factories.launcher = [script](QObject* parent) -> Launcher* { return new FakeLauncher(script, parent); };
    factories.tailscale = [script](QObject* parent) -> TailscaleReader* {
        if (script->reads.empty()) return nullptr;
        return new FakeReader(script, at(script->reads, script->readsDone++), parent);
    };
    factories.tailscalePinger = [script](const TailscalePingRequest& request, QObject* parent) -> TailscalePinger* {
        const int index = static_cast<int>(script->asked.size());
        script->asked.push_back(request);
        if (script->pings.empty()) return nullptr;
        return new FakePinger(at(script->pings, index), script->pingDelayMs, parent);
    };
    return factories;
}

TailscaleStatus shown(std::optional<bool> online, const QString& state = QStringLiteral("Running")) {
    TailscaleStatus status;
    status.available = true;
    status.backendState = state;
    TailscalePeer peer;
    peer.dnsName = QStringLiteral("living-room-pc.example-tailnet.ts.net.");
    peer.addresses = {kHost};
    peer.online = online.value_or(false);
    peer.onlineUnknown = !online;
    status.peers.push_back(peer);
    return status;
}

TailscalePingResult pong(TailscalePath path = TailscalePath::Direct, const QString& via = QStringLiteral("192.0.2.7:41641"),
                         std::optional<int> ms = 24) {
    TailscalePingResult result;
    result.pongs.push_back(TailscalePong{path, via, ms});
    return result;
}

TailscalePingResult silence() {
    TailscalePingResult result;
    result.unanswered = 1;
    return result;
}

SessionConfig configFor(int limitMs, int statusMs = 10000) {
    SessionConfig config;
    config.check.host = kHost;
    config.pollIntervalMs = 5;
    config.overallTimeoutMs = limitMs;
    config.tailscaleWatch.statusIntervalMs = statusMs;
    WakeTarget target;
    target.destination = "192.0.2.255";
    config.wake = WakeConfig{*MacAddress::parse("00:00:5E:00:53:2A"), target};
    return config;
}

struct Run {
    std::optional<Outcome> outcome;
    QString summary;
    std::vector<TimelineEvent> events;
    bool settled = false;
    int eventsAtEnd = 0;

    int count(EventType type) const {
        return static_cast<int>(std::count_if(events.begin(), events.end(), [type](const TimelineEvent& e) { return e.type == type; }));
    }
    QStringList texts(EventType type) const {
        QStringList out;
        for (const TimelineEvent& e : events) {
            if (e.type == type) out << e.text;
        }
        return out;
    }
};

void follow(Session& session, Run& run) {
    QObject::connect(&session, &Session::timelineEvent, [&run](const TimelineEvent& e) { run.events.push_back(e); });
    QObject::connect(&session, &Session::pathSettled, [&run] { run.settled = true; });
    QObject::connect(&session, &Session::finished, [&run](Outcome outcome, const QString& summary) {
        run.outcome = outcome;
        run.summary = summary;
        run.eventsAtEnd = static_cast<int>(run.events.size());
    });
}

bool finishes(Session& session, Run& run) {
    follow(session, run);
    session.start();
    return QTest::qWaitFor([&run] { return run.outcome.has_value(); }, 5000);
}

}  // namespace

class DiagnoseTest : public QObject {
    Q_OBJECT

private slots:
    void initTestCase() { qputenv("WAKEDECK_TAILSCALE_CLI", QByteArrayLiteral("/nonexistent/wakedeck-test-tailscale")); }

    // ---- Following the computer while the run waits ----

    void onlyChangesOfTheStatusAreReported() {
        auto script = std::make_shared<Script>();
        TailscaleStatus noAnswer;  // the tool failed once: nothing has changed
        script->reads = {shown(false), shown(false), shown(std::nullopt), shown(true), noAnswer, shown(true), shown(false), shown(false)};
        Session session(configFor(1200, 10), factoriesFor(script));
        bool overlapped = true;  // while it waited; the last read at the limit does not wait for one still open
        connect(&session, &Session::timelineEvent, &session, [&](const TimelineEvent& e) {
            if (e.type == EventType::TimedOut) overlapped = script->readsOverlapped;
        });
        Run run;
        QVERIFY(finishes(session, run));
        QCOMPARE(*run.outcome, Outcome::TimedOut);
        QCOMPARE(run.texts(EventType::TailscaleChanged),
                 (QStringList{QStringLiteral("Tailscale now shows living-room-pc online"),
                              QStringLiteral("Tailscale now shows living-room-pc offline")}));
        QVERIFY(!overlapped);
        QVERIFY(script->readsDone >= 8);
        const auto change = std::find_if(run.events.begin(), run.events.end(), [](const TimelineEvent& e) { return e.type == EventType::TailscaleChanged; });
        QCOMPARE(change->detail, change->text);
        QCOMPARE(change->kind, EventKind::Info);
    }

    void tailscaleSwitchedOffDuringTheWaitIsReportedAndTheRunGoesOn() {
        auto script = std::make_shared<Script>();
        script->reads = {shown(false), shown(false, QStringLiteral("Stopped")), shown(false, QStringLiteral("Stopped")), shown(false)};
        Session session(configFor(800, 10), factoriesFor(script));
        Run run;
        QVERIFY(finishes(session, run));
        QCOMPARE(*run.outcome, Outcome::TimedOut);
        QCOMPARE(run.texts(EventType::TailscaleChanged),
                 (QStringList{QStringLiteral("Tailscale is no longer connected on this Mac (state: Stopped)"),
                              QStringLiteral("Tailscale is connected on this Mac again")}));
    }

    void nothingIsAskedForOtherHostsOrWithoutAFirstAnswer() {
        auto script = std::make_shared<Script>();
        script->reads = {shown(true)};
        script->pings = {pong()};
        SessionConfig config = configFor(60, 5);
        config.check.host = QStringLiteral("192.0.2.10");
        Session local(config, factoriesFor(script));
        Run run;
        QVERIFY(finishes(local, run));
        QCOMPARE(script->readsDone, 0);
        QVERIFY(script->asked.empty());

        auto mute = std::make_shared<Script>();
        mute->reads = {TailscaleStatus()};
        mute->pings = {pong()};
        Session unknown(configFor(60, 5), factoriesFor(mute));
        Run second;
        QVERIFY(finishes(unknown, second));
        QCOMPARE(mute->readsDone, 1);
        QVERIFY(mute->asked.empty());
    }

    void anAnswerHoldsOnlyUntilTheNextChange() {
        // Awake, then offline, then online and awake again: said twice.
        auto script = std::make_shared<Script>();
        script->reads = {shown(true), shown(true), shown(true), shown(true), shown(false), shown(true)};
        script->pings = {pong()};
        Session session(configFor(2000, 100), factoriesFor(script));
        Run run;
        QVERIFY(finishes(session, run));
        std::vector<EventType> order;
        for (const TimelineEvent& e : run.events) {
            if (e.type == EventType::PcAwake || e.type == EventType::TailscaleChanged) order.push_back(e.type);
        }
        QVERIFY(order == (std::vector<EventType>{EventType::PcAwake, EventType::TailscaleChanged, EventType::TailscaleChanged, EventType::PcAwake}));

        // The same when Tailscale on this Mac was off for a while.
        auto off = std::make_shared<Script>();
        off->reads = {shown(true), shown(true), shown(true), shown(true), shown(true, QStringLiteral("Stopped")), shown(true)};
        off->pings = {pong()};
        Session second(configFor(2000, 100), factoriesFor(off));
        Run again;
        QVERIFY(finishes(second, again));
        QCOMPARE(again.count(EventType::TailscaleChanged), 2);
        QCOMPARE(again.count(EventType::PcAwake), 2);
    }

    // ---- The ping when the service stays silent ----

    void aSilentServiceOnAnOnlineComputerIsPingedOnce() {
        auto script = std::make_shared<Script>();
        script->reads = {shown(true)};
        script->pings = {pong()};
        Session session(configFor(800), factoriesFor(script));
        Run run;
        QVERIFY(finishes(session, run));
        QCOMPARE(*run.outcome, Outcome::TimedOut);
        QCOMPARE(script->asked.size(), std::size_t(2));  // once while waiting, once at the limit
        QCOMPARE(script->asked.front().host, kHost);
        QCOMPARE(script->asked.front().count, 1);
        QCOMPARE(run.count(EventType::PcAwake), 1);
        QCOMPARE(run.texts(EventType::PcAwake).front(),
                 QStringLiteral("The PC is awake: it answers through Tailscale, but Sunshine does not yet"));
        QVERIFY(awakeButSilent(session.observations()));
        // Four missed checks first: the one before the wait does not count.
        int missedBefore = 0;
        for (const TimelineEvent& e : run.events) {
            if (e.type == EventType::PcAwake) break;
            if (e.type == EventType::CheckNotReady && e.checkNumber > 1) ++missedBefore;
        }
        QVERIFY2(missedBefore >= 4, qPrintable(QString::number(missedBefore)));
        QVERIFY(run.summary.startsWith(QStringLiteral("The PC is awake, but Sunshine is not answering.")));
        QVERIFY(run.summary.contains(restartSunshineCommand()));
        QVERIFY(!run.summary.contains(QStringLiteral("still off")));
    }

    void anOfflineComputerIsPingedOnlyAtTheLimit() {
        auto script = std::make_shared<Script>();
        script->reads = {shown(false)};
        script->pings = {silence()};
        Session session(configFor(120), factoriesFor(script));
        Run run;
        QVERIFY(finishes(session, run));
        QCOMPARE(script->asked.size(), std::size_t(1));
        QCOMPARE(run.count(EventType::PcAwake), 0);
        QVERIFY(session.observations().ping == PingAtTimeout::NoReply);
        QVERIFY(run.summary.contains(QStringLiteral("Tailscale still shows the computer offline")));
        QVERIFY(run.summary.contains(QStringLiteral("never answered")));
    }

    void anAnswerAtTheLimitAloneExplainsTheRun() {
        auto script = std::make_shared<Script>();
        script->reads = {shown(false)};
        script->pings = {pong()};
        Session session(configFor(60), factoriesFor(script));
        Run run;
        QVERIFY(finishes(session, run));
        QCOMPARE(run.texts(EventType::PcAwake),
                 QStringList{QStringLiteral("The PC is awake: it answered through Tailscale, but Sunshine did not")});
        QVERIFY(run.summary.startsWith(QStringLiteral("The PC is awake, but Sunshine is not answering.")));
        QVERIFY(!run.summary.contains(QStringLiteral("offline")));  // the ping outweighs the status
    }

    void aWrongAnswerIsNotSilence() {
        auto script = std::make_shared<Script>();
        script->checks = {ProbeStatus::NotReady};
        script->reads = {shown(true)};
        script->pings = {pong()};
        Session session(configFor(120), factoriesFor(script));
        Run run;
        QVERIFY(finishes(session, run));
        QCOMPARE(script->asked.size(), std::size_t(1));  // only at the limit
        QCOMPARE(run.count(EventType::PcAwake), 0);
        QVERIFY(!awakeButSilent(session.observations()));
        QVERIFY(run.summary.contains(QStringLiteral("not with the reply WakeDeck expects")));
    }

    void aSlowLastPingHoldsTheEndButNotACancel() {
        auto script = std::make_shared<Script>();
        script->reads = {shown(false)};
        script->pings = {pong()};
        script->pingDelayMs = 100000;
        Session session(configFor(40), factoriesFor(script));
        Run run;
        follow(session, run);
        session.start();
        QVERIFY(QTest::qWaitFor([&] { return session.concluding(); }, 5000));
        QTest::qWait(30);
        QVERIFY(!run.outcome);
        QVERIFY(!session.extendTimeout(1000));
        session.cancel();
        QCOMPARE(run.outcome.value_or(Outcome::TimedOut), Outcome::Cancelled);
    }

    // ---- The way to a ready computer ----

    void thePathIsShownWhenItArrivesInTime() {
        auto script = std::make_shared<Script>();
        script->checks = {ProbeStatus::Ready};
        script->reads = {shown(true)};
        script->pings = {pong()};
        script->launchDelayMs = 60;
        Session session(configFor(1000), factoriesFor(script));
        Run run;
        QVERIFY(finishes(session, run));
        QCOMPARE(*run.outcome, Outcome::ReadyWithoutWake);
        QCOMPARE(run.texts(EventType::ConnectionPath), QStringList{QStringLiteral("Connected directly, 24 ms")});
        QVERIFY(run.settled);
        QVERIFY(!session.pathPending());
        QVERIFY(script->asked.front().untilDirect);  // a direct answer settles it at once
    }

    void aSlowPathNeverDelaysTheClient() {
        auto script = std::make_shared<Script>();
        script->checks = {ProbeStatus::TimedOut, ProbeStatus::Ready};
        script->reads = {shown(false)};
        script->pings = {pong(TailscalePath::Derp, QStringLiteral("fra"), 48)};
        script->pingDelayMs = 150;
        Session session(configFor(1000), factoriesFor(script));
        Run run;
        QVERIFY(finishes(session, run));
        QCOMPARE(*run.outcome, Outcome::ReadyAfterWake);
        QVERIFY(script->launched);
        QVERIFY(session.pathPending());
        QCOMPARE(run.count(EventType::ConnectionPath), 0);
        QVERIFY(QTest::qWaitFor([&run] { return run.settled; }, 5000));
        QCOMPARE(static_cast<int>(run.events.size()), run.eventsAtEnd + 1);
        QCOMPARE(run.events.back().type, EventType::ConnectionPath);
        QCOMPARE(run.events.back().text, QStringLiteral("Connected through a relay in Frankfurt, 48 ms: picture quality may suffer"));
        QCOMPARE(run.events.back().detail, run.events.back().text);
    }

    void aBadEndingDoesNotWaitForThePath() {
        // `connect` leaves when the path is settled or not pending; both false would be forever.
        auto script = std::make_shared<Script>();
        script->checks = {ProbeStatus::Ready};
        script->reads = {shown(true)};
        script->pings = {pong()};
        script->pingDelayMs = 80;
        script->launchOk = false;
        Session session(configFor(1000), factoriesFor(script));
        bool pendingAtEnd = true;
        connect(&session, &Session::finished, &session, [&] { pendingAtEnd = session.pathPending(); });
        Run run;
        QVERIFY(finishes(session, run));
        QCOMPARE(*run.outcome, Outcome::LaunchFailed);
        QCOMPARE(script->asked.size(), std::size_t(1));
        QVERIFY(!pendingAtEnd);
        QTest::qWait(150);  // the late answer changes nothing
        QVERIFY(!session.pathPending());
        QCOMPARE(run.count(EventType::ConnectionPath), 0);

        // Cancelled while the client is being opened: the same.
        script->launchOk = true;
        script->launchDelayMs = 100000;
        Session stopped(configFor(1000), factoriesFor(script));
        Run second;
        follow(stopped, second);
        stopped.start();
        QVERIFY(QTest::qWaitFor([&] { return stopped.state() == SessionState::Launching; }, 5000));
        stopped.cancel();
        QVERIFY(!stopped.pathPending());
    }

    void noAnswerAboutThePathSaysNothing() {
        auto script = std::make_shared<Script>();
        script->checks = {ProbeStatus::Ready};
        script->reads = {shown(true)};
        script->pings = {silence()};
        Session session(configFor(1000), factoriesFor(script));
        Run run;
        QVERIFY(finishes(session, run));
        QVERIFY(QTest::qWaitFor([&run] { return run.settled; }, 5000));
        QCOMPARE(run.count(EventType::ConnectionPath), 0);
    }

    void pathsInWords() {
        QCOMPARE(describePath(TailscalePong{TailscalePath::Direct, QStringLiteral("192.0.2.7:41641"), std::nullopt}),
                 QStringLiteral("Connected directly"));
        QCOMPARE(describePath(TailscalePong{TailscalePath::PeerRelay, QStringLiteral("192.0.2.7:41641"), 30}),
                 QStringLiteral("Connected through another device of your Tailscale network, 30 ms"));
        QCOMPARE(describePath(TailscalePong{TailscalePath::Derp, QStringLiteral("xyz"), 90}),
                 QStringLiteral("Connected through a relay (xyz), 90 ms: picture quality may suffer"));
        QCOMPARE(describePath(TailscalePong{TailscalePath::Derp, QString(), std::nullopt}),
                 QStringLiteral("Connected through a relay: picture quality may suffer"));
        QVERIFY(describePath(TailscalePong{TailscalePath::Unknown, QStringLiteral("pigeon"), 5}).isEmpty());
        QCOMPARE(relayRegionName(QStringLiteral("SAO")), QString::fromUtf8("São Paulo"));
        QVERIFY(relayRegionName(QString()).isEmpty());
    }

    // ---- Explanations ----

    void explainWhatThePingShowed() {
        Observations o;
        o.check.host = kHost;
        o.check.kind = ProbeKind::Tcp;
        o.check.port = 3389;
        o.wakeConfigured = true;
        ProbeResult missed;
        missed.status = ProbeStatus::Refused;
        o.checks.push_back(Observation{QDateTime::currentDateTime(), missed});
        o.ping = PingAtTimeout::Answered;
        o.pingAnsweredAt = QDateTime(QDate(2026, 5, 4), QTime(18, 4, 12));
        o.tailscale = TailscaleAtTimeout::DeviceOffline;
        const QString other = explainTimeout(o);
        QVERIFY2(other.startsWith(QStringLiteral("The PC is awake, but the service on port 3389 is not answering.")), qPrintable(other));
        QVERIFY(other.contains(QStringLiteral("ping at 18:04:12, so it is awake")));
        QVERIFY(!other.contains(QStringLiteral("SunshineService")));

        // It answered during the wait and not at the end.
        o.checks.back().result.status = ProbeStatus::TimedOut;
        o.ping = PingAtTimeout::NoReply;
        o.tailscale = TailscaleAtTimeout::DeviceOnline;
        const QString gone = explainTimeout(o);
        QVERIFY2(gone.contains(QStringLiteral("at 18:04:12, but not at the end")), qPrintable(gone));
        QVERIFY(gone.contains(QStringLiteral("may have gone back to sleep")));
        QVERIFY(!gone.contains(QStringLiteral("never answered")));
        QVERIFY(gone.contains(QStringLiteral("shows the computer online, but it did not answer a ping")));

        // The name does not resolve: the service was never asked.
        o.checks.back().result.status = ProbeStatus::ResolveFailed;
        o.ping = PingAtTimeout::Answered;
        QVERIFY(!awakeButSilent(o));
        QVERIFY(explainTimeout(o).contains(QStringLiteral("could not be resolved")));
    }

    // ---- SSH ----

    void sshAddresses() {
        const auto url = [](const char* user, const char* host) {
            const auto built = sshUrl(QString::fromLatin1(user), QString::fromLatin1(host));
            return built ? QString::fromLatin1(built->toEncoded()) : QStringLiteral("refused");
        };
        QCOMPARE(url("player", "pc.example.net"), QStringLiteral("ssh://player@pc.example.net"));
        QCOMPARE(url(" player ", " 100.64.0.10 "), QStringLiteral("ssh://player@100.64.0.10"));
        QCOMPARE(url("OFFICE\\player.one", "living-room-pc"), QStringLiteral("ssh://OFFICE%5Cplayer.one@living-room-pc"));
        QCOMPARE(url("player", "fd7a:115c:a1e0::a"), QStringLiteral("ssh://player@[fd7a:115c:a1e0::a]"));
        for (const char* user : {"", " ", "-oProxyCommand=x", "a b", "a;b", "a$b", "a'b", "a\"b", "a`b", "a@b", "a:b", "a/b", "a%20b", "a\nb"}) {
            QVERIFY2(url(user, "pc.example.net") == QLatin1String("refused"), user);
        }
        for (const char* host : {"", "-pc", "pc -oX", "pc;ls", "pc$(ls)", "pc/x", "pc:22", "user@pc", "pc..net", ".pc", "pc.-x", "a\nb", "::zz", "[::1]", "pc?x", "pc#x"}) {
            QVERIFY2(url("player", host) == QLatin1String("refused"), host);
        }
        QVERIFY(!sshUserError(QString(200, QLatin1Char('a'))).isEmpty());
        QVERIFY(!sshHostError(QString(300, QLatin1Char('a'))).isEmpty());
        QVERIFY(!sshUserError(QString::fromUtf8("jösé")).isEmpty());
    }

    void theCommandNamesSunshinesService() {
        QCOMPARE(restartSunshineCommand(), QStringLiteral("powershell -NoProfile -Command \"Restart-Service -Name SunshineService\""));
    }
};

QTEST_GUILESS_MAIN(DiagnoseTest)
#include "test_diagnose.moc"
