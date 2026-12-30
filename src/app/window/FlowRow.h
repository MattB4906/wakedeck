// FlowRow: buttons side by side that continue on a second line when the window
// is narrow, so none is ever cut off. Hidden ones take no room, and the row is
// never wider at the least than its widest button. The buttons follow each other
// under the Tab key at the place where the row itself was created.
#pragma once

#include <QWidget>

namespace wakedeck::app {

class FlowRow final : public QWidget {
    Q_OBJECT
public:
    explicit FlowRow(QWidget* parent = nullptr);
    void setWidgets(const QList<QWidget*>& widgets);  // takes them over; the former ones are deleted later
    const QList<QWidget*>& widgets() const { return widgets_; }
    void refresh();  // a widget was shown, hidden or renamed
    bool hasHeightForWidth() const override { return true; }
    int heightForWidth(int width) const override { return arrange(width, false); }
    QSize sizeHint() const override;
    QSize minimumSizeHint() const override;

protected:
    void resizeEvent(QResizeEvent* event) override;
    bool event(QEvent* event) override;

private:
    int arrange(int width, bool move) const;  // returns the height needed
    QList<QWidget*> widgets_;
};

}  // namespace wakedeck::app
