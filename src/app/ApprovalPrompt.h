// ApprovalPrompt: asks the user before a saved computer runs a program on this
// Mac for the first time. It listens to a RunController, which has already
// refused to start; only the user's own answer here approves and starts again.
// Whatever caused the start (a button, a link, the Dock, Connect on Launch)
// cannot answer.
#pragma once

#include <QObject>
#include <functional>

#include "RunController.h"
#include "engine/ProgramApprovals.h"

class QWidget;

namespace wakedeck::app {

// The question as a dialog: every program and argument in full, with "Don't
// Allow" as the default button. True only for Allow.
bool askToAllowPrograms(QWidget* parent, const ApprovalRequest& request);

class ApprovalPrompt final : public QObject {
    Q_OBJECT
public:
    // `window` is the dialog's parent; while it is hidden nobody can answer, so
    // nothing is asked and the refusal stays.
    ApprovalPrompt(RunController* runs, ProgramApprovals approvals, QWidget* window);

    using Question = std::function<bool(const ApprovalRequest&)>;
    void setQuestion(Question question) { question_ = std::move(question); }  // tests

private:
    void ask();

    RunController* runs_;
    ProgramApprovals approvals_;
    Question question_;
    bool asking_ = false;
};

}  // namespace wakedeck::app
