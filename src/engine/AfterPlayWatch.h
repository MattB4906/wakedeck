// AfterPlayWatch: AfterPlayCheck with this Mac's own connection taken into
// account. Silence means something about the PC only while the Mac has a network
// and, for a Tailscale address or remote home network, while the tunnel is up.
#pragma once

#include <QObject>
#include <QString>
#include <functional>
#include <vector>

#include "AfterPlayCheck.h"
#include "LocalNetworks.h"
#include "Tailscale.h"

namespace wakedeck {

// This Mac has a network: an interface that is up, is neither loopback nor a
// tunnel, and has an address that it did not give itself (169.254.x.x).
bool macHasNetwork(const std::vector<InterfaceDescription>& interfaces);
// A tunnel with a Tailscale address (100.64.0.0/10) is up on this Mac.
bool macHasTailscaleTunnel(const std::vector<InterfaceDescription>& interfaces);

class AfterPlayWatch final : public QObject {
    Q_OBJECT
public:
    using InterfacesReader = std::function<std::vector<InterfaceDescription>()>;

    AfterPlayWatch(AfterPlayConfig config, ProbeFactory probe, TailscaleReaderFactory tailscale,
                   std::vector<InterfaceDescription> whenReady, QString homeDevice,
                   InterfacesReader interfaces = readLocalInterfaces, QObject* parent = nullptr);

    void start();

signals:
    // Once, never from inside start(). To stop early, delete the object.
    void finished(wakedeck::AfterPlayResult result, const QString& text);

private:
    void onChecked(AfterPlayResult result, const QString& text);
    void onTailscaleRead(const TailscaleStatus& status, const QString& text);

    AfterPlayConfig config_;
    TailscaleReaderFactory tailscale_;
    InterfacesReader interfaces_;
    std::vector<InterfaceDescription> whenReady_;
    QString homeDevice_;
    AfterPlayCheck* check_ = nullptr;
};

}  // namespace wakedeck
