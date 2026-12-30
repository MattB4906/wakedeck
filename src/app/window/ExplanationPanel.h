// ExplanationPanel: "What happened" after something went wrong, in a few plain
// words; the exact observations are in the details. The whole text
// is always visible (it wraps, it never scrolls inside its own box) and can be
// selected; below it are the things to do about it, as a plain list of actions.
#pragma once

#include <QString>
#include <vector>

#include "Look.h"
#include "PanelAction.h"

class QLabel;

namespace wakedeck::app {

class FlowRow;

// The explanations are plain text: headings, lines that start with "- ", and
// lines that go on under them with two spaces. As HTML with real bullets, so a
// long line stays aligned; nothing else in the text is interpreted.
QString explanationHtml(const QString& text);

class ExplanationPanel final : public QWidget {
    Q_OBJECT
public:
    explicit ExplanationPanel(QWidget* parent = nullptr);
    // An empty text hides the panel. Setting the same text again keeps a selection.
    void setContent(const QString& text, const std::vector<PanelAction>& actions);
    QString text() const { return text_; }
    bool offers(const QString& actionId) const;

signals:
    void triggered(const QString& actionId);

private:
    QString text_;
    std::vector<PanelAction> actions_;
    QLabel* title_ = nullptr;
    QLabel* body_ = nullptr;
    FlowRow* buttons_ = nullptr;
};

}  // namespace wakedeck::app
