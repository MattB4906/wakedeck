// OpenApp: the PC is ready, but another app than the one this run was going to
// stream is still open on it. Plain values, shared by Session, which finds out,
// and whoever asks the user. PlayChoice.h has the function that compares.
#pragma once

#include <QString>
#include <functional>
#include <optional>

#include "ProbeResult.h"

namespace wakedeck {

struct OpenApp {
    int id = 0;            // as Sunshine reports it
    QString name;          // empty: Moonlight has not saved an app with this id
    QString requested;     // the app this run was going to stream
    bool canResume = false;  // Moonlight can be told to stream it by its name

    // "\"Steam\"", or "another app" when its name is not known.
    QString shownName() const { return name.isEmpty() ? QStringLiteral("another app") : QStringLiteral("\"%1\"").arg(name); }
};

enum class OpenAppAnswer {
    Resume,         // stream the app that is open
    OpenRequested,  // go on; Moonlight asks before it closes the other app
    Cancel
};

// The other app that is open, or nothing when there is none, when it is the
// requested one, or when it cannot be told.
using OpenAppFinder = std::function<std::optional<OpenApp>(const ServerInfo& server)>;

}  // namespace wakedeck
