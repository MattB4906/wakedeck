// CommandWaker: wakes a computer by running a program of the user's choice, for
// example ssh to a small computer at home that sends the wake packet there.
// The program gets a list of arguments and never goes through a shell. It runs
// in its own process group, so the time limit (or closing WakeDeck) also ends
// whatever the program started, and nothing else.
//
// Whether the user approved this program is the caller's business: check that
// before creating one.
#pragma once

#include <QByteArray>
#include <QProcess>
#include <QString>
#include <QStringList>
#include <functional>

#include "QtWaker.h"

class QTimer;

namespace wakedeck {

struct WakeCommand {
    static constexpr int kDefaultTimeoutMs = 20000;
    static constexpr int kDefaultGraceMs = 2000;

    QString program;        // full path; never looked up in PATH
    QStringList arguments;  // passed on as they are
    int timeoutMs = kDefaultTimeoutMs;
    int graceMs = kDefaultGraceMs;  // between the polite and the hard request to end
};

// PATH for the program: what was there, then Homebrew's folders if missing, so
// that a script finds its tools also when WakeDeck was opened from the Finder.
QString extendedPath(const QString& path);

// The end of a program's output as one line that is safe to show: the last few
// lines, without control or invisible characters, cut to `maxLength`.
QString outputTail(const QByteArray& output, int maxLines = 3, int maxLength = 300);

// Reports success when the program ends with exit code 0. That says that the
// command finished, not that the computer is awake, and the summary says so.
class CommandWaker final : public Waker {
    Q_OBJECT
public:
    explicit CommandWaker(WakeCommand command, QObject* parent = nullptr);
    // Ends a program that is still running: politely, then hard a moment later.
    // Waits a fraction of a second at most.
    ~CommandWaker() override;
    void start() override;

private:
    void onStartFailed();
    void onExited(int exitCode, QProcess::ExitStatus status);
    void onTimeLimit();
    void waitForGroup();
    void readOutput();
    void finishLater(bool ok, const QString& summary);
    void finish(bool ok, const QString& summary);
    QString programName() const;
    QString withOutput(const QString& text) const;

    WakeCommand command_;
    QProcess* process_ = nullptr;
    QTimer* limit_ = nullptr;
    qint64 group_ = 0;      // the process group; 0 once there is nothing left to end
    bool started_ = false;
    bool programRan_ = false;
    bool ending_ = false;   // the time limit passed and the group was asked to end
    qint64 endingForMs_ = 0;
    QByteArray output_;     // only the end of it
    bool done_ = false;
};

}  // namespace wakedeck
