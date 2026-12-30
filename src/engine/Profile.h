// Profile: one saved computer, how to wake it, what to check and what to open.
// A plain value type plus its JSON form. Nothing here touches the disk; that is
// ProfileStore's job.
#pragma once

#include <QJsonObject>
#include <QString>
#include <QStringList>
#include <optional>
#include <vector>

#include "QtWaker.h"
#include "ServiceProbe.h"
#include "Session.h"

namespace wakedeck {

// Which client to open once the service is ready. Milestone 4 adds the code
// that locates and launches it; the settings are stored from Milestone 3 on.
// One named set of stream settings, picked by hand before playing. 0 and
// "default" leave that setting to Moonlight.
struct StreamQuality {
    QString name;
    int width = 0;  // width and height together, or both 0
    int height = 0;
    int fps = 0;
    int bitrateKbps = 0;
    QString hdr = QStringLiteral("default");    // "default", "on" or "off"
    QString codec = QStringLiteral("default");  // "default", "auto", "H.264", "HEVC" or "AV1"
};
QString describe(const StreamQuality& quality);  // "1920x1080, 60 fps, 20000 kbps, HDR off, codec auto"

struct ClientConfig {
    static constexpr int kMaxQualities = 12;
    enum class Preset { None, Moonlight, Custom };
    Preset preset = Preset::None;
    QString path;                                 // executable or .app; empty lets Moonlight be found automatically
    QString launchMode = QStringLiteral("open");  // Moonlight: "open" or "stream"
    QString appName;                              // Moonlight: app to stream when launchMode is "stream"
    QStringList arguments;                        // Custom: arguments; "{host}" is replaced by the check host
    std::vector<StreamQuality> qualities;         // Moonlight in stream mode: the settings to pick from
    QString quality;                              // the picked one's name; empty: Moonlight's own settings
    QString sshUser;                              // user name for a Terminal connection to the computer, or empty

    bool streams() const { return preset == Preset::Moonlight && launchMode == QLatin1String("stream"); }
    // Names are compared trimmed and without regard to case; nullptr when there is none.
    const StreamQuality* findQuality(const QString& name) const;
    const StreamQuality* selectedQuality() const { return findQuality(quality); }
};

QString presetName(ClientConfig::Preset preset);  // "none", "moonlight", "custom"
std::optional<ClientConfig::Preset> presetFromName(const QString& name);
QString describe(const ClientConfig& client);  // "Moonlight, stream \"Desktop\"" / "none"

// A host or application name is a positional argument, never a Moonlight option.
bool validStreamArgument(const QString& value);

// The one set of rules for a consistent client, used for JSON and for the
// command line alike. Empty when the configuration is fine, otherwise the reason.
QString clientConfigError(const ClientConfig& client);

struct Profile {
    // 2 (WakeDeck 1.2): wake.destinationMode and wake.resendSeconds. Version 1
    // files load with their defaults ("address", 15 s).
    // 3 (WakeDeck 2.0): wake.method "command", wake.homeDevice, wake.backup,
    // client.qualities, client.quality, client.sshUser. Older files load with
    // none of them. New fields go inside existing objects, so an older WakeDeck
    // says "written by a newer WakeDeck" instead of "unknown field".
    static constexpr int kSchemaVersion = 3;

    QString name;
    QString notes;
    ProbeTarget check;
    std::optional<WakeConfig> wake;  // std::nullopt: never send a wake request
    int pollIntervalMs = 3000;
    int overallTimeoutMs = 120000;
    ClientConfig client;

    SessionConfig toSessionConfig() const;
};

// The JSON form carries "schemaVersion" so future versions can convert old files.
QJsonObject toJson(const Profile& profile);

// Validates every field; on failure returns std::nullopt and a readable reason.
std::optional<Profile> profileFromJson(const QJsonObject& json, QString* error);

// Profile names are compared trimmed and without regard to case.
bool sameProfileName(const QString& a, const QString& b);
const Profile* findProfile(const std::vector<Profile>& profiles, const QString& name);
bool removeProfile(std::vector<Profile>& profiles, const QString& name);
void upsertProfile(std::vector<Profile>& profiles, Profile profile);  // replaces one with the same name

// Suggests a unique name for duplicating `sourceName`:
// strips a trailing " Copy" or " Copy <N>" stem if present, then tries
// "<Stem> Copy", "<Stem> Copy 2", "<Stem> Copy 3", ... until unused.
QString suggestedDuplicateName(const std::vector<Profile>& existing, const QString& sourceName);

// Moves the named profile to targetIndex (clamped to profiles.size() - 1),
// preserving the relative order of all other profiles. Returns false if not found.
bool moveProfile(std::vector<Profile>& profiles, const QString& name, std::size_t targetIndex);

}  // namespace wakedeck
