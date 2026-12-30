// ProgramUse: one program that a saved computer makes WakeDeck run on this Mac.
#pragma once

#include <QString>
#include <QStringList>

namespace wakedeck {

struct ProgramUse {
    enum class Role { Client, Wake, BackupWake };
    Role role = Role::Client;
    QString program;
    QStringList arguments;  // as saved, so with "{host}" not yet replaced
};

// "opens the client: /usr/bin/open rdp://{host}", safe to show whatever is in it.
QString describe(const ProgramUse& use);

// What is about to start: a whole run, the wake request alone, or the client alone.
enum class ProgramNeed { Connect, Wake, Open };

}  // namespace wakedeck
