#include "PlayFlags.h"

#include "SessionFlags.h"

namespace wakedeck::cli {

const char* const kPlayUsage =
    "With --profile, --app and --quality choose what to stream this one time; the saved profile does\n"
    "not change. The app must be the profile's own or one Moonlight has saved for that PC, the quality\n"
    "one of the profile's.\n";

bool playChoiceFromFlags(const Flags& flags, PlayChoice& choice, std::string& error) {
    choice.app = QString::fromStdString(flags.valueOr("--app", "")).trimmed();
    if (flags.has("--app") && choice.app.isEmpty()) {
        error = "--app needs a name";
        return false;
    }
    if (flags.has("--quality")) {
        choice.quality = QString::fromStdString(flags.valueOr("--quality", "")).trimmed();
        if (choice.quality->isEmpty()) {
            error = "--quality needs a name";
            return false;
        }
    }
    return true;
}

bool hasClientFlagsBesidesPlay(const Flags& flags) {
    Flags others = flags;
    others.values.erase("--app");
    others.values.erase("--quality");
    return hasClientFlags(others);
}

bool applyPlayFlags(const Flags& flags, Profile& profile, std::string& error) {
    PlayChoice choice;
    if (!playChoiceFromFlags(flags, choice, error)) return false;
    const PlayChoiceResult result = applyPlayChoice(profile, choice, [] { return readMoonlightFile(); });
    if (!result.profile) {
        error = result.error.toStdString();
        return false;
    }
    profile = *result.profile;
    return true;
}

}  // namespace wakedeck::cli
