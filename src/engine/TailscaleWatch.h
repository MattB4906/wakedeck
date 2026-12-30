// TailscaleWatch: follows one computer through Tailscale while a run waits for
// it. It reads the status every few seconds and reports changes only, pings the
// computer when it looks online but its service stays silent, says at the time
// limit what Tailscale shows and whether the computer answered, and measures
// the way to it once the service is ready.
//
// Nothing here decides how a run ends, and no answer from the tool is never
// taken for an answer about the computer.
#pragma once

#include <QObject>
#include <QString>
#include <functional>
#include <optional>

#include "Explain.h"
#include "Tailscale.h"
#include "TailscalePinger.h"

class QTimer;

namespace wakedeck {

struct TailscaleWatchConfig {
    int statusIntervalMs = 5000;
    // Checks without an answer, after Tailscale showed the computer online,
    // before it is pinged: a service needs a moment to start after Windows did.
    int missesBeforePing = 4;
};

// "Frankfurt" for "fra"; empty for a code that is not known here.
QString relayRegionName(const QString& code);
// "Connected directly, 24 ms", "Connected through a relay in Frankfurt, 48 ms:
// picture quality may suffer". Empty for a way the tool described in new words.
QString describePath(const TailscalePong& pong);

class TailscaleWatch final : public QObject {
    Q_OBJECT
public:
    TailscaleWatch(QString host, TailscaleReaderFactory reader, TailscalePingerFactory pinger, TailscaleWatchConfig config,
                   QObject* parent = nullptr);

    // Starts following, from the status the run has already read and reported.
    void begin(const TailscaleStatus& known);
    // A check of the service got no answer.
    void checkMissed();
    // The time is up: reads the status once more, pings once, then emits
    // concluded(). What was still being asked before no longer counts.
    void conclude();
    // The service is ready: stops following and measures the way to the
    // computer. pathMeasured() may follow; pathSettled() always does, unless
    // stop() comes first.
    void measurePath();
    bool measuring() const { return phase_ == Phase::Measuring; }
    void stop();  // nothing is reported any more, and nothing is being measured

signals:
    void changed(const QString& line, bool bad);  // bad: Tailscale on this Mac was switched off
    // The computer answered a ping while its service did not. Again only after a
    // change that put the earlier answer in doubt.
    void answered();
    void concluded(wakedeck::TailscaleAtTimeout shown, wakedeck::PingAtTimeout ping);
    void pathMeasured(const wakedeck::TailscalePong& pong);
    void pathSettled();

private:
    enum class Phase { Off, Following, Concluding, Measuring };
    void readStatus(std::function<void(const TailscaleStatus&)> then);
    void ping(int count, std::function<void(const TailscalePingResult&)> then);
    void poll();
    void onPolled(const TailscaleStatus& status);
    void noteShown(const TailscaleStatus& status);
    void finishConclusion();

    QString host_;
    TailscaleReaderFactory readerFactory_;
    TailscalePingerFactory pingerFactory_;
    TailscaleWatchConfig config_;
    QTimer* timer_ = nullptr;
    Phase phase_ = Phase::Off;
    int round_ = 0;  // answers to questions of an earlier round are ignored

    bool connected_ = true;       // Tailscale on this Mac, as last shown
    std::optional<bool> online_;  // the computer, as last shown; empty: never said
    int misses_ = 0;              // checks without an answer since it was shown online
    bool pinged_ = false;         // since it was shown online

    bool statusDone_ = false;  // both for concluded()
    bool pingDone_ = false;
    TailscaleAtTimeout shown_ = TailscaleAtTimeout::NotRead;
    PingAtTimeout ping_ = PingAtTimeout::NotKnown;
};

}  // namespace wakedeck
