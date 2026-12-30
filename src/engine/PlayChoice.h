// PlayChoice: what to play this one time. An app and a quality can be picked for
// a single run, in the window, on the command line or in a link, without
// changing the saved computer. Also: which app is already open on the PC.
#pragma once

#include <QString>
#include <QStringList>
#include <functional>
#include <optional>
#include <vector>

#include "Moonlight.h"
#include "OpenApp.h"
#include "Profile.h"

namespace wakedeck {

struct PlayChoice {
    QString app;                     // empty: the computer's own app
    std::optional<QString> quality;  // nullopt: the computer's own choice; empty text: Moonlight's own settings

    bool empty() const { return app.trimmed().isEmpty() && !quality; }
};

using MoonlightReader = std::function<MoonlightReadResult()>;

// The apps to offer for this computer: its own first, then the ones Moonlight
// has saved for the same PC, without the hidden ones. Empty when the computer
// does not open Moonlight.
QStringList playableApps(const Profile& profile, const std::vector<MoonlightHost>& hosts);

struct PlayChoiceResult {
    std::optional<Profile> profile;  // the computer as this one run uses it
    QString error;                   // why the choice is refused, with what can be chosen
};

// The computer with the choice filled in. An app must be the computer's own or
// one Moonlight has saved for that PC; a quality must be one of the computer's.
// `reader` is only asked when Moonlight's list is needed.
PlayChoiceResult applyPlayChoice(const Profile& profile, const PlayChoice& choice, const MoonlightReader& reader);

// Compares the app Sunshine says is open with the one `client` would stream, by
// the ids and names Moonlight has saved. Nothing for a client that does not
// stream, or when there is too little information to tell them apart.
std::optional<OpenApp> findOpenApp(const ServerInfo& server, const ClientConfig& client, const QString& address,
                                   const QString& computerName, const MoonlightReader& reader);

}  // namespace wakedeck
