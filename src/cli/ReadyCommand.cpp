#include "ReadyCommand.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QTimer>
#include <algorithm>
#include <iostream>

#include "Flags.h"
#include "Interrupt.h"
#include "SavedComputer.h"
#include "engine/ProfileStore.h"
#include "engine/ProgramGuard.h"
#include "engine/ReadinessCheck.h"
#include "engine/RunLog.h"
#include "engine/TimingHistory.h"
#include "engine/WakeTest.h"

namespace wakedeck::cli {
namespace {

void printReadyUsage(std::ostream& out) {
    out << "Usage:\n"
           "  wakedeck-cli ready --profile <name> [--store <file>] [--wake-test]\n"
           "\n"
           "Checks Tailscale, the wake route, Moonlight pairing, the service and the last wake.\n"
           "Each line starts with OK, CHECK or UNKNOWN. A backup route is optional. This check\n"
           "does not send a wake request or change settings.\n"
           "\n"
           "--wake-test also tries a real wake with the saved routes. Put the PC to sleep first.\n"
           "If it answers after the request, WakeDeck checks again 3 minutes later. The test\n"
           "records the result and never opens a client.\n"
           "\n"
           "Exit codes: 0 nothing needs attention (and the wake test worked), 1 usage error,\n"
           "            2 something needs attention, the wake test did not work, or profile not found,\n"
           "            7 a wake program needs approval, 130 or 143 interrupted.\n";
}

std::string text(const QString& s) {
    return s.toStdString();
}

std::string stamp(const QDateTime& at) {
    return text(at.toString(QStringLiteral("HH:mm:ss")));
}

void warnUnless(bool written, const char* what, const QString& why) {
    if (!written) std::cerr << "warning: could not remember " << what << ": " << text(why) << "\n";
}

}  // namespace

int runReady(int argc, char** argv, const std::vector<std::string>& args) {
    Flags flags;
    if (const auto error = parseFlags(args, {"--profile", "--store"}, {"--wake-test"}, flags)) return usageError(*error, printReadyUsage);
    if (flags.help) {
        printReadyUsage(std::cout);
        return 0;
    }
    if (!flags.positional.empty()) return usageError("unexpected argument '" + flags.positional.front() + "'", printReadyUsage);
    const QString name = QString::fromStdString(flags.valueOr("--profile", "")).trimmed();
    if (name.isEmpty()) return usageError("--profile is required", printReadyUsage);

    const ProfileStore store(flags.has("--store") ? QString::fromStdString(flags.valueOr("--store", "")) : ProfileStore::defaultPath());
    const ProfileStore::LoadResult loaded = store.load();
    if (!loaded.ok) {
        std::cerr << "error: " << text(loaded.error) << "\n";
        return 2;
    }
    if (!loaded.warning.isEmpty()) std::cerr << "warning: " << text(loaded.warning) << "\n";
    const Profile* found = findProfile(loaded.profiles, name);
    if (!found) {
        std::cerr << "error: profile \"" << text(name) << "\" not found in " << text(store.path()) << "\n";
        return 2;
    }
    const Profile profile = *found;

    // Plain ready is read-only, even for an old store. A requested wake test
    // uses the same approval gate as wake, before any probe or status lookup.
    const ProgramApprovals approvals(ProgramApprovals::pathBeside(store.path()));
    if (flags.has("--wake-test")) {
        QString why;
        if (!approvals.approveExisting(loaded.schemaVersion, loaded.profiles, &why)) {
            std::cerr << "warning: could not remember the programs your computers already use: " << text(why) << "\n";
        }
        if (!approvedOrExplain({profile, store.path(), approvals}, ProgramNeed::Wake)) return kExitNotApproved;
    }

    QCoreApplication app(argc, argv);
    std::cout << "Profile: " << text(profile.name) << std::endl;
    int exitCode = 2;

    Interrupt interrupt;
    WakeTest test(profile.name, profile.toSessionConfig(), guardedFactories(profile, approvals));
    QObject::connect(&interrupt, &Interrupt::requested, &app, [&](int signal) {
        test.cancel();
        exitCode = Interrupt::exitCode(signal);
        app.quit();
    });
    QObject::connect(&test, &WakeTest::stageChanged, &app, [](WakeTestStage stage, const QString& line) {
        if (stage != WakeTestStage::Finished) std::cout << stamp(QDateTime::currentDateTime()) << "  " << text(line) << std::endl;
    });
    QObject::connect(&test, &WakeTest::timelineEvent, &app, [](const TimelineEvent& e) {
        std::cout << stamp(e.at) << "  " << text(e.text) << std::endl;
    });
    QObject::connect(&test, &WakeTest::finished, &app, [&](WakeTestResult result, const QString& summary) {
        std::cout << "\n" << text(summary) << std::endl;
        QString why;
        if (test.wakeToReadyMs()) {
            const TimingHistory history(TimingHistory::pathBeside(store.path()));
            warnUnless(history.record(profile.name, *test.wakeToReadyMs(), QDateTime::currentDateTimeUtc(), &why), "how long this took", why);
        }
        if (test.record()) warnUnless(RunLog(RunLog::pathBeside(store.path())).record(*test.record(), &why), "this run", why);
        if (result != WakeTestResult::Worked) exitCode = 2;
        app.quit();
    });

    ReadinessCheck check(profile, readinessFactoriesFor(store.path()));
    QObject::connect(&check, &ReadinessCheck::finished, &app, [&](const std::vector<ReadinessItem>& items) {
        std::cout << text(formatReadiness(items)) << "\n\n" << text(summarizeReadiness(items)) << std::endl;
        exitCode = countReadiness(items, ReadinessState::Attention) == 0 ? 0 : 2;
        if (!flags.has("--wake-test")) {
            app.quit();
            return;
        }
        // This test replaces the previous wake verdict, including "never
        // tried". A success must not hide a different outstanding problem.
        const bool otherConcerns = std::any_of(items.begin(), items.end(), [](const ReadinessItem& item) {
            return item.state == ReadinessState::Attention && item.topic != ReadinessTopic::LastWake;
        });
        exitCode = otherConcerns ? 2 : 0;
        std::cout << "\nWake test" << std::endl;
        test.start();
    });
    QTimer::singleShot(0, &app, [&check] { check.start(); });
    app.exec();
    return exitCode;
}

}  // namespace wakedeck::cli
