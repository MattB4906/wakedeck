// QuestionPanel: the one place where the window asks something or shows
// something that is going on after a run, with up to three buttons. It knows
// nothing about the question: whoever asks gives it an id, texts and buttons,
// and hears which button was chosen.
//
//   ask({"appOpen", "Cyberpunk is already open on this PC", "What do you want to do?",
//        {{"resume", "Resume it"}, {"open", "Open Desktop instead"}, {"cancel", "Cancel"}}, "resume", "cancel"});
//
// Asking again with the same id updates the texts in place (a countdown, say)
// without moving the keyboard focus.
#pragma once

#include <QString>
#include <vector>

#include "Look.h"
#include "PanelAction.h"

class QLabel;

namespace wakedeck::app {

class FlowRow;

struct Question {
    QString id;      // empty: no question
    QString title;   // the question or the state, in one line
    QString detail;  // may be empty
    std::vector<PanelAction> buttons;
    QString returnButton;  // the id that Return chooses; empty: none
    QString escapeButton;  // the id that Esc chooses; empty: none
    Glyph glyph = Glyph::Choice;  // Attention only for a problem, Busy for something going on
    // What the line under the computer's name says meanwhile, so that it does
    // not contradict the question ("Ready, waiting for your choice"). Empty: as without one.
    QString stateText;
    Glyph stateGlyph = Glyph::Done;
};

class QuestionPanel final : public QWidget {
    Q_OBJECT
public:
    explicit QuestionPanel(QWidget* parent = nullptr);
    void ask(const Question& question);
    void dismiss();
    bool isAsking() const { return !question_.id.isEmpty(); }
    const Question& question() const { return question_; }
    // Choose as if the button had been clicked. False: nothing is asked, or no such button.
    bool choose(const QString& buttonId);

signals:
    // The panel stays until dismiss() or the next ask(): the answer may take a moment.
    void answered(const QString& questionId, const QString& buttonId);
    void changed();  // asked, updated or dismissed

private:
    Question question_;
    GlyphWidget* glyph_ = nullptr;
    QLabel* title_ = nullptr;
    QLabel* detail_ = nullptr;
    FlowRow* buttons_ = nullptr;
};

}  // namespace wakedeck::app
