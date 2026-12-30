#include "Buttons.h"

#include <QEnterEvent>
#include <QPainter>
#include <QPainterPath>

namespace wakedeck::app {
namespace {

constexpr qreal kRadius = 9.0;
constexpr qreal kSmallRadius = 6.0;
constexpr int kArrowRoom = 2 * kGrid;
constexpr int kIconRoom = 20;  // before the text of an IconButton

// White on the accent colour, as the system does it, unless that colour is as
// bright as yellow.
QColor textOn(const QColor& fill) {
    return fill.lightnessF() > 0.75 ? QColor(Qt::black) : QColor(Qt::white);
}

QPainterPath outline(const QRectF& rect, ActionButton::Shape shape, qreal radius) {
    QPainterPath path;
    path.addRoundedRect(rect, radius, radius);
    if (shape == ActionButton::Shape::Whole) return path;
    // One side straight, where the other half of the button follows.
    QRectF square = rect;
    if (shape == ActionButton::Shape::Left) {
        square.setLeft(rect.center().x());
    } else {
        square.setRight(rect.center().x());
    }
    QPainterPath straight;
    straight.addRect(square);
    return path.united(straight);
}

}  // namespace

ActionButton::ActionButton(const QString& text, bool prominent, QWidget* parent) : QPushButton(text, parent), prominent_(prominent) {
    setSmall(false);
    setFocusPolicy(Qt::TabFocus);  // a click leaves the keyboard where it was, as on macOS
    setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
    setAttribute(Qt::WA_LayoutUsesWidgetRect);  // drawn here, so without the room macOS leaves around its own buttons
}

void ActionButton::setSmall(bool small) {
    small_ = small;
    setFont(parentWidget() ? parentWidget()->font() : QFont());
    if (!small) makeHeading(this, 1);
    updateGeometry();
}

void ActionButton::setProminent(bool prominent) {
    if (prominent_ == prominent) return;
    prominent_ = prominent;
    update();
}

void ActionButton::setMenuArrow() {
    arrow_ = true;
    updateGeometry();
}

void ActionButton::setShape(Shape shape) {
    if (shape_ == shape) return;
    shape_ = shape;
    update();
}

QSize ActionButton::sizeHint() const {
    if (shape_ == Shape::Right) return QSize(4 * kGrid, kHeight);
    const int textWidth = fontMetrics().size(Qt::TextShowMnemonic, text()).width() + (arrow_ ? kArrowRoom : 0);
    if (small_) return QSize(textWidth + 3 * kGrid, kSmallHeight);
    return QSize(std::max(20 * kGrid, textWidth + 6 * kGrid), kHeight);
}

void ActionButton::enterEvent(QEnterEvent* event) {
    QPushButton::enterEvent(event);
    update();
}

void ActionButton::leaveEvent(QEvent* event) {
    QPushButton::leaveEvent(event);
    update();
}

void ActionButton::paintEvent(QPaintEvent*) {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    const bool filled = prominent_ && isEnabled();
    QColor fill = filled ? palette().color(QPalette::Accent) : faintFill(palette(), isEnabled() ? 28 : 16);
    if (isDown()) {
        fill = filled ? fill.darker(118) : faintFill(palette(), 52);
    } else if (underMouse() && isEnabled()) {
        fill = filled ? fill.darker(106) : faintFill(palette(), 38);
    }
    const qreal radius = small_ ? kSmallRadius : kRadius;
    const QPainterPath path = outline(QRectF(rect()), shape_, radius);
    painter.fillPath(path, fill);
    const QColor color = filled ? textOn(fill) : palette().color(isEnabled() ? QPalette::Active : QPalette::Disabled, QPalette::ButtonText);
    if (hasFocus()) {
        QColor ring = color;
        ring.setAlpha(170);
        painter.setPen(QPen(ring, 1.5));
        painter.drawPath(outline(QRectF(rect()).adjusted(3, 3, -3, -3), shape_, radius - 3));
    }
    if (shape_ == Shape::Right) {
        paintLineIcon(painter, rect(), LineIcon::ChevronDown, color);
        return;
    }
    QRect words = rect();
    if (arrow_) {
        words.adjust(0, 0, -kArrowRoom, 0);
        paintLineIcon(painter, QRectF(words.right() - kGrid / 2, 0, kArrowRoom, height()), LineIcon::ChevronDown, color);
    }
    painter.setPen(color);
    painter.setFont(font());
    painter.drawText(words, Qt::AlignCenter | Qt::TextHideMnemonic, text());
}

// ---- IconButton -------------------------------------------------------------------

IconButton::IconButton(LineIcon icon, const QString& accessibleName, QWidget* parent) : QPushButton(parent), icon_(icon) {
    setAccessibleName(accessibleName);
    setFocusPolicy(Qt::TabFocus);  // a click leaves the keyboard where it was, as on macOS
    setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
    setAttribute(Qt::WA_LayoutUsesWidgetRect);
}

void IconButton::setLineIcon(LineIcon icon) {
    icon_ = icon;
    update();
}

QSize IconButton::sizeHint() const {
    const int side = 3 * kGrid;
    if (text().isEmpty()) return QSize(side + kGrid / 2, side);
    return QSize(kIconRoom + fontMetrics().horizontalAdvance(text()) + kGrid, side);
}

void IconButton::enterEvent(QEnterEvent* event) {
    QPushButton::enterEvent(event);
    update();
}

void IconButton::leaveEvent(QEvent* event) {
    QPushButton::leaveEvent(event);
    update();
}

void IconButton::paintEvent(QPaintEvent*) {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    if (isEnabled() && (isDown() || underMouse())) {
        painter.setPen(Qt::NoPen);
        painter.setBrush(faintFill(palette(), isDown() ? 40 : 20));
        painter.drawRoundedRect(QRectF(rect()), 6, 6);
    }
    if (hasFocus()) {
        painter.setPen(QPen(palette().color(QPalette::Accent), 2));
        painter.setBrush(Qt::NoBrush);
        painter.drawRoundedRect(QRectF(rect()).adjusted(1, 1, -1, -1), 6, 6);
    }
    const QColor color = palette().color(isEnabled() ? QPalette::Active : QPalette::Disabled, QPalette::WindowText);
    paintLineIcon(painter, text().isEmpty() ? QRectF(rect()) : QRectF(0, 0, kIconRoom - kGrid / 2, height()), icon_, color);
    if (text().isEmpty()) return;
    painter.setPen(color);
    painter.drawText(QRect(kIconRoom, 0, width() - kIconRoom, height()), Qt::AlignVCenter | Qt::AlignLeft, text());
}

}  // namespace wakedeck::app
