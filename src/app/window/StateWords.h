// StateWords: how the window puts a run and a computer into a glyph and a few
// words. Plain functions, so the wording has one place and can be tested. They
// say only what was observed: a wake request that left is not a computer that
// is awake, and a computer that does not answer may simply be asleep.
#pragma once

#include <QString>
#include <optional>

#include "ComputerListPanel.h"
#include "Look.h"
#include "WhatHappened.h"
#include "app/RunController.h"
#include "engine/Profile.h"

namespace wakedeck::app {

// "Moonlight", or the name of the application the user chose; empty without a client.
QString clientName(const Profile& profile);
// "Sunshine"; empty when only a port is checked.
QString checkedService(const Profile& profile);
// What Connect is going to do for this computer, in one sentence.
QString connectSentence(const Profile& profile);

struct StateLine {
    Glyph glyph = Glyph::Unknown;
    QString text;
};
// The line under the computer's name. `seen`: the last answer, or missing
// answer, of this computer; used when no run is shown.
StateLine stateLine(const RunState& state, const std::optional<CheckBadge>& seen, const RunFacts& facts);
// The line under a computer in the list.
ComputerStatus computerStatus(const QString& computer, const RunState& state, const std::optional<CheckBadge>& seen, bool onLaunch);

}  // namespace wakedeck::app
