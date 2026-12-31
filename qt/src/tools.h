#pragma once

#include <QProcessEnvironment>
#include <QString>

namespace Tools {

// Full path of a program, or an empty string. A path is resolved against the folder.
// Besides PATH this looks where developer tools are usually installed, because apps
// started from a desktop launcher or the macOS Dock do not get the shell's PATH.
QString find(const QString &program, const QString &folder = {});

// The environment for programs Fide starts, with those same places on the PATH.
QProcessEnvironment environment();

} // namespace Tools
