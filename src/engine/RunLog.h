// RunLog: the last runs of every computer, so that "did it work last time?"
// has an answer. The file lives beside the profiles store. It holds names,
// times and results; addresses are taken out before anything is written. Like
// the timing history it is a convenience: a file that cannot be understood
// counts as empty and is moved aside by the next write.
#pragma once

#include <QDateTime>
#include <QString>
#include <optional>
#include <vector>

#include "AfterPlayCheck.h"

namespace wakedeck {

enum class RunOutcome {
    ReadyWithoutWake,
    ReadyAfterWaiting,
    ReadyAfterWake,
    TimedOut,
    WakeFailed,    // no wake request could be sent
    LaunchFailed,  // the service was ready, the client did not open
    WentSilent,    // a wake test: ready after the wake, and no longer a few minutes later
    Cancelled,
    TailscaleOff,
    Other,         // also anything a later version may write
};
QString runOutcomeName(RunOutcome outcome);  // "readyAfterWake", ...: for files
RunOutcome runOutcomeFromName(const QString& name);

struct RunRecord {
    QString computer;
    QDateTime startedAt;
    RunOutcome outcome = RunOutcome::Other;
    int wakeRequests = 0;
    std::optional<qint64> readyMs;  // from the first wake request (without one: from the start) to ready
    QString app;                    // what was opened, "Desktop"; empty when nothing was
    std::optional<qint64> playMs;   // how long the client stayed open
    std::optional<AfterPlayResult> afterPlay;
    QString summary;                // one short sentence; see cleanRunSummary
};

// One line of at most 200 characters in which network addresses, MAC addresses,
// host names with a domain and user@host are replaced by "(address)". A bare
// name without any dot cannot be told from a word and stays.
QString cleanRunSummary(const QString& text);

// "less than 1 s", "23 s", "1 min 10 s", "2 h 5 min"
QString formatSpan(qint64 ms);

// "2026-12-30 18:04  Living Room PC: ready in 23 s after 2 wake requests; played Desktop for 1 h 12 min; PC probably asleep"
QString formatRun(const RunRecord& run);
// One line per run, or a sentence when there is none.
QString formatRuns(const std::vector<RunRecord>& runs);

// "18 of the last 20 wakes worked; usually 23 s". Counts the runs that needed a
// wake request and came to an end by themselves; empty when there is none.
QString describeReliability(const std::vector<RunRecord>& runsOfOneComputer);

class RunLog {
public:
    static constexpr int kMaxRuns = 50;  // all computers together

    // "runs.json" beside the default "profiles.json", "<name>.runs.json" beside
    // a store called "<name>.json".
    static QString pathBeside(const QString& storePath);
    // The same file, found from the timing history of that store.
    static QString pathBesideHistory(const QString& historyPath);

    explicit RunLog(QString path);
    const QString& path() const { return path_; }
    // Where a file that could not be understood is moved: "runs.unreadable.json".
    QString unreadablePath() const;

    // Newest first; empty when there is nothing on record or the file is unreadable.
    std::vector<RunRecord> runs() const;
    std::vector<RunRecord> runs(const QString& computer) const;

    // Each writes the whole file atomically; false (with a reason) when it cannot.
    // A run of the same computer with the same start time is replaced, so a run
    // can be recorded when it is ready and completed after playing.
    bool record(const RunRecord& run, QString* error = nullptr) const;
    bool remove(const QString& computer, QString* error = nullptr) const;  // true also when nothing was on record
    // The runs move to the new name and replace what the new name had.
    bool rename(const QString& from, const QString& to, QString* error = nullptr) const;

private:
    struct Content {
        std::vector<RunRecord> runs;  // oldest first, as in the file
        bool understood = true;       // false: there is a file, but not one this version can keep up
    };
    Content read() const;
    bool write(const Content& content, QString* error) const;

    QString path_;
};

}  // namespace wakedeck
