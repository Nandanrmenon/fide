#pragma once

#include <QList>
#include <QString>
#include <QStringList>

// What Fide knows about a language. Adding one means adding a row in languages.cpp.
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
    QStringList keywords;
    QString server;      // key of its language server
    QString interpreter; // runs a single file, if there is one
};

struct ServerInfo {
    QString key;
    QString name;
    QList<QStringList> commands; // tried in order
    QString installHint;
};

namespace Languages {

const QList<LanguageInfo> &all();
// Never null; unknown files are plain text.
const LanguageInfo *forFile(const QString &path);

const QList<ServerInfo> &servers();
// The installed commands for a server, to be tried in order. Empty if there is none.
// A command the user set in the preferences is the only one used.
QList<QStringList> serverCommands(const QString &key);
QString configuredCommand(const QString &key);
void setConfiguredCommand(const QString &key, const QString &command);

} // namespace Languages
