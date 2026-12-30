// HomeRoutes: which devices of the user's Tailscale network forward to the home
// network, and whether a wake request can reach it through them. A sleeping
// computer is not on Tailscale, so away from home its wake request travels
// through such a device: an Apple TV, a small computer, a router.
//
// Pure functions over what Tailscale and this Mac's interfaces say. They are
// for telling the user, never for choosing where packets go: the Mac's own
// routing does that.
#pragma once

#include <QDateTime>
#include <QString>
#include <QStringList>
#include <optional>
#include <vector>

#include "LocalNetworks.h"
#include "QtWaker.h"
#include "Tailscale.h"

namespace wakedeck {

struct HomeNetwork {
    QHostAddress address;  // 192.168.1.0
    int prefixLength = 0;  // 24

    bool contains(const QHostAddress& ip) const;
    QString text() const;       // "192.168.1.0/24"
    QString broadcast() const;  // "192.168.1.255": where a wake request for this network goes
};

// A private IPv4 network with room for a broadcast address, from "192.168.1.0/24".
// Nothing for a single address, IPv6, public addresses, Tailscale's own ones and
// the default route of an exit node.
std::optional<HomeNetwork> parseHomeNetwork(const QString& route);

struct HomeDevice {
    QString name;  // as Tailscale shows it, e.g. "apple-tv"
    QString kind;  // in plain words, e.g. "Apple TV"; see deviceKind()
    QString host;  // to ping it
    std::vector<HomeNetwork> networks;
    std::optional<bool> online;  // empty: Tailscale did not say
    QDateTime lastSeen;          // invalid: not reported
    QDateTime loginEnds;         // invalid: no end reported
    bool loginExpired = false;
    QString directAddress;       // "192.168.1.20:41641" while a direct path is in use
};

// "tvOS" is "Apple TV", "windows" is "Windows PC"; "device" when unknown.
QString deviceKind(const QString& os);

// Every device that forwards to at least one such network, in Tailscale's order.
std::vector<HomeDevice> homeDevices(const TailscaleStatus& status, const QDateTime& now = QDateTime::currentDateTimeUtc());

// The devices whose networks contain this destination, an IPv4 address: the most
// exact network first, and among equals a usable device first. Empty for a host
// name, which only the system can resolve.
std::vector<HomeDevice> devicesCovering(const std::vector<HomeDevice>& devices, const QString& destination);

// Why the device probably passes nothing on now: "offline, last seen 3 h ago" or
// "with an expired login". Empty when Tailscale shows no problem or does not say.
QString homeDeviceProblem(const HomeDevice& device, const QDateTime& now = QDateTime::currentDateTimeUtc());

// The way the packets of a wake take home.
struct HomeRoute {
    HomeDevice device;
    std::optional<HomeNetwork> network;  // empty: known only as the profile's home device
    QString destination;                 // the wake destination inside it, or empty
};
// First covered address, main route before backup. Otherwise the named home
// device, unless all packets go to this Mac's local networks.
std::optional<HomeRoute> homeRouteOf(const TailscaleStatus& status, const WakeConfig& wake,
                                     const QDateTime& now = QDateTime::currentDateTimeUtc());

// "Tailscale shows apple-tv (Apple TV), ..., offline. The wake request may not
// arrive"; empty when there is no problem to tell.
QString describeHomeProblem(const HomeRoute& route, const QDateTime& now = QDateTime::currentDateTimeUtc());

// This Mac is on a network that uses the same addresses as the home network. It
// may be the home network itself.
struct NetworkClash {
    QString interfaceName;  // "en0"
    HomeNetwork local;
    // The Mac sends packets for the home network out here, not through the home
    // device: its own network is at least as exact as the forwarded one.
    bool sentHere = false;
    bool atHome = false;    // a fact, see findNetworkClash()
};
// Looks at interfaces that are up, not loopback and not a tunnel. This Mac is at
// home when one of `seenAt` is inside its own network: the addresses at which a
// device from home was reached directly or the check host answered, with or
// without a port. Without such a fact it stays open.
std::optional<NetworkClash> findNetworkClash(const HomeNetwork& home, const std::vector<InterfaceDescription>& interfaces,
                                             const QStringList& seenAt);
QString describeClash(const NetworkClash& clash);  // empty at home

}  // namespace wakedeck
