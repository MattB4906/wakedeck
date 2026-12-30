#include "CommandWaker.h"

#include <QDir>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QProcessEnvironment>
#include <QRegularExpression>
#include <QThread>
#include <QTimer>
#include <algorithm>
#include <csignal>
#include <utility>

namespace wakedeck {
namespace {

constexpr int kKeptOutput = 8 * 1024;  // bytes; plenty for a few lines
constexpr int kGroupPollMs = 25;
constexpr int kDestructorGraceMs = 250;
constexpr int kGiveUpMs = 2000;  // after the hard request: a program running as another user cannot be ended

// Whether the group still has a process that can be signalled.
bool groupExists(qint64 group) {
    return group > 1 && ::kill(static_cast<pid_t>(-group), 0) == 0;
}

void signalGroup(qint64 group, int signal) {
    // 0 and 1 would address WakeDeck's own group and every process of the user.
    if (group > 1) ::kill(static_cast<pid_t>(-group), signal);
}

QString seconds(int ms) {
    return ms % 1000 == 0 ? QStringLiteral("%1 s").arg(ms / 1000) : QStringLiteral("%1 ms").arg(ms);
}

}  // namespace

QString extendedPath(const QString& path) {
    QStringList folders = path.split(QLatin1Char(':'), Qt::SkipEmptyParts);
    if (folders.isEmpty()) {
        folders = QStringList{QStringLiteral("/usr/bin"), QStringLiteral("/bin"), QStringLiteral("/usr/sbin"),
                              QStringLiteral("/sbin")};
    }
    for (const QString& extra : {QStringLiteral("/opt/homebrew/bin"), QStringLiteral("/usr/local/bin")}) {
        if (!folders.contains(extra)) folders << extra;
    }
    return folders.join(QLatin1Char(':'));
}

QString outputTail(const QByteArray& output, int maxLines, int maxLength) {
    QString text = QString::fromUtf8(output);
    // Colour and cursor sequences first, or their printable half would stay behind.
    static const QRegularExpression escapes(
        QStringLiteral("\\x1b(?:\\[[0-?]*[ -/]*[@-~]|\\][^\\x07\\x1b]*(?:\\x07|\\x1b\\\\)?|[@-Z\\\\^_])"));
    text.remove(escapes);

    QStringList lines;
    static const QRegularExpression lineBreaks(QStringLiteral("[\\r\\n\\x{2028}\\x{2029}]+"));
    for (const QString& raw : text.split(lineBreaks, Qt::SkipEmptyParts)) {
        QString line;
        for (const QChar c : raw) {
            if (c == QLatin1Char('\t')) {
                line += QLatin1Char(' ');
            } else if (c.category() != QChar::Other_Control && c.category() != QChar::Other_Format) {
                line += c;  // Other_Format: invisible characters that can reorder the text around them
            }
        }
        line = line.simplified();
        if (!line.isEmpty()) lines << line;
    }
    if (lines.size() > maxLines) lines = lines.mid(lines.size() - maxLines);

    QString tail = lines.join(QStringLiteral(" / "));
    if (tail.size() > maxLength) {
        tail = tail.right(std::max(maxLength - 1, 0));
        if (!tail.isEmpty() && tail.front().isLowSurrogate()) tail.remove(0, 1);  // half a character
        tail.prepend(QChar(0x2026));
    }
    return tail;
}

CommandWaker::CommandWaker(WakeCommand command, QObject* parent) : Waker(parent), command_(std::move(command)) {}

CommandWaker::~CommandWaker() {
    if (!process_) return;
    process_->disconnect(this);
    // Still between fork and exec: the group exists only once the program runs.
    if (process_->state() == QProcess::Starting) {
        process_->waitForStarted(1000);
        group_ = process_->processId();
    }
    const auto gone = [this] {
        if (process_->state() != QProcess::NotRunning) process_->waitForFinished(1);  // also collects it
        return process_->state() == QProcess::NotRunning && !groupExists(group_);
    };
    if (group_ > 0 && !gone()) {
        signalGroup(group_, SIGTERM);
        QElapsedTimer waited;
        waited.start();
        while (!gone() && waited.elapsed() < kDestructorGraceMs) QThread::msleep(5);
        if (!gone()) signalGroup(group_, SIGKILL);
    }
    if (process_->state() != QProcess::NotRunning) {
        process_->kill();
        // A program that took another user's rights cannot be ended from here.
        // Let go of it: QProcess's own destructor would block for half a minute.
        if (!process_->waitForFinished(500)) process_->setParent(nullptr);
    }
}

QString CommandWaker::programName() const {
    const QString name = outputTail(QFileInfo(command_.program).fileName().toUtf8(), 1, 60);
    return name.isEmpty() ? QStringLiteral("the program") : name;
}

void CommandWaker::start() {
    if (started_) return;
    started_ = true;
    const QFileInfo info(command_.program);
    if (command_.program.isEmpty()) {
        finishLater(false, QStringLiteral("no wake command is set"));
        return;
    }
    if (!info.isAbsolute()) {
        finishLater(false, QStringLiteral("the wake command needs the full path of the program, for example /usr/bin/ssh"));
        return;
    }
    if (!info.exists()) {
        finishLater(false, QStringLiteral("the wake command was not found: %1").arg(programName()));
        return;
    }
    if (!info.isFile() || !info.isExecutable()) {
        finishLater(false, QStringLiteral("the wake command is not a program that can be run: %1").arg(programName()));
        return;
    }

    process_ = new QProcess(this);
    process_->setProgram(command_.program);
    process_->setArguments(command_.arguments);
    process_->setWorkingDirectory(QDir::homePath());
    process_->setStandardInputFile(QProcess::nullDevice());
    process_->setProcessChannelMode(QProcess::MergedChannels);
    QProcessEnvironment environment = QProcessEnvironment::systemEnvironment();
    environment.insert(QStringLiteral("PATH"), extendedPath(environment.value(QStringLiteral("PATH"))));
    process_->setProcessEnvironment(environment);
    // A session of its own is also a process group of its own, and it has no
    // terminal: a program that wants to ask for a password fails at once
    // instead of waiting for an answer nobody can give.
    process_->setUnixProcessParameters(QProcess::UnixProcessFlag::CreateNewSession |
                                       QProcess::UnixProcessFlag::ResetSignalHandlers);

    connect(process_, &QProcess::started, this, [this] {
        group_ = process_->processId();
        programRan_ = true;
    });
    connect(process_, &QProcess::readyRead, this, [this] { readOutput(); });
    connect(process_, &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart) onStartFailed();
    });
    connect(process_, &QProcess::finished, this,
            [this](int exitCode, QProcess::ExitStatus status) { onExited(exitCode, status); });

    limit_ = new QTimer(this);
    limit_->setSingleShot(true);
    connect(limit_, &QTimer::timeout, this, [this] { onTimeLimit(); });
    limit_->start(std::max(command_.timeoutMs, 1));
    process_->start();
}

void CommandWaker::readOutput() {
    output_ += process_->readAll();
    if (output_.size() > kKeptOutput) output_ = output_.right(kKeptOutput);
}

void CommandWaker::onStartFailed() {
    finishLater(false, QStringLiteral("the wake command could not be started: %1").arg(programName()));
}

void CommandWaker::onExited(int exitCode, QProcess::ExitStatus status) {
    readOutput();
    if (ending_) return;  // waitForGroup() reports once the whole group is gone
    // The program ended by itself. Something it deliberately left running is not
    // WakeDeck's to end, and from here on the group number may be used again.
    group_ = 0;
    if (status != QProcess::NormalExit) {
        finish(false, withOutput(QStringLiteral("the wake command stopped unexpectedly (%1)").arg(programName())));
    } else if (exitCode != 0) {
        finish(false, withOutput(QStringLiteral("the wake command failed (%1, exit code %2)").arg(programName()).arg(exitCode)));
    } else {
        finish(true, QStringLiteral("wake command finished (%1), which does not mean the PC is awake").arg(programName()));
    }
}

void CommandWaker::onTimeLimit() {
    if (done_ || !process_ || process_->state() == QProcess::NotRunning) return;
    ending_ = true;
    if (group_ == 0) {
        process_->kill();  // not even started after the whole time limit
    } else {
        signalGroup(group_, SIGTERM);
    }
    waitForGroup();
}

// Looks at the group every few milliseconds. It keeps its number for as long as
// it has a member, so a group that is still there is still the one started here.
void CommandWaker::waitForGroup() {
    if (done_) return;
    const bool running = process_->state() != QProcess::NotRunning;
    if (!running && !groupExists(group_)) {
        group_ = 0;
        finish(false, withOutput(QStringLiteral("the wake command did not finish within %1 and was stopped (%2)")
                                     .arg(seconds(command_.timeoutMs), programName())));
        return;
    }
    if (endingForMs_ >= command_.graceMs + kGiveUpMs) {
        finish(false, withOutput(QStringLiteral("the wake command did not finish within %1 and could not be stopped (%2)")
                                     .arg(seconds(command_.timeoutMs), programName())));
        return;
    }
    if (endingForMs_ >= command_.graceMs) signalGroup(group_, SIGKILL);
    endingForMs_ += kGroupPollMs;
    QTimer::singleShot(kGroupPollMs, this, [this] { waitForGroup(); });
}

QString CommandWaker::withOutput(const QString& text) const {
    const QString tail = outputTail(output_);
    return tail.isEmpty() ? text : QStringLiteral("%1. It said: %2").arg(text, tail);
}

// For results known inside start(), or reported by QProcess from inside it.
void CommandWaker::finishLater(bool ok, const QString& summary) {
    QTimer::singleShot(0, this, [this, ok, summary] { finish(ok, summary); });
}

void CommandWaker::finish(bool ok, const QString& summary) {
    if (done_) return;
    done_ = true;
    if (limit_) limit_->stop();
    WakeResult result;
    result.commands = ok ? 1 : 0;
    result.commandsTotal = 1;
    result.commandRan = programRan_;
    result.summary = summary;
    if (!ok) result.errors << summary;
    conclude(std::move(result));
}

}  // namespace wakedeck
