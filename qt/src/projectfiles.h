#pragma once

#include <QList>
#include <QString>

// The files of a project as shown in the tree and searched, without generated folders.
struct ProjectEntry { QString path, name, suffix; bool folder; };

// Folders first, then files by type and name.
QList<ProjectEntry> projectEntries(const QString &folder);
// All files below the folder.
QStringList projectFiles(const QString &folder);
