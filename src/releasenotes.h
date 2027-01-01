#pragma once

#include <QDialog>

// What is new in each version, from CHANGELOG.md, which is part of the program.
class ReleaseNotes : public QDialog
{
    Q_OBJECT

public:
    ReleaseNotes(const QString &markdown, const QString &title, QWidget *parent = nullptr);

    // The notes of this version and all before it, as Markdown.
    static QString all();
    // Those the user has not seen since the last start, if Fide was updated in between. Only once.
    // Has to be called before a project is opened, which makes it look as if Fide was used before.
    static QString unseen();
    // The parts for the versions after the first one and up to the second one. The first one may be empty.
    static QString between(const QString &changelog, const QString &after, const QString &upTo);
};
