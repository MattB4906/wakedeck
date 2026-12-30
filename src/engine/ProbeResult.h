// ProbeResult: what one readiness check observed, in words the interface can
// show and, for Sunshine, as separate values the code can use.
#pragma once

#include <QString>
#include <optional>

namespace wakedeck {

enum class ProbeStatus {
    Ready,          // the service answered as expected
    NotReady,       // something answered on the port, but not with the expected reply
    Refused,        // the computer is up and refused the connection: nothing listens there yet
    TimedOut,       // no answer at all within the time limit
    Unreachable,    // no route to the host, or the network is down on this side
    ResolveFailed,  // the name could not be turned into an address
    Error           // anything else; `detail` says what
};

// What Sunshine says about itself in its /serverinfo reply. A field the reply
// did not contain (or that made no sense) stays empty: unknown, not zero.
struct ServerInfo {
    QString hostname;
    QString uniqueId;  // identifies the Sunshine installation; Moonlight saves it as the host's uuid
    QString state;     // "free" or "busy": Sunshine's word without its prefix, in lower case
    // The id of the app open on the PC, 0 for none. Some variants of Sunshine
    // always say 0 to a program that is not paired, as WakeDeck is not.
    std::optional<int> currentGame;
    // ServerCodecModeSupport: 0x1 H.264, 0x100 HEVC, 0x200 HEVC 10-bit,
    // 0x10000 AV1, 0x20000 AV1 10-bit; higher bits are 4:4:4 variants.
    std::optional<quint32> codecMask;

    // An app is open on the PC. It does not mean that somebody is streaming:
    // the app stays open after a client disconnects.
    bool busy() const { return state == QLatin1String("busy"); }
};

struct ProbeResult {
    ProbeStatus status = ProbeStatus::Error;
    QString detail;  // human-readable, e.g. "hostname PC, state free" or "Connection refused"
    int elapsedMs = 0;
    std::optional<ServerInfo> server = std::nullopt;  // only from a Sunshine check that found it ready

    bool ready() const { return status == ProbeStatus::Ready; }
};

// Lower-case words for a status: "ready", "refused", "timed out", ...
// (Not named toString: Qt Test looks that name up for its own purposes.)
QString statusName(ProbeStatus status);

}  // namespace wakedeck
