// Qt Test suite for the wake routes beyond the plain packet: a command run
// without a shell, and two routes side by side. The commands are small scripts
// in a temporary folder; nothing is sent anywhere.
#include <QtTest>

#include <QElapsedTimer>
#include <QFile>
#include <QProcess>
#include <QTemporaryDir>
#include <QTimer>
#include <algorithm>
#include <csignal>
#include <memory>
#include <vector>

#include "engine/CommandWaker.h"
#include "engine/MultiRouteWaker.h"

using namespace wakedeck;

namespace {

class FakeWaker final : public Waker {
public:
    // delayMs < 0: reports from inside start(), which a waker should not do; times: how often it reports.
    FakeWaker(bool ok, QString summary, int delayMs = 0, int times = 1)
        : ok_(ok), summary_(std::move(summary)), delayMs_(delayMs), times_(times) {}
    void start() override {
        ++starts;
        const auto report = [this] {
            for (int i = 0; i < times_; ++i) emit finished(ok_, summary_);
        };
        if (delayMs_ < 0) {
            report();
        } else {
            QTimer::singleShot(delayMs_, this, report);
        }
    }
    int starts = 0;

private:
    bool ok_;
    QString summary_;
    int delayMs_;
    int times_;
};

// Keep a route pending until the test has observed the other route's state.
class HeldRoute final : public Waker {
public:
    void start() override { ++starts; }
    void complete(bool ok, const QString& summary) { emit finished(ok, summary); }
    int starts = 0;
};

struct Result {
    int count = 0;
    bool ok = false;
    QString summary;
};

void watch(Waker& waker, Result& result) {
    QObject::connect(&waker, &Waker::finished, [&result](bool ok, const QString& summary) {
        ++result.count;
        result.ok = ok;
        result.summary = summary;
    });
}

// Also waits a little longer, to notice a second report.
Result run(Waker& waker, int timeoutMs = 5000) {
    Result result;
    watch(waker, result);
    waker.start();
    const bool synchronous = result.count > 0;
    if (!QTest::qWaitFor([&result] { return result.count > 0; }, timeoutMs)) return result;
    QTest::qWait(60);
    if (synchronous) result.count = -1;  // never allowed
    return result;
}

bool alive(qint64 pid) {
    return pid > 1 && ::kill(static_cast<pid_t>(pid), 0) == 0;
}

}  // namespace

class WakeRoutesTest : public QObject {
    Q_OBJECT

private:
    std::unique_ptr<QTemporaryDir> dir_;

    QString file(const QString& name) const { return dir_->filePath(name); }

    QString script(const QByteArray& body, const QString& name = QStringLiteral("wake.sh")) const {
        QFile out(file(name));
        if (!out.open(QIODevice::WriteOnly)) return {};
        out.write("#!/bin/sh\n" + body + "\n");
        out.close();
        out.setPermissions(QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
        return out.fileName();
    }

    QByteArray content(const QString& name) const {
        QFile in(file(name));
        return in.open(QIODevice::ReadOnly) ? in.readAll() : QByteArray();
    }

    // The process id a script wrote into a file; 0 until it is there.
    qint64 pidFrom(const QString& name) const { return content(name).trimmed().toLongLong(); }

    static WakeCommand command(const QString& program, const QStringList& arguments = {}, int timeoutMs = 5000,
                               int graceMs = 200) {
        WakeCommand out;
        out.program = program;
        out.arguments = arguments;
        out.timeoutMs = timeoutMs;
        out.graceMs = graceMs;
        return out;
    }

private slots:
    void init() {
        dir_ = std::make_unique<QTemporaryDir>();
        QVERIFY(dir_->isValid());
    }

    void defaults() {
        QCOMPARE(WakeCommand().timeoutMs, 20000);
    }

    void commandThatEndsWellIsNotCalledAwake() {
        CommandWaker waker(command(script("echo sent; exit 0")));
        const Result result = run(waker);
        QCOMPARE(result.count, 1);
        QVERIFY(result.ok);
        QVERIFY2(result.summary.startsWith(QStringLiteral("wake command finished (wake.sh)")), qPrintable(result.summary));
        QVERIFY(result.summary.contains(QStringLiteral("does not mean the PC is awake")));
    }

    void commandThatFailsShowsItsCodeAndLastLines() {
        CommandWaker waker(command(script("echo one; echo two; echo three >&2; echo four; exit 7")));
        const Result result = run(waker);
        QCOMPARE(result.count, 1);
        QVERIFY(!result.ok);
        QCOMPARE(result.summary,
                 QStringLiteral("the wake command failed (wake.sh, exit code 7). It said: two / three / four"));
    }

    void commandThatFailsSilently() {
        CommandWaker waker(command(script("exit 255")));
        QCOMPARE(run(waker).summary, QStringLiteral("the wake command failed (wake.sh, exit code 255)"));
    }

    void commandThatCrashes() {
        CommandWaker waker(command(script("kill -SEGV $$")));
        const Result result = run(waker);
        QVERIFY(!result.ok);
        QVERIFY2(result.summary.contains(QStringLiteral("stopped unexpectedly")), qPrintable(result.summary));
    }

    void argumentsReachTheProgramWithoutAShell() {
        const QString marker = file(QStringLiteral("marker"));
        const QStringList arguments{QStringLiteral("two words"), QStringLiteral("$(touch %1)").arg(marker),
                                    QStringLiteral("; touch %1").arg(marker), QStringLiteral("*"), QString(),
                                    QStringLiteral("`id`"), QStringLiteral("$HOME")};
        const QString out = file(QStringLiteral("args"));
        CommandWaker waker(command(script("out=\"$1\"; shift; for a in \"$@\"; do printf '[%s]\\n' \"$a\"; done > \"$out\""),
                                   QStringList{out} + arguments));
        QVERIFY(run(waker).ok);
        QByteArray expected;
        for (const QString& argument : arguments) expected += "[" + argument.toUtf8() + "]\n";
        QCOMPARE(content(QStringLiteral("args")), expected);
        QVERIFY(!QFile::exists(marker));
    }

    void commandGetsNoInputAndNoTerminalAndTheExtendedPath() {
        CommandWaker waker(command(script("if read line; then echo input; exit 1; fi\n"
                                          "if (: < /dev/tty) 2>/dev/null; then echo terminal; exit 2; fi\n"
                                          "echo \"$PATH\"; exit 3")));
        const Result result = run(waker);
        QVERIFY2(result.summary.contains(QStringLiteral("exit code 3")), qPrintable(result.summary));
        QCOMPARE(extendedPath(QStringLiteral("/usr/bin:/bin")),
                 QStringLiteral("/usr/bin:/bin:/opt/homebrew/bin:/usr/local/bin"));
        QCOMPARE(extendedPath(QStringLiteral("/opt/homebrew/bin:/bin")),
                 QStringLiteral("/opt/homebrew/bin:/bin:/usr/local/bin"));
        QVERIFY(extendedPath(QString()).startsWith(QStringLiteral("/usr/bin:/bin:")));

        CommandWaker second(command(script("case \":$PATH:\" in *:/opt/homebrew/bin:*) ;; *) exit 1;; esac\n"
                                           "case \":$PATH:\" in *:/usr/local/bin:*) exit 0;; esac; exit 2")));
        QVERIFY(run(second).ok);
    }

    void programsThatCannotRun_data() {
        QTest::addColumn<QString>("program");
        QTest::addColumn<QString>("needle");
        QTest::newRow("empty") << QString() << QStringLiteral("no wake command is set");
        QTest::newRow("relative") << QStringLiteral("ssh") << QStringLiteral("full path");
        QTest::newRow("missing") << QStringLiteral("DIR/missing") << QStringLiteral("was not found: missing");
        QTest::newRow("folder") << QStringLiteral("DIR") << QStringLiteral("not a program");
        QTest::newRow("not executable") << QStringLiteral("DIR/plain.txt") << QStringLiteral("not a program");
        QTest::newRow("bad interpreter") << QStringLiteral("DIR/bad") << QStringLiteral("could not be started: bad");
    }

    void programsThatCannotRun() {
        QFETCH(QString, program);
        QFETCH(QString, needle);
        QFile plain(file(QStringLiteral("plain.txt")));
        QVERIFY(plain.open(QIODevice::WriteOnly));
        plain.close();
        QFile bad(file(QStringLiteral("bad")));
        QVERIFY(bad.open(QIODevice::WriteOnly));
        bad.write("#!/nonexistent/interpreter\n");
        bad.close();
        bad.setPermissions(QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);

        CommandWaker waker(command(program.replace(QStringLiteral("DIR"), dir_->path())));
        const Result result = run(waker);
        QCOMPARE(result.count, 1);
        QVERIFY(!result.ok);
        QVERIFY2(result.summary.contains(needle), qPrintable(result.summary));
    }

    void timeLimitEndsTheWholeGroupAndNothingElse() {
        QProcess bystander;
        bystander.start(QStringLiteral("/bin/sleep"), {QStringLiteral("30")});
        QVERIFY(bystander.waitForStarted());

        CommandWaker waker(command(script("sleep 30 & echo $! > \"$1\"; echo waiting; wait"),
                                   {file(QStringLiteral("child"))}, 400));
        const Result result = run(waker);
        QCOMPARE(result.count, 1);
        QVERIFY(!result.ok);
        QCOMPARE(result.summary,
                 QStringLiteral("the wake command did not finish within 400 ms and was stopped (wake.sh). It said: waiting"));
        const qint64 child = pidFrom(QStringLiteral("child"));
        QVERIFY(child > 1);
        QTRY_VERIFY(!alive(child));
        QVERIFY(alive(bystander.processId()));
        bystander.kill();
        bystander.waitForFinished();
    }

    void timeLimitIsHardForAProgramThatIgnoresThePoliteRequest() {
        CommandWaker waker(command(script("trap '' TERM; echo $$ > \"$1\"; while :; do sleep 0.05; done"),
                                   {file(QStringLiteral("pid"))}, 400, 200));
        QElapsedTimer clock;
        clock.start();
        const Result result = run(waker);
        QVERIFY(!result.ok);
        QVERIFY2(result.summary.contains(QStringLiteral("was stopped")), qPrintable(result.summary));
        QVERIFY(clock.elapsed() >= 600);
        QTRY_VERIFY(!alive(pidFrom(QStringLiteral("pid"))));
    }

    void aProgramMayCleanUpWhenAskedToEnd() {
        CommandWaker waker(command(script("trap 'echo done > \"$1\"; exit 0' TERM; while :; do sleep 0.05; done"),
                                   {file(QStringLiteral("cleaned"))}, 400, 3000));
        const Result result = run(waker);
        QVERIFY(!result.ok);  // it did not finish in time, whatever its exit code says
        QCOMPARE(content(QStringLiteral("cleaned")).trimmed(), QByteArray("done"));
    }

    void aChildThatOutlivesItsParentIsEndedToo() {
        // The program itself goes at the first request, its child ignores it.
        CommandWaker waker(command(script("(trap '' TERM; while :; do sleep 0.05; done) & echo $! > \"$1\"; wait"),
                                   {file(QStringLiteral("child"))}, 400, 200));
        QVERIFY(!run(waker).ok);
        QTRY_VERIFY(!alive(pidFrom(QStringLiteral("child"))));
    }

    void aFinishedCommandMayLeaveSomethingRunning() {
        qint64 child = 0;
        {
            CommandWaker waker(command(script("sleep 30 >/dev/null 2>&1 & echo $! > \"$1\"; exit 0"),
                                       {file(QStringLiteral("child"))}));
            QVERIFY(run(waker).ok);
            child = pidFrom(QStringLiteral("child"));
        }
        QVERIFY(alive(child));
        ::kill(static_cast<pid_t>(child), SIGKILL);
    }

    void destructionEndsTheGroup() {
        auto waker = std::make_unique<CommandWaker>(
            command(script("sleep 30 & echo $! > \"$2\"; echo $$ > \"$1\"; wait"),
                    {file(QStringLiteral("pid")), file(QStringLiteral("child"))}, 20000));
        Result result;
        watch(*waker, result);
        waker->start();
        QTRY_VERIFY(pidFrom(QStringLiteral("pid")) > 1);
        const qint64 pid = pidFrom(QStringLiteral("pid"));
        const qint64 child = pidFrom(QStringLiteral("child"));
        QVERIFY(alive(pid) && alive(child));
        QElapsedTimer clock;
        clock.start();
        waker.reset();
        QVERIFY(clock.elapsed() < 1500);
        QVERIFY(!alive(pid));
        QTRY_VERIFY(!alive(child));
        QCOMPARE(result.count, 0);
    }

    void destructionIsHardWhenItMustBe() {
        auto waker = std::make_unique<CommandWaker>(
            command(script("trap '' TERM; echo $$ > \"$1\"; while :; do sleep 0.05; done"), {file(QStringLiteral("pid"))}, 20000));
        waker->start();
        QTRY_VERIFY(pidFrom(QStringLiteral("pid")) > 1);
        const qint64 pid = pidFrom(QStringLiteral("pid"));
        waker.reset();
        QVERIFY(!alive(pid));
    }

    void destructionRightAfterStart() {
        const QString marker = file(QStringLiteral("late"));
        {
            CommandWaker waker(command(script("sleep 0.4; echo late > \"$1\""), {marker}, 20000));
            waker.start();
        }
        { CommandWaker neverStarted(command(script("exit 0"))); }
        QTest::qWait(700);
        QVERIFY(!QFile::exists(marker));
    }

    void startingTwiceRunsOnce() {
        CommandWaker waker(command(script("echo run >> \"$1\""), {file(QStringLiteral("runs"))}));
        waker.start();
        QCOMPARE(run(waker).count, 1);
        QCOMPARE(content(QStringLiteral("runs")), QByteArray("run\n"));
    }

    void aFloodOfOutputKeepsTheEnd() {
        CommandWaker waker(command(script("i=0; while [ $i -lt 20000 ]; do echo line $i; i=$((i+1)); done; exit 1")));
        const Result result = run(waker, 20000);
        QVERIFY2(result.summary.endsWith(QStringLiteral("line 19997 / line 19998 / line 19999")), qPrintable(result.summary));
    }

    void outputIsMadeSafe() {
        QCOMPARE(outputTail("\x1b[31mred\x1b[0m\a\r\n\x1b]0;title\x07plain\tx\n\n"), QStringLiteral("red / plain x"));
        QCOMPARE(outputTail(QStringLiteral("abc\u202Edef\u200B").toUtf8()), QStringLiteral("abcdef"));
        QCOMPARE(outputTail(QByteArray("a\0b", 3)), QStringLiteral("ab"));
        QCOMPARE(outputTail(""), QString());
        QCOMPARE(outputTail("\n \n"), QString());
        QCOMPARE(outputTail("1\n2\n3\n4", 2), QStringLiteral("3 / 4"));
        const QString cut = outputTail(QByteArray(1000, 'x') + "end", 3, 50);
        QCOMPARE(cut.size(), 50);
        QVERIFY(cut.startsWith(QChar(0x2026)) && cut.endsWith(QStringLiteral("end")));
        // Never half a character at the cut.
        const QString emoji = outputTail(QString::fromUcs4(U"\U0001F600").repeated(40).toUtf8(), 1, 20);
        QVERIFY(!emoji.at(1).isLowSurrogate());
    }

    void bothRoutesRunSideBySideAndAreNamed() {
        auto* primary = new HeldRoute;
        auto* backup = new HeldRoute;
        MultiRouteWaker waker(primary, backup);
        QCOMPARE(primary->parent(), &waker);
        QCOMPARE(backup->parent(), &waker);
        Result result;
        watch(waker, result);
        waker.start();
        // Both must have started before either is allowed to finish.
        QCOMPARE(primary->starts, 1);
        QCOMPARE(backup->starts, 1);
        QCOMPARE(result.count, 0);
        backup->complete(false, QStringLiteral("no answer"));
        primary->complete(true, QStringLiteral("10 packets"));
        QTRY_COMPARE(result.count, 1);
        QVERIFY(result.ok);
        QCOMPARE(result.summary, QStringLiteral("main route: 10 packets; backup route failed: no answer"));
        QCOMPARE(waker.results().size(), std::size_t(2));
        QVERIFY(waker.results()[0].ok && !waker.results()[1].ok && waker.results()[1].finished);
    }

    void eitherRouteIsEnough_data() {
        QTest::addColumn<bool>("first");
        QTest::addColumn<bool>("second");
        QTest::newRow("both") << true << true;
        QTest::newRow("first") << true << false;
        QTest::newRow("second") << false << true;
        QTest::newRow("none") << false << false;
    }

    void eitherRouteIsEnough() {
        QFETCH(bool, first);
        QFETCH(bool, second);
        MultiRouteWaker waker(new FakeWaker(first, QStringLiteral("a"), 0), QStringLiteral("this network"),
                              new FakeWaker(second, QStringLiteral("b"), 30), QStringLiteral("home device"));
        const Result result = run(waker);
        QCOMPARE(result.count, 1);
        QCOMPARE(result.ok, first || second);
        QCOMPARE(result.summary, QStringLiteral("this network%1: a; home device%2: b")
                                     .arg(first ? QString() : QStringLiteral(" failed"),
                                          second ? QString() : QStringLiteral(" failed")));
    }

    void waitsForTheSlowerRoute() {
        auto* backup = new HeldRoute;
        MultiRouteWaker waker(new FakeWaker(true, QStringLiteral("a")), backup);
        Result result;
        watch(waker, result);
        waker.start();
        QTRY_VERIFY(waker.results()[0].finished);
        QCOMPARE(result.count, 0);
        backup->complete(true, QStringLiteral("b"));
        QTRY_COMPARE(result.count, 1);
        QVERIFY(waker.results()[1].finished);
    }

    void oneRouteAloneAndNone() {
        MultiRouteWaker alone(new FakeWaker(false, QStringLiteral("just this")));
        const Result result = run(alone);
        QVERIFY(!result.ok);
        QCOMPARE(result.summary, QStringLiteral("just this"));
        MultiRouteWaker none(nullptr);
        const Result nothing = run(none);
        QCOMPARE(nothing.count, 1);
        QVERIFY(!nothing.ok);
    }

    void routesThatMisbehave() {
        // Reporting from inside start(), and reporting twice.
        MultiRouteWaker waker(new FakeWaker(true, QStringLiteral("a"), -1), new FakeWaker(false, QStringLiteral("b"), 0, 3));
        const Result result = run(waker);
        QCOMPARE(result.count, 1);
        QVERIFY(result.ok);
    }

    void countsTellPacketsFromCommands() {
        CommandWaker good(command(script("exit 0")));
        run(good);
        QVERIFY(good.result() && good.result()->anySent() && good.result()->allSent());
        QCOMPARE(good.result()->commands, 1);
        QCOMPARE(good.result()->sent, 0);
        QCOMPARE(wakeConfirms(*good.result()), QStringLiteral("the wake command finished, not that the PC is awake"));

        MultiRouteWaker mixed(new FakeWaker(true, QStringLiteral("a")), new CommandWaker(command(script("exit 3"))));
        run(mixed);
        QVERIFY(mixed.result() && mixed.result()->anySent() && !mixed.result()->allSent());
        QCOMPARE(mixed.result()->commandsTotal, 1);
        QCOMPARE(mixed.result()->errors.size(), 1);
        QCOMPARE(wakeConfirms(*mixed.result()), QStringLiteral("the packets left this computer, not that the PC received them"));

        MultiRouteWaker both(new FakeWaker(true, QStringLiteral("a")), new CommandWaker(command(script("exit 0"))));
        run(both);
        QVERIFY(both.result() && both.result()->allSent());
        QCOMPARE(wakeConfirms(*both.result()),
                 QStringLiteral("the packets left this computer and the wake command finished, not that the PC is awake"));
    }

    void aSlowSecondRouteIsAnnounced() {
        auto* backup = new HeldRoute;
        MultiRouteWaker waker(new FakeWaker(true, QStringLiteral("a")), backup);
        waker.setPatienceMs(20);
        QStringList told;
        QObject::connect(&waker, &Waker::underway, [&told](const QString& summary) { told << summary; });
        Result result;
        watch(waker, result);
        waker.start();
        QTRY_COMPARE(told, QStringList{QStringLiteral("main route: a; backup route: still at work")});
        QCOMPARE(result.count, 0);
        backup->complete(false, QStringLiteral("b"));
        QTRY_COMPARE(result.count, 1);
        QCOMPARE(result.summary, QStringLiteral("main route: a; backup route failed: b"));
        // A first route that failed says nothing yet: the other may still do it.
        MultiRouteWaker hopeful(new FakeWaker(false, QStringLiteral("a"), 0), new FakeWaker(true, QStringLiteral("b"), 100));
        hopeful.setPatienceMs(20);
        bool early = false;
        QObject::connect(&hopeful, &Waker::underway, [&early] { early = true; });
        QVERIFY(run(hopeful).ok);
        QVERIFY(!early);
    }

    void theRealWakerFollowsTheRoutes() {
        QObject parent;
        WakeTarget target;
        target.destination = "127.0.0.1";
        const WakeConfig packet{*MacAddress::parse("00:00:5E:00:53:2A"), target};
        Waker* plain = makeWaker(packet, &parent);
        QVERIFY(dynamic_cast<QtWaker*>(plain));
        QCOMPARE(plain->parent(), &parent);

        WakeConfig both = WakeConfig::command(script("echo \"$1\" > \"$2\""), {QStringLiteral("two words"), file(QStringLiteral("main"))}, 5);
        QVERIFY(dynamic_cast<CommandWaker*>(makeWaker(both, &parent)));
        both.backup = WakeRoute{};
        both.backup->method = WakeMethod::Command;
        both.backup->program = script("exit 7", QStringLiteral("backup.sh"));
        Waker* two = makeWaker(both, &parent);
        QVERIFY(dynamic_cast<MultiRouteWaker*>(two));
        const Result result = run(*two);
        QVERIFY(result.ok);
        QVERIFY2(result.summary.contains(QStringLiteral("backup route failed: the wake command failed")), qPrintable(result.summary));
        QCOMPARE(content(QStringLiteral("main")), QByteArray("two words\n"));
    }

    void onlyPacketsAndTheMainCommandGoOutAgain() {
        WakeConfig wake = WakeConfig::command(QStringLiteral("/usr/bin/true"), {}, 5, 15);
        wake.backup = WakeRoute{};
        QVERIFY(wake.forResend().backup.has_value());
        wake.backup->method = WakeMethod::Command;
        QVERIFY(!wake.forResend().backup.has_value());
        QCOMPARE(wake.forResend().program, QStringLiteral("/usr/bin/true"));
    }

    void destroyingBothRoutesWhileTheyRun() {
        Result result;
        {
            MultiRouteWaker waker(new CommandWaker(command(script("echo $$ > \"$1\"; sleep 30"), {file(QStringLiteral("pid"))})),
                                  new FakeWaker(true, QStringLiteral("b"), 10));
            watch(waker, result);
            waker.start();
            QTRY_VERIFY(pidFrom(QStringLiteral("pid")) > 1);
        }
        QTRY_VERIFY(!alive(pidFrom(QStringLiteral("pid"))));
        QCOMPARE(result.count, 0);
    }
};

QTEST_GUILESS_MAIN(WakeRoutesTest)
#include "test_wake_routes.moc"
