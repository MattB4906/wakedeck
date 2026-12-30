#include "SessionFlags.h"

#include <QRegularExpression>
#include <chrono>
#include <initializer_list>

#include "core/MacAddress.h"
#include "core/WakePlan.h"
#include "engine/ArgumentText.h"

namespace wakedeck::cli {

const char* const kWakeUsage =
    "Waking by magic packet:  --mac <address> --to <host>|--local-networks [--ports 9,7] [--repeat 5]\n"
    "                         [--interval-ms 100] [--resend-s 15]\n"
    "Waking by a program:     --wake-command <program> [--wake-args \"<arguments>\"] [--wake-timeout-s 20]\n"
    "                         [--resend-s 0] [--mac <address>]\n"
    "A second way, tried beside the first:\n"
    "                         --backup-to <host>|--backup-local-networks [--backup-mac <address>]\n"
    "                         [--backup-ports 9,7]\n"
    "                     or  --backup-command <program> [--backup-args \"<arguments>\"] [--backup-timeout-s 20]\n"
    "Watching the device that forwards to the home network (its Tailscale name): --home-device <name>\n"
    "Moonlight stream settings to pick from, and the picked one:\n"
    "                         --qualities \"Home=2560x1440,120fps,80000kbps,hdr=on;Away=1920x1080,60fps,codec=HEVC\"\n"
    "                         --quality <name>\n"
    "User name for a Terminal connection to the computer: --ssh-user <name>\n"
    "Programs need a full path. Arguments are separated by spaces; put quotes around one that contains\n"
    "spaces.\n";

namespace {

bool hasAny(const Flags& flags, std::initializer_list<const char*> names) {
    for (const char* name : names) {
        if (flags.has(name)) return true;
    }
    return false;
}

// "--wake-args" and the like: one string, split the way a person would type it.
std::optional<QStringList> argumentsFlag(const Flags& flags, const char* name, std::string& error) {
    QString why;
    const auto arguments = splitArguments(QString::fromStdString(flags.valueOr(name, "")), &why);
    if (!arguments) error = std::string(name) + ": " + why.toStdString();
    return arguments;
}

struct WakeCommand {
    QString program;
    QStringList arguments;
    int timeoutSeconds = WakeRoute::kDefaultTimeoutSeconds;
};

std::optional<WakeCommand> wakeCommandFromFlags(const Flags& flags, const char* programFlag, const char* argumentsName,
                                                const char* timeoutFlag, std::string& error) {
    WakeCommand command;
    command.program = QString::fromStdString(flags.valueOr(programFlag, ""));
    const auto arguments = argumentsFlag(flags, argumentsName, error);
    if (!arguments) return std::nullopt;
    command.arguments = *arguments;
    if (flags.has(timeoutFlag)) {
        const auto timeout = parseUnsigned(flags.valueOr(timeoutFlag, ""), 1, WakeRoute::kMaxTimeoutSeconds);
        if (!timeout) {
            error = std::string(timeoutFlag) + " must be a whole number of seconds from 1 to 120";
            return std::nullopt;
        }
        command.timeoutSeconds = static_cast<int>(*timeout);
    }
    const QString problem = wakeCommandError(command.program, command.arguments, command.timeoutSeconds);
    if (!problem.isEmpty()) {
        error = std::string(programFlag) + ": " + problem.toStdString();
        return std::nullopt;
    }
    return command;
}

// The backup route, if any of its flags is there. False: `error` says why not.
bool backupFromFlags(const Flags& flags, bool primaryHasMac, std::optional<WakeRoute>& backup, std::string& error) {
    const bool command = flags.has("--backup-command");
    const bool packet = hasAny(flags, {"--backup-to", "--backup-local-networks"});
    if (!command && hasAny(flags, {"--backup-args", "--backup-timeout-s"})) {
        error = "--backup-args and --backup-timeout-s need --backup-command";
        return false;
    }
    if (!packet && hasAny(flags, {"--backup-mac", "--backup-ports"})) {
        error = "--backup-mac and --backup-ports need --backup-to or --backup-local-networks";
        return false;
    }
    if (!command && !packet) return true;
    if ((command && packet) || (flags.has("--backup-to") && flags.has("--backup-local-networks"))) {
        error = "give only one of --backup-to, --backup-local-networks and --backup-command";
        return false;
    }

    WakeRoute route;
    if (command) {
        const auto parsed = wakeCommandFromFlags(flags, "--backup-command", "--backup-args", "--backup-timeout-s", error);
        if (!parsed) return false;
        route.method = WakeMethod::Command;
        route.program = parsed->program;
        route.arguments = parsed->arguments;
        route.timeoutSeconds = parsed->timeoutSeconds;
        backup = route;
        return true;
    }
    if (flags.has("--backup-mac")) {
        route.mac = MacAddress::parse(flags.valueOr("--backup-mac", ""));
        if (!route.mac) {
            error = "'" + flags.valueOr("--backup-mac", "") + "' is not a valid MAC address";
            return false;
        }
    } else if (!primaryHasMac) {
        error = "the backup needs --backup-mac or --mac";
        return false;
    }
    if (flags.has("--backup-local-networks")) {
        route.destinationMode = WakeDestination::LocalNetworks;
    } else {
        route.target.destination = QString::fromStdString(flags.valueOr("--backup-to", "")).trimmed().toStdString();
        if (route.target.destination.empty()) {
            error = "--backup-to needs a host name or address";
            return false;
        }
    }
    const auto ports = parsePortList(flags.valueOr("--backup-ports", "9,7"));
    if (!ports) {
        error = "'" + flags.valueOr("--backup-ports", "") + "' is not a valid port list (example: 9,7)";
        return false;
    }
    route.target.ports = *ports;
    backup = route;
    return true;
}

// One setting of a quality: "1920x1080", "60fps", "20000kbps", "hdr=on" or "codec=HEVC".
bool applyQualitySetting(const QString& setting, StreamQuality& quality) {
    static const QRegularExpression pattern(QRegularExpression::anchoredPattern(
        QStringLiteral("(\\d{1,6})x(\\d{1,6})|(\\d{1,6})\\s*fps|(\\d{1,6})\\s*kbps|hdr=(\\S+)|codec=(\\S+)")));
    const QRegularExpressionMatch match = pattern.match(setting);
    if (!match.hasMatch()) return false;
    if (match.hasCaptured(1)) {
        quality.width = match.captured(1).toInt();
        quality.height = match.captured(2).toInt();
    }
    if (match.hasCaptured(3)) quality.fps = match.captured(3).toInt();
    if (match.hasCaptured(4)) quality.bitrateKbps = match.captured(4).toInt();
    if (match.hasCaptured(5)) quality.hdr = match.captured(5);
    if (match.hasCaptured(6)) quality.codec = match.captured(6);
    return true;
}

// "Home=2560x1440,120fps;Away=1920x1080,hdr=off". The values are checked with the rest of the client.
std::optional<std::vector<StreamQuality>> qualitiesFromFlag(const std::string& text, std::string& error) {
    std::vector<StreamQuality> qualities;
    for (const QString& entry : QString::fromStdString(text).split(QLatin1Char(';'), Qt::SkipEmptyParts)) {
        StreamQuality quality;
        quality.name = entry.section(QLatin1Char('='), 0, 0).trimmed();
        for (const QString& setting : entry.section(QLatin1Char('='), 1).split(QLatin1Char(','), Qt::SkipEmptyParts)) {
            if (applyQualitySetting(setting.trimmed(), quality)) continue;
            error = "--qualities: '" + setting.trimmed().toStdString() +
                    "' is not a setting (examples: 1920x1080, 60fps, 20000kbps, hdr=on, codec=HEVC)";
            return std::nullopt;
        }
        qualities.push_back(quality);
    }
    return qualities;
}

// The packets of the main route: where they go, on which ports and how often.
std::optional<WakeTarget> wakeTargetFromFlags(const Flags& flags, std::string& error) {
    WakeTarget wake;
    if (!flags.has("--local-networks")) {
        wake.destination = QString::fromStdString(flags.valueOr("--to", "")).trimmed().toStdString();
        if (wake.destination.empty()) {
            error = "--to needs a host name or address";
            return std::nullopt;
        }
    }
    const auto ports = parsePortList(flags.valueOr("--ports", "9,7"));
    if (!ports) {
        error = "'" + flags.valueOr("--ports", "") + "' is not a valid port list (example: 9,7)";
        return std::nullopt;
    }
    wake.ports = *ports;
    const auto repeat = parseUnsigned(flags.valueOr("--repeat", "5"), 1, 100);
    if (!repeat) {
        error = "--repeat must be a whole number from 1 to 100";
        return std::nullopt;
    }
    wake.repeat = *repeat;
    const auto interval = parseUnsigned(flags.valueOr("--interval-ms", "100"), 0, 10000);
    if (!interval) {
        error = "--interval-ms must be a whole number from 0 to 10000";
        return std::nullopt;
    }
    wake.interval = std::chrono::milliseconds(*interval);
    return wake;
}

}  // namespace

const std::set<std::string>& sessionValueFlags() {
    static const std::set<std::string> flags = {"--check-host", "--check-port", "--check", "--probe-timeout-ms",
                                               "--poll-s", "--timeout-s", "--mac", "--to", "--ports", "--repeat",
                                               "--interval-ms", "--resend-s", "--home-device",
                                               "--wake-command", "--wake-args", "--wake-timeout-s",
                                               "--backup-mac", "--backup-to", "--backup-ports",
                                               "--backup-command", "--backup-args", "--backup-timeout-s"};
    return flags;
}

const std::set<std::string>& sessionSwitchFlags() {
    static const std::set<std::string> flags = {"--local-networks", "--backup-local-networks"};
    return flags;
}

const std::set<std::string>& clientValueFlags() {
    static const std::set<std::string> flags = {"--client", "--client-path", "--launch", "--app", "--client-args",
                                               "--qualities", "--quality", "--ssh-user"};
    return flags;
}

bool hasCheckOrWakeFlags(const Flags& flags) {
    for (const std::string& flag : sessionValueFlags()) {
        if (flag == "--poll-s" || flag == "--timeout-s") continue;
        if (flags.has(flag.c_str())) return true;
    }
    for (const std::string& flag : sessionSwitchFlags()) {
        if (flags.has(flag.c_str())) return true;
    }
    return false;
}

bool hasClientFlags(const Flags& flags) {
    for (const std::string& flag : clientValueFlags()) {
        if (flags.has(flag.c_str())) return true;
    }
    return false;
}

std::optional<ProbeTarget> probeTargetFromFlags(const Flags& flags, const char* hostFlag, const char* portFlag,
                                                const char* kindFlag, const char* timeoutFlag, std::string& error) {
    ProbeTarget target;
    if (!flags.has(hostFlag)) {
        error = std::string(hostFlag) + " is required";
        return std::nullopt;
    }
    target.host = QString::fromStdString(flags.valueOr(hostFlag, "")).trimmed();
    if (target.host.isEmpty()) {
        error = std::string(hostFlag) + " needs a host name or address";
        return std::nullopt;
    }
    const auto port = parseUnsigned(flags.valueOr(portFlag, "47989"), 1, 65535);
    if (!port) {
        error = std::string(portFlag) + " must be a whole number from 1 to 65535";
        return std::nullopt;
    }
    target.port = static_cast<quint16>(*port);
    const std::string kind = flags.valueOr(kindFlag, "sunshine");
    if (kind == "sunshine") {
        target.kind = ProbeKind::Sunshine;
    } else if (kind == "tcp") {
        target.kind = ProbeKind::Tcp;
    } else {
        error = std::string(kindFlag) + " must be sunshine or tcp";
        return std::nullopt;
    }
    const auto timeout = parseUnsigned(flags.valueOr(timeoutFlag, "2000"), 100, 60000);
    if (!timeout) {
        error = std::string(timeoutFlag) + " must be a whole number of milliseconds from 100 to 60000";
        return std::nullopt;
    }
    target.timeoutMs = static_cast<int>(*timeout);
    return target;
}

bool applyTimingOverrides(const Flags& flags, SessionConfig& config, std::string& error) {
    if (flags.has("--poll-s")) {
        const auto poll = parseUnsigned(flags.valueOr("--poll-s", ""), 1, 600);
        if (!poll) {
            error = "--poll-s must be a whole number of seconds from 1 to 600";
            return false;
        }
        config.pollIntervalMs = static_cast<int>(*poll) * 1000;
    }
    if (flags.has("--timeout-s")) {
        const auto timeout = parseUnsigned(flags.valueOr("--timeout-s", ""), 1, 3600);
        if (!timeout) {
            error = "--timeout-s must be a whole number of seconds from 1 to 3600";
            return false;
        }
        config.overallTimeoutMs = static_cast<int>(*timeout) * 1000;
    }
    return true;
}

bool wakeConfigFromFlags(const Flags& flags, std::optional<WakeConfig>& wake, std::string& error) {
    const bool hasMac = flags.has("--mac");
    const bool hasTo = flags.has("--to");
    const bool localNetworks = flags.has("--local-networks");
    const bool hasCommand = flags.has("--wake-command");
    if (hasTo && localNetworks) {
        error = "give either --to or --local-networks, not both";
        return false;
    }
    if (!hasCommand && hasAny(flags, {"--wake-args", "--wake-timeout-s"})) {
        error = "--wake-args and --wake-timeout-s need --wake-command";
        return false;
    }
    if (hasCommand && (hasTo || localNetworks || hasAny(flags, {"--ports", "--repeat", "--interval-ms"}))) {
        error = "--to, --local-networks, --ports, --repeat and --interval-ms do not go together with --wake-command";
        return false;
    }
    if (!hasCommand && hasMac != (hasTo || localNetworks)) {
        error = "--mac goes together with --to or --local-networks: give both or neither";
        return false;
    }
    if (!hasMac && !hasCommand) {
        if (flags.has("--ports") || flags.has("--repeat") || flags.has("--interval-ms") || flags.has("--resend-s")) {
            error = "--ports, --repeat, --interval-ms and --resend-s need --mac with --to or --local-networks";
            return false;
        }
        for (const std::string& flag : sessionValueFlags()) {
            if (flag.rfind("--backup-", 0) == 0 && flags.has(flag.c_str())) {
                error = flag + " needs a first way to wake the computer: --mac with --to, or --wake-command";
                return false;
            }
        }
        if (hasAny(flags, {"--backup-local-networks", "--home-device"})) {
            error = "--backup-local-networks and --home-device need a way to wake the computer: --mac with --to, or --wake-command";
            return false;
        }
        return true;
    }

    const auto resend = parseUnsigned(flags.valueOr("--resend-s", hasCommand ? "0" : "15"), 0, WakeConfig::kMaxResendSeconds);
    if (!resend || !resendSecondsError(static_cast<int>(*resend)).isEmpty()) {
        error = "--resend-s must be 0 (send once) or a whole number of seconds from 5 to 600";
        return false;
    }
    std::optional<MacAddress> mac;
    if (hasMac) {
        mac = MacAddress::parse(flags.valueOr("--mac", ""));
        if (!mac) {
            error = "'" + flags.valueOr("--mac", "") + "' is not a valid MAC address";
            return false;
        }
    }
    if (hasCommand) {
        const auto command = wakeCommandFromFlags(flags, "--wake-command", "--wake-args", "--wake-timeout-s", error);
        if (!command) return false;
        wake = WakeConfig::command(command->program, command->arguments, command->timeoutSeconds, static_cast<int>(*resend));
        if (mac) wake->mac = *mac;
    } else {
        const auto target = wakeTargetFromFlags(flags, error);
        if (!target) return false;
        wake = WakeConfig{*mac, *target, localNetworks ? WakeDestination::LocalNetworks : WakeDestination::Address,
                          static_cast<int>(*resend)};
    }
    wake->homeDevice = QString::fromStdString(flags.valueOr("--home-device", "")).trimmed();
    return backupFromFlags(flags, wake->hasMac(), wake->backup, error);
}

std::optional<SessionConfig> sessionConfigFromFlags(const Flags& flags, std::string& error) {
    SessionConfig config;
    const auto target = probeTargetFromFlags(flags, "--check-host", "--check-port", "--check", "--probe-timeout-ms", error);
    if (!target) return std::nullopt;
    config.check = *target;
    if (!applyTimingOverrides(flags, config, error)) return std::nullopt;
    if (!wakeConfigFromFlags(flags, config.wake, error)) return std::nullopt;
    config.resendIntervalMs = config.wake ? config.wake->resendSeconds * 1000 : 0;
    return config;
}

std::optional<ClientConfig> clientConfigFromFlags(const Flags& flags, std::string& error) {
    ClientConfig client;
    const auto preset = presetFromName(QString::fromStdString(flags.valueOr("--client", "none")));
    if (!preset) {
        error = "--client must be none, moonlight or custom";
        return std::nullopt;
    }
    client.preset = *preset;
    client.path = QString::fromStdString(flags.valueOr("--client-path", "")).trimmed();
    const std::string launch = flags.valueOr("--launch", "open");
    if (launch != "open" && launch != "stream") {
        error = "--launch must be open or stream";
        return std::nullopt;
    }
    client.launchMode = QString::fromStdString(launch);
    client.appName = QString::fromStdString(flags.valueOr("--app", "")).trimmed();
    if (flags.has("--client-args")) {
        // "{host}" inside it is replaced at launch time.
        const auto arguments = argumentsFlag(flags, "--client-args", error);
        if (!arguments) return std::nullopt;
        client.arguments = *arguments;
    }
    if (flags.has("--qualities")) {
        const auto qualities = qualitiesFromFlag(flags.valueOr("--qualities", ""), error);
        if (!qualities) return std::nullopt;
        client.qualities = *qualities;
    }
    client.quality = QString::fromStdString(flags.valueOr("--quality", "")).trimmed();
    client.sshUser = QString::fromStdString(flags.valueOr("--ssh-user", "")).trimmed();
    // The same rules as for a profile file, so nothing half-configured gets saved either way.
    const QString inconsistency = clientConfigError(client);
    if (!inconsistency.isEmpty()) {
        error = "client options: " + inconsistency.toStdString();
        return std::nullopt;
    }
    return client;
}

}  // namespace wakedeck::cli
