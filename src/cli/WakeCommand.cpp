#include "WakeCommand.h"

#include <QCoreApplication>
#include <QObject>
#include <QTimer>
#include <algorithm>
#include <iostream>
#include <memory>
#include <optional>
#include <set>

#include "Flags.h"
#include "Interrupt.h"
#include "SavedComputer.h"
#include "SessionFlags.h"
#include "engine/HomeRoutes.h"
#include "engine/ProgramGuard.h"
#include "engine/QtWaker.h"
#include "engine/Tailscale.h"

namespace wakedeck::cli {
namespace {

void printRoutes(const WakeConfig& wake) {
    std::cout << "Main route    " << describe(wake).toStdString() << "\n";
    if (const auto backup = wake.backupConfig()) std::cout << "Backup route  " << describe(*backup).toStdString() << "\n";
}

int printResult(const Waker& waker, bool ok, const QString& summary) {
    const std::optional<WakeResult>& result = waker.result();
    const bool all = ok && (!result || result->allSent());
    std::cout << (all ? "Wake request sent: " : ok ? "Wake request partly sent: " : "Wake request failed: ") << summary.toStdString() << "\n";
    if (ok) {
        std::cout << "This confirms " << wakeConfirms(result.value_or(WakeResult{1, 1, summary, {}, 0, 0})).toStdString() << ".\n"
                  << "Check the service you need (for example Sunshine) before connecting.\n";
    }
    std::cout.flush();
    return all ? 0 : 3;
}

}  // namespace

bool isRouteWake(const std::vector<std::string>& args) {
    return std::any_of(args.begin(), args.end(), [](const std::string& word) {
        return word == "--profile" || word == "--store" || word == "--home-device" || word.rfind("--wake-", 0) == 0 ||
               word.rfind("--backup-", 0) == 0;
    });
}

void printRouteWakeUsage(std::ostream& out) {
    out << "  wakedeck-cli wake --profile <name> [--store <file>] [--dry-run]\n"
           "  wakedeck-cli wake --wake-command <program> [--wake-args \"<arguments>\"] [--wake-timeout-s 20]\n"
           "                    [--mac <address>] [a backup] [--home-device <name>] [--dry-run]\n"
           "  wakedeck-cli wake --mac <address> --to <host>|--local-networks [a backup] [--home-device <name>] ...\n"
           "\n"
           "  A backup is tried at the same time as the main route:\n"
           "    --backup-to <host>|--backup-local-networks [--backup-mac <address>] [--backup-ports 9,7]\n"
           "    --backup-command <program> [--backup-args \"<arguments>\"] [--backup-timeout-s 20]\n";
}

int runRouteWake(int argc, char** argv, const std::vector<std::string>& args) {
    const auto usage = [](std::ostream& out) {
        out << "Usage:\n";
        printRouteWakeUsage(out);
        out << "See wakedeck-cli wake --help.\n";
    };
    // Every way to wake that `connect` knows, without what is about waiting and checking.
    std::set<std::string> valued = {"--profile", "--store"};
    for (const std::string& flag : sessionValueFlags()) {
        if (flag.rfind("--check", 0) == 0 || flag == "--probe-timeout-ms" || flag == "--poll-s" || flag == "--timeout-s" ||
            flag == "--resend-s") {
            continue;
        }
        valued.insert(flag);
    }
    std::set<std::string> switches = sessionSwitchFlags();
    switches.insert("--dry-run");
    Flags flags;
    if (const auto error = parseFlags(args, valued, switches, flags)) return usageError(*error, usage);
    if (!flags.positional.empty()) return usageError("unexpected argument '" + flags.positional.front() + "'", usage);

    std::optional<WakeConfig> wake;
    WakerFactory makeRoutes = makeWaker;  // what is typed here needs no approval
    if (flags.has("--profile")) {
        if (hasCheckOrWakeFlags(flags)) return usageError("with --profile the ways to wake come from the profile", usage);
        const auto computer = loadSavedComputer(flags);
        if (!computer) return 2;
        if (!computer->profile.wake) {
            std::cerr << "error: profile \"" << computer->profile.name.toStdString() << "\" has waking switched off\n";
            return 2;
        }
        std::cout << "Profile: " << computer->profile.name.toStdString() << std::endl;
        if (!flags.has("--dry-run") && !approvedOrExplain(*computer, ProgramNeed::Wake)) return kExitNotApproved;
        wake = computer->profile.wake;
        makeRoutes = guardedFactories(computer->profile, computer->approvals).waker;
    } else {
        std::string error;
        if (flags.has("--store")) return usageError("--store only makes sense together with --profile", usage);
        if (!wakeConfigFromFlags(flags, wake, error)) return usageError(error, usage);
        if (!wake) return usageError("a way to wake the computer is required: --mac with --to, or --wake-command", usage);
    }

    printRoutes(*wake);
    if (flags.has("--dry-run")) {
        std::cout << "\nDry run: nothing was sent and no program was started.\n";
        return 0;
    }

    QCoreApplication app(argc, argv);
    Interrupt interrupt;
    int exitCode = 3;
    std::unique_ptr<Waker> waker(makeRoutes(*wake, nullptr));
    QObject::connect(waker.get(), &Waker::finished, &app, [&](bool ok, const QString& summary) {
        exitCode = printResult(*waker, ok, summary);
        app.quit();
    });
    QObject::connect(&interrupt, &Interrupt::requested, &app, [&](int signal) {
        waker.reset();  // ends a wake command that is still running
        std::cout << "Stopped." << std::endl;
        exitCode = Interrupt::exitCode(signal);
        app.quit();
    });
    const auto send = [&waker] {
        if (waker) waker->start();
    };
    if (wake->homeDevice.isEmpty()) {
        QTimer::singleShot(0, &app, send);
    } else {
        // Only to tell the user; the request goes out in any case.
        TailscaleReader* reader = makeTailscaleReader(&app);
        QObject::connect(reader, &TailscaleReader::finished, &app, [&](const TailscaleStatus& status) {
            const auto route = homeRouteOf(status, *wake);
            const QString problem = route ? describeHomeProblem(*route) : QString();
            if (!problem.isEmpty()) std::cout << problem.toStdString() << "; sending it anyway" << std::endl;
            send();
        });
        QTimer::singleShot(0, reader, [reader] { reader->start(); });
    }
    app.exec();
    return exitCode;
}

}  // namespace wakedeck::cli
