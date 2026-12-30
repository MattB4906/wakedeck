// StepsView: the readable steps of a run, one line each: a glyph, what it is,
// what was observed in a few words, and how long it took when that is worth
// knowing (the exact times are in the timeline). Under them the progress of the
// wait with the usual time. Shown during and after a run.
#pragma once

#include <QString>
#include <vector>

#include "Look.h"
#include "WhatHappened.h"
#include "app/RunController.h"

class QVBoxLayout;
class QLabel;
class QProgressBar;

namespace wakedeck::app {

class StepsView final : public QWidget {
    Q_OBJECT
public:
    explicit StepsView(QWidget* parent = nullptr);
    // Everything about the run; hides itself when there is no line to show. Once
    // the run is over, steps it never reached are left out: they did not happen.
    void showRun(const RunState& state, const RunFacts& facts);
    void showClocks(const RunState& state);  // only the progress and the running times

    bool progressVisible() const { return !progressRow_->isHidden(); }
    QString progressText() const { return progressText_; }
    int progressPermille() const;

private:
    struct Row {
        StepId id;
        QWidget* widget;
        GlyphWidget* glyph;
        SecondaryLabel* title;
        QLabel* detail;
        QLabel* time;
    };
    void rebuild(const std::vector<RunStep>& steps);

    QVBoxLayout* rowsLayout_ = nullptr;
    std::vector<Row> rows_;
    QWidget* progressRow_ = nullptr;
    QProgressBar* progressBar_ = nullptr;
    QLabel* progressLabel_ = nullptr;
    QString progressText_;
};

// The words of one line, on their own so they can be tested.
QString stepLineTitle(const RunStep& step, const RunFacts& facts);
QString stepLineDetail(const RunStep& step, const RunState& state, const RunFacts& facts);
// "0:12" while active; afterwards only for a step that took long enough to notice.
QString stepLineTime(const RunStep& step, const QDateTime& now);
Glyph stepGlyph(const RunStep& step, RunKind kind);

}  // namespace wakedeck::app
