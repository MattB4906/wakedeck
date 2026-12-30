// PlayFlags: --app and --quality beside --profile, for one run only. Used by
// `connect`, `launch` and `profile link`.
#pragma once

#include <string>

#include "Flags.h"
#include "engine/PlayChoice.h"

namespace wakedeck::cli {

// --app and --quality as a choice; false (with a reason) when one is empty.
bool playChoiceFromFlags(const Flags& flags, PlayChoice& choice, std::string& error);

// True when a client flag other than --app and --quality is present.
bool hasClientFlagsBesidesPlay(const Flags& flags);

// Fills the choice into the profile. False, with what can be chosen, when the
// app or the quality is not known for it.
bool applyPlayFlags(const Flags& flags, Profile& profile, std::string& error);

// The lines about both for a usage text.
extern const char* const kPlayUsage;

}  // namespace wakedeck::cli
