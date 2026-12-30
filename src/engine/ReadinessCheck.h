// ReadinessCheck: "can I leave the house and still play?" It looks at
// everything a wake from far away depends on and says of each thing whether it
// is good, needs attention or cannot be known from here. It only looks: nothing
// is woken, changed or written. The one thing it cannot replace is a real test,
// see WakeTest.h.
//
// The judgement is a pure function over what was read; ReadinessCheck reads it,
// through factories.
#pragma once

#include <QDateTime>
#include <QObject>
#include <QString>
#include <functional>
#include <optional>
#include <vector>

#include "LocalNetworks.h"
#include "Moonlight.h"
#include "ProbeResult.h"
#include "Profile.h"
#include "RunLog.h"
#include "ServiceProbe.h"
#include "Tailscale.h"
#include "TimingHistory.h"

namespace wakedeck {

enum class ReadinessState { Good, Attention, Unknown };

enum class ReadinessTopic {
    Address,        // whether the PC can be reached from another network at all
    Tailscale,      // connected on this Mac
    MacLogin,       // when each Tailscale login ends
    PcLogin,
    HomeLogin,
    HomeDevice,     // online
    WakeRoute,      // whether the wake request reaches the home network
    NetworkClash,   // this Mac's network uses the home network's addresses
    Pairing,        // Moonlight knows the PC
    Service,        // Sunshine, or another service, answers now
    BackupRoute,
    LastWake        // when a wake last worked
};

struct ReadinessItem {
    ReadinessTopic topic = ReadinessTopic::Address;
    ReadinessState state = ReadinessState::Unknown;
    QString title;   // "Tailscale on this Mac"
    QString detail;  // one sentence: what was found
    QString advice;  // one sentence: what to do; empty when it is good
};

// What was read. Whatever could not be read stays empty, which is not "bad".
struct ReadinessFacts {
    TailscaleStatus tailscale;
    std::vector<InterfaceDescription> interfaces;
    std::optional<MoonlightReadResult> moonlight;
    std::optional<ProbeResult> service;
    std::vector<RunRecord> runs;        // of this computer, newest first
    std::optional<QDateTime> lastTimed; // the newest entry of the timing history, which is older than the run log
    QDateTime now = QDateTime::currentDateTimeUtc();
};

constexpr int kLoginWarningDays = 45;
constexpr int kWakeTestWarningDays = 30;

// The items that apply to this computer, in the order of ReadinessTopic.
std::vector<ReadinessItem> judgeReadiness(const Profile& profile, const ReadinessFacts& facts);

// "Nothing needs attention.", "2 things need attention, 1 cannot be known from here."
QString summarizeReadiness(const std::vector<ReadinessItem>& items);
int countReadiness(const std::vector<ReadinessItem>& items, ReadinessState state);
// One line per item, "OK", "CHECK" or "UNKNOWN" first as in the PC check script,
// and the advice below it.
QString formatReadiness(const std::vector<ReadinessItem>& items);

struct ReadinessFactories {
    TailscaleReaderFactory tailscale = makeTailscaleReader;
    ProbeFactory probe = makeProbe;
    std::function<std::vector<InterfaceDescription>()> interfaces = readRouteInterfaces;
    std::function<MoonlightReadResult()> moonlight = [] { return readMoonlightFile(); };
    // Empty: nothing is known about earlier runs.
    std::function<std::vector<RunRecord>(const QString& computer)> runs;
    std::function<std::optional<QDateTime>(const QString& computer)> lastTimed;
    std::function<QDateTime()> now = [] { return QDateTime::currentDateTimeUtc(); };
};
// The real ones, with the records of earlier runs from these two files.
ReadinessFactories readinessFactories(const RunLog& log, const TimingHistory& history);
// The same, with the files beside this store.
ReadinessFactories readinessFactoriesFor(const QString& storePath);

// Emits finished() exactly once, never from inside start().
class ReadinessCheck final : public QObject {
    Q_OBJECT
public:
    ReadinessCheck(Profile profile, ReadinessFactories factories, QObject* parent = nullptr);
    void start();

signals:
    void finished(const std::vector<wakedeck::ReadinessItem>& items);

private:
    void finishWhenDone();

    Profile profile_;
    ReadinessFactories factories_;
    ReadinessFacts facts_;
    bool started_ = false;
    int pending_ = 0;
};

}  // namespace wakedeck
