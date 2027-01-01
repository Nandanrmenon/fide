#include "plugins.h"

#include "languages.h"
#include "project.h"
#include "settings.h"

#include <QCoreApplication>
#include <QDir>
#include <QJsonArray>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QSaveFile>

namespace {

struct State {
    QString folder;
    QList<Plugin> all;
    QList<Plugin> installed;
    Plugin base; // what is always there
};

const QString kInstalled = QStringLiteral("installed");
const QString kTurnedDown = QStringLiteral("turnedDown");

QString userFolder()
{
    return Settings::dir() + QStringLiteral("/plugins");
}

QStringList savedList(const QString &key)
{
    return QVariant(Settings::pluginState()[key].toArray().toVariantList()).toStringList();
}

const Plugin *findIn(const QList<Plugin> &plugins, const QString &id)
{
    for (const Plugin &plugin : plugins)
        if (plugin.id == id)
            return &plugin;
    return nullptr;
}

// The plugins with these ids and everything they need.
QStringList withNeeds(const QList<Plugin> &all, const QStringList &ids)
{
    QStringList out;
    QStringList queue = ids;
    while (!queue.isEmpty()) {
        const QString id = queue.takeFirst();
        const Plugin *plugin = findIn(all, id);
        if (!plugin || out.contains(id))
            continue;
        out << id;
        queue << plugin->needs;
    }
    return out;
}

void readFolder(const QString &folder, bool official, QList<Plugin> &out)
{
    const QFileInfoList files = QDir(folder).entryInfoList({QStringLiteral("*.json")}, QDir::Files);
    for (const QFileInfo &info : files) {
        QFile file(info.filePath());
        Plugin plugin;
        if (!file.open(QIODevice::ReadOnly))
            continue;
        if (const QString error = Plugin::parse(file.readAll(), &plugin); !error.isEmpty()) {
            qWarning("Plugin %s: %s", qPrintable(info.filePath()), qPrintable(error));
            continue;
        }
        if (plugin.id == u"base")
            continue;
        plugin.official = official;
        // The user's own version replaces the one that comes with Fide.
        out.removeIf([&](const Plugin &other) { return other.id == plugin.id; });
        out << plugin;
    }
}

State &state()
{
    static State s;
    if (s.folder == Settings::dir())
        return s;
    s = {Settings::dir(), {}, {}, {}};
    if (QFile base(QStringLiteral(":/plugins/base.json")); base.open(QIODevice::ReadOnly))
        Plugin::parse(base.readAll(), &s.base);
    readFolder(QStringLiteral(":/plugins"), true, s.all);
    readFolder(userFolder(), false, s.all);
    std::sort(s.all.begin(), s.all.end(), [](const Plugin &a, const Plugin &b) {
        return a.name.compare(b.name, Qt::CaseInsensitive) < 0;
    });
    const QStringList ids = withNeeds(s.all, savedList(kInstalled));
    for (const Plugin &plugin : std::as_const(s.all))
        if (ids.contains(plugin.id))
            s.installed << plugin;
    // The more a plugin builds on, the earlier it comes.
    std::stable_sort(s.installed.begin(), s.installed.end(), [](const Plugin &a, const Plugin &b) {
        return withNeeds(s.all, {a.id}).size() > withNeeds(s.all, {b.id}).size();
    });
    return s;
}

void save(const QString &key, const QStringList &ids)
{
    Settings::setPluginState(key, QJsonArray::fromStringList(ids));
    state().folder.clear(); // read again
    Languages::reload();
}

// Leaves out the plugins that another one in the list already brings along.
QList<Plugin> suggest(const std::function<bool(const Plugin &)> &fits)
{
    const QStringList turnedDown = savedList(kTurnedDown);
    QList<Plugin> out;
    QStringList brought;
    QStringList companions;
    for (const Plugin &plugin : Plugins::all()) {
        if (!fits(plugin))
            continue;
        if (!turnedDown.contains(plugin.id))
            for (const Plugin &companion : Plugins::companions(plugin.id))
                companions << companion.id;
        if (Plugins::isInstalled(plugin.id))
            continue;
        QStringList needs = withNeeds(Plugins::all(), plugin.needs);
        needs.removeAll(plugin.id);
        brought << needs;
        if (!turnedDown.contains(plugin.id))
            out << plugin;
    }
    out.removeIf([&](const Plugin &plugin) { return brought.contains(plugin.id); });
    for (const Plugin &plugin : Plugins::all()) {
        const auto same = [&](const Plugin &other) { return other.id == plugin.id; };
        if (companions.contains(plugin.id) && !brought.contains(plugin.id) && !turnedDown.contains(plugin.id)
            && std::none_of(out.begin(), out.end(), same))
            out << plugin;
    }
    return out;
}

} // namespace

QString Plugin::parse(const QByteArray &json, Plugin *out)
{
    const auto tr = [](const char *text) { return QCoreApplication::translate("Plugins", text); };
    QJsonParseError error;
    const QJsonDocument document = QJsonDocument::fromJson(json, &error);
    if (!document.isObject())
        return error.error ? error.errorString() : tr("This is not a Fide plugin.");
    out->data = document.object();
    out->id = out->data[u"id"].toString();
    out->name = out->data[u"name"].toString();
    out->description = out->data[u"description"].toString();
    out->category = out->data[u"category"].toString(tr("Other"));
    out->needs = QVariant(out->data[u"requires"].toArray().toVariantList()).toStringList();
    static const QRegularExpression valid(QStringLiteral("^[a-z0-9][a-z0-9-]{0,63}$")); // it becomes a file name
    if (!valid.match(out->id).hasMatch() || out->name.isEmpty())
        return tr("A plugin needs a name and an id of lower case letters, digits and dashes.");
    return {};
}

namespace Plugins {

const QList<Plugin> &all()
{
    return state().all;
}

const QList<Plugin> &installed()
{
    return state().installed;
}

bool isInstalled(const QString &id)
{
    return findIn(installed(), id);
}

void install(const QStringList &ids)
{
    QStringList saved = savedList(kInstalled);
    for (const QString &id : withNeeds(all(), ids))
        if (!saved.contains(id))
            saved << id;
    save(kInstalled, saved);
}

QList<Plugin> dependents(const QString &id)
{
    QList<Plugin> out;
    for (const Plugin &plugin : installed())
        if (plugin.id != id && withNeeds(all(), {plugin.id}).contains(id))
            out << plugin;
    return out;
}

QList<Plugin> companions(const QString &id)
{
    QStringList ids;
    for (const Plugin &plugin : all())
        if (plugin.id == id)
            ids = QVariant(plugin.data[u"suggests"].toArray().toVariantList()).toStringList();
    QList<Plugin> out;
    for (const Plugin &plugin : all())
        if (ids.contains(plugin.id) && !isInstalled(plugin.id))
            out << plugin;
    return out;
}

void remove(const QString &id)
{
    QStringList saved = savedList(kInstalled);
    for (const Plugin &plugin : dependents(id))
        saved.removeAll(plugin.id);
    saved.removeAll(id);
    save(kInstalled, saved);
}

QString addFile(const QString &path)
{
    const auto tr = [](const char *text) { return QCoreApplication::translate("Plugins", text); };
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return file.errorString();
    const QByteArray json = file.read(4'000'000);
    Plugin plugin;
    if (const QString error = Plugin::parse(json, &plugin); !error.isEmpty())
        return error;
    for (const QString &id : std::as_const(plugin.needs))
        if (!findIn(all(), id))
            return tr("It needs the plugin \"%1\", which Fide does not have. Add that one first.").arg(id);
    QDir().mkpath(userFolder());
    QSaveFile copy(userFolder() + u'/' + plugin.id + QStringLiteral(".json"));
    if (!copy.open(QIODevice::WriteOnly) || copy.write(json) < 0 || !copy.commit())
        return copy.errorString();
    state().folder.clear();
    install({plugin.id});
    return {};
}

QList<Plugin> suggestedForProject(const QString &root)
{
    return suggest([&root](const Plugin &plugin) {
        if (const QJsonValue when = plugin.data[u"suggestFor"]; !when.isUndefined() && Project::matches(when, root))
            return true;
        for (const QJsonValue &project : plugin.data[u"projects"].toArray())
            if (Project::matches(project[u"when"], root))
                return true;
        return false;
    });
}

QList<Plugin> suggestedForFile(const QString &path)
{
    if (Languages::forFile(path)->id != u"plaintext")
        return {};
    return suggest([&path](const Plugin &plugin) {
        for (const QJsonValue &language : plugin.data[u"languages"].toArray())
            if (LanguageInfo::fromJson(language.toObject()).matches(path))
                return true;
        return false;
    });
}

void turnDown(const QStringList &ids)
{
    save(kTurnedDown, savedList(kTurnedDown) + ids);
}

QList<QJsonObject> entries(const QString &key)
{
    QList<QJsonObject> out;
    for (const Plugin &plugin : installed())
        for (const QJsonValue &entry : plugin.data[key].toArray())
            out << entry.toObject();
    for (const QJsonValue &entry : state().base.data[key].toArray())
        out << entry.toObject();
    return out;
}

} // namespace Plugins
