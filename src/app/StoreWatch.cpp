#include "StoreWatch.h"

#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <utility>

namespace wakedeck::app {
namespace {

// An editor may write in place, and a file caught half written is not a broken
// store: reading it as one would move it aside.
bool looksHalfWritten(const QString& path) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) return false;  // gone or unreadable: the store itself says so
    return QJsonDocument::fromJson(file.readAll()).isNull();
}

}  // namespace

StoreWatch::StoreWatch(const ProfileStore& store, std::function<bool()> mayReload, QObject* parent)
    : QObject(parent), store_(store), mayReload_(std::move(mayReload)) {
    timer_.setSingleShot(true);
    const auto settle = [this] { timer_.start(settleMs_); };
    connect(&watcher_, &QFileSystemWatcher::directoryChanged, this, settle);
    connect(&watcher_, &QFileSystemWatcher::fileChanged, this, settle);
    connect(&timer_, &QTimer::timeout, this, &StoreWatch::look);
    rearm();
}

void StoreWatch::setDelaysMs(int settle, int retry) {
    settleMs_ = settle;
    retryMs_ = retry;
}

void StoreWatch::rearm() {
    const QString path = QFileInfo(store_.path()).absoluteFilePath();
    // Before the first computer is saved the folder may not exist either.
    QString folder = QFileInfo(path).absolutePath();
    while (!QFileInfo(folder).isDir()) {
        const QString above = QFileInfo(folder).absolutePath();
        if (above == folder) return;
        folder = above;
    }
    // The file as well: writing into it in place does not touch the folder. A
    // file that was replaced has lost its watch, so it is always set anew.
    const QStringList old = watcher_.files() + watcher_.directories();
    if (!old.isEmpty()) watcher_.removePaths(old);
    watcher_.addPath(folder);
    if (QFileInfo::exists(path)) watcher_.addPath(path);
}

void StoreWatch::look() {
    rearm();
    if (!store_.changedOnDisk()) return;
    if (!mayReload_()) {
        timer_.start(retryMs_);
        return;
    }
    if (looksHalfWritten(store_.path())) return;  // the next write is noticed; until then the list stays
    emit changed();
}

}  // namespace wakedeck::app
