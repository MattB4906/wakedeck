// ComputerSetup: the thinking behind the setup assistant, without any window:
// which computers to offer, what somebody typed as an address, and the profile
// that comes out of the answers.
#pragma once

#include <QString>
#include <QStringList>
#include <functional>
#include <optional>
#include <vector>

#include "core/MacAddress.h"
#include "engine/Moonlight.h"
#include "engine/Profile.h"
#include "engine/Tailscale.h"

namespace wakedeck {

// One computer to pick from: what Moonlight has saved and what Tailscale shows
// about the same machine, put together.
struct ComputerChoice {
    QString name;
    QString address;       // where to reach it: its Tailscale name when it has one, which works from anywhere
    quint16 port = 47989;
    QString localAddress;  // its address on the home network, when known
    std::optional<MacAddress> mac;

    QString uuid;          // Sunshine ID saved by Moonlight when known
    bool inMoonlight = false;
    bool paired = false;   // Moonlight has saved the PC's certificate
    QStringList apps;      // the apps Moonlight has saved for it

    bool inTailscale = false;
    std::optional<bool> online;  // as Tailscale shows it
};

// Moonlight's computers first, in its order, then the other devices Tailscale
// shows that could be a PC; phones, tablets and TV boxes are left out.
std::vector<ComputerChoice> computerChoices(const std::vector<MoonlightHost>& hosts, const TailscaleStatus& status);

// "Saved in Moonlight, online in Tailscale"
QString describe(const ComputerChoice& choice);

// What somebody typed: "192.168.1.10", "gaming-pc.local", "pc.example.net:47989",
// or a Sunshine web address (its web port and path do not apply to streaming).
std::optional<ComputerChoice> choiceFromTypedAddress(const QString& text, QString* error);

// 10.x.x.x, 172.16-31.x.x or 192.168.x.x: an address inside a home network.
bool isHomeNetworkAddress(const QString& address);

// A device that is always on at home and passes packets on to the home network.
struct HomeDeviceOption {
    QString name;              // as Tailscale knows it; saved as wake.homeDevice
    QString type;              // in plain words: "Apple TV", "Linux"; may be empty
    QString broadcastAddress;  // where a wake request for that network goes, e.g. "192.168.1.255"
    std::optional<bool> online;
    int prefixLength = 0;      // number of network bits in the advertised route, 0 if unknown

    bool covers(const QString& localAddress) const;
};
QString describe(const HomeDeviceOption& device);
// Prefer a route to the PC's home address, then an online device. -1 if there are none.
int preferredHomeDevice(const std::vector<HomeDeviceOption>& devices, const QString& localAddress);

// Finds such devices in what Tailscale shows. Empty function: none is ever found.
using HomeDeviceFinder = std::function<std::vector<HomeDeviceOption>(const TailscaleStatus&)>;

struct SetupAnswers {
    enum class Wake { ThisNetwork, HomeDevice, Command, AlwaysOn };

    QString name;
    ComputerChoice computer;
    Wake wake = Wake::ThisNetwork;
    std::optional<MacAddress> mac;         // ThisNetwork and HomeDevice
    std::optional<HomeDeviceOption> homeDevice;  // HomeDevice
    QString program;                       // Command
    QStringList arguments;
    QString app;                           // empty: only open Moonlight
};

// What one check of the new computer means, in plain words. `tailscale` is what
// Tailscale showed just after it; unavailable when it was not asked.
QString explainFirstCheck(const ProbeTarget& target, const ProbeResult& result, const TailscaleStatus& tailscale);

// The finished profile, checked by the rules the profiles file goes through.
std::optional<Profile> profileFromAnswers(const SetupAnswers& answers, QString* error);

}  // namespace wakedeck
