#include "editorconfig.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QRegularExpression>

namespace {

// Up to the matching closing brace, or -1.
qsizetype closingBrace(const QString &pattern, qsizetype open)
{
    int depth = 0;
    for (qsizetype i = open; i < pattern.size(); ++i) {
        if (pattern[i] == u'\\')
            ++i;
        else if (pattern[i] == u'{')
            ++depth;
        else if (pattern[i] == u'}' && --depth == 0)
            return i;
    }
    return -1;
}

QString toRegularExpression(const QString &pattern)
{
    QString out;
    for (qsizetype i = 0; i < pattern.size(); ++i) {
        const QChar c = pattern[i];
        if (c == u'\\' && i + 1 < pattern.size()) {
            out += QRegularExpression::escape(QString(pattern[++i]));
        } else if (c == u'*') {
            if (pattern.sliced(i).startsWith(u"**/")) { // also no folder at all
                out += QStringLiteral("(?:.*/)?");
                i += 2;
            } else if (pattern.sliced(i).startsWith(u"**")) {
                out += QStringLiteral(".*");
                ++i;
            } else {
                out += QStringLiteral("[^/]*");
            }
        } else if (c == u'?') {
            out += QStringLiteral("[^/]");
        } else if (const qsizetype end = c == u'[' ? pattern.indexOf(u']', i + 2) : -1; end > 0) {
            QString set = pattern.sliced(i + 1, end - i - 1);
            const bool negated = set.startsWith(u'!');
            if (negated)
                set.remove(0, 1);
            set.replace(u'\\', QStringLiteral("\\\\")).replace(u'[', QStringLiteral("\\["));
            if (set.startsWith(u'^'))
                set.prepend(u'\\');
            out += (negated ? QStringLiteral("[^/") : QStringLiteral("[")) + set + u']';
            i = end;
        } else if (const qsizetype close = c == u'{' ? closingBrace(pattern, i) : -1; close > 0) {
            const QString inside = pattern.sliced(i + 1, close - i - 1);
            static const QRegularExpression range(QStringLiteral("^([+-]?\\d+)\\.\\.([+-]?\\d+)$"));
            QStringList options;
            qsizetype start = 0;
            int depth = 0;
            for (qsizetype k = 0; k <= inside.size(); ++k) {
                if (k == inside.size() || (inside[k] == u',' && depth == 0)) {
                    options << inside.sliced(start, k - start);
                    start = k + 1;
                } else if (inside[k] == u'{') {
                    ++depth;
                } else if (inside[k] == u'}') {
                    --depth;
                }
            }
            if (const auto numbers = range.match(inside); numbers.hasMatch()) {
                const int a = numbers.captured(1).toInt(), b = numbers.captured(2).toInt();
                options.clear();
                for (int n = qMin(a, b); n <= qMax(a, b) && options.size() < 1000; ++n)
                    options << QString::number(n);
                out += QStringLiteral("(?:%1)").arg(options.join(u'|'));
            } else if (options.size() == 1) { // one word in braces means just that
                out += QStringLiteral("\\{%1\\}").arg(toRegularExpression(inside));
            } else {
                for (QString &option : options)
                    option = toRegularExpression(option);
                out += QStringLiteral("(?:%1)").arg(options.join(u'|'));
            }
            i = close;
        } else {
            out += QRegularExpression::escape(QString(c));
        }
    }
    return out;
}

} // namespace

bool EditorConfig::matches(const QString &pattern, const QString &path)
{
    QString expression = toRegularExpression(pattern.startsWith(u'/') ? pattern.sliced(1) : pattern);
    if (!pattern.contains(u'/')) // in any folder
        expression.prepend(QStringLiteral("(?:.*/)?"));
    return QRegularExpression(QRegularExpression::anchoredPattern(expression)).match(path).hasMatch();
}

EditorConfig::Rules EditorConfig::rulesFor(const QString &path)
{
    Rules out;
    QList<Rules> found; // the nearest first
    QDir dir = QFileInfo(path).absoluteDir();
    for (bool root = false; !root;) {
        QFile file(dir.filePath(QStringLiteral(".editorconfig")));
        if (file.open(QIODevice::ReadOnly)) {
            const QString relative = dir.relativeFilePath(QFileInfo(path).absoluteFilePath());
            Rules rules;
            bool inSection = false, applies = false;
            const QStringList lines = QString::fromUtf8(file.read(1'000'000)).split(u'\n');
            for (const QString &raw : lines) {
                const QString line = raw.trimmed();
                if (line.isEmpty() || line.startsWith(u'#') || line.startsWith(u';'))
                    continue;
                if (line.startsWith(u'[') && line.endsWith(u']')) {
                    inSection = true;
                    applies = matches(line.sliced(1, line.size() - 2), relative);
                    continue;
                }
                const qsizetype equals = line.indexOf(u'=');
                if (equals <= 0)
                    continue;
                const QString key = line.first(equals).trimmed().toLower();
                const QString value = line.sliced(equals + 1).trimmed().toLower();
                if (!inSection)
                    root = root || (key == u"root" && value == u"true");
                else if (applies)
                    rules[key] = value;
            }
            found << rules;
        }
        if (!dir.cdUp())
            break;
    }
    for (auto it = found.crbegin(); it != found.crend(); ++it)
        out.insert(*it);
    out.removeIf([](const Rules::iterator &it) { return it.value() == u"unset"; });
    return out;
}

Settings::Editor EditorConfig::applied(Settings::Editor settings, const Rules &rules)
{
    const QString style = rules.value(QStringLiteral("indent_style"));
    if (style == u"tab" || style == u"space")
        settings.insertSpaces = style == u"space";
    const int tab = rules.value(QStringLiteral("tab_width")).toInt(), indent = rules.value(QStringLiteral("indent_size")).toInt();
    // Fide has one width for both.
    const int width = settings.insertSpaces ? (indent ? indent : tab) : (tab ? tab : indent);
    if (width > 0 && width <= 32)
        settings.tabWidth = width;
    return settings;
}
