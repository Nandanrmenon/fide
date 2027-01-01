#include "shortcuts.h"

#include "settings.h"

#include <QAction>
#include <QCoreApplication>
#include <QHash>
#include <QJsonObject>
#include <QKeyEvent>
#include <QPointer>

namespace {

const QString kState = QStringLiteral("shortcuts");

QString tr(const char *text)
{
    return QCoreApplication::translate("Shortcuts", text);
}

QList<Shortcuts::Command> makeCommands()
{
    constexpr auto C = Qt::CTRL, S = Qt::SHIFT, A = Qt::ALT;
#ifdef Q_OS_MACOS
    const QKeySequence replaceKey(C | A | Qt::Key_F); // Cmd+H hides the app
    const QKeySequence completionKey(Qt::META | Qt::Key_Space); // Cmd+Space opens Spotlight
    constexpr auto terminal = Qt::META; // Cmd+` goes to the next window
    const QKeySequence copyKey(QKeySequence::Copy), pasteKey(QKeySequence::Paste);
#else
    const QKeySequence replaceKey(C | Qt::Key_H);
    const QKeySequence completionKey(C | Qt::Key_Space);
    constexpr auto terminal = Qt::CTRL;
    const QKeySequence copyKey(C | S | Qt::Key_C), pasteKey(C | S | Qt::Key_V);
#endif
    QList<Shortcuts::Command> out;
    QString group;
    const auto add = [&](const char *id, const QString &name, const QKeySequence &keys = {}, const QKeySequence &also = {}) {
        out << Shortcuts::Command{QString::fromLatin1(id), group, name, keys, also};
    };
    group = tr("File");
    add("file.new", tr("New File…"), C | Qt::Key_N);
    add("file.newFolder", tr("New Folder…"));
    add("file.newProject", tr("New Project…"));
    add("file.clone", tr("Clone Repository…"));
    add("file.open", tr("Open Folder…"), C | Qt::Key_O);
    add("file.goTo", tr("Go to File…"), C | Qt::Key_P);
    add("file.save", tr("Save"), C | Qt::Key_S);
    add("file.saveAll", tr("Save All"), C | S | Qt::Key_S);
    add("file.closeTab", tr("Close Tab"), C | Qt::Key_W);
    add("file.reopenTab", tr("Reopen Closed Tab"), C | S | Qt::Key_T);
    add("file.closeProject", tr("Close Project"));
    add("file.quit", tr("Quit"), C | Qt::Key_Q);

    group = tr("Edit");
    add("edit.undo", tr("Undo"), QKeySequence(QKeySequence::Undo));
    add("edit.redo", tr("Redo"), QKeySequence(QKeySequence::Redo));
    add("edit.cut", tr("Cut"), QKeySequence(QKeySequence::Cut));
    add("edit.copy", tr("Copy"), QKeySequence(QKeySequence::Copy));
    add("edit.paste", tr("Paste"), QKeySequence(QKeySequence::Paste));
    add("edit.selectAll", tr("Select All"), QKeySequence(QKeySequence::SelectAll));
    add("edit.duplicateLine", tr("Duplicate Line"), C | S | Qt::Key_D);
    add("edit.moveLineUp", tr("Move Line Up"), A | Qt::Key_Up);
    add("edit.moveLineDown", tr("Move Line Down"), A | Qt::Key_Down);
    add("edit.deleteLine", tr("Delete Line"), C | S | Qt::Key_K);
    add("edit.nextMatch", tr("Select Next Match Too"), C | Qt::Key_D);
    add("edit.allMatches", tr("Select All Matches"), C | S | Qt::Key_L);
    add("edit.cursorAbove", tr("Add Cursor Above"), C | A | Qt::Key_Up);
    add("edit.cursorBelow", tr("Add Cursor Below"), C | A | Qt::Key_Down);
    add("edit.find", tr("Find…"), C | Qt::Key_F);
    add("edit.replace", tr("Replace…"), replaceKey);
    add("edit.findNext", tr("Find Next"), Qt::Key_F3);
    add("edit.findPrevious", tr("Find Previous"), S | Qt::Key_F3);
    add("edit.findInFiles", tr("Find in Files…"), C | S | Qt::Key_F);
    add("edit.plugins", tr("Plugins…"));
    add("edit.preferences", tr("Preferences…"), C | Qt::Key_Comma);

    group = tr("Code");
    add("code.complete", tr("Trigger Completion"), completionKey);
    add("code.definition", tr("Go to Definition"), Qt::Key_F12);
    add("code.references", tr("Find References"), S | Qt::Key_F12);
    add("code.back", tr("Go Back"), A | Qt::Key_Left);
    add("code.forward", tr("Go Forward"), A | Qt::Key_Right);
    add("code.symbol", tr("Go to Symbol in File…"), C | S | Qt::Key_O);
    add("code.projectSymbol", tr("Go to Symbol in Project…"), C | Qt::Key_T);
    add("code.rename", tr("Rename Symbol…"), Qt::Key_F2);
    add("code.format", tr("Format"), C | S | Qt::Key_I);
    add("code.actions", tr("Code Actions…"), C | Qt::Key_Period);
    add("code.comment", tr("Toggle Comment"), C | Qt::Key_Slash);
    add("code.fold", tr("Fold"), C | S | Qt::Key_BracketLeft);
    add("code.unfold", tr("Unfold"), C | S | Qt::Key_BracketRight);
    add("code.foldAll", tr("Fold All"));
    add("code.unfoldAll", tr("Unfold All"));
    add("code.restartServers", tr("Restart Language Servers"));

    group = tr("Git");
    add("git.commit", tr("Commit…"));
    add("git.pull", tr("Pull"));
    add("git.push", tr("Push"));
    add("git.fetch", tr("Fetch"));
    add("git.history", tr("History"));
    add("git.fileHistory", tr("History of This File"));
    add("git.changes", tr("Changes of This File"));
    add("git.blame", tr("Show Who Changed Each Line"));
    add("git.nextChange", tr("Next Change"), Qt::Key_F7);
    add("git.previousChange", tr("Previous Change"), S | Qt::Key_F7);
    add("git.undoChange", tr("Undo This Change"), C | A | Qt::Key_Z);
    add("git.stash", tr("Stash Changes…"));
    add("git.unstash", tr("Unstash Newest"));
    add("git.web", tr("Open This Line on the Website"));
    add("git.copyWeb", tr("Copy Link to This Line"));

    group = tr("Project");
    add("run.run", tr("Run"), Qt::Key_F5);
    add("run.test", tr("Run Test at Cursor"), A | Qt::Key_F5);
    add("run.stop", tr("Stop"), S | Qt::Key_F5);
    add("run.reload", tr("Hot Reload"), C | Qt::Key_F5);
    add("run.restart", tr("Hot Restart"), C | S | Qt::Key_F5);

    group = tr("Debug");
    add("debug.start", tr("Debug"), Qt::Key_F6);
    add("debug.test", tr("Debug Test at Cursor"), A | Qt::Key_F6);
    add("debug.pause", tr("Pause"), S | Qt::Key_F6);
    add("debug.over", tr("Step Over"), Qt::Key_F10);
    add("debug.into", tr("Step Into"), Qt::Key_F11);
    add("debug.out", tr("Step Out"), S | Qt::Key_F11);
    add("debug.runToCursor", tr("Run to Cursor"), C | Qt::Key_F10);
    add("debug.breakpoint", tr("Toggle Breakpoint"), Qt::Key_F9);
    add("debug.program", tr("Debug a Program…"));

    group = tr("View");
    add("view.commands", tr("All Commands…"), C | S | Qt::Key_P);
    add("view.sidebar", tr("Toggle Left Panel"), C | Qt::Key_B);
    add("view.rightPanel", tr("Toggle Right Panel"), C | A | Qt::Key_B);
    add("view.panel", tr("Toggle Bottom Panel"), C | Qt::Key_J);
    add("view.chat", tr("Chat with an Agent"), C | A | Qt::Key_I);
    add("view.terminal", tr("Terminal"), terminal | Qt::Key_QuoteLeft);
    add("view.newTerminal", tr("New Terminal"), terminal | S | Qt::Key_QuoteLeft);
    add("view.markdown", tr("Markdown Preview"), C | S | Qt::Key_M);
    add("view.hints", tr("Inline Hints"));
    add("view.split", tr("Move to Other Side"), C | Qt::Key_Backslash);
    add("view.otherSide", tr("Go to Other Side"), C | A | Qt::Key_Backslash);
    add("view.zoomIn", tr("Larger Text"), C | Qt::Key_Plus, C | Qt::Key_Equal);
    add("view.zoomOut", tr("Smaller Text"), C | Qt::Key_Minus);
    add("view.zoomReset", tr("Normal Text Size"), C | Qt::Key_0);

    group = tr("Help");
    add("help.notes", tr("Release Notes"));
    add("help.about", tr("About Fide"));

    group = tr("Markdown");
    add("markdown.bold", tr("Bold"), C | Qt::Key_B);
    add("markdown.italic", tr("Italic"), C | Qt::Key_I);
    add("markdown.link", tr("Link"), C | Qt::Key_K);

    group = tr("Terminal");
    add("terminal.copy", tr("Copy"), copyKey);
    add("terminal.paste", tr("Paste"), pasteKey);
    return out;
}

struct Bound { QPointer<QAction> action; QString id; };
QList<Bound> bound;

// Read once, since it is asked for with every key press.
QJsonObject &changes()
{
    static QString dir;
    static QJsonObject state;
    if (dir != Settings::dir()) { // only the tests change it
        dir = Settings::dir();
        state = Settings::pluginState()[kState].toObject();
    }
    return state;
}

QList<QKeySequence> allKeys(const Shortcuts::Command &command)
{
    if (changes().contains(command.id))
        return {QKeySequence::fromString(changes()[command.id].toString(), QKeySequence::PortableText)};
    QList<QKeySequence> out = {command.standard};
    if (!command.also.isEmpty())
        out << command.also;
    return out;
}

void apply()
{
    Settings::setPluginState(kState, changes());
    bound.removeIf([](const Bound &b) { return !b.action; });
    for (const Bound &b : std::as_const(bound))
        b.action->setShortcuts(allKeys(Shortcuts::command(b.id)));
}

// Where a command works: everywhere, or only in Markdown files or the terminal.
QStringView scope(const QString &id)
{
    const QStringView first = QStringView(id).left(id.indexOf(u'.'));
    return first == u"markdown" || first == u"terminal" ? first : QStringView();
}

} // namespace

namespace Shortcuts {

const QList<Command> &commands()
{
    static const QList<Command> all = makeCommands();
    return all;
}

const Command &command(const QString &id)
{
    static const QHash<QString, qsizetype> index = [] {
        QHash<QString, qsizetype> out;
        for (qsizetype i = 0; i < commands().size(); ++i)
            out.insert(commands()[i].id, i);
        return out;
    }();
    Q_ASSERT(index.contains(id));
    return commands()[index.value(id)];
}

QKeySequence keys(const QString &id)
{
    return allKeys(command(id)).first();
}

void setKeys(const QString &id, const QKeySequence &keys)
{
    if (keys == command(id).standard)
        changes().remove(id);
    else
        changes()[id] = keys.toString(QKeySequence::PortableText);
    apply();
}

void reset(const QString &id)
{
    changes().remove(id);
    apply();
}

void resetAll()
{
    changes() = {};
    apply();
}

bool isChanged(const QString &id)
{
    return changes().contains(id);
}

QString conflict(const QString &id, const QKeySequence &keys)
{
    if (keys.isEmpty())
        return {};
    for (const Command &other : commands())
        if (other.id != id && scope(other.id) == scope(id) && allKeys(other).contains(keys))
            return other.id;
    return {};
}

bool isUsable(const QKeySequence &keys)
{
    if (keys.count() != 1)
        return false;
    const Qt::Key key = keys[0].key();
    if (key >= Qt::Key_F1 && key <= Qt::Key_F35)
        return true;
    // Shift alone gives capital letters, and moves the cursor while selecting.
    return keys[0].keyboardModifiers() & (Qt::ControlModifier | Qt::AltModifier | Qt::MetaModifier);
}

void bind(QAction *action, const QString &id)
{
    action->setShortcuts(allKeys(command(id)));
    bound << Bound{action, id};
}

QAction *action(const QString &id, QObject *parent)
{
    auto *action = new QAction(command(id).name, parent);
    bind(action, id);
    return action;
}

void showInToolTip(QAction *action)
{
    const auto show = [action] {
        const QString keys = action->shortcut().toString(QKeySequence::NativeText);
        action->setToolTip(keys.isEmpty() ? action->text() : QStringLiteral("%1 (%2)").arg(action->text(), keys));
    };
    show();
    QObject::connect(action, &QAction::changed, action, show);
}

bool matches(const QKeyEvent *event, const QString &id)
{
    const QKeyCombination pressed(event->modifiers() & ~Qt::KeypadModifier, Qt::Key(event->key()));
    return event->key() != 0 && allKeys(command(id)).contains(QKeySequence(pressed));
}

QString find(const QKeyEvent *event)
{
    if (event->key() == 0 || event->key() == Qt::Key_unknown)
        return {};
    const QKeySequence pressed(QKeyCombination(event->modifiers() & ~Qt::KeypadModifier, Qt::Key(event->key())));
    for (const Command &command : commands())
        if (scope(command.id).isEmpty() && allKeys(command).contains(pressed))
            return command.id;
    return {};
}

} // namespace Shortcuts
