// RunHeader: the top of the right side, always in view. The computer's name,
// one honest line about its state, a short notice when there is one, and what can
// be done now: the large button (Connect, or Cancel in the same place), a menu
// beside it for other choices, "More", and below them the quality picker when
// there are qualities. The buttons wrap, so the header never makes the window's
// content wider than it is.
#pragma once

#include <QList>
#include <QString>
#include <QStringList>
#include <vector>

#include "Look.h"
#include "PanelAction.h"
#include "app/RunController.h"

class QAction;
class QComboBox;
class QMenu;
class QPushButton;

namespace wakedeck::app {

class ActionButton;
class FlowRow;

class RunHeader final : public QWidget {
    Q_OBJECT
public:
    explicit RunHeader(QWidget* parent = nullptr);
    void setComputer(const QString& name);
    void setStateLine(Glyph glyph, const QString& text);
    QString stateLine() const { return state_->text(); }
    // Something the user should know that is not the computer's state ("Link
    // copied"); empty takes it away.
    void setNotice(const QString& text);
    QString notice() const { return notice_->text(); }
    void setActions(const RunActions& can);
    // "Wait 1 more minute": only when it is about to matter.
    void setMoreTimeOffered(bool offered);
    // After a failure the large button says that it tries once more.
    void setRetrying(bool retrying);
    // Quiet while something else is the thing to do now.
    void setConnectQuiet(bool quiet);
    // Off while a question with its own way out takes the place of the buttons.
    void setActionsShown(bool shown);

    // Other ways to connect, once ("Steam Big Picture"): the menu beside Connect.
    // Without any there is no menu button.
    void setConnectChoices(const std::vector<PanelAction>& choices);
    // The names the user gave to stream qualities; fewer than one hides the picker.
    void setQualities(const QStringList& names, const QString& current);
    QString selectedQuality() const;
    void resetQuality();
    void setMoreActions(const QList<QAction*>& actions);  // nullptr is a separator

signals:
    void connectRequested();
    void connectChoiceRequested(const QString& choiceId);
    void qualityChosen(const QString& name);  // by the user only
    void cancelRequested();
    void keepWaitingRequested();

private:
    bool holdsFocus(QWidget* widget) const;
    void refreshQuality();

    ElidedLabel* name_ = nullptr;
    GlyphWidget* glyph_ = nullptr;
    QLabel* state_ = nullptr;
    SecondaryLabel* notice_ = nullptr;
    QWidget* actions_ = nullptr;
    FlowRow* row_ = nullptr;
    QWidget* connectPair_ = nullptr;  // the two halves of "Connect ▾"
    ActionButton* connect_ = nullptr;
    ActionButton* connectMenuButton_ = nullptr;
    QMenu* connectMenu_ = nullptr;
    ActionButton* cancel_ = nullptr;
    ActionButton* keepWaiting_ = nullptr;
    QWidget* qualityRow_ = nullptr;
    QComboBox* quality_ = nullptr;
    ActionButton* more_ = nullptr;
    QMenu* moreMenu_ = nullptr;
    int savedQuality_ = -1;
    bool haveChoices_ = false;
    bool canConnect_ = false;
    bool focusWaits_ = false;  // the large button had the focus, and for a moment there is none to take it
};

}  // namespace wakedeck::app
