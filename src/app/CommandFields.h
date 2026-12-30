// CommandFields: the fields for a program that wakes a computer: which one, its
// arguments as one line of text, and how long it may take. The editor shows
// them twice (main way and second way), the setup assistant once.
#pragma once

#include <QString>
#include <QStringList>
#include <QWidget>
#include <optional>

class QLineEdit;
class QSpinBox;

namespace wakedeck::app {

class CommandFields final : public QWidget {
    Q_OBJECT
public:
    // `prefix` starts the object names: "wake" gives "wakeProgramEdit",
    // "wakeArgumentsEdit" and "wakeTimeoutSpin".
    CommandFields(const QString& prefix, bool withTimeLimit, QWidget* parent = nullptr);

    void setCommand(const QString& program, const QStringList& arguments, int timeoutSeconds);
    QString program() const;
    int timeoutSeconds() const;
    // The list that was handed in when nobody changed the text: a line of text
    // cannot show every argument there can be, such as one with a line break.
    std::optional<QStringList> arguments(QString* error) const;
    // Empty when this can be run, otherwise what to correct.
    QString problem() const;
    QWidget* firstField() const;

signals:
    void edited();

private:
    void browse();

    QLineEdit* programEdit_ = nullptr;
    QLineEdit* argumentsEdit_ = nullptr;
    QSpinBox* timeoutSpin_ = nullptr;
    QStringList argumentsGiven_;
    QString argumentsShown_;
};

}  // namespace wakedeck::app
