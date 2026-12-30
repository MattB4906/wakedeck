#include "SavedComputer.h"

#include <iostream>

#include "engine/ProfileStore.h"
#include "engine/ProgramGuard.h"

namespace wakedeck::cli {

std::optional<SavedComputer> loadSavedComputer(const Flags& flags) {
    const ProfileStore store(flags.has("--store") ? QString::fromStdString(flags.valueOr("--store", "")) : ProfileStore::defaultPath());
    const ProfileStore::LoadResult loaded = store.load();
    if (!loaded.ok) {
        std::cerr << "error: " << loaded.error.toStdString() << "\n";
        return std::nullopt;
    }
    if (!loaded.warning.isEmpty()) std::cerr << "warning: " << loaded.warning.toStdString() << "\n";
    const ProgramApprovals approvals(ProgramApprovals::pathBeside(store.path()));
    // What WakeDeck 1.x ran without asking goes on without asking.
    QString why;
    if (!approvals.approveExisting(loaded.schemaVersion, loaded.profiles, &why)) {
        std::cerr << "warning: could not remember the programs your computers already use: " << why.toStdString() << "\n";
    }
    const QString name = QString::fromStdString(flags.valueOr("--profile", "")).trimmed();
    const Profile* profile = findProfile(loaded.profiles, name);
    if (!profile) {
        std::cerr << "error: profile \"" << name.toStdString() << "\" not found in " << store.path().toStdString() << "\n";
        return std::nullopt;
    }
    return SavedComputer{*profile, store.path(), approvals};
}

bool approvedOrExplain(const SavedComputer& computer, ProgramNeed need) {
    const std::vector<ProgramUse> missing = guardedFactories(computer.profile, computer.approvals).unapproved(need);
    if (missing.empty()) return true;
    std::cerr << "error: " << approvalRefusal(missing).toStdString() << "\n";
    return false;
}

}  // namespace wakedeck::cli
