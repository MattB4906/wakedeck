#include "ProfileStore.h"

#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonParseError>
#include <QStandardPaths>
#include <QStringList>
#include <cmath>
#include <utility>

#include "ProgramApprovals.h"
#include "SafeFile.h"

namespace wakedeck {
namespace {

// "<base>-<date>-<time>" that does not exist yet; a counter is added when the
// same second already produced one, since rename never overwrites.
QString unusedPath(const QString& base) {
    const QString stamp = QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd-HHmmss"));
    QString candidate = base + stamp;
    for (int n = 2; QFile::exists(candidate); ++n) {
        candidate = base + stamp + QStringLiteral("-%1").arg(n);
    }
    return candidate;
}

QByteArray fileText(const QJsonObject& json) {
    return QJsonDocument(json).toJson(QJsonDocument::Indented);
}

// The version of a store this WakeDeck can read; one without a version is from
// before there was one.
int storedVersion(const QJsonObject& root) {
    return root.value(QLatin1String("schemaVersion")).toInt(1);
}

// The profiles in a store that can be read; `skipped` names the others.
std::vector<Profile> readProfiles(const QJsonObject& root, QStringList* skipped) {
    std::vector<Profile> profiles;
    for (const QJsonValue& entry : root.value(QLatin1String("profiles")).toArray()) {
        if (!entry.isObject()) {
            *skipped << QStringLiteral("an entry that is not an object");
            continue;
        }
        QString reason;
        auto profile = profileFromJson(entry.toObject(), &reason);
        if (!profile) {
            *skipped << QStringLiteral("\"%1\" (%2)")
                            .arg(entry.toObject().value(QLatin1String("name")).toString(QStringLiteral("unnamed")), reason);
            continue;
        }
        profiles.push_back(std::move(*profile));
    }
    return profiles;
}

// Creates the file; one that is already there is never touched.
bool writeNewFile(const QString& path, const QByteArray& content) {
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::NewOnly)) return false;
    const bool complete = file.write(content) == content.size() && file.flush();
    file.close();
    if (!complete) file.remove();
    return complete;
}

}  // namespace

QString ProfileStore::defaultPath() {
    return QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation) +
           QStringLiteral("/WakeDeck/profiles.json");
}

ProfileStore::ProfileStore(QString path) : path_(std::move(path)) {}

ProfileStore::DiskState ProfileStore::stateOf(const QByteArray& content) {
    return DiskState{DiskState::Kind::Content, QCryptographicHash::hash(content, QCryptographicHash::Sha256)};
}

ProfileStore::DiskState ProfileStore::readDisk(QByteArray* content, QString* error) const {
    if (!QFile::exists(path_)) return DiskState{DiskState::Kind::Missing, {}};
    QFile file(path_);
    if (!file.open(QIODevice::ReadOnly)) {
        if (error) *error = file.errorString();
        return DiskState{DiskState::Kind::Unreadable, {}};
    }
    const QByteArray data = file.readAll();
    if (content) *content = data;
    return stateOf(data);
}

bool ProfileStore::changedOnDisk() const {
    return seen_.kind != DiskState::Kind::Unknown && !(readDisk(nullptr, nullptr) == seen_);
}

ProfileStore::LoadResult ProfileStore::load() const {
    LoadResult result;
    QByteArray data;
    QString readError;
    seen_ = readDisk(&data, &readError);
    if (seen_.kind == DiskState::Kind::Missing) {
        result.ok = true;  // nothing saved yet
        return result;
    }
    if (seen_.kind == DiskState::Kind::Unreadable) {
        result.error = QStringLiteral("cannot read %1: %2").arg(path_, readError);
        return result;
    }
    QJsonParseError parseError;
    const QJsonDocument document = QJsonDocument::fromJson(data, &parseError);

    QString corruptReason;
    if (document.isNull()) {
        corruptReason = QStringLiteral("is not valid JSON (%1)").arg(parseError.errorString());
    } else if (!document.isObject()) {
        corruptReason = QStringLiteral("does not contain a JSON object");
    } else {
        const QJsonObject root = document.object();
        const QJsonValue versionValue = root.value(QLatin1String("schemaVersion"));
        const double version = versionValue.toDouble(-1);
        if (!versionValue.isUndefined() && (!versionValue.isDouble() || version != std::floor(version) || version < 1)) {
            corruptReason = QStringLiteral("has an invalid schemaVersion");
        } else if (version > Profile::kSchemaVersion) {
            result.schemaVersion = static_cast<int>(version);
            result.error = QStringLiteral("%1 was written by a newer WakeDeck (schema %2). Update WakeDeck; "
                                          "the file was left untouched.")
                               .arg(path_)
                               .arg(static_cast<int>(version));
            return result;
        } else if (!root.value(QLatin1String("profiles")).isArray()) {
            if (root.contains(QLatin1String("name")) && root.contains(QLatin1String("check"))) {
                // Somebody pointed --store at an exported profile: say so, touch nothing.
                result.error = QStringLiteral("%1 is a single profile file, not a profiles store. Import it with "
                                              "\"wakedeck-cli profile import %1\" instead; it was left untouched.")
                                   .arg(path_);
                return result;
            }
            corruptReason = QStringLiteral("has no \"profiles\" list");
        }
    }

    if (!corruptReason.isEmpty()) {
        // Keep the unreadable file for the user to inspect; start with an empty list.
        const QString aside = unusedPath(path_ + QStringLiteral(".corrupt-"));
        if (!QFile::rename(path_, aside)) {
            result.error = QStringLiteral("%1 %2 and could not be moved aside").arg(path_, corruptReason);
            return result;
        }
        seen_ = DiskState{DiskState::Kind::Missing, {}};
        result.ok = true;
        result.warning = QStringLiteral("%1 %2. It was moved to %3; starting with no profiles.")
                             .arg(path_, corruptReason, aside);
        return result;
    }

    result.schemaVersion = storedVersion(document.object());
    QStringList skipped;
    result.profiles = readProfiles(document.object(), &skipped);
    if (!skipped.isEmpty()) {
        // One copy per distinct content, named by a hash of it, so repeated reads
        // of the same file do not pile up copies.
        const QString hash = QString::fromLatin1(QCryptographicHash::hash(data, QCryptographicHash::Sha1).toHex().left(8));
        const QString copy = path_ + QStringLiteral(".invalid-") + hash;
        const bool kept = QFile::exists(copy) || QFile::copy(path_, copy);
        result.warning = QStringLiteral("Skipped %1 unreadable profile(s) in %2: %3. %4")
                             .arg(skipped.size())
                             .arg(path_, skipped.join(QStringLiteral("; ")),
                                  kept ? QStringLiteral("A copy of the original file is kept as %1; saving will drop the "
                                                        "skipped entries.")
                                             .arg(copy)
                                       : QStringLiteral("A copy of the original file could not be written next to it; "
                                                        "saving would drop the skipped entries."));
    }
    result.ok = true;
    return result;
}

QString ProfileStore::backupPath(int version) const {
    const QFileInfo info(path_);
    return info.dir().filePath(info.completeBaseName() + QStringLiteral(".v%1-backup.json").arg(version));
}

ProfileStore::SaveResult ProfileStore::save(const std::vector<Profile>& profiles, QString* error) const {
    QString ignored;
    QString* reason = error ? error : &ignored;
    const SaveResult failed{SaveStatus::Failed};
    // From reading what is there to replacing it, no other WakeDeck may write.
    const WriteLock lock(path_);
    if (!lock.acquired(reason)) return failed;

    QByteArray current;
    QString readError;
    const DiskState disk = readDisk(&current, &readError);
    if (disk.kind == DiskState::Kind::Unreadable) {
        *reason = QStringLiteral("cannot read %1 (%2), so it was not replaced").arg(path_, readError);
        return failed;
    }
    if (disk.kind == DiskState::Kind::Content) {
        // Never replace a file that load() refuses and leaves in place: one written
        // by a newer WakeDeck, or a single exported profile. (A file that is not
        // JSON is moved aside by load() and is not here any more.)
        const QJsonDocument document = QJsonDocument::fromJson(current);
        const QJsonObject root = document.object();
        const double version = root.value(QLatin1String("schemaVersion")).toDouble();
        const bool isStore = root.value(QLatin1String("profiles")).isArray();
        if (version > Profile::kSchemaVersion) {
            *reason = QStringLiteral("%1 was written by a newer WakeDeck (schema %2); it was left untouched and nothing was saved")
                          .arg(path_)
                          .arg(version);
            return failed;
        }
        if (!isStore && root.contains(QLatin1String("name")) && root.contains(QLatin1String("check"))) {
            *reason = QStringLiteral("%1 is a single profile file, not a profiles store; it was left untouched and nothing was saved")
                          .arg(path_);
            return failed;
        }
        if (seen_.kind != DiskState::Kind::Unknown && !(disk == seen_)) {
            *reason = QStringLiteral("%1 was changed by another program in the meantime, so nothing was saved. "
                                     "Look at the saved computers again and repeat the change")
                          .arg(path_);
            return SaveResult{SaveStatus::SaveConflict};
        }
        const int older = storedVersion(root);
        if (isStore && older < Profile::kSchemaVersion) {
            const QString backup = backupPath(older < 2 ? 1 : older);
            if (!QFile::exists(backup) && !writeNewFile(backup, current)) {
                *reason = QStringLiteral("cannot keep a copy of the version %1 file %2 as %3, which older versions of "
                                         "WakeDeck need; nothing was saved")
                              .arg(QString::number(older), path_, backup);
                return failed;
            }
            // Afterwards the file no longer shows that these programs ran before
            // approvals existed. Failing here only means being asked once.
            QStringList skipped;
            ProgramApprovals(ProgramApprovals::pathBeside(path_)).approveExisting(older, readProfiles(root, &skipped));
        }
    }

    QJsonArray array;
    for (const Profile& profile : profiles) array.append(toJson(profile));
    QJsonObject root;
    root[QStringLiteral("schemaVersion")] = Profile::kSchemaVersion;
    root[QStringLiteral("profiles")] = array;
    const QByteArray content = fileText(root);
    if (!writeFileAtomically(path_, content, reason)) return failed;
    seen_ = stateOf(content);
    return SaveResult{SaveStatus::Saved};
}

std::optional<Profile> ProfileStore::readProfileFile(const QString& path, QString* error) {
    QString ignored;
    QString* reason = error ? error : &ignored;
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        *reason = QStringLiteral("cannot read %1: %2").arg(path, file.errorString());
        return std::nullopt;
    }
    QJsonParseError parseError;
    const QJsonDocument document = QJsonDocument::fromJson(file.readAll(), &parseError);
    if (document.isNull() || !document.isObject()) {
        *reason = QStringLiteral("%1 is not a JSON object (%2)").arg(path, parseError.errorString());
        return std::nullopt;
    }
    if (document.object().contains(QLatin1String("profiles"))) {
        *reason = QStringLiteral("%1 is a whole profiles file, not a single profile; use it with --store instead").arg(path);
        return std::nullopt;
    }
    QString why;
    auto profile = profileFromJson(document.object(), &why);
    if (!profile) {
        *reason = QStringLiteral("%1: %2").arg(path, why);
        return std::nullopt;
    }
    return profile;
}

bool ProfileStore::writeProfileFile(const Profile& profile, const QString& path, QString* error) {
    return writeFileAtomically(path, fileText(toJson(profile)), error);
}

}  // namespace wakedeck
