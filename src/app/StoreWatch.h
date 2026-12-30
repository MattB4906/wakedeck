// StoreWatch: notices when the file with the saved computers was changed by
// someone else (the command line, another copy of WakeDeck, an editor), and says
// so at a moment when the window can take it. It only looks; the window reads.
#pragma once

#include <QFileSystemWatcher>
#include <QObject>
#include <QTimer>
#include <functional>

#include "engine/ProfileStore.h"

namespace wakedeck::app {

class StoreWatch final : public QObject {
    Q_OBJECT
public:
    // `store` must outlive this object. `mayReload` is asked before each
    // changed(): while it says no (a run, a countdown, an open dialog), the
    // question is asked again a little later.
    StoreWatch(const ProfileStore& store, std::function<bool()> mayReload, QObject* parent = nullptr);
    // Watches what exists now. Called after the window has read or written the
    // store: a replaced file and a new folder need a new watch.
    void rearm();
    void setDelaysMs(int settle, int retry);  // tests

signals:
    void changed();

private:
    void look();

    const ProfileStore& store_;
    std::function<bool()> mayReload_;
    QFileSystemWatcher watcher_;
    QTimer timer_;
    int settleMs_ = 300;  // whoever writes may need more than one step
    int retryMs_ = 500;
};

}  // namespace wakedeck::app
