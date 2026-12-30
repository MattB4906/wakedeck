// TailscaleTool: runs Tailscale's own command-line tool once, without blocking
// and with a time limit. TailscaleReader and TailscalePinger are built on it.
#pragma once

#include <QByteArray>
#include <QObject>
#include <QString>
#include <QStringList>

class QProcess;
class QTimer;

namespace wakedeck {

struct TailscaleToolOutput {
    enum class End {
        NotFound,    // there is no tool on this Mac
        NotStarted,  // it could not be started
        TimeLimit,   // stopped at the limit; what it had printed by then is kept
        Crashed,
        Exited
    };
    End end = End::NotFound;
    int exitCode = 0;  // for Exited
    QByteArray standardOutput;
    QByteArray standardError;
    QString error;  // why this is not a clean end, in words; empty after exit code 0
};

// Emits finished() exactly once after start(), never from inside it. The tool
// is killed at the limit, and when this object is destroyed.
class TailscaleTool final : public QObject {
    Q_OBJECT
public:
    explicit TailscaleTool(int limitMs, QObject* parent = nullptr);
    ~TailscaleTool() override;
    void start(const QStringList& arguments);

signals:
    void finished(const wakedeck::TailscaleToolOutput& output);

private:
    void finish(TailscaleToolOutput::End end, const QString& error, int exitCode = 0);

    int limitMs_;
    QProcess* process_ = nullptr;
    QTimer* limit_ = nullptr;
    bool started_ = false;
    bool done_ = false;
};

}  // namespace wakedeck
