// Interrupt: turns Ctrl-C and a polite request to end (SIGINT, SIGTERM, SIGHUP)
// into a signal of the event loop, so that a command can stop in order. A wake
// command runs in a process group of its own: the terminal's Ctrl-C does not
// reach it, and it would go on after wakedeck-cli if nobody ended it.
#pragma once

#include <QObject>

class QSocketNotifier;

namespace wakedeck::cli {

// At most one at a time. The signals work as before once it is destroyed.
class Interrupt final : public QObject {
    Q_OBJECT
public:
    explicit Interrupt(QObject* parent = nullptr);
    ~Interrupt() override;

    // The usual exit code of a program ended by this signal, e.g. 130 for Ctrl-C.
    static int exitCode(int signal) { return 128 + signal; }

signals:
    void requested(int signal);  // once

private:
    int pipe_[2] = {-1, -1};
    QSocketNotifier* notifier_ = nullptr;
};

}  // namespace wakedeck::cli
