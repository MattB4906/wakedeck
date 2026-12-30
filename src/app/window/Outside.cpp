#include "Outside.h"

#include <QDesktopServices>
#include <QFileInfo>
#include <QProcess>

#include "WhatHappened.h"
#include "app/SystemServices.h"
#include "engine/AppLocator.h"

namespace wakedeck::app {
namespace {

QString findTailscaleApp() {
    // From Tailscale's own site and from the App Store.
    for (const char* id : {"io.tailscale.ipn.macsys", "io.tailscale.ipn.macos"}) {
        if (const auto path = platform::applicationPathForBundleId(QLatin1String(id))) return *path;
    }
    const QString usual = QStringLiteral("/Applications/Tailscale.app");
    return QFileInfo(usual).isDir() ? usual : QString();
}

}  // namespace

Outside systemOutside() {
    if (!systemServicesAvailable()) {
        return {[](const QUrl&) { return false; }, [](const QString&) {}, [] { return QString(); }, isClientMissing};
    }
    return {[](const QUrl& url) { return QDesktopServices::openUrl(url); },
            [](const QString& path) { QProcess::startDetached(QStringLiteral("/usr/bin/open"), {QStringLiteral("-R"), path}); },
            findTailscaleApp, isClientMissing};
}

}  // namespace wakedeck::app
