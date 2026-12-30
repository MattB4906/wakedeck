#include "StepsView.h"

#include <QHBoxLayout>
#include <QProgressBar>
#include <QVBoxLayout>

#include "engine/Explain.h"

namespace wakedeck::app {
namespace {

constexpr int kGlyphSize = 18;
constexpr int kNoticeableMs = 3000;  // a finished step shows its time from here on

QString capitalized(QString text) {
    if (!text.isEmpty()) text[0] = text[0].toUpper();
    return text;
}

QString stateWord(StepState state) {
    switch (state) {
    case StepState::Pending: return QStringLiteral("not reached yet");
    case StepState::Active: return QStringLiteral("in progress");
    case StepState::Done: return QStringLiteral("done");
    case StepState::Skipped: return QStringLiteral("skipped");
    case StepState::Failed: return QStringLiteral("failed");
    case StepState::Cancelled: return QStringLiteral("cancelled");
    }
    return {};
}

}  // namespace

Glyph stepGlyph(const RunStep& step, RunKind kind) {
    switch (step.state) {
    case StepState::Pending: return Glyph::Unknown;
    case StepState::Active: return Glyph::Busy;
    case StepState::Done: return Glyph::Done;
    // A computer that does not answer a check is a result, not a failure.
    case StepState::Failed: return kind == RunKind::Check ? Glyph::Silent : Glyph::Failed;
    case StepState::Skipped:
    case StepState::Cancelled: return Glyph::Skipped;
    }
    return Glyph::Unknown;
}

QString stepLineTitle(const RunStep& step, const RunFacts& facts) {
    const bool failed = step.state == StepState::Failed;
    if (step.id == StepId::Open) return QStringLiteral("Open %1").arg(facts.client.isEmpty() ? QStringLiteral("the app") : facts.client);
    if (step.id == StepId::Waiting && step.state == StepState::Done) return QStringLiteral("Answer");
    if (step.id == StepId::Waiting && failed) return QStringLiteral("No answer");
    if (step.id == StepId::Ready && failed) return isSilence(facts.lastCheck) ? QStringLiteral("No answer") : QStringLiteral("Not ready");
    return stepTitle(step.id);
}

namespace {

QString afterHowLong(const RunStep& step) {
    const qint64 ms = step.startedAt.msecsTo(step.endedAt);
    return ms < 1000 ? QStringLiteral("At once") : QStringLiteral("After %1").arg(formatDuration(static_cast<int>(ms)));
}

QString notReadyDetail(const RunFacts& facts) {
    const QString service = facts.service.isEmpty() ? QStringLiteral("the service") : facts.service;
    if (isSilence(facts.lastCheck)) return QStringLiteral("Probably asleep");
    if (facts.lastCheck == ProbeStatus::Refused) return QStringLiteral("Something answered, but %1 is not running").arg(service);
    if (facts.lastCheck == ProbeStatus::NotReady) return QStringLiteral("Something else answered");
    if (facts.lastCheck == ProbeStatus::ResolveFailed) return QStringLiteral("Its address was not found");
    return QStringLiteral("The check did not work");
}

}  // namespace

// Short on purpose; the whole observation is the tooltip and in the details.
QString stepLineDetail(const RunStep& step, const RunState& state, const RunFacts& facts) {
    if (step.state == StepState::Pending) return {};
    if (step.state == StepState::Cancelled) return QStringLiteral("Cancelled");
    const bool active = step.state == StepState::Active;
    const bool done = step.state == StepState::Done;
    const bool skipped = step.state == StepState::Skipped;
    switch (step.id) {
    case StepId::Wake:
        if (skipped) return QStringLiteral("Not needed");
        if (active) return QStringLiteral("Sending…");
        if (!done) return QStringLiteral("Could not be sent");
        return state.wakeSends > 1 ? QStringLiteral("Sent %1 times").arg(state.wakeSends) : QStringLiteral("Sent");
    case StepId::Waiting:
        if (skipped) return QStringLiteral("Not needed");
        return active ? QString() : afterHowLong(step);
    case StepId::Tailscale:
        // Only this Mac's side. What Tailscale shows about the PC can be out of
        // date, and beside a green tick it would read as "the PC is on".
        if (active) return QStringLiteral("Asking…");
        if (skipped) return QStringLiteral("Not checked");
        return done ? QStringLiteral("Connected") : QStringLiteral("Off on this Mac");
    case StepId::Ready:
        if (active) return QStringLiteral("Checking…");
        if (done) return facts.service.isEmpty() ? QStringLiteral("Answering") : QStringLiteral("%1 is answering").arg(facts.service);
        return notReadyDetail(facts);
    case StepId::Open:
        if (active) return QStringLiteral("Opening…");
        if (done) return QStringLiteral("Opened");
        return facts.clientMissing ? QStringLiteral("Not found on this Mac") : QStringLiteral("Could not be opened");
    }
    return {};
}

QString stepLineTime(const RunStep& step, const QDateTime& now) {
    const bool active = step.state == StepState::Active;
    // The wait says how long it took in words.
    if (!active && (!step.endedAt.isValid() || step.id == StepId::Waiting)) return {};
    const qint64 ms = step.startedAt.msecsTo(active ? now : step.endedAt);
    return ms < (active ? 1000 : kNoticeableMs) ? QString() : formatDuration(static_cast<int>(ms));
}

StepsView::StepsView(QWidget* parent) : QWidget(parent) {
    setObjectName(QStringLiteral("stepsView"));
    setAccessibleName(QStringLiteral("Steps"));
    auto* outer = new QVBoxLayout(this);
    outer->setContentsMargins(0, 0, 0, 0);
    auto* card = new Card(this);
    outer->addWidget(card);
    auto* layout = new QVBoxLayout(card);
    layout->setContentsMargins(2 * kGrid, kGrid + kGrid / 2, 2 * kGrid, kGrid + kGrid / 2);
    layout->setSpacing(kGrid);
    rowsLayout_ = new QVBoxLayout;
    rowsLayout_->setSpacing(kGrid);
    layout->addLayout(rowsLayout_);

    progressRow_ = new QWidget(card);
    auto* progressLayout = new QVBoxLayout(progressRow_);
    progressLayout->setContentsMargins(kGlyphSize + kGrid + kGrid / 2, 0, 0, kGrid / 2);  // under the titles
    progressLayout->setSpacing(kGrid / 2);
    progressBar_ = new QProgressBar(progressRow_);
    progressBar_->setObjectName(QStringLiteral("waitProgress"));
    progressBar_->setAccessibleName(QStringLiteral("Progress of the wait"));
    progressBar_->setRange(0, 1000);
    progressBar_->setTextVisible(false);
    progressLabel_ = new SecondaryLabel(progressRow_);
    progressLabel_->setObjectName(QStringLiteral("waitProgressText"));
    progressLayout->addWidget(progressBar_);
    progressLayout->addWidget(progressLabel_);
    progressRow_->hide();
    hide();
}

void StepsView::rebuild(const std::vector<RunStep>& steps) {
    rowsLayout_->removeWidget(progressRow_);
    for (const Row& row : rows_) delete row.widget;
    rows_.clear();
    for (const RunStep& step : steps) {
        Row row;
        row.id = step.id;
        row.widget = new QWidget(this);
        auto* layout = new QHBoxLayout(row.widget);
        layout->setContentsMargins(0, 0, 0, 0);
        layout->setSpacing(kGrid + kGrid / 2);
        row.glyph = new GlyphWidget(kGlyphSize, row.widget);
        row.title = new SecondaryLabel(row.widget);
        row.title->setTextFormat(Qt::PlainText);
        row.title->setMinimumWidth(row.title->fontMetrics().horizontalAdvance(stepTitle(StepId::Waiting)) + kGrid);
        row.detail = new SecondaryLabel(row.widget);
        row.detail->setTextFormat(Qt::PlainText);
        row.detail->setWordWrap(true);
        row.time = new SecondaryLabel(row.widget);
        row.time->setTextFormat(Qt::PlainText);
        row.time->setAlignment(Qt::AlignRight | Qt::AlignTop);
        layout->addWidget(row.glyph, 0, Qt::AlignTop);
        layout->addWidget(row.title, 0, Qt::AlignTop);
        layout->addWidget(row.detail, 1, Qt::AlignTop);
        layout->addWidget(row.time, 0, Qt::AlignTop);
        rowsLayout_->addWidget(row.widget);
        rows_.push_back(row);
        // The progress belongs to the wait.
        if (step.id == StepId::Waiting) rowsLayout_->addWidget(progressRow_);
    }
}

void StepsView::showRun(const RunState& state, const RunFacts& facts) {
    const bool same = rows_.size() == state.steps.size() &&
                      std::equal(rows_.begin(), rows_.end(), state.steps.begin(),
                                 [](const Row& row, const RunStep& step) { return row.id == step.id; });
    if (!same) rebuild(state.steps);
    const QDateTime now = QDateTime::currentDateTime();
    bool any = false;
    for (std::size_t i = 0; i < rows_.size(); ++i) {
        const RunStep& step = state.steps[i];
        const bool pending = step.state == StepState::Pending;
        const bool shown = state.running || !pending;
        any = any || shown;
        const Row& row = rows_[i];
        row.glyph->setGlyph(stepGlyph(step, state.kind));
        row.title->setText(stepLineTitle(step, facts));
        row.title->setSecondary(pending);  // still to come: said more quietly, not switched off
        row.detail->setText(stepLineDetail(step, state, facts));
        row.time->setText(stepLineTime(step, now));
        row.widget->setVisible(shown);
        row.widget->setToolTip(step.detail);
        row.widget->setAccessibleName(QStringLiteral("%1: %2").arg(row.title->text(), stateWord(step.state)));
        row.widget->setAccessibleDescription(step.detail);
    }
    setVisible(any);
    showClocks(state);
}

void StepsView::showClocks(const RunState& state) {
    const QDateTime now = QDateTime::currentDateTime();
    for (std::size_t i = 0; i < rows_.size() && i < state.steps.size(); ++i) {
        if (state.steps[i].state != StepState::Active) continue;
        // The progress under the wait counts already; two clocks would only disagree.
        const bool counted = state.steps[i].id == StepId::Waiting && state.progress;
        rows_[i].time->setText(counted ? QString() : stepLineTime(state.steps[i], now));
    }
    progressBar_->setValue(state.progress ? qRound(state.progress->fraction * 1000.0) : 0);
    progressText_ = state.progress ? state.progress->text : QString();
    progressLabel_->setText(capitalized(progressText_));
    progressRow_->setVisible(state.progress.has_value());
}

int StepsView::progressPermille() const { return progressBar_->value(); }

}  // namespace wakedeck::app
