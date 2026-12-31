#pragma once

#include <QProcessEnvironment>
#include <QString>

namespace Tools {

// Full path of a program, or an empty string. A path is resolved against the folder.
// Besides PATH this looks in the places plugins name, because apps started from a desktop
// launcher or the macOS Dock do not get the shell's PATH.
QString find(const QString &program, const QString &folder = {});

// The environment for programs Fide starts, with those same places on the PATH.
QProcessEnvironment environment();

// The programs installed plugins know how to find, whose location the user can set.
QStringList names();
QString configuredPath(const QString &program);
// Takes the program, or a folder with the program in it or in its bin folder; empty means
// automatic. Returns false if the program is not there.
bool setConfiguredPath(const QString &program, const QString &path);

} // namespace Tools
