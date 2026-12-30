#include "Profile.h"

#include <QDir>
#include <QJsonArray>
#include <QJsonValue>
#include <QRegularExpression>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <initializer_list>
#include <limits>

#include "ArgumentText.h"

namespace wakedeck {
namespace {

// A mistyped field name would otherwise be ignored and silently replaced by
// the default, so every object may contain only the fields it is known for.
bool onlyKnownFields(const QJsonObject& object, std::initializer_list<const char*> known, const QString& where,
                     QString* error) {
    for (const QString& key : object.keys()) {
        bool found = false;
        for (const char* name : known) {
            if (key == QLatin1String(name)) {
                found = true;
                break;
            }
        }
        if (!found) {
            *error = QStringLiteral("%1 has an unknown field \"%2\"").arg(where, key);
            return false;
        }
    }
    return true;
}

// Reads an optional whole-number field with bounds; absent means `fallback`.
std::optional<int> intField(const QJsonObject& object, const char* key, int fallback, int min, int max,
                            const QString& where, QString* error) {
    if (!object.contains(QLatin1String(key))) return fallback;
    const QJsonValue value = object.value(QLatin1String(key));
    const double number = value.toDouble();
    if (!value.isDouble() || number != std::floor(number) || number < min || number > max) {
        *error = QStringLiteral("%1.%2 must be a whole number from %3 to %4").arg(where, QLatin1String(key)).arg(min).arg(max);
        return std::nullopt;
    }
    return static_cast<int>(number);
}

// Reads an optional string field; absent means `fallback`.
std::optional<QString> stringField(const QJsonObject& object, const char* key, const QString& fallback,
                                   const QString& where, QString* error) {
    if (!object.contains(QLatin1String(key))) return fallback;
    const QJsonValue value = object.value(QLatin1String(key));
    if (!value.isString()) {
        *error = QStringLiteral("%1.%2 must be text").arg(where, QLatin1String(key));
        return std::nullopt;
    }
    return value.toString();
}

// Reads an optional list of text values; absent means empty.
std::optional<QStringList> textListField(const QJsonObject& object, const char* key, const QString& where, QString* error) {
    QStringList list;
    if (!object.contains(QLatin1String(key))) return list;
    const QJsonValue value = object.value(QLatin1String(key));
    bool ok = value.isArray();
    for (const QJsonValue& entry : value.toArray()) {
        ok = ok && entry.isString();
        list << entry.toString();
    }
    if (!ok) {
        *error = QStringLiteral("%1.%2 must be a list of text values").arg(where, QLatin1String(key));
        return std::nullopt;
    }
    return list;
}

std::optional<ProbeTarget> checkFromJson(const QJsonValue& value, QString* error) {
    if (!value.isObject()) {
        *error = QStringLiteral("check must be an object with at least a host");
        return std::nullopt;
    }
    const QJsonObject object = value.toObject();
    const QString where = QStringLiteral("check");
    if (!onlyKnownFields(object, {"kind", "host", "port", "timeoutMs"}, where, error)) return std::nullopt;
    ProbeTarget target;

    const auto host = stringField(object, "host", QString(), where, error);
    if (!host) return std::nullopt;
    target.host = host->trimmed();
    if (target.host.isEmpty()) {
        *error = QStringLiteral("check.host is required");
        return std::nullopt;
    }
    const auto kind = stringField(object, "kind", QStringLiteral("sunshine"), where, error);
    if (!kind) return std::nullopt;
    if (*kind == QLatin1String("sunshine")) {
        target.kind = ProbeKind::Sunshine;
    } else if (*kind == QLatin1String("tcp")) {
        target.kind = ProbeKind::Tcp;
    } else {
        *error = QStringLiteral("check.kind must be \"sunshine\" or \"tcp\"");
        return std::nullopt;
    }
    const auto port = intField(object, "port", 47989, 1, 65535, where, error);
    if (!port) return std::nullopt;
    target.port = static_cast<quint16>(*port);
    const auto timeout = intField(object, "timeoutMs", 2000, 100, 60000, where, error);
    if (!timeout) return std::nullopt;
    target.timeoutMs = *timeout;
    return target;
}

// A field that belongs to the other method would silently do nothing.
bool noFieldsOf(const QJsonObject& object, std::initializer_list<const char*> fields, const char* method,
                const QString& where, QString* error) {
    for (const char* field : fields) {
        if (!object.contains(QLatin1String(field))) continue;
        *error = QStringLiteral("%1.%2 is only used with the method \"%3\"").arg(where, QLatin1String(field), QLatin1String(method));
        return false;
    }
    return true;
}

bool readMac(const QJsonObject& object, const QString& where, WakeRoute& route, QString* error) {
    const auto text = stringField(object, "mac", QString(), where, error);
    if (!text) return false;
    route.mac = MacAddress::parse(text->toStdString());
    if (route.mac) return true;
    *error = QStringLiteral("%1.mac is not a valid MAC address (example: 00:00:5E:00:53:2A)").arg(where);
    return false;
}

bool readCommandRoute(const QJsonObject& object, const QString& where, WakeRoute& route, QString* error) {
    if (!noFieldsOf(object, {"destination", "destinationMode", "ports", "repeat", "intervalMs"}, "magicPacket", where, error)) {
        return false;
    }
    // Not needed to run the command, but a magic packet backup can use it.
    if (object.contains(QLatin1String("mac")) && !readMac(object, where, route, error)) return false;
    const auto program = stringField(object, "program", QString(), where, error);
    if (!program) return false;
    const auto arguments = textListField(object, "arguments", where, error);
    if (!arguments) return false;
    const auto timeout = intField(object, "timeoutSeconds", WakeRoute::kDefaultTimeoutSeconds, 1,
                                  WakeRoute::kMaxTimeoutSeconds, where, error);
    if (!timeout) return false;
    route.program = *program;
    route.arguments = *arguments;
    route.timeoutSeconds = *timeout;
    const QString problem = wakeCommandError(route.program, route.arguments, route.timeoutSeconds);
    if (!problem.isEmpty()) *error = QStringLiteral("%1.program: %2").arg(where, problem);
    return problem.isEmpty();
}

bool readPacketRoute(const QJsonObject& object, const QString& where, bool macRequired, WakeRoute& route, QString* error) {
    if (!noFieldsOf(object, {"program", "arguments", "timeoutSeconds"}, "command", where, error)) return false;
    if ((macRequired || object.contains(QLatin1String("mac"))) && !readMac(object, where, route, error)) return false;

    const auto modeText = stringField(object, "destinationMode", QStringLiteral("address"), where, error);
    if (!modeText) return false;
    if (*modeText == QLatin1String("localNetworks")) {
        route.destinationMode = WakeDestination::LocalNetworks;
    } else if (*modeText != QLatin1String("address")) {
        *error = QStringLiteral("%1.destinationMode must be \"address\" or \"localNetworks\"").arg(where);
        return false;
    }

    WakeTarget& target = route.target;
    const auto destination = stringField(object, "destination", QString(), where, error);
    if (!destination) return false;
    target.destination = destination->trimmed().toStdString();
    if (route.destinationMode == WakeDestination::Address && target.destination.empty()) {
        *error = QStringLiteral("%1.destination is required (an address or host name)").arg(where);
        return false;
    }
    if (route.destinationMode == WakeDestination::LocalNetworks) {
        // Not used in this mode. A destination left over from a hand edit that only
        // changed the mode is ignored and written back empty, rather than losing
        // the whole profile.
        target.destination.clear();
    }
    if (object.contains(QLatin1String("ports"))) {
        const QJsonValue ports = object.value(QLatin1String("ports"));
        if (!ports.isArray() || ports.toArray().isEmpty()) {
            *error = QStringLiteral("%1.ports must be a non-empty list of port numbers").arg(where);
            return false;
        }
        target.ports.clear();
        for (const QJsonValue& entry : ports.toArray()) {
            const double number = entry.toDouble();
            if (!entry.isDouble() || number != std::floor(number) || number < 1 || number > 65535) {
                *error = QStringLiteral("%1.ports entries must be whole numbers from 1 to 65535").arg(where);
                return false;
            }
            target.ports.push_back(static_cast<std::uint16_t>(number));
        }
    }
    const auto repeat = intField(object, "repeat", 5, 1, 100, where, error);
    if (!repeat) return false;
    target.repeat = static_cast<unsigned>(*repeat);
    const auto interval = intField(object, "intervalMs", 100, 0, 10000, where, error);
    if (!interval) return false;
    target.interval = std::chrono::milliseconds(*interval);
    return true;
}

// The fields both the main route and the backup have.
std::optional<WakeRoute> routeFromJson(const QJsonObject& object, const QString& where, bool macRequired, QString* error) {
    WakeRoute route;
    const auto method = stringField(object, "method", QStringLiteral("magicPacket"), where, error);
    if (!method) return std::nullopt;
    if (*method == QLatin1String("command")) {
        route.method = WakeMethod::Command;
    } else if (*method != QLatin1String("magicPacket")) {
        *error = QStringLiteral("%1.method must be \"magicPacket\" or \"command\"").arg(where);
        return std::nullopt;
    }
    const bool ok = route.method == WakeMethod::Command ? readCommandRoute(object, where, route, error)
                                                        : readPacketRoute(object, where, macRequired, route, error);
    if (!ok) return std::nullopt;
    return route;
}

std::optional<WakeRoute> backupFromJson(const QJsonValue& value, bool macRequired, QString* error) {
    const QString where = QStringLiteral("wake.backup");
    if (!value.isObject()) {
        *error = QStringLiteral("wake.backup must be an object or null");
        return std::nullopt;
    }
    const QJsonObject object = value.toObject();
    if (!onlyKnownFields(object, {"method", "mac", "destination", "destinationMode", "ports", "repeat", "intervalMs",
                                  "program", "arguments", "timeoutSeconds"},
                         where, error)) {
        return std::nullopt;
    }
    return routeFromJson(object, where, macRequired, error);
}

std::optional<WakeConfig> wakeFromJson(const QJsonValue& value, QString* error) {
    if (!value.isObject()) {
        *error = QStringLiteral("wake must be an object or null");
        return std::nullopt;
    }
    const QJsonObject object = value.toObject();
    const QString where = QStringLiteral("wake");
    if (!onlyKnownFields(object, {"method", "mac", "destination", "destinationMode", "ports", "repeat", "intervalMs",
                                  "resendSeconds", "program", "arguments", "timeoutSeconds", "homeDevice", "backup"},
                         where, error)) {
        return std::nullopt;
    }
    const auto route = routeFromJson(object, where, true, error);
    if (!route) return std::nullopt;
    const bool command = route->method == WakeMethod::Command;
    // A command may not be safe to repeat (a smart plug, for example), so it runs once unless told otherwise.
    const auto resend = intField(object, "resendSeconds", command ? 0 : WakeConfig::kDefaultResendSeconds, 0,
                                 WakeConfig::kMaxResendSeconds, where, error);
    if (!resend) return std::nullopt;
    const QString resendProblem = resendSecondsError(*resend);
    if (!resendProblem.isEmpty()) {
        *error = QStringLiteral("wake.resendSeconds %1").arg(resendProblem);
        return std::nullopt;
    }

    WakeConfig wake = command ? WakeConfig::command(route->program, route->arguments, route->timeoutSeconds, *resend)
                              : WakeConfig(*route->mac, route->target, route->destinationMode, *resend);
    if (command && route->mac) wake.mac = *route->mac;

    const auto homeDevice = stringField(object, "homeDevice", QString(), where, error);
    if (!homeDevice) return std::nullopt;
    wake.homeDevice = homeDevice->trimmed();

    const QJsonValue backup = object.value(QLatin1String("backup"));
    if (!backup.isUndefined() && !backup.isNull()) {
        wake.backup = backupFromJson(backup, command && !wake.hasMac(), error);
        if (!wake.backup) return std::nullopt;
    }
    return wake;
}

std::optional<StreamQuality> qualityFromJson(const QJsonValue& value, const QString& where, QString* error) {
    if (!value.isObject()) {
        *error = QStringLiteral("%1 must be an object").arg(where);
        return std::nullopt;
    }
    const QJsonObject object = value.toObject();
    if (!onlyKnownFields(object, {"name", "width", "height", "fps", "bitrateKbps", "hdr", "codec"}, where, error)) {
        return std::nullopt;
    }
    StreamQuality quality;
    const auto name = stringField(object, "name", QString(), where, error);
    if (!name) return std::nullopt;
    quality.name = name->trimmed();
    // Whole numbers here; the ranges are checked by clientConfigError, for every way in.
    constexpr int kMax = std::numeric_limits<int>::max();
    const auto width = intField(object, "width", 0, 0, kMax, where, error);
    const auto height = width ? intField(object, "height", 0, 0, kMax, where, error) : std::nullopt;
    const auto fps = height ? intField(object, "fps", 0, 0, kMax, where, error) : std::nullopt;
    const auto bitrate = fps ? intField(object, "bitrateKbps", 0, 0, kMax, where, error) : std::nullopt;
    if (!bitrate) return std::nullopt;
    quality.width = *width;
    quality.height = *height;
    quality.fps = *fps;
    quality.bitrateKbps = *bitrate;
    const auto hdr = stringField(object, "hdr", quality.hdr, where, error);
    if (!hdr) return std::nullopt;
    quality.hdr = *hdr;
    const auto codec = stringField(object, "codec", quality.codec, where, error);
    if (!codec) return std::nullopt;
    quality.codec = *codec;
    return quality;
}

std::optional<ClientConfig> clientFromJson(const QJsonValue& value, QString* error) {
    if (!value.isObject()) {
        *error = QStringLiteral("client must be an object");
        return std::nullopt;
    }
    const QJsonObject object = value.toObject();
    const QString where = QStringLiteral("client");
    if (!onlyKnownFields(object, {"preset", "path", "launchMode", "appName", "arguments", "qualities", "quality", "sshUser"},
                         where, error)) {
        return std::nullopt;
    }
    ClientConfig client;

    const auto preset = stringField(object, "preset", QStringLiteral("none"), where, error);
    if (!preset) return std::nullopt;
    const auto parsedPreset = presetFromName(*preset);
    if (!parsedPreset) {
        *error = QStringLiteral("client.preset must be \"none\", \"moonlight\" or \"custom\"");
        return std::nullopt;
    }
    client.preset = *parsedPreset;
    const auto path = stringField(object, "path", QString(), where, error);
    if (!path) return std::nullopt;
    client.path = *path;
    const auto launchMode = stringField(object, "launchMode", QStringLiteral("open"), where, error);
    if (!launchMode) return std::nullopt;
    if (*launchMode != QLatin1String("open") && *launchMode != QLatin1String("stream")) {
        *error = QStringLiteral("client.launchMode must be \"open\" or \"stream\"");
        return std::nullopt;
    }
    client.launchMode = *launchMode;
    const auto appName = stringField(object, "appName", QString(), where, error);
    if (!appName) return std::nullopt;
    client.appName = *appName;
    const auto arguments = textListField(object, "arguments", where, error);
    if (!arguments) return std::nullopt;
    client.arguments = *arguments;
    if (object.contains(QLatin1String("qualities"))) {
        const QJsonValue qualities = object.value(QLatin1String("qualities"));
        if (!qualities.isArray()) {
            *error = QStringLiteral("client.qualities must be a list");
            return std::nullopt;
        }
        for (const QJsonValue& entry : qualities.toArray()) {
            const QString place = QStringLiteral("client.qualities[%1]").arg(client.qualities.size() + 1);
            const auto quality = qualityFromJson(entry, place, error);
            if (!quality) return std::nullopt;
            client.qualities.push_back(*quality);
        }
    }
    const auto quality = stringField(object, "quality", QString(), where, error);
    if (!quality) return std::nullopt;
    client.quality = quality->trimmed();
    const auto sshUser = stringField(object, "sshUser", QString(), where, error);
    if (!sshUser) return std::nullopt;
    client.sshUser = sshUser->trimmed();
    const QString inconsistency = clientConfigError(client);
    if (!inconsistency.isEmpty()) {
        *error = QStringLiteral("client: %1").arg(inconsistency);
        return std::nullopt;
    }
    return client;
}

QJsonObject packetFields(const std::optional<MacAddress>& mac, const WakeTarget& target, WakeDestination mode) {
    QJsonObject json;
    if (mac) json[QStringLiteral("mac")] = QString::fromStdString(mac->toString());
    json[QStringLiteral("destinationMode")] = destinationModeName(mode);
    json[QStringLiteral("destination")] =
        mode == WakeDestination::LocalNetworks ? QString() : QString::fromStdString(target.destination);
    QJsonArray ports;
    for (std::uint16_t port : target.ports) ports.append(static_cast<int>(port));
    json[QStringLiteral("ports")] = ports;
    json[QStringLiteral("repeat")] = static_cast<int>(target.repeat);
    json[QStringLiteral("intervalMs")] = static_cast<int>(target.interval.count());
    return json;
}

QJsonObject commandFields(const QString& program, const QStringList& arguments, int timeoutSeconds) {
    QJsonObject json;
    json[QStringLiteral("program")] = program;
    json[QStringLiteral("arguments")] = QJsonArray::fromStringList(arguments);
    json[QStringLiteral("timeoutSeconds")] = timeoutSeconds;
    return json;
}

QJsonValue toJson(const std::optional<WakeRoute>& backup) {
    if (!backup) return QJsonValue::Null;
    QJsonObject json = backup->method == WakeMethod::Command
                           ? commandFields(backup->program, backup->arguments, backup->timeoutSeconds)
                           : packetFields(backup->mac, backup->target, backup->destinationMode);
    if (backup->method == WakeMethod::Command && backup->mac) {
        json[QStringLiteral("mac")] = QString::fromStdString(backup->mac->toString());
    }
    json[QStringLiteral("method")] = wakeMethodName(backup->method);
    return json;
}

QJsonObject toJson(const WakeConfig& wake) {
    QJsonObject json;
    if (wake.method == WakeMethod::Command) {
        json = commandFields(wake.program, wake.arguments, wake.timeoutSeconds);
        if (wake.hasMac()) json[QStringLiteral("mac")] = QString::fromStdString(wake.mac.toString());
    } else {
        json = packetFields(wake.mac, wake.target, wake.destinationMode);
    }
    json[QStringLiteral("method")] = wakeMethodName(wake.method);
    json[QStringLiteral("resendSeconds")] = wake.resendSeconds;
    json[QStringLiteral("homeDevice")] = wake.homeDevice;
    json[QStringLiteral("backup")] = toJson(wake.backup);
    return json;
}

QJsonObject toJson(const StreamQuality& quality) {
    QJsonObject json;
    json[QStringLiteral("name")] = quality.name;
    json[QStringLiteral("width")] = quality.width;
    json[QStringLiteral("height")] = quality.height;
    json[QStringLiteral("fps")] = quality.fps;
    json[QStringLiteral("bitrateKbps")] = quality.bitrateKbps;
    json[QStringLiteral("hdr")] = quality.hdr;
    json[QStringLiteral("codec")] = quality.codec;
    return json;
}

bool sameQualityName(const QString& a, const QString& b) {
    return a.trimmed().compare(b.trimmed(), Qt::CaseInsensitive) == 0;
}

QString qualityError(const StreamQuality& quality) {
    if (quality.name.trimmed().isEmpty()) return QStringLiteral("every quality needs a name");
    const QString who = QStringLiteral("quality \"%1\": ").arg(quality.name);
    if ((quality.width == 0) != (quality.height == 0)) {
        return who + QStringLiteral("give both width and height, or neither");
    }
    if (quality.width != 0 && (quality.width < 640 || quality.width > 7680 || quality.height < 360 || quality.height > 4320)) {
        return who + QStringLiteral("the size must be from 640x360 to 7680x4320");
    }
    if (quality.fps != 0 && (quality.fps < 10 || quality.fps > 480)) {
        return who + QStringLiteral("fps must be 0 (Moonlight's setting) or from 10 to 480");
    }
    if (quality.bitrateKbps != 0 && (quality.bitrateKbps < 500 || quality.bitrateKbps > 500000)) {
        return who + QStringLiteral("bitrateKbps must be 0 (Moonlight's setting) or from 500 to 500000");
    }
    static const QStringList hdrValues = {QStringLiteral("default"), QStringLiteral("on"), QStringLiteral("off")};
    if (!hdrValues.contains(quality.hdr)) return who + QStringLiteral("hdr must be default, on or off");
    static const QStringList codecs = {QStringLiteral("default"), QStringLiteral("auto"), QStringLiteral("H.264"),
                                       QStringLiteral("HEVC"), QStringLiteral("AV1")};
    if (!codecs.contains(quality.codec)) return who + QStringLiteral("codec must be default, auto, H.264, HEVC or AV1");
    return QString();
}

QString qualitiesError(const ClientConfig& client) {
    if (client.qualities.empty() && client.quality.isEmpty()) return QString();
    if (!client.streams()) return QStringLiteral("qualities need the moonlight client in stream mode");
    if (client.qualities.size() > static_cast<std::size_t>(ClientConfig::kMaxQualities)) {
        return QStringLiteral("at most %1 qualities can be saved").arg(ClientConfig::kMaxQualities);
    }
    for (const StreamQuality& quality : client.qualities) {
        const QString problem = qualityError(quality);
        if (!problem.isEmpty()) return problem;
        if (client.findQuality(quality.name) != &quality) {
            return QStringLiteral("two qualities are called \"%1\"").arg(quality.name);
        }
    }
    if (!client.quality.isEmpty() && !client.selectedQuality()) {
        return QStringLiteral("quality \"%1\" is not in the list of qualities").arg(client.quality);
    }
    return QString();
}

QString sshUserError(const QString& user) {
    if (user.isEmpty()) return QString();
    // A backslash for Windows domain users. A leading "-" would be read as an option by ssh.
    static const QRegularExpression allowed(QRegularExpression::anchoredPattern(QStringLiteral("[A-Za-z0-9._\\\\][A-Za-z0-9._\\\\-]*")));
    if (allowed.match(user).hasMatch()) return QString();
    return QStringLiteral("sshUser may contain only letters, digits, dots, underscores, hyphens and backslashes, "
                          "and must not start with a hyphen");
}

}  // namespace

const StreamQuality* ClientConfig::findQuality(const QString& name) const {
    for (const StreamQuality& candidate : qualities) {
        if (sameQualityName(candidate.name, name)) return &candidate;
    }
    return nullptr;
}

QString describe(const StreamQuality& quality) {
    QStringList parts;
    if (quality.width != 0) parts << QStringLiteral("%1x%2").arg(quality.width).arg(quality.height);
    if (quality.fps != 0) parts << QStringLiteral("%1 fps").arg(quality.fps);
    if (quality.bitrateKbps != 0) parts << QStringLiteral("%1 kbps").arg(quality.bitrateKbps);
    if (quality.hdr != QLatin1String("default")) parts << QStringLiteral("HDR %1").arg(quality.hdr);
    if (quality.codec != QLatin1String("default")) parts << QStringLiteral("codec %1").arg(quality.codec);
    return parts.isEmpty() ? QStringLiteral("Moonlight's own settings") : parts.join(QStringLiteral(", "));
}

bool validStreamArgument(const QString& value) {
    const QString text = value.trimmed();
    return !text.isEmpty() && !text.startsWith(QLatin1Char('-')) && !text.contains(QChar::Null);
}

QString clientConfigError(const ClientConfig& client) {
    const bool stream = client.launchMode == QLatin1String("stream");
    // A relative path would mean a different program depending on where WakeDeck
    // is started from, and a saved profile has no working directory at all.
    if (!client.path.isEmpty() && !QDir::isAbsolutePath(client.path)) {
        return QStringLiteral("the client path must be absolute (start with /), not \"%1\"").arg(client.path);
    }
    switch (client.preset) {
    case ClientConfig::Preset::None:
        if (!client.path.isEmpty()) return QStringLiteral("a client path needs a client (moonlight or custom)");
        if (stream || !client.appName.isEmpty()) return QStringLiteral("stream mode and an app name need the moonlight client");
        if (!client.arguments.isEmpty()) return QStringLiteral("arguments need the custom client");
        break;
    case ClientConfig::Preset::Moonlight:
        if (stream && client.appName.isEmpty()) return QStringLiteral("stream mode needs the name of the app to stream");
        if (stream && !validStreamArgument(client.appName)) {
            return QStringLiteral("use a Moonlight app name that is not blank and does not start with a dash");
        }
        if (!stream && !client.appName.isEmpty()) return QStringLiteral("an app name is only used in stream mode");
        if (!client.arguments.isEmpty()) return QStringLiteral("arguments need the custom client");
        break;
    case ClientConfig::Preset::Custom:
        if (client.path.isEmpty()) return QStringLiteral("the custom client needs a path");
        if (stream || !client.appName.isEmpty()) return QStringLiteral("stream mode and an app name need the moonlight client");
        break;
    }
    const QString qualities = qualitiesError(client);
    return qualities.isEmpty() ? sshUserError(client.sshUser) : qualities;
}

QString presetName(ClientConfig::Preset preset) {
    switch (preset) {
    case ClientConfig::Preset::Moonlight: return QStringLiteral("moonlight");
    case ClientConfig::Preset::Custom: return QStringLiteral("custom");
    case ClientConfig::Preset::None: break;
    }
    return QStringLiteral("none");
}

std::optional<ClientConfig::Preset> presetFromName(const QString& name) {
    const QString lower = name.trimmed().toLower();
    if (lower == QLatin1String("none")) return ClientConfig::Preset::None;
    if (lower == QLatin1String("moonlight")) return ClientConfig::Preset::Moonlight;
    if (lower == QLatin1String("custom")) return ClientConfig::Preset::Custom;
    return std::nullopt;
}

QString describe(const ClientConfig& client) {
    switch (client.preset) {
    case ClientConfig::Preset::Moonlight:
        if (client.launchMode == QLatin1String("stream") && !client.appName.isEmpty()) {
            return QStringLiteral("Moonlight, stream \"%1\"").arg(client.appName);
        }
        return QStringLiteral("Moonlight, open");
    case ClientConfig::Preset::Custom:
        return QStringLiteral("custom: %1").arg(describeCommand(client.path, client.arguments));
    case ClientConfig::Preset::None: break;
    }
    return QStringLiteral("none");
}

SessionConfig Profile::toSessionConfig() const {
    SessionConfig config;
    config.check = check;
    config.wake = wake;
    config.resendIntervalMs = wake ? wake->resendSeconds * 1000 : 0;
    config.pollIntervalMs = pollIntervalMs;
    config.overallTimeoutMs = overallTimeoutMs;
    return config;
}

QJsonObject toJson(const Profile& profile) {
    QJsonObject json;
    json[QStringLiteral("schemaVersion")] = Profile::kSchemaVersion;
    json[QStringLiteral("name")] = profile.name;
    json[QStringLiteral("notes")] = profile.notes;

    json[QStringLiteral("wake")] = profile.wake ? QJsonValue(toJson(*profile.wake)) : QJsonValue(QJsonValue::Null);

    QJsonObject check;
    check[QStringLiteral("kind")] = profile.check.kind == ProbeKind::Sunshine ? QStringLiteral("sunshine") : QStringLiteral("tcp");
    check[QStringLiteral("host")] = profile.check.host;
    check[QStringLiteral("port")] = static_cast<int>(profile.check.port);
    check[QStringLiteral("timeoutMs")] = profile.check.timeoutMs;
    json[QStringLiteral("check")] = check;
    json[QStringLiteral("pollIntervalMs")] = profile.pollIntervalMs;
    json[QStringLiteral("overallTimeoutMs")] = profile.overallTimeoutMs;

    QJsonObject client;
    client[QStringLiteral("preset")] = presetName(profile.client.preset);
    client[QStringLiteral("path")] = profile.client.path;
    client[QStringLiteral("launchMode")] = profile.client.launchMode;
    client[QStringLiteral("appName")] = profile.client.appName;
    client[QStringLiteral("arguments")] = QJsonArray::fromStringList(profile.client.arguments);
    QJsonArray qualities;
    for (const StreamQuality& quality : profile.client.qualities) qualities.append(toJson(quality));
    client[QStringLiteral("qualities")] = qualities;
    client[QStringLiteral("quality")] = profile.client.quality;
    client[QStringLiteral("sshUser")] = profile.client.sshUser;
    json[QStringLiteral("client")] = client;
    return json;
}

std::optional<Profile> profileFromJson(const QJsonObject& json, QString* error) {
    QString ignored;
    QString* reason = error ? error : &ignored;
    const QString where = QStringLiteral("profile");

    // Before anything else: a newer profile is full of fields this version does
    // not know, and "written by a newer WakeDeck" is the useful thing to say.
    if (json.contains(QLatin1String("schemaVersion"))) {
        const QJsonValue value = json.value(QLatin1String("schemaVersion"));
        const double version = value.toDouble(-1);
        if (!value.isDouble() || version != std::floor(version) || version < 1) {
            *reason = QStringLiteral("schemaVersion must be a positive whole number");
            return std::nullopt;
        }
        if (version > Profile::kSchemaVersion) {
            *reason = QStringLiteral("this profile was written by a newer WakeDeck (schema %1); update WakeDeck").arg(version);
            return std::nullopt;
        }
    }
    if (!onlyKnownFields(json, {"schemaVersion", "name", "notes", "check", "wake", "pollIntervalMs", "overallTimeoutMs", "client"},
                         where, reason)) {
        return std::nullopt;
    }

    Profile profile;
    const auto name = stringField(json, "name", QString(), where, reason);
    if (!name) return std::nullopt;
    profile.name = name->trimmed();
    if (profile.name.isEmpty()) {
        *reason = QStringLiteral("name is required");
        return std::nullopt;
    }
    const auto notes = stringField(json, "notes", QString(), where, reason);
    if (!notes) return std::nullopt;
    profile.notes = *notes;

    const auto check = checkFromJson(json.value(QLatin1String("check")), reason);
    if (!check) return std::nullopt;
    profile.check = *check;

    const auto poll = intField(json, "pollIntervalMs", 3000, 1, 600000, where, reason);
    if (!poll) return std::nullopt;
    profile.pollIntervalMs = *poll;
    const auto overall = intField(json, "overallTimeoutMs", 120000, 1, 3600000, where, reason);
    if (!overall) return std::nullopt;
    profile.overallTimeoutMs = *overall;

    const QJsonValue wake = json.value(QLatin1String("wake"));
    if (!wake.isUndefined() && !wake.isNull()) {
        const auto parsed = wakeFromJson(wake, reason);
        if (!parsed) return std::nullopt;
        profile.wake = *parsed;
    }

    if (json.contains(QLatin1String("client"))) {
        const auto client = clientFromJson(json.value(QLatin1String("client")), reason);
        if (!client) return std::nullopt;
        profile.client = *client;
    }
    return profile;
}

bool sameProfileName(const QString& a, const QString& b) {
    return a.trimmed().compare(b.trimmed(), Qt::CaseInsensitive) == 0;
}

const Profile* findProfile(const std::vector<Profile>& profiles, const QString& name) {
    const auto it = std::find_if(profiles.begin(), profiles.end(),
                                 [&name](const Profile& p) { return sameProfileName(p.name, name); });
    return it == profiles.end() ? nullptr : &*it;
}

bool removeProfile(std::vector<Profile>& profiles, const QString& name) {
    const auto it = std::remove_if(profiles.begin(), profiles.end(),
                                   [&name](const Profile& p) { return sameProfileName(p.name, name); });
    if (it == profiles.end()) return false;
    profiles.erase(it, profiles.end());
    return true;
}

void upsertProfile(std::vector<Profile>& profiles, Profile profile) {
    for (Profile& existing : profiles) {
        if (sameProfileName(existing.name, profile.name)) {
            existing = std::move(profile);
            return;
        }
    }
    profiles.push_back(std::move(profile));
}

QString suggestedDuplicateName(const std::vector<Profile>& existing, const QString& sourceName) {
    QString stem = sourceName.trimmed();
    static const QRegularExpression copySuffix(QStringLiteral(" Copy( \\d+)?$"));
    const auto match = copySuffix.match(stem);
    if (match.hasMatch()) {
        stem = stem.left(match.capturedStart()).trimmed();
    }
    if (stem.isEmpty()) stem = sourceName.trimmed();

    const QString candidate1 = QStringLiteral("%1 Copy").arg(stem);
    if (!findProfile(existing, candidate1)) return candidate1;

    for (int i = 2;; ++i) {
        const QString candidate = QStringLiteral("%1 Copy %2").arg(stem).arg(i);
        if (!findProfile(existing, candidate)) return candidate;
    }
}

bool moveProfile(std::vector<Profile>& profiles, const QString& name, std::size_t targetIndex) {
    if (profiles.empty()) return false;
    const auto it = std::find_if(profiles.begin(), profiles.end(),
                                 [&name](const Profile& p) { return sameProfileName(p.name, name); });
    if (it == profiles.end()) return false;
    const std::size_t currentIndex = static_cast<std::size_t>(std::distance(profiles.begin(), it));
    const std::size_t clampedTarget = std::min(targetIndex, profiles.size() - 1);
    if (currentIndex == clampedTarget) return true;

    Profile p = std::move(*it);
    profiles.erase(it);
    profiles.insert(profiles.begin() + static_cast<std::ptrdiff_t>(clampedTarget), std::move(p));
    return true;
}

}  // namespace wakedeck
