// RunRecorder: turns the end of a run into the line the run log keeps. Shared
// by the app, `connect` and the wake test, so all three write the same thing.
#pragma once

#include <QDateTime>
#include <QString>

#include "Profile.h"
#include "RunLog.h"
#include "Session.h"

namespace wakedeck {

RunOutcome runOutcomeFor(Outcome outcome);

// "Desktop" for a stream, "Moonlight", or the name of a custom program; empty
// when the computer has no client.
QString openedAppName(const ClientConfig& client);

// Call it when the session has finished, while it still exists. `client`: what
// the run would have opened; it is noted only when it did open.
RunRecord makeRunRecord(const QString& computer, const QDateTime& startedAt, Outcome outcome, const QString& summary,
                        const Session& session, const ClientConfig& client = {});

}  // namespace wakedeck
