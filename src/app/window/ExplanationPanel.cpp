#include "ExplanationPanel.h"

#include <QLabel>
#include <QPushButton>
#include <QStringList>
#include <QVBoxLayout>
#include <algorithm>

#include "Buttons.h"
#include "FlowRow.h"

namespace wakedeck::app {
namespace {

constexpr QLatin1String kTitle("What happened");

}  // namespace

QString explanationHtml(const QString& text) {
    QString html;
    bool inTable = false;
    auto closeTable = [&] {
        if (inTable) html += QStringLiteral("</table>");
        inTable = false;
    };
    const QStringList lines = text.split(QLatin1Char('\n'));
    for (int i = 0; i < lines.size(); ++i) {
        const QString& line = lines[i];
        if (line.trimmed().isEmpty()) continue;
        const bool bullet = line.startsWith(QLatin1String("- "));
        const bool continued = inTable && line.startsWith(QLatin1String("  "));
        if (bullet || continued) {
            if (!inTable) html += QStringLiteral("<table cellspacing='0' cellpadding='0'>");
            inTable = true;
            html += QStringLiteral("<tr><td style='padding-right:7px; padding-bottom:4px'>%1</td>"
                                   "<td style='padding-bottom:4px'>%2</td></tr>")
                        .arg(bullet ? QStringLiteral("•") : QString(), line.mid(2).toHtmlEscaped());
            continue;
        }
        closeTable();
        const bool heading = i + 1 < lines.size() && lines[i + 1].startsWith(QLatin1String("- "));
        const QString shown = line.toHtmlEscaped();
        html += heading ? QStringLiteral("<p style='margin-top:8px; margin-bottom:4px'><b>%1</b></p>").arg(shown)
                        : QStringLiteral("<p style='margin-top:0px; margin-bottom:4px'>%1</p>").arg(shown);
    }
    closeTable();
    return html;
}

ExplanationPanel::ExplanationPanel(QWidget* parent) : QWidget(parent) {
    setObjectName(QStringLiteral("explanationPanel"));
    auto* outer = new QVBoxLayout(this);
    outer->setContentsMargins(0, 0, 0, 0);
    auto* card = new Card(this);
    outer->addWidget(card);
    auto* layout = new QVBoxLayout(card);
    layout->setContentsMargins(2 * kGrid, 2 * kGrid, 2 * kGrid, 2 * kGrid);
    layout->setSpacing(kGrid);
    // No glyph here: the state line and the steps already say that something failed.
    title_ = new QLabel(kTitle, card);
    makeHeading(title_, 0);
    layout->addWidget(title_);
    body_ = new QLabel(card);
    body_->setObjectName(QStringLiteral("explanation"));
    body_->setAccessibleName(kTitle);
    body_->setTextFormat(Qt::RichText);
    body_->setWordWrap(true);
    body_->setTextInteractionFlags(Qt::TextSelectableByMouse | Qt::TextSelectableByKeyboard);
    layout->addWidget(body_);
    layout->addSpacing(kGrid / 2);
    buttons_ = new FlowRow(card);
    layout->addWidget(buttons_);
    hide();
}

void ExplanationPanel::setContent(const QString& text, const std::vector<PanelAction>& actions) {
    if (text != text_) {
        text_ = text;
        // The panel has that title already.
        const QString body = text.startsWith(kTitle + QLatin1Char('\n')) ? text.mid(kTitle.size() + 1) : text;
        body_->setText(explanationHtml(body));
        body_->setAccessibleDescription(body);
    }
    if (actions != actions_) {
        actions_ = actions;
        QList<QWidget*> buttons;
        for (const PanelAction& action : actions) {
            auto* button = new ActionButton(escapedForButton(action.text), action.prominent, buttons_);
            button->setSmall();
            button->setObjectName(QStringLiteral("explain_%1").arg(action.id));
            button->setToolTip(action.toolTip);
            connect(button, &QPushButton::clicked, this, [this, id = action.id] { emit triggered(id); });
            buttons << button;
        }
        buttons_->setWidgets(buttons);
        buttons_->setVisible(!buttons.isEmpty());
    }
    setVisible(!text.isEmpty());
}

bool ExplanationPanel::offers(const QString& actionId) const {
    return !text_.isEmpty() &&
           std::any_of(actions_.begin(), actions_.end(), [&actionId](const PanelAction& action) { return action.id == actionId; });
}

}  // namespace wakedeck::app
