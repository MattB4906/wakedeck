// SshHelp: what WakeDeck offers when the PC is awake and Sunshine is not
// answering: the address that opens an SSH connection in Terminal, and the
// command to type there. WakeDeck never runs a command on the PC itself, and
// never puts one into the address.
#pragma once

#include <QString>
#include <QUrl>
#include <optional>

namespace wakedeck {

// Empty when the text can be used, otherwise the reason. Strict on purpose: the
// address is handed to another program, so nothing that a shell or ssh could
// read as an option or a second command gets through.
QString sshUserError(const QString& user);  // "player", or "OFFICE\\player" for a Windows domain
QString sshHostError(const QString& host);  // a name or an IP address, without a port

// "ssh://player@pc.example.net"; empty when the user or the host cannot be used.
std::optional<QUrl> sshUrl(const QString& user, const QString& host);

// Restarts Sunshine's Windows service. Works at both prompts an SSH connection
// to Windows can open, cmd and PowerShell; the user must be an administrator.
QString restartSunshineCommand();

}  // namespace wakedeck
