#include "PlayChoice.h"

namespace wakedeck {
namespace {

MoonlightReadResult readHosts(const MoonlightReader& reader) {
    return reader ? reader() : MoonlightReadResult{};
}

bool sameApp(const QString& a, const QString& b) {
    return a.trimmed().compare(b.trimmed(), Qt::CaseInsensitive) == 0;
}

// Fills in the app; the reason when it is refused, otherwise empty.
QString chooseApp(Profile& profile, const QString& app, const MoonlightReader& reader) {
    ClientConfig& client = profile.client;
    if (client.preset != ClientConfig::Preset::Moonlight) {
        return QStringLiteral("\"%1\" does not open Moonlight, so no app can be chosen for it.").arg(profile.name);
    }
    if (!validStreamArgument(app)) return QStringLiteral("Choose a Moonlight app whose name does not start with a dash.");
    if (client.streams() && sameApp(app, client.appName)) return {};
    const MoonlightReadResult saved = readHosts(reader);
    // Unknown until the PC has answered: its uniqueId. Its address and name must do.
    const MoonlightHost* host = findMoonlightHost(saved.hosts, QString(), profile.check.host, profile.name);
    if (const MoonlightApp* known = host ? moonlightAppByName(*host, app) : nullptr) {
        client.launchMode = QStringLiteral("stream");
        client.appName = known->name;
        return {};
    }
    const QStringList apps = playableApps(profile, saved.hosts);
    QString why = QStringLiteral("\"%1\" is not one of the apps known for \"%2\".").arg(app, profile.name);
    if (!apps.isEmpty()) why += QStringLiteral(" Known apps: %1.").arg(apps.join(QStringLiteral(", ")));
    if (!host || host->appList.empty()) {
        why += QStringLiteral(" Moonlight has no saved list for this PC: open Moonlight once and select the PC.");
    }
    return why;
}

QString chooseQuality(Profile& profile, const QString& quality) {
    ClientConfig& client = profile.client;
    if (quality.isEmpty()) {
        client.quality.clear();
        return {};
    }
    if (const StreamQuality* known = client.findQuality(quality)) {
        client.quality = known->name;
        return {};
    }
    if (client.qualities.empty()) return QStringLiteral("\"%1\" has no saved qualities.").arg(profile.name);
    QStringList names;
    for (const StreamQuality& each : client.qualities) names << each.name;
    return QStringLiteral("\"%1\" is not one of the qualities of \"%2\". Its qualities: %3.")
        .arg(quality, profile.name, names.join(QStringLiteral(", ")));
}

}  // namespace

QStringList playableApps(const Profile& profile, const std::vector<MoonlightHost>& hosts) {
    if (profile.client.preset != ClientConfig::Preset::Moonlight) return {};
    QStringList apps;
    if (profile.client.streams() && validStreamArgument(profile.client.appName)) apps << profile.client.appName;
    if (const MoonlightHost* host = findMoonlightHost(hosts, QString(), profile.check.host, profile.name)) {
        for (const QString& app : host->apps) {
            if (validStreamArgument(app) && !apps.contains(app, Qt::CaseInsensitive)) apps << app;
        }
    }
    return apps;
}

PlayChoiceResult applyPlayChoice(const Profile& profile, const PlayChoice& choice, const MoonlightReader& reader) {
    Profile chosen = profile;
    const QString app = choice.app.trimmed();
    QString error;
    if (!app.isEmpty()) error = chooseApp(chosen, app, reader);
    if (error.isEmpty() && choice.quality) error = chooseQuality(chosen, choice.quality->trimmed());
    if (error.isEmpty() && chosen.client.streams() && !validStreamArgument(chosen.client.appName)) {
        error = clientConfigError(chosen.client);
    }
    if (!error.isEmpty()) return {std::nullopt, error};
    return {std::move(chosen), QString()};
}

std::optional<OpenApp> findOpenApp(const ServerInfo& server, const ClientConfig& client, const QString& address,
                                   const QString& computerName, const MoonlightReader& reader) {
    const int id = server.currentGame.value_or(0);
    if (id == 0 || !client.streams()) return std::nullopt;
    const MoonlightReadResult saved = readHosts(reader);
    const MoonlightHost* host = findMoonlightHost(saved.hosts, server.uniqueId, address, computerName);
    if (!host) return std::nullopt;
    const MoonlightApp* requested = moonlightAppByName(*host, client.appName);
    const MoonlightApp* current = moonlightAppById(*host, id);
    // Sunshine can assign a new id. If we have both names we can still
    // recognise the same app, even when a stale entry comes first.
    if (requested && requested->id == id) return std::nullopt;
    if (current && sameApp(current->name, client.appName)) return std::nullopt;
    if (!current && (!requested || !requested->id)) return std::nullopt;

    OpenApp open;
    open.id = id;
    open.requested = client.appName;
    if (current) {
        open.name = current->name;
        // Moonlight takes the first app with a name: with two of the same name,
        // that must be the one that is open.
        const MoonlightApp* byName = moonlightAppByName(*host, current->name);
        open.canResume = byName && byName->id == current->id && validStreamArgument(current->name);
    }
    return open;
}

}  // namespace wakedeck
