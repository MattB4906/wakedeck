#include "ProgramGuard.h"

#include <QStringList>
#include <QTimer>
#include <utility>

#include "ClientLauncher.h"

namespace wakedeck {
namespace {

std::vector<ProgramUse> notApproved(const ProgramApprovals& approvals, const std::vector<ProgramUse>& uses) {
    std::vector<ProgramUse> missing;
    for (const ProgramUse& use : uses) {
        if (!approvals.isApproved(use)) missing.push_back(use);
    }
    return missing;
}

std::vector<ProgramUse> wakePrograms(const WakeConfig& wake) {
    std::vector<ProgramUse> uses;
    if (const auto use = wakeProgram(wake)) uses.push_back(*use);
    if (const auto use = backupWakeProgram(wake)) uses.push_back(*use);
    return uses;
}

// Stand in for a waker and a launcher that must not run: they only say why.
class RefusedWaker final : public Waker {
public:
    RefusedWaker(QString why, QObject* parent) : Waker(parent), why_(std::move(why)) {}
    void start() override {
        QTimer::singleShot(0, this, [this] {
            WakeResult result;
            result.commandsTotal = 1;
            result.summary = why_;
            result.errors << why_;
            conclude(std::move(result));
        });
    }

private:
    QString why_;
};

class RefusedLauncher final : public Launcher {
public:
    RefusedLauncher(QString why, QObject* parent) : Launcher(parent), why_(std::move(why)) {}
    void start() override {
        QTimer::singleShot(0, this, [this] { emit finished(false, why_); });
    }

private:
    QString why_;
};

}  // namespace

std::vector<ProgramUse> programsFor(const Profile& profile, ProgramNeed need) {
    std::vector<ProgramUse> uses;
    if (need != ProgramNeed::Open && profile.wake) uses = wakePrograms(*profile.wake);
    if (need != ProgramNeed::Wake) {
        if (const auto use = clientProgram(profile.client)) uses.push_back(*use);
    }
    return uses;
}

QString approvalRefusal(const std::vector<ProgramUse>& uses) {
    QStringList lines;
    lines << (uses.size() == 1 ? QStringLiteral("This computer runs a program on this Mac that you have not approved, so it was not started:")
                               : QStringLiteral("This computer runs programs on this Mac that you have not approved, so they were not started:"));
    for (const ProgramUse& use : uses) lines << QStringLiteral("- ") + describe(use);
    // A placeholder, not the name: a name from someone else's file does not belong in a command to paste.
    lines << QStringLiteral("If you know and want this, start the computer in the WakeDeck app and choose Allow, or run: "
                            "wakedeck-cli profile approve <name>");
    return lines.join(QLatin1Char('\n'));
}

SessionFactories guardedFactories(const Profile& profile, const ProgramApprovals& approvals) {
    SessionFactories factories;
    factories.keepAwake = makeSystemKeepAwake;
    factories.unapproved = [profile, approvals](ProgramNeed need) { return notApproved(approvals, programsFor(profile, need)); };
    // Both look at what they are about to run, not at what was asked about before.
    factories.waker = [approvals](const WakeConfig& wake, QObject* parent) -> Waker* {
        const std::vector<ProgramUse> missing = notApproved(approvals, wakePrograms(wake));
        if (!missing.empty()) return new RefusedWaker(approvalRefusal(missing), parent);
        return makeWaker(wake, parent);
    };
    factories.launcher = [client = profile.client, approvals, launcher = makeLauncherFactory(profile.client, profile.check.host)](
                             QObject* parent) -> Launcher* {
        std::vector<ProgramUse> uses;
        if (const auto use = clientProgram(client)) uses.push_back(*use);
        const std::vector<ProgramUse> missing = notApproved(approvals, uses);
        if (!missing.empty()) return new RefusedLauncher(approvalRefusal(missing), parent);
        return launcher(parent);
    };
    return factories;
}

}  // namespace wakedeck
