// UpdateService: when WakeDeck looks for a newer release. By itself only when
// the user switched that on, and then at most once a day; at any time when the
// user asks. It keeps the setting and the time of the last look, and reports
// through signals; it never downloads anything.
#pragma once

#include <QDateTime>
#include <QObject>
#include <QSettings>
#include <QString>
#include <functional>
#include <memory>

#include "engine/UpdateChecker.h"

class QTimer;

namespace wakedeck::app {

class UpdateService final : public QObject {
    Q_OBJECT
public:
    using CheckerFactory = std::function<UpdateChecker*(QObject* parent)>;
    using Clock = std::function<QDateTime()>;

    static constexpr const char* kEnabledKey = "checkForUpdates";      // bool, off by default
    static constexpr const char* kLastLookKey = "lastUpdateCheck";     // when the last look was made, by itself or not

    // The app's own settings and GitHub, for this version.
    explicit UpdateService(QString currentVersion, QObject* parent = nullptr);
    UpdateService(CheckerFactory checker, std::unique_ptr<QSettings> settings, Clock now, QObject* parent = nullptr);

    bool automatic() const;
    void setAutomatic(bool on);  // on: looks at once when a day has passed
    QDateTime lastLook() const;

    // Call once after the start of the app. Looks now when it is due, and goes on
    // looking daily for as long as WakeDeck stays open. Nothing while it is off.
    void begin();
    void checkNow();  // the user asked: always looks, and always answers
    bool checking() const { return checker_ != nullptr; }

signals:
    void checkingChanged(bool checking);
    // The answer to checkNow(), whatever it is.
    void answered(const wakedeck::UpdateResult& result);
    // Found by itself. A look that failed, or found nothing, stays quiet.
    void newerFound(const wakedeck::UpdateResult& result);

private:
    void lookIfDue();
    void look();
    void onFinished(const UpdateResult& result);

    CheckerFactory makeChecker_;
    std::unique_ptr<QSettings> settings_;
    Clock now_;
    QTimer* timer_ = nullptr;  // notices that a day has passed, also after the Mac slept
    UpdateChecker* checker_ = nullptr;
    bool asked_ = false;       // the user waits for the answer of the look in progress
    bool begun_ = false;
};

}  // namespace wakedeck::app
