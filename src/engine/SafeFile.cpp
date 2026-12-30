#include "SafeFile.h"

#include <QDir>
#include <QFileInfo>
#include <QSaveFile>

namespace wakedeck {

bool writeFileAtomically(const QString& path, const QByteArray& content, QString* error) {
    const QFileInfo info(path);
    if (!QDir().mkpath(info.absolutePath())) {
        if (error) *error = QStringLiteral("cannot create the folder %1").arg(info.absolutePath());
        return false;
    }
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        if (error) *error = QStringLiteral("cannot write %1: %2").arg(path, file.errorString());
        return false;
    }
    file.write(content);
    if (!file.commit()) {
        if (error) *error = QStringLiteral("cannot finish writing %1: %2").arg(path, file.errorString());
        return false;
    }
    return true;
}

WriteLock::WriteLock(const QString& path, int waitMs) : path_(path), lock_(path + QStringLiteral(".lock")) {
    QDir().mkpath(QFileInfo(path).absolutePath());  // the lock file needs the folder
    busy_ = !lock_.tryLock(waitMs) && lock_.error() == QLockFile::LockFailedError;
}

bool WriteLock::acquired(QString* error) const {
    if (busy_ && error) {
        *error = QStringLiteral("another copy of WakeDeck is writing %1 right now; try again in a moment").arg(path_);
    }
    return !busy_;
}

}  // namespace wakedeck
