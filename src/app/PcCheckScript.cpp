#include "PcCheckScript.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QStandardPaths>

#include "engine/SafeFile.h"

namespace wakedeck::app {

QString pcCheckScriptName() {
    return QStringLiteral("WakeDeck-PC-Check.ps1");
}

QString pcCheckScriptPath() {
    const QFileInfo file(QCoreApplication::applicationDirPath() + QStringLiteral("/../Resources/Windows/") + pcCheckScriptName());
    return file.isFile() ? file.canonicalFilePath() : QString();
}

bool savePcCheckScript(const QString& target, QString* error, const QString& source) {
    QFile file(source);
    if (source.isEmpty() || !file.open(QIODevice::ReadOnly)) {
        if (error) *error = QStringLiteral("the script is missing from this copy of WakeDeck");
        return false;
    }
    return writeFileAtomically(target, file.readAll(), error);
}

QString askAndSavePcCheckScript(QWidget* parent, QString* error) {
    if (error) error->clear();
    const QDir folder(QStandardPaths::writableLocation(QStandardPaths::DownloadLocation));
    const QString target = QFileDialog::getSaveFileName(parent, QStringLiteral("Save the PC check script"),
                                                        folder.filePath(pcCheckScriptName()), QStringLiteral("PowerShell script (*.ps1)"));
    if (target.isEmpty() || !savePcCheckScript(target, error)) return {};
    return target;
}

}  // namespace wakedeck::app
