// QtWaker: sends a wake request from inside the Qt event loop, one datagram per
// timer tick, so neither name resolution nor the pauses between packets ever
// block the interface. The bytes and the plan come from the core library.
#pragma once

#include <QObject>
#include <QString>
#include <QStringList>
#include <functional>
#include <memory>
#include <optional>
#include <utility>
#include <vector>

#include "core/MacAddress.h"
#include "core/MagicPacket.h"
#include "core/UdpSender.h"
#include "core/WakePlan.h"

namespace wakedeck {

// Where the wake request goes: the configured address, or the broadcast
// address of every local network this Mac is on, read again for every send.
enum class WakeDestination { Address, LocalNetworks };
QString destinationModeName(WakeDestination mode);  // "address", "localNetworks"

// How a wake request is made: a magic packet, or a program of the user's own
// (for example ssh to a device at home that can send the packet there).
enum class WakeMethod { MagicPacket, Command };
QString wakeMethodName(WakeMethod method);  // "magicPacket", "command"

struct WakeConfig;

// One way to wake a computer. The backup of a WakeConfig is one of these; the
// main route's own fields are in WakeConfig itself.
struct WakeRoute {
    static constexpr int kDefaultTimeoutSeconds = 20;
    static constexpr int kMaxTimeoutSeconds = 120;

    WakeMethod method = WakeMethod::MagicPacket;
    // MagicPacket:
    std::optional<MacAddress> mac;  // none: the main route's
    WakeTarget target;              // target.destination is empty in LocalNetworks mode
    WakeDestination destinationMode = WakeDestination::Address;
    // Command:
    QString program;  // absolute path
    QStringList arguments;
    int timeoutSeconds = kDefaultTimeoutSeconds;
};

struct WakeConfig {
    static constexpr int kDefaultResendSeconds = 15;
    static constexpr int kMinResendSeconds = 5;
    static constexpr int kMaxResendSeconds = 600;

    WakeConfig(MacAddress mac_, WakeTarget target_, WakeDestination mode = WakeDestination::Address,
               int resend = kDefaultResendSeconds)
        : mac(mac_), target(std::move(target_)), destinationMode(mode), resendSeconds(resend) {}
    // A computer woken by a program. It runs once unless `resend` says otherwise.
    static WakeConfig command(QString program, QStringList arguments,
                              int timeoutSeconds = WakeRoute::kDefaultTimeoutSeconds, int resend = 0);

    MacAddress mac;     // all zero when a command needs none, see hasMac()
    WakeTarget target;  // target.destination is empty in LocalNetworks mode
    WakeDestination destinationMode = WakeDestination::Address;
    int resendSeconds = kDefaultResendSeconds;  // 0: send once; otherwise again every n seconds while waiting

    WakeMethod method = WakeMethod::MagicPacket;
    QString program;  // Command only: absolute path
    QStringList arguments;
    int timeoutSeconds = WakeRoute::kDefaultTimeoutSeconds;

    // Tailscale name of the device that forwards to the home network, or empty.
    // Only watched, never used to decide where packets go.
    QString homeDevice;
    std::optional<WakeRoute> backup;  // sent beside the main route

    bool usesCommand() const {
        return method == WakeMethod::Command || (backup && backup->method == WakeMethod::Command);
    }
    bool hasMac() const { return mac != MacAddress(MacAddress::Bytes{}); }
    // The backup as a configuration of its own, with the main route's MAC filled
    // in where it has none, so a Waker can be made from it like from any other.
    std::optional<WakeConfig> backupConfig() const;
    // What goes out when the request is sent again: packets do no harm twice, but
    // nobody knows that about a program, so a backup command runs only once. The
    // main route's command is there because resendSeconds asked for it.
    WakeConfig forResend() const;
};

// Empty when the program and the time limit can be used, otherwise the reason.
QString wakeCommandError(const QString& program, const QStringList& arguments, int timeoutSeconds);

// Empty when `seconds` is 0 or within 5..600, otherwise the reason.
QString resendSecondsError(int seconds);

// "10 packets to 192.168.1.255 (ports 9 x5, 7 x5)", or with LocalNetworks
// "10 packets to every local network of this Mac (ports 9 x5, 7 x5)", or for a
// command "command /usr/bin/ssh pi@example.net wake-pc (up to 20 s)". The main
// route only; describe(*config.backupConfig()) gives the backup.
QString describe(const WakeConfig& config);
// "again every 15 s while waiting" or "sent once"
QString describeResend(const WakeConfig& config);

// Supplies the broadcast addresses for LocalNetworks mode, as dotted IPv4 text.
// The default is localBroadcastAddresses() (LocalNetworks.h); tests supply loopback.
using BroadcastAddressProvider = std::function<QStringList()>;

// What one wake request did, over all its routes.
struct WakeResult {
    int sent = 0;   // packets that left this Mac; says nothing about the computer receiving them
    int total = 0;  // packets that should have left
    QString summary;     // one line, the errors included
    QStringList errors;  // one per packet, step or command that failed
    int commands = 0;       // wake commands that ended well
    int commandsTotal = 0;  // wake commands that were to run

    bool commandRan = false;  // even a failed program may have sent a wake request
    bool onlyBackupPending = false;  // underway(): the main route is free to send again

    bool anySent() const { return sent > 0 || commands > 0; }
    bool allSent() const { return anySent() && sent >= total && commands >= commandsTotal; }
};
// What that proves and what it does not, to follow "This confirms ": "the packets
// left this computer, not that the PC received them", or for a command "the wake
// command finished, not that the PC is awake".
QString wakeConfirms(const WakeResult& result);

// Anything that can send a wake request. Emits finished() exactly once.
class Waker : public QObject {
    Q_OBJECT
public:
    explicit Waker(QObject* parent = nullptr) : QObject(parent) {}
    virtual void start() = 0;
    // The details, set just before finished() (or underway()) goes out. Empty
    // until then, and for a waker that reports through the signal alone.
    const std::optional<WakeResult>& result() const { return result_; }

signals:
    // ok: at least one packet left or one command ended well; result() says
    // whether all of them did.
    void finished(bool ok, const QString& summary);
    // One route has done its part while another is still at work, for example a
    // command that waits for a device that does not answer. Whoever waits for the
    // computer can start now. At most once, and always followed by finished().
    void underway(const QString& summary);

protected:
    void announce(WakeResult soFar) {
        result_ = std::move(soFar);
        emit underway(result_->summary);
    }
    // Keeps the result and emits finished(). Call it once.
    void conclude(WakeResult result) {
        result_ = std::move(result);
        emit finished(result_->anySent(), result_->summary);
    }

private:
    std::optional<WakeResult> result_;
};

// In Address mode: resolves the destination, then sends the plan to it.
// In LocalNetworks mode: asks the provider for the broadcast addresses when
// started, then sends every step of the plan to each of them.
class QtWaker final : public Waker {
    Q_OBJECT
public:
    explicit QtWaker(const WakeConfig& config, QObject* parent = nullptr);
    QtWaker(const WakeConfig& config, BroadcastAddressProvider provider, QObject* parent = nullptr);
    void start() override;

private:
    void startLocalNetworks();
    void openAndSend();
    void sendNext();
    void finish();
    QString portsText() const;

    WakeConfig config_;
    BroadcastAddressProvider provider_;
    MagicPacket packet_;
    std::vector<WakeStep> plan_;
    std::size_t next_ = 0;
    std::vector<IPv4Address> destinations_;  // one in Address mode, one per network otherwise
    std::unique_ptr<UdpSender> sender_;
    unsigned sent_ = 0;
    QStringList errors_;
    bool done_ = false;
};

using WakerFactory = std::function<Waker*(const WakeConfig&, QObject* parent)>;
// The real waker for these routes: packets, a command, or both side by side when
// there is a backup (defined in MultiRouteWaker.cpp). It runs commands without
// asking; for a saved computer go through ProgramGuard.h.
Waker* makeWaker(const WakeConfig& config, QObject* parent);

}  // namespace wakedeck
