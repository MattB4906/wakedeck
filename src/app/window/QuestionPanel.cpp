#include "QuestionPanel.h"

#include <QHBoxLayout>
#include <QPushButton>
#include <QVBoxLayout>
#include <algorithm>

#include "Buttons.h"
#include "FlowRow.h"

namespace wakedeck::app {

QuestionPanel::QuestionPanel(QWidget* parent) : QWidget(parent) {
    setObjectName(QStringLiteral("questionPanel"));
    auto* outer = new QVBoxLayout(this);
    outer->setContentsMargins(0, 0, 0, 0);
    auto* card = new Card(this);
    outer->addWidget(card);
    auto* row = new QHBoxLayout(card);
    row->setContentsMargins(2 * kGrid, 2 * kGrid, 2 * kGrid, 2 * kGrid);
    row->setSpacing(kGrid + kGrid / 2);
    glyph_ = new GlyphWidget(20, card);
    row->addWidget(glyph_, 0, Qt::AlignTop);
    auto* texts = new QVBoxLayout;
    texts->setSpacing(kGrid / 2);
    title_ = new QLabel(card);
    title_->setObjectName(QStringLiteral("questionTitle"));
    title_->setTextFormat(Qt::PlainText);
    title_->setWordWrap(true);
    makeHeading(title_, 0);
    detail_ = new SecondaryLabel(card);
    detail_->setObjectName(QStringLiteral("questionDetail"));
    detail_->setTextFormat(Qt::PlainText);
    detail_->setWordWrap(true);
    texts->addWidget(title_);
    texts->addWidget(detail_);
    texts->addSpacing(kGrid / 2);
    buttons_ = new FlowRow(card);
    texts->addWidget(buttons_);
    row->addLayout(texts, 1);
    hide();
}

void QuestionPanel::ask(const Question& question) {
    const bool sameButtons = question.id == question_.id && question.buttons == question_.buttons;
    question_ = question;
    glyph_->setGlyph(question.glyph);
    title_->setText(question.title);
    detail_->setText(question.detail);
    detail_->setVisible(!question.detail.isEmpty());
    setAccessibleName(question.title);
    if (!sameButtons) {
        QList<QWidget*> buttons;
        for (const PanelAction& action : question.buttons) {
            auto* button = new ActionButton(escapedForButton(action.text), action.id == question.returnButton, buttons_);
            button->setSmall();
            button->setObjectName(QStringLiteral("question_%1").arg(action.id));
            button->setToolTip(action.toolTip);
            connect(button, &QPushButton::clicked, this, [this, id = action.id] { choose(id); });
            buttons << button;
        }
        buttons_->setWidgets(buttons);
    }
    setVisible(isAsking());
    emit changed();
}

void QuestionPanel::dismiss() {
    ask(Question{});
}

bool QuestionPanel::choose(const QString& buttonId) {
    const bool known = std::any_of(question_.buttons.begin(), question_.buttons.end(),
                                   [&buttonId](const PanelAction& action) { return action.id == buttonId; });
    if (!isAsking() || !known) return false;
    const QString questionId = question_.id;  // a listener may ask something else at once
    emit answered(questionId, buttonId);
    return true;
}

}  // namespace wakedeck::app
