// WakeTest: a real wake, watched from the start to a few minutes after it, so
// that "it works" is known before anybody leaves home. The PC has to be asleep
// first; a PC that answers already proves nothing, and the test says so without
// sending anything. After it woke, the PC must still answer a few minutes
// later: Windows can go back to sleep on its own after a wake nobody touches.
//
// It sends real wake requests. Start it only when the user asked for it.
#pragma once

#include <QDateTime>
#include <QObject>
#include <QString>
#include <functional>
#include <memory>
#include <optional>

#include "RunLog.h"
#include "Session.h"

class QTimer;

namespace wakedeck {

struct WakeTestConfig {
    int stayAwakeMs = 180000;  // it must still answer this long after it was ready
    int retryMs = 5000;        // between the tries of that last check
    int tries = 3;             // one lost answer is not a sleeping PC
    std::function<bool()> macOnline = {};  // whether this Mac has a network; empty: asks the system
};

enum class WakeTestStage {
    Idle,
    CheckingAsleep,
    WakingUp,      // a run: wake request, then waiting for an answer
    StayingAwake,  // it answered; waiting to see whether it stays on
    Finished
};

enum class WakeTestResult {
    Worked,
    AlreadyOn,       // it was not asleep: nothing was sent
    NoWake,          // no wake request is set up
    WakeFailed,      // no wake request could be sent
    NoAnswer,        // it did not answer in time
    WentSilent,      // it woke, and stopped answering within the minutes after
    CannotTell,      // the connection or the name failed on this Mac's side, so silence says nothing
    TailscaleOff,
    Cancelled
};

class WakeTest final : public QObject {
    Q_OBJECT
public:
    // The launcher in `factories` is not used: a test opens nothing.
    WakeTest(QString computer, SessionConfig config, SessionFactories factories, WakeTestConfig test = {}, QObject* parent = nullptr);

    void start();
    void cancel();
    WakeTestStage stage() const { return stage_; }

    // Once finished: the run for the log, with the test's own verdict, and the
    // learned time, when the wake got far enough to say something about the computer.
    const std::optional<RunRecord>& record() const { return record_; }
    std::optional<qint64> wakeToReadyMs() const { return wakeToReadyMs_; }

signals:
    void stageChanged(wakedeck::WakeTestStage stage, const QString& line);  // line: what happens now
    void timelineEvent(const wakedeck::TimelineEvent& event);               // the run's own lines
    void finished(wakedeck::WakeTestResult result, const QString& text);    // exactly once, never from inside start()

private:
    void check(std::function<void(const ProbeResult&)> then);
    void onFirstCheck(const ProbeResult& result);
    void wake(const QString& line);
    void onRunFinished(Outcome outcome, const QString& summary);
    void checkAgain();
    void onSilentAgain();
    void cannotTellWhetherItStayed(const QString& why);
    void wentSilent(const QString& text);
    QString nameNotFound() const;
    void enter(WakeTestStage stage, const QString& line);
    void finish(WakeTestResult result, const QString& text);

    QString computer_;
    SessionConfig config_;
    SessionFactories factories_;
    WakeTestConfig test_;
    WakeTestStage stage_ = WakeTestStage::Idle;
    Session* session_ = nullptr;
    QTimer* timer_ = nullptr;
    int triesLeft_ = 0;
    QString doubt_;  // why the silence of the last checks may not be the PC's; empty: no reason
    std::optional<RunRecord> record_;
    std::optional<qint64> wakeToReadyMs_;
    QDateTime wakeStartedAt_;
    std::unique_ptr<KeepAwake> keepAwake_;  // the Mac must not fall asleep in the minutes after the run
};

}  // namespace wakedeck
