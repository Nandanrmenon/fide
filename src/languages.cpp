#include "languages.h"

#include "managedservers.h"
#include "plugins.h"
#include "settings.h"
#include "tools.h"

#include <QFileInfo>
#include <QHash>
#include <QJsonArray>
#include <QProcess>

namespace {

struct Table {
    QString folder;
    QList<Language> all;
    QHash<QString, Language> names, suffixes;

    void add(const QJsonObject &json)
    {
        const Language language = std::make_shared<LanguageInfo>(LanguageInfo::fromJson(json));
        all << language;
        for (const QString &name : language->fileNames)
            names[name] = language;
        for (const QString &suffix : language->suffixes)
            suffixes[suffix] = language;
    }
};

QStringList strings(const QJsonValue &value)
{
    return QVariant(value.toArray().toVariantList()).toStringList();
}

Table &table()
{
    static Table t;
    if (t.folder == Settings::dir())
        return t;
    t = {};
    t.folder = Settings::dir();
    // Later ones win, so the plugins that should be asked first are added last.
    const QList<QJsonObject> languages = Plugins::entries(QStringLiteral("languages"));
    for (auto it = languages.rbegin(); it != languages.rend(); ++it)
        t.add(*it);
    return t;
}

QString configKey()
{
    return QStringLiteral("servers");
}

} // namespace

LanguageInfo LanguageInfo::fromJson(const QJsonObject &json)
{
    static const QHash<QString, Grammar> grammars = {
        {QStringLiteral("dart"), Grammar::Dart}, {QStringLiteral("yaml"), Grammar::Yaml},
        {QStringLiteral("json"), Grammar::Json}, {QStringLiteral("xml"), Grammar::Xml},
        {QStringLiteral("markdown"), Grammar::Markdown}, {QStringLiteral("plain"), Grammar::Plain}};
    LanguageInfo l;
    l.id = json[u"id"].toString();
    l.name = json[u"name"].toString(l.id);
    l.grammar = grammars.value(json[u"grammar"].toString(), Grammar::Generic);
    l.suffixes = strings(json[u"suffixes"]);
    l.fileNames = strings(json[u"fileNames"]);
    l.lineComment = json[u"lineComment"].toString();
    if (const QStringList block = strings(json[u"blockComment"]); block.size() == 2 && !block.contains(QString())) {
        l.blockOpen = block[0];
        l.blockClose = block[1];
    }
    l.multilineQuotes = json[u"multilineQuotes"].toString();
    l.tripleSingleQuotes = json[u"tripleSingleQuotes"].toBool();
    l.ignoreCase = json[u"ignoreCase"].toBool();
    l.lifetimes = json[u"lifetimes"].toBool();
    l.commentAfterSpace = json[u"commentAfterSpace"].toBool();
    l.keywords = json[u"keywords"].toString().split(u' ', Qt::SkipEmptyParts);
    l.preview = json[u"preview"].toBool();
    l.server = json[u"server"].toString();
    l.interpreter = json[u"interpreter"].toString();
    return l;
}

bool LanguageInfo::matches(const QString &path) const
{
    const QFileInfo info(path);
    return fileNames.contains(info.fileName()) || suffixes.contains(info.suffix().toLower());
}

namespace Languages {

const QList<Language> &all()
{
    return table().all;
}

Language forFile(const QString &path)
{
    static const Language plain = [] {
        auto language = std::make_shared<LanguageInfo>();
        language->id = QStringLiteral("plaintext");
        language->name = QStringLiteral("Plain text");
        return language;
    }();
    const Table &t = table();
    const QFileInfo info(path);
    if (const Language language = t.names.value(info.fileName()))
        return language;
    return t.suffixes.value(info.suffix().toLower(), plain);
}

void reload()
{
    table().folder.clear();
}

QList<ServerInfo> servers()
{
    QList<ServerInfo> out;
    for (const bool debugger : {false, true}) {
        for (const QJsonObject &json : Plugins::entries(debugger ? QStringLiteral("debuggers") : QStringLiteral("servers"))) {
            ServerInfo server{json[u"id"].toString(), json[u"name"].toString(), {}, json[u"install"].toString(),
                              json[u"managed"].toObject(), json[u"checks"].toObject(), debugger, json};
            for (const QString &command : strings(json[u"commands"]))
                server.commands << QProcess::splitCommand(command);
            out << server;
        }
    }
    std::sort(out.begin(), out.end(), [](const ServerInfo &a, const ServerInfo &b) { return a.name < b.name; });
    return out;
}

QString configuredCommand(const QString &key)
{
    return Settings::pluginState()[configKey()][key].toString();
}

void setConfiguredCommand(const QString &key, const QString &command)
{
    QJsonObject commands = Settings::pluginState()[configKey()].toObject();
    if (command.trimmed().isEmpty())
        commands.remove(key);
    else
        commands[key] = command.trimmed();
    Settings::setPluginState(configKey(), commands);
}

QList<QStringList> serverCommands(const QString &key)
{
    // Only the user's settings, plugins and PATH are consulted, never files in the project: these
    // programs start by themselves, and a downloaded project must not get to choose them.
    QList<QStringList> candidates;
    if (const QString own = configuredCommand(key); !own.isEmpty()) {
        candidates << QProcess::splitCommand(own);
    } else {
        for (const ServerInfo &server : servers())
            if (server.key == key)
                candidates << server.commands;
    }
    QList<QStringList> out;
    for (QStringList &command : candidates) {
        if (command.isEmpty() || command.join(u' ').contains(QStringLiteral("${dir}")))
            continue;
        command[0] = Tools::find(command[0]);
        if (!command[0].isEmpty())
            out << command;
    }
    if (configuredCommand(key).isEmpty())
        for (const ServerInfo &server : servers())
            for (const QStringList &command : server.key == key ? server.commands : QList<QStringList>())
                if (const QStringList own = ManagedServers::find(server, command); !own.isEmpty())
                    out << own;
    return out;
}

} // namespace Languages
