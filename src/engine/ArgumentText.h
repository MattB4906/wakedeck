// ArgumentText: a program's argument list as one line of text, the way a person
// types it, and back. Every list survives the trip, also with empty arguments,
// spaces, quotes and backslashes. No shell is involved: nothing is expanded.
#pragma once

#include <QString>
#include <QStringList>
#include <optional>

namespace wakedeck {

// Arguments are separated by spaces. 'single' and "double" quotes keep spaces
// inside one argument, and "" is an empty one. A backslash protects a quote, a
// space or another backslash; before anything else it is an ordinary character,
// so PLAYROOM\guest needs no special care. std::nullopt (with a reason) when a
// quote is left open.
std::optional<QStringList> splitArguments(const QString& text, QString* error);

// The text splitArguments() turns back into exactly this list. An argument is
// put in quotes only when it needs them.
QString joinArguments(const QStringList& arguments);

// For showing text that may come from someone else's file: control, formatting
// and other invisible characters appear as \u{1B}, so that nothing can hide or
// rewrite part of what is on screen.
QString visibleText(const QString& text);

// "/usr/bin/ssh -p 22 \"two words\"": a program and its arguments, for showing.
QString describeCommand(const QString& program, const QStringList& arguments);

}  // namespace wakedeck
