#pragma once

#include <QJsonObject>
#include <QList>
#include <QProcessEnvironment>
#include <QString>

namespace Tools {

// Full path of a program, or an empty string. A path is resolved against the folder.
// Besides PATH this looks in the places plugins name, because apps started from a desktop
// launcher or the macOS Dock do not get the shell's PATH.
QString find(const QString &program, const QString &folder = {});

// The environment for programs Fide starts, with those same places on the PATH. The folders of
// programs the user chose come first.
QProcessEnvironment environment();

// The programs installed plugins know how to find, whose location the user can set.
QStringList names();
QString configuredPath(const QString &program);
// Takes the program, or a folder with the program in it or in its bin folder; empty means
// automatic. Returns false if the program is not there.
bool setConfiguredPath(const QString &program, const QString &path);

// A "settings" entry of a plugin, such as the Android SDK: what the user entered, or an empty string.
QString configuredSetting(const QString &key);
// Returns false if the folder is not what the setting is about. Empty means automatic.
bool setSetting(const QJsonObject &setting, const QString &value);
// The entered value, the environment variable, or the first of the setting's folders that is there.
QString setting(const QJsonObject &setting);
// The entries of all installed plugins, each key once.
QList<QJsonObject> settings();
// How to get a program that was not found, or an empty string.
QString hint(const QString &program);

} // namespace Tools
