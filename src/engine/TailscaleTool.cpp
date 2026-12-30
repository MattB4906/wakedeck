#include "TailscaleTool.h"

#include <QProcess>
#include <QProcessEnvironment>
#include <QTimer>

#include "Tailscale.h"

namespace wakedeck {

TailscaleTool::TailscaleTool(int limitMs, QObject* parent) : QObject(parent), limitMs_(limitMs) {}

TailscaleTool::~TailscaleTool() {
    if (process_ && process_->state() != QProcess::NotRunning) {
        process_->disconnect(this);
        process_->kill();
        process_->waitForFinished(1000);
    }
}

void TailscaleTool::start(const QStringList& arguments) {
    using End = TailscaleToolOutput::End;
    if (started_) return;
    started_ = true;
    const QString tool = findTailscaleCli();
    if (tool.isEmpty()) {
        QTimer::singleShot(0, this, [this] { finish(End::NotFound, QStringLiteral("Tailscale's command-line tool was not found")); });
        return;
    }
    process_ = new QProcess(this);
    process_->setProgram(tool);
    process_->setArguments(arguments);
    process_->setStandardInputFile(QProcess::nullDevice());
    // The program inside Tailscale.app is both the app and the tool. Started
    // from the Dock or the Finder there is no terminal around it to tell which
    // is meant, and it would behave as the app; this asks for the tool.
    QProcessEnvironment environment = QProcessEnvironment::systemEnvironment();
    environment.insert(QStringLiteral("TAILSCALE_BE_CLI"), QStringLiteral("1"));
    process_->setProcessEnvironment(environment);
    connect(process_, &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
        // Queued: QProcess may report this from inside start().
        if (error != QProcess::FailedToStart) return;
        QTimer::singleShot(0, this, [this] { finish(End::NotStarted, QStringLiteral("Tailscale's command-line tool could not be started")); });
    });
    connect(process_, &QProcess::finished, this, [this](int exitCode, QProcess::ExitStatus exitStatus) {
        if (exitStatus != QProcess::NormalExit) {
            finish(End::Crashed, QStringLiteral("Tailscale's command-line tool crashed"));
            return;
        }
        finish(End::Exited,
               exitCode == 0 ? QString() : QStringLiteral("Tailscale's command-line tool exited with code %1").arg(exitCode), exitCode);
    });
    limit_ = new QTimer(this);
    limit_->setSingleShot(true);
    connect(limit_, &QTimer::timeout, this, [this] {
        finish(End::TimeLimit, QStringLiteral("Tailscale's command-line tool did not answer within %1 ms").arg(limitMs_));
    });
    limit_->start(limitMs_);
    process_->start();
}

void TailscaleTool::finish(TailscaleToolOutput::End end, const QString& error, int exitCode) {
    if (done_) return;
    done_ = true;
    if (limit_) limit_->stop();
    TailscaleToolOutput output;
    output.end = end;
    output.error = error;
    output.exitCode = exitCode;
    if (process_) {
        output.standardOutput = process_->readAllStandardOutput();
        output.standardError = process_->readAllStandardError();
        if (process_->state() != QProcess::NotRunning) {
            process_->disconnect(this);
            process_->kill();  // the destructor waits for it
        }
    }
    emit finished(output);
}

}  // namespace wakedeck
