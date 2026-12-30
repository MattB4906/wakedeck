#include "WhatHappened.h"

#include <QFileInfo>
#include <QStringList>
#include <algorithm>

#include "StateWords.h"
#include "engine/AppLocator.h"
#include "engine/ClientLauncher.h"
#include "engine/Explain.h"

namespace wakedeck::app {
namespace {

QString withAdvice(const QString& sentence, const QStringList& advice) {
    if (advice.isEmpty()) return sentence;
    return sentence + QStringLiteral("\nWhat to try\n- ") + advice.join(QStringLiteral("\n- "));
}

// A reason that was reported in the middle of a sentence, on its own.
QString asSentence(QString text) {
    text = text.section(QLatin1Char('\n'), 0, 0).trimmed();
    if (text.isEmpty()) return {};
    text[0] = text[0].toUpper();
    if (!text.endsWith(QLatin1Char('.'))) text += QLatin1Char('.');
    return QLatin1Char(' ') + text;
}

QString noAnswer(const QString& pc, const RunFacts& facts) {
    const QString service = facts.service.isEmpty() ? QStringLiteral("the service WakeDeck checks") : facts.service;
    const QString startService = QStringLiteral("On the PC, check that %1 is running, or restart it.").arg(service);
    if (facts.awakeWithoutService) {
        return withAdvice(QStringLiteral("%1 is awake, but %2 is not answering.").arg(pc, service),
                          {QStringLiteral("Wait a minute, then try again: it can start a while after the PC."), startService});
    }
    if (facts.lastCheck == ProbeStatus::Refused) {
        return withAdvice(QStringLiteral("Something answered at the address of %1, but %2 is not running there.").arg(pc, service),
                          {QStringLiteral("Wait a minute, then try again: it can start a while after the PC."), startService});
    }
    if (facts.lastCheck == ProbeStatus::NotReady) {
        return withAdvice(QStringLiteral("Something answered at the address of %1, but not as WakeDeck expects.").arg(pc),
                          {startService, QStringLiteral("Choose Edit Computer and check the address and the port.")});
    }
    if (facts.lastCheck == ProbeStatus::ResolveFailed) {
        return withAdvice(QStringLiteral("WakeDeck could not find the address of %1.").arg(pc),
                          {QStringLiteral("Check that this Mac is online."),
                           QStringLiteral("Choose Edit Computer and check the spelling of the address.")});
    }
    if (facts.lastCheck && !isSilence(facts.lastCheck)) {
        return withAdvice(QStringLiteral("WakeDeck could not check %1.").arg(pc),
                          {QStringLiteral("Check that this Mac is online, then try again."),
                           QStringLiteral("Show details says what went wrong.")});
    }

    const QString running = facts.throughTailscale ? QStringLiteral("%1 and Tailscale are").arg(facts.service.isEmpty() ? QStringLiteral("its service") : service)
                                                   : QStringLiteral("%1 is").arg(service);
    const QString ifOn = QStringLiteral("If it is on, check that %1 running on it.").arg(running);
    if (!facts.wakes) {
        return withAdvice(QStringLiteral("%1 did not answer. It is probably asleep or switched off, and WakeDeck is not set up to wake it.").arg(pc),
                          {QStringLiteral("Turn it on, then try again."), ifOn,
                           QStringLiteral("To wake it from here, choose Edit Computer and set up waking.")});
    }
    return withAdvice(QStringLiteral("%1 did not answer. It is probably still asleep.").arg(pc),
                      {QStringLiteral("Check that it has power, then try again."), ifOn,
                       facts.byCommand ? QStringLiteral("If it never wakes, check that your wake command works.")
                                       : QStringLiteral("If it never wakes, see Help ▸ How Waking Works.")});
}

QString notOpened(const RunState& state, const RunFacts& facts) {
    const QString client = facts.client.isEmpty() ? QStringLiteral("the app") : facts.client;
    const QString ready = state.kind == RunKind::Connect ? QStringLiteral("%1 is ready, but ").arg(state.computer) : QString();
    if (facts.clientMissing) {
        QString what = QStringLiteral("%1%2 is not installed or was moved.").arg(ready, client);
        what[0] = what[0].toUpper();
        return what;  // the buttons below it are what can be done
    }
    QString what = QStringLiteral("%1%2 could not be opened.%3").arg(ready, client, asSentence(facts.reason));
    what[0] = what[0].toUpper();
    return what;
}

}  // namespace

bool isSilence(const std::optional<ProbeStatus>& status) {
    return status == ProbeStatus::TimedOut || status == ProbeStatus::Unreachable;
}

RunFacts runFacts(const Profile& profile, const std::vector<TimelineEvent>& timeline, bool clientMissing) {
    RunFacts facts;
    facts.client = clientName(profile);
    facts.service = checkedService(profile);
    facts.wakes = profile.wake.has_value();
    facts.byCommand = profile.wake && profile.wake->usesCommand();
    facts.throughTailscale = looksLikeTailscale(profile.check.host);
    facts.clientMissing = clientMissing;
    for (const TimelineEvent& event : timeline) {
        if (event.checkStatus) facts.lastCheck = event.checkStatus;
        if (event.type == EventType::LaunchFailed) facts.reason = event.detail;
        if (event.type == EventType::WakeFailed) facts.reason = event.wakeSummary;
    }
    return facts;
}

QString whatHappened(const RunState& state, const RunFacts& facts) {
    if (state.explanation.isEmpty()) return {};
    if (state.afterPlay) return state.explanation;
    if (state.kind == RunKind::Open && !state.steps.empty()) return notOpened(state, facts);
    if (!state.outcome) return state.explanation;
    switch (*state.outcome) {
    case Outcome::TimedOut:
        if (state.tailscaleStopped)
            return QStringLiteral("Tailscale disconnected on this Mac. Reconnect it, then try again.");
        return noAnswer(state.computer, facts);
    case Outcome::WakeFailed:
        if (facts.byCommand) {
            return withAdvice(QStringLiteral("WakeDeck could not send a wake request to %1.%2").arg(state.computer, asSentence(facts.reason)),
                              {QStringLiteral("Choose Edit Computer and check the command.")});
        }
        return withAdvice(QStringLiteral("The wake request for %1 could not leave this Mac.").arg(state.computer),
                          {QStringLiteral("Check that this Mac is connected to a network, then try again."),
                           QStringLiteral("Choose Edit Computer and check how it is woken.")});
    case Outcome::LaunchFailed: return notOpened(state, facts);
    case Outcome::TailscaleOff:
        return QStringLiteral("Tailscale is off on this Mac, so WakeDeck cannot reach %1. Turn it on, then try again.").arg(state.computer);
    default: break;
    }
    return state.explanation;
}

bool isClientMissing(const Profile& profile) {
    if (profile.client.preset == ClientConfig::Preset::None) return false;
    const LaunchResolution resolution = resolveLaunch(profile.client, profile.check.host);
    if (resolution.plan) return false;
    if (std::any_of(resolution.searched.begin(), resolution.searched.end(), [](const QString& place) { return QFileInfo::exists(place); })) return false;
    // Found by the system, but not usable: that is not missing.
    return profile.client.preset != ClientConfig::Preset::Moonlight ||
           !platform::applicationPathForBundleId(QLatin1String(kMoonlightBundleId));
}

}  // namespace wakedeck::app
