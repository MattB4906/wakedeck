#include "UpdateChecker.h"

#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QRegularExpression>
#include <QTimer>
#include <tuple>
#include <utility>

namespace wakedeck {
namespace {

constexpr qint64 kLargestAnswer = 2 * 1024 * 1024;  // bytes; the real one is a few kilobytes
constexpr qint64 kDaySeconds = 24 * 60 * 60;

UpdateResult couldNotCheck(const QString& why) {
    UpdateResult result;
    result.text = QStringLiteral("Could not check for updates: %1.").arg(why);
    return result;
}

QString versionText(const ReleaseVersion& version) {
    return QStringLiteral("%1.%2.%3").arg(version.major).arg(version.minor).arg(version.patch);
}

}  // namespace

bool operator<(const ReleaseVersion& a, const ReleaseVersion& b) {
    return std::tie(a.major, a.minor, a.patch) < std::tie(b.major, b.minor, b.patch);
}

bool operator==(const ReleaseVersion& a, const ReleaseVersion& b) {
    return std::tie(a.major, a.minor, a.patch) == std::tie(b.major, b.minor, b.patch);
}

std::optional<ReleaseVersion> parseVersion(const QString& text) {
    static const QRegularExpression pattern(
        QStringLiteral("\\A(0|[1-9][0-9]{0,5})\\.(0|[1-9][0-9]{0,5})\\.(0|[1-9][0-9]{0,5})\\z"));
    const QRegularExpressionMatch match = pattern.match(text);
    if (!match.hasMatch()) return std::nullopt;
    return ReleaseVersion{match.captured(1).toInt(), match.captured(2).toInt(), match.captured(3).toInt()};
}

std::optional<ReleaseVersion> parseReleaseTag(const QString& tag) {
    const QString prefix = QStringLiteral("wakedeck-v");
    if (!tag.startsWith(prefix)) return std::nullopt;
    return parseVersion(tag.mid(prefix.size()));
}

bool isReleasePage(const QUrl& url) {
    if (!url.isValid() || url.scheme() != QLatin1String("https") || url.host() != QLatin1String("github.com")) return false;
    if (url.port() != -1 || !url.userInfo().isEmpty() || url.hasQuery() || url.hasFragment()) return false;
    // Plain characters only, so that nothing encoded can lead out of the folder.
    static const QRegularExpression path(QStringLiteral("\\A/MattB4906/wakedeck/releases(/[A-Za-z0-9._-]+)*\\z"));
    const QString text = url.path(QUrl::FullyEncoded);
    return path.match(text).hasMatch() && !text.contains(QLatin1String(".."));
}

UpdateResult interpretLatestRelease(const QByteArray& body, const QString& currentVersion) {
    const std::optional<ReleaseVersion> current = parseVersion(currentVersion);
    if (!current) return couldNotCheck(QStringLiteral("this copy of WakeDeck has no regular version number"));
    const QJsonDocument document = QJsonDocument::fromJson(body);
    if (!document.isObject()) return couldNotCheck(QStringLiteral("GitHub's answer was not understood"));
    const QJsonObject release = document.object();
    if (release.value(QLatin1String("draft")).toBool() || release.value(QLatin1String("prerelease")).toBool()) {
        return couldNotCheck(QStringLiteral("GitHub shows no finished release"));
    }
    const std::optional<ReleaseVersion> latest = parseReleaseTag(release.value(QLatin1String("tag_name")).toString());
    if (!latest) return couldNotCheck(QStringLiteral("the latest release on GitHub has no WakeDeck version number"));

    UpdateResult result;
    result.version = versionText(*latest);
    if (!(*current < *latest)) {
        result.status = UpdateStatus::UpToDate;
        result.text = QStringLiteral("WakeDeck %1 is up to date.").arg(currentVersion);
        return result;
    }
    const QUrl page(release.value(QLatin1String("html_url")).toString(), QUrl::StrictMode);
    if (!isReleasePage(page)) return couldNotCheck(QStringLiteral("GitHub's answer gave an unexpected page address"));
    result.status = UpdateStatus::NewerAvailable;
    result.page = page;
    result.text = QStringLiteral("WakeDeck %1 is available. You have %2.").arg(result.version, currentVersion);
    return result;
}

bool updateCheckDue(const QDateTime& lastChecked, const QDateTime& now) {
    if (!lastChecked.isValid() || lastChecked > now) return true;
    return lastChecked.secsTo(now) >= kDaySeconds;
}

QUrl UpdateChecker::defaultBaseUrl() {
    return QUrl(QStringLiteral("https://api.github.com"));
}

UpdateChecker::UpdateChecker(QString currentVersion, QObject* parent)
    : UpdateChecker(std::move(currentVersion), defaultBaseUrl(), kTimeLimitMs, parent) {}

UpdateChecker::UpdateChecker(QString currentVersion, QUrl baseUrl, int timeLimitMs, QObject* parent)
    : QObject(parent), currentVersion_(std::move(currentVersion)), baseUrl_(std::move(baseUrl)), timeLimitMs_(timeLimitMs) {}

void UpdateChecker::start() {
    if (started_) return;
    started_ = true;

    QUrl url = baseUrl_;
    url.setPath(QStringLiteral("/repos/MattB4906/wakedeck/releases/latest"));
    QNetworkRequest request(url);
    request.setRawHeader("User-Agent", "WakeDeck");
    request.setRawHeader("Accept", "application/vnd.github+json");
    request.setRawHeader("Accept-Language", "en");  // Qt would send the Mac's own language
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
    request.setAttribute(QNetworkRequest::CookieLoadControlAttribute, QNetworkRequest::Manual);
    request.setAttribute(QNetworkRequest::CookieSaveControlAttribute, QNetworkRequest::Manual);
    request.setAttribute(QNetworkRequest::AuthenticationReuseAttribute, QNetworkRequest::Manual);

    // Qt's own transfer timeout starts again with every byte; this one is for the whole check.
    limit_ = new QTimer(this);
    limit_->setSingleShot(true);
    connect(limit_, &QTimer::timeout, this, [this] { finish(couldNotCheck(QStringLiteral("GitHub did not answer in time"))); });
    limit_->start(timeLimitMs_);

    reply_ = manager_.get(request);
    connect(reply_, &QNetworkReply::downloadProgress, this, [this](qint64 received, qint64 total) {
        if (received > kLargestAnswer || total > kLargestAnswer) {
            finish(couldNotCheck(QStringLiteral("GitHub's answer was not understood")));
        }
    });
    // Queued: an address that cannot be asked at all is reported from inside get().
    connect(reply_, &QNetworkReply::finished, this, [this] { onReply(); }, Qt::QueuedConnection);
}

void UpdateChecker::onReply() {
    if (done_ || !reply_) return;
    const int status = reply_->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    if (status == 200 && reply_->error() == QNetworkReply::NoError) {
        finish(interpretLatestRelease(reply_->readAll(), currentVersion_));
    } else if (status > 0 && status != 200) {
        finish(couldNotCheck(QStringLiteral("GitHub answered with status %1").arg(status)));
    } else {
        finish(couldNotCheck(QStringLiteral("GitHub could not be reached")));
    }
}

void UpdateChecker::finish(const UpdateResult& result) {
    if (done_) return;
    done_ = true;
    limit_->stop();
    reply_->disconnect(this);
    reply_->abort();  // no effect on a finished one
    reply_->deleteLater();
    reply_ = nullptr;
    emit finished(result);
}

}  // namespace wakedeck
