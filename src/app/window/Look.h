// Look: the few things every part of the window shares, so it reads as one
// piece: the 8 px grid, the state glyphs with their colours, text labels that
// shorten or step back, and the rounded card. Text always takes its colour from
// the palette; only the glyphs have colours of their own, chosen to be readable
// on a light and on a dark background. A colour never stands alone: each glyph
// has its own shape and there is a word beside it.
#pragma once

#include <QColor>
#include <QFrame>
#include <QLabel>
#include <QSplitter>
#include <QString>
#include <QWidget>

class QPainter;
class QTimer;

namespace wakedeck::app {

constexpr int kGrid = 8;

enum class Glyph {
    Unknown,    // a hollow ring: nothing is known, or not reached yet
    Busy,       // a turning arc: happening now
    Done,       // a filled disc with a tick
    Skipped,    // a disc with a dash: not needed, or cancelled
    Silent,     // a ring with a slash: it does not answer, which is normal for a computer that sleeps
    Failed,     // a disc with a cross
    Attention,  // a disc with an exclamation mark
    Choice,     // a disc with a question mark: something to choose, nothing is wrong
};

QColor glyphColor(Glyph glyph, const QPalette& palette);
// `turn` (0 to 1) is how far the Busy arc has turned. `onAccent`: the glyph
// stands on a tint of the accent colour, where an arc in that colour would vanish.
void paintGlyph(QPainter& painter, const QRectF& rect, Glyph glyph, const QPalette& palette, qreal turn = 0.0, bool onAccent = false);

// Text that steps back behind the main text: the palette's text colour, lighter.
QColor secondaryText(const QPalette& palette);
// A faint tint of the text colour, for cards and quiet buttons.
QColor faintFill(const QPalette& palette, int alpha = 14);

// Line icons drawn in the palette's text colour: "+", "…", a chevron, a bolt.
enum class LineIcon { Plus, Dots, ChevronRight, ChevronDown, Bolt };
void paintLineIcon(QPainter& painter, const QRectF& rect, LineIcon icon, const QColor& color);

class GlyphWidget final : public QWidget {
    Q_OBJECT
public:
    explicit GlyphWidget(int size, QWidget* parent = nullptr);
    void setGlyph(Glyph glyph);
    Glyph glyph() const { return glyph_; }

protected:
    void paintEvent(QPaintEvent* event) override;
    void showEvent(QShowEvent* event) override;
    void hideEvent(QHideEvent* event) override;

private:
    void updateTimer();
    Glyph glyph_ = Glyph::Unknown;
    QTimer* timer_ = nullptr;  // turns the Busy arc, only while it can be seen
    qreal turn_ = 0.0;
};

// One line that shortens with "…" when there is no room, and then shows the
// whole text as its tooltip. text() is always the whole text.
class ElidedLabel : public QLabel {
    Q_OBJECT
public:
    explicit ElidedLabel(QWidget* parent = nullptr);
    void setFullText(const QString& text);
    void setElideMode(Qt::TextElideMode mode);  // at the end unless set
    QSize minimumSizeHint() const override;
    bool isElided() const;

protected:
    void paintEvent(QPaintEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;

private:
    void refreshToolTip();
    Qt::TextElideMode mode_ = Qt::ElideRight;
};

// A label in the secondary text colour, following the palette.
class SecondaryLabel : public QLabel {
    Q_OBJECT
public:
    explicit SecondaryLabel(QWidget* parent = nullptr);
    void setSecondary(bool secondary);  // false: the main text colour for now

protected:
    void changeEvent(QEvent* event) override;

private:
    void refreshColor();
    bool refreshing_ = false;
    bool secondary_ = true;
};

// A quiet rounded box that groups what belongs together.
class Card final : public QFrame {
    Q_OBJECT
public:
    explicit Card(QWidget* parent = nullptr);

protected:
    void paintEvent(QPaintEvent* event) override;
};

// The 1 px line between two parts of the window, as faint as the edge of a card.
class Hairline final : public QWidget {
    Q_OBJECT
public:
    explicit Hairline(QWidget* parent = nullptr);
    void setShown(bool shown);  // keeps its place in the layout either way

protected:
    void paintEvent(QPaintEvent* event) override;

private:
    bool shown_ = true;
};

// Two parts side by side with such a line between them, which can be dragged.
class FaintSplitter final : public QSplitter {
    Q_OBJECT
public:
    explicit FaintSplitter(QWidget* parent = nullptr);

protected:
    QSplitterHandle* createHandle() override;
};

// Makes `label` the font of a heading `points` larger than the normal text.
void makeHeading(QWidget* label, int points);

}  // namespace wakedeck::app
