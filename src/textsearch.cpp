#include "textsearch.h"

#include "lspclient.h"

namespace TextSearch {

QRegularExpression pattern(const QString &query, const Options &options)
{
    QString source = options.regex ? query : QRegularExpression::escape(query);
    if (options.wholeWord)
        source = QStringLiteral("\\b(?:%1)\\b").arg(source);
    QRegularExpression::PatternOptions flags = QRegularExpression::UseUnicodePropertiesOption;
    if (!options.matchCase)
        flags |= QRegularExpression::CaseInsensitiveOption;
    return QRegularExpression(source, flags);
}

static QString expand(const QString &replacement, const QRegularExpressionMatch &match)
{
    QString out;
    for (qsizetype i = 0; i < replacement.size(); ++i) {
        if (replacement[i] == u'$' && i + 1 < replacement.size()) {
            const QChar next = replacement[i + 1];
            if (next == u'$' || next == u'&' || (next >= u'0' && next <= u'9')) {
                out += next == u'$' ? QStringLiteral("$") : match.captured(next == u'&' ? 0 : next.digitValue());
                ++i;
                continue;
            }
        }
        out += replacement[i];
    }
    return out;
}

QList<Match> find(const QString &text, const QRegularExpression &pattern, const QString &replacement,
                  bool regexReplacement, qsizetype limit)
{
    QList<Match> out;
    if (!pattern.isValid() || pattern.pattern().isEmpty())
        return out;
    int line = 0;
    for (qsizetype start = 0; start <= text.size(); ++line) {
        qsizetype end = text.indexOf(u'\n', start);
        if (end < 0)
            end = text.size();
        const QString lineText = text.sliced(start, end - start);
        for (auto it = pattern.globalMatch(lineText); it.hasNext();) {
            const QRegularExpressionMatch m = it.next();
            if (m.capturedLength() == 0)
                continue;
            out << Match{line, int(m.capturedStart()), int(m.capturedLength()), lineText,
                         regexReplacement ? expand(replacement, m) : replacement};
            if (out.size() == limit)
                return out;
        }
        start = end + 1;
    }
    return out;
}

QJsonArray edits(const QList<Match> &matches)
{
    QJsonArray out;
    for (const Match &m : matches)
        out << QJsonObject{{QStringLiteral("range"),
                            QJsonObject{{QStringLiteral("start"), Lsp::toJson({m.column, m.line})},
                                        {QStringLiteral("end"), Lsp::toJson({m.column + m.length, m.line})}}},
                           {QStringLiteral("newText"), m.replacement}};
    return out;
}

QString replaced(const QString &text, const QList<Match> &matches)
{
    QStringList lines = text.split(u'\n');
    for (auto it = matches.crbegin(); it != matches.crend(); ++it)
        lines[it->line].replace(it->column, it->length, it->replacement);
    return lines.join(u'\n');
}

} // namespace TextSearch
