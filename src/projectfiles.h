#pragma once

#include <QList>
#include <QString>

// The files of a project as shown in the tree and searched, without generated folders.
struct ProjectEntry { QString path, name, suffix; bool folder; };

// Folders first, then files by type and name.
QList<ProjectEntry> projectEntries(const QString &folder);
// All files below the folder.
QStringList projectFiles(const QString &folder);
// Other programs may follow a link on the way to the project. This is the path as Fide has it;
// paths to other places stay as they are.
QString pathInProject(const QString &path, const QString &folder);
