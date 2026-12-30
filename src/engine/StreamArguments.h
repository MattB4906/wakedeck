// StreamArguments: the options `moonlight stream` gets for a chosen quality.
// Moonlight uses its own saved setting for everything that is left out.
#pragma once

#include <QString>
#include <QStringList>

#include "Profile.h"

namespace wakedeck {

// The bitrate Moonlight itself would pick for this picture, in kbps.
int usualBitrateKbps(int width, int height, int fps);

// The bitrate WakeDeck passes for a quality; 0 when it passes none. Moonlight
// computes one from its merged settings when just the resolution or frame
// rate changes. With both specified we know the usual bitrate ourselves.
int passedBitrateKbps(const StreamQuality& quality);

// For the editor, when an automatic bitrate is used:
// "Moonlight does not use its own bitrate setting ... WakeDeck passes 20 Mbps."
// Otherwise empty.
QString bitrateNote(const StreamQuality& quality);

// "--resolution", "1920x1080", "--fps", "60", ...
QStringList streamQualityArguments(const StreamQuality& quality);

// "stream", host, app and the options of the picked quality.
QStringList moonlightStreamArguments(const ClientConfig& client, const QString& host);

}  // namespace wakedeck
