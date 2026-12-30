#include "ReadinessCheck.h"

#include <QHostAddress>
#include <QLocale>
#include <QStringList>
#include <QTimer>
#include <algorithm>
#include <utility>

#include "Explain.h"
#include "HomeRoutes.h"

namespace wakedeck {
namespace {

using State = ReadinessState;
using Topic = ReadinessTopic;

// ---- Addresses ------------------------------------------------------------------

std::optional<quint32> ipv4(const QString& text) {
    QHostAddress address;
    if (!address.setAddress(text.trimmed()) || address.protocol() != QAbstractSocket::IPv4Protocol) return std::nullopt;
    return address.toIPv4Address();
}

bool isPrivate(quint32 address) {
    return (address >> 24) == 10 || (address >> 20) == 0xAC1 || (address >> 16) == 0xC0A8 || (address >> 16) == 0xA9FE;
}

// ---- Tailscale devices --------------------------------------------------------------

bool loginEnded(const TailscalePeer& device, const QDateTime& now) {
    return device.expired.value_or(false) || (device.keyExpiry.isValid() && device.keyExpiry <= now);
}

// Why a device may not forward anything now; empty when nothing speaks against it.
struct Trouble {
    ReadinessState state = ReadinessState::Attention;
    QString what;  // the second half of a sentence: "but ..."
    QString advice;
};

std::optional<Trouble> forwarderTrouble(const HomeDevice& device) {
    const QString& name = device.name;
    if (device.loginExpired) {
        return Trouble{State::Attention, QStringLiteral("but its Tailscale login has ended"),
                       QStringLiteral("Log in to Tailscale again on %1, then check again.").arg(name)};
    }
    const std::optional<bool> online = device.online;
    if (!online) {
        return Trouble{State::Unknown, QStringLiteral("but Tailscale does not say whether it is online"),
                       QStringLiteral("Look at %1: Tailscale must be connected on it.").arg(name)};
    }
    if (*online) return std::nullopt;
    return Trouble{State::Attention, QStringLiteral("but Tailscale shows it offline"),
                   QStringLiteral("Bring %1 online first, then check again.").arg(name)};
}

ReadinessItem item(Topic topic, const QString& title, State state, const QString& detail, const QString& advice = {}) {
    return ReadinessItem{topic, state, title, detail, state == State::Good ? QString() : advice};
}

QString dateText(const QDateTime& at) {
    return QLocale(QLocale::English).toString(at.toLocalTime().date(), QStringLiteral("d MMMM yyyy"));
}

QString daysText(qint64 days) {
    if (days <= 0) return QStringLiteral("today");
    return days == 1 ? QStringLiteral("tomorrow") : QStringLiteral("in %1 days").arg(days);
}

ReadinessItem loginItem(Topic topic, const QString& title, const TailscalePeer& device, const QString& where, const QDateTime& now) {
    const QString renew = QStringLiteral("Log in to Tailscale again on %1 before you leave.").arg(where);
    if (loginEnded(device, now)) {
        return item(topic, title, State::Attention, QStringLiteral("The login has ended."), renew);
    }
    if (!device.keyExpiry.isValid()) return item(topic, title, State::Good, QStringLiteral("Tailscale shows no end date for it."));
    const qint64 days = now.daysTo(device.keyExpiry);
    if (days < kLoginWarningDays) {
        return item(topic, title, State::Attention,
                    QStringLiteral("The login ends on %1, %2.").arg(dateText(device.keyExpiry), daysText(days)), renew);
    }
    return item(topic, title, State::Good, QStringLiteral("The login ends on %1.").arg(dateText(device.keyExpiry)));
}

// ---- Judging one computer ---------------------------------------------------------------

class Judge {
public:
    Judge(const Profile& profile, const ReadinessFacts& facts) : profile_(profile), facts_(facts), host_(profile.check.host.trimmed()) {
        const TailscaleStatus& status = facts_.tailscale;
        if (profile_.wake) {
            const WakeConfig& wake = *profile_.wake;
            // Do not issue login or availability warnings for a device that
            // cannot be involved in a local-only broadcast.
            if (wake.usesCommand() || wake.destinationMode == WakeDestination::Address ||
                (wake.backup && wake.backup->destinationMode == WakeDestination::Address)) {
                homeName_ = wake.homeDevice;
            }
        }
        if (status.running()) {
            pc_ = findTailscalePeer(status, host_);
            if (profile_.wake) {
                route_ = homeRouteOf(status, *profile_.wake, facts_.now);
                if (route_ && !route_->network) route_.reset();  // named but no covered packet destination
                if (route_) forwarder_ = findTailscalePeer(status, route_->device.host);
                home_ = homeName_.isEmpty() ? forwarder_ : findTailscalePeer(status, homeName_);
            }
            const auto covering = devicesCovering(homeDevices(status, facts_.now), host_);
            if (!covering.empty()) addressRoute_ = covering.front();
        }
        usesTailscale_ = looksLikeTailscale(host_) || pc_ || route_ || addressRoute_ || !homeName_.isEmpty();
    }

    std::vector<ReadinessItem> run() {
        items_.push_back(address());
        if (usesTailscale_) {
            items_.push_back(tailscale());
            if (facts_.tailscale.running()) {
                logins();
                homeDevice();
            }
        }
        items_.push_back(wakeRoute());
        clash();
        if (profile_.client.preset == ClientConfig::Preset::Moonlight) items_.push_back(pairing());
        items_.push_back(service());
        if (profile_.wake) {
            items_.push_back(backup());
            items_.push_back(lastWake());
        }
        return std::move(items_);
    }

private:
    ReadinessItem address() const {
        const QString title = QStringLiteral("Address of the PC");
        if (looksLikeTailscale(host_) || pc_) {
            if (facts_.tailscale.running() && !pc_) {
                return item(Topic::Address, title, State::Attention, QStringLiteral("%1 is not one of the devices Tailscale shows.").arg(host_),
                            QStringLiteral("Check the address, and that the PC is logged in to the same Tailscale network."));
            }
            return item(Topic::Address, title, State::Good, QStringLiteral("%1 is a Tailscale address.").arg(host_));
        }
        const std::optional<quint32> numeric = ipv4(host_);
        const bool localName = !numeric && (!host_.contains(QLatin1Char('.')) || host_.endsWith(QLatin1String(".local"), Qt::CaseInsensitive));
        const QString advice = QStringLiteral("Install Tailscale on the PC and use its Tailscale name as the address.");
        if (addressRoute_) {
            if (const auto trouble = forwarderTrouble(*addressRoute_)) {
                return item(Topic::Address, title, trouble->state,
                            QStringLiteral("%1 is reached through %2, %3.").arg(host_, addressRoute_->name, trouble->what), trouble->advice);
            }
            return item(Topic::Address, title, State::Good, QStringLiteral("%1 is reached through a device at home.").arg(host_));
        }
        if ((numeric && isPrivate(*numeric)) || localName) {
            return item(Topic::Address, title, State::Attention, QStringLiteral("%1 works only inside the PC's own network.").arg(host_), advice);
        }
        return item(Topic::Address, title, State::Unknown, QStringLiteral("WakeDeck cannot tell from here whether %1 works from other networks.").arg(host_),
                    QStringLiteral("Try it from another network, for example over your phone."));
    }

    ReadinessItem tailscale() const {
        const QString title = QStringLiteral("Tailscale on this Mac");
        const TailscaleStatus& status = facts_.tailscale;
        if (!status.available) {
            return item(Topic::Tailscale, title, State::Unknown, QStringLiteral("Tailscale gave WakeDeck no answer."),
                        QStringLiteral("Open Tailscale and check that it is connected."));
        }
        if (!status.running()) {
            return item(Topic::Tailscale, title, State::Attention, QStringLiteral("It is not connected (state: %1).").arg(status.backendState),
                        QStringLiteral("Turn Tailscale on, then check again."));
        }
        return item(Topic::Tailscale, title, State::Good, QStringLiteral("It is connected."));
    }

    void logins() {
        if (facts_.tailscale.self) {
            items_.push_back(loginItem(Topic::MacLogin, QStringLiteral("Tailscale login of this Mac"), *facts_.tailscale.self,
                                       QStringLiteral("this Mac"), facts_.now));
        }
        if (pc_) {
            items_.push_back(loginItem(Topic::PcLogin, QStringLiteral("Tailscale login of the PC"), *pc_, QStringLiteral("the PC"), facts_.now));
        }
        if (home_ && home_ != pc_) homeLogin(*home_);
        // Another device than the one named may be the one that forwards.
        if (forwarder_ && forwarder_ != home_ && forwarder_ != pc_) homeLogin(*forwarder_);
    }

    void homeLogin(const TailscalePeer& device) {
        items_.push_back(loginItem(Topic::HomeLogin, QStringLiteral("Tailscale login of %1").arg(device.displayName()), device,
                                   device.displayName(), facts_.now));
    }

    void homeDevice() {
        const QString& named = homeName_;
        if (!home_) {
            if (named.isEmpty()) return;
            items_.push_back(item(Topic::HomeDevice, QStringLiteral("Device at home"), State::Attention,
                                  QStringLiteral("%1 is not one of the devices Tailscale shows.").arg(named),
                                  QStringLiteral("Choose the device again in the computer's settings, or log it in to Tailscale.")));
            return;
        }
        const QString title = QStringLiteral("%1 at home").arg(home_->displayName());
        const std::optional<bool> online = home_->onlineState();
        if (!online) {
            items_.push_back(item(Topic::HomeDevice, title, State::Unknown, QStringLiteral("Tailscale does not say whether it is online."),
                                  QStringLiteral("Look at the device: Tailscale must be connected on it.")));
        } else if (*online) {
            items_.push_back(item(Topic::HomeDevice, title, State::Good, QStringLiteral("Tailscale shows it online.")));
        } else {
            const QString seen = home_->lastSeen.isValid()
                                     ? QStringLiteral(", last seen %1").arg(formatAgo(std::max<qint64>(0, home_->lastSeen.secsTo(facts_.now))))
                                     : QString();
            items_.push_back(item(Topic::HomeDevice, title, State::Attention, QStringLiteral("Tailscale shows it offline%1.").arg(seen),
                                  QStringLiteral("Switch it on, open Tailscale on it, and keep it from sleeping.")));
        }
    }

    ReadinessItem wakeRoute() const {
        const QString title = QStringLiteral("Way of the wake request");
        const auto answer = [&title](State state, const QString& detail, const QString& advice = {}) {
            return item(Topic::WakeRoute, title, state, detail, advice);
        };
        const QString throughHome = QStringLiteral("Let a device at home, such as an Apple TV with Tailscale, forward to your home network, "
                                                   "and send the wake request to that network's broadcast address.");
        if (!profile_.wake) {
            return answer(State::Unknown, QStringLiteral("No wake request is set up for this computer."),
                          QStringLiteral("Leave the PC on while you are away, or set up how to wake it."));
        }
        if (route_) {
            const HomeDevice& device = route_->device;
            if (const auto trouble = forwarderTrouble(device)) {
                return answer(trouble->state,
                              QStringLiteral("%1 forwards to your home network (%2), %3.").arg(device.name, route_->network->text(), trouble->what),
                              trouble->advice);
            }
            return answer(State::Good, QStringLiteral("%1 forwards it to your home network (%2).").arg(device.name, route_->network->text()));
        }
        if (profile_.wake->method == WakeMethod::Command) {
            return answer(State::Unknown, QStringLiteral("Your own command is set up. WakeDeck cannot tell whether it works from away."),
                          QStringLiteral("Try a real wake from another network, for example over your phone."));
        }
        const WakeConfig& wake = *profile_.wake;
        const auto backup = wake.backupConfig();
        const bool local = wake.destinationMode == WakeDestination::LocalNetworks;
        if (local && backup && backup->method == WakeMethod::Command) {
            return answer(State::Unknown, QStringLiteral("The main route is local. WakeDeck cannot check the backup command."),
                          QStringLiteral("Try a real wake from another network, for example over your phone."));
        }
        if (local && (!backup || backup->destinationMode == WakeDestination::LocalNetworks)) {
            return answer(State::Attention, QStringLiteral("The wake request goes only to the network this Mac is in."), throughHome);
        }
        const QString destination = QString::fromStdString(local ? backup->target.destination : wake.target.destination).trimmed();
        if (looksLikeTailscale(destination)) {
            return answer(State::Attention, QStringLiteral("The wake request goes to a Tailscale address, which a sleeping PC does not receive."),
                          throughHome);
        }
        const std::optional<quint32> address = ipv4(destination);
        if (!address || (!isPrivate(*address) && *address != 0xFFFFFFFFu)) {
            return answer(State::Unknown, QStringLiteral("WakeDeck cannot tell whether %1 passes the wake request on to the PC.").arg(destination),
                          QStringLiteral("Try a real wake from another network, for example over your phone."));
        }
        if (!facts_.tailscale.running()) {
            return answer(State::Unknown, QStringLiteral("Without Tailscale's answer it is not known whether %1 can be reached from away.").arg(destination),
                          QStringLiteral("Connect Tailscale on this Mac, then check again."));
        }
        if (home_ && home_->onlineState() == false) {
            return answer(State::Attention, QStringLiteral("Nothing forwards to %1 while %2 is offline.").arg(destination, home_->displayName()),
                          QStringLiteral("Bring it online first, then check again."));
        }
        return answer(State::Attention, QStringLiteral("No device on Tailscale forwards to %1.").arg(destination), throughHome);
    }

    void clash() {
        if (!route_) return;
        const QString title = QStringLiteral("Same addresses in two networks");
        QStringList seenAt{route_->device.directAddress};
        if (pc_) seenAt << pc_->curAddr;
        if (facts_.service) {
            const ProbeStatus reply = facts_.service->status;
            if (reply == ProbeStatus::Ready || reply == ProbeStatus::NotReady || reply == ProbeStatus::Refused) seenAt << host_;
        }
        const auto overlap = findNetworkClash(*route_->network, facts_.interfaces, seenAt);
        if (!overlap) {
            items_.push_back(item(Topic::NetworkClash, title, State::Good, QStringLiteral("No overlap with your home network was detected.")));
            return;
        }
        if (overlap->atHome) {
            items_.push_back(item(Topic::NetworkClash, title, State::Good, QStringLiteral("This Mac is in your home network now.")));
            return;
        }
        items_.push_back(item(Topic::NetworkClash, title, State::Unknown,
                              QStringLiteral("This Mac's network may be your home network, or another one that uses the same addresses (%1).")
                                  .arg(route_->network->text()),
                              QStringLiteral("If you are away and the PC does not wake, try another network, such as your phone's hotspot.")));
    }

    ReadinessItem pairing() const {
        const QString title = QStringLiteral("Moonlight on this Mac");
        if (!facts_.moonlight || !facts_.moonlight->ok) {
            return item(Topic::Pairing, title, State::Unknown, QStringLiteral("WakeDeck could not read which PCs Moonlight knows."),
                        QStringLiteral("Open Moonlight and check that the PC is there and paired."));
        }
        const QString id = facts_.service && facts_.service->server ? facts_.service->server->uniqueId : QString();
        const MoonlightHost* known = findMoonlightHost(facts_.moonlight->hosts, id, host_, profile_.name);
        const QString advice = QStringLiteral("At home, open Moonlight, add the PC and pair it with Sunshine.");
        if (!known) return item(Topic::Pairing, title, State::Attention, QStringLiteral("Moonlight does not know this PC."), advice);
        if (!known->serverCertificateSaved) {
            return item(Topic::Pairing, title, State::Attention, QStringLiteral("Moonlight knows this PC but is not paired with it."), advice);
        }
        return item(Topic::Pairing, title, State::Good, QStringLiteral("Moonlight has been paired with this PC."));
    }

    ReadinessItem service() const {
        const bool sunshine = profile_.check.kind == ProbeKind::Sunshine;
        const QString title = sunshine ? QStringLiteral("Sunshine") : QStringLiteral("Service on port %1").arg(profile_.check.port);
        const auto answer = [&title](State state, const QString& detail, const QString& advice = {}) {
            return item(Topic::Service, title, state, detail, advice);
        };
        if (!facts_.service) {
            return answer(State::Unknown, QStringLiteral("It was not checked."), QStringLiteral("Check again while the PC is on."));
        }
        switch (facts_.service->status) {
        case ProbeStatus::Ready: return answer(State::Good, QStringLiteral("It answers now."));
        case ProbeStatus::Refused:
            return answer(State::Attention, QStringLiteral("The connection was refused, so the PC seems to be on without it."),
                          QStringLiteral("Start it on the PC and let it start with Windows."));
        case ProbeStatus::NotReady:
            return answer(State::Attention, QStringLiteral("Something answers on its port, but not as expected."),
                          QStringLiteral("Check the port and the kind of check in the computer's settings."));
        case ProbeStatus::ResolveFailed:
            return answer(State::Attention, QStringLiteral("The name %1 was not found.").arg(host_), QStringLiteral("Check the address in the computer's settings."));
        case ProbeStatus::TimedOut:
        case ProbeStatus::Unreachable:
        case ProbeStatus::Error: break;
        }
        return answer(State::Unknown, QStringLiteral("It does not answer now, which is normal while the PC sleeps."),
                      QStringLiteral("Check again while the PC is on, or do a real wake test."));
    }

    ReadinessItem backup() const {
        const QString title = QStringLiteral("Second way to wake it");
        if (profile_.wake->backup) return item(Topic::BackupRoute, title, State::Good, QStringLiteral("A backup is set up and is used beside the first way."));
        return item(Topic::BackupRoute, title, State::Good, QStringLiteral("One route is set up. A backup is optional."));
    }

    ReadinessItem lastWake() const {
        const QString title = QStringLiteral("Last wake that worked");
        const QString test = QStringLiteral("Do a real wake test before you leave.");
        // The history knows only times. An entry made since the first run on record
        // belongs to one of the runs, and those also know how it went on.
        const QDateTime timed = facts_.lastTimed.value_or(QDateTime());
        const bool onRecord = std::any_of(facts_.runs.begin(), facts_.runs.end(),
                                          [&timed](const RunRecord& run) { return timed.isValid() && run.startedAt <= timed; });
        QDateTime worked = onRecord ? QDateTime() : timed;
        QDateTime failed;
        bool silentAgain = false;  // the latest failure: it woke, and did not stay ready
        for (const RunRecord& run : facts_.runs) {
            if (run.outcome == RunOutcome::WentSilent) {
                if (!failed.isValid() || run.startedAt > failed) {
                    failed = run.startedAt;
                    silentAgain = true;
                }
            } else if (run.wakeRequests > 0 && (run.outcome == RunOutcome::ReadyAfterWake || run.readyMs)) {
                if (!worked.isValid() || run.startedAt > worked) worked = run.startedAt;
            } else if (run.outcome == RunOutcome::TimedOut || run.outcome == RunOutcome::WakeFailed) {
                if (!failed.isValid() || run.startedAt > failed) {
                    failed = run.startedAt;
                    silentAgain = false;
                }
            }
        }
        if (failed.isValid() && (!worked.isValid() || failed > worked)) {
            const QString text = silentAgain ? QStringLiteral("The latest try, on %1, woke the PC, but it did not stay ready.")
                                             : QStringLiteral("The latest try, on %1, did not work.");
            return item(Topic::LastWake, title, State::Attention, text.arg(dateText(failed)), test);
        }
        if (!worked.isValid()) return item(Topic::LastWake, title, State::Attention, QStringLiteral("No wake of this PC is on record yet."), test);
        const QString detail = QStringLiteral("The last one was on %1.").arg(dateText(worked));
        return worked.daysTo(facts_.now) > kWakeTestWarningDays ? item(Topic::LastWake, title, State::Attention, detail, test)
                                                                : item(Topic::LastWake, title, State::Good, detail);
    }

    const Profile& profile_;
    const ReadinessFacts& facts_;
    QString host_;
    QString homeName_;
    const TailscalePeer* pc_ = nullptr;
    const TailscalePeer* home_ = nullptr;
    const TailscalePeer* forwarder_ = nullptr;
    std::optional<HomeRoute> route_;
    std::optional<HomeDevice> addressRoute_;
    bool usesTailscale_ = false;
    std::vector<ReadinessItem> items_;
};

}  // namespace

std::vector<ReadinessItem> judgeReadiness(const Profile& profile, const ReadinessFacts& facts) {
    return Judge(profile, facts).run();
}

int countReadiness(const std::vector<ReadinessItem>& items, ReadinessState state) {
    return static_cast<int>(std::count_if(items.begin(), items.end(), [state](const ReadinessItem& i) { return i.state == state; }));
}

QString summarizeReadiness(const std::vector<ReadinessItem>& items) {
    const int attention = countReadiness(items, State::Attention);
    const int unknown = countReadiness(items, State::Unknown);
    QString text = attention == 0   ? QStringLiteral("Nothing needs attention")
                   : attention == 1 ? QStringLiteral("1 thing needs attention")
                                    : QStringLiteral("%1 things need attention").arg(attention);
    if (unknown > 0) text += QStringLiteral(", %1 cannot be known from here").arg(unknown);
    return text + QLatin1Char('.');
}

QString formatReadiness(const std::vector<ReadinessItem>& items) {
    QStringList lines;
    for (const ReadinessItem& i : items) {
        const QString label = i.state == State::Good        ? QStringLiteral("OK")
                              : i.state == State::Attention ? QStringLiteral("CHECK")
                                                            : QStringLiteral("UNKNOWN");
        lines << QStringLiteral("%1 %2: %3").arg(label.leftJustified(8), i.title, i.detail);
        if (!i.advice.isEmpty()) lines << QString(9, QLatin1Char(' ')) + i.advice;
    }
    return lines.join(QLatin1Char('\n'));
}

ReadinessFactories readinessFactoriesFor(const QString& storePath) {
    return readinessFactories(RunLog(RunLog::pathBeside(storePath)), TimingHistory(TimingHistory::pathBeside(storePath)));
}

ReadinessFactories readinessFactories(const RunLog& log, const TimingHistory& history) {
    ReadinessFactories factories;
    factories.runs = [log](const QString& computer) { return log.runs(computer); };
    factories.lastTimed = [history](const QString& computer) -> std::optional<QDateTime> {
        const std::vector<TimingHistory::Entry> entries = history.entries(computer);
        return entries.empty() ? std::nullopt : std::make_optional(entries.back().at);
    };
    return factories;
}

ReadinessCheck::ReadinessCheck(Profile profile, ReadinessFactories factories, QObject* parent)
    : QObject(parent), profile_(std::move(profile)), factories_(std::move(factories)) {}

void ReadinessCheck::start() {
    if (started_) return;
    started_ = true;
    pending_ = 1;  // this function itself, so that nothing finishes before it has returned
    if (factories_.interfaces) facts_.interfaces = factories_.interfaces();
    if (factories_.moonlight && profile_.client.preset == ClientConfig::Preset::Moonlight) facts_.moonlight = factories_.moonlight();
    if (factories_.runs) facts_.runs = factories_.runs(profile_.name);
    if (factories_.lastTimed) facts_.lastTimed = factories_.lastTimed(profile_.name);
    if (TailscaleReader* reader = factories_.tailscale ? factories_.tailscale(this) : nullptr) {
        ++pending_;
        connect(reader, &TailscaleReader::finished, this, [this, reader](const TailscaleStatus& status) {
            reader->deleteLater();
            facts_.tailscale = status;
            finishWhenDone();
        });
        reader->start();
    }
    if (Probe* probe = factories_.probe ? factories_.probe(profile_.check, this) : nullptr) {
        ++pending_;
        connect(probe, &Probe::finished, this, [this, probe](const ProbeResult& result) {
            probe->deleteLater();
            facts_.service = result;
            finishWhenDone();
        });
        probe->start();
    }
    QTimer::singleShot(0, this, &ReadinessCheck::finishWhenDone);
}

void ReadinessCheck::finishWhenDone() {
    if (--pending_ > 0) return;
    if (factories_.now) facts_.now = factories_.now();
    emit finished(judgeReadiness(profile_, facts_));
}

}  // namespace wakedeck
