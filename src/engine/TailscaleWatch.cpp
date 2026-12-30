#include "TailscaleWatch.h"

#include <QTimer>
#include <algorithm>
#include <utility>

namespace wakedeck {
namespace {

constexpr int kPingLimitMs = 2000;
// The first answers often come through a relay while a direct way is still
// being found, so the way is measured with up to a few pings, until one came
// directly, and the last one counts.
constexpr int kPathPings = 3;

}  // namespace

QString relayRegionName(const QString& code) {
    static const std::pair<const char*, const char*> regions[] = {
        {"ams", "Amsterdam"},   {"blr", "Bangalore"}, {"dbi", "Dubai"},        {"den", "Denver"},
        {"dfw", "Dallas"},      {"fra", "Frankfurt"}, {"hel", "Helsinki"},     {"hkg", "Hong Kong"},
        {"hnl", "Honolulu"},    {"iad", "Ashburn"},   {"jnb", "Johannesburg"}, {"lax", "Los Angeles"},
        {"lhr", "London"},      {"mad", "Madrid"},    {"mia", "Miami"},        {"nai", "Nairobi"},
        {"nue", "Nuremberg"},   {"nyc", "New York"},  {"ord", "Chicago"},      {"par", "Paris"},
        {"sao", "São Paulo"},   {"sea", "Seattle"},   {"sfo", "San Francisco"}, {"sin", "Singapore"},
        {"syd", "Sydney"},      {"tok", "Tokyo"},     {"tor", "Toronto"},      {"waw", "Warsaw"},
    };
    const QString wanted = code.trimmed().toLower();
    for (const auto& [key, name] : regions) {
        if (wanted == QLatin1String(key)) return QString::fromUtf8(name);
    }
    return {};
}

QString describePath(const TailscalePong& pong) {
    const QString time = pong.milliseconds ? QStringLiteral(", %1 ms").arg(*pong.milliseconds) : QString();
    switch (pong.path) {
    case TailscalePath::Direct: return QStringLiteral("Connected directly%1").arg(time);
    case TailscalePath::PeerRelay:
        return QStringLiteral("Connected through another device of your Tailscale network%1").arg(time);
    case TailscalePath::Derp: {
        const QString region = relayRegionName(pong.via);
        QString relay = QStringLiteral("a relay");
        if (!region.isEmpty()) {
            relay += QStringLiteral(" in %1").arg(region);
        } else if (!pong.via.isEmpty()) {
            relay += QStringLiteral(" (%1)").arg(pong.via);
        }
        return QStringLiteral("Connected through %1%2: picture quality may suffer").arg(relay, time);
    }
    case TailscalePath::Unknown: break;
    }
    return {};
}

TailscaleWatch::TailscaleWatch(QString host, TailscaleReaderFactory reader, TailscalePingerFactory pinger,
                               TailscaleWatchConfig config, QObject* parent)
    : QObject(parent),
      host_(host.trimmed()),
      readerFactory_(std::move(reader)),
      pingerFactory_(std::move(pinger)),
      config_(config) {
    timer_ = new QTimer(this);
    timer_->setSingleShot(true);  // counted from the answer, so two reads never overlap
    connect(timer_, &QTimer::timeout, this, &TailscaleWatch::poll);
}

void TailscaleWatch::begin(const TailscaleStatus& known) {
    if (phase_ != Phase::Off) return;
    phase_ = Phase::Following;
    ++round_;
    connected_ = known.running();
    if (const TailscalePeer* peer = findTailscalePeer(known, host_)) online_ = peer->onlineState();
    timer_->start(config_.statusIntervalMs);
}

void TailscaleWatch::stop() {
    phase_ = Phase::Off;
    ++round_;
    timer_->stop();
}

// ---- Asking the tool --------------------------------------------------------

// Both call `then` later, exactly once, unless the round has changed by then.
void TailscaleWatch::readStatus(std::function<void(const TailscaleStatus&)> then) {
    TailscaleReader* reader = readerFactory_ ? readerFactory_(this) : nullptr;
    if (!reader) {
        QTimer::singleShot(0, this, [this, round = round_, then = std::move(then)] {
            if (round == round_) then(TailscaleStatus());
        });
        return;
    }
    connect(reader, &TailscaleReader::finished, this,
            [this, reader, round = round_, then = std::move(then)](const TailscaleStatus& status) {
                reader->deleteLater();
                if (round == round_) then(status);
            });
    reader->start();
}

void TailscaleWatch::ping(int count, std::function<void(const TailscalePingResult&)> then) {
    TailscalePingRequest request;
    request.host = host_;
    request.count = count;
    request.timeoutMs = kPingLimitMs;
    request.untilDirect = count > 1;
    TailscalePinger* pinger = pingerFactory_ ? pingerFactory_(request, this) : nullptr;
    if (!pinger) {
        QTimer::singleShot(0, this, [this, round = round_, then = std::move(then)] {
            if (round == round_) then(TailscalePingResult());
        });
        return;
    }
    connect(pinger, &TailscalePinger::finished, this,
            [this, pinger, round = round_, then = std::move(then)](const TailscalePingResult& result) {
                pinger->deleteLater();
                if (round == round_) then(result);
            });
    pinger->start();
}

// ---- While the run waits ------------------------------------------------------

void TailscaleWatch::poll() {
    if (phase_ != Phase::Following) return;
    readStatus([this](const TailscaleStatus& status) { onPolled(status); });
}

void TailscaleWatch::onPolled(const TailscaleStatus& status) {
    timer_->start(config_.statusIntervalMs);
    if (status.available) noteShown(status);  // otherwise the tool did not say: nothing has changed
}

void TailscaleWatch::noteShown(const TailscaleStatus& status) {
    if (status.running() != connected_) {
        connected_ = status.running();
        if (!connected_) {
            emit changed(QStringLiteral("Tailscale is no longer connected on this Mac (state: %1)").arg(status.backendState), true);
            return;
        }
        misses_ = 0;  // what was found out before no longer counts
        pinged_ = false;
        emit changed(QStringLiteral("Tailscale is connected on this Mac again"), false);
        if (phase_ != Phase::Following) return;  // whoever heard it ended the run
    }
    if (!connected_) return;
    const TailscalePeer* peer = findTailscalePeer(status, host_);
    const std::optional<bool> now = peer ? peer->onlineState() : std::nullopt;
    if (!now || now == online_) return;
    online_ = now;
    misses_ = 0;
    pinged_ = false;
    emit changed(*now ? QStringLiteral("Tailscale now shows %1 online").arg(peer->displayName())
                      : QStringLiteral("Tailscale now shows %1 offline").arg(peer->displayName()),
                 false);
}

void TailscaleWatch::checkMissed() {
    if (phase_ != Phase::Following || !connected_ || !online_.value_or(false) || pinged_) return;
    if (++misses_ < config_.missesBeforePing) return;
    pinged_ = true;
    ping(1, [this](const TailscalePingResult& result) {
        if (result.answered()) emit answered();
    });
}

// ---- At the time limit -----------------------------------------------------------

void TailscaleWatch::conclude() {
    stop();
    phase_ = Phase::Concluding;
    statusDone_ = pingDone_ = false;
    readStatus([this](const TailscaleStatus& status) {
        if (status.available && !status.running()) {
            shown_ = TailscaleAtTimeout::NotRunning;
        } else if (const TailscalePeer* peer = status.available ? findTailscalePeer(status, host_) : nullptr) {
            if (const std::optional<bool> online = peer->onlineState()) {
                shown_ = *online ? TailscaleAtTimeout::DeviceOnline : TailscaleAtTimeout::DeviceOffline;
            }
        }
        statusDone_ = true;
        finishConclusion();
    });
    ping(1, [this](const TailscalePingResult& result) {
        if (result.answered()) ping_ = PingAtTimeout::Answered;
        else if (result.noReply()) ping_ = PingAtTimeout::NoReply;
        pingDone_ = true;
        finishConclusion();
    });
}

void TailscaleWatch::finishConclusion() {
    if (!statusDone_ || !pingDone_) return;
    stop();
    emit concluded(shown_, ping_);
}

// ---- Once the service is ready ------------------------------------------------------

void TailscaleWatch::measurePath() {
    stop();
    phase_ = Phase::Measuring;
    ping(kPathPings, [this](const TailscalePingResult& result) {
        stop();
        if (const TailscalePong* pong = result.last()) emit pathMeasured(*pong);
        emit pathSettled();
    });
}

}  // namespace wakedeck
