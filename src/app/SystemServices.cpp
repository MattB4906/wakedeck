#include "SystemServices.h"

#include <QClipboard>
#include <QDesktopServices>
#include <QGuiApplication>

namespace wakedeck::app {

bool systemServicesAvailable() {
    return QGuiApplication::platformName() == QLatin1String("cocoa");
}

std::unique_ptr<Notifier> makeDefaultNotifier() {
    if (systemServicesAvailable()) return platform::makeSystemNotifier();
    return std::make_unique<NoNotifier>();
}

std::unique_ptr<DockProgress> makeDefaultDockProgress() {
    if (systemServicesAvailable()) return platform::makeSystemDockProgress();
    return std::make_unique<NoDockProgress>();
}

std::unique_ptr<DockMenu> makeDefaultDockMenu() {
    if (systemServicesAvailable()) return platform::makeSystemDockMenu();
    return std::make_unique<NoDockMenu>();
}

bool openInSystem(const QUrl& url) {
    return systemServicesAvailable() && QDesktopServices::openUrl(url);
}

bool copyToClipboard(const QString& text) {
    if (!qobject_cast<QGuiApplication*>(QCoreApplication::instance())) return false;
    QGuiApplication::clipboard()->setText(text);
    return true;
}

}  // namespace wakedeck::app
