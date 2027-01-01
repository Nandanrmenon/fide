#pragma once

#include "outline.h"
#include "popuplist.h"

#include <QAction>
#include <QFrame>
#include <QPointer>
#include <QStringList>
#include <QTimer>

#include <functional>

class QLineEdit;

// How well a file fits what was typed; lower is better, -1 means not at all. The path is
// relative to the project and has forward slashes.
int fileScore(const QString &query, const QString &path);

// How well a command fits what was typed; lower is better, -1 means not at all.
int commandScore(const QString &query, const QString &group, const QString &name);

// Opens a file of the project by a part of its name, and a line of it with ":12". With @ it
// finds symbols of the current file, with # those of the project, and with > commands.
class QuickOpen : public QFrame
{
    Q_OBJECT

public:
    explicit QuickOpen(QWidget *window);

    // The files that are offered first, such as the open ones, are absolute paths.
    void open(const QString &root, const QStringList &first, const QString &text = {});

    using Found = std::function<void(const QList<Symbol> &)>;
    std::function<void(Found)> fileSymbols;
    std::function<void(const QString &query, Found)> projectSymbols;
    struct Command { QString group; QString name; QString keys; QPointer<QAction> action; };
    std::function<QList<Command>()> commands;

signals:
    // The path is empty for a line of the current file. The line is from 0, or -1.
    void chosen(const QString &path, int line);
    // The path is empty for the current file.
    void symbolChosen(const QString &path, QPoint position);
    // The widget that had the keyboard before has it again.
    void commandChosen(QAction *action);

protected:
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    void filter();
    void filterSymbols(const QString &query);
    void filterCommands(const QString &query);
    void askProject();
    void showRows(const QList<PopupList::Row> &rows);
    void accept(int id);

    QLineEdit *m_query;
    PopupList *m_list;
    QStringList m_files; // relative to the project
    QString m_root;
    int m_line = -1;
    QList<Symbol> m_symbols;
    QList<Command> m_commands;
    QStringList m_lastCommands; // the names of those used last, the newest first
    QPointer<QWidget> m_focused; // before this
    QChar m_mode; // @ or # while it shows symbols, > for commands
    int m_request = 0;
    QTimer m_askTimer;
};
