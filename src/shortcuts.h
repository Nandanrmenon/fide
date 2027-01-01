#pragma once

#include <QKeySequence>
#include <QList>
#include <QString>

class QAction;
class QKeyEvent;

// Every command of the menus and its keys. The user can change the keys in the preferences.
namespace Shortcuts {

struct Command {
    QString id;
    QString group;
    QString name; // also the text in the menu
    QKeySequence standard;
    QKeySequence also; // works too, until the user chooses other keys
};

const QList<Command> &commands();
const Command &command(const QString &id);

QKeySequence keys(const QString &id);
// Empty keys turn the shortcut off. All windows follow at once.
void setKeys(const QString &id, const QKeySequence &keys);
void reset(const QString &id);
void resetAll();
bool isChanged(const QString &id);

// Another command that has these keys in the same place, or an empty string. Those of
// Markdown and the terminal only work there, so they may hide one of the menus.
QString conflict(const QString &id, const QKeySequence &keys);
// Keys that would get in the way of typing are not accepted.
bool isUsable(const QKeySequence &keys);

// A new action for the command that follows changes of its keys.
QAction *action(const QString &id, QObject *parent);
void bind(QAction *action, const QString &id);
// For buttons: the name and the keys, also after a change.
void showInToolTip(QAction *action);

bool matches(const QKeyEvent *event, const QString &id);
// The command of the menus that has the pressed keys, or an empty string.
QString find(const QKeyEvent *event);

} // namespace Shortcuts
