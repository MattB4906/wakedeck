#include "ArgumentText.h"

namespace wakedeck {
namespace {

bool isSeparator(QChar c) {
    return c == QLatin1Char(' ') || c == QLatin1Char('\t') || c == QLatin1Char('\n') || c == QLatin1Char('\r');
}

bool isQuote(QChar c) {
    return c == QLatin1Char('"') || c == QLatin1Char('\'');
}

QString quoted(const QString& argument) {
    QString out = QStringLiteral("\"");
    for (const QChar c : argument) {
        if (c == QLatin1Char('"') || c == QLatin1Char('\\')) out += QLatin1Char('\\');
        out += c;
    }
    return out + QLatin1Char('"');
}

bool readsAsItself(const QString& argument) {
    // At the end of an argument a backslash would protect the space that follows.
    if (argument.endsWith(QLatin1Char('\\'))) return false;
    const auto split = splitArguments(argument, nullptr);
    return split && *split == QStringList{argument};
}

bool isInvisible(char32_t c) {
    switch (QChar::category(c)) {
    case QChar::Other_Control:
    case QChar::Other_Format:
    case QChar::Other_Surrogate:
    case QChar::Other_PrivateUse:
    case QChar::Other_NotAssigned:
    case QChar::Separator_Line:
    case QChar::Separator_Paragraph: return true;
    case QChar::Separator_Space: return c != U' ';
    default: return false;
    }
}

}  // namespace

std::optional<QStringList> splitArguments(const QString& text, QString* error) {
    QStringList arguments;
    QString current;
    bool inArgument = false;
    QChar openQuote;  // null: outside quotes
    for (qsizetype i = 0; i < text.size(); ++i) {
        const QChar c = text.at(i);
        if (openQuote == QLatin1Char('\'')) {  // everything up to the closing quote is literal
            if (c == openQuote) {
                openQuote = QChar();
            } else {
                current += c;
            }
            continue;
        }
        if (c == QLatin1Char('\\') && i + 1 < text.size()) {
            const QChar next = text.at(i + 1);
            const bool protects = next == QLatin1Char('\\') || next == QLatin1Char('"') ||
                                  (openQuote.isNull() && (isQuote(next) || isSeparator(next)));
            if (protects) {
                current += next;
                inArgument = true;
                ++i;
                continue;
            }
        }
        if (!openQuote.isNull()) {
            if (c == openQuote) {
                openQuote = QChar();
            } else {
                current += c;
            }
        } else if (isQuote(c)) {
            openQuote = c;
            inArgument = true;  // also when nothing is inside: "" is an empty argument
        } else if (isSeparator(c)) {
            if (inArgument) arguments << current;
            current.clear();
            inArgument = false;
        } else {
            current += c;
            inArgument = true;
        }
    }
    if (!openQuote.isNull()) {
        if (error) *error = QStringLiteral("an opening quote (%1) has no closing one").arg(openQuote);
        return std::nullopt;
    }
    if (inArgument) arguments << current;
    return arguments;
}

QString joinArguments(const QStringList& arguments) {
    QStringList parts;
    for (const QString& argument : arguments) parts << (readsAsItself(argument) ? argument : quoted(argument));
    return parts.join(QLatin1Char(' '));
}

QString visibleText(const QString& text) {
    QString out;
    for (const char32_t c : text.toUcs4()) {
        if (isInvisible(c)) {
            out += QStringLiteral("\\u{%1}").arg(QString::number(static_cast<uint>(c), 16).toUpper());
        } else {
            out += QString::fromUcs4(&c, 1);
        }
    }
    return out;
}

QString describeCommand(const QString& program, const QStringList& arguments) {
    return visibleText(joinArguments(QStringList{program} + arguments));
}

}  // namespace wakedeck
