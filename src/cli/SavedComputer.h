// SavedComputer: what `connect`, `wake` and `launch` do first with --profile:
// load the store, find the computer, and make sure it runs no program that the
// user has not approved.
#pragma once

#include <QString>
#include <optional>

#include "Flags.h"
#include "engine/Profile.h"
#include "engine/ProgramApprovals.h"
#include "engine/ProgramUse.h"

namespace wakedeck::cli {

constexpr int kExitNotApproved = 7;

struct SavedComputer {
    Profile profile;
    QString storePath;
    ProgramApprovals approvals;
};

// The computer named by --profile, from --store or the usual file. Prints why
// and returns nothing (exit code 2) when there is none.
std::optional<SavedComputer> loadSavedComputer(const Flags& flags);

// False, after printing which programs and how to approve them, when `need`
// would run one that is not approved (exit code kExitNotApproved).
bool approvedOrExplain(const SavedComputer& computer, ProgramNeed need);

}  // namespace wakedeck::cli
