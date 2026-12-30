// RunJournal: the run log as the app fills it. A run is written when it ends
// and completed later with what only shows afterwards: how long the client it
// opened stayed open, and whether the PC went to sleep then.
#pragma once

#include <QElapsedTimer>
#include <QString>
#include <optional>

#include "engine/RunLog.h"

namespace wakedeck::app {

class RunJournal {
public:
    explicit RunJournal(RunLog log) : log_(std::move(log)) {}
    const RunLog& log() const { return log_; }

    // Each returns false, with the reason, only when the file cannot be written;
    // true also when there was nothing to write.
    bool runEnded(const RunRecord& run, QString* error);
    // The run written last opened this client process, or found it open. 0: unknown.
    // It stays the client's run when others end while the client is open.
    void clientOpened(qint64 pid);
    bool clientClosed(qint64 pid, QString* error);
    // Another client was opened outside a run: what follows is not about any run.
    void forgetRun();
    // For the last run whose client has closed.
    bool afterPlay(AfterPlayResult result, QString* error);

    // The saved computer got another name, or is gone: its runs in the log, and
    // the ones here that can still be completed, follow.
    bool computerRenamed(const QString& from, const QString& to, QString* error);
    bool computerRemoved(const QString& name, QString* error);

private:
    void forgetRunsOf(const QString& computer);

    RunLog log_;
    // Copies of written runs that can still be completed.
    std::optional<RunRecord> last_;     // the one written last
    std::optional<RunRecord> playing_;  // its client is open
    std::optional<RunRecord> played_;   // its client was the last to close
    qint64 client_ = 0;                 // the client of playing_
    QElapsedTimer open_;
};

}  // namespace wakedeck::app
