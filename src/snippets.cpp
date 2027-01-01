#include "snippets.h"

#include "settings.h"

#include <QJsonArray>
#include <QJsonObject>
#include <QMap>
#include <QRegularExpression>

#include <climits>
#include <functional>

namespace {

const QString kState = QStringLiteral("snippets");

bool isWord(QChar c)
{
    return c.isLetterOrNumber() || c == u'_' || c == u'$';
}

} // namespace

Snippet Snippet::expand(const QString &source)
{
    Snippet out;
    // By number, with $0 last. A number that is there again would need the same text, so the first one counts.
    QMap<int, QPair<qsizetype, qsizetype>> stops;
    const auto offer = [&](int stop, qsizetype start, qsizetype length) {
        const int rank = stop == 0 ? INT_MAX : stop;
        if (!stops.contains(rank))
            stops.insert(rank, {start, length});
    };

    qsizetype i = 0;
    // Expands until the end, or until the brace that closes a placeholder.
    const std::function<void(bool)> parse = [&](bool nested) {
        while (i < source.size()) {
            const QChar c = source[i];
            if (c == u'\\' && i + 1 < source.size()) {
                out.text += source[i + 1];
                i += 2;
                continue;
            }
            if (nested && c == u'}')
                return;
            static const QRegularExpression stop(QStringLiteral(R"(\$(?:(\d+)|\{(\d+)([:|}])))"));
            const auto m = c == u'$' ? stop.match(source, i, QRegularExpression::NormalMatch,
                                                  QRegularExpression::AnchorAtOffsetMatchOption)
                                     : QRegularExpressionMatch();
            if (!m.hasMatch()) {
                out.text += c;
                ++i;
                continue;
            }
            i = m.capturedEnd();
            const int number = (m.hasCaptured(1) ? m.captured(1) : m.captured(2)).toInt();
            const qsizetype start = out.text.size();
            if (m.captured(3) == u":") {
                parse(true);
                ++i; // the closing brace
            } else if (m.captured(3) == u"|") { // ${1|one,two|}: use the first choice
                const qsizetype end = source.indexOf(QStringLiteral("|}"), i);
                const QString choices = source.mid(i, end < 0 ? -1 : end - i);
                out.text += choices.section(u',', 0, 0);
                i = end < 0 ? source.size() : end + 2;
            }
            offer(number, start, out.text.size() - start);
        }
    };
    parse(false);
    if (!stops.isEmpty() && !stops.contains(INT_MAX))
        offer(0, out.text.size(), 0); // as if $0 were there
    out.stops = stops.values();
    if (!out.stops.isEmpty()) {
        out.start = out.stops.first().first;
        out.length = out.stops.first().second;
    }
    return out;
}

namespace Snippets {

QList<Entry> all()
{
    QList<Entry> out;
    const QJsonArray entries = Settings::pluginState()[kState].toArray();
    for (const QJsonValue &entry : entries)
        out << Entry{entry[u"word"].toString(), entry[u"language"].toString(), entry[u"text"].toString()};
    return out;
}

void save(const QList<Entry> &entries)
{
    QJsonArray out;
    for (const Entry &entry : entries)
        out << QJsonObject{{QStringLiteral("word"), entry.word}, {QStringLiteral("language"), entry.language},
                           {QStringLiteral("text"), entry.text}};
    Settings::setPluginState(kState, out);
}

QList<Entry> forLanguage(const QString &language)
{
    QList<Entry> out;
    const QList<Entry> entries = all();
    for (const bool own : {true, false})
        for (const Entry &entry : entries) {
            if (entry.word.isEmpty() || entry.text.isEmpty() || entry.language != (own ? language : QString()))
                continue;
            if (std::none_of(out.cbegin(), out.cend(), [&](const Entry &other) { return other.word == entry.word; }))
                out << entry;
        }
    return out;
}

Entry before(const QString &text, const QString &language)
{
    Entry best;
    const QList<Entry> entries = forLanguage(language);
    for (const Entry &entry : entries) {
        const qsizetype start = text.size() - entry.word.size();
        if (entry.word.size() <= best.word.size() || !text.endsWith(entry.word))
            continue;
        if (start > 0 && isWord(text[start - 1]) && isWord(entry.word[0]))
            continue; // the end of another word
        best = entry;
    }
    return best;
}

QString indented(const QString &text, const QString &indentation, const QString &step)
{
    QString out = text;
    out.replace(u'\t', step);
    out.replace(u'\n', u'\n' + indentation);
    return out;
}

} // namespace Snippets
