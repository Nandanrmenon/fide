#include "testfinder.h"

#include "languages.h"
#include "plugins.h"

#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QMap>
#include <QRegularExpression>

QJsonObject TestFinder::entryFor(const QString &path, const QString &root)
{
    const QString language = Languages::forFile(path)->id;
    const QString relative = QDir(root).relativeFilePath(path);
    for (const QJsonObject &entry : Plugins::entries(QStringLiteral("tests")))
        if (entry[u"languages"].toArray().contains(language)
            && QRegularExpression(entry[u"files"].toString()).match(relative).hasMatch() && Project::matches(entry[u"when"], root))
            return entry;
    return {};
}

QList<TestMark> TestFinder::find(const QJsonObject &entry, const QString &text)
{
    if (entry.isEmpty() || text.size() > 2'000'000)
        return {};
    struct Found { QString name; int indent; bool group; };
    QMap<qsizetype, Found> found; // by position of the line
    for (const bool group : {true, false}) {
        const QString source = entry[group ? u"group" : u"pattern"].toString();
        if (source.isEmpty())
            continue;
        const QRegularExpression pattern(source, QRegularExpression::MultilineOption);
        for (auto it = pattern.globalMatch(text); it.hasNext();) {
            const auto match = it.next();
            const qsizetype start = match.capturedStart(); // the name may be in a line below
            qsizetype first = start;
            while (first < text.size() && text[first].isSpace())
                ++first;
            if (match.capturedStart(u"name") > 0 && !found.contains(start))
                found[start] = {match.captured(u"name"), int(first - start), group};
        }
    }
    QList<TestMark> out;
    QList<Found> around;
    const QString separator = entry[u"separator"].toString(QStringLiteral(" "));
    int line = 0;
    qsizetype counted = 0;
    for (auto it = found.cbegin(); it != found.cend(); ++it) {
        line += int(QStringView(text).sliced(counted, it.key() - counted).count(u'\n'));
        counted = it.key();
        while (!around.isEmpty() && around.last().indent >= it->indent)
            around.removeLast();
        around << *it;
        QStringList names;
        for (const Found &f : std::as_const(around))
            names << f.name;
        out << TestMark{line, it->name, names.join(separator)};
        if (!it->group)
            around.removeLast();
    }
    return out;
}

Variables TestFinder::variables(const TestMark &test, const QString &path, const QString &root)
{
    const QString relative = QDir(root).relativeFilePath(path);
    QString module = relative.left(relative.size() - QFileInfo(path).suffix().size() - 1);
    module.replace(u'/', u'.');
    // Only what is special in every kind of regular expression, so that a name with a space stays as it is.
    static const QRegularExpression special(QStringLiteral("([\\\\^$.|?*+()\\[\\]{}])"));
    return {{QStringLiteral("name"), {test.name}},
            {QStringLiteral("id"), {test.id}},
            {QStringLiteral("pattern"), {QString(test.id).replace(special, QStringLiteral("\\\\1"))}},
            {QStringLiteral("module"), {module}},
            {QStringLiteral("file"), {QDir::toNativeSeparators(path)}},
            {QStringLiteral("dir"), {QDir::toNativeSeparators(QFileInfo(path).path())}}};
}
