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
        if (pattern.startsWith(u"${")) { // inside the folder of a setting
            const QString key = pattern.section(u'}', 0, 0).mid(2);
            for (const QJsonObject &setting : Tools::settings())
                if (setting[u"key"].toString() == key)
                    pattern = Tools::setting(setting) + pattern.section(u'}', 1);
        }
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

QString chosenPath(const QJsonObject &saved, const QString &program)
{
    if (const QString own = saved[program].toString(); !own.isEmpty())
        return own;
    // The former GTK version keeps its choice in a file, called flutter-sdk for Flutter.
    QFile file(Settings::dir() + u'/' + program + QStringLiteral("-sdk"));
    return file.open(QIODevice::ReadOnly) ? QString::fromUtf8(file.readAll()).trimmed() : QString();
}

// Folders of the programs the user chose instead of those on the PATH. They come before the
// PATH, so that choosing another node also brings its npm, and npm in turn starts that node.
QStringList chosenFolders()
{
    QStringList out;
    const QJsonObject saved = Settings::pluginState()[kTools].toObject();
    for (const QString &name : Tools::names()) {
        const QString path = executable(chosenPath(saved, name));
        if (!path.isEmpty() && QFileInfo(path) != QFileInfo(QStandardPaths::findExecutable(name)))
            out << QFileInfo(path).path();
    }
    // The same goes for the programs of a chosen folder, such as an Android SDK.
    for (const QJsonObject &tool : Plugins::entries(kTools))
        for (const QString &folder : strings(tool[u"folders"]))
            if (folder.startsWith(u"${") && !Tools::configuredSetting(folder.section(u'}', 0, 0).mid(2)).isEmpty())
                out << expandFolders({folder});
    out.removeDuplicates();
    return out;
}

bool fits(const QJsonObject &setting, const QString &folder)
{
    const QStringList has = strings(setting[u"has"]);
    return QFileInfo(folder).isDir() && (has.isEmpty() || std::any_of(has.begin(), has.end(), [&](const QString &name) {
        return QFileInfo::exists(folder + u'/' + name);
    }));
}

const QString kSettings = QStringLiteral("settings");
// The former GTK version has this setting too, so both use config.json for it. That version drops
// keys it does not know, so all others are kept with the plugins.
const QString kShared = QStringLiteral("chromePath");

} // namespace

namespace Tools {

QString configuredPath(const QString &program)
{
    return chosenPath(Settings::pluginState()[kTools].toObject(), program);
}

bool setConfiguredPath(const QString &program, const QString &path)
{
    QJsonObject paths = Settings::pluginState()[kTools].toObject();
    if (path.isEmpty()) {
        paths.remove(program);
    } else {
        const QString clean = QDir::cleanPath(QDir::fromNativeSeparators(path));
        QStringList names = {program};
        for (const QJsonObject &tool : definitions(program))
            names << strings(tool[u"aliases"]);
        QString found = executable(clean);
        for (const QString &name : std::as_const(names))
            if (found.isEmpty() && QFileInfo(clean).isDir())
                found = searchIn(name, {clean + QStringLiteral("/bin"), clean});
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
    const QStringList chosen = chosenFolders();
    for (const QString &name : std::as_const(names))
        if (const QString found = searchIn(name, chosen); !found.isEmpty())
            return found;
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
    for (const QJsonObject &tool : Plugins::entries(kTools))
        if (tool.contains(u"folders")) // others are on the PATH or in the folders above
            if (const QString found = find(tool[u"name"].toString()); !found.isEmpty())
                extra << QFileInfo(found).path();
    for (const QString &folder : std::as_const(extra))
        if (QFileInfo(folder).isDir() && !path.contains(QDir::toNativeSeparators(folder)))
            path << QDir::toNativeSeparators(folder);
    QStringList chosen = chosenFolders();
    for (QString &folder : chosen)
        folder = QDir::toNativeSeparators(folder);
    path = chosen + path;
    path.removeDuplicates();
    env.insert(QStringLiteral("PATH"), path.join(QDir::listSeparator()));
    env.insert(QStringLiteral("GIT_TERMINAL_PROMPT"), QStringLiteral("0")); // nobody could answer
    for (const Plugin &plugin : Plugins::installed()) {
        const QJsonObject values = plugin.data[u"environment"].toObject();
        for (auto it = values.begin(); it != values.end(); ++it)
            env.insert(it.key(), it.value().toString());
    }
    for (const QJsonObject &entry : settings()) {
        const QString value = setting(entry);
        const QString name = entry[u"environment"].toString();
        if (!value.isEmpty() && !name.isEmpty())
            env.insert(name, entry.contains(u"folders") ? QDir::toNativeSeparators(value) : value);
    }
    return env;
}

QString configuredSetting(const QString &key)
{
    return key == kShared ? Settings::config()[key].toString() : Settings::pluginState()[kSettings][key].toString();
}

bool setSetting(const QJsonObject &setting, const QString &value)
{
    const QString key = setting[u"key"].toString();
    const bool folder = setting.contains(u"folders");
    if (folder && !value.isEmpty() && !fits(setting, value))
        return false;
    if (key == kShared) {
        Settings::setConfigValue(key, value);
        return true;
    }
    QJsonObject all = Settings::pluginState()[kSettings].toObject();
    all[key] = folder && !value.isEmpty() ? QDir::cleanPath(QDir::fromNativeSeparators(value)) : value;
    if (value.isEmpty())
        all.remove(key);
    Settings::setPluginState(kSettings, all);
    return true;
}

QString setting(const QJsonObject &setting)
{
    if (const QString own = configuredSetting(setting[u"key"].toString()); !own.isEmpty())
        return own;
    if (!setting.contains(u"folders"))
        return {};
    if (const QString given = qEnvironmentVariable(setting[u"environment"].toString().toUtf8().constData()); !given.isEmpty())
        return QDir::fromNativeSeparators(given);
    // Not needed if what it is for is on the PATH anyway, as with a Java compiler.
    if (const QString program = setting[u"unlessFound"].toString();
        !program.isEmpty() && !QStandardPaths::findExecutable(program).isEmpty())
        return {};
    for (const QString &folder : expandFolders(strings(setting[u"folders"])))
        if (fits(setting, folder))
            return folder;
    return {};
}

QList<QJsonObject> settings()
{
    QList<QJsonObject> out;
    QStringList keys;
    for (const QJsonObject &setting : Plugins::entries(kSettings)) {
        const QString key = setting[u"key"].toString();
        if (!key.isEmpty() && !keys.contains(key))
            out << setting;
        keys << key;
    }
    return out;
}

QString hint(const QString &program)
{
    for (const QJsonObject &tool : definitions(program))
        if (const QString text = tool[u"hint"].toString(); !text.isEmpty())
            return text;
    return {};
}

} // namespace Tools
