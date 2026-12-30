#include "MultiRouteWaker.h"

#include <QStringList>
#include <QTimer>
#include <algorithm>

#include "CommandWaker.h"

namespace wakedeck {

MultiRouteWaker::MultiRouteWaker(Waker* primary, Waker* backup, QObject* parent)
    : MultiRouteWaker(primary, QStringLiteral("main route"), backup, QStringLiteral("backup route"), parent) {}

MultiRouteWaker::MultiRouteWaker(Waker* primary, const QString& primaryName, Waker* backup, const QString& backupName,
                                 QObject* parent)
    : Waker(parent) {
    add(primary, primaryName);
    add(backup, backupName);
}

void MultiRouteWaker::add(Waker* waker, const QString& name) {
    if (!waker) return;
    waker->setParent(this);
    const std::size_t index = wakers_.size();
    wakers_.push_back(waker);
    results_.push_back(WakeRouteResult{name, false, false, QString(), WakeResult()});
    connect(waker, &Waker::finished, this,
            [this, index](bool ok, const QString& summary) { onRouteFinished(index, ok, summary); });
}

void MultiRouteWaker::start() {
    if (started_) return;
    started_ = true;
    for (Waker* waker : wakers_) waker->start();
    finishIfAllEnded();  // only true here when there is no route at all
}

void MultiRouteWaker::onRouteFinished(std::size_t index, bool ok, const QString& summary) {
    WakeRouteResult& result = results_[index];
    if (result.finished) return;
    result.finished = true;
    result.ok = ok;
    result.summary = summary;
    if (const auto& counts = wakers_[index]->result()) {
        result.counts = *counts;
    } else {  // it said only whether it worked: that counts as one packet
        result.counts.sent = ok ? 1 : 0;
        result.counts.total = 1;
        if (!ok) result.counts.errors << summary;
    }
    finishIfAllEnded();
    if (ok && !finishing_) announceWhenSlow();
}

void MultiRouteWaker::announceWhenSlow() {
    if (waitingForOther_) return;
    waitingForOther_ = true;
    QTimer::singleShot(patienceMs_, this, [this] {
        if (!finishing_) announce(combined());
    });
}

WakeResult MultiRouteWaker::combined() const {
    WakeResult all;
    QStringList parts;
    for (const WakeRouteResult& result : results_) {
        all.sent += result.counts.sent;
        all.total += result.counts.total;
        all.commands += result.counts.commands;
        all.commandsTotal += result.counts.commandsTotal;
        all.commandRan = all.commandRan || result.counts.commandRan;
        all.errors += result.counts.errors;
        parts << (result.finished ? QStringLiteral("%1%2: %3").arg(result.name, result.ok ? QString() : QStringLiteral(" failed"), result.summary)
                                  : QStringLiteral("%1: still at work").arg(result.name));
    }
    all.onlyBackupPending = results_.size() == 2 && results_[0].finished && !results_[1].finished;
    all.summary = results_.size() == 1 ? results_.front().summary : parts.join(QStringLiteral("; "));
    if (results_.empty()) all.summary = QStringLiteral("no way to wake this computer is set");
    return all;
}

void MultiRouteWaker::finishIfAllEnded() {
    const auto ended = [](const WakeRouteResult& result) { return result.finished; };
    if (finishing_ || !std::all_of(results_.begin(), results_.end(), ended)) return;
    finishing_ = true;
    // Queued, so that the signal never comes from inside start().
    QTimer::singleShot(0, this, [this] { conclude(combined()); });
}

namespace {

Waker* makeRoute(const WakeConfig& config) {
    if (config.method != WakeMethod::Command) return new QtWaker(config);
    WakeCommand command;
    command.program = config.program;
    command.arguments = config.arguments;
    command.timeoutMs = config.timeoutSeconds * 1000;
    return new CommandWaker(command);
}

}  // namespace

Waker* makeWaker(const WakeConfig& config, QObject* parent) {
    Waker* main = makeRoute(config);
    if (const auto backup = config.backupConfig()) return new MultiRouteWaker(main, makeRoute(*backup), parent);
    main->setParent(parent);
    return main;
}

}  // namespace wakedeck
