// AfterPlayCheck: after the client closed, watches for up to two minutes
// whether the PC stops answering, as it does when it goes back to sleep. It
// reports what the checks showed and never claims more: a PC that stopped
// answering is "probably asleep".
#pragma once

#include <QElapsedTimer>
#include <QObject>
#include <QString>
#include <functional>
#include <optional>

#include "ServiceProbe.h"

class QTimer;

namespace wakedeck {

enum class AfterPlayResult {
    AsleepProbably,   // several checks in a row without any answer, with this Mac online
    SunshineStopped,  // several refused connections in a row: on, but the service is not running
    StillOn,          // still answering at the end
    CannotTell,       // this Mac was offline, or the last checks did not agree
    Stopped,          // cancelled before there was a result
};

// "asleepProbably", ...: for files.
QString afterPlayResultName(AfterPlayResult result);
std::optional<AfterPlayResult> afterPlayResultFromName(const QString& name);

// A few words for a list: "PC probably asleep".
QString shortAfterPlayText(AfterPlayResult result);
// One or two sentences for the window. `kind` decides whether Sunshine is named.
QString describeAfterPlay(AfterPlayResult result, ProbeKind kind = ProbeKind::Sunshine);

struct AfterPlayConfig {
    ProbeTarget target;
    int intervalMs = 5000;  // from the start of one check to the start of the next
    int limitMs = 120000;
    int inARow = 3;         // equal results needed for an early answer
};

class AfterPlayCheck final : public QObject {
    Q_OBJECT
public:
    using MacOnline = std::function<bool()>;  // whether this Mac itself has a working connection
    using Clock = std::function<qint64()>;    // milliseconds that only go up

    // Without `macOnline` silence is never taken for sleep. Without `clock` the
    // system's own monotonic clock is used.
    AfterPlayCheck(AfterPlayConfig config, ProbeFactory probe, MacOnline macOnline, Clock clock = {},
                   QObject* parent = nullptr);

    void start();
    void cancel();  // finishes with Stopped at once; nothing happens when already finished
    bool running() const { return started_ && !finished_; }

signals:
    void finished(wakedeck::AfterPlayResult result, const QString& text);

private:
    void runCheck();
    void onProbeFinished(const ProbeResult& result);
    void conclude();
    void finish(AfterPlayResult result);
    bool online() const { return macOnline_ && macOnline_(); }

    AfterPlayConfig config_;
    ProbeFactory probeFactory_;
    MacOnline macOnline_;
    Clock clock_;
    QElapsedTimer elapsed_;
    QTimer* next_ = nullptr;
    QTimer* overdue_ = nullptr;  // for a check that never reports back
    Probe* probe_ = nullptr;
    qint64 startedAt_ = 0;
    qint64 checkStartedAt_ = 0;
    bool onlineBefore_ = false;
    int misses_ = 0;
    int refusals_ = 0;
    bool lastAnswered_ = false;
    bool started_ = false;
    bool finished_ = false;
};

}  // namespace wakedeck
