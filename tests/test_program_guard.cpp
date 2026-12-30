// Qt Test suite for ProgramGuard and ApprovalPrompt: a program that was never
// approved must not start, whatever starts the run. The "programs" are scripts in
// a temporary folder that leave a mark when they run.
#include <QtTest>

#include <QDialog>
#include <QFile>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSettings>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <memory>

#include "app/ApprovalPrompt.h"
#include "app/MainWindow.h"
#include "app/ProfileEditorDialog.h"
#include "engine/ClientLauncher.h"
#include "engine/ProfileStore.h"
#include "engine/ProgramGuard.h"

using namespace wakedeck;
using namespace wakedeck::app;

namespace {

struct Folder {
    QTemporaryDir dir;
    QString file(const char* name) const { return dir.filePath(QLatin1String(name)); }
    QString store() const { return file("profiles.json"); }
    ProgramApprovals approvals() const { return ProgramApprovals(ProgramApprovals::pathBeside(store())); }
    bool ran(const char* name) const { return QFile::exists(file(name) + QStringLiteral(".ran")); }
    // A program that leaves "<name>.ran" behind.
    QString program(const char* name) const {
        QFile script(file(name));
        if (script.open(QIODevice::WriteOnly)) script.write("#!/bin/sh\necho \"$@\" > \"$0.ran\"\n");
        script.close();
        script.setPermissions(QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
        return script.fileName();
    }
    // Woken by one program, opened by another; the check port refuses at once.
    Profile foreign() const {
        Profile profile;
        profile.name = QStringLiteral("Foreign PC");
        profile.check.host = QStringLiteral("127.0.0.1");
        profile.check.kind = ProbeKind::Tcp;
        profile.check.port = 1;
        profile.wake = WakeConfig::command(program("wake"), {QStringLiteral("two words"), QStringLiteral("x")});
        profile.client.preset = ClientConfig::Preset::Custom;
        profile.client.path = program("client");
        profile.client.arguments = {QStringLiteral("{host}")};
        return profile;
    }
};

struct Ended {
    int count = 0;
    bool ok = false;
    QString summary;
};

template <typename Part>
Ended runPart(Part* part) {
    Ended ended;
    std::unique_ptr<Part> owner(part);
    QObject::connect(part, &Part::finished, [&ended](bool ok, const QString& summary) {
        ++ended.count;
        ended.ok = ok;
        ended.summary = summary;
    });
    part->start();
    [[maybe_unused]] const bool done = QTest::qWaitFor([&ended] { return ended.count > 0; }, 5000);
    return ended;
}

}  // namespace

class ProgramGuardTest : public QObject {
    Q_OBJECT

private slots:
    void initTestCase() {
        qputenv("WAKEDECK_TAILSCALE_CLI", "/nonexistent/wakedeck-test-tailscale");
        // Never the user's own preferences.
        QVERIFY(settings_.isValid());
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settings_.path());
        QSettings::setPath(QSettings::IniFormat, QSettings::SystemScope, settings_.path());
        QCoreApplication::setOrganizationName(QStringLiteral("WakeDeckTests"));
        QCoreApplication::setApplicationName(QStringLiteral("test_program_guard"));
    }

    void onlyWhatTheStartNeeds() {
        Folder folder;
        const Profile profile = folder.foreign();
        QCOMPARE(programsFor(profile, ProgramNeed::Connect).size(), std::size_t(2));
        QCOMPARE(programsFor(profile, ProgramNeed::Wake).size(), std::size_t(1));
        QCOMPARE(programsFor(profile, ProgramNeed::Open).size(), std::size_t(1));
        QCOMPARE(programsFor(profile, ProgramNeed::Open)[0].role, ProgramUse::Role::Client);
    }

    void nothingRunsWithoutApproval() {
        Folder folder;
        const Profile profile = folder.foreign();
        const SessionFactories factories = guardedFactories(profile, folder.approvals());
        QCOMPARE(factories.unapproved(ProgramNeed::Connect).size(), std::size_t(2));
        const Ended wake = runPart(factories.waker(*profile.wake, nullptr));
        QVERIFY(!wake.ok);
        QVERIFY2(wake.summary.contains(QStringLiteral("/wake \"two words\" x")), qPrintable(wake.summary));
        QVERIFY(wake.summary.contains(QStringLiteral("wakedeck-cli profile approve")));
        QVERIFY(!runPart(factories.launcher(nullptr)).ok);
        QVERIFY(!folder.ran("wake") && !folder.ran("client"));

        QVERIFY(folder.approvals().approve(programsToApprove(profile)));
        QVERIFY(factories.unapproved(ProgramNeed::Connect).empty());  // asked again each time
        QVERIFY(runPart(factories.waker(*profile.wake, nullptr)).ok);
        QVERIFY(runPart(factories.launcher(nullptr)).ok);
        QTRY_VERIFY(folder.ran("wake") && folder.ran("client"));
    }

    void anUnapprovedBackupStopsTheWholeRequest() {
        Folder folder;
        WakeConfig wake = WakeConfig::command(folder.program("main"), {});
        QVERIFY(folder.approvals().approve({*wakeProgram(wake)}));
        wake.backup = WakeRoute{};
        wake.backup->method = WakeMethod::Command;
        wake.backup->program = folder.program("backup");
        Profile profile;
        profile.wake = wake;
        QVERIFY(!runPart(guardedFactories(profile, folder.approvals()).waker(wake, nullptr)).ok);
        QVERIFY(!folder.ran("main") && !folder.ran("backup"));
    }

    void anApprovedProgramGetsOnlyARealHost_data() {
        QTest::addColumn<QString>("host");
        QTest::addColumn<bool>("ok");
        QTest::newRow("name") << "pc.example.net" << true;
        QTest::newRow("address") << "[2001:db8::1%en0]" << true;
        QTest::newRow("option") << "-oProxyCommand=x" << false;
        QTest::newRow("shell") << "x;touch y" << false;
        QTest::newRow("substitution") << "$(id)" << false;
    }

    void anApprovedProgramGetsOnlyARealHost() {
        QFETCH(QString, host);
        QFETCH(bool, ok);
        ClientConfig client;
        client.preset = ClientConfig::Preset::Custom;
        client.path = QStringLiteral("/usr/bin/true");
        client.arguments = {QStringLiteral("{host}")};
        QCOMPARE(resolveLaunch(client, host).plan.has_value(), ok);
        client.arguments.clear();  // not passed on: nothing to protect
        QVERIFY(resolveLaunch(client, host).plan.has_value());
    }

    void typedProgramsAreApprovedButNotWhatWasThere() {
        Folder folder;
        const Profile before = folder.foreign();
        Profile after = before;
        after.notes = QStringLiteral("only the notes changed");
        QVERIFY(folder.approvals().approveTyped(&before, after));
        QCOMPARE(folder.approvals().unapproved(after).size(), std::size_t(2));
        after.client.arguments << QStringLiteral("typed");
        QVERIFY(folder.approvals().approveTyped(&before, after));
        QCOMPARE(folder.approvals().unapproved(after).size(), std::size_t(1));  // the wake command
        QVERIFY(folder.approvals().approveTyped(nullptr, before));
        QVERIFY(folder.approvals().unapproved(before).empty());
    }

    // ---- The window ----

    void everyWayToStartIsRefused_data() {
        QTest::addColumn<QString>("way");
        for (const char* way : {"button", "wake", "open", "link", "link wake", "link open", "launch"}) QTest::newRow(way) << way;
    }

    void guidedTestAlsoChecksWakeApprovalBeforeAnyProbe() {
        Folder folder;
        const Profile pc = folder.foreign();
        RunController runs(MainWindow::defaultFactories(folder.store()), TimingHistory(TimingHistory::pathBeside(folder.store())));
        QString refusal;
        QVERIFY(!runs.newWakeTest(pc, this, {}, &refusal));
        QVERIFY(refusal.contains(pc.wake->program));
        QVERIFY(!refusal.contains(pc.client.path));
        QVERIFY(!folder.ran("wake"));
        QVERIFY(folder.approvals().approve({*wakeProgram(*pc.wake)}));
        QVERIFY(runs.newWakeTest(pc, this));
    }

    void everyWayToStartIsRefused() {
        QFETCH(QString, way);
        Folder folder;
        const Profile profile = folder.foreign();
        MainWindow window{ProfileStore(folder.store())};
        QVERIFY(window.addProfile(profile));  // as an import does: it approves nothing
        int asked = 0;
        window.approvalPrompt().setQuestion([&asked](const ApprovalRequest&) {
            ++asked;
            return false;
        });
        QSignalSpy needed(&window.runs(), &RunController::approvalNeeded);
        if (way == QLatin1String("button")) window.startWakeAndConnect();
        if (way == QLatin1String("wake")) window.startWakeOnly();
        if (way == QLatin1String("open")) window.startOpenClient();
        if (way == QLatin1String("link")) window.openUrl(QUrl(QStringLiteral("wakedeck://connect/Foreign%20PC")));
        if (way == QLatin1String("link wake")) window.openUrl(QUrl(QStringLiteral("wakedeck://wake/Foreign%20PC")));
        if (way == QLatin1String("link open")) window.openUrl(QUrl(QStringLiteral("wakedeck://open/Foreign%20PC")));
        if (way == QLatin1String("launch")) {
            window.setLaunchCountdownMs(1);
            QVERIFY(window.setConnectOnLaunch(profile.name));
            window.setLaunchSkipPredicate([] { return false; });
            window.beginConnectOnLaunch();
        }
        QTRY_COMPARE(asked, 1);
        QCOMPARE(needed.count(), 1);
        QVERIFY(!window.isRunning());
        QVERIFY(window.explanationVisible());
        QVERIFY2(window.explanationText().contains(folder.file(way.contains(QLatin1String("open")) ? "client" : "wake")),
                 qPrintable(window.explanationText()));
        QTest::qWait(50);
        QVERIFY(!folder.ran("wake") && !folder.ran("client"));
        QVERIFY(!QFile::exists(folder.approvals().path()));
        window.setConnectOnLaunch(QString());
    }

    void allowingStartsTheSameThingAndIsRemembered() {
        Folder folder;
        MainWindow window{ProfileStore(folder.store())};
        QVERIFY(window.addProfile(folder.foreign()));
        int asked = 0;
        window.approvalPrompt().setQuestion([&asked](const ApprovalRequest& request) {
            ++asked;
            return request.kind == RunKind::Wake && request.programs.size() == 1;
        });
        window.startWakeOnly();
        QTRY_VERIFY(folder.ran("wake"));
        QTRY_VERIFY(!window.isRunning());
        QVERIFY(!folder.ran("client"));
        QCOMPARE(asked, 1);
        // The line after it does not speak of packets: none was sent.
        QVERIFY2(window.timelineTexts().last().contains(QStringLiteral("the wake command finished")), qPrintable(window.timelineTexts().last()));
        window.startWakeOnly();
        QTRY_VERIFY(!window.isRunning());
        QCOMPARE(asked, 1);
    }

    void aHiddenWindowAsksNothing() {
        Folder folder;
        MainWindow window{ProfileStore(folder.store())};
        QVERIFY(window.addProfile(folder.foreign()));
        window.startOpenClient();
        QTest::qWait(50);
        QVERIFY(!folder.ran("client"));
        QVERIFY(!window.isRunning());
    }

    void programsFromBefore20AreNeverAskedAbout() {
        for (const int version : {1, 2}) {
            Folder folder;
            QFile store(folder.store());
            QVERIFY(store.open(QIODevice::WriteOnly));
            store.write(QStringLiteral(R"({"schemaVersion": %1, "profiles": [{"schemaVersion": %1, "name": "Old PC",
                "check": {"host": "127.0.0.1"}, "client": {"preset": "custom", "path": "%2"}}]})")
                            .arg(version)
                            .arg(folder.program("client"))
                            .toUtf8());
            store.close();
            const QByteArray original = [&] {
                QFile f(folder.store());
                return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray();
            }();
            MainWindow window{ProfileStore(folder.store())};
            int asked = 0;
            window.approvalPrompt().setQuestion([&asked](const ApprovalRequest&) {
                ++asked;
                return false;
            });
            window.startOpenClient();
            QTRY_VERIFY(folder.ran("client"));
            QCOMPARE(asked, 0);
            QFile f(folder.store());
            QVERIFY(f.open(QIODevice::ReadOnly));
            QCOMPARE(f.readAll(), original);  // opening rewrote nothing
        }
    }

    void theQuestionShowsEverythingAndDefaultsToNo() {
        Folder folder;
        ApprovalRequest request;
        request.profile = folder.foreign();
        request.profile.wake->arguments << QStringLiteral("a\u202Eb");  // turns the text around when shown raw
        request.kind = RunKind::Connect;
        request.programs = programsToApprove(request.profile);
        for (const bool allow : {false, true}) {
            QString shown;
            bool denyIsDefault = false;
            QTimer::singleShot(0, this, [&] {
                auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
                QVERIFY(dialog);
                shown = dialog->findChild<QPlainTextEdit*>(QStringLiteral("approvalPrograms"))->toPlainText();
                denyIsDefault = dialog->findChild<QPushButton*>(QStringLiteral("approvalDeny"))->isDefault() &&
                                !dialog->findChild<QPushButton*>(QStringLiteral("approvalAllow"))->isDefault();
                if (allow) {
                    dialog->findChild<QPushButton*>(QStringLiteral("approvalAllow"))->click();
                } else {
                    QTest::keyClick(dialog, Qt::Key_Return);
                }
            });
            QCOMPARE(askToAllowPrograms(nullptr, request), allow);
            QVERIFY(denyIsDefault);
            QVERIFY2(shown.contains(folder.file("wake")) && shown.contains(folder.file("client")), qPrintable(shown));
            QVERIFY(shown.contains(QStringLiteral("Argument 1: two words")) && shown.contains(QStringLiteral("Argument 2: x")));
            QVERIFY(shown.contains(QStringLiteral("a\\u{202E}b")));
        }
    }

    void theEditorTestsOnlyWhatIsApproved() {
        Folder folder;
        const Profile profile = folder.foreign();
        ProfileEditorDialog dialog(profile, false);
        QPushButton* button = nullptr;
        for (QPushButton* candidate : dialog.findChildren<QPushButton*>()) {
            if (candidate->text() == QLatin1String("Test wake")) button = candidate;
        }
        QVERIFY(button);
        button->click();
        QTest::qWait(100);
        QVERIFY(!folder.ran("wake"));
        QVERIFY(folder.approvals().approve(programsToApprove(profile)));
        dialog.setApprovals(folder.approvals());
        button->click();
        QTRY_VERIFY(folder.ran("wake"));
    }

private:
    QTemporaryDir settings_;
};

QTEST_MAIN(ProgramGuardTest)
#include "test_program_guard.moc"
