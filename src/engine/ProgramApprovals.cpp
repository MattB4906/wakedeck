#include "ProgramApprovals.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <utility>

#include "ArgumentText.h"
#include "SafeFile.h"

namespace wakedeck {
namespace {

constexpr int kFileVersion = 1;

// The places findMoonlight() looks in by itself.
bool isUsualMoonlight(const QString& path) {
    const QString clean = QDir::cleanPath(path);
    return clean == QLatin1String("/Applications/Moonlight.app") ||
           clean == QDir::homePath() + QStringLiteral("/Applications/Moonlight.app");
}

void append(QCryptographicHash& hash, const QString& text) {
    const QByteArray bytes = text.toUtf8();
    hash.addData(QByteArray::number(bytes.size()) + ':');
    hash.addData(bytes);
}

}  // namespace

QString describe(const ProgramUse& use) {
    const QString command = describeCommand(use.program, use.arguments);
    switch (use.role) {
    case ProgramUse::Role::Wake: return QStringLiteral("wakes the computer: %1").arg(command);
    case ProgramUse::Role::BackupWake: return QStringLiteral("wakes the computer (backup): %1").arg(command);
    case ProgramUse::Role::Client: break;
    }
    return QStringLiteral("opens the client: %1").arg(command);
}

std::optional<ProgramUse> clientProgram(const ClientConfig& client) {
    if (client.path.isEmpty()) return std::nullopt;
    switch (client.preset) {
    case ClientConfig::Preset::None: break;
    case ClientConfig::Preset::Moonlight:
        if (isUsualMoonlight(client.path)) break;
        return ProgramUse{ProgramUse::Role::Client, client.path,
                          {QStringLiteral("stream"), QStringLiteral("{host}"), QStringLiteral("{app}")}};
    case ClientConfig::Preset::Custom: return ProgramUse{ProgramUse::Role::Client, client.path, client.arguments};
    }
    return std::nullopt;
}

std::optional<ProgramUse> wakeProgram(const WakeConfig& wake) {
    if (wake.method != WakeMethod::Command) return std::nullopt;
    return ProgramUse{ProgramUse::Role::Wake, wake.program, wake.arguments};
}

std::optional<ProgramUse> backupWakeProgram(const WakeConfig& wake) {
    if (!wake.backup || wake.backup->method != WakeMethod::Command) return std::nullopt;
    return ProgramUse{ProgramUse::Role::BackupWake, wake.backup->program, wake.backup->arguments};
}

std::vector<ProgramUse> programsToApprove(const Profile& profile) {
    std::vector<ProgramUse> uses;
    if (profile.wake) {
        if (const auto use = wakeProgram(*profile.wake)) uses.push_back(*use);
        if (const auto use = backupWakeProgram(*profile.wake)) uses.push_back(*use);
    }
    if (const auto use = clientProgram(profile.client)) uses.push_back(*use);
    return uses;
}

QString ProgramApprovals::pathBeside(const QString& storePath) {
    const QFileInfo info(storePath);
    if (info.fileName() == QLatin1String("profiles.json")) return info.dir().filePath(QStringLiteral("approvals.json"));
    return info.dir().filePath(info.completeBaseName() + QStringLiteral(".approvals.json"));
}

QString ProgramApprovals::key(const QString& program, const QStringList& arguments) {
    QCryptographicHash hash(QCryptographicHash::Sha256);
    append(hash, program);
    for (const QString& argument : arguments) append(hash, argument);
    return QString::fromLatin1(hash.result().toHex());
}

ProgramApprovals::ProgramApprovals(QString path) : path_(std::move(path)) {}

ProgramApprovals::Contents ProgramApprovals::read() const {
    Contents contents;
    QFile file(path_);
    if (!file.open(QIODevice::ReadOnly)) return contents;
    const QJsonObject root = QJsonDocument::fromJson(file.readAll()).object();
    if (root.value(QLatin1String("schemaVersion")).toDouble() > kFileVersion) {
        contents.newer = true;
        return contents;
    }
    for (const QJsonValue& value : root.value(QLatin1String("approved")).toArray()) {
        if (value.isString()) contents.keys.insert(value.toString());
    }
    return contents;
}

bool ProgramApprovals::isApproved(const ProgramUse& use) const {
    return read().keys.count(key(use.program, use.arguments)) > 0;
}

std::vector<ProgramUse> ProgramApprovals::unapproved(const Profile& profile) const {
    const Contents contents = read();
    std::vector<ProgramUse> uses;
    for (const ProgramUse& use : programsToApprove(profile)) {
        if (contents.keys.count(key(use.program, use.arguments)) == 0) uses.push_back(use);
    }
    return uses;
}

bool ProgramApprovals::add(const std::vector<ProgramUse>& uses, QString* error) const {
    Contents contents = read();
    if (contents.newer) {
        if (error) *error = QStringLiteral("%1 was written by a newer WakeDeck; it was left untouched").arg(path_);
        return false;
    }
    for (const ProgramUse& use : uses) contents.keys.insert(key(use.program, use.arguments));
    QJsonArray approved;
    for (const QString& entry : contents.keys) approved.append(entry);
    QJsonObject root;
    root[QStringLiteral("schemaVersion")] = kFileVersion;
    root[QStringLiteral("approved")] = approved;
    return writeFileAtomically(path_, QJsonDocument(root).toJson(QJsonDocument::Indented), error);
}

bool ProgramApprovals::approve(const std::vector<ProgramUse>& uses, QString* error) const {
    if (uses.empty()) return true;
    const WriteLock lock(path_);
    return lock.acquired(error) && add(uses, error);
}

bool ProgramApprovals::approveTyped(const Profile* before, const Profile& after, QString* error) const {
    std::set<QString> old;
    if (before) {
        for (const ProgramUse& use : programsToApprove(*before)) old.insert(key(use.program, use.arguments));
    }
    std::vector<ProgramUse> typed;
    for (const ProgramUse& use : programsToApprove(after)) {
        if (old.count(key(use.program, use.arguments)) == 0) typed.push_back(use);
    }
    return approve(typed, error);
}

bool ProgramApprovals::approveExisting(int storedVersion, const std::vector<Profile>& profiles, QString* error) const {
    if (storedVersion < 1 || storedVersion > 2 || QFile::exists(path_)) return true;
    const WriteLock lock(path_);
    if (!lock.acquired(error)) return false;
    if (QFile::exists(path_)) return true;  // another copy of WakeDeck was first
    std::vector<ProgramUse> uses;
    for (const Profile& profile : profiles) {
        for (ProgramUse& use : programsToApprove(profile)) uses.push_back(std::move(use));
    }
    return add(uses, error);
}

}  // namespace wakedeck
