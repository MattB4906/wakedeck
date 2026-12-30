// ProgramGuard: the one place that decides whether a saved computer may run a
// program on this Mac. The app, a wakedeck:// link, the Dock, Connect on Launch
// and the command line all get the parts of a run from guardedFactories(), and
// the waker and the launcher made there look at the approvals again right before
// they start anything. A program that is not approved is never started: they
// fail with approvalRefusal() instead.
//
// SessionFactories::unapproved answers the same question before a run begins, so
// that the user is asked first, instead of after the computer has been woken.
#pragma once

#include <QString>
#include <vector>

#include "ProgramApprovals.h"
#include "ProgramUse.h"
#include "Session.h"

namespace wakedeck {

// The programs of this computer that `need` would run.
std::vector<ProgramUse> programsFor(const Profile& profile, ProgramNeed need);

// What is not approved, in full, and how to approve it.
QString approvalRefusal(const std::vector<ProgramUse>& uses);

// The real parts of a run for a saved computer: its wake routes, its client and
// the hold that keeps the Mac awake.
SessionFactories guardedFactories(const Profile& profile, const ProgramApprovals& approvals);

}  // namespace wakedeck
