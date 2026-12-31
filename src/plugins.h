#pragma once

#include <QJsonObject>
#include <QList>
#include <QString>
#include <QStringList>

// A plugin is a JSON file that describes a language, framework or tool. It holds no code of
// its own: Fide reads what to look for and which programs to run. docs/plugins.md has the format.
struct Plugin {
    QString id;
    QString name;
    QString description;
    QString category;
    QStringList needs; // ids of the plugins it builds on
    bool official = false;
    QJsonObject data;

    // Returns an error message, or an empty string.
    static QString parse(const QByteArray &json, Plugin *out);
};

namespace Plugins {

// Everything that can be installed: what comes with Fide and the files the user added.
const QList<Plugin> &all();
// Frameworks come before what they build on, so that they are asked first.
const QList<Plugin> &installed();
bool isInstalled(const QString &id);

// Also installs what the plugins need.
void install(const QStringList &ids);
// Also removes the plugins that need this one, which dependents() lists.
void remove(const QString &id);
QList<Plugin> dependents(const QString &id);
// What the plugin suggests to install with it and is not installed.
QList<Plugin> companions(const QString &id);
// Adds and installs a plugin file. Returns an error message, or an empty string.
QString addFile(const QString &path);

// Plugins that are not installed but would be useful, except those the user turned down.
QList<Plugin> suggestedForProject(const QString &root);
QList<Plugin> suggestedForFile(const QString &path);
void turnDown(const QStringList &ids);

// All entries of a list in the installed plugins, such as "servers" or "tools", and then those
// that are always there.
QList<QJsonObject> entries(const QString &key);

} // namespace Plugins
