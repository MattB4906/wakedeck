#include "Look.h"

#include <QEvent>
#include <QFontMetrics>
#include <QPainter>
#include <QPainterPath>
#include <QStyle>
#include <QTimer>

namespace wakedeck::app {
namespace {

constexpr int kTurnMs = 900;
constexpr int kFrameMs = 60;
constexpr int kEdgeAlpha = 26;  // of a card, and of the lines between the parts of the window

QColor withAlpha(QColor color, int alpha) {
    color.setAlpha(alpha);
    return color;
}

}  // namespace

QColor secondaryText(const QPalette& palette) {
    return withAlpha(palette.color(QPalette::WindowText), 165);
}

QColor faintFill(const QPalette& palette, int alpha) {
    return withAlpha(palette.color(QPalette::WindowText), alpha);
}

QColor glyphColor(Glyph glyph, const QPalette& palette) {
    switch (glyph) {
    case Glyph::Done: return QColor(0x2E, 0x9E, 0x4F);
    case Glyph::Failed: return QColor(0xE0, 0x44, 0x3E);
    case Glyph::Attention: return QColor(0xD0, 0x7A, 0x00);
    case Glyph::Busy: return palette.color(QPalette::Accent);
    // A hollow ring is lighter than the words beside it: it says "nothing yet".
    case Glyph::Unknown: return withAlpha(palette.color(QPalette::WindowText), 90);
    case Glyph::Silent: return withAlpha(palette.color(QPalette::WindowText), 150);
    case Glyph::Skipped:
    case Glyph::Choice: break;
    }
    return withAlpha(palette.color(QPalette::WindowText), 120);
}

void paintGlyph(QPainter& painter, const QRectF& rect, Glyph glyph, const QPalette& palette, qreal turn, bool onAccent) {
    painter.save();
    painter.setRenderHint(QPainter::Antialiasing);
    const QColor color = glyph == Glyph::Busy && onAccent ? palette.color(QPalette::WindowText) : glyphColor(glyph, palette);
    const qreal size = std::min(rect.width(), rect.height());
    QRectF box(0, 0, size, size);
    box.moveCenter(rect.center());
    const qreal line = std::max(1.5, size / 9.0);
    const QRectF ring = box.adjusted(line / 2, line / 2, -line / 2, -line / 2);
    auto at = [&box](qreal x, qreal y) { return QPointF(box.left() + x * box.width(), box.top() + y * box.height()); };

    painter.setBrush(Qt::NoBrush);
    if (glyph == Glyph::Unknown) {
        painter.setPen(QPen(color, line));
        painter.drawEllipse(ring);
    } else if (glyph == Glyph::Silent) {
        painter.setPen(QPen(color, line, Qt::SolidLine, Qt::FlatCap));
        painter.drawEllipse(ring);
        painter.drawLine(at(0.2, 0.2), at(0.8, 0.8));
    } else if (glyph == Glyph::Busy) {
        painter.setPen(QPen(withAlpha(color, 60), line));
        painter.drawEllipse(ring);
        painter.setPen(QPen(color, line, Qt::SolidLine, Qt::RoundCap));
        painter.drawArc(ring, qRound((90.0 - turn * 360.0) * 16), -100 * 16);
    } else {
        painter.setPen(Qt::NoPen);
        painter.setBrush(color);
        painter.drawEllipse(box);
        painter.setBrush(Qt::NoBrush);
        painter.setPen(QPen(Qt::white, line, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        switch (glyph) {
        case Glyph::Done: painter.drawPolyline(QPolygonF{at(0.29, 0.52), at(0.44, 0.67), at(0.71, 0.35)}); break;
        case Glyph::Skipped: painter.drawLine(at(0.31, 0.5), at(0.69, 0.5)); break;
        case Glyph::Failed:
            painter.drawLine(at(0.34, 0.34), at(0.66, 0.66));
            painter.drawLine(at(0.66, 0.34), at(0.34, 0.66));
            break;
        case Glyph::Attention:
            painter.drawLine(at(0.5, 0.26), at(0.5, 0.55));
            painter.drawPoint(at(0.5, 0.75));
            break;
        case Glyph::Choice: {
            QPainterPath hook(at(0.36, 0.39));
            hook.cubicTo(at(0.38, 0.2), at(0.66, 0.22), at(0.64, 0.41));
            hook.cubicTo(at(0.62, 0.5), at(0.5, 0.49), at(0.5, 0.6));
            painter.drawPath(hook);
            painter.drawPoint(at(0.5, 0.78));
            break;
        }
        case Glyph::Silent:
        case Glyph::Unknown:
        case Glyph::Busy: break;
        }
    }
    painter.restore();
}

void paintLineIcon(QPainter& painter, const QRectF& rect, LineIcon icon, const QColor& color) {
    painter.save();
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setPen(QPen(color, 1.6, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    const QPointF c = rect.center();
    switch (icon) {
    case LineIcon::Plus:
        painter.drawLine(c + QPointF(-5, 0), c + QPointF(5, 0));
        painter.drawLine(c + QPointF(0, -5), c + QPointF(0, 5));
        break;
    case LineIcon::Dots:
        painter.setPen(Qt::NoPen);
        painter.setBrush(color);
        for (const qreal x : {-5.0, 0.0, 5.0}) painter.drawEllipse(c + QPointF(x, 0), 1.4, 1.4);
        break;
    case LineIcon::ChevronRight: painter.drawPolyline(QPolygonF{c + QPointF(-2, -4), c + QPointF(2, 0), c + QPointF(-2, 4)}); break;
    case LineIcon::ChevronDown: painter.drawPolyline(QPolygonF{c + QPointF(-4, -2), c + QPointF(0, 2), c + QPointF(4, -2)}); break;
    case LineIcon::Bolt:
        painter.setPen(Qt::NoPen);
        painter.setBrush(color);
        painter.drawPolygon(QPolygonF{c + QPointF(1.5, -5.5), c + QPointF(-3.5, 1), c + QPointF(-0.5, 1), c + QPointF(-1.5, 5.5),
                                      c + QPointF(3.5, -1), c + QPointF(0.5, -1)});
        break;
    }
    painter.restore();
}

// ---- GlyphWidget --------------------------------------------------------------

GlyphWidget::GlyphWidget(int size, QWidget* parent) : QWidget(parent) {
    setFixedSize(size, size);
    timer_ = new QTimer(this);
    timer_->setInterval(kFrameMs);
    connect(timer_, &QTimer::timeout, this, [this] {
        turn_ += static_cast<qreal>(kFrameMs) / kTurnMs;
        if (turn_ >= 1.0) turn_ -= 1.0;
        update();
    });
}

void GlyphWidget::setGlyph(Glyph glyph) {
    if (glyph_ == glyph) return;
    glyph_ = glyph;
    updateTimer();
    update();
}

void GlyphWidget::updateTimer() {
    const bool turning = glyph_ == Glyph::Busy && isVisible();
    if (turning && !timer_->isActive()) timer_->start();
    if (!turning) timer_->stop();
}

void GlyphWidget::paintEvent(QPaintEvent*) {
    QPainter painter(this);
    paintGlyph(painter, rect(), glyph_, palette(), turn_);
}

void GlyphWidget::showEvent(QShowEvent* event) {
    QWidget::showEvent(event);
    updateTimer();
}

void GlyphWidget::hideEvent(QHideEvent* event) {
    QWidget::hideEvent(event);
    updateTimer();
}

// ---- ElidedLabel --------------------------------------------------------------

ElidedLabel::ElidedLabel(QWidget* parent) : QLabel(parent) {
    setTextFormat(Qt::PlainText);
    setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
}

void ElidedLabel::setFullText(const QString& text) {
    if (text == QLabel::text()) return;
    setText(text);
    refreshToolTip();
}

void ElidedLabel::setElideMode(Qt::TextElideMode mode) {
    mode_ = mode;
    update();
}

QSize ElidedLabel::minimumSizeHint() const {
    return QSize(fontMetrics().horizontalAdvance(QStringLiteral("MMM…")), QLabel::minimumSizeHint().height());
}

bool ElidedLabel::isElided() const {
    return fontMetrics().horizontalAdvance(text()) > contentsRect().width();
}

void ElidedLabel::refreshToolTip() {
    setToolTip(isElided() ? text() : QString());
}

void ElidedLabel::paintEvent(QPaintEvent*) {
    QPainter painter(this);
    const QString shown = fontMetrics().elidedText(text(), mode_, contentsRect().width());
    const int across = static_cast<int>(alignment() & Qt::AlignHorizontal_Mask);
    style()->drawItemText(&painter, contentsRect(), across | Qt::AlignVCenter, palette(), isEnabled(), shown, foregroundRole());
}

void ElidedLabel::resizeEvent(QResizeEvent* event) {
    QLabel::resizeEvent(event);
    refreshToolTip();
}

// ---- SecondaryLabel -------------------------------------------------------------

SecondaryLabel::SecondaryLabel(QWidget* parent) : QLabel(parent) {
    setForegroundRole(QPalette::WindowText);  // also on a Base background, where labels would use Text
    refreshColor();
}

void SecondaryLabel::setSecondary(bool secondary) {
    if (secondary_ == secondary) return;
    secondary_ = secondary;
    refreshColor();
}

void SecondaryLabel::changeEvent(QEvent* event) {
    QLabel::changeEvent(event);
    if (event->type() == QEvent::PaletteChange || event->type() == QEvent::ParentChange) refreshColor();
}

void SecondaryLabel::refreshColor() {
    if (refreshing_ || !parentWidget()) return;
    refreshing_ = true;  // setting the palette announces another change of palette
    QPalette own = palette();
    const QPalette around = parentWidget()->palette();
    const QColor color = secondary_ ? secondaryText(around) : around.color(QPalette::WindowText);
    if (own.color(QPalette::WindowText) != color) {
        own = QPalette();
        own.setColor(QPalette::WindowText, color);
        setPalette(own);
    }
    refreshing_ = false;
}

// ---- Card -------------------------------------------------------------------------

Card::Card(QWidget* parent) : QFrame(parent) {
    setFrameShape(QFrame::NoFrame);
}

void Card::paintEvent(QPaintEvent*) {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setPen(QPen(faintFill(palette(), kEdgeAlpha), 1));
    painter.setBrush(faintFill(palette(), 9));
    painter.drawRoundedRect(QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), 10, 10);
}

// ---- Lines between the parts ---------------------------------------------------------

Hairline::Hairline(QWidget* parent) : QWidget(parent) {
    setFixedHeight(1);
}

void Hairline::setShown(bool shown) {
    if (shown_ == shown) return;
    shown_ = shown;
    update();
}

void Hairline::paintEvent(QPaintEvent*) {
    if (shown_) QPainter(this).fillRect(rect(), faintFill(palette(), kEdgeAlpha));
}

namespace {

// The style's own line is the same grey in light and dark: far too bright in the dark.
class FaintHandle final : public QSplitterHandle {
public:
    using QSplitterHandle::QSplitterHandle;

protected:
    void paintEvent(QPaintEvent*) override {
        QPainter painter(this);
        painter.fillRect(rect(), palette().color(QPalette::Window));
        const QWidget* before = splitter()->widget(0);
        if (before && !before->isHidden()) painter.fillRect(rect(), faintFill(palette(), kEdgeAlpha));
    }
};

}  // namespace

FaintSplitter::FaintSplitter(QWidget* parent) : QSplitter(parent) {
    setHandleWidth(1);
    setChildrenCollapsible(false);
}

QSplitterHandle* FaintSplitter::createHandle() {
    return new FaintHandle(orientation(), this);
}

void makeHeading(QWidget* label, int points) {
    QFont font = label->font();
    font.setPointSize(font.pointSize() + points);
    font.setBold(true);
    label->setFont(font);
}

}  // namespace wakedeck::app
