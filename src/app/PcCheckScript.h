// PcCheckScript: the script inside the app that tells, on the gaming PC itself,
// whether Windows is set up for waking and streaming. WakeDeck only saves a
// copy of it for the user to take to the PC; it never runs it.
#pragma once

#include <QString>

class QWidget;

namespace wakedeck::app {

QString pcCheckScriptName();  // "WakeDeck-PC-Check.ps1"
// Where the app carries it; empty when this is not the app (a test, for example).
QString pcCheckScriptPath();

// Writes an exact copy and replaces a file that is there. False with a reason.
bool savePcCheckScript(const QString& target, QString* error, const QString& source = pcCheckScriptPath());

// Asks where to save it, Downloads first, and saves it. Returns where it is;
// empty when the user cancelled, or with a reason in `error` when it failed.
QString askAndSavePcCheckScript(QWidget* parent, QString* error);

}  // namespace wakedeck::app
