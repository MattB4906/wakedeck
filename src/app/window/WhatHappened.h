// WhatHappened: after something went wrong, one plain sentence and at most
// three things to try. Made from what the run knows as values, never by reading
// its sentences. Addresses, ports, packets and milliseconds stay in the
// controller's own explanation, which the window keeps under "Show details".
#pragma once

#include <QString>
#include <optional>
#include <vector>

#include "app/RunController.h"
#include "engine/ProbeResult.h"
#include "engine/Profile.h"

namespace wakedeck::app {

// What there is to know beside the RunState.
struct RunFacts {
    QString client;                         // "Moonlight"; empty without a client
    QString service;                        // "Sunshine"; empty for any other service
    std::optional<ProbeStatus> lastCheck;   // how the last check of the run ended
    bool wakes = false;                     // a wake request is configured
    bool byCommand = false;                 // the user's own program sends it
    bool throughTailscale = false;
    bool clientMissing = false;             // not on this Mac: never installed, or moved
    // The PC answered in another way while its service did not.
    bool awakeWithoutService = false;
    QString reason;                         // why a program did not start, as it was reported
};
RunFacts runFacts(const Profile& profile, const std::vector<TimelineEvent>& timeline, bool clientMissing);

// "A sentence.\nWhat to try\n- One thing\n- Another"; empty when nothing went wrong.
QString whatHappened(const RunState& state, const RunFacts& facts);

// No answer at all, as from a computer that sleeps.
bool isSilence(const std::optional<ProbeStatus>& status);

// Whether the client the profile opens is on this Mac at all.
bool isClientMissing(const Profile& profile);

}  // namespace wakedeck::app
