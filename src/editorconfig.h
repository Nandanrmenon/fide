#pragma once

#include "settings.h"

#include <QHash>

// The rules of .editorconfig files, see https://editorconfig.org.
namespace EditorConfig {

using Rules = QHash<QString, QString>; // lower case names and values

// Whether a file matches the pattern of a section. The path is relative to the .editorconfig.
bool matches(const QString &pattern, const QString &path);
// For a file, from the .editorconfig files in its folder and above it.
Rules rulesFor(const QString &path);
// The user's settings with what the rules say about indentation.
Settings::Editor applied(Settings::Editor settings, const Rules &rules);

} // namespace EditorConfig
