#include "RunLog.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHostAddress>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLockFile>
#include <QRegularExpression>
#include <QSaveFile>
#include <QStringList>
#include <algorithm>
#include <utility>

#include "TimingHistory.h"

namespace wakedeck {
namespace {

constexpr int kFileVersion = 1;
constexpr qint64 kLargestFile = 1024 * 1024;  // bytes; 50 runs need a few kilobytes
constexpr double kLargestNumber = 1e15;       // milliseconds; safe to convert to qint64
constexpr int kMaxSummary = 200;
constexpr int kMaxName = 200;
constexpr int kMaxWakeRequests = 1000000;
constexpr int kLockWaitMs = 500;
constexpr int kReliabilityRuns = 20;
constexpr std::size_t kUsualNeeds = 3;  // worked wakes before "usually" is fair

const QString kAddress = QStringLiteral("(address)");

constexpr RunOutcome kAllOutcomes[] = {RunOutcome::ReadyWithoutWake, RunOutcome::ReadyAfterWaiting, RunOutcome::ReadyAfterWake, RunOutcome::TimedOut,
                                       RunOutcome::WakeFailed,       RunOutcome::LaunchFailed,   RunOutcome::Cancelled,
                                       RunOutcome::TailscaleOff,     RunOutcome::WentSilent,     RunOutcome::Other};

QString oneLine(const QString& text, int maxLength) {
    QString line;
    for (const QChar c : text) {
        if (c.isSpace() || c.category() == QChar::Other_Control) {
            line += QLatin1Char(' ');
        } else if (c.category() != QChar::Other_Format) {
            line += c;
        }
    }
    line = line.simplified();
    if (line.size() > maxLength) {
        line.truncate(maxLength - 1);
        if (line.back().isHighSurrogate()) line.chop(1);  // half a character
        line += QChar(0x2026);
    }
    return line;
}

// Replaces the matches that `isAddress` agrees with.
template <typename Test>
QString replaceMatches(const QString& text, const QRegularExpression& pattern, Test isAddress) {
    QString out;
    qsizetype from = 0;
    QRegularExpressionMatchIterator it = pattern.globalMatch(text);
    while (it.hasNext()) {
        const QRegularExpressionMatch match = it.next();
        if (!isAddress(match.captured())) continue;
        out += text.mid(from, match.capturedStart() - from) + kAddress;
        from = match.capturedEnd();
    }
    return out + text.mid(from);
}

std::optional<qint64> readMs(const QJsonValue& value) {
    if (!value.isDouble() || value.toDouble() < 0 || value.toDouble() > kLargestNumber) return std::nullopt;
    return static_cast<qint64>(value.toDouble());
}

std::optional<RunRecord> readRun(const QJsonObject& object) {
    RunRecord run;
    run.computer = object.value(QLatin1String("computer")).toString().trimmed();
    run.startedAt = QDateTime::fromString(object.value(QLatin1String("startedAt")).toString(), Qt::ISODateWithMs);
    if (run.computer.isEmpty() || !run.startedAt.isValid()) return std::nullopt;
    run.outcome = runOutcomeFromName(object.value(QLatin1String("outcome")).toString());
    run.wakeRequests = std::clamp(object.value(QLatin1String("wakeRequests")).toInt(0), 0, kMaxWakeRequests);
    run.readyMs = readMs(object.value(QLatin1String("readyMs")));
    run.app = oneLine(object.value(QLatin1String("app")).toString(), kMaxName);
    run.playMs = readMs(object.value(QLatin1String("playMs")));
    run.afterPlay = afterPlayResultFromName(object.value(QLatin1String("afterPlay")).toString());
    run.summary = oneLine(object.value(QLatin1String("summary")).toString(), kMaxSummary);
    return run;
}

QJsonObject writeRun(const RunRecord& run) {
    QJsonObject object;
    object[QStringLiteral("computer")] = run.computer.trimmed();
    object[QStringLiteral("startedAt")] = run.startedAt.toUTC().toString(Qt::ISODateWithMs);
    object[QStringLiteral("outcome")] = runOutcomeName(run.outcome);
    object[QStringLiteral("wakeRequests")] = run.wakeRequests;
    if (run.readyMs) object[QStringLiteral("readyMs")] = static_cast<double>(*run.readyMs);
    if (!run.app.isEmpty()) object[QStringLiteral("app")] = oneLine(run.app, kMaxName);
    if (run.playMs) object[QStringLiteral("playMs")] = static_cast<double>(*run.playMs);
    if (run.afterPlay) object[QStringLiteral("afterPlay")] = afterPlayResultName(*run.afterPlay);
    if (!run.summary.isEmpty()) object[QStringLiteral("summary")] = cleanRunSummary(run.summary);
    return object;
}

bool sameComputer(const RunRecord& run, const QString& computer) {
    return TimingHistory::key(run.computer) == TimingHistory::key(computer);
}

QString resultText(const RunRecord& run) {
    const QString requests = run.wakeRequests == 1 ? QStringLiteral("1 wake request")
                                                   : QStringLiteral("%1 wake requests").arg(run.wakeRequests);
    const QString after = run.wakeRequests > 0 ? QStringLiteral(" after %1").arg(requests) : QString();
    switch (run.outcome) {
    case RunOutcome::ReadyWithoutWake: return QStringLiteral("ready without a wake request");
    case RunOutcome::ReadyAfterWaiting:
        return run.readyMs ? QStringLiteral("ready after waiting %1").arg(formatSpan(*run.readyMs)) : QStringLiteral("ready after waiting");
    case RunOutcome::ReadyAfterWake:
        return run.readyMs ? QStringLiteral("ready in %1%2").arg(formatSpan(*run.readyMs), after)
                           : QStringLiteral("ready%1").arg(after);
    case RunOutcome::TimedOut: return QStringLiteral("no answer%1").arg(after);
    case RunOutcome::WakeFailed: return QStringLiteral("the wake request could not be sent");
    case RunOutcome::LaunchFailed: return QStringLiteral("ready, but the client did not open");
    case RunOutcome::WentSilent:
        return (run.readyMs ? QStringLiteral("ready in %1%2").arg(formatSpan(*run.readyMs), after) : QStringLiteral("ready%1").arg(after)) +
               QStringLiteral(", but it did not stay ready");
    case RunOutcome::Cancelled: return QStringLiteral("cancelled");
    case RunOutcome::TailscaleOff: return QStringLiteral("Tailscale was not connected on this Mac");
    case RunOutcome::Other: break;
    }
    return QStringLiteral("ended");
}

}  // namespace

QString runOutcomeName(RunOutcome outcome) {
    switch (outcome) {
    case RunOutcome::ReadyWithoutWake: return QStringLiteral("readyWithoutWake");
    case RunOutcome::ReadyAfterWaiting: return QStringLiteral("readyAfterWaiting");
    case RunOutcome::ReadyAfterWake: return QStringLiteral("readyAfterWake");
    case RunOutcome::TimedOut: return QStringLiteral("timedOut");
    case RunOutcome::WakeFailed: return QStringLiteral("wakeFailed");
    case RunOutcome::LaunchFailed: return QStringLiteral("launchFailed");
    case RunOutcome::WentSilent: return QStringLiteral("wentSilent");
    case RunOutcome::Cancelled: return QStringLiteral("cancelled");
    case RunOutcome::TailscaleOff: return QStringLiteral("tailscaleOff");
    case RunOutcome::Other: break;
    }
    return QStringLiteral("other");
}

RunOutcome runOutcomeFromName(const QString& name) {
    for (RunOutcome outcome : kAllOutcomes) {
        if (runOutcomeName(outcome) == name) return outcome;
    }
    return RunOutcome::Other;
}

QString cleanRunSummary(const QString& text) {
    QString out = text;
    const auto always = [](const QString&) { return true; };
    // user@host first, whatever the host looks like.
    static const QRegularExpression account(QStringLiteral("[^\\s@,;()]+@[^\\s@,;()]*[^\\s@,;().:]"));
    out = replaceMatches(out, account, always);
    static const QRegularExpression mac(QStringLiteral(
        "(?<![0-9A-Fa-f])(?:[0-9A-Fa-f]{2}([:-])(?:[0-9A-Fa-f]{2}\\1){4}[0-9A-Fa-f]{2}|"
        "[0-9A-Fa-f]{4}\\.[0-9A-Fa-f]{4}\\.[0-9A-Fa-f]{4}|[0-9A-Fa-f]{12})(?![0-9A-Fa-f])"));
    out = replaceMatches(out, mac, always);
    // IPv6: anything with two colons that Qt accepts as an address ("12:34:56" is a time).
    static const QRegularExpression ipv6(
        QStringLiteral("(?<![0-9A-Za-z:.])[0-9A-Fa-f]*:[0-9A-Fa-f]*:[0-9A-Fa-f:.]*[0-9A-Fa-f:](?:%[0-9A-Za-z]+)?"));
    out = replaceMatches(out, ipv6, [](const QString& match) { return !QHostAddress(match).isNull(); });
    static const QRegularExpression ipv4(QStringLiteral("(?<![0-9.])[0-9]{1,3}(?:\\.[0-9]{1,3}){3}(?!\\.?[0-9])"));
    out = replaceMatches(out, ipv4, always);
    // Host names with a domain; the names of Mac and Windows programs look alike and stay.
    static const QRegularExpression host(
        QStringLiteral("(?<![\\p{L}\\p{N}_.-])[\\p{L}\\p{N}_-]+(?:\\.[\\p{L}\\p{N}_-]+)*\\.\\p{L}[\\p{L}\\p{N}-]+(?![\\p{L}\\p{N}_-])"),
        QRegularExpression::UseUnicodePropertiesOption);
    out = replaceMatches(out, host, [](const QString& match) {
        const bool program = match.endsWith(QLatin1String(".app")) || match.endsWith(QLatin1String(".exe"));
        return !(program && match.count(QLatin1Char('.')) == 1);
    });
    return oneLine(out, kMaxSummary);
}

QString formatSpan(qint64 ms) {
    if (ms < 1000) return QStringLiteral("less than 1 s");
    const qint64 seconds = ms / 1000;
    if (seconds < 60) return QStringLiteral("%1 s").arg(seconds);
    const qint64 minutes = seconds / 60;
    if (minutes < 60) {
        const QString text = QStringLiteral("%1 min").arg(minutes);
        return seconds % 60 == 0 ? text : QStringLiteral("%1 %2 s").arg(text).arg(seconds % 60);
    }
    const QString text = QStringLiteral("%1 h").arg(minutes / 60);
    return minutes % 60 == 0 ? text : QStringLiteral("%1 %2 min").arg(text).arg(minutes % 60);
}

QString formatRun(const RunRecord& run) {
    QStringList parts{resultText(run)};
    if (run.playMs) {
        parts << (run.app.isEmpty() ? QStringLiteral("open for %1").arg(formatSpan(*run.playMs))
                                    : QStringLiteral("played %1 for %2").arg(run.app, formatSpan(*run.playMs)));
    } else if (!run.app.isEmpty()) {
        parts << QStringLiteral("opened %1").arg(run.app);
    }
    if (run.afterPlay) parts << shortAfterPlayText(*run.afterPlay);
    return QStringLiteral("%1  %2: %3")
        .arg(run.startedAt.toLocalTime().toString(QStringLiteral("yyyy-MM-dd HH:mm")), run.computer,
             parts.join(QStringLiteral("; ")));
}

QString formatRuns(const std::vector<RunRecord>& runs) {
    if (runs.empty()) return QStringLiteral("No runs recorded yet.");
    QStringList lines;
    for (const RunRecord& run : runs) lines << formatRun(run);
    return lines.join(QLatin1Char('\n'));
}

QString describeReliability(const std::vector<RunRecord>& runs) {
    std::vector<RunRecord> newestFirst = runs;
    std::stable_sort(newestFirst.begin(), newestFirst.end(),
                     [](const RunRecord& a, const RunRecord& b) { return a.startedAt > b.startedAt; });
    int wakes = 0;
    int worked = 0;
    std::vector<qint64> times;
    for (const RunRecord& run : newestFirst) {
        if (wakes == kReliabilityRuns) break;
        const bool sent = run.wakeRequests > 0;
        // Being ready counts, whatever happened to the client afterwards, but not
        // when the computer was gone again minutes later. A run that was
        // cancelled while waiting says nothing either way.
        const bool silentAgain = run.outcome == RunOutcome::WentSilent;
        const bool ready = sent && !silentAgain && (run.outcome == RunOutcome::ReadyAfterWake || run.readyMs.has_value());
        const bool failed = !ready && (silentAgain || run.outcome == RunOutcome::WakeFailed || (sent && run.outcome == RunOutcome::TimedOut));
        if (!ready && !failed) continue;
        ++wakes;
        if (!ready) continue;
        ++worked;
        if (run.readyMs) times.push_back(*run.readyMs);
    }
    if (wakes == 0) return {};
    QString text;
    if (wakes == 1) {
        text = worked == 1 ? QStringLiteral("The last wake worked") : QStringLiteral("The last wake did not work");
    } else {
        text = QStringLiteral("%1 of the last %2 wakes worked").arg(worked).arg(wakes);
    }
    if (times.size() >= kUsualNeeds) {
        text += QStringLiteral("; usually %1").arg(formatSpan(medianMs(times)));
    } else if (!times.empty()) {
        text += (wakes == 1 ? QStringLiteral("; it took %1") : QStringLiteral("; the latest took %1")).arg(formatSpan(times.front()));
    }
    return text;
}

QString RunLog::pathBeside(const QString& storePath) {
    const QFileInfo info(storePath);
    if (info.fileName() == QLatin1String("profiles.json")) return info.dir().filePath(QStringLiteral("runs.json"));
    return info.dir().filePath(info.completeBaseName() + QStringLiteral(".runs.json"));
}

QString RunLog::pathBesideHistory(const QString& historyPath) {
    const QFileInfo info(historyPath);
    if (info.fileName() == QLatin1String("history.json")) return info.dir().filePath(QStringLiteral("runs.json"));
    QString name = info.completeBaseName();
    if (name.endsWith(QLatin1String(".history"))) name.chop(8);
    return info.dir().filePath(name + QStringLiteral(".runs.json"));
}

RunLog::RunLog(QString path) : path_(std::move(path)) {}

QString RunLog::unreadablePath() const {
    const QFileInfo info(path_);
    return info.dir().filePath(info.completeBaseName() + QStringLiteral(".unreadable.json"));
}

RunLog::Content RunLog::read() const {
    Content content;
    QFile file(path_);
    if (!file.exists()) return content;
    content.understood = false;
    if (file.size() > kLargestFile || !file.open(QIODevice::ReadOnly)) return content;
    const QJsonDocument document = QJsonDocument::fromJson(file.readAll());
    if (!document.isObject()) return content;
    const QJsonObject root = document.object();
    // A later version's file is shown as far as it is understood, but kept
    // aside rather than rewritten without what this version does not know.
    content.understood = root.value(QLatin1String("schemaVersion")).toInt(0) == kFileVersion &&
                         root.value(QLatin1String("runs")).isArray();
    for (const QJsonValue& value : root.value(QLatin1String("runs")).toArray()) {
        if (std::optional<RunRecord> run = readRun(value.toObject())) content.runs.push_back(std::move(*run));
    }
    if (content.runs.size() > static_cast<std::size_t>(kMaxRuns)) {
        content.runs.erase(content.runs.begin(), content.runs.end() - kMaxRuns);
    }
    return content;
}

bool RunLog::write(const Content& content, QString* error) const {
    if (!content.understood) {
        QFile::remove(unreadablePath());
        if (!QFile::rename(path_, unreadablePath())) {
            if (error) *error = QStringLiteral("cannot move the unreadable file %1 aside").arg(path_);
            return false;
        }
    }
    QJsonArray list;
    for (const RunRecord& run : content.runs) list.append(writeRun(run));
    QJsonObject root;
    root[QStringLiteral("schemaVersion")] = kFileVersion;
    root[QStringLiteral("runs")] = list;
    QSaveFile file(path_);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        if (error) *error = QStringLiteral("cannot write %1: %2").arg(path_, file.errorString());
        return false;
    }
    file.write(QJsonDocument(root).toJson(QJsonDocument::Indented));
    if (!file.commit()) {
        if (error) *error = QStringLiteral("cannot finish writing %1: %2").arg(path_, file.errorString());
        return false;
    }
    return true;
}

std::vector<RunRecord> RunLog::runs() const {
    std::vector<RunRecord> all = read().runs;
    std::reverse(all.begin(), all.end());
    return all;
}

std::vector<RunRecord> RunLog::runs(const QString& computer) const {
    std::vector<RunRecord> all = runs();
    all.erase(std::remove_if(all.begin(), all.end(), [&](const RunRecord& run) { return !sameComputer(run, computer); }),
              all.end());
    return all;
}

namespace {

// The window and the command-line tool may write at the same moment: each
// change is read, made and written while holding a lock file beside the log.
bool takeLock(QLockFile& lock, const QString& path, QString* error) {
    if (!QDir().mkpath(QFileInfo(path).absolutePath())) {
        if (error) *error = QStringLiteral("cannot create the folder %1").arg(QFileInfo(path).absolutePath());
        return false;
    }
    if (lock.tryLock(kLockWaitMs)) return true;
    if (error) *error = QStringLiteral("cannot write %1: another copy of WakeDeck is using it").arg(path);
    return false;
}

QString lockPath(const QString& path) {
    return path + QStringLiteral(".lock");
}

}  // namespace

bool RunLog::record(const RunRecord& run, QString* error) const {
    if (run.computer.trimmed().isEmpty() || !run.startedAt.isValid()) {
        if (error) *error = QStringLiteral("a run needs a computer and a start time");
        return false;
    }
    QLockFile lock(lockPath(path_));
    if (!takeLock(lock, path_, error)) return false;
    Content content = read();
    const auto same = std::find_if(content.runs.begin(), content.runs.end(), [&](const RunRecord& other) {
        return sameComputer(other, run.computer) && other.startedAt.toMSecsSinceEpoch() == run.startedAt.toMSecsSinceEpoch();
    });
    if (same != content.runs.end()) {
        *same = run;
    } else {
        content.runs.push_back(run);
    }
    if (content.runs.size() > static_cast<std::size_t>(kMaxRuns)) {
        content.runs.erase(content.runs.begin(), content.runs.end() - kMaxRuns);
    }
    return write(content, error);
}

bool RunLog::remove(const QString& computer, QString* error) const {
    if (runs(computer).empty()) return true;  // nothing on record: leave the file as it is
    QLockFile lock(lockPath(path_));
    if (!takeLock(lock, path_, error)) return false;
    Content content = read();
    content.runs.erase(std::remove_if(content.runs.begin(), content.runs.end(),
                                      [&](const RunRecord& run) { return sameComputer(run, computer); }),
                       content.runs.end());
    return write(content, error);
}

bool RunLog::rename(const QString& from, const QString& to, QString* error) const {
    const QString name = to.trimmed();
    if (name.isEmpty() || from.trimmed() == name) return true;
    if (runs(from).empty() && runs(name).empty()) return true;
    QLockFile lock(lockPath(path_));
    if (!takeLock(lock, path_, error)) return false;
    Content content = read();
    std::vector<RunRecord> kept;
    for (RunRecord& run : content.runs) {
        if (sameComputer(run, from)) {
            run.computer = name;
        } else if (sameComputer(run, name)) {
            continue;  // belonged to a computer that the renamed one replaces
        }
        kept.push_back(std::move(run));
    }
    content.runs = std::move(kept);
    return write(content, error);
}

}  // namespace wakedeck
