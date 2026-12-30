// ComputerListPanel: the left side of the window. The saved computers, each
// with a state glyph and the state in words, and below them "+" and a menu for
// the selected one. It only shows: the window fills it and decides what a click
// means.
#pragma once

#include <QList>
#include <QWidget>

#include "Look.h"

class QAction;
class QListWidget;
class QListWidgetItem;
class QMenu;
class QPushButton;

namespace wakedeck::app {

// What the list says about one computer: always a glyph and a text.
struct ComputerStatus {
    Glyph glyph = Glyph::Unknown;
    QString text;
    bool onLaunch = false;  // WakeDeck connects to it when it opens: a small bolt beside the name
};

class ComputerListPanel final : public QWidget {
    Q_OBJECT
public:
    explicit ComputerListPanel(QWidget* parent = nullptr);

    // Items carry the computer's name under Qt::UserRole; their text() is what
    // assistive technology and copy get, the row itself is drawn from the name
    // and the status.
    QListWidget* list() const { return list_; }
    void setStatus(QListWidgetItem* item, const ComputerStatus& status);

    // The actions of the menu under the list, also on a right click; nullptr is a separator.
    void setMenuActions(const QList<QAction*>& actions);
    QPushButton* addButton() const { return addButton_; }
    QPushButton* menuButton() const { return menuButton_; }

signals:
    void addRequested();

protected:
    void paintEvent(QPaintEvent* event) override;

private:
    QListWidget* list_ = nullptr;
    QPushButton* addButton_ = nullptr;
    QPushButton* menuButton_ = nullptr;
    QMenu* menu_ = nullptr;
};

}  // namespace wakedeck::app
