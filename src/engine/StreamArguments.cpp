#include "StreamArguments.h"

#include <algorithm>
#include <cmath>
#include <iterator>

namespace wakedeck {
namespace {

// Moonlight's own table: how much a picture of this size needs, before the frame rate.
struct PictureNeed {
    int pixels;
    double factor;
};
constexpr PictureNeed kPictureNeeds[] = {{640 * 360, 1.0},    {854 * 480, 2.0},    {1280 * 720, 5.0},
                                         {1920 * 1080, 10.0}, {2560 * 1440, 20.0}, {3840 * 2160, 40.0}};

double pictureFactor(int pixels) {
    if (pixels <= kPictureNeeds[0].pixels) return kPictureNeeds[0].factor;
    for (std::size_t i = 1; i < std::size(kPictureNeeds); ++i) {
        const PictureNeed& low = kPictureNeeds[i - 1];
        const PictureNeed& high = kPictureNeeds[i];
        if (pixels > high.pixels) continue;
        const double part = static_cast<double>(pixels - low.pixels) / (high.pixels - low.pixels);
        return low.factor + part * (high.factor - low.factor);
    }
    return std::prev(std::end(kPictureNeeds))->factor;
}

}  // namespace

int usualBitrateKbps(int width, int height, int fps) {
    // Above 60 fps the need grows more slowly than the frame rate.
    const double frames = fps <= 60 ? fps : std::sqrt(fps / 60.0) * 60.0;
    return static_cast<int>(std::lround(pictureFactor(width * height) * frames / 30.0)) * 1000;
}

int passedBitrateKbps(const StreamQuality& quality) {
    if (quality.bitrateKbps > 0) return quality.bitrateKbps;
    // Only Moonlight knows the missing setting. Its stream parser computes
    // the default from the merged settings when --bitrate is absent.
    if (quality.width == 0 || quality.height == 0 || quality.fps == 0) return 0;
    return std::max(500, usualBitrateKbps(quality.width, quality.height, quality.fps));
}

QString bitrateNote(const StreamQuality& quality) {
    const int passed = passedBitrateKbps(quality);
    if (quality.bitrateKbps > 0 || (quality.width == 0 && quality.fps == 0)) return {};
    if (!passed) return QStringLiteral("Moonlight chooses a bitrate using the final resolution and frame rate.");
    return QStringLiteral("Moonlight does not use its own bitrate setting when a resolution or a frame rate is given. "
                          "With no bitrate here, WakeDeck passes %1 Mbps.")
        .arg(passed / 1000.0);
}

QStringList streamQualityArguments(const StreamQuality& quality) {
    QStringList arguments;
    if (quality.width > 0 && quality.height > 0) {
        arguments << QStringLiteral("--resolution") << QStringLiteral("%1x%2").arg(quality.width).arg(quality.height);
    }
    if (quality.fps > 0) arguments << QStringLiteral("--fps") << QString::number(quality.fps);
    if (const int bitrate = passedBitrateKbps(quality)) arguments << QStringLiteral("--bitrate") << QString::number(bitrate);
    if (quality.hdr == QLatin1String("on")) arguments << QStringLiteral("--hdr");
    if (quality.hdr == QLatin1String("off")) arguments << QStringLiteral("--no-hdr");
    if (quality.codec != QLatin1String("default")) arguments << QStringLiteral("--video-codec") << quality.codec;
    return arguments;
}

QStringList moonlightStreamArguments(const ClientConfig& client, const QString& host) {
    QStringList arguments{QStringLiteral("stream"), host, client.appName};
    if (const StreamQuality* quality = client.selectedQuality()) arguments << streamQualityArguments(*quality);
    return arguments;
}

}  // namespace wakedeck
