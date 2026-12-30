#include "SshHelp.h"

#include <QHostAddress>
#include <QRegularExpression>

namespace wakedeck {
namespace {

constexpr int kLongestUser = 104;  // what Windows allows for "domain\user" and a little more
constexpr int kLongestHost = 253;

}  // namespace

QString sshUserError(const QString& user) {
    static const QRegularExpression allowed(QStringLiteral("\\A[A-Za-z0-9._\\\\-]+\\z"));
    if (user.isEmpty()) return QStringLiteral("no user name is given");
    if (user.size() > kLongestUser) return QStringLiteral("the user name is too long");
    if (user.startsWith(QLatin1Char('-'))) return QStringLiteral("the user name must not start with a dash");
    if (!allowed.match(user).hasMatch()) {
        return QStringLiteral("the user name may contain only letters without accents, digits, dots, dashes, underscores and a backslash");
    }
    return {};
}

QString sshHostError(const QString& host) {
    static const QRegularExpression name(QStringLiteral("\\A[A-Za-z0-9_][A-Za-z0-9_-]*(\\.[A-Za-z0-9_][A-Za-z0-9_-]*)*\\.?\\z"));
    static const QRegularExpression ipv6(QStringLiteral("\\A[0-9A-Fa-f:.]+\\z"));
    if (host.isEmpty()) return QStringLiteral("no address is given");
    if (host.size() > kLongestHost) return QStringLiteral("the address is too long");
    if (name.match(host).hasMatch()) return {};
    if (ipv6.match(host).hasMatch() && host.contains(QLatin1Char(':')) && !QHostAddress(host).isNull()) return {};
    return QStringLiteral("the address may contain only a host name or an IP address");
}

std::optional<QUrl> sshUrl(const QString& user, const QString& host) {
    const QString who = user.trimmed();
    const QString where = host.trimmed();
    if (!sshUserError(who).isEmpty() || !sshHostError(where).isEmpty()) return std::nullopt;
    QUrl url;
    url.setScheme(QStringLiteral("ssh"));
    url.setUserName(who, QUrl::DecodedMode);
    url.setHost(where);
    if (!url.isValid() || url.host().isEmpty()) return std::nullopt;
    return url;
}

QString restartSunshineCommand() {
    return QStringLiteral("powershell -NoProfile -Command \"Restart-Service -Name SunshineService\"");
}

}  // namespace wakedeck
