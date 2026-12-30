// DetailsView: everything exact, behind "Show details": the two facts of the
// run (wake request, service), the computer's settings and the timeline. Closed
// unless the user opened it; the window remembers the choice.
#pragma once

#include <QString>
#include <QStringList>

#include "Look.h"
#include "engine/Session.h"

class QFormLayout;
class QListWidget;

namespace wakedeck::app {

class IconButton;

class DetailsView final : public QWidget {
    Q_OBJECT
public:
    explicit DetailsView(QWidget* parent = nullptr);
    bool isOpen() const { return open_; }
    void setOpen(bool open);

    void setFacts(const QString& wake, const QString& service);
    // The exact explanation of what went wrong; empty hides it.
    void setExplanation(const QString& text);
    void setSettings(const QString& check, const QString& wake, const QString& client, bool onLaunch);
    QString wakeFact() const { return wakeFact_->text(); }
    QString serviceFact() const { return serviceFact_->text(); }
    QString wakeSetting() const { return wakeSetting_->text(); }
    QString onLaunchText() const;  // empty when the computer is not marked

    void addLine(const TimelineEvent& event);
    void clearTimeline();
    QStringList timelineTexts() const;

signals:
    void openChanged(bool open);  // by the user or by setOpen()

private:
    QLabel* addFact(const QString& title, const QString& objectName);

    bool open_ = false;
    IconButton* toggle_ = nullptr;
    QWidget* body_ = nullptr;
    QFormLayout* form_ = nullptr;
    QLabel* wakeFact_ = nullptr;
    QLabel* serviceFact_ = nullptr;
    QLabel* checkSetting_ = nullptr;
    QLabel* wakeSetting_ = nullptr;
    QLabel* clientSetting_ = nullptr;
    QLabel* onLaunch_ = nullptr;
    QLabel* explanation_ = nullptr;
    QListWidget* timeline_ = nullptr;
};

}  // namespace wakedeck::app
