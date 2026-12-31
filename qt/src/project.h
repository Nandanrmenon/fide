#pragma once

#include <QList>
#include <QString>
#include <QStringList>

struct Command {
    QString name;
    QString program;
    QStringList arguments;
    QString folder; // where to run it
    QString group;

    // As shown to the user.
    QString text() const;
};

// What can be run and built in a folder, worked out from the files in it.
struct Project {
    QString root;
    QStringList kinds; // "Flutter", "Next.js", "Rust", ...
    QString flutterRoot; // set for Flutter projects; where to run and build the app
    QList<Command> runs;
    QList<Command> tasks;

    static Project detect(const QString &root);
    // Holds the user's own commands for a project.
    static QString commandsFile(const QString &root);
    static QByteArray commandsTemplate();
};
