#include "FlowRow.h"

#include <QEvent>
#include <algorithm>

#include "Look.h"

namespace wakedeck::app {

FlowRow::FlowRow(QWidget* parent) : QWidget(parent) {
    QSizePolicy policy(QSizePolicy::Preferred, QSizePolicy::Minimum);
    policy.setHeightForWidth(true);
    setSizePolicy(policy);
}

void FlowRow::setWidgets(const QList<QWidget*>& widgets) {
    for (QWidget* old : std::as_const(widgets_)) {
        old->hide();
        old->deleteLater();  // it may be the button whose click led here
    }
    widgets_ = widgets;
    for (QWidget* widget : std::as_const(widgets_)) {
        widget->setParent(this);
        widget->show();
    }
    // New widgets join the end of the window's Tab order; these belong here.
    QWidget* before = this;
    for (QWidget* widget : std::as_const(widgets_)) {
        setTabOrder(before, widget);
        before = widget;
    }
    refresh();
}

void FlowRow::refresh() {
    arrange(width(), true);
    updateGeometry();
}

int FlowRow::arrange(int width, bool move) const {
    int y = 0;
    QList<QWidget*> line;
    // The widgets of a line stand on its middle.
    const auto endLine = [&] {
        int height = 0;
        for (const QWidget* widget : std::as_const(line)) height = std::max(height, widget->sizeHint().height());
        int x = 0;
        for (QWidget* widget : std::as_const(line)) {
            const QSize size = widget->sizeHint();
            if (move) widget->setGeometry(x, y + (height - size.height()) / 2, std::min(size.width(), std::max(width, 1)), size.height());
            x += size.width() + kGrid;
        }
        y += height;
        line.clear();
    };
    int used = 0;
    for (QWidget* widget : widgets_) {
        if (widget->isHidden()) continue;
        const int needed = widget->sizeHint().width();
        if (!line.isEmpty() && used + needed > width) {
            endLine();
            y += kGrid / 2;
            used = 0;
        }
        line << widget;
        used += needed + kGrid;
    }
    endLine();
    return y;
}

QSize FlowRow::sizeHint() const {
    int width = 0;
    for (const QWidget* widget : widgets_) {
        if (!widget->isHidden()) width += widget->sizeHint().width() + kGrid;
    }
    return QSize(std::max(0, width - kGrid), arrange(std::max(width, 1), false));
}

QSize FlowRow::minimumSizeHint() const {
    int width = 0;
    int height = 0;
    for (const QWidget* widget : widgets_) {
        if (widget->isHidden()) continue;
        width = std::max(width, widget->sizeHint().width());
        height = std::max(height, widget->sizeHint().height());
    }
    return QSize(width, height);
}

void FlowRow::resizeEvent(QResizeEvent* event) {
    QWidget::resizeEvent(event);
    arrange(width(), true);
}

bool FlowRow::event(QEvent* event) {
    if (event->type() == QEvent::LayoutRequest) {
        arrange(width(), true);
        updateGeometry();
    }
    return QWidget::event(event);
}

}  // namespace wakedeck::app
