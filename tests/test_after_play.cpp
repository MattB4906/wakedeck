// Qt Test suite for the check after playing, with scripted checks and a clock
// that only moves when a check runs. No sockets are opened.
#include <QtTest>

#include <QTimer>
#include <algorithm>
#include <memory>
#include <optional>
#include <vector>

#include "engine/AfterPlayCheck.h"

using namespace wakedeck;

namespace {

constexpr ProbeStatus kReady = ProbeStatus::Ready;
constexpr ProbeStatus kSilent = ProbeStatus::TimedOut;
constexpr ProbeStatus kNoRoute = ProbeStatus::Unreachable;
constexpr ProbeStatus kRefused = ProbeStatus::Refused;

struct Script {
    std::vector<ProbeStatus> statuses;  // one per check; the last one repeats
    std::vector<bool> online{true};     // one per check; the last one repeats
    bool offlineAfterCheck = false;     // the connection goes while the check runs
    bool hang = false;                  // checks never report back
    qint64 now = 1000;                  // the fake clock
    qint64 checkTakesMs = 5000;         // how far a check moves it
    int checks = 0;
    int inFlight = 0;
    bool overlapped = false;
    bool duringCheck = false;
};

template <typename T>
T at(const std::vector<T>& values, int index) {
    return values[std::min(static_cast<std::size_t>(index), values.size() - 1)];
}

class ScriptedProbe final : public Probe {
public:
    ScriptedProbe(std::shared_ptr<Script> script, int index, QObject* parent)
        : Probe(parent), script_(std::move(script)), index_(index) {}
    void start() override {
        if (++script_->inFlight > 1) script_->overlapped = true;
        if (script_->hang) return;
        QTimer::singleShot(0, this, [this] {
            --script_->inFlight;
            script_->now += script_->checkTakesMs;
            script_->duringCheck = script_->offlineAfterCheck;
            ProbeResult result;
            result.status = at(script_->statuses, index_);
            emit finished(result);
            script_->duringCheck = false;
        });
    }

private:
    std::shared_ptr<Script> script_;
    int index_;
};

struct Run {
    int count = 0;
    AfterPlayResult result = AfterPlayResult::Stopped;
    QString text;
};

std::unique_ptr<AfterPlayCheck> makeCheck(const std::shared_ptr<Script>& script, AfterPlayConfig config = {}) {
    config.target.host = QStringLiteral("192.0.2.10");
    return std::make_unique<AfterPlayCheck>(
        config,
        [script](const ProbeTarget&, QObject* parent) -> Probe* { return new ScriptedProbe(script, script->checks++, parent); },
        [script] { return !script->duringCheck && at(script->online, script->checks); },
        [script] { return script->now; });
}

void watch(AfterPlayCheck& check, Run& run) {
    QObject::connect(&check, &AfterPlayCheck::finished, [&run](AfterPlayResult result, const QString& text) {
        ++run.count;
        run.result = result;
        run.text = text;
    });
}

Run runCheck(const std::shared_ptr<Script>& script, AfterPlayConfig config = {}) {
    Run run;
    const std::unique_ptr<AfterPlayCheck> check = makeCheck(script, config);
    watch(*check, run);
    check->start();
    if (run.count > 0) run.count = -100;  // never from inside start()
    [[maybe_unused]] const bool finished = QTest::qWaitFor([&run] { return run.count > 0; }, 5000);
    QTest::qWait(20);
    return run;
}

std::shared_ptr<Script> script(std::vector<ProbeStatus> statuses, std::vector<bool> online = {true}) {
    auto out = std::make_shared<Script>();
    out->statuses = std::move(statuses);
    out->online = std::move(online);
    return out;
}

}  // namespace

class AfterPlayTest : public QObject {
    Q_OBJECT

private slots:
    void defaults() {
        const AfterPlayConfig config;
        QCOMPARE(config.intervalMs, 5000);
        QCOMPARE(config.limitMs, 120000);
        QCOMPARE(config.inARow, 3);
    }

    void results_data() {
        QTest::addColumn<std::vector<ProbeStatus>>("statuses");
        QTest::addColumn<std::vector<bool>>("online");
        QTest::addColumn<AfterPlayResult>("expected");
        QTest::addColumn<int>("checks");
        using S = std::vector<ProbeStatus>;
        using O = std::vector<bool>;
        // Checks 5 s apart from the start to the two-minute mark: 25.
        QTest::newRow("asleep at once") << S{kSilent} << O{true} << AfterPlayResult::AsleepProbably << 3;
        QTest::newRow("asleep later") << S{kReady, kReady, kSilent, kNoRoute, kSilent} << O{true} << AfterPlayResult::AsleepProbably << 5;
        QTest::newRow("a single answer starts the count again")
            << S{kSilent, kSilent, kReady, kSilent, kSilent, kSilent} << O{true} << AfterPlayResult::AsleepProbably << 6;
        QTest::newRow("shutting down: refused, then silent")
            << S{kReady, kRefused, kRefused, kSilent, kSilent, kSilent} << O{true} << AfterPlayResult::AsleepProbably << 6;
        QTest::newRow("Sunshine stopped") << S{kReady, kRefused} << O{true} << AfterPlayResult::SunshineStopped << 4;
        QTest::newRow("still on") << S{kReady} << O{true} << AfterPlayResult::StillOn << 25;
        QTest::newRow("another answer is an answer") << S{ProbeStatus::NotReady} << O{true} << AfterPlayResult::StillOn << 25;
        QTest::newRow("silence while the Mac is offline") << S{kSilent} << O{false} << AfterPlayResult::CannotTell << 25;
        QTest::newRow("Mac offline first, then back")
            << S{kSilent} << O{false, false, false, false, true} << AfterPlayResult::AsleepProbably << 7;
        QTest::newRow("name not found") << S{ProbeStatus::ResolveFailed} << O{true} << AfterPlayResult::CannotTell << 25;
        S mixed;
        for (int i = 0; i < 12; ++i) mixed.insert(mixed.end(), {kReady, kSilent});
        QTest::newRow("mixed at the end") << mixed << O{true} << AfterPlayResult::CannotTell << 25;
        S answersLast = mixed;
        answersLast.back() = kReady;
        QTest::newRow("answers at the end") << answersLast << O{true} << AfterPlayResult::StillOn << 25;
    }

    void results() {
        QFETCH(std::vector<ProbeStatus>, statuses);
        QFETCH(std::vector<bool>, online);
        QFETCH(AfterPlayResult, expected);
        QFETCH(int, checks);
        const auto plan = script(statuses, online);
        const Run run = runCheck(plan);
        QCOMPARE(run.count, 1);
        QCOMPARE(run.result, expected);
        QCOMPARE(plan->checks, checks);
        QVERIFY(!plan->overlapped);
        QCOMPARE(run.text, describeAfterPlay(expected));
    }

    void theConnectionGoingDuringACheckIsNotSleep() {
        const auto plan = script({kSilent});
        plan->offlineAfterCheck = true;
        QCOMPARE(runCheck(plan).result, AfterPlayResult::CannotTell);
    }

    void checksKeepTheirInterval() {
        const auto plan = script({kReady});
        AfterPlayConfig config;
        config.intervalMs = 40;
        config.limitMs = 120;
        plan->checkTakesMs = 10;
        // The fake clock does not move between checks, so only the real pause is
        // measured: 30 ms before the second check.
        QElapsedTimer clock;
        clock.start();
        const std::unique_ptr<AfterPlayCheck> check = makeCheck(plan, config);
        check->start();
        QTRY_VERIFY(plan->checks >= 2);
        QVERIFY(clock.elapsed() >= 25);
    }

    void realClock() {
        const auto plan = script({kReady});
        AfterPlayConfig config;
        config.intervalMs = 20;
        config.limitMs = 100;
        Run run;
        AfterPlayCheck check(
            config, [plan](const ProbeTarget&, QObject* parent) -> Probe* { return new ScriptedProbe(plan, plan->checks++, parent); },
            [] { return true; });
        watch(check, run);
        check.start();
        QTRY_COMPARE(run.count, 1);
        QCOMPARE(run.result, AfterPlayResult::StillOn);
        QVERIFY(plan->checks >= 2 && plan->checks <= 6);
    }

    void withoutAWayToKnowAboutTheMacSilenceIsNotSleep() {
        const auto plan = script({kSilent});
        Run run;
        AfterPlayCheck check(
            AfterPlayConfig(), [plan](const ProbeTarget&, QObject* parent) -> Probe* { return new ScriptedProbe(plan, plan->checks++, parent); },
            nullptr, [plan] { return plan->now; });
        watch(check, run);
        check.start();
        QTRY_COMPARE(run.count, 1);
        QCOMPARE(run.result, AfterPlayResult::CannotTell);
    }

    void aCheckThatNeverReportsCountsAsSilent() {
        const auto plan = script({kReady});
        plan->hang = true;
        AfterPlayConfig config;
        config.target.timeoutMs = -980;  // with the margin: 20 ms
        config.intervalMs = 1;
        QCOMPARE(runCheck(plan, config).result, AfterPlayResult::AsleepProbably);
    }

    void cancelling() {
        const auto plan = script({kReady});
        plan->hang = true;
        const std::unique_ptr<AfterPlayCheck> check = makeCheck(plan);
        Run run;
        watch(*check, run);
        check->cancel();  // not started: nothing to stop
        QCOMPARE(run.count, 0);
        check->start();
        QVERIFY(check->running());
        QTRY_COMPARE(plan->checks, 1);
        check->cancel();
        QCOMPARE(run.count, 1);
        QCOMPARE(run.result, AfterPlayResult::Stopped);
        QVERIFY(!check->running());
        check->cancel();
        QTest::qWait(30);
        QCOMPARE(run.count, 1);
        QCOMPARE(plan->checks, 1);
    }

    void destroyedWhileRunning() {
        const auto plan = script({kReady});
        Run run;
        {
            const std::unique_ptr<AfterPlayCheck> check = makeCheck(plan);
            watch(*check, run);
            check->start();
            QTRY_VERIFY(plan->checks >= 1);
        }
        QTest::qWait(20);
        QCOMPARE(run.count, 0);
    }

    void textsClaimNoMoreThanWasSeen() {
        QVERIFY(describeAfterPlay(AfterPlayResult::AsleepProbably).contains(QStringLiteral("probably asleep")));
        QVERIFY(describeAfterPlay(AfterPlayResult::SunshineStopped).contains(QStringLiteral("Sunshine is not running")));
        QVERIFY(!describeAfterPlay(AfterPlayResult::SunshineStopped, ProbeKind::Tcp).contains(QStringLiteral("Sunshine")));
        QVERIFY(shortAfterPlayText(AfterPlayResult::AsleepProbably).contains(QStringLiteral("probably")));
        for (AfterPlayResult result : {AfterPlayResult::AsleepProbably, AfterPlayResult::SunshineStopped, AfterPlayResult::StillOn,
                                       AfterPlayResult::CannotTell, AfterPlayResult::Stopped}) {
            QVERIFY(!describeAfterPlay(result).contains(QStringLiteral("is off")));
            QCOMPARE(afterPlayResultFromName(afterPlayResultName(result)), std::optional<AfterPlayResult>(result));
        }
        QVERIFY(!afterPlayResultFromName(QStringLiteral("something")).has_value());
    }
};

QTEST_GUILESS_MAIN(AfterPlayTest)
#include "test_after_play.moc"
