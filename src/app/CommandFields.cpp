#include "CommandFields.h"

#include <QFileDialog>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLineEdit>
#include <QPushButton>
#include <QSpinBox>

#include "engine/ArgumentText.h"
#include "engine/QtWaker.h"

namespace wakedeck::app {

CommandFields::CommandFields(const QString& prefix, bool withTimeLimit, QWidget* parent) : QWidget(parent) {
    auto* form = new QFormLayout(this);
    form->setContentsMargins(0, 0, 0, 0);
    form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);

    programEdit_ = new QLineEdit(this);
    programEdit_->setObjectName(prefix + QStringLiteral("ProgramEdit"));
    programEdit_->setAccessibleName(QStringLiteral("Program"));
    programEdit_->setPlaceholderText(QStringLiteral("full path, for example /usr/bin/ssh"));
    auto* browseButton = new QPushButton(QStringLiteral("Browse…"), this);
    browseButton->setAutoDefault(false);
    auto* row = new QHBoxLayout;
    row->addWidget(programEdit_, 1);
    row->addWidget(browseButton);
    form->addRow(QStringLiteral("Program:"), row);

    argumentsEdit_ = new QLineEdit(this);
    argumentsEdit_->setObjectName(prefix + QStringLiteral("ArgumentsEdit"));
    argumentsEdit_->setAccessibleName(QStringLiteral("Arguments"));
    argumentsEdit_->setPlaceholderText(QStringLiteral("for example me@example.net wake-pc"));
    argumentsEdit_->setToolTip(QStringLiteral("Separated by spaces. Put quotes around one that contains spaces."));
    form->addRow(QStringLiteral("Arguments:"), argumentsEdit_);

    timeoutSpin_ = new QSpinBox(this);
    timeoutSpin_->setObjectName(prefix + QStringLiteral("TimeoutSpin"));
    timeoutSpin_->setAccessibleName(QStringLiteral("Stop the program after"));
    timeoutSpin_->setRange(1, WakeRoute::kMaxTimeoutSeconds);
    timeoutSpin_->setSuffix(QStringLiteral(" s"));
    timeoutSpin_->setValue(WakeRoute::kDefaultTimeoutSeconds);
    form->addRow(QStringLiteral("Stop it after:"), timeoutSpin_);
    form->setRowVisible(timeoutSpin_, withTimeLimit);

    connect(browseButton, &QPushButton::clicked, this, &CommandFields::browse);
    connect(programEdit_, &QLineEdit::textChanged, this, &CommandFields::edited);
    connect(argumentsEdit_, &QLineEdit::textChanged, this, &CommandFields::edited);
}

void CommandFields::setCommand(const QString& program, const QStringList& arguments, int timeoutSeconds) {
    programEdit_->setText(program);
    argumentsEdit_->setText(joinArguments(arguments));
    argumentsGiven_ = arguments;
    argumentsShown_ = argumentsEdit_->text();
    timeoutSpin_->setValue(timeoutSeconds);
}

QString CommandFields::program() const {
    return programEdit_->text().trimmed();
}

int CommandFields::timeoutSeconds() const {
    return timeoutSpin_->value();
}

std::optional<QStringList> CommandFields::arguments(QString* error) const {
    if (argumentsEdit_->text() == argumentsShown_) return argumentsGiven_;
    return splitArguments(argumentsEdit_->text(), error);
}

QString CommandFields::problem() const {
    if (program().isEmpty()) return QStringLiteral("Choose the program that wakes the PC.");
    QString why;
    const auto list = arguments(&why);
    if (list) why = wakeCommandError(program(), *list, timeoutSeconds());
    return why.isEmpty() ? QString() : why.left(1).toUpper() + why.mid(1) + QLatin1Char('.');
}

QWidget* CommandFields::firstField() const {
    return programEdit_;
}

void CommandFields::browse() {
    const QString start = program().isEmpty() ? QStringLiteral("/usr/local/bin") : program();
    const QString chosen = QFileDialog::getOpenFileName(this, QStringLiteral("Choose the program that wakes the PC"), start);
    if (!chosen.isEmpty()) programEdit_->setText(chosen);
}

}  // namespace wakedeck::app
