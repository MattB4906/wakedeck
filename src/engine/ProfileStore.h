// ProfileStore: reads and writes the profiles file. One JSON document holds
// every saved computer, with a schema version so later WakeDeck versions can
// convert it. A file this version cannot read is moved aside, never deleted.
//
// The app and the command line may work on the same file. A store remembers
// what it last read or wrote and never saves over a change it has not seen.
#pragma once

#include <QByteArray>
#include <QString>
#include <optional>
#include <vector>

#include "Profile.h"

namespace wakedeck {

class ProfileStore {
public:
    struct LoadResult {
        bool ok = false;  // false: `error` says why nothing could be loaded
        std::vector<Profile> profiles;
        QString warning;  // something was recovered or skipped; worth showing
        QString error;
        int schemaVersion = 0;  // of the file as it is on disk; 0: there is no store yet
    };

    enum class SaveStatus {
        Saved,
        SaveConflict,  // someone else changed the file since it was last read; nothing was written
        Failed,
    };
    // Reads as true only when the profiles were saved.
    struct SaveResult {
        SaveStatus status = SaveStatus::Failed;
        operator bool() const { return status == SaveStatus::Saved; }
        bool conflict() const { return status == SaveStatus::SaveConflict; }
    };

    // ~/Library/Application Support/WakeDeck/profiles.json on macOS.
    static QString defaultPath();

    explicit ProfileStore(QString path = defaultPath());
    const QString& path() const { return path_; }

    // Never changes a store it can read, whatever its version.
    LoadResult load() const;
    // Writes atomically: the old file is replaced only once the new one is complete.
    // An older WakeDeck cannot read version 3, so the first save that replaces a
    // version 1 or 2 file first keeps it, byte for byte, as backupPath(1 or 2),
    // unless that exists already. The same save approves the programs that file
    // ran, if nothing has been approved yet (see ProgramApprovals::approveExisting).
    SaveResult save(const std::vector<Profile>& profiles, QString* error) const;

    // True when the file is not what this object last read or wrote. Reads the
    // file, which is a few kilobytes, so it can be asked whenever the folder
    // changes. False as long as this object has neither read nor written it.
    bool changedOnDisk() const;

    // "profiles.v1-backup.json" beside "profiles.json" (named after the store's file).
    QString backupPath(int version) const;
    QString v1BackupPath() const { return backupPath(1); }

    // One profile in a file of its own, for import and export.
    static std::optional<Profile> readProfileFile(const QString& path, QString* error);
    static bool writeProfileFile(const Profile& profile, const QString& path, QString* error);

private:
    // What is on disk, as far as telling two states apart needs it.
    struct DiskState {
        enum class Kind { Unknown, Missing, Unreadable, Content };
        Kind kind = Kind::Unknown;
        QByteArray hash;  // Content only
        bool operator==(const DiskState& other) const { return kind == other.kind && hash == other.hash; }
    };
    static DiskState stateOf(const QByteArray& content);
    // Reads the file and says which state it is in.
    DiskState readDisk(QByteArray* content, QString* error) const;

    QString path_;
    mutable DiskState seen_;  // what load() last read or save() last wrote
};

}  // namespace wakedeck
