// TailscalePinger: asks the Tailscale on another computer to answer, with the
// tool's own "ping". An answer proves that the computer is awake, even when the
// service on it is not running, and shows the way packets take and how long
// they need. No answer proves nothing: Tailscale may not run there yet.
//
// Parsing is a pure function; the process runs asynchronously with a hard limit.
#pragma once

#include <QByteArray>
#include <QObject>
#include <QString>
#include <QStringList>
#include <functional>
#include <optional>
#include <vector>

namespace wakedeck {

class TailscaleTool;

enum class TailscalePath {
    Unknown,    // it answered, but the tool described the way in words WakeDeck does not know
    Direct,     // straight to the other computer
    PeerRelay,  // through another device of the same Tailscale network
    Derp        // through one of Tailscale's relay servers
};

// One "pong" line.
struct TailscalePong {
    TailscalePath path = TailscalePath::Unknown;
    QString via;  // Direct and PeerRelay: the address; Derp: the region, e.g. "fra"; Unknown: as printed
    std::optional<int> milliseconds;
};

struct TailscalePingResult {
    std::vector<TailscalePong> pongs;  // in the order they came
    int unanswered = 0;                // pings the tool itself reported as timed out
    QString error;                     // why there is no information, in words; may be empty

    bool answered() const { return !pongs.empty(); }
    // The tool pinged and nothing came back. Neither this nor answered(): no
    // information, for example because the tool is missing or said something new.
    bool noReply() const { return pongs.empty() && unanswered > 0; }
    // The last answer: the first ones often go through a relay while a direct
    // path is still being found. nullptr when there is none.
    const TailscalePong* last() const { return pongs.empty() ? nullptr : &pongs.back(); }
};

// Reads the lines "tailscale ping" prints; lines it does not know are skipped.
TailscalePingResult parseTailscalePing(const QByteArray& output);

struct TailscalePingRequest {
    QString host;  // a Tailscale address or name
    int count = 1;
    int timeoutMs = 3000;  // for each ping
    bool untilDirect = false;  // no further pings once an answer came directly
};

// Emits finished() exactly once, never from inside start().
class TailscalePinger : public QObject {
    Q_OBJECT
public:
    explicit TailscalePinger(QObject* parent = nullptr) : QObject(parent) {}
    virtual void start() = 0;

signals:
    void finished(const wakedeck::TailscalePingResult& result);
};

// Runs "<tool> ping --c <n> --timeout <t> --until-direct=<bool> <host>". Killed
// at the limit; the answers printed by then still count.
class ProcessTailscalePinger final : public TailscalePinger {
    Q_OBJECT
public:
    // limitMs 0: what the pings can take at most, and a little more.
    explicit ProcessTailscalePinger(const TailscalePingRequest& request, QObject* parent = nullptr, int limitMs = 0);
    void start() override;

    static QStringList arguments(const TailscalePingRequest& request);
    static int defaultLimitMs(const TailscalePingRequest& request);

private:
    TailscalePingRequest request_;
    TailscaleTool* tool_ = nullptr;
};

// May return nullptr, which means "do not ping at all".
using TailscalePingerFactory = std::function<TailscalePinger*(const TailscalePingRequest&, QObject* parent)>;
TailscalePinger* makeTailscalePinger(const TailscalePingRequest& request, QObject* parent);

}  // namespace wakedeck
