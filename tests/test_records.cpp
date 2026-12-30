// Qt Test suite for the run log and the update check. The log lives in a
// temporary folder; the update check talks to a server on 127.0.0.1 only and
// never to GitHub.
#include <QtTest>

#include <QDir>
#include <QFile>
#include <QHostAddress>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLockFile>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QTimeZone>
#include <memory>
#include <optional>
#include <vector>

#include "engine/RunLog.h"
#include "engine/UpdateChecker.h"

using namespace wakedeck;

namespace {

const QString kPc = QStringLiteral("Living Room PC");

QDateTime moment(int minutes) {
    return QDateTime(QDate(2026, 12, 1), QTime(10, 0, 0, 123), QTimeZone::UTC).addSecs(60 * minutes);
}

RunRecord makeRun(const QString& computer, int minutes, RunOutcome outcome = RunOutcome::ReadyAfterWake,
                  std::optional<qint64> readyMs = 23000, int wakeRequests = 1) {
    RunRecord run;
    run.computer = computer;
    run.startedAt = moment(minutes);
    run.outcome = outcome;
    run.readyMs = readyMs;
    run.wakeRequests = wakeRequests;
    return run;
}

QByteArray release(const QString& tag, bool draft = false, bool prerelease = false, QString page = QString()) {
    if (page.isNull()) page = QStringLiteral("https://github.com/MattB4906/wakedeck/releases/tag/%1").arg(tag);
    QJsonObject object;
    object[QStringLiteral("tag_name")] = tag;
    object[QStringLiteral("draft")] = draft;
    object[QStringLiteral("prerelease")] = prerelease;
    object[QStringLiteral("html_url")] = page;
    object[QStringLiteral("body")] = QStringLiteral("notes");
    return QJsonDocument(object).toJson();
}

// Answers every request on 127.0.0.1 with the same bytes and keeps the requests.
class FakeGitHub {
public:
    explicit FakeGitHub(QByteArray answer) : answer_(std::move(answer)) {
        server_.listen(QHostAddress::LocalHost, 0);
        QObject::connect(&server_, &QTcpServer::newConnection, [this] {
            while (QTcpSocket* socket = server_.nextPendingConnection()) {
                QObject::connect(socket, &QTcpSocket::readyRead, socket, [this, socket] {
                    if (!socket->peek(64 * 1024).contains("\r\n\r\n")) return;
                    requests.push_back(socket->readAll());
                    if (answer_.isEmpty()) return;  // silent
                    socket->write(answer_);
                    socket->disconnectFromHost();
                });
                QObject::connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
            }
        });
    }
    static QByteArray http(const QByteArray& body, const QByteArray& status = "200 OK", const QByteArray& extra = {}) {
        return "HTTP/1.1 " + status + "\r\nContent-Type: application/json\r\nContent-Length: " +
               QByteArray::number(body.size()) + "\r\n" + extra + "Connection: close\r\n\r\n" + body;
    }
    QUrl url() const { return QUrl(QStringLiteral("http://127.0.0.1:%1").arg(server_.serverPort())); }
    std::vector<QByteArray> requests;

private:
    QTcpServer server_;
    QByteArray answer_;
};

struct Answer {
    int count = 0;
    UpdateResult result;
};

Answer ask(const QUrl& url, const QString& version = QStringLiteral("2.0.0"), int limitMs = 3000) {
    Answer answer;
    UpdateChecker checker(version, url, limitMs);
    QObject::connect(&checker, &UpdateChecker::finished, [&answer](const UpdateResult& result) {
        ++answer.count;
        answer.result = result;
    });
    checker.start();
    if (answer.count > 0) answer.count = -100;  // never from inside start()
    [[maybe_unused]] const bool finished = QTest::qWaitFor([&answer] { return answer.count > 0; }, 6000);
    QTest::qWait(20);
    return answer;
}

}  // namespace

class RecordsTest : public QObject {
    Q_OBJECT

private:
    std::unique_ptr<QTemporaryDir> dir_;

    QString path() const { return dir_->filePath(QStringLiteral("runs.json")); }
    void put(const QByteArray& bytes) const {
        QFile file(path());
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write(bytes);
    }
    static QByteArray get(const QString& name) {
        QFile file(name);
        return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
    }

private slots:
    void init() {
        dir_ = std::make_unique<QTemporaryDir>();
        QVERIFY(dir_->isValid());
    }

    void pathsBesideTheStore() {
        QCOMPARE(RunLog::pathBeside(QStringLiteral("/a/profiles.json")), QStringLiteral("/a/runs.json"));
        QCOMPARE(RunLog::pathBeside(QStringLiteral("/a/other.json")), QStringLiteral("/a/other.runs.json"));
        QCOMPARE(RunLog(QStringLiteral("/a/runs.json")).unreadablePath(), QStringLiteral("/a/runs.unreadable.json"));
    }

    void everythingComesBack() {
        const RunLog log(dir_->filePath(QStringLiteral("new/folder/runs.json")));
        QVERIFY(log.runs().empty());
        RunRecord run = makeRun(QStringLiteral("  Living Room PC "), 0, RunOutcome::LaunchFailed, 23456, 2);
        run.app = QStringLiteral("Desktop");
        run.playMs = 4320000;
        run.afterPlay = AfterPlayResult::AsleepProbably;
        run.summary = QStringLiteral("Moonlight did not open.");
        QString error;
        QVERIFY2(log.record(run, &error), qPrintable(error));
        const std::vector<RunRecord> runs = log.runs();
        QCOMPARE(runs.size(), std::size_t(1));
        QCOMPARE(runs[0].computer, kPc);
        QCOMPARE(runs[0].startedAt, moment(0));
        QCOMPARE(runs[0].outcome, RunOutcome::LaunchFailed);
        QCOMPARE(runs[0].wakeRequests, 2);
        QCOMPARE(runs[0].readyMs, std::optional<qint64>(23456));
        QCOMPARE(runs[0].app, QStringLiteral("Desktop"));
        QCOMPARE(runs[0].playMs, std::optional<qint64>(4320000));
        QCOMPARE(runs[0].afterPlay, std::optional<AfterPlayResult>(AfterPlayResult::AsleepProbably));
        QCOMPARE(runs[0].summary, QStringLiteral("Moonlight did not open."));
        QVERIFY(!QFile::exists(log.path() + QStringLiteral(".lock")));

        QVERIFY(log.record(makeRun(kPc, 1, RunOutcome::Cancelled, std::nullopt, 0)));
        const RunRecord bare = log.runs().front();
        QVERIFY(!bare.readyMs && !bare.playMs && !bare.afterPlay && bare.app.isEmpty() && bare.summary.isEmpty());
        QVERIFY(!log.record(RunRecord(), &error));
        QVERIFY(!error.isEmpty());
    }

    void newestFirstAndAtMostFifty() {
        const RunLog log(path());
        for (int i = 0; i < 53; ++i) QVERIFY(log.record(makeRun(i % 2 ? kPc : QStringLiteral("Office PC"), i)));
        const std::vector<RunRecord> all = log.runs();
        QCOMPARE(all.size(), std::size_t(50));
        QCOMPARE(all.front().startedAt, moment(52));
        QCOMPARE(all.back().startedAt, moment(3));
        const std::vector<RunRecord> one = log.runs(QStringLiteral(" living room pc "));
        QCOMPARE(one.size(), std::size_t(25));
        QCOMPARE(one.front().startedAt, moment(51));
    }

    void aRunCanBeCompletedLater() {
        const RunLog log(path());
        QVERIFY(log.record(makeRun(kPc, 0)));
        QVERIFY(log.record(makeRun(QStringLiteral("Office PC"), 0)));
        RunRecord run = makeRun(kPc, 0);
        run.playMs = 60000;
        QVERIFY(log.record(run));
        QCOMPARE(log.runs().size(), std::size_t(2));
        QCOMPARE(log.runs(kPc).front().playMs, std::optional<qint64>(60000));
    }

    void renameAndRemove() {
        const RunLog log(path());
        QVERIFY(log.remove(kPc));
        QVERIFY(log.rename(kPc, QStringLiteral("x")));
        QVERIFY(!QFile::exists(path()));  // nothing to do: no file appears
        QVERIFY(log.record(makeRun(kPc, 0)));
        QVERIFY(log.record(makeRun(QStringLiteral("Office PC"), 1)));
        QVERIFY(log.record(makeRun(QStringLiteral("Attic PC"), 2)));
        QVERIFY(log.rename(QStringLiteral("living room pc"), QStringLiteral("Office PC")));  // replaces its runs
        QCOMPARE(log.runs().size(), std::size_t(2));
        QCOMPARE(log.runs(QStringLiteral("Office PC")).front().startedAt, moment(0));
        QVERIFY(log.runs(kPc).empty());
        QVERIFY(log.rename(QStringLiteral("Office PC"), QStringLiteral("OFFICE pc")));  // only the spelling
        QCOMPARE(log.runs(QStringLiteral("office pc")).front().computer, QStringLiteral("OFFICE pc"));
        QVERIFY(log.remove(QStringLiteral("office PC")));
        QCOMPARE(log.runs().size(), std::size_t(1));
        QCOMPARE(log.runs().front().computer, QStringLiteral("Attic PC"));
    }

    void damagedFilesAreMovedAside_data() {
        QTest::addColumn<QByteArray>("bytes");
        QTest::newRow("empty") << QByteArray();
        QTest::newRow("binary") << QByteArray("\x00\xff\x13garbage", 10);
        QTest::newRow("cut off") << QByteArray("{\"schemaVersion\": 1, \"runs\": [{\"computer\": \"A");
        QTest::newRow("a list") << QByteArray("[1, 2]");
        QTest::newRow("runs is no list") << QByteArray("{\"schemaVersion\": 1, \"runs\": {\"a\": 1}}");
        QTest::newRow("too large") << QByteArray(2 * 1024 * 1024, ' ');
        QTest::newRow("later version") << QByteArray("{\"schemaVersion\": 2, \"runs\": []}");
    }

    void damagedFilesAreMovedAside() {
        QFETCH(QByteArray, bytes);
        put(bytes);
        const RunLog log(path());
        QVERIFY(log.runs().empty());
        QCOMPARE(get(path()), bytes);  // reading changes nothing
        QVERIFY(log.remove(kPc));
        QCOMPARE(get(path()), bytes);
        QVERIFY(log.record(makeRun(kPc, 0)));
        QCOMPARE(log.runs().size(), std::size_t(1));
        QCOMPARE(get(log.unreadablePath()), bytes);
    }

    void oddEntriesAreSkippedOrRepaired() {
        put(R"({"schemaVersion": 1, "extra": true, "runs": [
            7, null, {}, {"computer": "A"}, {"computer": "", "startedAt": "2026-12-01T10:00:00.000Z"},
            {"computer": "A", "startedAt": "yesterday"},
            {"computer": "A", "startedAt": "2026-12-01T10:00:00Z", "outcome": "exploded", "wakeRequests": -4,
             "readyMs": -1, "playMs": 1e300, "afterPlay": 3, "app": ["x"], "summary": 9}]})");
        const std::vector<RunRecord> runs = RunLog(path()).runs();
        QCOMPARE(runs.size(), std::size_t(1));
        QCOMPARE(runs[0].outcome, RunOutcome::Other);
        QCOMPARE(runs[0].wakeRequests, 0);
        QVERIFY(!runs[0].readyMs && !runs[0].playMs && !runs[0].afterPlay && runs[0].app.isEmpty() && runs[0].summary.isEmpty());
    }

    void aFailedWriteSaysWhy() {
        QString error;
        QVERIFY(!RunLog(QStringLiteral("/dev/null/runs.json")).record(makeRun(kPc, 0), &error));
        QVERIFY(!error.isEmpty());
        // Someone else is writing.
        QLockFile other(path() + QStringLiteral(".lock"));
        QVERIFY(other.lock());
        error.clear();
        QVERIFY(!RunLog(path()).record(makeRun(kPc, 0), &error));
        QVERIFY2(error.contains(QStringLiteral("another copy")), qPrintable(error));
    }

    void summariesLoseTheirAddresses_data() {
        QTest::addColumn<QString>("text");
        QTest::addColumn<QString>("expected");
        const auto row = [](const char* text, const char* expected) {
            QTest::newRow(text) << QString::fromUtf8(text) << QString::fromUtf8(expected);
        };
        row("10 packets to 192.168.1.255 (ports 9 x5, 7 x5)", "10 packets to (address) (ports 9 x5, 7 x5)");
        row("No answer from 100.64.0.10:47989.", "No answer from (address):47989.");
        row("MAC 00:00:5E:00:53:2A, 00-00-5e-00-53-2a and 0000.5E00.532A", "MAC (address), (address) and (address)");
        row("raw 00005E00532A end", "raw (address) end");
        row("at fd7a:115c:a1e0::a now", "at (address) now");
        row("at [2001:db8::1]:47989", "at [(address)]:47989");
        row("fe80::1%en0 and ::1", "(address) and (address)");
        row("pc.example.net did not answer", "(address) did not answer");
        row("Living-Room.tailnet.ts.net.", "(address).");
        row("ssh player@pc and player@pc.example.net failed", "ssh (address) and (address) failed");
        row("Opened Moonlight.app at 12:34:56", "Opened Moonlight.app at 12:34:56");
        row("version 2.0.1, took 0:23. Ready.", "version 2.0.1, took 0:23. Ready.");
        row("several\n\tlines", "several lines");
    }

    void summariesLoseTheirAddresses() {
        QFETCH(QString, text);
        QFETCH(QString, expected);
        QCOMPARE(cleanRunSummary(text), expected);
    }

    void noAddressReachesTheFile() {
        RunRecord run = makeRun(kPc, 0);
        run.summary = QStringLiteral("10 packets to 192.168.1.255 for 00:00:5E:00:53:2A via pc.example.net");
        QVERIFY(RunLog(path()).record(run));
        const QByteArray bytes = get(path());
        for (const char* secret : {"192.168", "5E:00", "example.net"}) QVERIFY(!bytes.contains(secret));
        QVERIFY(cleanRunSummary(QString(500, QLatin1Char('x'))).size() == 200);
    }

    void spans() {
        QCOMPARE(formatSpan(-5), QStringLiteral("less than 1 s"));
        QCOMPARE(formatSpan(999), QStringLiteral("less than 1 s"));
        QCOMPARE(formatSpan(23900), QStringLiteral("23 s"));
        QCOMPARE(formatSpan(60000), QStringLiteral("1 min"));
        QCOMPARE(formatSpan(70000), QStringLiteral("1 min 10 s"));
        QCOMPARE(formatSpan(3600000), QStringLiteral("1 h"));
        QCOMPARE(formatSpan(4320000), QStringLiteral("1 h 12 min"));
    }

    void listText() {
        QCOMPARE(formatRuns({}), QStringLiteral("No runs recorded yet."));
        RunRecord run = makeRun(kPc, 0, RunOutcome::ReadyAfterWake, 23000, 2);
        run.app = QStringLiteral("Desktop");
        run.playMs = 4320000;
        run.afterPlay = AfterPlayResult::AsleepProbably;
        const QString when = moment(0).toLocalTime().toString(QStringLiteral("yyyy-MM-dd HH:mm"));
        QCOMPARE(formatRun(run), when + QStringLiteral("  Living Room PC: ready in 23 s after 2 wake requests; "
                                                       "played Desktop for 1 h 12 min; PC probably asleep"));
        QCOMPARE(formatRun(makeRun(kPc, 0, RunOutcome::TimedOut, std::nullopt, 1)),
                 when + QStringLiteral("  Living Room PC: no answer after 1 wake request"));
        QCOMPARE(formatRun(makeRun(kPc, 0, RunOutcome::WentSilent, 23000, 1)),
                 when + QStringLiteral("  Living Room PC: ready in 23 s after 1 wake request, but it did not stay ready"));
        QCOMPARE(describeReliability({makeRun(kPc, 0, RunOutcome::WentSilent, 23000, 1)}), QStringLiteral("The last wake did not work"));
        // Names with a percent sign are not taken for placeholders.
        QVERIFY(formatRun(makeRun(QStringLiteral("100%3 %1"), 0)).contains(QStringLiteral("  100%3 %1: ready")));
        QCOMPARE(formatRuns({run, run}).count(QLatin1Char('\n')), 1);
        for (RunOutcome outcome : {RunOutcome::ReadyWithoutWake, RunOutcome::ReadyAfterWaiting, RunOutcome::ReadyAfterWake, RunOutcome::TimedOut,
                                   RunOutcome::WakeFailed, RunOutcome::LaunchFailed, RunOutcome::Cancelled,
                                   RunOutcome::TailscaleOff, RunOutcome::WentSilent, RunOutcome::Other}) {
            QCOMPARE(runOutcomeFromName(runOutcomeName(outcome)), outcome);
        }
    }

    void reliability() {
        QCOMPARE(describeReliability({}), QString());
        QCOMPARE(describeReliability({makeRun(kPc, 0, RunOutcome::ReadyWithoutWake, 100, 0),
                                      makeRun(kPc, 1, RunOutcome::Cancelled, std::nullopt, 1),
                                      makeRun(kPc, 2, RunOutcome::TailscaleOff, std::nullopt, 0),
                                      makeRun(kPc, 3, RunOutcome::TimedOut, std::nullopt, 0)}),
                 QString());  // none of them tried a wake to the end
        QCOMPARE(describeReliability({makeRun(kPc, 0)}), QStringLiteral("The last wake worked; it took 23 s"));
        QCOMPARE(describeReliability({makeRun(kPc, 0, RunOutcome::WakeFailed, std::nullopt, 0)}),
                 QStringLiteral("The last wake did not work"));
        QCOMPARE(describeReliability({makeRun(kPc, 1, RunOutcome::TimedOut, std::nullopt), makeRun(kPc, 0)}),
                 QStringLiteral("1 of the last 2 wakes worked; the latest took 23 s"));

        std::vector<RunRecord> runs;
        for (int i = 0; i < 30; ++i) {
            // The ten oldest all failed and are no longer counted; two of the rest did.
            const bool failed = i < 10 || i == 12 || i == 20;
            runs.push_back(failed ? makeRun(kPc, i, RunOutcome::TimedOut, std::nullopt) : makeRun(kPc, i, RunOutcome::ReadyAfterWake, 23400));
        }
        QCOMPARE(describeReliability(runs), QStringLiteral("18 of the last 20 wakes worked; usually 23 s"));
        // Ready but the client did not open: the wake itself worked.
        QCOMPARE(describeReliability({makeRun(kPc, 0, RunOutcome::LaunchFailed, 23000)}),
                 QStringLiteral("The last wake worked; it took 23 s"));
    }

    void versions() {
        QVERIFY(parseReleaseTag(QStringLiteral("wakedeck-v2.0.1")) == std::optional<ReleaseVersion>(ReleaseVersion{2, 0, 1}));
        for (const char* odd : {"v2.0.1", "2.0.1", "wakedeck-v2.0", "wakedeck-v2.0.1-beta", "wakedeck-v2.0.1.4", "wakedeck-v02.0.1",
                                "Wakedeck-v2.0.1", "wakedeck-v2.0.1\n", " wakedeck-v2.0.1", "wakedeck-v2.0.99999999999", "wakedeck-v-1.0.0", ""}) {
            QVERIFY2(!parseReleaseTag(QString::fromLatin1(odd)).has_value(), odd);
        }
        QVERIFY((ReleaseVersion{1, 9, 9} < ReleaseVersion{1, 10, 0}));
        QVERIFY((ReleaseVersion{1, 10, 0} < ReleaseVersion{2, 0, 0}));
        QVERIFY(!(ReleaseVersion{2, 0, 0} < ReleaseVersion{2, 0, 0}));
    }

    void releasePages_data() {
        QTest::addColumn<QString>("url");
        QTest::addColumn<bool>("accepted");
        const auto row = [](const char* url, bool accepted) { QTest::newRow(url) << QString::fromLatin1(url) << accepted; };
        row("https://github.com/MattB4906/wakedeck/releases/tag/wakedeck-v2.0.1", true);
        row("http://github.com/MattB4906/wakedeck/releases/tag/wakedeck-v2.0.1", false);
        row("https://github.com.example.net/MattB4906/wakedeck/releases/tag/x", false);
        row("https://example.net/MattB4906/wakedeck/releases/tag/x", false);
        row("https://github.com@example.net/MattB4906/wakedeck/releases/tag/x", false);
        row("https://user@github.com/MattB4906/wakedeck/releases/tag/x", false);
        row("https://github.com:8443/MattB4906/wakedeck/releases/tag/x", false);
        row("https://github.com/MattB4906/wakedeck-other/releases/tag/x", false);
        row("https://github.com/someone/wakedeck/releases/tag/x", false);
        row("https://github.com/MattB4906/wakedeck/releases/../../../someone/x", false);
        row("https://github.com/MattB4906/wakedeck/releases/%2e%2e/%2e%2e/x", false);
        row("https://github.com/MattB4906/wakedeck/releases/tag/x?next=y", false);
        row("file:///MattB4906/wakedeck/releases/tag/x", false);
        row("", false);
    }

    void releasePages() {
        QFETCH(QString, url);
        QFETCH(bool, accepted);
        QCOMPARE(isReleasePage(QUrl(url, QUrl::StrictMode)), accepted);
    }

    void answers_data() {
        QTest::addColumn<QByteArray>("body");
        QTest::addColumn<QString>("current");
        QTest::addColumn<UpdateStatus>("status");
        const QString two = QStringLiteral("2.0.0");
        QTest::newRow("newer") << release(QStringLiteral("wakedeck-v2.0.1")) << two << UpdateStatus::NewerAvailable;
        QTest::newRow("numeric") << release(QStringLiteral("wakedeck-v2.10.0")) << QStringLiteral("2.9.0") << UpdateStatus::NewerAvailable;
        QTest::newRow("same") << release(QStringLiteral("wakedeck-v2.0.0")) << two << UpdateStatus::UpToDate;
        QTest::newRow("older") << release(QStringLiteral("wakedeck-v1.4.1")) << two << UpdateStatus::UpToDate;
        QTest::newRow("draft") << release(QStringLiteral("wakedeck-v3.0.0"), true) << two << UpdateStatus::CouldNotCheck;
        QTest::newRow("prerelease") << release(QStringLiteral("wakedeck-v3.0.0"), false, true) << two << UpdateStatus::CouldNotCheck;
        QTest::newRow("odd tag") << release(QStringLiteral("nightly")) << two << UpdateStatus::CouldNotCheck;
        QTest::newRow("foreign page") << release(QStringLiteral("wakedeck-v3.0.0"), false, false, QStringLiteral("https://example.net/x"))
                                      << two << UpdateStatus::CouldNotCheck;
        QTest::newRow("no page") << QByteArray("{\"tag_name\": \"wakedeck-v3.0.0\"}") << two << UpdateStatus::CouldNotCheck;
        QTest::newRow("not JSON") << QByteArray("<html>") << two << UpdateStatus::CouldNotCheck;
        QTest::newRow("a list") << QByteArray("[]") << two << UpdateStatus::CouldNotCheck;
        QTest::newRow("odd own version") << release(QStringLiteral("wakedeck-v3.0.0")) << QStringLiteral("dev") << UpdateStatus::CouldNotCheck;
    }

    void answers() {
        QFETCH(QByteArray, body);
        QFETCH(QString, current);
        QFETCH(UpdateStatus, status);
        const UpdateResult result = interpretLatestRelease(body, current);
        QCOMPARE(result.status, status);
        QVERIFY(!result.text.isEmpty());
        QCOMPARE(result.page.isEmpty(), status != UpdateStatus::NewerAvailable);
    }

    void askingALocalServer() {
        FakeGitHub server(FakeGitHub::http(release(QStringLiteral("wakedeck-v2.1.0"))));
        const Answer answer = ask(server.url());
        QCOMPARE(answer.count, 1);
        QCOMPARE(answer.result.status, UpdateStatus::NewerAvailable);
        QCOMPARE(answer.result.version, QStringLiteral("2.1.0"));
        QCOMPARE(answer.result.page, QUrl(QStringLiteral("https://github.com/MattB4906/wakedeck/releases/tag/wakedeck-v2.1.0")));

        // Exactly these headers: nothing about the user, the Mac or this version.
        QCOMPARE(server.requests.size(), std::size_t(1));
        QStringList names;
        const QList<QByteArray> lines = server.requests[0].trimmed().split('\n');
        QCOMPARE(lines[0].trimmed(), QByteArray("GET /repos/MattB4906/wakedeck/releases/latest HTTP/1.1"));
        for (int i = 1; i < lines.size(); ++i) {
            names << QString::fromLatin1(lines[i].split(':')[0]).toLower();
            if (names.last() == QLatin1String("user-agent")) QCOMPARE(lines[i].trimmed().mid(12), QByteArray("WakeDeck"));
            if (names.last() == QLatin1String("accept-language")) QCOMPARE(lines[i].trimmed().mid(17), QByteArray("en"));
        }
        names.sort();
        QCOMPARE(names, (QStringList{QStringLiteral("accept"), QStringLiteral("accept-encoding"), QStringLiteral("accept-language"),
                                     QStringLiteral("connection"), QStringLiteral("host"), QStringLiteral("user-agent")}));
        QVERIFY(!server.requests[0].contains("2.0.0"));
    }

    void serversThatDoNotHelp() {
        for (const QByteArray& reply :
             {FakeGitHub::http(release(QStringLiteral("wakedeck-v9.0.0")), "404 Not Found"), FakeGitHub::http("{}", "403 Forbidden"),
              FakeGitHub::http(release(QStringLiteral("wakedeck-v9.0.0")), "302 Found", "Location: http://127.0.0.1:1/\r\n"),
              FakeGitHub::http(QByteArray(3 * 1024 * 1024, ' ')), QByteArray("nonsense")}) {
            FakeGitHub server(reply);
            const Answer answer = ask(server.url());
            QCOMPARE(answer.count, 1);
            QCOMPARE(answer.result.status, UpdateStatus::CouldNotCheck);
            // Qt itself asks again when the connection closes without any HTTP answer.
            if (reply.startsWith("HTTP")) QCOMPARE(server.requests.size(), std::size_t(1));
        }
    }

    void timeLimitAndNoServer() {
        QCOMPARE(UpdateChecker::kTimeLimitMs, 10000);
        QCOMPARE(UpdateChecker::defaultBaseUrl(), QUrl(QStringLiteral("https://api.github.com")));
        FakeGitHub silent{QByteArray()};
        const Answer late = ask(silent.url(), QStringLiteral("2.0.0"), 100);
        QCOMPARE(late.count, 1);
        QVERIFY2(late.result.text.contains(QStringLiteral("in time")), qPrintable(late.result.text));

        QTcpServer closed;
        QVERIFY(closed.listen(QHostAddress::LocalHost, 0));
        const quint16 port = closed.serverPort();
        closed.close();
        QCOMPARE(ask(QUrl(QStringLiteral("http://127.0.0.1:%1").arg(port))).result.status, UpdateStatus::CouldNotCheck);
        QCOMPARE(ask(QUrl(QStringLiteral("nonsense://127.0.0.1"))).result.status, UpdateStatus::CouldNotCheck);
    }

    void destroyedWhileAsking() {
        FakeGitHub silent{QByteArray()};
        int count = 0;
        {
            UpdateChecker checker(QStringLiteral("2.0.0"), silent.url(), 5000);
            connect(&checker, &UpdateChecker::finished, this, [&count] { ++count; });
            checker.start();
            QTRY_COMPARE(silent.requests.size(), std::size_t(1));
        }
        QTest::qWait(20);
        QCOMPARE(count, 0);
    }

    void dailyCheck() {
        const QDateTime now = moment(0);
        QVERIFY(updateCheckDue(QDateTime(), now));
        QVERIFY(updateCheckDue(now.addDays(-1), now));
        QVERIFY(!updateCheckDue(now.addSecs(-24 * 3600 + 1), now));
        QVERIFY(!updateCheckDue(now, now));
        QVERIFY(updateCheckDue(now.addSecs(60), now));  // the clock was set back
    }
};

QTEST_GUILESS_MAIN(RecordsTest)
#include "test_records.moc"
