// UpdateChecker: asks GitHub which WakeDeck release is the latest and compares
// its version with this one. The request carries nothing about the user, the
// Mac or this copy, and nothing is ever downloaded or installed: the result is
// at most the address of the release page.
#pragma once

#include <QDateTime>
#include <QNetworkAccessManager>
#include <QObject>
#include <QString>
#include <QUrl>
#include <optional>

class QNetworkReply;
class QTimer;

namespace wakedeck {

struct ReleaseVersion {
    int major = 0;
    int minor = 0;
    int patch = 0;
};
bool operator<(const ReleaseVersion& a, const ReleaseVersion& b);
bool operator==(const ReleaseVersion& a, const ReleaseVersion& b);

std::optional<ReleaseVersion> parseVersion(const QString& text);        // exactly "2.0.1"
std::optional<ReleaseVersion> parseReleaseTag(const QString& tag);      // exactly "wakedeck-v2.0.1"
// https, on github.com itself, and a page of WakeDeck's own repository.
bool isReleasePage(const QUrl& url);

enum class UpdateStatus { NewerAvailable, UpToDate, CouldNotCheck };

struct UpdateResult {
    UpdateStatus status = UpdateStatus::CouldNotCheck;
    QString version;  // of the latest release, "2.0.1"; empty when it could not be checked
    QUrl page;        // only with NewerAvailable
    QString text;     // a sentence for the user
};

// Reads GitHub's answer. Public so tests can feed it canned replies.
UpdateResult interpretLatestRelease(const QByteArray& body, const QString& currentVersion);

// True when the last check is a day or more ago, never happened, or lies in the
// future because the clock was changed.
bool updateCheckDue(const QDateTime& lastChecked, const QDateTime& now);

class UpdateChecker final : public QObject {
    Q_OBJECT
public:
    static constexpr int kTimeLimitMs = 10000;
    static QUrl defaultBaseUrl();  // https://api.github.com

    explicit UpdateChecker(QString currentVersion, QObject* parent = nullptr);
    // Tests pass the address of a local server and a short limit.
    UpdateChecker(QString currentVersion, QUrl baseUrl, int timeLimitMs, QObject* parent = nullptr);

    void start();

signals:
    void finished(const wakedeck::UpdateResult& result);

private:
    void onReply();
    void finish(const UpdateResult& result);

    QString currentVersion_;
    QUrl baseUrl_;
    int timeLimitMs_;
    QNetworkAccessManager manager_;
    QNetworkReply* reply_ = nullptr;
    QTimer* limit_ = nullptr;
    bool started_ = false;
    bool done_ = false;
};

}  // namespace wakedeck
