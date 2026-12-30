#include "ConnectCommand.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QObject>
#include <QTimer>
#include <iostream>
#include <set>

#include "Flags.h"
#include "Interrupt.h"
#include "SavedComputer.h"
#include "PlayFlags.h"
#include "SessionFlags.h"
#include "engine/BatchChecker.h"
#include "engine/ClientLauncher.h"
#include "engine/ProfileStore.h"
#include "engine/RunLog.h"
#include "engine/RunRecorder.h"
#include "engine/ProgramGuard.h"
#include "engine/ServiceProbe.h"
#include "engine/Session.h"
#include "engine/Tailscale.h"
#include "engine/TimingHistory.h"

namespace wakedeck::cli {
namespace {

// How long `connect` stays after a good run for the line about the way to the
// computer. Three pings, a second apart, fit in when they are answered.
constexpr int kPathWaitMs = 3000;

std::string stamp(const QDateTime& at) {
    return at.toString(QStringLiteral("HH:mm:ss")).toStdString();
}

}  // namespace

void printCheckUsage(std::ostream& out) {
    out << "Usage:\n"
           "  wakedeck-cli check --host <host> [--port 47989] [--kind sunshine|tcp] [--timeout-ms 2000]\n"
           "  wakedeck-cli check --profile <name> [--store <file>] [--timeout-ms <ms>]\n"
           "  wakedeck-cli check --all [--store <file>] [--timeout-ms <ms>]\n"
           "\n"
           "Asks once whether the service answers. sunshine: GET /serverinfo over HTTP and read\n"
           "Sunshine's state. tcp: a plain connection to the port. When the service is not ready and\n"
           "the host looks like a Tailscale address, one more line says what Tailscale on this Mac\n"
           "shows (read with Tailscale's own `status --json`).\n"
           "\n"
           "With --profile, checks one saved computer. With --all, checks all saved computers in the\n"
           "profiles store and prints a summary.\n"
           "\n"
           "Exit codes: 0 ready, 1 usage error, 2 not ready (the output says what was observed).\n";
}

void printConnectUsage(std::ostream& out) {
    out << "Usage:\n"
           "  wakedeck-cli connect --check-host <host> [--check-port 47989] [--check sunshine|tcp]\n"
           "                       [--probe-timeout-ms 2000] [--poll-s 3] [--timeout-s 120]\n"
           "                       [ways to wake it, see below]\n"
           "                       [--client none|moonlight|custom] [--client-path <path>] [--launch open|stream]\n"
           "                       [--app <name>] [--client-args \"<arguments>\"]\n"
           "  wakedeck-cli connect --profile <name> [--store <file>] [--poll-s 3] [--timeout-s 120]\n"
           "                       [--app <name>] [--quality <name>]\n"
           "\n"
           "Checks the service. If it is not ready and a wake is configured, sends the wake request,\n"
           "then keeps checking until the service answers or --timeout-s runs out, and finally opens\n"
           "the client. While it waits it sends the wake request again every --resend-s seconds\n"
           "(0: only once; otherwise 5-600, default 15, or 0 for a wake command). --local-networks sends it to the broadcast\n"
           "address of every local network this Mac is on instead of to --to, reading the list again\n"
           "for every send. Without a wake it only waits; without a client it stops at \"ready\". With\n"
           "--profile the settings come from a saved profile (see `profile --help`); only --poll-s,\n"
           "--timeout-s, --app and --quality may be given alongside it. Client paths must be absolute.\n"
           "In --client-args put quotes around an argument that contains spaces.\n"
           "\n"
        << kPlayUsage <<
           "When another app is still open on the PC, connect says so and goes on; Moonlight then asks\n"
           "before it closes that app.\n"
           "\n"
        << kWakeUsage <<
           "\n"
           "For a Tailscale host (100.64.0.0/10 or *.ts.net) it first reads Tailscale's own status on\n"
           "this Mac: when Tailscale is not connected it stops at once (exit code 6). With --profile it\n"
           "also says how long the computer usually takes, and remembers how long it took this time\n"
           "in the history file beside the profiles store, and how the run ended in the list of\n"
           "recent runs there. While it waits it says when Tailscale shows a change, and asks the\n"
           "computer itself through Tailscale when it is online without its service. Once ready it\n"
           "says which way the connection takes.\n"
           "\n"
           "Exit codes: 0 ready and client launched, 1 usage error, 2 timed out or profile not found,\n"
           "            3 wake request failed, 4 client not found or not launched,\n"
           "            6 Tailscale is not connected on this Mac, 7 the profile runs a program that is\n"
           "            not approved (see `profile approve`), 130 or 143 interrupted.\n";
}

int runCheck(int argc, char** argv, const std::vector<std::string>& args) {
    Flags flags;
    if (const auto error = parseFlags(args, {"--host", "--port", "--kind", "--timeout-ms", "--profile", "--store"}, {"--all"}, flags)) {
        return usageError(*error, printCheckUsage);
    }
    if (flags.help) {
        printCheckUsage(std::cout);
        return 0;
    }
    if (!flags.positional.empty()) return usageError("unexpected argument '" + flags.positional.front() + "'", printCheckUsage);

    int modeCount = 0;
    if (flags.has("--host")) ++modeCount;
    if (flags.has("--profile")) ++modeCount;
    if (flags.has("--all")) ++modeCount;

    if (modeCount == 0) return usageError("one of --host, --profile, or --all is required", printCheckUsage);
    if (modeCount > 1) return usageError("choose only one of --host, --profile, or --all", printCheckUsage);

    if (flags.has("--profile") || flags.has("--all")) {
        if (flags.has("--port") || flags.has("--kind")) {
            return usageError("--port and --kind can only be used with --host", printCheckUsage);
        }
    }
    if (flags.has("--host") && flags.has("--store")) {
        return usageError("--store can only be used with --profile or --all", printCheckUsage);
    }

    std::optional<int> timeoutMsOverride;
    if (flags.has("--timeout-ms")) {
        const std::string s = flags.valueOr("--timeout-ms", "");
        std::size_t pos = 0;
        try {
            int ms = std::stoi(s, &pos);
            if (pos != s.size() || ms < 100 || ms > 60000) {
                return usageError("--timeout-ms must be a whole number of milliseconds from 100 to 60000", printCheckUsage);
            }
            timeoutMsOverride = ms;
        } catch (...) {
            return usageError("--timeout-ms must be a whole number of milliseconds from 100 to 60000", printCheckUsage);
        }
    }

    if (flags.has("--all")) {
        const ProfileStore store(flags.has("--store") ? QString::fromStdString(flags.valueOr("--store", ""))
                                                      : ProfileStore::defaultPath());
        const auto loaded = store.load();
        if (!loaded.ok) {
            std::cerr << "error: " << loaded.error.toStdString() << "\n";
            return 2;
        }
        if (!loaded.warning.isEmpty()) std::cerr << "warning: " << loaded.warning.toStdString() << "\n";
        if (loaded.profiles.empty()) {
            std::cout << "No profiles in " << store.path().toStdString() << ".\n";
            std::cout << "Summary: 0 of 0 ready\n";
            return 2;
        }

        QCoreApplication app(argc, argv);
        BatchChecker checker(loaded.profiles, BatchChecker::defaultProbeForProfile(), timeoutMsOverride ? *timeoutMsOverride : 0, &app);
        int readyCount = 0;
        int totalCount = static_cast<int>(loaded.profiles.size());

        QObject::connect(&checker, &BatchChecker::itemFinished, [&](int, const BatchCheckEntry& entry) {
            if (entry.result.ready()) {
                std::cout << entry.profileName.toStdString() << ": ready (" << entry.result.detail.toStdString()
                          << ") after " << entry.result.elapsedMs << " ms" << std::endl;
            } else {
                std::cout << entry.profileName.toStdString() << ": not ready: " << statusName(entry.result.status).toStdString()
                          << " (" << entry.result.detail.toStdString() << ") after " << entry.result.elapsedMs << " ms" << std::endl;
            }
        });

        QObject::connect(&checker, &BatchChecker::finished, [&](const std::vector<BatchCheckEntry>& entries) {
            readyCount = 0;
            for (const auto& e : entries) {
                if (e.result.ready()) ++readyCount;
            }
            std::cout << "Summary: " << readyCount << " of " << totalCount << " ready" << std::endl;
            app.quit();
        });

        checker.start();
        app.exec();
        return (totalCount > 0 && readyCount == totalCount) ? 0 : 2;
    }

    std::optional<ProbeTarget> target;
    if (flags.has("--profile")) {
        const QString name = QString::fromStdString(flags.valueOr("--profile", "")).trimmed();
        if (name.isEmpty()) return usageError("--profile needs a profile name", printCheckUsage);
        const ProfileStore store(flags.has("--store") ? QString::fromStdString(flags.valueOr("--store", ""))
                                                      : ProfileStore::defaultPath());
        const auto loaded = store.load();
        if (!loaded.ok) {
            std::cerr << "error: " << loaded.error.toStdString() << "\n";
            return 2;
        }
        if (!loaded.warning.isEmpty()) std::cerr << "warning: " << loaded.warning.toStdString() << "\n";
        const Profile* profile = findProfile(loaded.profiles, name);
        if (!profile) {
            std::cerr << "error: profile \"" << name.toStdString() << "\" not found in " << store.path().toStdString() << "\n";
            return 2;
        }
        target = profile->check;
        if (timeoutMsOverride) target->timeoutMs = *timeoutMsOverride;
    } else {
        std::string error;
        target = probeTargetFromFlags(flags, "--host", "--port", "--kind", "--timeout-ms", error);
        if (!target) return usageError(error, printCheckUsage);
    }

    QCoreApplication app(argc, argv);
    std::cout << "Checking " << describe(*target).toStdString() << " ..." << std::endl;
    int exitCode = 2;
    Probe* probe = makeProbe(*target, &app);
    QObject::connect(probe, &Probe::finished, &app, [&](const ProbeResult& result) {
        if (result.ready()) {
            std::cout << "Ready: " << result.detail.toStdString();
        } else {
            std::cout << "Not ready: " << statusName(result.status).toStdString() << " (" << result.detail.toStdString() << ")";
        }
        std::cout << " after " << result.elapsedMs << " ms" << std::endl;
        exitCode = result.ready() ? 0 : 2;
        if (result.ready() || !looksLikeTailscale(target->host)) {
            app.quit();
            return;
        }
        // Not ready on a Tailscale host: one more line with what Tailscale shows.
        TailscaleReader* reader = makeTailscaleReader(&app);
        QObject::connect(reader, &TailscaleReader::finished, &app, [&app, host = target->host](const TailscaleStatus& status) {
            const QString line = describeTailscale(status, host);
            if (!line.isEmpty()) std::cout << line.toStdString() << std::endl;
            app.quit();
        });
        reader->start();
    });
    // Start from inside the event loop: a probe that fails synchronously would
    // otherwise call quit() before exec() begins, and exec() would never return.
    QTimer::singleShot(0, &app, [probe] { probe->start(); });
    app.exec();
    return exitCode;
}

int runConnect(int argc, char** argv, const std::vector<std::string>& args) {
    Flags flags;
    std::set<std::string> known = sessionValueFlags();
    known.insert(clientValueFlags().begin(), clientValueFlags().end());
    known.insert("--profile");
    known.insert("--store");
    if (const auto error = parseFlags(args, known, sessionSwitchFlags(), flags)) return usageError(*error, printConnectUsage);
    if (flags.help) {
        printConnectUsage(std::cout);
        return 0;
    }
    if (!flags.positional.empty()) return usageError("unexpected argument '" + flags.positional.front() + "'", printConnectUsage);

    std::string error;
    SessionConfig config;
    SessionFactories factories;
    ClientConfig client;
    QString profileName;
    QString historyPath;  // set for --profile: runs that end ready after a wake are recorded there
    QString runLogPath;   // the same: every run is recorded there
    if (flags.has("--profile")) {
        if (hasCheckOrWakeFlags(flags) || hasClientFlagsBesidesPlay(flags)) {
            return usageError("with --profile only --poll-s, --timeout-s, --app and --quality may be given; the rest comes "
                              "from the profile",
                              printConnectUsage);
        }
        profileName = QString::fromStdString(flags.valueOr("--profile", "")).trimmed();
        if (profileName.isEmpty()) return usageError("--profile needs a name", printConnectUsage);
        const auto computer = loadSavedComputer(flags);
        if (!computer) return 2;
        // Before anything is checked or sent: a computer woken for nothing helps nobody.
        if (!approvedOrExplain(*computer, ProgramNeed::Connect)) return kExitNotApproved;
        const Profile* profile = &computer->profile;
        profileName = profile->name;  // as saved, not as typed
        config = profile->toSessionConfig();
        historyPath = TimingHistory::pathBeside(computer->storePath);
        runLogPath = RunLog::pathBeside(computer->storePath);
        config.learned = TimingHistory(historyPath).learned(profileName);
        Profile chosen = *profile;
        if (!applyPlayFlags(flags, chosen, error)) {
            std::cerr << "error: " << error << "\n";
            return 1;
        }
        client = chosen.client;
        factories = guardedFactories(chosen, computer->approvals);
        if (!applyTimingOverrides(flags, config, error)) return usageError(error, printConnectUsage);
    } else {
        if (flags.has("--store")) return usageError("--store only makes sense together with --profile", printConnectUsage);
        const auto fromFlags = sessionConfigFromFlags(flags, error);
        if (!fromFlags) return usageError(error, printConnectUsage);
        config = *fromFlags;
        const auto clientFromFlags = clientConfigFromFlags(flags, error);
        if (!clientFromFlags) return usageError(error, printConnectUsage);
        // Typed here and now, so nothing in it needs approval.
        client = *clientFromFlags;
        factories.launcher = makeLauncherFactory(client, config.check.host);
        factories.keepAwake = makeSystemKeepAwake;  // the Mac stays awake while connect waits
    }

    QCoreApplication app(argc, argv);
    if (!profileName.isEmpty()) std::cout << "Profile: " << profileName.toStdString() << std::endl;
    // Nobody can be asked here: the run says that another app is open and goes on.
    factories.openApp = [&client, &config, &profileName](const ServerInfo& server) {
        return findOpenApp(server, client, config.check.host, profileName, [] { return readMoonlightFile(); });
    };
    Session session(config, factories);
    int exitCode = 2;
    const QDateTime startedAt = QDateTime::currentDateTimeUtc();
    int interruptedBy = 0;
    Interrupt interrupt;
    // Ending the session also ends a wake command that is still running.
    QObject::connect(&interrupt, &Interrupt::requested, &app, [&](int signal) {
        interruptedBy = signal;
        session.cancel();
        app.quit();
    });
    QObject::connect(&session, &Session::timelineEvent, &app, [](const TimelineEvent& e) {
        std::cout << stamp(e.at) << "  " << e.text.toStdString() << std::endl;
    });
    QObject::connect(&session, &Session::finished, &app, [&](Outcome outcome, const QString& summary) {
        std::cout << "\nResult: " << outcomeName(outcome).toStdString() << "\n" << summary.toStdString() << std::endl;
        // Also when the client then failed: the time is about the computer.
        if ((outcome == Outcome::ReadyAfterWake || outcome == Outcome::LaunchFailed) && !historyPath.isEmpty() &&
            session.wakeToReadyMs()) {
            QString error;
            if (!TimingHistory(historyPath).record(profileName, *session.wakeToReadyMs(), QDateTime::currentDateTimeUtc(), &error)) {
                std::cerr << "warning: could not remember how long this took: " << error.toStdString() << "\n";
            }
        }
        if (!runLogPath.isEmpty()) {
            QString error;
            if (!RunLog(runLogPath).record(makeRunRecord(profileName, startedAt, outcome, summary, session, client), &error)) {
                std::cerr << "warning: could not remember this run: " << error.toStdString() << "\n";
            }
        }
        switch (outcome) {
        case Outcome::ReadyWithoutWake:
        case Outcome::ReadyAfterWake:
        case Outcome::ReadyAfterWaiting: exitCode = 0; break;
        case Outcome::TimedOut: exitCode = 2; break;
        case Outcome::WakeFailed: exitCode = 3; break;
        case Outcome::LaunchFailed: exitCode = 4; break;
        case Outcome::Cancelled: exitCode = Interrupt::exitCode(interruptedBy); break;  // nothing else cancels
        case Outcome::TailscaleOff: exitCode = 6; break;
        }
        // The client is open; the way to the computer may need a moment more,
        // but whatever waits for this command does not wait long for that line.
        if (session.pathPending()) {
            QObject::connect(&session, &Session::pathSettled, &app, &QCoreApplication::quit);
            QTimer::singleShot(kPathWaitMs, &app, &QCoreApplication::quit);
        } else {
            app.quit();
        }
    });
    // Same reason as in runCheck: start only once the event loop is running.
    QTimer::singleShot(0, &app, [&session] { session.start(); });
    app.exec();
    return exitCode;
}

}  // namespace wakedeck::cli
