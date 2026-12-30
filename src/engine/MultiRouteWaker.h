// MultiRouteWaker: sends one wake request over two routes side by side, for
// example a packet on this network and a command that runs at home. Neither
// waits for the other, and each route's own result is kept and named.
#pragma once

#include <QString>
#include <vector>

#include "QtWaker.h"

namespace wakedeck {

struct WakeRouteResult {
    QString name;  // "main route"
    bool finished = false;
    bool ok = false;
    QString summary;  // the route's own words
    WakeResult counts;  // its packets and commands
};

// Takes ownership of both wakers. Without a backup it behaves like the primary
// alone, whose summary it passes on unchanged.
class MultiRouteWaker final : public Waker {
    Q_OBJECT
public:
    // How long the other route may take after one is done before underway() goes
    // out; most pairs end within that time and are reported in one go.
    static constexpr int kDefaultPatienceMs = 1500;

    explicit MultiRouteWaker(Waker* primary, Waker* backup = nullptr, QObject* parent = nullptr);
    MultiRouteWaker(Waker* primary, const QString& primaryName, Waker* backup, const QString& backupName,
                    QObject* parent = nullptr);

    void setPatienceMs(int ms) { patienceMs_ = ms; }
    // finished(ok, summary) follows once both have ended; ok when either sent.
    void start() override;
    const std::vector<WakeRouteResult>& results() const { return results_; }

private:
    void add(Waker* waker, const QString& name);
    void onRouteFinished(std::size_t index, bool ok, const QString& summary);
    void finishIfAllEnded();
    void announceWhenSlow();
    WakeResult combined() const;

    std::vector<Waker*> wakers_;
    std::vector<WakeRouteResult> results_;
    bool started_ = false;
    bool finishing_ = false;
    bool waitingForOther_ = false;  // one route is done; announceWhenSlow() ran
    int patienceMs_ = kDefaultPatienceMs;
};

}  // namespace wakedeck
