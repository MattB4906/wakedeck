// SafeFile: how WakeDeck writes the files it shares with other copies of
// itself (the app and the command line): one writer at a time, and never a
// half-written file.
#pragma once

#include <QByteArray>
#include <QLockFile>
#include <QString>

namespace wakedeck {

// Replaces the file only once the new content is complete. Creates the folder.
bool writeFileAtomically(const QString& path, const QByteArray& content, QString* error);

// Held while a shared file is read, changed and written back. The lock is the
// file "<path>.lock" beside it and disappears with this object.
class WriteLock {
public:
    // Writes take milliseconds, so waiting longer than this means trouble, and
    // the window must not freeze meanwhile.
    static constexpr int kWaitMs = 1000;

    explicit WriteLock(const QString& path, int waitMs = kWaitMs);

    // False only when another program holds the lock. A folder that cannot be
    // written to is left for the write itself to report, which says it better.
    bool acquired(QString* error) const;

private:
    QString path_;
    QLockFile lock_;
    bool busy_ = false;
};

}  // namespace wakedeck
