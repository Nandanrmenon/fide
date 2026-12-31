#pragma once

#include <QHash>
#include <QJsonObject>
#include <QList>
#include <QString>
#include <QStringList>

// Values for the ${name} placeholders in a plugin's commands.
using Variables = QHash<QString, QStringList>;

// The same with all strings in it filled in, see Command::with().
QJsonValue fillIn(const QJsonValue &json, const Variables &variables);

struct Command {
    QString name;
    QString program;
    QStringList arguments;
    QString folder; // where to run it
    QString group;
    QJsonObject details; // the rest of the plugin's entry: options, devices, controls, ask, before, debug

    static Command parse(const QString &name, const QString &line, const QString &folder);
    // Fills in placeholders. The line was split before, so a value always stays one argument, except
    // that an argument which is only a placeholder becomes one argument for each of its values.
    // Unknown placeholders are left alone.
    Command with(const Variables &variables) const;
    // As shown to the user.
    QString text() const;
};

// What can be run and built in a folder: the user's own commands and what the plugins find.
struct Project {
    QString root;
    QStringList kinds; // "Flutter", "Next.js", "Rust", ...
    QStringList servers; // language servers that start with the project
    QList<Command> runs;
    QList<Command> tasks;

    static Project detect(const QString &root);
    // Whether a "when" condition of a plugin holds in a folder. Without a condition it does.
    static bool matches(const QJsonValue &when, const QString &folder);

    // Holds the user's own commands for a project.
    static QString commandsFile(const QString &root);
    static QByteArray commandsTemplate();
};
