// UrlCommand: pure parsing and formatting for the wakedeck:// URL scheme.
// Handles wakedeck://<action>/<profile> and query fallback wakedeck://<action>?profile=<name>.
// connect and open also take app=<name> and quality=<name>, for that one run.
#pragma once

#include <QString>
#include <QUrl>
#include <optional>

namespace wakedeck {

enum class UrlAction {
    Connect,
    Check,
    Wake,
    Open
};

struct UrlCommand {
    UrlAction action = UrlAction::Connect;
    QString profileName;
    QString app = QString();      // empty: the computer's own; not checked here, see PlayChoice.h
    QString quality = QString();  // the same
};

// Parses an action keyword (case-insensitive, trimmed): connect, check, wake, open.
std::optional<UrlAction> parseUrlAction(const QString& text);

// Lowercase canonical name of an action ("connect", "check", "wake", "open").
QString urlActionName(UrlAction action);

// Parses a wakedeck:// URL. Case-insensitive scheme and action.
// Decodes percent-encoded profile names (FullyDecoded) and trims whitespace.
// Rejects other schemes, unknown actions, missing/empty profile names, extra path segments,
// and an app or quality for an action that opens nothing.
std::optional<UrlCommand> parseWakeDeckUrl(const QUrl& url, QString* error = nullptr);

// Builds the link for one action on one computer, the inverse of the parser:
// parseWakeDeckUrl(formatWakeDeckUrl(a, n)) gives {a, n.trimmed()} for every
// non-empty trimmed name. The path form, wakedeck://connect/Living%20Room%20PC,
// when the parser can carry the name that way; otherwise wakedeck://connect?profile=….
// An app and a quality are added as parameters when given.
QUrl formatWakeDeckUrl(UrlAction action, const QString& profileName, const QString& app = QString(),
                       const QString& quality = QString());

}  // namespace wakedeck
