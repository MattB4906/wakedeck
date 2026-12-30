// Moonlight: reads Moonlight's preferences file to import configured hosts.
// Supports both macOS NativeFormat (.plist) and IniFormat (.ini, .conf).
// Moonlight's own certificate and private key ("certificate", "key") are in the
// same file; WakeDeck never asks for them.
#pragma once

#include <QByteArray>
#include <QSettings>
#include <QString>
#include <QStringList>
#include <optional>
#include <vector>

#include "core/MacAddress.h"
#include "engine/Profile.h"

namespace wakedeck {

// One app of a PC as Moonlight saved it.
struct MoonlightApp {
    std::optional<int> id;  // what Sunshine reports as currentGame; empty when none is saved
    QString name;
    bool hidden = false;  // hidden by the user in Moonlight: do not offer it
};

struct MoonlightHost {
    QString name;
    // Identifies the PC: Sunshine's uniqueId, except that later versions of
    // Moonlight may save something else. Compare it, never take it apart.
    QString uuid;
    // A certificate of the PC is saved, so it was paired at some point. It may
    // have forgotten this Mac since. The certificate itself is not kept here.
    bool serverCertificateSaved = false;
    QString manualAddress;
    int manualPort = 0;
    QString localAddress;
    int localPort = 0;
    QString remoteAddress;
    int remotePort = 0;
    std::optional<MacAddress> mac;
    QStringList apps;                  // the names to offer: without the hidden ones
    std::vector<MoonlightApp> appList;  // every saved app that has a name, hidden ones included

    QString preferredHost() const;
    int preferredPort() const;
    Profile toProfile() const;
};

struct MoonlightReadResult {
    bool ok = false;
    QString error;
    std::vector<MoonlightHost> hosts;
};

// Returns $WAKEDECK_MOONLIGHT_PLIST if set; otherwise
// ~/Library/Preferences/com.moonlight-stream.Moonlight.plist.
QString defaultMoonlightPrefsPath();

// Reads hosts from QSettings (hosts array, or hostsbackup if hosts is empty).
MoonlightReadResult readMoonlightSettings(QSettings& settings, const QString& source = QString());

// Opens the given file (NativeFormat for .plist, IniFormat for .ini/.conf) and reads its hosts.
MoonlightReadResult readMoonlightFile(const QString& path = defaultMoonlightPrefsPath());

// One app Moonlight has saved, and the name of the PC it belongs to.
struct MoonlightAppChoice {
    QString app;
    QString host;
};

// The apps the editor's "Choose from Moonlight…" offers. Hosts whose manual,
// local or remote address equals checkHost, or whose name equals computerName
// (both case-insensitive, trimmed): only their apps, *matched = true. No such
// host: every host's apps, *matched = false. Order as saved; no duplicate app
// within a host.
std::vector<MoonlightAppChoice> moonlightAppChoices(const std::vector<MoonlightHost>& hosts, const QString& checkHost,
                                                    const QString& computerName, bool* matched = nullptr);

// The saved host for a PC: by its uniqueId, or else by one of its addresses, or
// else by its name; case and surrounding spaces do not matter, and an empty
// value matches nothing. nullptr when there is none.
const MoonlightHost* findMoonlightHost(const std::vector<MoonlightHost>& hosts, const QString& uniqueId,
                                       const QString& address, const QString& name);

// The app with this id, for ServerInfo::currentGame; nullptr for 0 (nothing is
// open) and for an app Moonlight has not saved.
const MoonlightApp* moonlightAppById(const MoonlightHost& host, int id);
// The app with this name, ignoring case as Moonlight does.
const MoonlightApp* moonlightAppByName(const MoonlightHost& host, const QString& name);

}  // namespace wakedeck
