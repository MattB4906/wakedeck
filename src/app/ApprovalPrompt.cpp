#include "ApprovalPrompt.h"

#include <QDialog>
#include <QDialogButtonBox>
#include <QFontDatabase>
#include <QLabel>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QVBoxLayout>
#include <optional>
#include <utility>

#include "engine/ArgumentText.h"

namespace wakedeck::app {
namespace {

QString purpose(ProgramUse::Role role) {
    switch (role) {
    case ProgramUse::Role::Wake: return QStringLiteral("To wake the computer");
    case ProgramUse::Role::BackupWake: return QStringLiteral("To wake the computer, as the backup");
    case ProgramUse::Role::Client: break;
    }
    return QStringLiteral("To connect, once the computer is ready");
}

// One argument per line, so that a long one cannot hide the next.
QString programsText(const std::vector<ProgramUse>& programs) {
    QStringList lines;
    for (const ProgramUse& use : programs) {
        if (!lines.isEmpty()) lines << QString();
        lines << purpose(use.role) + QLatin1Char(':');
        lines << QStringLiteral("  Program: %1").arg(visibleText(use.program));
        if (use.arguments.isEmpty()) lines << QStringLiteral("  No arguments");
        for (int i = 0; i < use.arguments.size(); ++i) {
            lines << QStringLiteral("  Argument %1: %2").arg(i + 1).arg(visibleText(use.arguments.at(i)));
        }
    }
    return lines.join(QLatin1Char('\n'));
}

QLabel* plainLabel(const QString& text, QWidget* parent) {
    auto* label = new QLabel(parent);
    label->setTextFormat(Qt::PlainText);  // the name may come from someone else's file
    label->setText(text);
    label->setWordWrap(true);
    return label;
}

}  // namespace

bool askToAllowPrograms(QWidget* parent, const ApprovalRequest& request) {
    QDialog dialog(parent);
    dialog.setObjectName(QStringLiteral("approvalDialog"));
    dialog.setWindowTitle(QStringLiteral("Allow this program?"));
    auto* layout = new QVBoxLayout(&dialog);
    const bool one = request.programs.size() == 1;
    layout->addWidget(plainLabel((one ? QStringLiteral("\"%1\" wants to run a program on this Mac.")
                                      : QStringLiteral("\"%1\" wants to run programs on this Mac."))
                                     .arg(visibleText(request.profile.name)),
                                 &dialog));
    auto* programs = new QPlainTextEdit(programsText(request.programs), &dialog);
    programs->setObjectName(QStringLiteral("approvalPrograms"));
    programs->setAccessibleName(QStringLiteral("Programs and arguments"));
    programs->setReadOnly(true);
    programs->setTabChangesFocus(true);
    programs->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
    programs->setMinimumSize(460, 140);
    layout->addWidget(programs, 1);
    layout->addWidget(plainLabel(one ? QStringLiteral("It can do anything you can do on this Mac. Allow it only if you know it and want it. "
                                                      "WakeDeck remembers that you allowed it until the program or its arguments change.")
                                     : QStringLiteral("They can do anything you can do on this Mac. Allow them only if you know and want all of "
                                                      "them. WakeDeck remembers that you allowed them until a program or its arguments change."),
                                 &dialog));
    auto* buttons = new QDialogButtonBox(&dialog);
    QPushButton* deny = buttons->addButton(QStringLiteral("Don't Allow"), QDialogButtonBox::RejectRole);
    QPushButton* allow = buttons->addButton(QStringLiteral("Allow"), QDialogButtonBox::AcceptRole);
    deny->setObjectName(QStringLiteral("approvalDeny"));
    allow->setObjectName(QStringLiteral("approvalAllow"));
    allow->setAutoDefault(false);
    deny->setDefault(true);
    deny->setFocus();
    QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    layout->addWidget(buttons);
    return dialog.exec() == QDialog::Accepted;
}

ApprovalPrompt::ApprovalPrompt(RunController* runs, ProgramApprovals approvals, QWidget* window)
    : QObject(window), runs_(runs), approvals_(std::move(approvals)) {
    question_ = [window](const ApprovalRequest& request) { return window->isVisible() && askToAllowPrograms(window, request); };
    // Queued: the refused start returns first, then a dialog may block.
    connect(runs_, &RunController::approvalNeeded, this, &ApprovalPrompt::ask, Qt::QueuedConnection);
}

void ApprovalPrompt::ask() {
    // One question at a time: a second link cannot pile up dialogs.
    if (asking_ || !runs_->approvalRequest()) return;
    const ApprovalRequest request = *runs_->approvalRequest();
    asking_ = true;
    const bool allowed = question_ && question_(request);
    asking_ = false;
    if (!allowed) return;
    QString why;
    if (!approvals_.approve(request.programs, &why)) {
        runs_->note(QStringLiteral("Could not remember your answer, so nothing was started: %1").arg(why), EventKind::Failure);
        return;
    }
    runs_->startApproved(request);
}

}  // namespace wakedeck::app
