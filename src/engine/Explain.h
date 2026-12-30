// Explain: turns what a session observed into plain-language text for the
// moment it gives up, plus small formatting helpers shared by the interface.
#pragma once

#include <QDateTime>
#include <QString>
#include <vector>

#include "ProbeResult.h"
#include "ServiceProbe.h"

namespace wakedeck {

struct Observation {
    QDateTime at;
    ProbeResult result;
};

// What Tailscale on this Mac showed when the run timed out (read once more then).
enum class TailscaleAtTimeout {
    NotRead,        // not a Tailscale host, the tool did not say, or the device is not one of its devices
    DeviceOnline,   // Tailscale shows the computer online
    DeviceOffline,  // Tailscale shows the computer offline
    NotRunning,     // Tailscale is no longer connected on this Mac
};

// Whether the computer's own Tailscale answered a ping when the run timed out.
enum class PingAtTimeout {
    NotKnown,  // not asked, or the tool did not say
    NoReply,   // asked, and nothing came back
    Answered,  // it answered: the computer is awake
};

struct Observations {
    ProbeTarget check;
    TailscaleAtTimeout tailscale = TailscaleAtTimeout::NotRead;
    PingAtTimeout ping = PingAtTimeout::NotKnown;
    QDateTime pingAnsweredAt;  // the last time it answered a ping in this run; invalid: never
    bool wakeConfigured = false;
    bool wakeSent = false;
    QDateTime wakeAt;      // the first wake request that was sent
    QString wakeSummary;   // what the last one sent
    int wakeSends = 0;     // wake requests of which at least one packet left, the first one included
    bool lastWakePartial = false;  // some packets of the last one could not be sent; wakeSummary says which
    QString wakeConfirms;  // what the last one proves, see wakeConfirms(); empty: that packets left
    QDateTime lastWakeAt;  // the last of them (equal to wakeAt after one)
    std::vector<Observation> checks;
    int elapsedMs = 0;
};

// "0:05", "2:00", "12:34" (minutes:seconds, rounded down).
QString formatDuration(int ms);

// "Sunshine", or "the service on port 3389".
QString serviceName(const ProbeTarget& target);

// The computer was awake when the run gave up, and its service did not answer.
bool awakeButSilent(const Observations& observations);

// Tailscale hands out 100.64.0.0/10 addresses and *.ts.net names.
bool looksLikeTailscale(const QString& host);

// Multi-line text: what was observed, then likely causes. It never claims the
// computer is on or off; it says what answered and what did not.
QString explainTimeout(const Observations& observations);

}  // namespace wakedeck
