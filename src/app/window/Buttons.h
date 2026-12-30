// The window's own buttons. Everything else uses the system's push buttons;
// these exist because macOS has no large primary button in Qt Widgets, and
// because a list needs small buttons without a frame.
#pragma once

#include <QPushButton>

#include "Look.h"

namespace wakedeck::app {

// The one large button of the window. Prominent: filled with the accent colour.
// Otherwise a quiet fill, for Cancel in the same place. Small ones stand beside it.
class ActionButton final : public QPushButton {
    Q_OBJECT
public:
    // Left and Right are the two halves of "Connect ▾": they touch each other.
    enum class Shape { Whole, Left, Right };
    ActionButton(const QString& text, bool prominent, QWidget* parent = nullptr);
    void setShape(Shape shape);
    void setSmall(bool small = true);  // normal text, less height
    void setProminent(bool prominent);
    bool isProminent() const { return prominent_; }
    void setMenuArrow();     // a small arrow after the text: a click opens a menu
    QSize sizeHint() const override;
    QSize minimumSizeHint() const override { return sizeHint(); }
    static constexpr int kHeight = 40;
    static constexpr int kSmallHeight = 3 * kGrid;

protected:
    void paintEvent(QPaintEvent* event) override;
    void enterEvent(QEnterEvent* event) override;
    void leaveEvent(QEvent* event) override;

private:
    bool prominent_ = true;
    Shape shape_ = Shape::Whole;
    bool small_ = false;
    bool arrow_ = false;
};

// A small button without a frame: a line icon, optionally with a text beside it.
class IconButton final : public QPushButton {
    Q_OBJECT
public:
    IconButton(LineIcon icon, const QString& accessibleName, QWidget* parent = nullptr);
    void setLineIcon(LineIcon icon);
    QSize sizeHint() const override;
    QSize minimumSizeHint() const override { return sizeHint(); }

protected:
    void paintEvent(QPaintEvent* event) override;
    void enterEvent(QEnterEvent* event) override;
    void leaveEvent(QEvent* event) override;

private:
    LineIcon icon_;
};

}  // namespace wakedeck::app
