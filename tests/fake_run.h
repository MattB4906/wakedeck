// Shared by test_gui and test_run_controller: fake probes, wakers, launchers and
// system services that a run is driven with. Nothing here touches the network,
// Tailscale, a client or the user's settings.
#pragma once

#include <QProcess>
#include <QTimer>
#include <algorithm>
#include <cerrno>
#include <csignal>
#include <functional>
#include <memory>
#include <optional>
#include <sys/types.h>
#include <utility>
#include <vector>

#include "app/RunController.h"
#include "app/SystemServices.h"
#include "engine/ClientLauncher.h"
#include "engine/Profile.h"
#include "engine/Session.h"
#include "engine/Tailscale.h"

using namespace wakedeck;

class FakeProbe final : public Probe {
public:
    FakeProbe(ProbeResult result, int delayMs, QObject* parent) : Probe(parent), result_(std::move(result)), delayMs_(delayMs) {}
    void start() override {
        QTimer::singleShot(delayMs_, this, [this] { emit finished(result_); });
    }

private:
    ProbeResult result_;
    int delayMs_;
};

class FakeWaker final : public Waker {
public:
    FakeWaker(bool ok, QObject* parent) : Waker(parent), ok_(ok) {}
    void start() override {
        QTimer::singleShot(0, this, [this] {
            emit finished(ok_, ok_ ? QStringLiteral("10 packets to 192.0.2.255 (ports 9 x5, 7 x5)")
                                   : QStringLiteral("0 of 10 packets to 192.0.2.255; cannot open a UDP socket"));
        });
    }

private:
    bool ok_;
};

class FakeLauncher final : public Launcher {
public:
    // Reports its process ids even when it fails, so the tests show that a
    // failed launch is never watched.
    FakeLauncher(bool ok, qint64 pid, qint64 runningPid, QObject* parent, std::function<void()> onStart = {}, int delayMs = 0)
        : Launcher(parent), ok_(ok), pid_(pid), runningPid_(runningPid), onStart_(std::move(onStart)), delayMs_(delayMs) {}
    QString describe() const override { return QStringLiteral("fake client"); }
    qint64 launchedPid() const override { return pid_; }
    qint64 runningPid() const override { return runningPid_ > 0 ? runningPid_ : pid_; }
    void start() override {
        if (onStart_) onStart_();
        QTimer::singleShot(delayMs_, this, [this] {
            emit finished(ok_, ok_ ? QStringLiteral("Launched fake client") : QStringLiteral("the client /nonexistent was not found"));
        });
    }

private:
    bool ok_;
    qint64 pid_;
    qint64 runningPid_;
    std::function<void()> onStart_;
    int delayMs_;
};

struct Script {
    std::vector<ProbeStatus> statuses{ProbeStatus::Ready};
    bool launchOk = true;
    bool wakeOk = true;
    int launchDelayMs = 0;  // how long the client takes to open
    int probeDelayMs = 0;
    qint64 launchPid = 0;   // what the fake launcher reports as the process it started
    qint64 runningPid = 0;  // the running copy it found, when it started none (0: same as launchPid)
    int probesCreated = 0;
    int wakersCreated = 0;
    QString tailscaleState;  // empty: no Tailscale reader; otherwise its state, with the computer online
    int readersAsked = 0;    // how often the Tailscale factory was called
    int lateReadMs = 0;      // how long the second and later reads take
    TailscalePingResult ping;  // what every ping through Tailscale gives; empty: no information
    int pingDelayMs = 0;
    int pingsAsked = 0;
    std::optional<ServerInfo> server;  // what Sunshine says about itself when ready (2.0)
    std::vector<ClientConfig> launched;  // the client of every launcher that was started, with its app and quality
    std::function<void()> onLaunch;  // runs when the fake launcher starts, e.g. a client taking the focus
    int awakeTaken = 0;  // sleep holds created by runs (1.4)
    int awakeHeld = 0;   // sleep holds alive now
};

// A counting stand-in for the system's sleep hold.
class FakeKeepAwake final : public KeepAwake {
public:
    explicit FakeKeepAwake(std::shared_ptr<Script> script) : script_(std::move(script)) {
        ++script_->awakeTaken;
        ++script_->awakeHeld;
    }
    ~FakeKeepAwake() override { --script_->awakeHeld; }

private:
    std::shared_ptr<Script> script_;
};

class FakeTailscaleReader final : public TailscaleReader {
public:
    FakeTailscaleReader(TailscaleStatus status, QObject* parent, int delayMs = 0)
        : TailscaleReader(parent), status_(std::move(status)), delayMs_(delayMs) {}
    void start() override {
        QTimer::singleShot(delayMs_, this, [this] { emit finished(status_); });
    }

private:
    TailscaleStatus status_;
    int delayMs_;
};

class FakeTailscalePinger final : public TailscalePinger {
public:
    FakeTailscalePinger(TailscalePingResult result, int delayMs, QObject* parent)
        : TailscalePinger(parent), result_(std::move(result)), delayMs_(delayMs) {}
    void start() override {
        QTimer::singleShot(delayMs_, this, [this] { emit finished(result_); });
    }

private:
    TailscalePingResult result_;
    int delayMs_;
};

inline TailscalePingResult pongs(TailscalePath path, const QString& via, int milliseconds) {
    TailscalePingResult result;
    result.pongs.push_back(TailscalePong{path, via, milliseconds});
    return result;
}

inline app::RunController::FactoriesFor fakeFactories(const std::shared_ptr<Script>& script) {
    return [script](const Profile& profile) {
        SessionFactories factories;
        factories.probe = [script](const ProbeTarget&, QObject* parent) -> Probe* {
            const std::size_t index = std::min(static_cast<std::size_t>(script->probesCreated), script->statuses.size() - 1);
            ++script->probesCreated;
            ProbeResult result;
            result.status = script->statuses[index];
            result.detail = statusName(result.status);
            if (result.ready()) result.server = script->server;
            return new FakeProbe(result, script->probeDelayMs, parent);
        };
        factories.waker = [script](const WakeConfig&, QObject* parent) -> Waker* {
            ++script->wakersCreated;
            return new FakeWaker(script->wakeOk, parent);
        };
        if (profile.client.preset == ClientConfig::Preset::None) {
            factories.launcher = [](QObject* parent) -> Launcher* { return new NoLauncher(parent); };
        } else {
            factories.launcher = [script, client = profile.client](QObject* parent) -> Launcher* {
                const auto onStart = [script, client] {
                    script->launched.push_back(client);
                    if (script->onLaunch) script->onLaunch();
                };
                return new FakeLauncher(script->launchOk, script->launchPid, script->runningPid, parent, onStart, script->launchDelayMs);
            };
        }
        factories.tailscale = [script](QObject* parent) -> TailscaleReader* {
            ++script->readersAsked;
            if (script->tailscaleState.isEmpty()) return nullptr;
            TailscaleStatus status;
            status.available = true;
            status.backendState = script->tailscaleState;
            TailscalePeer peer;
            peer.dnsName = QStringLiteral("living-room-pc.example-tailnet.ts.net.");
            peer.addresses = {QStringLiteral("100.64.0.10")};
            peer.online = true;
            status.peers.push_back(peer);
            return new FakeTailscaleReader(status, parent, script->readersAsked > 1 ? script->lateReadMs : 0);
        };
        factories.tailscalePinger = [script](const TailscalePingRequest&, QObject* parent) -> TailscalePinger* {
            ++script->pingsAsked;
            return new FakeTailscalePinger(script->ping, script->pingDelayMs, parent);
        };
        factories.keepAwake = [script](const QString&) -> std::unique_ptr<KeepAwake> {
            return std::make_unique<FakeKeepAwake>(script);
        };
        return factories;
    };
}

inline Profile sampleProfile(const QString& name, bool withWake, bool withClient) {
    Profile profile;
    profile.name = name;
    profile.check.host = QStringLiteral("192.0.2.10");
    profile.pollIntervalMs = 5;
    profile.overallTimeoutMs = 2000;
    if (withWake) {
        WakeTarget target;
        target.destination = "192.0.2.255";
        profile.wake = WakeConfig{*MacAddress::parse("00:00:5E:00:53:2A"), target};
    }
    if (withClient) {
        profile.client.preset = ClientConfig::Preset::Custom;
        profile.client.path = QStringLiteral("/usr/bin/true");
    }
    return profile;
}

// A harmless stand-in for a client process: /bin/sleep, not a child of the test.
inline qint64 startSleeper(int seconds) {
    qint64 pid = 0;
    return QProcess::startDetached(QStringLiteral("/bin/sleep"), {QString::number(seconds)}, QString(), &pid) ? pid : 0;
}

inline bool processGone(qint64 pid) {
    return ::kill(static_cast<pid_t>(pid), 0) != 0 && errno == ESRCH;
}

// What the fake notifier and the fake Dock progress were asked to do.
struct SystemLog {
    std::vector<std::pair<QString, QString>> notifications;  // title, body
    std::vector<double> dock;                                // fractions; kDockCleared for clear()
    bool refuse = false;                                     // the fake system says notifications are off
    bool active = false;                                     // WakeDeck is the active application
};
constexpr double kDockCleared = -1.0;

class FakeNotifier final : public wakedeck::app::Notifier {
public:
    explicit FakeNotifier(std::shared_ptr<SystemLog> log) : log_(std::move(log)) {}
    bool available() const override { return true; }
    void notify(const QString& title, const QString& body) override {
        log_->notifications.emplace_back(title, body);
        if (log_->refuse) {
            // Later, as the real one would; twice, to show the window says it once.
            QTimer::singleShot(0, this, [this] { emit refused(); });
            QTimer::singleShot(0, this, [this] { emit refused(); });
        }
    }

private:
    std::shared_ptr<SystemLog> log_;
};

class FakeDockProgress final : public wakedeck::app::DockProgress {
public:
    explicit FakeDockProgress(std::shared_ptr<SystemLog> log) : log_(std::move(log)) {}
    void setProgress(double fraction) override { log_->dock.push_back(fraction); }
    void clear() override { log_->dock.push_back(kDockCleared); }

private:
    std::shared_ptr<SystemLog> log_;
};

inline int countOf(const std::vector<double>& values, double value) {
    return static_cast<int>(std::count(values.begin(), values.end(), value));
}
