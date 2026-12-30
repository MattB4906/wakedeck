#include "RunJournal.h"

#include "engine/TimingHistory.h"

namespace wakedeck::app {
namespace {

bool isOf(const std::optional<RunRecord>& run, const QString& computer) {
    return run && TimingHistory::key(run->computer) == TimingHistory::key(computer);
}

}  // namespace

bool RunJournal::runEnded(const RunRecord& run, QString* error) {
    last_ = run;
    return log_.record(run, error);
}

void RunJournal::clientOpened(qint64 pid) {
    if (!last_ || pid <= 0) return;
    playing_ = last_;
    client_ = pid;
    open_.start();
}

bool RunJournal::clientClosed(qint64 pid, QString* error) {
    if (!playing_ || pid != client_) return true;
    playing_->playMs = open_.elapsed();
    played_ = playing_;
    playing_.reset();
    return log_.record(*played_, error);
}

void RunJournal::forgetRun() {
    last_.reset();
    playing_.reset();
    played_.reset();
}

bool RunJournal::afterPlay(AfterPlayResult result, QString* error) {
    if (!played_) return true;
    played_->afterPlay = result;
    return log_.record(*played_, error);
}

void RunJournal::forgetRunsOf(const QString& computer) {
    for (std::optional<RunRecord>* run : {&last_, &playing_, &played_}) {
        if (isOf(*run, computer)) run->reset();
    }
}

// When the log cannot be changed the copies stay as they are too: they have to
// match the entry they complete, or it would be written a second time.
bool RunJournal::computerRenamed(const QString& from, const QString& to, QString* error) {
    if (!log_.rename(from, to, error)) return false;
    if (TimingHistory::key(from) != TimingHistory::key(to)) forgetRunsOf(to);  // as the log does
    for (std::optional<RunRecord>* run : {&last_, &playing_, &played_}) {
        if (isOf(*run, from)) (*run)->computer = to.trimmed();
    }
    return true;
}

bool RunJournal::computerRemoved(const QString& name, QString* error) {
    if (!log_.remove(name, error)) return false;
    forgetRunsOf(name);
    return true;
}

}  // namespace wakedeck::app
