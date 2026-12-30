// Outside: the few things the window's buttons open outside WakeDeck, always
// because the user clicked: a web page, the Finder, the Tailscale app. Behind
// functions, so tests see what would be opened and nothing is.
#pragma once

#include <QString>
#include <QUrl>
#include <functional>

#include "engine/Profile.h"

namespace wakedeck::app {

struct Outside {
    std::function<bool(const QUrl& url)> open;
    std::function<void(const QString& path)> showInFinder;
    std::function<QString()> tailscaleApp;  // its path on this Mac; empty: not there
    std::function<bool(const Profile&)> clientMissing;  // see isClientMissing()
};
// The real ones. On another Qt platform than cocoa (the tests) nothing opens.
Outside systemOutside();

inline const QUrl kMoonlightPage{QStringLiteral("https://moonlight-stream.org")};
inline const QUrl kLatestVersionPage{QStringLiteral("https://github.com/MattB4906/wakedeck/releases/latest")};

}  // namespace wakedeck::app
