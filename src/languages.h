#pragma once

#include <QJsonObject>
#include <QList>
#include <QString>
#include <QStringList>

#include <memory>

// What Fide knows about a language. All of it comes from plugins, apart from a few simple
// file types in plugins/base.json.
struct LanguageInfo {
    enum class Grammar { Plain, Generic, Dart, Yaml, Json, Xml, Markdown };

    QString id; // the LSP language id
    QString name;
    Grammar grammar = Grammar::Plain;
    QStringList suffixes;
    QStringList fileNames;
    QString lineComment;
    QString blockOpen;
    QString blockClose;
    QString multilineQuotes; // quote characters whose strings may span lines
    bool tripleSingleQuotes = false; // ''' starts a string
    bool ignoreCase = false; // of keywords
    bool lifetimes = false; // 'a without a closing quote, as in Rust
    bool commentAfterSpace = false; // the comment marker only counts after a space, as in shells
    QStringList keywords;
    QString server;      // id of its language server
    bool preview = false; // running a file shows it in the browser
    QString interpreter; // runs a single file, if there is one

    static LanguageInfo fromJson(const QJsonObject &json);
    bool matches(const QString &path) const;
};

using Language = std::shared_ptr<const LanguageInfo>;

struct ServerInfo {
    QString key;
    QString name;
    QList<QStringList> commands; // tried in order
    QString installHint;
    QJsonObject managed; // how Fide can install it, see ManagedServers
    // Programs that may be there without being a language server: what --version has to print.
    QJsonObject checks;
    bool isDebugger = false; // otherwise a language server
    QJsonObject data; // the whole entry of the plugin
};

namespace Languages {

const QList<Language> &all();
// Never null; unknown files are plain text.
Language forFile(const QString &path);
// Called when plugins were installed or removed.
void reload();

// Language servers and debuggers.
QList<ServerInfo> servers();
// The installed commands for a server, to be tried in order. Empty if there is none. The one
// Fide installed comes last.
// A command the user set in the preferences is the only one used.
QList<QStringList> serverCommands(const QString &key);
QString configuredCommand(const QString &key);
void setConfiguredCommand(const QString &key, const QString &command);

} // namespace Languages
