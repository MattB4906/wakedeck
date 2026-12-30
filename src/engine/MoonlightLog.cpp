#include "MoonlightLog.h"

#include <QDir>
#include <QFileInfo>
#include <QRegularExpression>
#include <cstdlib>
#include <unistd.h>

namespace wakedeck {

QString findMoonlightLog(const QDateTime& openedAt, const QString& folder) {
    constexpr qint64 kNearSeconds = 15;  // between Moonlight's own start and WakeDeck hearing of it
    static const QRegularExpression name(QStringLiteral("^Moonlight-(\\d{1,12})\\.log$"));
    if (!openedAt.isValid()) return {};
    QString best;
    qint64 bestDistance = kNearSeconds + 1;
    const QFileInfoList files = QDir(folder).entryInfoList({QStringLiteral("Moonlight-*.log")}, QDir::Files | QDir::NoSymLinks);
    for (const QFileInfo& file : files) {
        const QRegularExpressionMatch match = name.match(file.fileName());
        if (!match.hasMatch() || file.ownerId() != ::getuid()) continue;
        const qint64 distance = std::llabs(match.captured(1).toLongLong() - openedAt.toSecsSinceEpoch());
        if (distance >= bestDistance) continue;
        best = file.absoluteFilePath();
        bestDistance = distance;
    }
    return best;
}

}  // namespace wakedeck
