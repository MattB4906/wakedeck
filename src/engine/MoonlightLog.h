// MoonlightLog: finds the log of one Moonlight start. Moonlight for macOS writes
// /tmp/Moonlight-<seconds since 1970 when it started>.log and keeps the last few.
// WakeDeck only points to the file; it never reads it.
#pragma once

#include <QDateTime>
#include <QString>

namespace wakedeck {

constexpr const char* kMoonlightLogFolder = "/tmp";

// The log of the Moonlight that was opened at about `openedAt`; empty when there
// is none. /tmp is shared, so only a plain file that belongs to this user counts.
QString findMoonlightLog(const QDateTime& openedAt, const QString& folder = QString::fromLatin1(kMoonlightLogFolder));

}  // namespace wakedeck
