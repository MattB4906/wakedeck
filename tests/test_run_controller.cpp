// RunController without a window: the same fakes as test_gui, a plain
// QCoreApplication, and the state read as values.
#include <QtTest>

#include <QCoreApplication>
#include <QSignalSpy>
#include <QScopeGuard>
#include <QTemporaryDir>
#include <memory>
#include <optional>

#include "app/RunController.h"
#include "engine/TimingHistory.h"
#include "fake_run.h"

using namespace wakedeck::app;

namespace {

// A controller with its history in a temporary folder.
struct Bench {
    explicit Bench(std::shared_ptr<Script> s = std::make_shared<Script>())
        : script(std::move(s)), runs(fakeFactories(script), TimingHistory(dir.filePath(QStringLiteral("history.json")))) {
        QObject::connect(&runs, &RunController::runFinished, &runs, [this](Outcome o) { outcome = o; });
        QObject::connect(&runs, &RunController::stepFinished, &runs, [this] { ++stepsFinished; });
    }
    bool waitForOutcome() {
        return QTest::qWaitFor([this] { return outcome.has_value(); }, 5000);
    }
    bool waitForStep() {
        return QTest::qWaitFor([this] { return stepsFinished > 0; }, 5000);
    }
    bool checkAll(const std::vector<Profile>& profiles) {
        QSignalSpy spy(&runs, &RunController::checkAllFinished);
        return runs.checkAll(profiles) && (spy.count() > 0 || spy.wait(5000));
    }
    QStringList lines() const {
        QStringList out;
        for (const TimelineEvent& event : runs.timeline()) out << event.text;
        return out;
    }

    QTemporaryDir dir;
    std::shared_ptr<Script> script;
    RunController runs;
    std::optional<Outcome> outcome;
    int stepsFinished = 0;
};

StepState stateOf(const RunController& runs, StepId id) {
    const RunStep* step = runs.state().step(id);
    return step ? step->state : StepState::Pending;
}

std::vector<StepId> idsOf(const RunState& state) {
    std::vector<StepId> ids;
    for (const RunStep& step : state.steps) ids.push_back(step.id);
    return ids;
}

Profile tailscaleProfile() {
    Profile profile = sampleProfile(QStringLiteral("PC"), true, true);
    profile.check.host = QStringLiteral("100.64.0.10");
    return profile;
}

QString badgeText(const RunController& runs, const QString& name) {
    const auto badge = runs.badge(name);
    return badge ? badge->text() : QString();
}

}  // namespace

class RunControllerTest : public QObject {
    Q_OBJECT

private slots:
    void startsIdle() {
        Bench bench;
        const RunState& state = bench.runs.state();
        QCOMPARE(state.kind, RunKind::None);
        QCOMPARE(state.phase, RunPhase::Idle);
        QCOMPARE(state.headline, QStringLiteral("Not checked yet"));
        QCOMPARE(state.wakeStatus, QStringLiteral("not sent"));
        QCOMPARE(state.serviceStatus, QStringLiteral("not checked"));
        QVERIFY(state.steps.empty());
        QVERIFY(bench.runs.timeline().empty());
        QVERIFY(!bench.runs.isRunning());
    }

    void actionsFollowTheComputer() {
        Bench bench;
        const RunActions none = bench.runs.actionsFor(nullptr);
        QVERIFY(!none.connect && !none.check && !none.wake && !none.open && !none.cancel && !none.keepWaiting);
        QVERIFY(none.checkAll && none.changeComputers);
        const Profile full = sampleProfile(QStringLiteral("Full"), true, true);
        const Profile bare = sampleProfile(QStringLiteral("Bare"), false, false);
        const RunActions forFull = bench.runs.actionsFor(&full);
        QVERIFY(forFull.connect && forFull.check && forFull.wake && forFull.open);
        QVERIFY(!forFull.tryAgain && !forFull.locateClient);
        const RunActions forBare = bench.runs.actionsFor(&bare);
        QVERIFY(forBare.connect && forBare.check && !forBare.wake && !forBare.open);
        QVERIFY(!bench.runs.wakeOnly(bare));
        QVERIFY(!bench.runs.openClient(bare));
        QVERIFY(!bench.runs.isRunning());
    }

    void aRunThatWakesGoesThroughEveryStep() {
        Bench bench;
        bench.script->statuses = {ProbeStatus::TimedOut, ProbeStatus::TimedOut, ProbeStatus::Ready};
        bench.script->tailscaleState = QStringLiteral("Running");
        std::vector<RunPhase> phases;
        QStringList headlines;
        connect(&bench.runs, &RunController::changed, &bench.runs, [&] {
            const RunState& state = bench.runs.state();
            if (phases.empty() || phases.back() != state.phase) phases.push_back(state.phase);
            if (headlines.isEmpty() || headlines.constLast() != state.headline) headlines << state.headline;
        });
        QVERIFY(bench.runs.connectTo(tailscaleProfile()));
        QVERIFY(bench.runs.state().running);
        QCOMPARE(stateOf(bench.runs, StepId::Tailscale), StepState::Active);
        QCOMPARE(bench.runs.state().headline, QStringLiteral("Asking Tailscale…"));
        QVERIFY(bench.waitForOutcome());
        QCOMPARE(*bench.outcome, Outcome::ReadyAfterWake);

        const RunState& state = bench.runs.state();
        QCOMPARE(idsOf(state), (std::vector<StepId>{StepId::Tailscale, StepId::Wake, StepId::Waiting, StepId::Ready, StepId::Open}));
        QDateTime previousEnd = state.startedAt;
        for (const RunStep& step : state.steps) {
            QVERIFY2(step.state == StepState::Done, qPrintable(stepTitle(step.id)));
            QVERIFY(step.startedAt.isValid() && step.endedAt.isValid());
            QVERIFY(step.startedAt >= previousEnd && step.endedAt >= step.startedAt);
            previousEnd = step.endedAt;
        }
        QVERIFY(state.step(StepId::Tailscale)->detail.contains(QStringLiteral("online")));
        QVERIFY(state.step(StepId::Wake)->detail.contains(QStringLiteral("10 packets")));
        QCOMPARE(state.step(StepId::Open)->detail, QStringLiteral("fake client"));
        QCOMPARE(phases, (std::vector<RunPhase>{RunPhase::Checking, RunPhase::Waking, RunPhase::Waiting, RunPhase::Opening,
                                                RunPhase::Finished}));
        QVERIFY(headlines.contains(QStringLiteral("Sending the wake request…")));
        QVERIFY(headlines.contains(QStringLiteral("Wake request sent, waiting for an answer…")));
        QVERIFY(headlines.contains(QStringLiteral("Ready, opening the client…")));
        QVERIFY2(state.headline.startsWith(QStringLiteral("Ready at ")) && state.headline.endsWith(QStringLiteral(", client opened")),
                 qPrintable(state.headline));
        QCOMPARE(state.outcome, std::optional<Outcome>(Outcome::ReadyAfterWake));
        QCOMPARE(state.wakeSends, 1);
        QVERIFY(!state.running && !state.progress && state.explanation.isEmpty());
        QVERIFY(state.endedAt.isValid());
        // The run was recorded, so the next one knows the usual time.
        QVERIFY(bench.runs.history().learned(QStringLiteral("PC")).has_value());
    }

    void readyAtOnceSkipsWhatWasNotNeeded() {
        Bench bench;
        bench.script->tailscaleState.clear();  // the tool gives no answer
        QVERIFY(bench.runs.connectTo(tailscaleProfile()));
        QVERIFY(bench.waitForOutcome());
        QCOMPARE(*bench.outcome, Outcome::ReadyWithoutWake);
        QCOMPARE(stateOf(bench.runs, StepId::Tailscale), StepState::Skipped);
        QCOMPARE(stateOf(bench.runs, StepId::Wake), StepState::Skipped);
        QCOMPARE(stateOf(bench.runs, StepId::Waiting), StepState::Skipped);
        QVERIFY(!bench.runs.state().step(StepId::Wake)->startedAt.isValid());
        QCOMPARE(stateOf(bench.runs, StepId::Ready), StepState::Done);
        QCOMPARE(stateOf(bench.runs, StepId::Open), StepState::Done);
        QCOMPARE(bench.script->wakersCreated, 0);
    }

    void stepsThatCannotHappenAreNotListed() {
        Bench bench;
        QVERIFY(bench.runs.connectTo(sampleProfile(QStringLiteral("PC"), false, false)));
        QCOMPARE(idsOf(bench.runs.state()), (std::vector<StepId>{StepId::Waiting, StepId::Ready}));
        QVERIFY(bench.waitForOutcome());
        QVERIFY(!bench.runs.state().headline.contains(QStringLiteral("client")));
    }

    void timeoutExplainsAndOffersToTryAgain() {
        Bench bench;
        bench.script->statuses = {ProbeStatus::TimedOut};
        Profile profile = sampleProfile(QStringLiteral("PC"), true, true);
        profile.overallTimeoutMs = 400;
        QVERIFY(bench.runs.connectTo(profile));
        QTRY_COMPARE(bench.runs.state().phase, RunPhase::Waiting);
        QVERIFY(bench.runs.state().progress.has_value());
        QVERIFY(bench.runs.actionsFor(&profile).keepWaiting);
        QVERIFY(bench.runs.actionsFor(&profile).cancel);
        QVERIFY(!bench.runs.actionsFor(&profile).tryAgain);
        QVERIFY(bench.waitForOutcome());
        QCOMPARE(*bench.outcome, Outcome::TimedOut);
        QCOMPARE(bench.runs.state().headline, QStringLiteral("No answer in time"));
        QCOMPARE(stateOf(bench.runs, StepId::Wake), StepState::Done);
        QCOMPARE(stateOf(bench.runs, StepId::Waiting), StepState::Failed);
        QCOMPARE(stateOf(bench.runs, StepId::Ready), StepState::Pending);
        QVERIFY(!bench.runs.state().explanation.isEmpty());
        const RunActions can = bench.runs.actionsFor(&profile);
        QVERIFY(can.tryAgain && !can.locateClient && !can.keepWaiting && !can.cancel);
        bench.runs.clear();
        QVERIFY(bench.runs.state().explanation.isEmpty() && bench.runs.timeline().empty());
        QVERIFY(!bench.runs.actionsFor(&profile).tryAgain);
    }

    void aFailedWakeRequestFailsItsStep() {
        Bench bench;
        bench.script->statuses = {ProbeStatus::TimedOut};
        bench.script->wakeOk = false;
        QVERIFY(bench.runs.connectTo(sampleProfile(QStringLiteral("PC"), true, true)));
        QVERIFY(bench.waitForOutcome());
        QCOMPARE(*bench.outcome, Outcome::WakeFailed);
        QCOMPARE(stateOf(bench.runs, StepId::Wake), StepState::Failed);
        QCOMPARE(stateOf(bench.runs, StepId::Waiting), StepState::Pending);
        QCOMPARE(bench.runs.state().headline, QStringLiteral("The wake request could not be sent"));
    }

    void tailscaleOffFailsItsStepAndClearsTheBadge() {
        Bench bench;
        const Profile profile = tailscaleProfile();
        QVERIFY(bench.checkAll({profile}));
        QCOMPARE(badgeText(bench.runs, QStringLiteral("PC")), QStringLiteral("ready"));
        bench.script->tailscaleState = QStringLiteral("Stopped");
        QVERIFY(bench.runs.connectTo(profile));
        QVERIFY(bench.waitForOutcome());
        QCOMPARE(*bench.outcome, Outcome::TailscaleOff);
        QCOMPARE(stateOf(bench.runs, StepId::Tailscale), StepState::Failed);
        QVERIFY(bench.runs.state().step(StepId::Tailscale)->detail.contains(QStringLiteral("not connected")));
        QVERIFY(!bench.runs.badge(QStringLiteral("PC")));
    }

    void aClientThatDoesNotOpenOffersToLocateIt() {
        const Profile profile = sampleProfile(QStringLiteral("PC"), true, true);
        for (const bool wholeRun : {true, false}) {
            Bench bench;
            bench.script->launchOk = false;
            QVERIFY(wholeRun ? bench.runs.connectTo(profile) : bench.runs.openClient(profile));
            QVERIFY(wholeRun ? bench.waitForOutcome() : bench.waitForStep());
            QCOMPARE(stateOf(bench.runs, StepId::Open), StepState::Failed);
            QVERIFY(bench.runs.state().explanation.contains(QStringLiteral("not found")));
            const RunActions can = bench.runs.actionsFor(&profile);
            QVERIFY(can.locateClient && can.tryAgain);
            QCOMPARE(bench.runs.ownedClientPid(), qint64(0));
        }
    }

    void cancelIsNotOfferedOnceTheClientIsOpening() {
        Bench bench;
        bench.script->launchDelayMs = 80;
        const Profile profile = sampleProfile(QStringLiteral("PC"), true, true);
        QVERIFY(bench.runs.connectTo(profile));
        QVERIFY(bench.runs.actionsFor(&profile).cancel);
        QTRY_COMPARE(bench.runs.state().phase, RunPhase::Opening);
        QVERIFY(bench.runs.isRunning());
        QVERIFY(!bench.runs.actionsFor(&profile).cancel);
        QVERIFY(!bench.runs.cancel());  // and a click that was already on its way changes nothing
        QVERIFY(bench.runs.isRunning());
        QVERIFY(bench.waitForOutcome());
        QCOMPARE(*bench.outcome, Outcome::ReadyWithoutWake);
        QVERIFY(bench.lines().filter(QStringLiteral("Cancelled")).isEmpty());
    }

    void shutDownEndsARunEvenWhileTheClientIsOpening() {
        Bench bench;
        bench.script->launchDelayMs = 200;
        QVERIFY(bench.runs.connectTo(sampleProfile(QStringLiteral("PC"), true, true)));
        QTRY_COMPARE(bench.runs.state().phase, RunPhase::Opening);
        QCOMPARE(bench.script->awakeHeld, 1);
        bench.runs.shutDown();
        QVERIFY(!bench.runs.isRunning());
        QCOMPARE(bench.script->awakeHeld, 0);
    }

    void cancelStopsTheActiveStep() {
        Bench bench;
        bench.script->statuses = {ProbeStatus::TimedOut};
        QVERIFY(bench.runs.connectTo(sampleProfile(QStringLiteral("PC"), true, true)));
        QTRY_COMPARE(stateOf(bench.runs, StepId::Waiting), StepState::Active);
        QVERIFY(bench.runs.cancel());
        QCOMPARE(bench.outcome, std::optional<Outcome>(Outcome::Cancelled));
        QCOMPARE(stateOf(bench.runs, StepId::Waiting), StepState::Cancelled);
        QCOMPARE(bench.runs.state().headline, QStringLiteral("Cancelled"));
        QVERIFY(!bench.runs.cancel());  // nothing left to stop
    }

    void oneThingAtATime() {
        Bench bench;
        bench.script->probeDelayMs = 50;
        const Profile profile = sampleProfile(QStringLiteral("PC"), true, true);
        QVERIFY(bench.runs.checkOnly(profile));
        QVERIFY(!bench.runs.connectTo(profile));
        QVERIFY(!bench.runs.checkOnly(profile));
        QVERIFY(!bench.runs.wakeOnly(profile));
        QVERIFY(!bench.runs.openClient(profile));
        QVERIFY(!bench.runs.checkAll({profile}));
        bench.runs.startCountdown(QStringLiteral("PC"), 10);
        QVERIFY(!bench.runs.isCountingDown());
        const RunActions can = bench.runs.actionsFor(&profile);
        QVERIFY(!can.connect && !can.checkAll && !can.changeComputers);
        QVERIFY(!can.cancel);  // a single step cannot be cancelled
        QVERIFY(bench.waitForStep());
        QCOMPARE(bench.script->probesCreated, 1);
    }

    void singleStepsHaveOneStepEach() {
        const Profile profile = sampleProfile(QStringLiteral("PC"), true, true);
        {
            Bench bench;
            bench.script->statuses = {ProbeStatus::Refused};
            QVERIFY(bench.runs.checkOnly(profile));
            QCOMPARE(stateOf(bench.runs, StepId::Ready), StepState::Active);
            QVERIFY(bench.waitForStep());
            QCOMPARE(idsOf(bench.runs.state()), (std::vector<StepId>{StepId::Ready}));
            QCOMPARE(stateOf(bench.runs, StepId::Ready), StepState::Failed);
            QCOMPARE(bench.runs.state().headline, QStringLiteral("Not ready: refused"));
        }
        {
            Bench bench;
            QVERIFY(bench.runs.wakeOnly(profile));
            QVERIFY(bench.waitForStep());
            QCOMPARE(idsOf(bench.runs.state()), (std::vector<StepId>{StepId::Wake}));
            QCOMPARE(stateOf(bench.runs, StepId::Wake), StepState::Done);
            QCOMPARE(bench.runs.state().headline, QStringLiteral("Wake request sent, not checked yet"));
            QCOMPARE(bench.runs.state().wakeSends, 1);
        }
        {
            Bench bench;
            QVERIFY(bench.runs.openClient(profile));
            QVERIFY(bench.waitForStep());
            QCOMPARE(idsOf(bench.runs.state()), (std::vector<StepId>{StepId::Open}));
            QCOMPARE(bench.runs.state().headline, QStringLiteral("Client opened"));
        }
    }

    void laterResultsUpdateTheCheckAllBadge() {
        Bench bench;
        Profile profile = sampleProfile(QStringLiteral("PC"), true, false);
        profile.overallTimeoutMs = 60;
        const Profile other = sampleProfile(QStringLiteral("Other"), true, false);
        QVERIFY(bench.checkAll({profile, other}));
        QCOMPARE(badgeText(bench.runs, QStringLiteral("pc")), QStringLiteral("ready"));
        QCOMPARE(bench.runs.state().headline, QStringLiteral("2 of 2 computers ready"));
        QSignalSpy badges(&bench.runs, &RunController::badgeChanged);

        // A check that finds it asleep.
        bench.script->statuses = {ProbeStatus::TimedOut};
        bench.stepsFinished = 0;
        QVERIFY(bench.runs.checkOnly(profile));
        QVERIFY(bench.waitForStep());
        QCOMPARE(badgeText(bench.runs, QStringLiteral("PC")), QStringLiteral("not ready"));
        QCOMPARE(badges.count(), 1);

        // A run that finds it ready.
        bench.script->statuses = {ProbeStatus::Ready};
        QVERIFY(bench.runs.connectTo(profile));
        QVERIFY(bench.waitForOutcome());
        QCOMPARE(badgeText(bench.runs, QStringLiteral("PC")), QStringLiteral("ready"));

        // A run that times out.
        bench.script->statuses = {ProbeStatus::TimedOut};
        bench.outcome.reset();
        QVERIFY(bench.runs.connectTo(profile));
        QVERIFY(bench.waitForOutcome());
        QCOMPARE(*bench.outcome, Outcome::TimedOut);
        QCOMPARE(badgeText(bench.runs, QStringLiteral("PC")), QStringLiteral("not ready"));

        QCOMPARE(badgeText(bench.runs, QStringLiteral("Other")), QStringLiteral("ready"));  // nothing new about it
        bench.runs.computerChanged(QStringLiteral("PC"), QStringLiteral("PC"));
        bench.runs.computerRemoved(QStringLiteral("Other"));
        QVERIFY(!bench.runs.badge(QStringLiteral("PC")) && !bench.runs.badge(QStringLiteral("Other")));
    }

    void onlyCheckAllHandsOutBadges() {
        Bench bench;
        QVERIFY(bench.runs.checkOnly(sampleProfile(QStringLiteral("PC"), true, false)));
        QVERIFY(bench.waitForStep());
        QVERIFY(!bench.runs.badge(QStringLiteral("PC")));
    }

    void checkAllWithoutComputersFinishesAtOnce() {
        Bench bench;
        QVERIFY(bench.checkAll({}));
        QCOMPARE(bench.runs.state().serviceStatus, QStringLiteral("checked all: 0 of 0 ready"));
        QVERIFY(!bench.runs.isRunning());
    }

    void theCountdownChecksNothingAndHandsOverItsLine() {
        Bench bench;
        QSignalSpy ended(&bench.runs, &RunController::countdownEnded);
        const Profile profile = sampleProfile(QStringLiteral("PC"), true, false);
        connect(&bench.runs, &RunController::countdownEnded, &bench.runs,
                [&](const QString&, const TimelineEvent& line) { bench.runs.connectTo(profile, RunOptions{line}); });
        bench.runs.startCountdown(QStringLiteral("PC"), 60);
        QCOMPARE(bench.runs.state().phase, RunPhase::CountingDown);
        QCOMPARE(bench.runs.state().countdownText, QStringLiteral("Connecting to PC in 1 s…"));
        QCOMPARE(bench.runs.state().headline, bench.runs.state().countdownText);
        QVERIFY(bench.runs.actionsFor(&profile).cancel && bench.runs.actionsFor(&profile).connect);
        QCOMPARE(bench.script->probesCreated, 0);
        QVERIFY(bench.waitForOutcome());
        QCOMPARE(ended.count(), 1);
        QVERIFY(bench.runs.state().countdownText.isEmpty());
        QCOMPARE(bench.lines().filter(QStringLiteral("Connect on launch: PC in 1 second")).size(), 1);
        QVERIFY(bench.lines().constFirst().startsWith(QStringLiteral("Connect on launch")));
    }

    void aCancelledCountdownNeverEnds() {
        Bench bench;
        QSignalSpy ended(&bench.runs, &RunController::countdownEnded);
        bench.runs.startCountdown(QStringLiteral("PC"), 40);
        QVERIFY(bench.runs.cancel());
        QCOMPARE(bench.runs.state().phase, RunPhase::Idle);
        QTest::qWait(100);
        QCOMPARE(ended.count(), 0);
        QVERIFY(!bench.runs.cancelCountdown());
        QCOMPARE(bench.lines().constLast(), QStringLiteral("Connect on launch cancelled"));
        // Another action during a countdown ends it and says so first.
        bench.runs.startCountdown(QStringLiteral("PC"), 40);
        QVERIFY(bench.runs.checkOnly(sampleProfile(QStringLiteral("PC"), true, false)));
        QCOMPARE(bench.lines().constFirst(), QStringLiteral("Connect on launch cancelled"));
        QVERIFY(bench.waitForStep());
    }

    void theClientItOpenedAsksToQuit() {
        Bench bench;
        const Profile profile = sampleProfile(QStringLiteral("PC"), true, true);
        QSignalSpy quit(&bench.runs, &RunController::quitRequested);
        // At once: test_play covers the check after playing and very short sessions.
        bench.runs.setConfirmSleepAfterPlaying(false);
        PlaySettings settings;
        settings.shortSessionMs = 0;
        bench.runs.setPlaySettings(settings);
        bench.script->launchPid = startSleeper(30);
        const qint64 pid = bench.script->launchPid;
        QVERIFY(pid > 0);
        QVERIFY(bench.runs.connectTo(profile));
        QVERIFY(bench.waitForOutcome());
        QCOMPARE(bench.runs.watchedClientPid(), pid);
        QCOMPARE(bench.runs.state().watchedClient, QStringLiteral("fake client"));
        bench.runs.clear();  // another computer is shown: still watched
        QCOMPARE(bench.runs.state().watchedClient, QStringLiteral("fake client"));
        ::kill(static_cast<pid_t>(pid), SIGTERM);
        QTRY_COMPARE(quit.count(), 1);
        QVERIFY(bench.runs.state().watchedClient.isEmpty());
    }

    void aRefusedRequestLeavesThePreviousClientWatched() {
        QTemporaryDir dir;
        auto script = std::make_shared<Script>();
        auto factoriesFor = [script](const Profile& profile) {
            auto factories = fakeFactories(script)(profile);
            if (profile.name == QLatin1String("Imported")) {
                factories.unapproved = [](ProgramNeed) {
                    return std::vector<ProgramUse>{{ProgramUse::Role::Client, QStringLiteral("/bin/echo"), {}}};
                };
            }
            return factories;
        };
        RunController runs(factoriesFor, TimingHistory(dir.filePath(QStringLiteral("history.json"))));
        script->launchPid = startSleeper(30);
        QVERIFY(script->launchPid > 0);
        const auto clean = qScopeGuard([&] { ::kill(static_cast<pid_t>(script->launchPid), SIGTERM); });
        QVERIFY(runs.openClient(sampleProfile(QStringLiteral("PC"), true, true)));
        QTRY_COMPARE(runs.watchedClientPid(), script->launchPid);
        QVERIFY(!runs.connectTo(sampleProfile(QStringLiteral("Imported"), true, true)));
        QVERIFY(runs.approvalRequest());
        QCOMPARE(runs.watchedClientPid(), script->launchPid);
        QCOMPARE(runs.state().watchedClient, QStringLiteral("fake client"));
    }

    void withoutTheOptionNothingIsWatched() {
        Bench bench;
        bench.runs.setQuitWhenClientCloses(false);
        QSignalSpy quit(&bench.runs, &RunController::quitRequested);
        const qint64 pid = startSleeper(30);
        QVERIFY(pid > 0);
        bench.script->launchPid = pid;
        QVERIFY(bench.runs.openClient(sampleProfile(QStringLiteral("PC"), true, true)));
        QVERIFY(bench.waitForStep());
        QVERIFY(!bench.runs.isWatchingClient());
        QCOMPARE(bench.runs.ownedClientPid(), pid);  // but it is still WakeDeck's own
        ::kill(static_cast<pid_t>(pid), SIGTERM);
        QTRY_COMPARE(bench.runs.ownedClientPid(), qint64(0));
        QCOMPARE(quit.count(), 0);
    }

    void notifiesAndDrawsTheDockProgress() {
        Bench bench;
        const auto log = std::make_shared<SystemLog>();
        bench.runs.setNotifier(std::make_unique<FakeNotifier>(log));
        bench.runs.setDockProgress(std::make_unique<FakeDockProgress>(log));
        bench.runs.setAppActivePredicate([log] { return log->active; });
        QSignalSpy attention(&bench.runs, &RunController::attentionRequested);
        bench.script->statuses = {ProbeStatus::TimedOut, ProbeStatus::TimedOut, ProbeStatus::Ready};
        const Profile profile = sampleProfile(QStringLiteral("PC"), true, false);
        QVERIFY(bench.runs.connectTo(profile));
        QVERIFY(bench.waitForOutcome());
        QCOMPARE(log->notifications.size(), std::size_t(1));
        QCOMPARE(log->notifications.front().first, QStringLiteral("PC is ready"));
        QCOMPARE(attention.count(), 1);
        QVERIFY(log->dock.size() >= 2);
        QCOMPARE(log->dock.back(), kDockCleared);
        QCOMPARE(countOf(log->dock, kDockCleared), 1);

        log->active = true;
        bench.outcome.reset();
        QVERIFY(bench.runs.connectTo(profile));
        QVERIFY(bench.waitForOutcome());
        QCOMPARE(log->notifications.size(), std::size_t(1));
    }

    void keepWaitingAddsAMinute() {
        Bench bench;
        QVERIFY(!bench.runs.keepWaiting());
        bench.script->statuses = {ProbeStatus::TimedOut};
        const Profile profile = sampleProfile(QStringLiteral("PC"), false, false);
        QVERIFY(bench.runs.connectTo(profile));
        QTRY_COMPARE(bench.runs.state().phase, RunPhase::Waiting);
        QCOMPARE(bench.runs.state().headline, QStringLiteral("Waiting for an answer…"));  // no wake was sent
        QVERIFY(bench.runs.state().progress->text.endsWith(QStringLiteral("of up to 0:02")));
        QVERIFY(bench.runs.keepWaiting());
        QVERIFY(bench.runs.state().progress->text.endsWith(QStringLiteral("of up to 1:02")));
        QVERIFY(bench.runs.cancel());
    }

    void destroyingItMidRunLetsGoOfEverything() {
        const auto script = std::make_shared<Script>();
        script->statuses = {ProbeStatus::TimedOut};
        const auto log = std::make_shared<SystemLog>();
        QTemporaryDir dir;
        auto runs = std::make_unique<RunController>(fakeFactories(script), TimingHistory(dir.filePath(QStringLiteral("history.json"))));
        runs->setDockProgress(std::make_unique<FakeDockProgress>(log));
        QVERIFY(runs->connectTo(sampleProfile(QStringLiteral("PC"), true, false)));
        QTRY_VERIFY(!log->dock.empty());
        QCOMPARE(script->awakeHeld, 1);
        runs.reset();
        QCOMPARE(script->awakeHeld, 0);
        QCOMPARE(log->dock.back(), kDockCleared);
    }
};

QTEST_GUILESS_MAIN(RunControllerTest)
#include "test_run_controller.moc"
