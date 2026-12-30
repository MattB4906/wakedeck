#include "UpdateService.h"

#include <QTimer>
#include <utility>

namespace wakedeck::app {
namespace {

constexpr int kLookEveryMs = 60 * 60 * 1000;

}  // namespace

UpdateService::UpdateService(QString currentVersion, QObject* parent)
    : UpdateService([version = std::move(currentVersion)](QObject* p) { return new UpdateChecker(version, p); },
                    std::make_unique<QSettings>(), [] { return QDateTime::currentDateTimeUtc(); }, parent) {}

UpdateService::UpdateService(CheckerFactory checker, std::unique_ptr<QSettings> settings, Clock now, QObject* parent)
    : QObject(parent), makeChecker_(std::move(checker)), settings_(std::move(settings)), now_(std::move(now)) {
    timer_ = new QTimer(this);
    timer_->setInterval(kLookEveryMs);
    connect(timer_, &QTimer::timeout, this, &UpdateService::lookIfDue);
}

bool UpdateService::automatic() const {
    return settings_->value(QLatin1String(kEnabledKey), false).toBool();
}

void UpdateService::setAutomatic(bool on) {
    settings_->setValue(QLatin1String(kEnabledKey), on);
    if (begun_) begin();
}

QDateTime UpdateService::lastLook() const {
    return QDateTime::fromString(settings_->value(QLatin1String(kLastLookKey)).toString(), Qt::ISODate);
}

void UpdateService::begin() {
    begun_ = true;
    if (!automatic()) {
        timer_->stop();
        return;
    }
    timer_->start();
    lookIfDue();
}

void UpdateService::lookIfDue() {
    if (!automatic() || checking() || !updateCheckDue(lastLook(), now_())) return;
    look();
}

void UpdateService::checkNow() {
    asked_ = true;
    if (!checking()) look();
}

void UpdateService::look() {
    // Noted before the answer: one look a day, also when GitHub does not answer.
    settings_->setValue(QLatin1String(kLastLookKey), now_().toUTC().toString(Qt::ISODate));
    checker_ = makeChecker_(this);
    connect(checker_, &UpdateChecker::finished, this, &UpdateService::onFinished);
    emit checkingChanged(true);
    checker_->start();
}

void UpdateService::onFinished(const UpdateResult& result) {
    checker_->deleteLater();
    checker_ = nullptr;
    const bool asked = std::exchange(asked_, false);
    emit checkingChanged(false);
    if (asked) {
        emit answered(result);
    } else if (automatic() && result.status == UpdateStatus::NewerAvailable) {  // not switched off meanwhile
        emit newerFound(result);
    }
}

}  // namespace wakedeck::app
