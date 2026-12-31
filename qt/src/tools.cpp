#include "tools.h"

#include "plugins.h"
#include "settings.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QStandardPaths>
#include <QVersionNumber>

namespace {

QStringList strings(const QJsonValue &value)
{
    return QVariant(value.toArray().toVariantList()).toStringList();
}

QString executable(const QString &path)
{
    const QFileInfo info(path);
    return !path.isEmpty() && info.isFile() && info.isExecutable() ? path : QString();
}

QString searchIn(const QString &program, const QStringList &folders)
{
    // With an empty list Qt would search PATH.
    return folders.isEmpty() ? QString() : QStandardPaths::findExecutable(program, folders);
}

// Replaces ~ and a folder named *, which stands for the newest version.
QStringList expandFolders(const QStringList &patterns)
{
    QStringList out;
    for (QString pattern : patterns) {
        if (pattern.startsWith(u"~/"))
            pattern.replace(0, 1, QDir::homePath());
        if (QDir::isRelativePath(pattern))
            continue; // also a Windows path on another system
        const qsizetype star = pattern.indexOf(u"/*/");
        if (star >= 0) {
            QStringList versions = QDir(pattern.left(star)).entryList(QDir::Dirs | QDir::NoDotAndDotDot);
            if (versions.isEmpty())
                continue;
            const auto number = [](const QString &name) {
                return QVersionNumber::fromString(name.startsWith(u'v') ? name.mid(1) : name);
            };
            const auto newest = std::max_element(versions.begin(), versions.end(), [&](const QString &a, const QString &b) {
                return number(a) < number(b);
            });
            pattern = pattern.left(star + 1) + *newest + pattern.mid(star + 2);
        }
        out << pattern;
    }
    return out;
}

QStringList extraFolders()
{
    QStringList folders = {QStringLiteral("~/.local/bin")};
#ifdef Q_OS_MACOS
    folders << QStringLiteral("/opt/homebrew/bin") << QStringLiteral("/usr/local/bin");
#endif
    for (const Plugin &plugin : Plugins::installed())
        folders << strings(plugin.data[u"paths"]);
    return expandFolders(folders);
}

QList<QJsonObject> definitions(const QString &program)
{
    QList<QJsonObject> out = Plugins::entries(QStringLiteral("tools"));
    out.removeIf([&](const QJsonObject &tool) { return tool[u"name"].toString() != program; });
    return out;
}

const QString kTools = QStringLiteral("tools");

} // namespace

namespace Tools {

QString configuredPath(const QString &program)
{
    if (const QString own = Settings::pluginState()[kTools][program].toString(); !own.isEmpty())
        return own;
    // The GTK version keeps its choice in a file, called flutter-sdk for Flutter.
    QFile file(Settings::dir() + u'/' + program + QStringLiteral("-sdk"));
    return file.open(QIODevice::ReadOnly) ? QString::fromUtf8(file.readAll()).trimmed() : QString();
}

bool setConfiguredPath(const QString &program, const QString &path)
{
    QJsonObject paths = Settings::pluginState()[kTools].toObject();
    if (path.isEmpty()) {
        paths.remove(program);
    } else {
        const QString clean = QDir::cleanPath(QDir::fromNativeSeparators(path));
        const QString found = QFileInfo(clean).isDir() ? searchIn(program, {clean + QStringLiteral("/bin"), clean})
                                                       : executable(clean);
        if (found.isEmpty())
            return false;
        paths[program] = found;
    }
    Settings::setPluginState(kTools, paths);
    return true;
}

QStringList names()
{
    QStringList out;
    for (const QJsonObject &tool : Plugins::entries(kTools))
        if (const QString name = tool[u"name"].toString(); !name.isEmpty() && !out.contains(name))
            out << name;
    out.sort();
    return out;
}

QString find(const QString &program, const QString &folder)
{
    if (program.isEmpty())
        return {};
    if (program.contains(u'/') || program.contains(u'\\')) {
        const QFileInfo info(QDir(folder.isEmpty() ? QDir::currentPath() : folder), program);
        return info.isFile() && info.isExecutable() ? info.absoluteFilePath() : QString();
    }

    const QList<QJsonObject> tools = definitions(program);
    if (!tools.isEmpty())
        if (const QString path = executable(configuredPath(program)); !path.isEmpty())
            return path;
    QStringList names = {program};
    QStringList folders;
    for (const QJsonObject &tool : tools) {
        const QStringList places = strings(tool[u"folders"]);
        if (const QString outer = tool[u"inside"].toString(); !outer.isEmpty() && outer != program) {
            // Part of another tool. Links such as /usr/bin/flutter -> /opt/flutter/bin/flutter are followed.
            const QString path = find(outer);
            const QDir home = QFileInfo(QFileInfo(path).canonicalFilePath()).dir();
            for (const QString &place : places)
                if (const QString found = path.isEmpty() ? QString() : searchIn(program, {home.filePath(place)});
                    !found.isEmpty())
                    return found;
            continue;
        }
        if (!folder.isEmpty()) // the project's own copy, such as a Python virtual environment
            for (const QString &place : strings(tool[u"projectFolders"]))
                if (const QString found = searchIn(program, {QDir(folder).filePath(place)}); !found.isEmpty())
                    return found;
        names << strings(tool[u"aliases"]);
        folders << expandFolders(places);
    }
    folders << extraFolders();
    for (const QString &name : std::as_const(names))
        if (const QString found = QStandardPaths::findExecutable(name); !found.isEmpty())
            return found;
    for (const QString &name : std::as_const(names))
        if (const QString found = searchIn(name, folders); !found.isEmpty())
            return found;
    return {};
}

QProcessEnvironment environment()
{
    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    QStringList path = env.value(QStringLiteral("PATH")).split(QDir::listSeparator(), Qt::SkipEmptyParts);
    QStringList extra = extraFolders();
    for (const QString &tool : names())
        if (const QString found = find(tool); !found.isEmpty())
            extra << QFileInfo(found).path();
    for (const QString &folder : std::as_const(extra))
        if (QFileInfo(folder).isDir() && !path.contains(QDir::toNativeSeparators(folder)))
            path << QDir::toNativeSeparators(folder);
    env.insert(QStringLiteral("PATH"), path.join(QDir::listSeparator()));
    env.insert(QStringLiteral("GIT_TERMINAL_PROMPT"), QStringLiteral("0")); // nobody could answer
    for (const Plugin &plugin : Plugins::installed()) {
        const QJsonObject values = plugin.data[u"environment"].toObject();
        for (auto it = values.begin(); it != values.end(); ++it)
            env.insert(it.key(), it.value().toString());
    }
    for (const QJsonObject &setting : Plugins::entries(QStringLiteral("settings"))) {
        const QString value = Settings::config()[setting[u"key"].toString()].toString();
        const QString name = setting[u"environment"].toString();
        if (!value.isEmpty() && !name.isEmpty())
            env.insert(name, value);
    }
    return env;
}

} // namespace Tools
