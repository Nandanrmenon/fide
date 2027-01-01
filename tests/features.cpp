#include "aboutdialog.h"
#include "accounts.h"
#include "agents.h"
#include "backups.h"
#include "intellisense.h"
#include "macstyle.h"
#include "snippets.h"
#include "chatpanel.h"
#include "clonedialog.h"
#include "codeeditor.h"
#include "welcomewindow.h"
#include "commitlist.h"
#include "debugger.h"
#include "debugpanel.h"
#include "diffview.h"
#include "editing.h"
#include "editorconfig.h"
#include "forge.h"
#include "gitpanel.h"
#include "listrows.h"
#include "historyview.h"
#include "linediff.h"
#include "mainwindow.h"
#include "outline.h"
#include "outputview.h"
#include "passwordstore.h"
#include "plugins.h"
#include "popuplist.h"
#include "preferencesdialog.h"
#include "project.h"
#include "publishdialog.h"
#include "tools.h"
#include "quickopen.h"
#include "releasenotes.h"
#include "runcontroller.h"
#include "settings.h"
#include "shortcuts.h"
#include "sidepanel.h"
#include "terminalview.h"
#include "testfinder.h"
#include "updates.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTcpServer>
#include <QTcpSocket>
#include <QAction>
#include <QApplication>
#include <QClipboard>
#include <QCheckBox>
#include <QComboBox>
#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QDirIterator>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QKeySequenceEdit>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPlainTextEdit>
#include <QProgressBar>
#include <QTabBar>
#include <QToolButton>
#include <QMessageBox>
#include <QProcess>
#include <QPushButton>
#include <QRandomGenerator>
#include <QSignalSpy>
#include <QScrollBar>
#include <QSplitter>
#include <QStandardPaths>
#include <QTabWidget>
#include <QTemporaryDir>
#include <QTest>
#include <QTextBlock>
#include <QTextBrowser>
#include <QToolBar>
#include <QTreeWidget>

// Tests of what makes the editor an IDE: editing, navigation, Git and debugging.
class Features : public QObject
{
    Q_OBJECT

    std::unique_ptr<QTemporaryDir> m_dir;

    QString path(const QString &name) const { return m_dir->filePath(name); }

    void write(const QString &name, const QByteArray &bytes = {})
    {
        QDir().mkpath(QFileInfo(path(name)).path());
        QFile file(path(name));
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write(bytes);
    }

    QByteArray read(const QString &name) const
    {
        QFile file(path(name));
        return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray("<unreadable>");
    }

    std::unique_ptr<CodeEditor> editor(const QString &name, const QByteArray &text)
    {
        write(name, text);
        auto out = std::make_unique<CodeEditor>(path(name));
        QString error;
        if (!out->load(&error))
            qFatal("%s", qPrintable(error));
        out->resize(600, 400);
        out->show();
        return out;
    }

    static void select(CodeEditor *editor, int from, int to)
    {
        QTextCursor cursor(editor->document());
        cursor.setPosition(from);
        cursor.setPosition(to, QTextCursor::KeepAnchor);
        editor->setTextCursor(cursor);
    }

    // Chooses an entry of the menus. Unlike a shortcut this works in a window that is not active.
    static QAction *entry(const MainWindow &window, const QString &command)
    {
        for (QAction *action : window.findChildren<QAction *>())
            if (action->text() == Shortcuts::command(command).name && action->shortcut() == Shortcuts::keys(command))
                return action;
        qFatal("no such entry");
    }

    std::unique_ptr<MainWindow> window()
    {
        auto out = std::make_unique<MainWindow>();
        out->setAttribute(Qt::WA_DeleteOnClose, false);
        out->show();
        out->activateWindow();
        out->openProject(path(QStringLiteral("p")));
        return out;
    }

private slots:
    void init()
    {
        m_dir = std::make_unique<QTemporaryDir>();
        Settings::setDirForTesting(path(QStringLiteral("config")));
        QDir().mkpath(path(QStringLiteral("p")));
        QStringList ids;
        for (const Plugin &plugin : Plugins::all())
            ids << plugin.id;
        Plugins::install(ids);
        MainWindow::languageServersEnabled = false;
    }

    // ---- Commands ----

    void commandScores()
    {
        const auto score = [](const char *query, const char *group, const char *name) {
            return commandScore(QString::fromLatin1(query), QString::fromLatin1(group), QString::fromLatin1(name));
        };
        QCOMPARE(score("", "Git", "Commit"), 0);
        QCOMPARE(score("com", "Git", "Commit"), 0);
        QCOMPARE(score("line", "Edit", "Move Line Up"), 1);
        QCOMPARE(score("git com", "Git", "Commit"), 2);
        QCOMPARE(score("line move", "Edit", "Move Line Up"), 2);
        QCOMPARE(score("mlu", "Edit", "Move Line Up"), 3);
        QCOMPARE(score("xyz", "Edit", "Move Line Up"), -1);
    }

    void commandPalette()
    {
        write(QStringLiteral("p/a.py"), "one\ntwo\n");
        const auto main = window();
        CodeEditor *editor = main->openFile(path(QStringLiteral("p/a.py")));
        editor->setFocus();
        editor->setCursorPosition({0, 0});
        entry(*main, QStringLiteral("view.commands"))->trigger();
        auto *open = main->findChild<QuickOpen *>();
        auto *query = open->findChild<QLineEdit *>();
        auto *list = open->findChild<PopupList *>();
        QVERIFY(open->isVisible());
        QCOMPARE(query->text(), QStringLiteral(">"));
        QVERIFY(list->texts().size() > 40);
        QVERIFY(list->texts().contains(QStringLiteral("Edit: Duplicate Line")));
        QVERIFY(!list->texts().contains(QStringLiteral("Debug: Step Over"))); // nothing is paused

        // The editor has the keyboard again before the command runs, which this one needs.
        QTRY_VERIFY(main->isActiveWindow());
        query->setText(QStringLiteral(">dupl"));
        QCOMPARE(list->texts().first(), QStringLiteral("Edit: Duplicate Line"));
        QTest::keyClick(query, Qt::Key_Return);
        QVERIFY(!open->isVisible());
        QVERIFY(editor->hasFocus());
        QCOMPARE(editor->text(), QStringLiteral("one\none\ntwo\n"));

        // What was used last comes first.
        entry(*main, QStringLiteral("view.commands"))->trigger();
        QCOMPARE(list->texts().first(), QStringLiteral("Edit: Duplicate Line"));
        query->setText(QStringLiteral(">no such thing"));
        QCOMPARE(list->texts(), QStringList{QStringLiteral("No command fits")});
        QTest::keyClick(query, Qt::Key_Return);
        QVERIFY(open->isVisible());
        QTest::keyClick(query, Qt::Key_Escape);
        QVERIFY(!open->isVisible());
    }

    // ---- The same name ----

    void sameNames()
    {
        const auto text = editor(QStringLiteral("a.py"), "total = 1\nsubtotal = total  # total\nprint('total', total)\nreturn 5\n");
        const auto at = [&](QPoint position) {
            text->setCursorPosition(position);
            QTest::qWait(600); // well beyond its delay, as some computers are slow
            return text->samePlaces();
        };
        // Not in other words, comments or strings.
        const CodeEditor::Places places = {{0, 5}, {21, 5}, {51, 5}};
        QCOMPARE(at({2, 0}), places);
        QCOMPARE(at({5, 0}), places); // just behind it
        QVERIFY(at({3, 3}).isEmpty()); // a keyword
        QVERIFY(at({2, 1}).isEmpty()); // only there once
        QVERIFY(at({8, 3}).isEmpty()); // a number
        QCOMPARE(at({2, 0}), places);
        QTest::keyClicks(text.get(), QStringLiteral("x"));
        QVERIFY(text->samePlaces().isEmpty()); // while typing

        // A server knows better, and what it says too late does not count.
        std::function<void(const CodeEditor::Places &)> answer;
        text->askForPlaces = [&](QPoint, const std::function<void(const CodeEditor::Places &)> &done) {
            answer = done;
            return true;
        };
        QVERIFY(at({8, 2}).isEmpty());
        QVERIFY(at({17, 2}).isEmpty());
        QVERIFY(answer);
        const auto late = answer;
        text->setCursorPosition({17, 2});
        late({{0, 3}, {10, 3}});
        QCOMPARE(text->samePlaces(), (CodeEditor::Places{{0, 3}, {10, 3}}));
        text->setCursorPosition({0, 4});
        QTest::qWait(600);
        late({{0, 3}, {10, 3}});
        QVERIFY(text->samePlaces().isEmpty());

        Settings::setSameNames(false);
        text->askForPlaces = nullptr;
        text->applySettings(Settings::editor());
        QVERIFY(at({17, 1}).isEmpty());
    }

    // ---- Snippets ----

    void snippetWords()
    {
        const QString python = QStringLiteral("python");
        Snippets::save({{QStringLiteral("for"), {}, QStringLiteral("any")}, {QStringLiteral("for"), python, QStringLiteral("own")},
                        {QStringLiteral("xfor"), {}, QStringLiteral("long")}, {QStringLiteral("!"), {}, QStringLiteral("mark")},
                        {QStringLiteral("no"), QStringLiteral("dart"), QStringLiteral("other")}, {QStringLiteral("empty"), {}, {}}});
        QCOMPARE(Snippets::all().size(), 6);
        const auto text = [&](const char *before) { return Snippets::before(QString::fromLatin1(before), python).text; };
        QCOMPARE(text("  for"), QStringLiteral("own"));
        QCOMPARE(text("xfor"), QStringLiteral("long"));
        QCOMPARE(text("before"), QString()); // the end of another word
        QCOMPARE(text("a!"), QStringLiteral("mark"));
        QCOMPARE(text("no"), QString());
        QCOMPARE(text("empty"), QString());
        QCOMPARE(text(""), QString());
        QCOMPARE(Snippets::before(QStringLiteral("for"), QStringLiteral("go")).text, QStringLiteral("any"));
    }

    void snippetsInTheEditor()
    {
        Snippets::save({{QStringLiteral("fn"), {}, QStringLiteral("def ${1:name}($2):\n\t$0\n")}, {QStringLiteral("hi"), {}, QStringLiteral("hello")}});
        const auto text = editor(QStringLiteral("a.py"), "    fn");
        text->setCursorPosition({6, 0});
        const auto tab = [&] { QTest::keyClick(text.get(), Qt::Key_Tab); };
        const QString step(text->settings().tabWidth, u' ');
        tab();
        QCOMPARE(text->text(), QStringLiteral("    def name():\n    %1\n    ").arg(step));
        QCOMPARE(text->textCursor().selectedText(), QStringLiteral("name"));
        QTest::keyClicks(text.get(), QStringLiteral("run"));
        tab();
        QTest::keyClicks(text.get(), QStringLiteral("a, b"));
        QVERIFY(text->text().startsWith(QStringLiteral("    def run(a, b):\n")));
        tab();
        QCOMPARE(text->cursorPosition(), QPoint(4 + int(step.size()), 1));
        QVERIFY(!text->isInSnippet());
        tab(); // is a normal one again
        QCOMPARE(text->cursorPosition(), QPoint(4 + 2 * int(step.size()), 1));

        // One step back takes the whole snippet away, and leaving it ends it.
        text->setPlainText(QStringLiteral("fn\nx"));
        text->setCursorPosition({2, 0});
        tab();
        QVERIFY(text->isInSnippet());
        text->undo();
        QCOMPARE(text->text(), QStringLiteral("fn\nx"));
        text->setCursorPosition({2, 0});
        tab();
        text->setCursorPosition({1, 3});
        QCOMPARE(text->textCursor().block().text(), QStringLiteral("x"));
        tab();
        QVERIFY(!text->isInSnippet());
        QVERIFY(text->textCursor().block().text().startsWith(QStringLiteral("x ")));
        text->setPlainText(QStringLiteral("fn"));
        text->setCursorPosition({2, 0});
        tab();
        QTest::keyClick(text.get(), Qt::Key_Escape);
        QVERIFY(!text->isInSnippet());

        text->setPlainText(QStringLiteral("say hi"));
        text->setCursorPosition({6, 0});
        tab();
        QCOMPARE(text->text(), QStringLiteral("say hello"));
        QCOMPARE(text->cursorPosition(), QPoint(9, 0));
    }

    void snippetPreferences()
    {
        PreferencesDialog dialog;
        auto *list = dialog.findChild<QTreeWidget *>(QStringLiteral("snippets"));
        auto *word = dialog.findChild<QLineEdit *>(QStringLiteral("snippetWord"));
        auto *language = dialog.findChild<QComboBox *>(QStringLiteral("snippetLanguage"));
        auto *text = dialog.findChild<QPlainTextEdit *>(QStringLiteral("snippetText"));
        QVERIFY(!word->isEnabled());
        dialog.findChild<QPushButton *>(QStringLiteral("snippetAdd"))->click();
        QVERIFY(word->isEnabled());
        QTest::keyClicks(word, QStringLiteral("my word"));
        language->setCurrentIndex(language->findData(QStringLiteral("python")));
        text->setPlainText(QStringLiteral("a\n\tb"));
        QCOMPARE(Snippets::all().size(), 1);
        QCOMPARE(Snippets::all()[0].word, QStringLiteral("myword"));
        QCOMPARE(Snippets::all()[0].language, QStringLiteral("python"));
        QCOMPARE(Snippets::all()[0].text, QStringLiteral("a\n\tb"));

        PreferencesDialog again;
        QCOMPARE(again.findChild<QPlainTextEdit *>(QStringLiteral("snippetText"))->toPlainText(), QStringLiteral("a\n\tb"));
        QCOMPARE(Snippets::all().size(), 1); // looking changes nothing
        dialog.findChild<QPushButton *>(QStringLiteral("snippetRemove"))->click();
        QVERIFY(Snippets::all().isEmpty());
        QCOMPARE(list->topLevelItemCount(), 0);
        QVERIFY(!text->isEnabled());
    }

    // ---- Hints ----

    void hints()
    {
        const auto text = editor(QStringLiteral("a.py"), "a = f(1, 2)\nb = 2\n");
        const auto x = [&](int column, int line = 0) {
            QTextCursor cursor(text->document());
            cursor.setPosition(text->positionAt({column, line}));
            return text->cursorRect(cursor).left();
        };
        const int before = x(1), after = x(11), other = x(5, 1);
        QSignalSpy changed(text->document(), &QTextDocument::contentsChanged);
        text->setHints({{{9, 0}, QStringLiteral("y:")}, {{1, 0}, QStringLiteral(": int")}, {{6, 0}, QStringLiteral("x:")},
                        {{0, 1}, QStringLiteral("nowhere")}, {{99, 1}, QStringLiteral("nowhere")}, {{0, 9}, QStringLiteral("nowhere")}});
        QCOMPARE(text->hints().size(), 3);
        QCOMPARE(text->hints()[0].text, QStringLiteral(": int"));
        QVERIFY(x(1) > before + 20); // there is room for them
        QVERIFY(x(11) > after + 60);
        QCOMPARE(x(5, 1), other);
        // The file has not changed.
        QCOMPARE(text->text(), QStringLiteral("a = f(1, 2)\nb = 2\n"));
        QCOMPARE(changed.count(), 0); // or the server would be asked again for ever
        QVERIFY(!text->document()->isModified());

        // They move with the text.
        text->setCursorPosition({0, 0});
        QTest::keyClicks(text.get(), QStringLiteral("zz"));
        QCOMPARE(text->hints()[0].position, QPoint(3, 0));
        QTest::keyClick(text.get(), Qt::Key_Return);
        QCOMPARE(text->hints()[1].position, QPoint(6, 1));
        QVERIFY(!text->grab().isNull());
        text->selectAll();
        QTest::keyClick(text.get(), Qt::Key_Delete);
        QVERIFY(!text->grab().isNull());

        text->setPlainText(QStringLiteral("a = f(1, 2)\n"));
        text->setHints({{{1, 0}, QStringLiteral(": int")}});
        QVERIFY(x(1) > before + 20);
        Settings::setHints(false);
        text->applySettings(Settings::editor());
        QVERIFY(text->hints().isEmpty());
        QCOMPARE(x(1), before);
    }

    void hintsAndNamesFromTheServer()
    {
        if (Tools::find(QStringLiteral("dart")).isEmpty())
            QSKIP("needs the Dart SDK");
        write(QStringLiteral("p/pubspec.yaml"), "name: p\nenvironment:\n  sdk: ^3.0.0\n");
        write(QStringLiteral("p/lib/a.dart"), "void f(int size) {}\n\nvoid main() {\n  final size = 5;\n  f(size + 1);\n}\n");
        MainWindow::languageServersEnabled = true;
        const auto main = window();
        CodeEditor *editor = main->openFile(path(QStringLiteral("p/lib/a.dart")));
        const auto has = [&](QPoint position, const QString &text) {
            const QList<Hint> hints = editor->hints();
            return std::any_of(hints.cbegin(), hints.cend(), [&](const Hint &hint) { return hint.position == position && hint.text.contains(text); });
        };
        QTRY_VERIFY_WITH_TIMEOUT(has({8, 3}, QStringLiteral("int")) && has({4, 4}, QStringLiteral("size")), 30000);
        editor->setCursorPosition({10, 3});
        // Not the parameter, which has the same name.
        QTRY_COMPARE_WITH_TIMEOUT(editor->samePlaces().size(), 2, 10000);
        QCOMPARE(editor->pointAt(editor->samePlaces()[0].first).y(), 3);
        QCOMPARE(editor->pointAt(editor->samePlaces()[1].first).y(), 4);

        // Off and on again from the menu.
        QAction *action = entry(*main, QStringLiteral("view.hints"));
        QVERIFY(action->isChecked());
        action->trigger();
        QVERIFY(editor->hints().isEmpty());
        action->trigger();
        QTRY_VERIFY_WITH_TIMEOUT(!editor->hints().isEmpty(), 10000);

        // The user's snippets are in the list too.
        Snippets::save({{QStringLiteral("zebra"), {}, QStringLiteral("stripes($1)")}});
        editor->setFocus();
        editor->setCursorPosition({14, 4});
        QTest::keyClick(editor, Qt::Key_Return);
        QTest::keyClicks(editor, QStringLiteral("zeb"));
        const auto popup = [&]() -> PopupList * {
            for (PopupList *list : main->findChildren<PopupList *>())
                if (list->isVisible())
                    return list;
            return nullptr;
        };
        QTRY_VERIFY_WITH_TIMEOUT(popup() && popup()->texts().contains(QStringLiteral("zebra")), 10000);
        QTest::keyClick(editor, Qt::Key_Return);
        QVERIFY(editor->text().contains(QStringLiteral("  stripes()\n")));
    }

    // ---- The style for macOS ----

    void macStyle()
    {
        write(QStringLiteral("p/a.py"), "x\n");
        const auto main = window();
        main->openFile(path(QStringLiteral("p/a.py")));
        MacStyle style;
        const QList<QWidget *> all = main->findChildren<QWidget *>();
        for (QWidget *widget : all)
            widget->setStyle(&style);
        QVERIFY(!main->grab().isNull());
        for (QWidget *widget : all)
            widget->setStyle(nullptr);

        // What is selected stays readable with every accent color.
        QCOMPARE(MacStyle::colors(true, Qt::yellow).color(QPalette::HighlightedText), QColor(Qt::black));
        QCOMPARE(MacStyle::colors(true, Qt::darkBlue).color(QPalette::HighlightedText), QColor(Qt::white));
        QVERIFY(MacStyle::colors(true, {}).color(QPalette::Window).lightness() < 128);
        QVERIFY(MacStyle::colors(false, {}).color(QPalette::Window).lightness() > 128);
    }

    // ---- Shortcuts ----

    void shortcutDefaults()
    {
        // No two commands may have the same keys, and names lead to one command.
        QSet<QString> ids;
        for (const Shortcuts::Command &command : Shortcuts::commands()) {
            QVERIFY2(!ids.contains(command.id), qPrintable(command.id));
            ids << command.id;
            QVERIFY2(Shortcuts::conflict(command.id, command.standard).isEmpty(), qPrintable(command.id));
            QVERIFY2(Shortcuts::conflict(command.id, command.also).isEmpty(), qPrintable(command.id));
            QVERIFY2(command.standard.isEmpty() || Shortcuts::isUsable(command.standard), qPrintable(command.id));
        }
    }

    void shortcutChangesReachAllWindows()
    {
        const auto one = window(), two = window();
        const QString id = QStringLiteral("file.save");
        QAction *first = entry(*one, id), *second = entry(*two, id);
        Shortcuts::setKeys(id, QKeySequence(Qt::ALT | Qt::Key_S));
        QCOMPARE(first->shortcut(), QKeySequence(Qt::ALT | Qt::Key_S));
        QCOMPARE(second->shortcut(), QKeySequence(Qt::ALT | Qt::Key_S));
        QCOMPARE(Settings::pluginState()[u"shortcuts"][id].toString(), QStringLiteral("Alt+S"));
        Shortcuts::setKeys(id, {});
        QVERIFY(first->shortcut().isEmpty());
        QVERIFY(Shortcuts::isChanged(id));
        Shortcuts::reset(id);
        QCOMPARE(first->shortcut(), QKeySequence(Qt::CTRL | Qt::Key_S));
        QVERIFY(!Shortcuts::isChanged(id));
        // The keys used until then still work with two sets.
        QCOMPARE(entry(*one, QStringLiteral("view.zoomIn"))->shortcuts().size(), 2);
    }

    void shortcutPreferences()
    {
        PreferencesDialog dialog;
        auto *list = dialog.findChild<QTreeWidget *>(QStringLiteral("shortcuts"));
        auto *keys = dialog.findChild<QKeySequenceEdit *>(QStringLiteral("shortcutKeys"));
        auto *take = dialog.findChild<QPushButton *>(QStringLiteral("shortcutTake"));
        const auto choose = [list](const QString &id) {
            for (QTreeWidgetItemIterator it(list); *it; ++it)
                if ((*it)->data(0, Qt::UserRole).toString() == id)
                    list->setCurrentItem(*it);
        };
        const QString id = QStringLiteral("edit.duplicateLine"), comment = QStringLiteral("code.comment");
        QVERIFY(!keys->isEnabled());
        choose(id);
        QCOMPARE(keys->keySequence(), Shortcuts::keys(id));
        keys->setKeySequence(QKeySequence(Qt::ALT | Qt::Key_D));
        QCOMPARE(Shortcuts::keys(id), QKeySequence(Qt::ALT | Qt::Key_D));
        QCOMPARE(list->currentItem()->text(1), QKeySequence(Qt::ALT | Qt::Key_D).toString(QKeySequence::NativeText));
        // A letter alone would make it impossible to type it.
        keys->setKeySequence(QKeySequence(Qt::Key_D));
        QCOMPARE(Shortcuts::keys(id), QKeySequence(Qt::ALT | Qt::Key_D));
        // Keys of another command are only taken if the user says so.
        keys->setKeySequence(Shortcuts::keys(comment));
        QVERIFY(!take->isHidden());
        QCOMPARE(Shortcuts::keys(id), QKeySequence(Qt::ALT | Qt::Key_D));
        take->click();
        QCOMPARE(Shortcuts::keys(id), QKeySequence(Qt::CTRL | Qt::Key_Slash));
        QVERIFY(Shortcuts::keys(comment).isEmpty());
        // Resetting the comment command would clash now.
        choose(comment);
        dialog.findChild<QPushButton *>(QStringLiteral("shortcutReset"))->click();
        QVERIFY(Shortcuts::keys(comment).isEmpty());
        QVERIFY(!take->isHidden());
        dialog.findChild<QPushButton *>(QStringLiteral("shortcutResetAll"))->click();
        QVERIFY(!Shortcuts::isChanged(id) && !Shortcuts::isChanged(comment));
    }

    void editorObeysShortcuts()
    {
        const auto e = editor(QStringLiteral("a.cpp"), "one\n");
        e->selectAll();
        QApplication::clipboard()->setText(QStringLiteral("x"));
        Shortcuts::setKeys(QStringLiteral("edit.copy"), QKeySequence(Qt::ALT | Qt::Key_C));
        QTest::keyClick(e.get(), Qt::Key_C, Qt::ControlModifier);
        QCOMPARE(QApplication::clipboard()->text(), QStringLiteral("x"));
        QTest::keyClick(e.get(), Qt::Key_C, Qt::AltModifier);
        QCOMPARE(QApplication::clipboard()->text(), QStringLiteral("one\n"));
        // Keys that Qt uses for editing go to the menus if a command has them.
        Shortcuts::setKeys(QStringLiteral("view.panel"), QKeySequence(Qt::CTRL | Qt::Key_Right));
        QKeyEvent press(QEvent::ShortcutOverride, Qt::Key_Right, Qt::ControlModifier);
        press.ignore();
        QApplication::sendEvent(e.get(), &press);
        QVERIFY(!press.isAccepted());
    }

    // ---- Editing ----

    void pairs_data()
    {
        QTest::addColumn<QString>("file");
        QTest::addColumn<QString>("before"); // | is the cursor
        QTest::addColumn<QString>("typed");
        QTest::addColumn<QString>("after");
        const QString cpp = QStringLiteral("a.cpp"), py = QStringLiteral("a.py"), rs = QStringLiteral("a.rs"),
                      txt = QStringLiteral("a.txt");
        const auto row = [](const char *name, const QString &file, const char *before, const char *typed, const char *after) {
            QTest::newRow(name) << file << QString::fromUtf8(before) << QString::fromUtf8(typed) << QString::fromUtf8(after);
        };
        row("bracket", cpp, "f|", "(", "f(|)");
        row("over", cpp, "f|", "(a)", "f(a)|");
        row("nested", cpp, "|", "([1]);", "([1]);|");
        row("own closer stays", cpp, "f(|)", ")", "f()|)");
        row("before a word", cpp, "|word", "(", "(|word");
        row("quote", cpp, "x = |;", "\"hi\"", "x = \"hi\"|;");
        row("apostrophe in a word", cpp, "don|", "'", "don'|");
        row("in a comment", cpp, "// it|", " '", "// it '|");
        row("end of a string", cpp, "\"abc|", "\"", "\"abc\"|");
        row("prefix", py, "f|", "\"", "f\"|\"");
        row("three quotes", py, "|", "\"\"\"", "\"\"\"|");
        row("lifetime", rs, "&|", "'", "&'|");
        row("prose", txt, "|", "'", "'|");
        row("backspace", cpp, "f(|)", "\b", "f|");
        row("backspace elsewhere", cpp, "f(|x)", "\b", "f|x)");
    }

    void pairs()
    {
        QFETCH(const QString, file);
        QFETCH(QString, before);
        QFETCH(const QString, typed);
        QFETCH(const QString, after);
        const int at = int(before.indexOf(u'|'));
        const auto e = editor(file, before.remove(at, 1).toUtf8());
        select(e.get(), at, at);
        for (const QChar c : typed)
            c == u'\b' ? QTest::keyClick(e.get(), Qt::Key_Backspace) : QTest::keyClicks(e.get(), QString(c));
        QCOMPARE(e->text().insert(e->textCursor().position(), u'|'), after);
    }

    void surround()
    {
        const auto e = editor(QStringLiteral("a.cpp"), "one two");
        select(e.get(), 0, 3);
        QTest::keyClicks(e.get(), QStringLiteral("("));
        QCOMPARE(e->text(), QStringLiteral("(one) two"));
        QCOMPARE(e->textCursor().selectedText(), QStringLiteral("one"));
        e->undo();
        QCOMPARE(e->text(), QStringLiteral("one two"));
        Settings::setAutoClose(false);
        e->applySettings(Settings::editor());
        select(e.get(), 0, 3);
        QTest::keyClicks(e.get(), QStringLiteral("("));
        QCOMPARE(e->text(), QStringLiteral("( two"));
    }

    void matchingBracket()
    {
        const auto e = editor(QStringLiteral("a.cpp"), "f(a, \")\", [b]) // )\n{\n  x\n}\n");
        QTextDocument *d = e->document();
        QCOMPARE(Editing::matchingBracket(d, 1), 13);
        QCOMPARE(Editing::matchingBracket(d, 13), 1);
        QCOMPARE(Editing::matchingBracket(d, 10), 12);
        const int brace = int(e->text().indexOf(u'{'));
        QCOMPARE(Editing::matchingBracket(d, brace), int(e->text().indexOf(u'}')));
        QCOMPARE(Editing::matchingBracket(d, 0), -1);
        QCOMPARE(Editing::matchingBracket(d, d->characterCount()), -1);
    }

    void lines()
    {
        const auto e = editor(QStringLiteral("a.txt"), "one\ntwo\nthree");
        e->setCursorPosition({1, 0});
        e->duplicateLines();
        QCOMPARE(e->text(), QStringLiteral("one\none\ntwo\nthree"));
        QCOMPARE(e->cursorPosition(), QPoint(1, 1));
        e->moveLines(true);
        e->moveLines(true);
        QCOMPARE(e->text(), QStringLiteral("one\ntwo\nthree\none"));
        QCOMPARE(e->cursorPosition(), QPoint(1, 3));
        e->moveLines(true); // there is nothing below
        QCOMPARE(e->cursorPosition(), QPoint(1, 3));
        select(e.get(), 5, 10); // from "two" to "three"
        e->moveLines(false);
        QCOMPARE(e->text(), QStringLiteral("two\nthree\none\none"));
        QCOMPARE(e->textCursor().selectedText().size(), 5);
        e->deleteLines();
        QCOMPARE(e->text(), QStringLiteral("one\none"));
        e->setCursorPosition({2, 1});
        e->deleteLines();
        QCOMPARE(e->text(), QStringLiteral("one"));
        e->deleteLines();
        QCOMPARE(e->text(), QString());
        for (int i = 0; i < 8; ++i)
            e->undo();
        QCOMPARE(e->text(), QStringLiteral("one\ntwo\nthree"));
    }

    void severalCursors()
    {
        const auto e = editor(QStringLiteral("a.cpp"), "foo bar\nfoo foo\nfood\n");
        e->setCursorPosition({1, 0});
        e->selectNextMatch(); // the word first
        QCOMPARE(e->textCursor().selectedText(), QStringLiteral("foo"));
        QVERIFY(!e->hasSeveralCursors());
        e->selectNextMatch();
        e->selectNextMatch();
        QTest::keyClicks(e.get(), QStringLiteral("ab"));
        QCOMPARE(e->text(), QStringLiteral("ab bar\nab ab\nfood\n"));
        QTest::keyClicks(e.get(), QStringLiteral("("));
        QCOMPARE(e->text(), QStringLiteral("ab() bar\nab() ab()\nfood\n"));
        QTest::keyClicks(e.get(), QStringLiteral("1)"));
        QCOMPARE(e->text(), QStringLiteral("ab(1) bar\nab(1) ab(1)\nfood\n"));
        for (int i = 0; i < 3; ++i)
            QTest::keyClick(e.get(), Qt::Key_Backspace);
        QCOMPARE(e->text(), QStringLiteral("ab bar\nab ab\nfood\n"));
        QTest::keyClick(e.get(), Qt::Key_Left, Qt::ShiftModifier);
        QTest::keyClick(e.get(), Qt::Key_X, Qt::ControlModifier);
        QCOMPARE(e->text(), QStringLiteral("a bar\na a\nfood\n"));
        QCOMPARE(QApplication::clipboard()->text(), QStringLiteral("b\nb\nb"));
        QApplication::clipboard()->setText(QStringLiteral("1\n2\n3"));
        QTest::keyClick(e.get(), Qt::Key_V, Qt::ControlModifier);
        QCOMPARE(e->text(), QStringLiteral("a1 bar\na2 a3\nfood\n"));
        QTest::keyClick(e.get(), Qt::Key_Return);
        QCOMPARE(e->text(), QStringLiteral("a1\n bar\na2\n a3\n \nfood\n"));
        QTest::keyClick(e.get(), Qt::Key_Z, Qt::ControlModifier); // one step for all of them
        QCOMPARE(e->text(), QStringLiteral("a1 bar\na2 a3\nfood\n"));
        QVERIFY(!e->hasSeveralCursors());
    }

    void cursorsMeet()
    {
        const auto e = editor(QStringLiteral("a.txt"), "abc\nabc\nabc");
        e->setCursorPosition({3, 0});
        e->addCursor(true);
        e->addCursor(true);
        e->addCursor(true); // the last line has one already
        QTest::keyClicks(e.get(), QStringLiteral("!"));
        QCOMPARE(e->text(), QStringLiteral("abc!\nabc!\nabc!"));
        QTest::keyClick(e.get(), Qt::Key_Home, Qt::ControlModifier);
        QVERIFY(!e->hasSeveralCursors());
        // Two in one line that end up at its start.
        e->setCursorPosition({1, 0});
        const QPoint there = e->cursorRect([&] { QTextCursor c(e->document()); c.setPosition(3); return c; }()).center();
        QTest::mouseClick(e->viewport(), Qt::LeftButton, Qt::AltModifier, there);
        QVERIFY(e->hasSeveralCursors());
        QTest::keyClick(e.get(), Qt::Key_Home);
        QVERIFY(!e->hasSeveralCursors());
        QTest::keyClicks(e.get(), QStringLiteral("-"));
        QCOMPARE(e->text(), QStringLiteral("-abc!\nabc!\nabc!"));
        e->setCursorPosition({1, 0});
        e->selectAllMatches();
        QTest::keyClicks(e.get(), QStringLiteral("z"));
        QCOMPARE(e->text(), QStringLiteral("-z!\nz!\nz!"));
        QTest::keyClick(e.get(), Qt::Key_Escape);
        QVERIFY(!e->hasSeveralCursors());
    }

    void zoom()
    {
        write(QStringLiteral("p/a.txt"), "x");
        const auto w = window();
        CodeEditor *e = w->openFile(path(QStringLiteral("p/a.txt")));
        const int size = e->font().pointSize();
        entry(*w, QStringLiteral("view.zoomIn"))->trigger();
        entry(*w, QStringLiteral("view.zoomIn"))->trigger();
        QCOMPARE(e->font().pointSize(), size + 2);
        QCOMPARE(Settings::editorFont().pointSize(), size); // the preferences keep the normal size
        entry(*w, QStringLiteral("view.zoomOut"))->trigger();
        QCOMPARE(e->font().pointSize(), size + 1);
        entry(*w, QStringLiteral("view.zoomReset"))->trigger();
        QCOMPARE(e->font().pointSize(), size);
        for (int i = 0; i < 60; ++i)
            entry(*w, QStringLiteral("view.zoomOut"))->trigger();
        QCOMPARE(e->font().pointSize(), 6);
        entry(*w, QStringLiteral("view.zoomIn"))->trigger();
        QCOMPARE(e->font().pointSize(), 7);
    }

    void reopenTab()
    {
        write(QStringLiteral("p/a.txt"), "1\n2\n3");
        write(QStringLiteral("p/b.txt"), "b");
        const auto w = window();
        w->openFile(path(QStringLiteral("p/a.txt")))->setCursorPosition({1, 2});
        w->openFile(path(QStringLiteral("p/b.txt")));
        entry(*w, QStringLiteral("file.closeTab"))->trigger();
        entry(*w, QStringLiteral("file.closeTab"))->trigger();
        QVERIFY(!w->currentEditor());
        entry(*w, QStringLiteral("file.reopenTab"))->trigger();
        QCOMPARE(w->currentEditor()->path(), path(QStringLiteral("p/a.txt")));
        QCOMPARE(w->currentEditor()->cursorPosition(), QPoint(1, 2));
        QFile::remove(path(QStringLiteral("p/b.txt")));
        entry(*w, QStringLiteral("file.reopenTab"))->trigger(); // it is gone
        QCOMPARE(w->currentEditor()->path(), path(QStringLiteral("p/a.txt")));
    }

    // ---- Finding the way ----

    void foldRanges()
    {
        const auto e = editor(QStringLiteral("a.cpp"),
                              "namespace x {\nint a;\n\nvoid f()\n{\n    if (a) {\n        b(\")\");\n    }\n#if X\n    c();\n#endif\n}\n}\nend\n");
        const auto last = [&](int line) {
            const QTextBlock end = Editing::foldEnd(e->document()->findBlockByNumber(line), 4);
            return end.isValid() ? end.blockNumber() : -1;
        };
        QCOMPARE(last(0), 11); // to its bracket, though nothing is indented
        QCOMPARE(last(1), -1);
        QCOMPARE(last(4), 10); // past the #if in the first column
        QCOMPARE(last(5), 6);
        const auto py = editor(QStringLiteral("a.py"), "def f():\n    a\n\n    b\n\nc\n");
        QCOMPARE(Editing::foldEnd(py->document()->begin(), 4).blockNumber(), 3);
    }

    void folding()
    {
        const auto e = editor(QStringLiteral("a.py"), "def f():\n    if a:\n        b\n    c\nd\ne\n");
        const auto visible = [&] {
            QString out;
            for (QTextBlock b = e->document()->begin(); b.isValid(); b = b.next())
                out += b.isVisible() ? u'+' : u'-';
            return out;
        };
        e->setCursorPosition({3, 2});
        e->foldHere(); // the innermost one around the cursor
        QCOMPARE(visible(), QStringLiteral("++-++++"));
        QCOMPARE(e->cursorPosition(), QPoint(9, 1));
        QTest::keyClick(e.get(), Qt::Key_Down); // passes over what is hidden
        QCOMPARE(e->cursorPosition().y(), 3);
        QCOMPARE(visible(), QStringLiteral("++-++++"));
        QTest::keyClick(e.get(), Qt::Key_Up);
        QCOMPARE(e->cursorPosition().y(), 1);
        e->toggleFold(e->document()->begin());
        QCOMPARE(visible(), QStringLiteral("+---+++"));
        QCOMPARE(e->cursorPosition().y(), 0);
        e->toggleFold(e->document()->begin()); // the inner one is still folded
        QCOMPARE(visible(), QStringLiteral("++-++++"));
        e->foldAll();
        QCOMPARE(visible(), QStringLiteral("+---+++"));
        QCOMPARE(e->verticalScrollBar()->maximum(), 0);
        e->grab();
        e->setCursorPosition({0, 2}); // as going to a definition does
        QCOMPARE(visible(), QStringLiteral("+++++++"));
        e->foldAll();
        e->setCursorPosition({0, 4});
        QTest::keyClicks(e.get(), QStringLiteral("x"));
        QCOMPARE(visible(), QStringLiteral("+---+++"));
        QCOMPARE(e->text(), QStringLiteral("def f():\n    if a:\n        b\n    c\nxd\ne\n"));
        // A line that has nothing to fold any longer shows everything.
        QTextCursor edit(e->document());
        edit.insertText(QStringLiteral("                "));
        QCOMPARE(visible(), QStringLiteral("++-++++"));
        // With the mouse, right of the numbers.
        e->undo();
        QTest::mouseClick(e->findChild<QWidget *>(QStringLiteral("gutter")), Qt::LeftButton, {}, {e->gutterWidth() - 6, 8});
        QVERIFY(visible().startsWith(QStringLiteral("+-")));
    }

    void panelsOnBothSides()
    {
        write(QStringLiteral("p/a.md"), "# One\n\n# Two\n");
        auto w = window();
        w->openFile(path(QStringLiteral("p/a.md")));
        auto *outline = w->findChild<Outline *>();
        auto *right = w->findChild<SidePanel *>();
        QVERIFY(right->isAncestorOf(outline));
        QTRY_COMPARE(outline->topLevelItemCount(), 2);

        // Icons on the tabs, with the names in the tool tips.
        auto *tabs = qobject_cast<QTabWidget *>(qobject_cast<QSplitter *>(right->parentWidget())->widget(0));
        QStringList names;
        for (const QTabWidget *side : {tabs, static_cast<QTabWidget *>(right)})
            for (int i = 0; i < side->count(); ++i) {
                QVERIFY(side->tabText(i).isEmpty() && !side->tabIcon(i).isNull());
                names << side->tabToolTip(i);
            }
        QCOMPARE(names, QStringList({"Files", "Git", "Search", "Outline", "Chat"}));

        // The buttons are at both ends of the bar.
        QAction *leftAction = entry(*w, QStringLiteral("view.sidebar")), *rightAction = entry(*w, QStringLiteral("view.rightPanel"));
        const QList<QAction *> bar = w->findChild<RunController *>()->toolBar()->actions();
        QCOMPARE(bar.first(), leftAction);
        QCOMPARE(bar.last(), rightAction);
        auto *splitter = qobject_cast<QSplitter *>(right->parentWidget());
        QWidget *left = splitter->widget(0);
        QVERIFY(leftAction->isChecked() && rightAction->isChecked());
        QVERIFY(SidePanel::widthOf(left) > 150 && SidePanel::widthOf(right) > 150);

        const int width = SidePanel::widthOf(right);
        rightAction->trigger();
        QVERIFY(right->isHidden() && !rightAction->isChecked() && leftAction->isChecked());
        rightAction->trigger();
        QVERIFY(!right->isHidden() && rightAction->isChecked());
        QVERIFY(qAbs(SidePanel::widthOf(right) - width) < 20);

        // Dragged shut, one click brings it back.
        SidePanel::setWidthOf(right, 0);
        emit splitter->splitterMoved(0, 2);
        QVERIFY(!rightAction->isChecked());
        rightAction->trigger();
        QVERIFY(rightAction->isChecked() && SidePanel::widthOf(right) >= 200);

        // What needs a panel shows it, and the button follows.
        leftAction->trigger();
        QVERIFY(left->isHidden());
        entry(*w, QStringLiteral("edit.findInFiles"))->trigger();
        QVERIFY(SidePanel::widthOf(left) >= 200 && leftAction->isChecked());

        // Another project closes the panels of plugins, but not the outline.
        QDir().mkpath(path(QStringLiteral("other")));
        right->setProject(path(QStringLiteral("other")));
        QVERIFY(right->isAncestorOf(outline));

        // The next window is as the user left this one.
        rightAction->trigger();
        w = window();
        QVERIFY(w->findChild<SidePanel *>()->isHidden());
        QVERIFY(!entry(*w, QStringLiteral("view.rightPanel"))->isChecked());
    }

    void pluginPagesGetMoreRoom()
    {
        const auto w = window();
        auto *right = w->findChild<SidePanel *>();
        const int width = SidePanel::widthOf(right);
        const int fixed = right->count();
        right->open(QStringLiteral("android-emulator"));
        if (right->count() == fixed)
            QSKIP("no emulator panel");
        QVERIFY(SidePanel::widthOf(right) >= 400);
        emit right->tabCloseRequested(fixed);
        QCOMPARE(right->count(), fixed);
        QVERIFY(qAbs(SidePanel::widthOf(right) - width) < 20);

        // If the user does not want the panel, it goes away again with the page.
        QAction *action = entry(*w, QStringLiteral("view.rightPanel"));
        action->trigger();
        right->open(QStringLiteral("android-emulator"));
        QVERIFY(SidePanel::widthOf(right) >= 400);
        QTRY_VERIFY(action->isChecked());
        emit right->tabCloseRequested(fixed);
        QVERIFY(right->isHidden());
        QTRY_VERIFY(!action->isChecked());
    }

    void markdownOutline()
    {
        const QList<Symbol> symbols = markdownSymbols(QStringLiteral("# A\ntext\n### B #\n```\n# no\n```\n## C\n"));
        QCOMPARE(symbols.size(), 3);
        QCOMPARE(symbols[1].name, QStringLiteral("B"));
        QCOMPARE(symbols[1].lastLine, 5);
        QCOMPARE(symbols[0].lastLine, 7);
        Outline outline;
        outline.setSymbols(symbols);
        QCOMPARE(outline.topLevelItemCount(), 1);
        QCOMPARE(outline.topLevelItem(0)->childCount(), 2); // though B skips a level
        outline.follow(4);
        QCOMPARE(outline.currentItem()->text(0), QStringLiteral("B"));
    }

    void dartSymbols()
    {
        if (QStandardPaths::findExecutable(QStringLiteral("dart")).isEmpty())
            QSKIP("dart is not installed");
        write(QStringLiteral("p/pubspec.yaml"), "name: p\nenvironment:\n  sdk: ^3.0.0\n");
        write(QStringLiteral("p/lib/a.dart"), "class Animal {\n  int legs = 4;\n  void walk() {}\n}\n\nvoid main() {}\n");
        write(QStringLiteral("p/lib/b.dart"), "class Building {}\n");
        MainWindow::languageServersEnabled = true;
        const auto w = window();
        w->openFile(path(QStringLiteral("p/lib/a.dart")));
        auto *outline = w->findChild<Outline *>();
        QTRY_COMPARE_WITH_TIMEOUT(outline->topLevelItemCount(), 2, 30000);
        QCOMPARE(outline->topLevelItem(0)->childCount(), 2);
        emit outline->itemClicked(outline->topLevelItem(1), 0);
        QCOMPARE(w->currentEditor()->cursorPosition(), QPoint(5, 5));

        auto *quick = w->findChild<QuickOpen *>();
        auto *query = quick->findChild<QLineEdit *>();
        const auto texts = [&] { return quick->findChild<PopupList *>()->texts(); };
        entry(*w, QStringLiteral("code.symbol"))->trigger();
        QTRY_VERIFY(texts().contains(QStringLiteral("  walk")));
        query->setText(QStringLiteral("@wal"));
        QCOMPARE(texts(), QStringList{QStringLiteral("walk")});
        QTest::keyClick(query, Qt::Key_Return);
        QCOMPARE(w->currentEditor()->cursorPosition(), QPoint(7, 2));

        entry(*w, QStringLiteral("code.projectSymbol"))->trigger();
        query->setText(QStringLiteral("#Buildi"));
        QTRY_COMPARE_WITH_TIMEOUT(texts().value(0), QStringLiteral("Building"), 10000); // the SDK has more
        QTest::keyClick(query, Qt::Key_Return);
        QCOMPARE(w->currentEditor()->path(), path(QStringLiteral("p/lib/b.dart")));
        // And back again.
        entry(*w, QStringLiteral("code.back"))->trigger();
        QCOMPARE(w->currentEditor()->path(), path(QStringLiteral("p/lib/a.dart")));
        QCOMPARE(w->currentEditor()->cursorPosition(), QPoint(7, 2));
        entry(*w, QStringLiteral("code.back"))->trigger();
        QCOMPARE(w->currentEditor()->cursorPosition(), QPoint(5, 5));
        entry(*w, QStringLiteral("code.forward"))->trigger();
        entry(*w, QStringLiteral("code.forward"))->trigger();
        QCOMPARE(w->currentEditor()->path(), path(QStringLiteral("p/lib/b.dart")));
        QVERIFY(w->close());
    }

    void twoSides()
    {
        for (const char *name : {"p/a.txt", "p/b.txt", "p/c.txt"})
            write(QString::fromLatin1(name), "x\n");
        const auto file = [this](const char *name) { return path(QString::fromLatin1(name)); };
        {
            const auto w = window();
            auto *first = w->findChild<QTabWidget *>(QStringLiteral("editors"));
            auto *second = w->findChild<QTabWidget *>(QStringLiteral("otherEditors"));
            QAction *move = entry(*w, QStringLiteral("view.split"));
            CodeEditor *a = w->openFile(file("p/a.txt"));
            move->trigger(); // there is nothing to put next to it
            QVERIFY(second->isHidden());
            w->openFile(file("p/b.txt"));
            move->trigger();
            QVERIFY(second->isVisible());
            QCOMPARE(w->currentEditor()->path(), file("p/b.txt"));
            QCOMPARE(first->count(), 1);
            w->openFile(file("p/c.txt")); // goes where the user is
            QCOMPARE(second->count(), 2);
            QCOMPARE(w->openFile(file("p/a.txt")), a); // stays on its side
            QCOMPARE(first->count(), 1);
            QCOMPARE(w->currentEditor(), a);
            entry(*w, QStringLiteral("view.otherSide"))->trigger();
            QCOMPARE(w->currentEditor()->path(), file("p/c.txt"));
            QTest::keyClicks(w->currentEditor(), QStringLiteral("y"));
            entry(*w, QStringLiteral("file.saveAll"))->trigger();
            QCOMPARE(read(QStringLiteral("p/c.txt")), QByteArray("yx\n"));
            QVERIFY(w->close());
        }
        const auto w = window(); // comes back like that
        auto *first = w->findChild<QTabWidget *>(QStringLiteral("editors"));
        auto *second = w->findChild<QTabWidget *>(QStringLiteral("otherEditors"));
        QCOMPARE(first->count(), 1);
        QCOMPARE(second->count(), 2);
        QCOMPARE(w->currentEditor()->path(), file("p/c.txt"));
        // When the first side is empty the second takes its place.
        w->openFile(file("p/a.txt"));
        entry(*w, QStringLiteral("file.closeTab"))->trigger();
        QCOMPARE(first->count(), 2);
        QVERIFY(second->isHidden());
        QVERIFY(w->currentEditor());
        entry(*w, QStringLiteral("view.split"))->trigger();
        QCOMPARE(second->count(), 1);
        entry(*w, QStringLiteral("file.closeTab"))->trigger();
        QVERIFY(second->isHidden());
        QVERIFY(w->currentEditor());
        entry(*w, QStringLiteral("file.closeTab"))->trigger();
        QVERIFY(!w->currentEditor());
    }

    // ---- Git ----

    void comparing_data()
    {
        QTest::addColumn<QString>("before");
        QTest::addColumn<QString>("now");
        QTest::addColumn<QList<LineChange>>("changes");
        const auto row = [](const char *before, const char *now, const QList<LineChange> &changes) {
            QTest::newRow(qPrintable(QStringLiteral("%1-%2").arg(QLatin1String(before), QLatin1String(now))))
                << QString::fromLatin1(before) << QString::fromLatin1(now) << changes;
        };
        row("abc", "abc", {});
        row("abc", "axc", {{1, 1, 1, 1}});
        row("abc", "ac", {{1, 1, 1, 0}});
        row("ac", "abc", {{1, 0, 1, 1}});
        row("abcdef", "xbcef", {{0, 1, 0, 1}, {3, 1, 3, 0}});
        row("", "ab", {{0, 0, 0, 2}});
        row("ab", "", {{0, 2, 0, 0}});
        row("aab", "ab", {{1, 1, 1, 0}});
    }

    void comparing()
    {
        QFETCH(const QString, before);
        QFETCH(const QString, now);
        QFETCH(const QList<LineChange>, changes);
        const auto split = [](const QString &s) { return s.isEmpty() ? QStringList() : s.split(QString(), Qt::SkipEmptyParts); };
        QCOMPARE(compareLines(split(before), split(now)).size(), changes.size());
        QVERIFY(compareLines(split(before), split(now)) == changes);
    }

    // Whatever is found has to turn one text into the other, and find what is equal.
    void comparingRandom()
    {
        QRandomGenerator random(1);
        for (int round = 0; round < 3000; ++round) {
            const auto text = [&] {
                QStringList out;
                for (int i = random.bounded(12); i > 0; --i)
                    out << QString(QChar(u'a' + random.bounded(4)));
                return out;
            };
            const QStringList before = text(), now = text();
            const QList<LineChange> changes = compareLines(before, now);
            QStringList made = before;
            for (auto it = changes.rbegin(); it != changes.rend(); ++it) {
                made.remove(it->oldStart, it->oldCount);
                for (int i = 0; i < it->count; ++i)
                    made.insert(it->oldStart + i, now[it->start + i]);
            }
            QCOMPARE(made, now);
            for (int line = 0; line < now.size(); ++line)
                if (const int old = oldLine(changes, line); old >= 0)
                    QCOMPARE(before[old], now[line]);
        }
        QStringList large, other;
        for (int i = 0; i < 50000; ++i) {
            large << QString::number(i);
            other << QString::number(i * 2);
        }
        QElapsedTimer timer;
        timer.start();
        compareLines(large, other);
        QVERIFY2(timer.elapsed() < 3000, qPrintable(QString::number(timer.elapsed())));
    }

    void changesInEditor()
    {
        const auto e = editor(QStringLiteral("a.txt"), "one\ntwo\nthree\nfour\n");
        e->setCommitted(true, QStringLiteral("one\n2\nthree\ngone\nfour\n"));
        QCOMPARE(e->changes().size(), 2);
        e->stepChange(1);
        QCOMPARE(e->cursorPosition().y(), 1);
        e->stepChange(1);
        QCOMPARE(e->cursorPosition().y(), 3);
        e->undoChange();
        QCOMPARE(e->text(), QStringLiteral("one\ntwo\nthree\ngone\nfour\n"));
        e->stepChange(1);
        QCOMPARE(e->cursorPosition().y(), 1); // around
        e->undoChange();
        QVERIFY(e->changes().isEmpty());
        e->undo();
        QTRY_COMPARE(e->changes().size(), 1);
        e->setBlame({{QStringLiteral("abc"), QStringLiteral("A"), QDate(2026, 1, 2), QStringLiteral("s")}});
        e->grab();
        e->setCommitted(false);
        QVERIFY(e->changes().isEmpty() && !e->showsBlame());
    }

    void conflicts()
    {
        const auto e = editor(QStringLiteral("a.txt"),
                              "a\n<<<<<<< HEAD\nmine\n||||||| base\nold\n=======\ntheirs\n>>>>>>> x\nb\n<<<<<<< HEAD\n=======\nnew\n>>>>>>> x\n=======\n");
        QTRY_COMPARE(e->conflicts().size(), 2);
        e->grab();
        e->setCursorPosition({0, 0});
        e->stepConflict(1);
        QCOMPARE(e->cursorPosition().y(), 1);
        e->resolveConflict(Conflict::Both);
        QCOMPARE(e->text(), QStringLiteral("a\nmine\ntheirs\nb\n<<<<<<< HEAD\n=======\nnew\n>>>>>>> x\n=======\n"));
        e->resolveConflict(Conflict::Ours);
        QCOMPARE(e->text(), QStringLiteral("a\nmine\ntheirs\nb\n=======\n"));
        QVERIFY(e->conflicts().isEmpty());
    }

    void git()
    {
        if (QStandardPaths::findExecutable(QStringLiteral("git")).isEmpty())
            QSKIP("git is not installed");
        const auto run = [this](const QString &command) {
            QProcess process;
            process.setWorkingDirectory(path(QStringLiteral("p")));
            process.startCommand(QStringLiteral("git -c user.name=Ada -c user.email=a@example.com ") + command);
            process.waitForFinished();
            return QString::fromUtf8(process.readAllStandardOutput()).trimmed();
        };
        run(QStringLiteral("init -b main"));
        run(QStringLiteral("config core.autocrlf false"));
        run(QStringLiteral("config user.name Ada"));
        run(QStringLiteral("config user.email a@example.com"));
        write(QStringLiteral("p/a.txt"), "one\ntwo\nthree\n");
        write(QStringLiteral("p/sub/b.txt"), "b\n");
        run(QStringLiteral("add ."));
        run(QStringLiteral("commit -m First"));

        const auto w = window();
        auto *panel = w->findChild<GitPanel *>();
        auto *list = panel->findChild<QTreeWidget *>();
        CodeEditor *a = w->openFile(path(QStringLiteral("p/a.txt")));
        QTRY_VERIFY(panel->isRepository());
        a->setCursorPosition({0, 1});
        QTest::keyClicks(a, QStringLiteral("x"));
        QTRY_COMPARE(a->changes().size(), 1); // before it is saved
        entry(*w, QStringLiteral("git.blame"))->trigger();
        QTRY_VERIFY(a->showsBlame());
        a->grab();
        QVERIFY(a->gutterToolTip({3, a->cursorRect().bottom() + 5}).contains(QStringLiteral("First")));
        QVERIFY(a->gutterToolTip({3, a->cursorRect().center().y()}).contains(QStringLiteral("Not committed")));
        entry(*w, QStringLiteral("file.save"))->trigger();

        // Discarding: the changed file comes back, and a new one goes to the trash.
        QTRY_COMPARE(list->topLevelItemCount(), 1);
        const auto confirm = [](QMessageBox::StandardButton button) {
            QTimer::singleShot(50, [button] {
                if (auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget()))
                    box->button(button)->click();
            });
        };
        confirm(QMessageBox::Cancel);
        panel->discard({path(QStringLiteral("p/a.txt"))});
        QCOMPARE(read(QStringLiteral("p/a.txt")), QByteArray("one\nxtwo\nthree\n"));
        confirm(QMessageBox::Discard);
        panel->discard({path(QStringLiteral("p/a.txt"))});
        QTRY_COMPARE(read(QStringLiteral("p/a.txt")), QByteArray("one\ntwo\nthree\n"));
        QTRY_COMPARE(a->text(), QStringLiteral("one\ntwo\nthree\n"));
        QTRY_COMPARE(list->topLevelItemCount(), 0);

        // Stashing takes along what is not saved yet.
        a->setCursorPosition({0, 0});
        QTest::keyClicks(a, QStringLiteral("stash "));
        panel->stash(QStringLiteral("later"));
        QTRY_VERIFY(run(QStringLiteral("stash list")).contains(QStringLiteral("later")));
        QTRY_COMPARE(a->text(), QStringLiteral("one\ntwo\nthree\n"));
        run(QStringLiteral("stash pop"));
        panel->refresh();
        QTRY_COMPARE(list->topLevelItemCount(), 1);
        QTRY_COMPARE(a->text(), QStringLiteral("stash one\ntwo\nthree\n"));
        run(QStringLiteral("commit -am Second"));

        // History of the project and of a file.
        entry(*w, QStringLiteral("git.history"))->trigger();
        auto *history = w->findChild<HistoryView *>();
        auto *commits = history->findChild<QTreeWidget *>();
        auto *diff = history->findChild<DiffView *>();
        QTRY_COMPARE(commits->topLevelItemCount(), 2);
        QCOMPARE(commits->topLevelItem(0)->text(0), QStringLiteral("[HEAD -> main] Second"));
        QCOMPARE(commits->topLevelItem(0)->text(1), QStringLiteral("Ada"));
        QTRY_VERIFY(diff->toPlainText().contains(QStringLiteral("+stash one")));
        commits->setCurrentItem(commits->topLevelItem(1));
        QTRY_VERIFY(diff->toPlainText().contains(QStringLiteral("\nsub/b.txt\n")));
        QSignalSpy lines(diff, &DiffView::lineActivated);
        diff->find(QStringLiteral("+b"), QTextDocument::FindBackward);
        diff->setTextCursor(QTextCursor(diff->document()->find(QStringLiteral("+b"))));
        QTest::keyClick(diff, Qt::Key_Return);
        QCOMPARE(lines.value(0).value(0).toString(), path(QStringLiteral("p/sub/b.txt")));
        QCOMPARE(w->currentEditor()->path(), path(QStringLiteral("p/sub/b.txt")));
        entry(*w, QStringLiteral("git.fileHistory"))->trigger();
        QTRY_COMPARE(commits->topLevelItemCount(), 1);

        // A merge with a conflict.
        run(QStringLiteral("switch -c other HEAD~1"));
        write(QStringLiteral("p/a.txt"), "theirs\ntwo\nthree\n");
        run(QStringLiteral("commit -am Theirs"));
        run(QStringLiteral("switch main"));
        run(QStringLiteral("merge other"));
        w->openFile(path(QStringLiteral("p/a.txt")));
        panel->refresh();
        QTRY_VERIFY(panel->isConflicted(a->path()));
        w->activateWindow();
        QTRY_COMPARE_WITH_TIMEOUT(a->conflicts().size(), 1, 8000);
        auto *bar = w->findChild<QFrame *>(QStringLiteral("conflicts"));
        QVERIFY(bar->isVisible());
        const auto button = [](QWidget *parent, const QString &text) {
            for (QPushButton *b : parent->findChildren<QPushButton *>())
                if (b->text() == text)
                    return b;
            qFatal("no button %s", qPrintable(text));
        };
        QVERIFY(!button(panel, QStringLiteral("Finish Merge"))->isEnabled());
        button(bar, QStringLiteral("Keep Theirs"))->click();
        QCOMPARE(a->text(), QStringLiteral("theirs\ntwo\nthree\n"));
        button(bar, QStringLiteral("Mark as Resolved"))->click(); // saves too
        QTRY_VERIFY(!panel->isConflicted(a->path()));
        QVERIFY(bar->isHidden());
        QTRY_VERIFY(button(panel, QStringLiteral("Finish Merge"))->isEnabled());
        QPushButton *cancel = button(panel, QStringLiteral("Cancel Merge"));
        button(panel, QStringLiteral("Finish Merge"))->click();
        QTRY_COMPARE(run(QStringLiteral("log --format=%s -1")), QStringLiteral("Merge branch 'other'"));
        QTRY_VERIFY(!cancel->isVisible());
        QVERIFY(w->close());
    }

    void forgeAddresses()
    {
        const auto home = [](const char *remote) { return Forge::parse(QString::fromLatin1(remote)).home().toString(); };
        const QString hub = QStringLiteral("https://github.com/me/app");
        QCOMPARE(home("https://github.com/me/app.git"), hub);
        QCOMPARE(home("git@github.com:me/app.git"), hub);
        QCOMPARE(home("ssh://git@ssh.github.com:443/me/app.git"), hub);
        QCOMPARE(home("https://me:secret@github.com/me/app/"), hub); // never the password
        QCOMPARE(home("git@gitlab.example.org:group/sub/app.git"), QStringLiteral("https://gitlab.example.org/group/sub/app"));
        QCOMPARE(home("http://gitlab.local:8080/a/b"), QStringLiteral("http://gitlab.local:8080/a/b"));
        for (const char *none : {"", "/srv/github/app.git", "C:/github/app", "../github/app", "https://example.com/a/b", "git@github.com;ls:a/b",
                                 "https://git hub.github.com/a/b", "github.com", "git@github.com:-x/y", "ext::sh -c github"})
            QCOMPARE(home(none), QString());

        const Forge gitHub = Forge::parse(QStringLiteral("git@github.com:me/app.git")), gitLab = Forge::parse(QStringLiteral("https://gitlab.com/me/app"));
        QCOMPARE(gitHub.file(QStringLiteral("abc"), QStringLiteral("a b#.txt"), 4).toString(QUrl::FullyEncoded), hub + QStringLiteral("/blob/abc/a%20b%23.txt#L5"));
        QCOMPARE(gitLab.commit(QStringLiteral("abc")).toString(), QStringLiteral("https://gitlab.com/me/app/-/commit/abc"));
        QCOMPARE(gitLab.newRequest(QStringLiteral("fix/a&b")).toString(QUrl::FullyEncoded),
                 QStringLiteral("https://gitlab.com/me/app/-/merge_requests/new?merge_request%5Bsource_branch%5D=fix%2Fa%26b"));

        const auto json = [](QByteArray text) { return QJsonDocument::fromJson(text.replace('\'', '"')).array(); };
        const QJsonArray requests = json("[ {'number': 7, 'title': 'Fix it', 'author': {'login': 'ada'}, 'isDraft': false, 'reviewDecision': 'APPROVED', 'url': 'https://github.com/me/app/pull/7', 'updatedAt': '2020-01-02T00:00:00Z', 'statusCheckRollup': [{'conclusion': 'SUCCESS'}, {'state': 'FAILURE'}]}, {'number': 8, 'title': 'Later', 'author': {'login': 'bob'}, 'isDraft': true, 'reviewDecision': '', 'url': 'u', 'updatedAt': '', 'statusCheckRollup': []}]");
        const QList<ForgeItem> items = ForgeItem::parse(Forge::GitHub, Forge::Requests, requests);
        QCOMPARE(items.size(), 2);
        QVERIFY(items[0].state == ForgeItem::Open && items[1].state == ForgeItem::Draft);
        QVERIFY(items[0].detail.startsWith(u"#7 · ada · ") && items[0].detail.endsWith(u" · approved · checks failed"));
        QCOMPARE(items[1].detail, QStringLiteral("#8 · bob · draft"));
        const QJsonArray runs = json("[{'displayTitle': 'a', 'status': 'in_progress', 'conclusion': ''}, {'displayTitle': 'b', 'status': 'completed', 'conclusion': 'failure'}, {'displayTitle': 'c', 'status': 'completed', 'conclusion': 'success'}]");
        QList<int> states;
        for (const ForgeItem &item : ForgeItem::parse(Forge::GitHub, Forge::Runs, runs))
            states << item.state;
        QCOMPARE(states, QList<int>({ForgeItem::Running, ForgeItem::Bad, ForgeItem::Good}));
        const QList<ForgeItem> merge = ForgeItem::parse(Forge::GitLab, Forge::Requests,
            json("[{'iid': 3, 'title': 'M', 'author': {'username': 'eve'}, 'draft': false, 'web_url': 'https://gitlab.com/x'}]"));
        QCOMPARE(merge.value(0).detail, QStringLiteral("#3 · eve"));
        QCOMPARE(merge.value(0).url, QUrl(QStringLiteral("https://gitlab.com/x")));
    }

    void noPasswordStore()
    {
#ifndef Q_OS_LINUX
        QSKIP("only Linux may have none");
#endif
        // In a process of its own, as the connection is kept: nobody may wait for an answer forever.
        if (qEnvironmentVariableIsSet("FIDE_NO_STORE")) {
            int written = -1;
            QString secret = QStringLiteral("none");
            PasswordStore::write(QStringLiteral("test.example"), QStringLiteral("x"), [&](bool ok) { written = ok; });
            QTRY_COMPARE(written, 0);
            PasswordStore::read(QStringLiteral("test.example"), [&](const QString &text) { secret = text; });
            QTRY_COMPARE(secret, QString());
            return;
        }
        QProcess process;
        QProcessEnvironment environment = QProcessEnvironment::systemEnvironment();
        environment.insert(QStringLiteral("FIDE_NO_STORE"), QStringLiteral("1"));
        environment.insert(QStringLiteral("DBUS_SESSION_BUS_ADDRESS"), QStringLiteral("unix:path=/nonexistent"));
        process.setProcessEnvironment(environment);
        process.start(QCoreApplication::applicationFilePath(), {QStringLiteral("noPasswordStore")});
        QVERIFY(process.waitForFinished());
        QCOMPARE(process.exitCode(), 0);
    }

    void accounts()
    {
        // A stand-in for the websites.
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        QStringList asked;
        QHash<QString, QList<QByteArray>> answers; // the last one stays
        connect(&server, &QTcpServer::newConnection, this, [&] {
            QTcpSocket *socket = server.nextPendingConnection();
            auto text = std::make_shared<QByteArray>();
            connect(socket, &QTcpSocket::readyRead, socket, [&, socket, text] {
                *text += socket->readAll();
                const qsizetype head = text->indexOf("\r\n\r\n");
                static const QRegularExpression length(QStringLiteral("content-length: (\\d+)"), QRegularExpression::CaseInsensitiveOption);
                if (head < 0 || text->size() < head + 4 + length.match(QString::fromLatin1(text->first(head))).captured(1).toInt())
                    return;
                const QString all = QString::fromUtf8(*text), target = all.section(u' ', 1, 1).section(u'?', 0, 0);
                asked << all;
                QList<QByteArray> &list = answers[target];
                QByteArray body = list.isEmpty() ? QByteArray("404 {}") : list.size() > 1 ? list.takeFirst() : list.first();
                const QByteArray status = body.first(3);
                body = body.mid(4).replace('\'', '"');
                socket->write("HTTP/1.1 " + status + " X\r\nContent-Length: " + QByteArray::number(body.size()) + "\r\nConnection: close\r\n\r\n" + body);
                socket->disconnectFromHost();
            });
        });
        Accounts::setServerForTesting(QUrl(QStringLiteral("http://127.0.0.1:%1").arg(server.serverPort())));
        Accounts *accounts = Accounts::instance();
        const QString hub = QStringLiteral("github.com"), lab = QStringLiteral("gitlab.com");
        QVERIFY(Accounts::supports(hub) && Accounts::supports(lab) && !Accounts::supports(QStringLiteral("github.com.evil.org")));
        QSignalSpy codes(accounts, &Accounts::codeReady), ends(accounts, &Accounts::finished);

        // The page: a code, some waiting, and the lists of the account.
        answers[QStringLiteral("/login/device/code")] = {"200 {'device_code':'dev','user_code':'AB-12','verification_uri':'https://github.com/login/device','expires_in':900,'interval':1}"};
        answers[QStringLiteral("/login/oauth/access_token")] = {"200 {'error':'authorization_pending'}", "200 {'error':'slow_down'}", "200 {'access_token':'hubtoken','token_type':'bearer'}"};
        answers[QStringLiteral("/user")] = {"200 {'login':'ada'}"};
        answers[QStringLiteral("/graphql")] = {"200 {'data':{'repository':{'pullRequests':{'nodes':[{'number':7,'title':'Fix','isDraft':false,'reviewDecision':'APPROVED','url':'https://github.com/me/app/pull/7','updatedAt':'2020-01-02T00:00:00Z','author':{'login':'bob'},'commits':{'nodes':[{'commit':{'statusCheckRollup':{'state':'SUCCESS'}}}]}}]}}}}"};
        answers[QStringLiteral("/repos/me/app/issues")] = {"200 [{'number':1,'title':'Bug','user':{'login':'eve'},'html_url':'https://github.com/me/app/issues/1'},{'number':7,'title':'Fix','pull_request':{}}]"};
        answers[QStringLiteral("/repos/me/app/actions/runs")] = {"200 {'workflow_runs':[{'display_title':'Push','name':'Build','status':'completed','conclusion':'failure','head_branch':'main'}]}"};
        answers[QStringLiteral("/repos/me/app/pulls/7")] = {"200 the diff"};
        ForgePage page;
        QStringList programs;
        page.run = [&](const QString &program, const QStringList &, ForgePage::Answer answer) { programs << program; answer(false, {}, "gh auth login"); };
        page.resize(300, 500);
        page.show();
        page.setForge(Forge::parse(QStringLiteral("https://github.com/me/app.git")));
        auto *list = page.findChild<QListWidget *>();
        auto *button = page.findChild<QPushButton *>(QStringLiteral("signIn"));
        auto *code = page.findChild<QLabel *>(QStringLiteral("code"));
        QVERIFY(button->isVisible() && !code->isVisible());
        button->click();
        QTRY_COMPARE(codes.size(), 1);
        QVERIFY(code->isVisible());
        QCOMPARE(code->text(), QStringLiteral("AB-12"));
        QTRY_COMPARE(list->count(), 1);
        QVERIFY(!code->isVisible() && !button->isVisible());
        QCOMPARE(accounts->user(hub), QStringLiteral("ada"));
        QVERIFY(list->item(0)->data(RowDelegate::DetailRole).toString().endsWith(u" · approved · checks passed"));
        QVERIFY(asked.last().contains(QStringLiteral("Bearer hubtoken")));
        QVERIFY(asked.first().contains(QStringLiteral("scope=repo%20workflow")));
        programs.clear();
        QSignalSpy patches(&page, &ForgePage::patchRead);
        emit list->itemActivated(list->item(0));
        QTRY_COMPARE(patches.size(), 1);
        QCOMPARE(patches[0][1].toString(), QStringLiteral("the diff"));
        page.findChild<QComboBox *>()->setCurrentIndex(Forge::Issues);
        QTRY_VERIFY(list->count() == 1 && list->item(0)->text() == u"Bug");
        page.findChild<QComboBox *>()->setCurrentIndex(Forge::Runs);
        QTRY_VERIFY(list->count() == 1 && list->item(0)->text() == u"Push");
        QVERIFY(programs.isEmpty());
        // Repositories to clone: those of the account, and others.
        answers[QStringLiteral("/user/repos")] = {"200 [{'full_name':'ada/engine','clone_url':'https://github.com/ada/engine.git','private':true,'description':'Counts <b>things</b>'},"
                                                  "{'full_name':'ada/notes','clone_url':'https://github.com/ada/notes.git'},{'full_name':'ada/bad','clone_url':'ext::sh'}]"};
        answers[QStringLiteral("/search/repositories")] = {"200 {'items':[{'full_name':'ada/engine','clone_url':'https://github.com/ada/engine.git'},"
                                                           "{'full_name':'bob/engine','clone_url':'https://github.com/bob/engine.git'}]}"};
        QGuiApplication::clipboard()->clear();
        {
            CloneDialog dialog;
            dialog.show();
            auto *found = dialog.findChild<QListWidget *>(QStringLiteral("found"));
            auto *field = dialog.findChild<QLineEdit *>(QStringLiteral("address"));
            auto *name = dialog.findChild<QLineEdit *>(QStringLiteral("name"));
            auto *clone = dialog.findChild<QPushButton *>(QStringLiteral("clone"));
            dialog.findChild<QLineEdit *>(QStringLiteral("location"))->setText(path(QStringLiteral("p")));
            QTRY_COMPARE(found->count(), 2);
            QCOMPARE(found->item(0)->data(RowDelegate::DetailRole).toString(), QStringLiteral("GitHub · private · Counts <b>things</b>"));
            QVERIFY(!clone->isEnabled());
            field->setText(QStringLiteral("eng"));
            QCOMPARE(found->count(), 1);
            QTRY_COMPARE(found->count(), 2); // each only once
            QCOMPARE(found->item(1)->text(), QStringLiteral("bob/engine"));
            QVERIFY(!clone->isEnabled());
            auto *filter = dialog.findChild<QComboBox *>(QStringLiteral("filter"));
            const auto names = [&] {
                QStringList out;
                for (int i = 0; i < found->count(); ++i)
                    out << found->item(i)->text();
                return out;
            };
            filter->setCurrentIndex(1); // the user's own
            QCOMPARE(names(), QStringList({"ada/engine"}));
            filter->setCurrentIndex(3); // GitLab, which has none
            QCOMPARE(names(), QStringList());
            filter->setCurrentIndex(2);
            QCOMPARE(names(), QStringList({"ada/engine", "bob/engine"}));
            filter->setCurrentIndex(0);
            QTest::keyClick(field, Qt::Key_Down);
            QCOMPARE(name->text(), QStringLiteral("engine"));
            QVERIFY(clone->isEnabled());
            field->setText(QStringLiteral("https://github.com/me/other"));
            QCOMPARE(name->text(), QStringLiteral("other"));
            QCOMPARE(found->count(), 2); // the user's own
        }

        // A new repository.
        answers[QStringLiteral("/user/repos")] = {"422 {'message':'Validation failed','errors':[{'message':'name already exists on this account'}]}",
                                                  "201 {'clone_url':'https://github.com/ada/my-app.git'}"};
        Plugins::remove(QStringLiteral("github"));
        {
            PublishDialog publish(QStringLiteral("/home/ada/my app!"));
            publish.show();
            QSignalSpy ready(&publish, &PublishDialog::ready);
            auto *go = publish.findChild<QPushButton *>(QStringLiteral("go"));
            auto *name = publish.findChild<QLineEdit *>(QStringLiteral("name"));
            auto *note = publish.findChild<QLabel *>(QStringLiteral("note"));
            QCOMPARE(name->text(), QStringLiteral("my-app"));
            QCOMPARE(go->text(), QStringLiteral("Create and Push"));
            name->setText(QStringLiteral("no spaces"));
            QVERIFY(!go->isEnabled());
            name->setText(QStringLiteral("my-app"));
            go->click();
            QVERIFY(!go->isEnabled());
            QTRY_VERIFY(note->text().contains(QStringLiteral("name already exists on this account")));
            QVERIFY(Plugins::isInstalled(QStringLiteral("github")));
            QVERIFY(asked.last().endsWith(QStringLiteral("{\"name\":\"my-app\",\"private\":true}")));
            QVERIFY(ready.isEmpty());
            publish.findChild<QCheckBox *>(QStringLiteral("private"))->setChecked(false);
            go->click();
            QTRY_COMPARE(ready.size(), 1);
            QCOMPARE(ready[0][0].toString(), QStringLiteral("https://github.com/ada/my-app.git"));
            QVERIFY(asked.last().endsWith(QStringLiteral("{\"name\":\"my-app\",\"private\":false}")));
            QVERIFY(!publish.isVisible());
        }
        // The token is not in any file of Fide.
        for (QDirIterator it(path(QStringLiteral("config")), QDir::Files, QDirIterator::Subdirectories); it.hasNext();) {
            QFile file(it.next());
            QVERIFY(file.open(QIODevice::ReadOnly) && !file.readAll().contains("hubtoken"));
        }

        // What git gets.
        const auto credentials = [&](const QByteArray &host) {
            QProcess git;
            QProcessEnvironment environment = QProcessEnvironment::systemEnvironment();
            environment.insert(QStringLiteral("FIDE_TOKEN"), QStringLiteral("hubtoken"));
            environment.insert(QStringLiteral("GIT_TERMINAL_PROMPT"), QStringLiteral("0"));
            environment.insert(QStringLiteral("GIT_ASKPASS"), QString());
            git.setProcessEnvironment(environment);
            git.start(QStringLiteral("git"), Accounts::gitArguments(hub) + QStringList{QStringLiteral("credential"), QStringLiteral("fill")});
            git.write("protocol=https\nhost=" + host + "\n\n");
            git.closeWriteChannel();
            git.waitForFinished();
            return git.readAllStandardOutput();
        };
        if (!QStandardPaths::findExecutable(QStringLiteral("git")).isEmpty()) {
            QVERIFY(credentials("github.com").contains("password=hubtoken"));
            QVERIFY(!credentials("example.com").contains("hubtoken"));
        }
        accounts->signOut(hub);
        QVERIFY(accounts->user(hub).isEmpty());
        QTRY_VERIFY(button->isVisible());

        // Refused, a page elsewhere, and given up.
        answers[QStringLiteral("/login/oauth/access_token")] = {"200 {'error':'access_denied'}"};
        ends.clear();
        accounts->signIn(hub);
        QTRY_COMPARE(ends.size(), 1);
        QVERIFY(!ends[0][1].toString().isEmpty() && accounts->user(hub).isEmpty());
        answers[QStringLiteral("/login/device/code")] = {"200 {'device_code':'dev','user_code':'AB-12','verification_uri':'https://evil.org/','expires_in':900,'interval':1}"};
        codes.clear();
        accounts->signIn(hub);
        QTRY_COMPARE(ends.size(), 2);
        QVERIFY(codes.isEmpty());

        // GitLab's tokens run out. All who ask get the new one, which is asked for once.
        answers[QStringLiteral("/oauth/authorize_device")] = {"200 {'device_code':'dev','user_code':'CD','verification_uri':'https://gitlab.com/oauth/device','expires_in':300,'interval':1}"};
        answers[QStringLiteral("/oauth/token")] = {"400 {'error':'authorization_pending'}", "200 {'access_token':'old','refresh_token':'r1','expires_in':1}", "200 {'access_token':'new','refresh_token':'r2','expires_in':7200}"};
        answers[QStringLiteral("/api/v4/user")] = {"200 {'username':'eve'}"};
        answers[QStringLiteral("/oauth/revoke")] = {"200 {}"};
        accounts->signIn(lab);
        QTRY_COMPARE(accounts->user(lab), QStringLiteral("eve"));
        asked.clear();
        QStringList tokens;
        for (int i = 0; i < 2; ++i)
            accounts->token(lab, [&](const QString &token) { tokens << token; });
        QTRY_COMPARE(tokens, QStringList({QStringLiteral("new"), QStringLiteral("new")}));
        QCOMPARE(asked.size(), 1);
        QVERIFY(asked[0].contains(QStringLiteral("refresh_token=r1")));
        accounts->signOut(lab);
        QTRY_VERIFY(asked.last().contains(QStringLiteral("token=new")));
        tokens.clear();
        accounts->token(lab, [&](const QString &token) { tokens << token; });
        QCOMPARE(tokens, QStringList({QString()}));
    }

    void agentRegistry()
    {
        const QList<Agent> agents = Agents::parse("{\"agents\":["
            "{\"id\":\"a\",\"name\":\"A\",\"distribution\":{\"npx\":{\"package\":\"@x/a@1.2.3\",\"args\":[\"--acp\"],\"env\":{\"K\":\"v\"}}}},"
            "{\"id\":\"b\",\"name\":\"B\",\"distribution\":{\"npx\":{\"package\":\"--call=rm\"}}},"
            "{\"id\":\"c\",\"name\":\"C\",\"distribution\":{\"npx\":{\"package\":\"https://example.com/c@1\"}}},"
            "{\"id\":\"d\",\"name\":\"D\",\"distribution\":{\"binary\":{}}}]}");
        QCOMPARE(agents.size(), 1);
        QCOMPARE(agents[0].package, QStringLiteral("@x/a@1.2.3"));
        QCOMPARE(agents[0].arguments, QStringList({QStringLiteral("--acp")}));
        QCOMPARE(agents[0].variables.value(QStringLiteral("K")), QStringLiteral("v"));
        // A subscription of Claude must not be used by other programs.
        QVERIFY(Agents::instance()->find(QStringLiteral("claude-acp"))->arguments.contains(QStringLiteral("--hide-claude-auth")));
    }

    void chatHelpers()
    {
        QCOMPARE(ChatPanel::patch(QStringLiteral("a.txt"), QStringLiteral("1\n2\n3\n4\n5\n6\n"), QStringLiteral("1\n2\n3\n4\nfive\n6\n7\n")),
                 QStringLiteral("diff --git a/a.txt b/a.txt\n--- a/a.txt\n+++ b/a.txt\n@@ -2,5 +2,6 @@\n 2\n 3\n 4\n-5\n+five\n 6\n+7\n"));
        QVERIFY(ChatPanel::patch(QStringLiteral("n"), {}, QStringLiteral("x\n")).endsWith(QStringLiteral("\n+x\n")));
        QCOMPARE(ChatPanel::quoted({QStringLiteral("/a/b"), QStringLiteral("it's"), QStringLiteral("$(x)")}), QStringLiteral("/a/b 'it'\\''s' '$(x)'"));
        write(QStringLiteral("p/in.txt"), "x");
        write(QStringLiteral("other/out.txt"), "x");
        const QString project = path(QStringLiteral("p"));
        QVERIFY(ChatPanel::isInside(project + QStringLiteral("/in.txt"), project));
        QVERIFY(ChatPanel::isInside(project + QStringLiteral("/new/deep.txt"), project));
        QVERIFY(!ChatPanel::isInside(project + QStringLiteral("/../other/out.txt"), project));
        QVERIFY(!ChatPanel::isInside(project + QStringLiteral("x/in.txt"), project));
        QVERIFY(!ChatPanel::isInside(QStringLiteral("in.txt"), project));
#ifndef Q_OS_WIN
        QVERIFY(QFile::link(path(QStringLiteral("other")), project + QStringLiteral("/link")));
        QVERIFY(!ChatPanel::isInside(project + QStringLiteral("/link/out.txt"), project));
        QVERIFY(!ChatPanel::isInside(project + QStringLiteral("/link/new.txt"), project));
        QVERIFY(QFile::link(path(QStringLiteral("nowhere")), project + QStringLiteral("/broken")));
        QVERIFY(!ChatPanel::isInside(project + QStringLiteral("/broken"), project));
        // The project itself may be behind a link, as temporary folders are on macOS.
        QVERIFY(QFile::link(project, path(QStringLiteral("same"))));
        QCOMPARE(ChatPanel::nameIn(path(QStringLiteral("same")), QFileInfo(project).canonicalFilePath() + QStringLiteral("/in.txt")), QStringLiteral("in.txt"));
        QCOMPARE(ChatPanel::nameIn(path(QStringLiteral("same")), path(QStringLiteral("same/new/deep.txt"))), QStringLiteral("new/deep.txt"));
#endif
    }

    void chatWithAgent()
    {
#ifdef Q_OS_WIN
        QSKIP("uses a shell script");
#endif
        write(QStringLiteral("p/a.txt"), "old\n");
        write(QStringLiteral("secret.txt"), "secret\n");
        // A stand-in for an agent, which notes what it gets.
        write(QStringLiteral("bin/copilot"), "#!/bin/bash\n"
            "log=\"$(dirname \"$0\")/log\"; cwd=$PWD\n"
            "say() { printf '%s\\n' \"$1\"; }\n"
            "update() { say '{\"jsonrpc\":\"2.0\",\"method\":\"session/update\",\"params\":{\"sessionId\":\"s\",\"update\":'\"$1\"'}}'; }\n"
            "echo 'not a message'\n"
            "while read -r line; do printf '%s\\n' \"$line\" >> \"$log\"\n"
            "id=$(printf '%s' \"$line\" | sed -n 's/^{\"id\":\\([0-9]*\\),.*/\\1/p')\n"
            "ok() { say '{\"jsonrpc\":\"2.0\",\"id\":'$id',\"result\":'\"$1\"'}'; }\n"
            "case \"$line\" in\n"
            "*'\"method\":\"initialize\"'*) can='{}'; [ -e \"$(dirname \"$0\")/status\" ] && can='{\"auth\":{\"status\":{}}}'\n"
            "  ok '{\"protocolVersion\":1,\"agentCapabilities\":'\"$can\"',\"authMethods\":[{\"id\":\"web\",\"name\":\"Log in\"}]}' ;;\n"
            "*'\"method\":\"session/new\"'*) ok '{\"sessionId\":\"s\",\"modes\":{\"currentModeId\":\"ask\",\"availableModes\":[{\"id\":\"ask\",\"name\":\"Ask first\"},{\"id\":\"all\",\"name\":\"All\"}]}}' ;;\n"
            "*'\"auth/status\"'*) ok '{\"state\":\"authenticated\",\"accounts\":[{\"label\":\"Old\"},{\"label\":\"Console\",\"active\":true,\"email\":\"a@example.com\"}]}' ;;\n"
            "*'\"text\":\"wait\"'*) waiting=$id ;;\n"
            "*'\"session/cancel\"'*) id=$waiting; ok '{\"stopReason\":\"cancelled\"}' ;;\n"
            "*'\"text\":\"account\"'*) say '{\"jsonrpc\":\"2.0\",\"id\":'$id',\"error\":{\"code\":-32000,\"message\":\"Nobody is here\"}}' ;;\n"
            "*'\"text\":\"crash\"'*) echo 'out of luck' >&2; exit 3 ;;\n"
            "*'\"session/prompt\"'*)\n"
            "  update '{\"sessionUpdate\":\"agent_message_chunk\",\"content\":{\"type\":\"text\",\"text\":\"Some **bold** \"}}'\n"
            "  update '{\"sessionUpdate\":\"agent_message_chunk\",\"content\":{\"type\":\"text\",\"text\":\"words\"}}'\n"
            "  update '{\"sessionUpdate\":\"tool_call\",\"toolCallId\":\"t\",\"title\":\"Edit <b>a.txt</b>\",\"kind\":\"edit\",\"status\":\"pending\",\"content\":[{\"type\":\"diff\",\"path\":\"'$cwd'/a.txt\",\"oldText\":\"old\\n\",\"newText\":\"new\\n\"}]}'\n"
            "  say '{\"jsonrpc\":\"2.0\",\"id\":\"q\",\"method\":\"session/request_permission\",\"params\":{\"sessionId\":\"s\",\"toolCall\":{\"toolCallId\":\"t\"},\"options\":[{\"optionId\":\"y\",\"name\":\"Yes\",\"kind\":\"allow_once\"},{\"optionId\":\"n\",\"name\":\"No\",\"kind\":\"reject_once\"}]}}'\n"
            "  read -r line; printf '%s\\n' \"$line\" >> \"$log\"\n"
            "  for what in 'read_text_file\",\"params\":{\"path\":\"'$cwd'/a.txt\"' 'read_text_file\",\"params\":{\"path\":\"'$cwd'/../secret.txt\"' \\\n"
            "      'write_text_file\",\"params\":{\"path\":\"'$cwd'/a.txt\",\"content\":\"new\\n\"' 'write_text_file\",\"params\":{\"path\":\"'$cwd'/sub/b.txt\",\"content\":\"b\\n\"'; do\n"
            "    say '{\"jsonrpc\":\"2.0\",\"id\":\"f\",\"method\":\"fs/'\"$what\"'}}'; read -r line; printf '%s\\n' \"$line\" >> \"$log\"; done\n"
            "  update '{\"sessionUpdate\":\"tool_call_update\",\"toolCallId\":\"t\",\"status\":\"completed\"}'\n"
            "  ok '{\"stopReason\":\"end_turn\"}' ;;\n"
            "*'\"id\":'*) ok '{}' ;;\nesac; done\n");
        QFile::setPermissions(path(QStringLiteral("bin/copilot")), QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
        const QByteArray before = qgetenv("PATH");
        qputenv("PATH", path(QStringLiteral("bin")).toUtf8() + ':' + before);
        QHash<const char *, QByteArray> tokens;
        for (const char *name : {"COPILOT_GITHUB_TOKEN", "GH_TOKEN", "GITHUB_TOKEN", "COPILOT_HOME"}) {
            tokens[name] = qgetenv(name);
            qunsetenv(name);
        }
        qputenv("COPILOT_HOME", path(QStringLiteral("copilot")).toUtf8());
        write(QStringLiteral("bin/gh"), "#!/bin/sh\nprintf 'github.com\\n  Logged in to github.com account ada-l (keyring)\\n'\n");
        QFile::setPermissions(path(QStringLiteral("bin/gh")), QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
        const auto restore = qScopeGuard([&] {
            qputenv("PATH", before);
            for (auto it = tokens.cbegin(); it != tokens.cend(); ++it)
                it->isEmpty() ? qunsetenv(it.key()) : qputenv(it.key(), *it);
        });
        const auto log = [&] { return read(QStringLiteral("bin/log")); };

        const auto w = window();
        w->openFile(path(QStringLiteral("p/a.txt")));
        auto *chat = w->findChild<ChatPanel *>();
        const auto shows = [&](const QString &text) {
            for (const QLabel *label : chat->findChildren<QLabel *>())
                if (label->text().contains(text))
                    return true;
            return false;
        };
        const auto button = [&](const QString &text) -> QAbstractButton * {
            for (QAbstractButton *one : chat->findChildren<QAbstractButton *>())
                if (one->text() == text && !one->isHidden())
                    return one;
            return nullptr;
        };
        chat->choose(QStringLiteral("github-copilot-cli"));
        QTRY_VERIFY(button(QStringLiteral("Ask first ▾")));

        // Whose account it is: of gh, of its own sign-in, or as the agent says.
        auto *account = chat->findChild<QLabel *>(QStringLiteral("account"));
        QTRY_COMPARE(account->text(), QStringLiteral("Account: ada-l, signed in with the program gh"));
        write(QStringLiteral("copilot/config.json"), "// Managed by Copilot\n{\"loggedInUsers\":[{\"host\":\"https://github.com\",\"login\":\"grace\"}]}");
        chat->choose(QStringLiteral("github-copilot-cli"));
        QVERIFY(account->isHidden());
        QTRY_COMPARE(account->text(), QStringLiteral("Account: grace"));
        write(QStringLiteral("bin/status"), "");
        chat->choose(QStringLiteral("github-copilot-cli"));
        QTRY_COMPARE(account->text(), QStringLiteral("Account: a@example.com (Console)"));

        // What is not saved yet is, and the agent is told about the open file.
        auto *editor = w->findChild<CodeEditor *>();
        editor->replaceText(QStringLiteral("old\nmore\n"));
        chat->findChild<QPlainTextEdit *>(QStringLiteral("prompt"))->setPlainText(QStringLiteral("change it"));
        QTest::keyClick(chat->findChild<QPlainTextEdit *>(QStringLiteral("prompt")), Qt::Key_Return);
        QTRY_VERIFY(button(QStringLiteral("Yes")));
        QCOMPARE(read(QStringLiteral("p/a.txt")), QByteArray("old\nmore\n"));
        QVERIFY(log().contains("\"resource_link\""));
        QVERIFY(chat->isWorking());
        QVERIFY(shows(QStringLiteral("Edit <b>a.txt</b>")));
        QTRY_COMPARE(chat->findChild<ChatText *>()->toPlainText(), QStringLiteral("Some bold words"));
        QSignalSpy patches(chat, &ChatPanel::patchRequested);
        button(QStringLiteral("Show Changes"))->click();
        QCOMPARE(patches.size(), 1);
        QVERIFY(patches[0][1].toString().contains(QStringLiteral("--- a/a.txt\n+++ b/a.txt\n@@ -1,1 +1,1 @@\n-old\n+new\n")));
        button(QStringLiteral("Yes"))->click();
        QTRY_VERIFY(!chat->isWorking());
        QVERIFY(log().contains("\"result\":{\"outcome\":{\"optionId\":\"y\",\"outcome\":\"selected\"}}"));
        QVERIFY(log().contains("{\"content\":\"old\\nmore\\n\"}"));
        QVERIFY(log().contains("The file is not in the project"));
        QVERIFY(!log().contains("secret\\n"));
        QCOMPARE(read(QStringLiteral("p/a.txt")), QByteArray("new\n"));
        QCOMPARE(read(QStringLiteral("p/sub/b.txt")), QByteArray("b\n"));
        QCOMPARE(editor->text(), QStringLiteral("new\n"));
        editor->undo();
        QCOMPARE(editor->text(), QStringLiteral("old\nmore\n"));

        // Stopping while it works, and while it asks.
        chat->send(QStringLiteral("wait"));
        QTRY_VERIFY(log().contains("\"text\":\"wait\""));
        chat->stop();
        QTRY_VERIFY(!chat->isWorking());
        QVERIFY(shows(QStringLiteral("Stopped.")));
        chat->send(QStringLiteral("again"));
        QTRY_VERIFY(button(QStringLiteral("Yes")));
        chat->stop();
        QTRY_VERIFY(log().contains("{\"outcome\":{\"outcome\":\"cancelled\"}}"));
        QVERIFY(!button(QStringLiteral("Yes")));
        QTRY_VERIFY(!chat->isWorking());

        // Without an account the text is kept.
        chat->send(QStringLiteral("account"));
        QTRY_VERIFY(button(QStringLiteral("Log in")));
        QVERIFY(shows(QStringLiteral("Nobody is here")));
        QCOMPARE(chat->findChild<QPlainTextEdit *>(QStringLiteral("prompt"))->toPlainText(), QStringLiteral("account"));

        // It may end at any time, and starts again with the next text.
        chat->send(QStringLiteral("crash"));
        QTRY_VERIFY(shows(QStringLiteral("out of luck")));
        QVERIFY(!chat->isWorking());
        chat->send(QStringLiteral("once more"));
        QTRY_VERIFY(button(QStringLiteral("Yes")));
        chat->newConversation();
        QVERIFY(!chat->isWorking());
        QVERIFY(!shows(QStringLiteral("once more")));
    }

    void claudeSubscription()
    {
#ifdef Q_OS_WIN
        QSKIP("uses a shell script");
#endif
        write(QStringLiteral("p/a.txt"), "a\n");
        write(QStringLiteral("bin/npx"), "#!/bin/bash\n"
            "[ \"$2\" = @anthropic-ai/claude-code ] && { echo \"Hello from $PWD $3\"; read -r line; echo \"$line\" > said; exit 0; }\n"
            "while read -r line; do case \"$line\" in\n"
            "*'\"initialize\"'*) echo '{\"id\":0,\"result\":{\"authMethods\":[{\"id\":\"c\",\"name\":\"Anthropic Console\",\"type\":\"terminal\"}]}}' ;;\n"
            "*'\"session/new\"'*) echo '{\"id\":1,\"error\":{\"code\":-32000,\"message\":\"Not supported\",\"data\":{\"reason\":\"claude_subscription_not_supported\"}}}' ;;\n"
            "esac; done\n");
        QFile::setPermissions(path(QStringLiteral("bin/npx")), QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
        const QByteArray before = qgetenv("PATH");
        // Only the basics, as Claude Code may be installed.
        qputenv("PATH", path(QStringLiteral("bin")).toUtf8() + ":/usr/bin:/bin");
        const auto restore = qScopeGuard([&] { qputenv("PATH", before); });
        if (!Tools::find(QStringLiteral("claude")).isEmpty())
            QSKIP("Claude Code is installed");
        Agents::accept(QStringLiteral("claude-acp"));
        Agents::accept(QStringLiteral("@anthropic-ai/claude-code"));
        const auto w = window();
        auto *chat = w->findChild<ChatPanel *>();
        chat->choose(QStringLiteral("claude-acp"));
        const auto buttons = [&] {
            QStringList out;
            for (const QPushButton *button : chat->findChildren<QPushButton *>())
                out << button->text();
            return out;
        };
        QTRY_VERIFY(buttons().contains(QStringLiteral("Anthropic Console")));
        bool explained = false;
        for (const QLabel *label : chat->findChildren<QLabel *>())
            explained |= label->text().contains(QStringLiteral("signed in with a Claude subscription"));
        QVERIFY(explained);

        // Claude Code runs in the same place.
        w->openFile(path(QStringLiteral("p/a.txt")));
        for (QPushButton *button : chat->findChildren<QPushButton *>())
            if (button->text() == QStringLiteral("Use Claude Code Here"))
                button->click();
        QTRY_VERIFY(chat->findChild<TerminalView *>());
        auto *terminal = chat->findChild<TerminalView *>();
        QTRY_VERIFY(terminal->text().contains(QStringLiteral("Hello from")));
        QVERIFY(chat->findChild<QPlainTextEdit *>(QStringLiteral("prompt"))->parentWidget()->isHidden());
        auto *mention = chat->findChild<QToolButton *>(QStringLiteral("mention"));
        QCOMPARE(mention->text(), QStringLiteral("Add a.txt"));
        w->findChild<CodeEditor *>()->selectAll();
        QCOMPARE(mention->text(), QStringLiteral("Add a.txt:1–2"));
        mention->click();
        terminal->send("\r");
        QTRY_COMPARE(read(QStringLiteral("p/said")).trimmed(), QByteArray("@a.txt#L1-2"));
        // It can be started again after it ended.
        QTRY_VERIFY(!chat->findChild<TerminalView *>());
        QTRY_VERIFY(chat->findChild<QPushButton *>(QStringLiteral("startClaudeCode")));
        chat->findChild<QPushButton *>(QStringLiteral("startClaudeCode"))->click();
        QTRY_VERIFY(chat->findChild<TerminalView *>());
        chat->newConversation();
        chat->findChild<QPushButton *>(QStringLiteral("continueClaudeCode"))->click();
        QTRY_VERIFY(chat->findChild<TerminalView *>() && chat->findChild<TerminalView *>()->text().contains(QStringLiteral("--continue")));
        chat->choose(QStringLiteral("claude-acp"));
        QVERIFY(!chat->findChild<TerminalView *>());
        QCOMPARE(ChatPanel::mentioned(QStringLiteral("my file.txt"), -1, -1), QStringLiteral("@\"my file.txt\""));
    }

    void optionalServices()
    {
        if (QStandardPaths::findExecutable(QStringLiteral("git")).isEmpty())
            QSKIP("git is not installed");
        for (const char *arguments : {"init -b main", "remote add origin https://github.com/me/app.git"}) {
            QProcess process;
            process.setWorkingDirectory(path(QStringLiteral("p")));
            process.startCommand(QStringLiteral("git ") + QString::fromLatin1(arguments));
            process.waitForFinished();
        }
        const auto remove = [](const char *id) {
            Plugins::remove(QString::fromLatin1(id));
            MainWindow::pluginsChanged();
        };
        remove("github");
        const auto w = window();
        auto *side = w->findChild<SidePanel *>();
        auto *chat = w->findChild<ChatPanel *>();
        auto *git = w->findChild<GitPanel *>();
        auto *tabs = git->findChild<QTabBar *>();
        QAction *action = entry(*w, QStringLiteral("view.chat"));
        QVERIFY(side->isTabVisible(side->indexOf(chat)) && action->isVisible());
        QTRY_COMPARE(git->forge().kind, Forge::GitHub);
        QVERIFY(!tabs->isTabVisible(2));
        Plugins::install({QStringLiteral("github")});
        MainWindow::pluginsChanged();
        QVERIFY(tabs->isTabVisible(2));
        remove("github");
        QVERIFY(!tabs->isTabVisible(2));

        action->trigger();
        QCOMPARE(side->currentWidget(), chat);
        remove("ai-agents");
        QVERIFY(!side->isTabVisible(side->indexOf(chat)) && !action->isVisible() && !action->isEnabled());
        QVERIFY(side->currentWidget() != chat);
        // Also in a new window.
        const auto other = window();
        auto *otherSide = other->findChild<SidePanel *>();
        QVERIFY(!otherSide->isTabVisible(otherSide->indexOf(other->findChild<ChatPanel *>())));
        Plugins::install({QStringLiteral("ai-agents")});
        MainWindow::pluginsChanged();
        QVERIFY(side->isTabVisible(side->indexOf(chat)) && action->isEnabled());
    }

    void aboutFide()
    {
        QApplication::setApplicationVersion(QStringLiteral("1.2.3"));
        const auto reset = qScopeGuard([] { QApplication::setApplicationVersion({}); });
        bool seen = false;
        // The dialog is open until this closes it.
        const auto look = [&] {
            auto *dialog = qobject_cast<AboutDialog *>(QApplication::activeModalWidget());
            if (!dialog)
                return;
            seen = dialog->findChild<QLabel *>(QStringLiteral("details"))->text().contains(QStringLiteral("1.2.3"));
            QApplication::clipboard()->clear();
            dialog->findChild<QPushButton *>(QStringLiteral("copy"))->click();
            dialog->reject();
        };
        const auto w = window();
        QTimer::singleShot(0, this, look);
        entry(*w, QStringLiteral("help.about"))->trigger();
        QVERIFY(seen);
        QCOMPARE(QApplication::clipboard()->text(), AboutDialog::details());
        QVERIFY(AboutDialog::details().contains(QLatin1String(qVersion())));

        seen = false;
        WelcomeWindow welcome;
        welcome.setAttribute(Qt::WA_DeleteOnClose, false);
        welcome.show();
        QTimer::singleShot(0, this, look);
        welcome.findChild<QToolButton *>(QStringLiteral("about"))->click();
        QVERIFY(seen);
    }

    void cloneAddresses()
    {
        const auto address = [](const char *text) { return CloneDialog::address(QString::fromLatin1(text)); };
        const QString app = QStringLiteral("https://github.com/me/app");
        for (const char *text : {"me/app", " https://github.com/me/app ", "github.com/me/app", "https://github.com/me/app/tree/main/src", "https://github.com/me/app/pull/7",
                                 "https://github.com/me/app?tab=readme", "https://github.com/me/app#readme", "git clone https://github.com/me/app"})
            QCOMPARE(address(text), app);
        QCOMPARE(address("https://github.com/me/app.git"), app + QStringLiteral(".git"));
        QCOMPARE(address("https://gitlab.com/group/sub/app/-/issues"), QStringLiteral("https://gitlab.com/group/sub/app"));
        for (const char *same : {"git@github.com:me/app.git", "https://example.com/a/b/c?x=1", "/srv/git/app.git", "ssh://git@host:22/a/b"})
            QCOMPARE(address(same), QString::fromLatin1(same));
        for (const char *text : {"me/app", "git@host:app.git", "https://example.com/a", "/srv/app", "C:\\git\\app", "../app"})
            QVERIFY2(CloneDialog::isAddress(QString::fromLatin1(text)), text);
        for (const char *text : {"", "engine", "two words", "a/b/c"})
            QVERIFY2(!CloneDialog::isAddress(QString::fromLatin1(text)), text);
        for (const char *text : {"git@host:app.git", "https://github.com/me/app/", "/srv/git/app.git", "C:\\git\\app"})
            QCOMPARE(CloneDialog::nameOf(QString::fromLatin1(text)), QStringLiteral("app"));
    }

    void clonesRepository()
    {
        if (QStandardPaths::findExecutable(QStringLiteral("git")).isEmpty())
            QSKIP("git is not installed");
        write(QStringLiteral("server/a.txt"), "hello\n");
        for (const char *arguments : {"init -b main", "add .", "-c user.name=Ada -c user.email=a@example.com -c commit.gpgsign=false commit -m First"}) {
            QProcess process;
            process.setWorkingDirectory(path(QStringLiteral("server")));
            process.startCommand(QStringLiteral("git ") + QString::fromLatin1(arguments));
            process.waitForFinished();
            QCOMPARE(process.exitCode(), 0);
        }
        QDir().mkpath(path(QStringLiteral("work/taken")));
        QGuiApplication::clipboard()->setText(QStringLiteral("some text"));
        CloneDialog dialog;
        dialog.show();
        const auto edit = [&](const char *name) { return dialog.findChild<QLineEdit *>(QString::fromLatin1(name)); };
        auto *clone = dialog.findChild<QPushButton *>(QStringLiteral("clone"));
        auto *note = dialog.findChild<QLabel *>(QStringLiteral("note"));
        QVERIFY(edit("address")->text().isEmpty() && !clone->isEnabled());
        for (const QPushButton *button : dialog.findChildren<QPushButton *>())
            QCOMPARE(button->isDefault(), button == clone);
        edit("location")->setText(path(QStringLiteral("work")));
        edit("address")->setText(path(QStringLiteral("nothing")));
        QCOMPARE(edit("name")->text(), QStringLiteral("nothing"));
        for (const char *bad : {"", "..", "a/b", "taken"}) {
            edit("name")->setText(QString::fromLatin1(bad));
            QVERIFY(!clone->isEnabled() && !note->text().isEmpty());
        }

        // An error is shown, and can be corrected.
        edit("name")->setText(QStringLiteral("copy"));
        clone->click();
        QVERIFY(!clone->isEnabled());
        QTRY_VERIFY(clone->isEnabled());
        QVERIFY2(note->text().contains(QStringLiteral("/nothing'")), qPrintable(note->text()));
        QVERIFY(dialog.isVisible() && !QFileInfo::exists(path(QStringLiteral("work/copy"))));
        edit("address")->setText(path(QStringLiteral("server")));
        edit("name")->setText(QStringLiteral("copy"));
        clone->click();
        QTRY_COMPARE(dialog.result(), int(QDialog::Accepted));
        QCOMPARE(dialog.folder(), path(QStringLiteral("work/copy")));
        QCOMPARE(read(QStringLiteral("work/copy/a.txt")).trimmed(), QByteArray("hello"));
        QVERIFY(QFileInfo(path(QStringLiteral("work/copy/.git"))).isDir());
        QVERIFY(WelcomeWindow().findChild<QToolButton *>(QStringLiteral("cloneRepository")));

        // An address that was just copied is there already.
        QGuiApplication::clipboard()->setText(QStringLiteral("https://github.com/me/app"));
        QCOMPARE(CloneDialog().findChild<QLineEdit *>(QStringLiteral("name"))->text(), QStringLiteral("app"));
        QGuiApplication::clipboard()->clear();
    }

    void cloneCanBeStopped()
    {
#ifdef Q_OS_WIN
        QSKIP("uses a shell script");
#endif
        // Leaves something behind, as if it was ended by force.
        write(QStringLiteral("bin/git"), "#!/bin/bash\nmkdir -p \"${@: -1}\"; echo x > \"${@: -1}/rest\"; printf 'Receiving objects:  45%% (9/20)\\r'; sleep 60\n");
        QFile::setPermissions(path(QStringLiteral("bin/git")), QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
        const QByteArray before = qgetenv("PATH");
        qputenv("PATH", path(QStringLiteral("bin")).toUtf8() + ':' + before);
        const auto restore = qScopeGuard([&] { qputenv("PATH", before); });
        const QString target = path(QStringLiteral("p/app"));
        const auto start = [&](CloneDialog &dialog) {
            dialog.show();
            dialog.findChild<QLineEdit *>(QStringLiteral("location"))->setText(path(QStringLiteral("p")));
            dialog.findChild<QLineEdit *>(QStringLiteral("address"))->setText(QStringLiteral("me/app"));
            dialog.findChild<QPushButton *>(QStringLiteral("clone"))->click();
        };
        {
            CloneDialog dialog;
            start(dialog);
            QTRY_COMPARE(dialog.findChild<QProgressBar *>()->value(), 45);
            QVERIFY(QFileInfo::exists(target));
            dialog.reject();
            QTRY_VERIFY(!QFileInfo::exists(target));
            QVERIFY(dialog.isVisible());
            QCOMPARE(dialog.findChild<QLabel *>(QStringLiteral("note"))->text(), QStringLiteral("Stopped."));
            start(dialog);
            QTRY_VERIFY(QFileInfo::exists(target + QStringLiteral("/rest")));
        }
        QVERIFY(!QFileInfo::exists(target)); // also if Fide quits meanwhile
    }

    void publishes()
    {
        if (QStandardPaths::findExecutable(QStringLiteral("git")).isEmpty())
            QSKIP("git is not installed");
        const auto run = [this](const QString &command, const char *folder = "p") {
            QProcess process;
            process.setWorkingDirectory(path(QString::fromLatin1(folder)));
            process.startCommand(QStringLiteral("git ") + command);
            process.waitForFinished();
            return QString::fromUtf8(process.readAllStandardOutput()).trimmed();
        };
        for (const char *command : {"init -b main", "config user.name Ada", "config user.email a@example.com", "config commit.gpgsign false"})
            run(QString::fromLatin1(command));
        write(QStringLiteral("p/a.txt"), "a\n");
        QDir().mkpath(path(QStringLiteral("server")));
        run(QStringLiteral("init --bare"), "server");
        const auto w = window();
        auto *panel = w->findChild<GitPanel *>();
        QTRY_VERIFY(!panel->topLevel().isEmpty());
        QSignalSpy messages(panel, &GitPanel::message);
        panel->push();
        QTRY_VERIFY(!messages.isEmpty() && messages.last()[0].toString().startsWith(QStringLiteral("Commit something first")));
        run(QStringLiteral("add ."));
        run(QStringLiteral("commit -m First"));
        panel->refresh();
        const auto dialog = [&] { return panel->findChild<PublishDialog *>(); };
        QTRY_VERIFY((panel->push(), QTest::qWait(100), dialog()));
        auto *go = dialog()->findChild<QPushButton *>(QStringLiteral("go"));
        QCOMPARE(go->text(), QStringLiteral("Sign In…"));
        dialog()->findChild<QComboBox *>(QStringLiteral("place"))->setCurrentIndex(2);
        QVERIFY(!go->isEnabled());
        dialog()->findChild<QLineEdit *>(QStringLiteral("address"))->setText(path(QStringLiteral("server")));
        go->click();
        QTRY_COMPARE(run(QStringLiteral("log --format=%s main"), "server"), QStringLiteral("First"));
        QTRY_COMPARE(run(QStringLiteral("rev-parse --abbrev-ref main@{upstream}")), QStringLiteral("origin/main"));
        QTRY_VERIFY(!dialog());
    }

    void gitPanelActions()
    {
#ifdef Q_OS_WIN
        QSKIP("uses a shell script");
#endif
        if (QStandardPaths::findExecutable(QStringLiteral("git")).isEmpty())
            QSKIP("git is not installed");
        const auto run = [this](const QString &command) {
            QProcess process;
            process.setWorkingDirectory(path(QStringLiteral("p")));
            process.startCommand(QStringLiteral("git ") + command);
            process.waitForFinished();
            return QString::fromUtf8(process.readAllStandardOutput()).trimmed();
        };
        for (const char *command : {"init -b main", "config user.name Ada", "config user.email a@example.com", "config commit.gpgsign false"})
            run(QString::fromLatin1(command));
        write(QStringLiteral("p/a.txt"), "a\n");
        write(QStringLiteral("p/[a].txt"), "b\n");
        write(QStringLiteral("p/deep/er/c.txt"), "c\n");
        // A stand-in for the program of GitHub.
        write(QStringLiteral("bin/gh"), "#!/bin/sh\necho \"$*\" >> \"$(dirname \"$0\")/calls\"\ncase \"$1 $2\" in\n"
            "  'pr list') echo '[{\"number\":7,\"title\":\"Fix <b>it</b>\",\"author\":{\"login\":\"ada\"},\"url\":\"https://github.com/me/app/pull/7\"}]' ;;\n"
            "  'pr diff') printf 'diff --git a/a.txt b/a.txt\\n--- a/a.txt\\n+++ b/a.txt\\n@@ -1 +1 @@\\n-a\\n+patched\\n' ;;\n"
            "  'issue list') echo '[]' ;;\n"
            "  *) echo 'To get started, please run:  gh auth login' >&2; exit 4 ;;\nesac\n");
        QFile::setPermissions(path(QStringLiteral("bin/gh")), QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
        const QByteArray before = qgetenv("PATH");
        qputenv("PATH", path(QStringLiteral("bin")).toUtf8() + ':' + before);
        const auto restore = qScopeGuard([&] { qputenv("PATH", before); });

        const auto w = window();
        auto *panel = w->findChild<GitPanel *>();
        auto *list = panel->findChild<QTreeWidget *>(QStringLiteral("changes"));
        auto *message = panel->findChild<QPlainTextEdit *>(QStringLiteral("message"));
        auto *all = panel->findChild<QCheckBox *>(QStringLiteral("stageAll"));
        auto *amend = panel->findChild<QCheckBox *>(QStringLiteral("amend"));
        auto *commit = panel->findChild<QPushButton *>(QStringLiteral("commit"));
        auto *commitAndPush = panel->findChild<QPushButton *>(QStringLiteral("commitAndPush"));
        auto *push = panel->findChild<QToolButton *>(QStringLiteral("push"));
        auto *tabs = panel->findChild<QTabBar *>();
        QTRY_COMPARE(list->topLevelItemCount(), 3);
        entry(*w, QStringLiteral("git.commit"))->trigger();
        QCOMPARE(QApplication::focusWidget(), message);

        // All of them, none, one, and the selected ones.
        all->click();
        QTRY_COMPARE(run(QStringLiteral("diff --cached --name-only")).split(u'\n').size(), 3);
        QTRY_COMPARE(all->checkState(), Qt::Checked);
        all->click();
        QTRY_COMPARE(all->checkState(), Qt::Unchecked);
        QTRY_COMPARE(run(QStringLiteral("diff --cached --name-only")), QString());
        const auto row = [&](const QString &name) { return list->findItems(name, Qt::MatchExactly).value(0); };
        QTRY_COMPARE(row(QStringLiteral("[a].txt"))->checkState(0), Qt::Unchecked); // the list follows Git
        row(QStringLiteral("[a].txt"))->setCheckState(0, Qt::Checked);
        QTRY_COMPARE(all->checkState(), Qt::PartiallyChecked);
        QCOMPARE(run(QStringLiteral("diff --cached --name-only")), QStringLiteral("[a].txt")); // the name is no pattern
        row(QStringLiteral("a.txt"))->setSelected(true);
        row(QStringLiteral("c.txt"))->setSelected(true);
        row(QStringLiteral("a.txt"))->setCheckState(0, Qt::Checked);
        QTRY_COMPARE(all->checkState(), Qt::Checked);
        QVERIFY(row(QStringLiteral("c.txt"))->isSelected()); // although the list was read again

        // A message of several lines, and a change to that commit.
        QVERIFY(!commit->isEnabled());
        message->setPlainText(QStringLiteral("First\n\nmore"));
        QVERIFY(commit->isEnabled());
        QTest::keyClick(message, Qt::Key_Return, Qt::ControlModifier);
        QTRY_COMPARE(run(QStringLiteral("log --format=%B")), QStringLiteral("First\n\nmore"));
        QTRY_COMPARE(list->topLevelItemCount(), 0);
        QVERIFY(list->isHidden());
        QVERIFY(message->toPlainText().isEmpty());
        amend->setChecked(true);
        QTRY_COMPARE(message->toPlainText(), QStringLiteral("First\n\nmore"));
        message->setPlainText(QStringLiteral("Start"));
        commit->click();
        QTRY_COMPARE(run(QStringLiteral("log --format=%s")), QStringLiteral("Start"));
        QTRY_VERIFY(!amend->isChecked());

        // The first push makes the branch on the server.
        QProcess::execute(QStringLiteral("git"), {QStringLiteral("init"), QStringLiteral("-q"), QStringLiteral("--bare"), path(QStringLiteral("server.git"))});
        QVERIFY(commitAndPush->isHidden());
        panel->addRemote(path(QStringLiteral("server.git")));
        QTRY_VERIFY(!commitAndPush->isHidden());
        QVERIFY(!tabs->isTabVisible(2)); // on no website
        push->click();
        QTRY_COMPARE(run(QStringLiteral("rev-parse origin/main")), run(QStringLiteral("rev-parse main")));
        write(QStringLiteral("p/a.txt"), "a2\n");
        write(QStringLiteral("p/b[1].log"), "x\n");
        panel->refresh();
        QTRY_COMPARE(list->topLevelItemCount(), 2);
        panel->ignore({path(QStringLiteral("p/b[1].log"))});
        QTRY_VERIFY(!row(QStringLiteral("b[1].log")) && row(QStringLiteral(".gitignore")));
        QCOMPARE(read(QStringLiteral("p/.gitignore")), QByteArray("/b\\[1\\].log\n"));
        all->click();
        QTRY_COMPARE(all->checkState(), Qt::Checked);
        message->setPlainText(QStringLiteral("Second"));
        QTRY_VERIFY(commitAndPush->isEnabled());
        commitAndPush->click();
        QTRY_COMPARE(run(QStringLiteral("log --format=%s origin/main")), QStringLiteral("Second\nStart"));
        QTRY_VERIFY(push->isEnabled());

        // Putting some files aside: one deleted for the commit, one new, one with a name like a pattern.
        auto *stashes = panel->findChild<QListWidget *>(QStringLiteral("stashes"));
        auto *unstash = panel->findChild<QToolButton *>(QStringLiteral("unstash"));
        const auto idle = [&] { return push->isEnabled(); };
        QVERIFY(stashes->parentWidget()->isHidden());
        write(QStringLiteral("p/a.txt"), "other\n");
        write(QStringLiteral("p/[a].txt"), "aside\n");
        write(QStringLiteral("p/new.txt"), "new\n");
        run(QStringLiteral("rm -q deep/er/c.txt"));
        run(QStringLiteral("add a.txt"));
        panel->refresh();
        QTRY_COMPARE(list->topLevelItemCount(), 4);
        panel->stash(QStringLiteral("some: files"), {path(QStringLiteral("p/[a].txt")), path(QStringLiteral("p/new.txt")), path(QStringLiteral("p/deep/er/c.txt"))});
        QTRY_COMPARE(stashes->count(), 1);
        QVERIFY(!stashes->parentWidget()->isHidden());
        QCOMPARE(stashes->item(0)->text(), QStringLiteral("some: files"));
        QVERIFY(stashes->item(0)->data(RowDelegate::DetailRole).toString().startsWith(u"main · "));
        QTRY_COMPARE(list->topLevelItemCount(), 1);
        QCOMPARE(read(QStringLiteral("p/a.txt")), QByteArray("other\n"));
        QCOMPARE(read(QStringLiteral("p/[a].txt")), QByteArray("b\n"));
        QTRY_VERIFY(idle());
        QTRY_COMPARE(run(QStringLiteral("diff --cached --name-only")), QStringLiteral("a.txt")); // still chosen, and not in the stash
        QCOMPARE(run(QStringLiteral("stash show --name-only")), QStringLiteral("[a].txt\ndeep/er/c.txt"));
        QVERIFY(QFileInfo::exists(path(QStringLiteral("p/deep/er/c.txt"))) && !QFileInfo::exists(path(QStringLiteral("p/new.txt"))));
        // All the others. The older one is brought back by its button, though it has another number now.
        QTRY_VERIFY(idle());
        panel->stash({});
        QTRY_COMPARE(stashes->count(), 2);
        QCOMPARE(stashes->item(0)->text(), QStringLiteral("Changes without a note"));
        stashes->setCurrentRow(1);
        emit stashes->itemClicked(stashes->item(1));
        auto *stashed = w->findChild<HistoryView *>()->findChild<DiffView *>();
        QTRY_VERIFY(stashed->toPlainText().contains(QStringLiteral("+aside")));
        QVERIFY(stashed->toPlainText().contains(QStringLiteral("+new")));
        QTRY_VERIFY(unstash->isEnabled());
        unstash->click();
        QTRY_COMPARE(stashes->count(), 1);
        QCOMPARE(read(QStringLiteral("p/[a].txt")), QByteArray("aside\n"));
        QVERIFY(!QFileInfo::exists(path(QStringLiteral("p/deep/er/c.txt"))) && QFileInfo::exists(path(QStringLiteral("p/new.txt"))));
        // Keeping a copy, and conflicts, which keep it too.
        QTRY_VERIFY(idle());
        panel->unstash({}, true);
        QTRY_COMPARE(read(QStringLiteral("p/a.txt")), QByteArray("other\n"));
        QTRY_VERIFY(idle());
        QCOMPARE(run(QStringLiteral("stash list")).count(u'\n'), 0);
        QVERIFY(!run(QStringLiteral("stash list")).isEmpty());
        write(QStringLiteral("p/a.txt"), "mine\n");
        run(QStringLiteral("commit -q -m Mine -- a.txt"));
        entry(*w, QStringLiteral("git.unstash"))->trigger();
        QTRY_VERIFY(panel->isConflicted(path(QStringLiteral("p/a.txt"))));
        QCOMPARE(stashes->count(), 1);
        QTRY_VERIFY(idle());
        QTimer::singleShot(50, [] {
            if (auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget()))
                box->button(QMessageBox::Yes)->click();
        });
        panel->deleteStash(stashes->item(0)->data(Qt::UserRole).toString());
        QTRY_COMPARE(stashes->count(), 0);
        QVERIFY(stashes->parentWidget()->isHidden());
        run(QStringLiteral("reset -q --hard origin/main"));
        QFile::remove(path(QStringLiteral("p/new.txt")));

        // Undoing a commit that is only here.
        write(QStringLiteral("p/a.txt"), "a3\n");
        run(QStringLiteral("commit -am Third"));
        panel->refresh();
        QTRY_COMPARE(push->text(), QStringLiteral("1"));

        // The history in the panel: what is not pushed, a search, and a commit in the editor.
        tabs->setCurrentIndex(1);
        auto *commits = panel->findChild<CommitList *>()->findChild<QListWidget *>();
        QTRY_COMPARE(commits->count(), 3);
        QCOMPARE(commits->item(0)->text(), QStringLiteral("Third"));
        QVERIFY(commits->item(0)->toolTip().contains(QStringLiteral("Not pushed")));
        QVERIFY(!commits->item(1)->toolTip().contains(QStringLiteral("Not pushed")));
        emit commits->itemClicked(commits->item(1));
        auto *history = w->findChild<HistoryView *>();
        QVERIFY(history->isVisible());
        QTRY_VERIFY(history->findChild<DiffView *>()->toPlainText().contains(QStringLiteral("+a2")));
        QVERIFY(!history->findChild<QTreeWidget *>()->isVisible());
        panel->findChild<CommitList *>()->findChild<QLineEdit *>()->setText(QStringLiteral("START"));
        QTRY_COMPARE(commits->count(), 1);
        QCOMPARE(commits->item(0)->text(), QStringLiteral("Start"));
        panel->undoLastCommit();
        QTRY_COMPARE(run(QStringLiteral("log --format=%s -1")), QStringLiteral("Second"));
        QTRY_COMPARE(message->toPlainText(), QStringLiteral("Third"));
        QCOMPARE(read(QStringLiteral("p/a.txt")), QByteArray("a3\n"));
        QCOMPARE(tabs->currentIndex(), 0);

        // Tags and branches.
        QTRY_VERIFY(push->isEnabled());
        panel->createTag(QStringLiteral("v 1"), QStringLiteral("HEAD~1"));
        QTRY_COMPARE(run(QStringLiteral("rev-parse v-1")), run(QStringLiteral("rev-parse HEAD~1")));
        run(QStringLiteral("branch old"));
        QTRY_VERIFY(push->isEnabled());
        QTimer::singleShot(50, [] {
            if (auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget()))
                box->button(QMessageBox::Yes)->click();
        });
        panel->deleteBranch(QStringLiteral("old"));
        QTRY_COMPARE(run(QStringLiteral("branch --list old")), QString());

        // What is on the website.
        run(QStringLiteral("remote set-url origin git@github.com:me/app.git"));
        panel->refresh();
        QTRY_VERIFY(tabs->isTabVisible(2));
        QCOMPARE(tabs->tabText(2), QStringLiteral("GitHub"));
        QVERIFY(!QFileInfo::exists(path(QStringLiteral("bin/calls")))); // nobody is asked before the page is open
        tabs->setCurrentIndex(2);
        auto *page = panel->findChild<ForgePage *>();
        auto *requests = page->findChild<QListWidget *>();
        QTRY_COMPARE(requests->count(), 1);
        QCOMPARE(requests->item(0)->text(), QStringLiteral("Fix <b>it</b>"));
        emit requests->itemActivated(requests->item(0));
        QTRY_VERIFY(history->findChild<DiffView *>()->toPlainText().contains(QStringLiteral("+patched")));
        auto *view = page->findChild<QComboBox *>();
        view->setCurrentIndex(1);
        QTRY_VERIFY(read(QStringLiteral("bin/calls")).contains("issue list"));
        QTRY_VERIFY(requests->isHidden());
        view->setCurrentIndex(2);
        const auto signIn = [&] {
            for (const QPushButton *button : page->findChildren<QPushButton *>())
                if (button->text().startsWith(u"Sign In"))
                    return button->isVisible();
            return false;
        };
        QTRY_VERIFY(signIn());
        QVERIFY(read(QStringLiteral("bin/calls")).contains("-R github.com/me/app"));
        QUrl address;
        panel->readWebAddress(path(QStringLiteral("p/deep/er/c.txt")), 0, [&](const QUrl &url) { address = url; });
        QTRY_COMPARE(address.toString(), QStringLiteral("https://github.com/me/app/blob/%1/deep/er/c.txt#L1").arg(run(QStringLiteral("rev-parse origin/main"))));
        QVERIFY(w->close());
    }

    // ---- Backups ----

    void backups()
    {
        write(QStringLiteral("p/a.txt"), "one\n");
        write(QStringLiteral("p/b.txt"), "b\n");
        write(QStringLiteral("p/c.txt"), "c\n");
        const auto backups = [this] {
            int n = 0;
            for (QDirIterator it(path(QStringLiteral("config/data/backups")), {QStringLiteral("*.json")}, QDir::Files,
                                 QDirIterator::Subdirectories); it.hasNext(); it.next())
                ++n;
            return n;
        };
        const auto type = [this](MainWindow &w, const QString &name, const QString &text) {
            CodeEditor *e = w.openFile(path(name));
            e->setCursorPosition({0, 0});
            QTest::keyClicks(e, text);
            return e;
        };
        auto crashed = window();
        CodeEditor *a = type(*crashed, QStringLiteral("p/a.txt"), QStringLiteral("x"));
        QTRY_COMPARE(backups(), 1);
        entry(*crashed, QStringLiteral("file.save"))->trigger();
        QCOMPARE(backups(), 0); // saved, so there is nothing to lose
        QTest::keyClicks(a, QStringLiteral("unsaved "));
        type(*crashed, QStringLiteral("p/b.txt"), QStringLiteral("more "));
        type(*crashed, QStringLiteral("p/c.txt"), QStringLiteral("new "));
        QTRY_COMPARE(backups(), 3);

        // While it runs, a second window or program does not offer them.
        {
            const auto other = window();
            QVERIFY(other->findChild<QFrame *>(QStringLiteral("recovery"))->isHidden());
        }
        Backups::crashForTesting();
        write(QStringLiteral("p/b.txt"), "changed\n"); // by another program
        QFile::remove(path(QStringLiteral("p/c.txt")));
        const auto next = window();
        auto *recovery = next->findChild<QFrame *>(QStringLiteral("recovery"));
        QVERIFY(!recovery->isHidden());
        recovery->findChildren<QPushButton *>().constFirst()->click();
        QVERIFY(recovery->isHidden());
        CodeEditor *restored = next->openFile(path(QStringLiteral("p/a.txt")));
        QCOMPARE(restored->text(), QStringLiteral("xunsaved one\n"));
        QVERIFY(restored->document()->isModified());
        QCOMPARE(read(QStringLiteral("p/a.txt")), QByteArray("xone\n"));
        restored = next->openFile(path(QStringLiteral("p/b.txt")));
        QCOMPARE(restored->text(), QStringLiteral("more b\n"));
        restored->undo();
        QCOMPARE(restored->text(), QStringLiteral("changed\n"));
        QCOMPARE(next->openFile(path(QStringLiteral("p/c.txt")))->text(), QStringLiteral("new c\n"));
        QCOMPARE(backups(), 2); // until they are saved; b has nothing to lose now
        entry(*next, QStringLiteral("file.saveAll"))->trigger();
        QCOMPARE(backups(), 0);
        QVERIFY(next->close());
        // The first window still has its text, but the test must not be asked about it.
        for (CodeEditor *e : crashed->findChildren<CodeEditor *>())
            e->document()->setModified(false);
    }

    // ---- Debugging ----

    void breakpointsInTheEditor()
    {
        const auto e = editor(QStringLiteral("a.py"), "a = 1\nb = 2\nc = 3\n");
        const int narrow = e->gutterWidth();
        e->toggleBreakpoint(1);
        QVERIFY(e->breakpoints().isEmpty()); // not a language with a debugger yet
        e->setDebuggable(true);
        QVERIFY(e->gutterWidth() > narrow);
        QSignalSpy edited(e.get(), &CodeEditor::breakpointsEdited);
        auto *gutter = e->findChild<QWidget *>(QStringLiteral("gutter"));
        const int height = e->fontMetrics().height();
        QTest::mouseClick(gutter, Qt::LeftButton, {}, {6, 4 + height + height / 2});
        QCOMPARE(edited.size(), 1);
        QCOMPARE(e->breakpoints(), QList<Breakpoint>({{1, true, {}, {}}}));
        // It goes along with its line.
        e->setCursorPosition({0, 0});
        e->textCursor().insertText(QStringLiteral("x = 0\n"));
        QCOMPARE(e->breakpoints().first().line, 2);
        QTRY_COMPARE(edited.size(), 2);
        e->setBreakpoints({{0, false, QStringLiteral("a > 1"), {}}, {99, true, {}, {}}});
        QCOMPARE(e->breakpoints().size(), 1);
        QCOMPARE(e->breakpoints().first().condition, QStringLiteral("a > 1"));
        e->toggleBreakpoint(0);
        QVERIFY(e->breakpoints().isEmpty());
        e->setPausedLine(1);
        QCOMPARE(e->pausedLine(), 1);
        e->setPausedLine(-1);
        QCOMPARE(e->pausedLine(), -1);
    }

    void expressionsUnderTheMouse()
    {
        const QString line = QStringLiteral("x = foo.bar->baz[1] + a::b.c(2.5) + 7");
        const auto at = [&](const QString &what) { return Editing::expressionAt(line, int(line.indexOf(what))); };
        QCOMPARE(at(QStringLiteral("x")), QStringLiteral("x"));
        QCOMPARE(at(QStringLiteral("foo")), QStringLiteral("foo"));
        QCOMPARE(at(QStringLiteral("bar")), QStringLiteral("foo.bar"));
        QCOMPARE(at(QStringLiteral("baz")), QStringLiteral("foo.bar->baz"));
        QCOMPARE(at(QStringLiteral("c(")), QStringLiteral("a::b.c"));
        QCOMPARE(at(QStringLiteral("7")), QString());
        QCOMPARE(at(QStringLiteral("+")), QString());
        QCOMPARE(Editing::expressionAt(line, 500), QString());
    }

    void breakpointsStayWithTheProject()
    {
        write(QStringLiteral("p/main.py"), "a = 1\nb = 2\n");
        const QString file = path(QStringLiteral("p/main.py"));
        {
            const auto w = window();
            CodeEditor *e = w->openFile(file);
            QVERIFY(e->isDebuggable());
            e->setCursorPosition({0, 1});
            entry(*w, QStringLiteral("debug.breakpoint"))->trigger();
            w->findChild<DebugPanel *>()->addWatch(QStringLiteral("a + 1"));
            w->close();
        }
        const auto w = window();
        QCOMPARE(w->currentEditor()->breakpoints(), QList<Breakpoint>({{1, true, {}, {}}}));
        QCOMPARE(w->findChild<DebugPanel *>()->watches(), QStringList{QStringLiteral("a + 1")});
        const auto *list = w->findChild<QTreeWidget *>(QStringLiteral("breakpoints"));
        QCOMPARE(list->topLevelItemCount(), 1);
        QCOMPARE(list->topLevelItem(0)->text(0), QStringLiteral("main.py:2"));
        list->topLevelItem(0)->setCheckState(0, Qt::Unchecked);
        QTRY_VERIFY(!w->currentEditor()->breakpoints().first().enabled);
    }

    void debuggerIds()
    {
        QSet<QString> ids;
        for (const ServerInfo &server : Languages::servers()) {
            QVERIFY2(!ids.contains(server.key), qPrintable(server.key));
            ids << server.key;
            QVERIFY2(!server.commands.isEmpty() && !server.name.isEmpty(), qPrintable(server.key));
        }
        // Whatever is run in the debugger names one that there is.
        for (const Plugin &plugin : Plugins::all())
            for (const QJsonValue &project : plugin.data[u"projects"].toArray())
                for (const QJsonValue &run : project[u"run"].toArray())
                    if (run.toObject().contains(u"debug"))
                        QVERIFY2(!Debugger::find(run[u"debug"][u"with"].toString()).key.isEmpty(), qPrintable(plugin.id));
    }

    void commandsForDebugging()
    {
        write(QStringLiteral("p/Cargo.toml"), "[package]\nversion = \"1\"\nname = \"my-app\"\n\n[dependencies]\nname = \"x\"\n");
        write(QStringLiteral("p/CMakeLists.txt"), "project(x)\nadd_executable(tool main.cpp)\nadd_executable(other IMPORTED)\n"
                                                  "add_executable(${name} b.cpp)\nqt_add_executable( gui WIN32 b.cpp)\nadd_library(lib a.cpp)\n");
        const Project project = Project::detect(path(QStringLiteral("p")));
        QStringList names;
        QString crate;
        for (const Command &command : project.runs) {
            names << command.name;
            if (command.name == u"cargo run")
                crate = command.details[u"debug"][u"program"].toString();
        }
        QCOMPARE(crate, QStringLiteral("${folder}/target/debug/my-app${exe}"));
#ifndef Q_OS_WIN
        QVERIFY(names.contains(QStringLiteral("tool")) && names.contains(QStringLiteral("gui")));
#endif
        QVERIFY(!names.contains(QStringLiteral("other")) && !names.contains(QStringLiteral("lib")));
    }

    void debugs_data()
    {
        QTest::addColumn<QString>("debugger");
        QTest::addColumn<QString>("needs");
        QTest::addColumn<QString>("target"); // empty: the current file
        QTest::addColumn<QString>("file");
        QTest::addColumn<QByteArray>("code");
     // what "total" is set to
        const QByteArray cpp = "#include <cstdio>\nint add(int a, int b)\n{\n    int sum = a + b;\n    return sum;\n}\n"
                               "int main()\n{\n    int total = 2;\n    total = add(total, 3);\n    std::printf(\"total %d\\n\", total);\n    return 0;\n}\n";
        QTest::newRow("cpp") << "native" << "c++" << "" << "main.cpp" << cpp;
        QTest::newRow("cmake") << "native" << "cmake" << "tool" << "main.cpp" << cpp;
        QTest::newRow("rust") << "rust-native" << "cargo" << "cargo run" << "src/main.rs" << QByteArray(
            "\nfn add(a: i32, b: i32) -> i32\n{\n    let sum = a + b;\n    return std::hint::black_box(sum);\n}\nfn main()\n{\n    let mut total = 2;\n    total = add(total, 3);\n    println!(\"total {}\", total);\n}\n");
        const QByteArray python = "def add(a, b):\n\n\n    sum = a + b\n    return sum\n\n\n\ntotal = 2\ntotal = add(total, 3)\nprint(\"total\", total)\n";
        QTest::newRow("python") << "debugpy" << "python3" << "main.py" << "main.py" << python;
        QTest::newRow("python file") << "debugpy" << "python3" << "" << "other.py" << python;
        const QByteArray js = "function add(a, b)\n{\n\n    const sum = a + b;\n    return sum;\n}\n\n\nlet total = 2;\ntotal = add(total, 3);\nconsole.log('total', total);\n";
        QTest::newRow("node") << "js-debug" << "node" << "start" << "main.js" << js;
        QTest::newRow("node file") << "js-debug" << "node" << "" << "main.js" << js;
        QTest::newRow("dart") << "dart-debug" << "dart" << "dart run" << "bin/tool.dart" << QByteArray(
            "int add(int a, int b)\n{\n\n  final sum = a + b;\n  return sum;\n}\nvoid main()\n{\n  var total = 2;\n  total = add(total, 3);\n  print('total $total');\n}\n");
        QTest::newRow("go") << "delve" << "go" << "go run" << "main.go" << QByteArray(
            "package main\nimport \"fmt\"\nfunc add(a int, b int) int {\n\tsum := a + b\n\treturn sum\n}\nfunc main() {\n\n\ttotal := 2\n\ttotal = add(total, 3)\n\tfmt.Println(\"total\", total)\n}\n");
    }

    // The same program in each language: line 10 calls add() in line 4.
    void debugs()
    {
        QFETCH(QString, debugger);
        QFETCH(QString, needs);
        QFETCH(QString, target);
        QFETCH(QString, file);
        QFETCH(QByteArray, code);
        if (Tools::find(needs).isEmpty())
            QSKIP(qPrintable(needs + QStringLiteral(" is not installed")));
        // Such as FIDE_TEST_JS_DEBUG="node …/dapDebugServer.js ${port} 127.0.0.1"
        const QString own = qEnvironmentVariable(qPrintable(QStringLiteral("FIDE_TEST_") + QString(debugger).replace(u'-', u'_').toUpper()));
#ifndef Q_OS_LINUX
        if (own.isEmpty())
            QSKIP("only where the debuggers are known to work");
#endif
        Languages::setConfiguredCommand(debugger, own);
        if (Languages::serverCommands(debugger).isEmpty())
            QSKIP(qPrintable(debugger + QStringLiteral(" is not installed")));
        write(QStringLiteral("p/") + file, code);
        write(QStringLiteral("p/CMakeLists.txt"), "cmake_minimum_required(VERSION 3.16)\nproject(x CXX)\nadd_executable(tool main.cpp)\n");
        write(QStringLiteral("p/Cargo.toml"), "[package]\nname = \"tool\"\nversion = \"0.1.0\"\nedition = \"2021\"\n");
        write(QStringLiteral("p/requirements.txt"));
        write(QStringLiteral("p/package.json"), "{\"scripts\": {\"start\": \"node main.js\"}}");
        write(QStringLiteral("p/pubspec.yaml"), "name: tool\nenvironment:\n  sdk: ^3.0.0\n");
        write(QStringLiteral("p/go.mod"), "module example\n\ngo 1.22\n");

        const auto w = window();
        const QString full = path(QStringLiteral("p/") + file);
        CodeEditor *e = w->openFile(full);
        auto *d = w->findChild<Debugger *>();
        auto *console = w->findChild<OutputView *>(QStringLiteral("console"));
        const auto log = qScopeGuard([&] {
            if (QTest::currentTestFailed()) {
                QStringList all;
                for (const OutputView *view : w->findChildren<OutputView *>())
                    all << view->text();
                qWarning().noquote() << all.join(QStringLiteral("\n----\n"));
            }
        });
        for (QComboBox *box : w->findChildren<QComboBox *>())
            if (box->toolTip() == u"What to run")
                box->setCurrentText(target.isEmpty() ? QStringLiteral("Current File") : target);
        e->toggleBreakpoint(9);
        entry(*w, QStringLiteral("debug.start"))->trigger();
        QTRY_VERIFY_WITH_TIMEOUT(d->state() == Debugger::Paused, 15000);
        QCOMPARE(e->pausedLine(), 9);
        QTRY_VERIFY(d->isVerified(full, 9));
        QVERIFY(!w->findChild<QTreeWidget *>(QStringLiteral("frames"))->topLevelItem(0)->text(0).isEmpty());
        // The variables of the function are shown without a click.
        auto *variables = w->findChild<QTreeWidget *>(QStringLiteral("variables"));
        const auto value = [&](const QString &name) {
            for (QTreeWidgetItemIterator it(variables); *it; ++it)
                if ((*it)->text(0) == name && (*it)->parent())
                    return (*it)->text(1);
            return QString();
        };
        QTRY_COMPARE_WITH_TIMEOUT(value(QStringLiteral("total")), QStringLiteral("2"), 10000);

        d->stepInto();
        QTRY_VERIFY_WITH_TIMEOUT(d->state() == Debugger::Paused, 10000);
        for (int i = 0; i < 3 && e->pausedLine() < 3; ++i) { // some stop at the start of the function first
            d->stepOver();
            QTRY_VERIFY_WITH_TIMEOUT(d->state() == Debugger::Paused, 10000);
        }
        QCOMPARE(e->pausedLine(), 3);
        QVERIFY(d->frames().size() >= 2);
        for (int i = 0; i < 3 && e->pausedLine() < 4; ++i) { // Dart stops twice in the line
            d->stepOver();
            QTRY_VERIFY_WITH_TIMEOUT(d->state() == Debugger::Paused, 10000);
        }
        QCOMPARE(e->pausedLine(), 4);
        QTRY_COMPARE_WITH_TIMEOUT(value(QStringLiteral("sum")), QStringLiteral("5"), 10000);
        QString result;
        d->evaluate(QStringLiteral("a + b"), QStringLiteral("watch"), [&](bool ok, const DebugVariable &v) { result = ok ? v.value : QStringLiteral("error: ") + v.value; });
        if (debugger != u"rust-native")
            QTRY_COMPARE_WITH_TIMEOUT(result, QStringLiteral("5"), 10000);
        d->selectFrame(1);
        QCOMPARE(e->pausedLine(), 9);
        QTRY_COMPARE_WITH_TIMEOUT(value(QStringLiteral("total")), QStringLiteral("2"), 10000);
        d->selectFrame(0);
        d->stepOut();
        QTRY_VERIFY_WITH_TIMEOUT(d->state() == Debugger::Paused, 10000);
        if (e->pausedLine() != 10) // some are in the next line already
            d->runTo(full, 10);
        QTRY_VERIFY_WITH_TIMEOUT(d->state() == Debugger::Paused, 10000);
        QCOMPARE(e->pausedLine(), 10);
        QTRY_COMPARE_WITH_TIMEOUT(value(QStringLiteral("total")), QStringLiteral("5"), 10000);
        d->resume();
        QTRY_VERIFY_WITH_TIMEOUT(!d->isActive(), 20000);
        QCOMPARE(e->pausedLine(), -1);
        QVERIFY(console->text().contains(QStringLiteral("total 5")));
        QVERIFY(entry(*w, QStringLiteral("run.run"))->isEnabled());

        // Stopping it halfway, and a condition that is never true.
        e->setBreakpoints({{9, true, {}, {}}});
        entry(*w, QStringLiteral("debug.start"))->trigger();
        QTRY_VERIFY_WITH_TIMEOUT(d->state() == Debugger::Paused, 15000);
        entry(*w, QStringLiteral("run.stop"))->trigger();
        QTRY_VERIFY_WITH_TIMEOUT(!d->isActive(), 5000);
        console->clear();
        d->setBreakpoints(full, {{9, true, QStringLiteral("total == 7"), {}}});
        entry(*w, QStringLiteral("debug.start"))->trigger();
        QTRY_VERIFY_WITH_TIMEOUT(console->text().contains(QStringLiteral("total 5")), 30000);
        QTRY_VERIFY_WITH_TIMEOUT(!d->isActive(), 20000);
    }

    void debuggedProgramsEndWithFide()
    {
#ifndef Q_OS_LINUX
        QSKIP("reads /proc");
#endif
        const QString own = qEnvironmentVariable("FIDE_TEST_DEBUGPY");
        if (own.isEmpty())
            QSKIP("FIDE_TEST_DEBUGPY is not set");
        Languages::setConfiguredCommand(QStringLiteral("debugpy"), own);
        write(QStringLiteral("p/main.py"), "import os, time\nopen('pid.tmp', 'w').write(str(os.getpid()))\nos.rename('pid.tmp', 'pid')\nwhile True:\n    time.sleep(0.1)\n");
        for (const bool close : {true, false}) { // the window, or only the session
            QFile::remove(path(QStringLiteral("p/pid")));
            const auto w = window();
            w->openFile(path(QStringLiteral("p/main.py")));
            entry(*w, QStringLiteral("debug.start"))->trigger();
            QTRY_VERIFY_WITH_TIMEOUT(QFile::exists(path(QStringLiteral("p/pid"))), 20000);
            const QString program = QStringLiteral("/proc/") + QString::fromLatin1(read(QStringLiteral("p/pid")));
            QVERIFY(QFile::exists(program));
            if (close)
                w->close();
            else
                entry(*w, QStringLiteral("run.stop"))->trigger();
            QTRY_VERIFY(!QFile::exists(program));
        }
    }

    // ---- Single tests ----

    void findsTests()
    {
        const auto w = window(); // the plugins need a project
        const QString root = path(QStringLiteral("p"));
        const auto ids = [&](const QString &name, const QByteArray &text) {
            QStringList out;
            for (const TestMark &test : TestFinder::find(TestFinder::entryFor(path(QStringLiteral("p/") + name), root), QString::fromUtf8(text)))
                out << QString::number(test.line) + u' ' + test.id;
            return out;
        };
        QCOMPARE(ids(QStringLiteral("test_a.py"), "def test_one():\n    pass\n\nclass TestB:\n    x = 1\n    def test_two(self): pass\n    def helper(self): pass\n\nasync def test_three(): pass\n# def test_no():\n"),
                 QStringList({"0 test_one", "3 TestB", "5 TestB::test_two", "8 test_three"}));
        QCOMPARE(ids(QStringLiteral("a.py"), "def test_one():\n    pass\n"), QStringList());
        QCOMPARE(ids(QStringLiteral("src/a.test.js"), "describe('a (b)', () => {\n  it(\"adds\", () => {});\n  // it('no')\n  test.only(`c`, f);\n});\ntest('d', f);\n"),
                 QStringList({"0 a (b)", "1 a (b) adds", "3 a (b) c", "5 d"}));
        QCOMPARE(ids(QStringLiteral("a_test.go"), "package a\n\nfunc TestX(t *testing.T) {\n}\nfunc helper() {}\n"), QStringList{"2 TestX"});
        write(QStringLiteral("p/pubspec.yaml"), "name: a\n");
        QCOMPARE(ids(QStringLiteral("test/a_test.dart"), "void main() {\n  group('g', () {\n    test('one', () {});\n  });\n  test(\n      'two', () {});\n}\n"),
                 QStringList({"1 g", "2 g one", "4 two"}));
        write(QStringLiteral("p/Cargo.toml"), "[package]\nname = \"a\"\n");
        QCOMPARE(ids(QStringLiteral("src/lib.rs"), "#[test]\nfn one() {}\n\n#[tokio::test]\n#[ignore]\nasync fn two() {}\nfn three() {}\n"),
                 QStringList({"0 one", "3 two"}));
        const Variables v = TestFinder::variables({0, {}, QStringLiteral("a (b) c-d")}, path(QStringLiteral("p/x/test_y.py")), root);
        QCOMPARE(v[QStringLiteral("pattern")], QStringList{QStringLiteral("a \\(b\\) c-d")});
        QCOMPARE(v[QStringLiteral("module")], QStringList{QStringLiteral("x.test_y")});
    }

    void runsTests_data()
    {
        QTest::addColumn<QString>("needs"); // a module of the test environment, or a program
        QTest::addColumn<QString>("file");
        QTest::addColumn<QByteArray>("code"); // two tests in a group if there are groups, the second one fails
        QTest::addColumn<QString>("debugger"); // empty: it cannot debug tests
        const QByteArray python = "import unittest\n\nclass TestSums(unittest.TestCase):\n    def test_good(self):\n        total = 5\n        self.assertEqual(total, 5)\n"
                                  "    def test_bad(self):\n        self.assertEqual(1, 5)\n";
        QTest::newRow("pytest") << "python" << "test_sums.py" << python << "debugpy";
        QTest::newRow("django") << "python" << "shop/tests_sums.py" << python << "debugpy";
        const QByteArray js = "describe('sums (all)', () => {\n\n  test('good', () => {\n    const total = 5;\n    if (total !== 5) throw new Error('no');\n  });\n\n"
                              "  test('bad', () => { throw new Error('no'); });\n});\n";
        QTest::newRow("node") << "node" << "sums.test.mjs" << "import { describe, test } from 'node:test';" + js << "js-debug";
        QTest::newRow("vitest") << "vitest" << "sums.test.js" << "import { describe, test } from 'vitest';" + js << "js-debug";
        QTest::newRow("jest") << "jest" << "sums.test.js" << js << "js-debug";
        QTest::newRow("dart") << "dart" << "test/sums_test.dart" << QByteArray(
            "import 'package:test/test.dart';\nvoid main() {\n  group('sums', () {\n    test('good', () {\n      final total = 5;\n      expect(total, 5);\n    });\n    test('bad', () { expect(1, 5); });\n  });\n}\n") << "dart-debug";
        QTest::newRow("flutter") << "flutter" << "test/sums_test.dart" << QByteArray(
            "import 'package:flutter_test/flutter_test.dart';\nvoid main() {\n  group('sums', () {\n    testWidgets('good', (tester) async {\n      final total = 5;\n      expect(total, 5);\n    });\n    test('bad', () { expect(1, 5); });\n  });\n}\n") << "flutter-debug";
        QTest::newRow("go") << "go" << "sums_test.go" << QByteArray(
            "package example\n\nimport \"testing\"\nfunc TestGood(t *testing.T) {\n\ttotal := 5\n\tif total != 5 { t.Fail() }\n}\nfunc TestBad(t *testing.T) { t.Fail() }\n") << "delve";
        QTest::newRow("rust") << "cargo" << "src/lib.rs" << QByteArray(
            "\n#[test]\nfn good() { assert_eq!(5, 5); }\n\n#[test]\nfn bad() { assert_eq!(1, 5); }\n") << "";
    }

    // Set FIDE_TEST_PROJECTS to a folder with "venv", "js" and "dart", "flutter" projects that have the test packages.
    void runsTests()
    {
        QFETCH(QString, needs);
        QFETCH(QString, file);
        QFETCH(QByteArray, code);
        QFETCH(QString, debugger);
        const QString projects = qEnvironmentVariable("FIDE_TEST_PROJECTS");
        if (projects.isEmpty())
            QSKIP("FIDE_TEST_PROJECTS is not set");
        const QString row = QString::fromLatin1(QTest::currentDataTag());
        const auto link = [&](const QString &from, const QString &to) { QVERIFY(QFile::link(projects + u'/' + from, path(QStringLiteral("p/") + to))); };
        if (needs == u"python")
            link(QStringLiteral("venv"), QStringLiteral(".venv"));
        if (row == u"django") {
            write(QStringLiteral("p/manage.py"), "import os, sys\nos.environ['DJANGO_SETTINGS_MODULE'] = 'settings'\nfrom django.core.management import execute_from_command_line\nexecute_from_command_line(sys.argv)\n");
            write(QStringLiteral("p/settings.py"), "SECRET_KEY = 'x'\n");
            write(QStringLiteral("p/shop/__init__.py"));
        }
        if (row == u"vitest" || row == u"jest") {
            link(QStringLiteral("js/node_modules"), QStringLiteral("node_modules"));
            write(QStringLiteral("p/package.json"), "{\"devDependencies\": {\"" + needs.toUtf8() + "\": \"*\"}}");
        }
        if (row == u"dart" || row == u"flutter") {
            for (const QString &name : {QStringLiteral("pubspec.yaml"), QStringLiteral("pubspec.lock"), QStringLiteral(".dart_tool")})
                link(row + u'/' + name, name);
        }
        write(QStringLiteral("p/go.mod"), "module example\n\ngo 1.22\n");
        if (row == u"rust")
            write(QStringLiteral("p/Cargo.toml"), "[package]\nname = \"tool\"\nversion = \"0.1.0\"\nedition = \"2021\"\n");
        const QString full = path(QStringLiteral("p/") + file);
        write(QStringLiteral("p/") + file, code);

        const QString own = qEnvironmentVariable(qPrintable(QStringLiteral("FIDE_TEST_") + QString(debugger).replace(u'-', u'_').toUpper()));
        if (!own.isEmpty())
            Languages::setConfiguredCommand(debugger, own);
        const auto w = window();
        CodeEditor *e = w->openFile(full);
        QTRY_VERIFY(e->testAtCursor() || (e->setCursorPosition({0, e->blockCount() - 1}), e->testAtCursor()));
        auto *output = w->findChildren<OutputView *>().value(1);
        const auto log = qScopeGuard([&] {
            if (QTest::currentTestFailed())
                for (const OutputView *view : w->findChildren<OutputView *>())
                    qWarning().noquote() << view->text().right(3000);
        });
        const int bad = int(code.left(code.lastIndexOf(row == u"go" ? "TestBad" : "bad")).count('\n'));
        const int good = int(code.left(code.indexOf(row == u"go" ? "TestGood" : "good")).count('\n'));
        QSignalSpy finished(w->findChild<RunController *>(), &RunController::testFinished);
        e->setCursorPosition({2, good});
        entry(*w, QStringLiteral("run.test"))->trigger();
        QTRY_COMPARE_WITH_TIMEOUT(finished.size(), 1, 40000);
        QVERIFY(finished[0][2].toBool());
        QVERIFY(finished[0][1].toString().contains(u"ood"));
        e->setCursorPosition({2, bad});
        entry(*w, QStringLiteral("run.test"))->trigger();
        QTRY_COMPARE_WITH_TIMEOUT(finished.size(), 2, 40000);
        QVERIFY(!finished[1][2].toBool());
        Q_UNUSED(output)

        if (debugger.isEmpty())
            return;
        if (Languages::serverCommands(debugger).isEmpty())
            QSKIP("the debugger is not installed");
        auto *d = w->findChild<Debugger *>();
        const int stop = int(code.left(code.indexOf("total")).count('\n')) + 1;
        e->toggleBreakpoint(stop);
        e->setCursorPosition({2, good});
        entry(*w, QStringLiteral("debug.test"))->trigger();
        QTRY_VERIFY_WITH_TIMEOUT(d->state() == Debugger::Paused, 40000);
        QCOMPARE(e->pausedLine(), stop);
        QString value;
        d->evaluate(QStringLiteral("total"), QStringLiteral("watch"), [&](bool, const DebugVariable &v) { value = v.value; });
        QTRY_COMPARE(value, QStringLiteral("5"));
        d->resume();
        QTRY_VERIFY_WITH_TIMEOUT(!d->isActive(), 20000);
    }

    // ---- .editorconfig ----

    void editorConfigPatterns()
    {
        const auto matches = [](const char *pattern, const char *path) { return EditorConfig::matches(QString::fromLatin1(pattern), QString::fromLatin1(path)); };
        QVERIFY(matches("*", "a.txt") && matches("*", "b/a.txt") && matches("*.py", "x/y.py") && !matches("*.py", "x.pyc"));
        QVERIFY(matches("*.{js,ts}", "a.ts") && !matches("*.{js,ts}", "a.tsx") && matches("{package.json,*.yml}", "x/package.json"));
        QVERIFY(matches("lib/**.js", "lib/a/b.js") && !matches("lib/*.js", "lib/a/b.js") && !matches("lib/*.js", "x/lib/b.js"));
        QVERIFY(matches("a/**/b", "a/b") && matches("a/**/b", "a/x/y/b"));
        QVERIFY(matches("[Mm]akefile", "makefile") && !matches("[!M]akefile", "Makefile") && matches("/top", "top") && !matches("/top", "x/top"));
        QVERIFY(matches("f{1..3}", "f2") && !matches("f{1..3}", "f4") && matches("{one}", "{one}") && matches("a?c", "abc") && matches("a.b+c", "a.b+c"));
        QVERIFY(matches("*.{a,b{c,d}}", "x.bd") && !matches("*.{a,b{c,d}}", "x.b"));
    }

    void editorConfigInTheEditor()
    {
        write(QStringLiteral(".editorconfig"), "root = true\n[*]\nindent_style = space\nindent_size = 3\ntrim_trailing_whitespace = true\n");
        write(QStringLiteral("p/.editorconfig"), "; comment\n[*]\ninsert_final_newline = true\n[*.go]\nindent_style=tab\nIndent_Size = tab\ntab_width = 8\n"
                                                 "[*.md]\ntrim_trailing_whitespace = unset\n[*.bat]\nend_of_line = CRLF\n");
        const auto go = editor(QStringLiteral("p/a.go"), "");
        QCOMPARE(go->settings().tabWidth, 8);
        QVERIFY(!go->settings().insertSpaces);
        const auto text = editor(QStringLiteral("p/a.txt"), "one  \n two\t");
        QCOMPARE(text->settings().tabWidth, 3);
        text->setCursorPosition({5, 1});
        QString error;
        QVERIFY(text->save(&error)); // on its own it changes nothing
        QCOMPARE(read(QStringLiteral("p/a.txt")), QByteArray("one  \n two\t"));
        QVERIFY(text->save(&error, true));
        QCOMPARE(read(QStringLiteral("p/a.txt")), QByteArray("one\n two\n"));
        QCOMPARE(text->cursorPosition(), QPoint(4, 1));
        text->undo();
        QCOMPARE(text->text(), QStringLiteral("one  \n two\t"));
        const auto markdown = editor(QStringLiteral("p/a.md"), "one  \ntwo\n");
        QVERIFY(markdown->save(&error, true));
        QCOMPARE(read(QStringLiteral("p/a.md")), QByteArray("one  \ntwo\n"));
        const auto batch = editor(QStringLiteral("p/a.bat"), "a\nb\n");
        QVERIFY(batch->save(&error, true));
        QCOMPARE(read(QStringLiteral("p/a.bat")), QByteArray("a\r\nb\r\n"));
        // Saving the rules applies them to the open files.
        const auto w = window();
        CodeEditor *e = w->openFile(path(QStringLiteral("p/a.txt")));
        CodeEditor *rules = w->openFile(path(QStringLiteral("p/.editorconfig")));
        rules->selectAll();
        rules->insertPlainText(QStringLiteral("root = true\n[*.txt]\nindent_size = 5\n"));
        entry(*w, QStringLiteral("file.save"))->trigger();
        QCOMPARE(e->settings().tabWidth, 5);
    }

    // ---- New versions ----

    void newVersions()
    {
        QCOMPARE(Updates::versionIn("{\"version\": \"2.10.1\"}"), QStringLiteral("2.10.1"));
        QCOMPARE(Updates::versionIn("{\"version\": \"2/../../evil\"}"), QString());
        QCOMPARE(Updates::versionIn("<html>"), QString());
        const auto reset = qScopeGuard([] { QCoreApplication::setApplicationVersion({}); });
        const qint64 now = QDateTime::currentSecsSinceEpoch(); // so that nothing is asked for
        const auto latest = [now](const QString &version) {
            Settings::setPluginState(QStringLiteral("updates"), QJsonObject{{QStringLiteral("enabled"), true}, {QStringLiteral("checked"), now}, {QStringLiteral("latest"), version}});
        };
        latest(QStringLiteral("2.10.0"));
        QCoreApplication::setApplicationVersion(QStringLiteral("2.9.1"));
        const auto w = window();
        auto *bar = w->findChild<QWidget *>(QStringLiteral("update"));
        QVERIFY(!bar->isHidden());
        QVERIFY(bar->findChild<QLabel *>()->text().contains(QStringLiteral("2.10.0")));
        Updates::skip(QStringLiteral("2.10.0"));
        QVERIFY(bar->isHidden());
        latest(QStringLiteral("2.9.1"));
        QCOMPARE(Updates::available(), QString());
        latest(QStringLiteral("2.9.2"));
        QCOMPARE(Updates::available(), QStringLiteral("2.9.2"));
        Updates::setEnabled(false);
        QCOMPARE(Updates::available(), QString());

        const QString sum(64, u'a');
        const QByteArray answer = "{\"version\": \"2.10.1\", \"sha256\": {\"windows\": \"" + sum.toLatin1() + "\", \"macos\": \"../x\"}}";
        QCOMPARE(Updates::checksumIn(answer, QStringLiteral("windows")), sum);
        QCOMPARE(Updates::checksumIn(answer, QStringLiteral("macos")), QString());
        QCOMPARE(Updates::checksumIn("{\"version\": \"2.10.1\"}", QStringLiteral("windows")), QString());
    }

    void downloadsNewVersion()
    {
        // On macOS it is a disk image with an app, elsewhere any file will do.
        QByteArray installer = QByteArray("installer").repeated(50000);
#ifdef Q_OS_MACOS
        const auto makeApp = [this](const QString &app, const QByteArray &text) {
            write(app + QStringLiteral("/Contents/MacOS/fide"), "#!/bin/sh\necho " + text + "\n");
            QFile::setPermissions(path(app + QStringLiteral("/Contents/MacOS/fide")), QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
            write(app + QStringLiteral("/Contents/Info.plist"), "<?xml version=\"1.0\"?><plist version=\"1.0\"><dict><key>CFBundleExecutable</key><string>fide</string>"
                                                                "<key>CFBundleIdentifier</key><string>test.fide</string></dict></plist>");
            QCOMPARE(QProcess::execute(QStringLiteral("codesign"), {QStringLiteral("--force"), QStringLiteral("--sign"), QStringLiteral("-"), path(app)}), 0);
        };
        makeApp(QStringLiteral("image/Fide.app"), "new");
        makeApp(QStringLiteral("apps/Fide.app"), "old");
        QCOMPARE(QProcess::execute(QStringLiteral("hdiutil"), {QStringLiteral("create"), QStringLiteral("-quiet"), QStringLiteral("-srcfolder"), path(QStringLiteral("image")),
                                                               path(QStringLiteral("fide.dmg"))}), 0);
        installer = read(QStringLiteral("fide.dmg"));
        Updates::appForTesting = path(QStringLiteral("apps/Fide.app"));
        const auto reset = qScopeGuard([] { Updates::appForTesting.clear(); });
#endif
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        bool slow = false;
        connect(&server, &QTcpServer::newConnection, this, [&] {
            QTcpSocket *socket = server.nextPendingConnection();
            connect(socket, &QTcpSocket::readyRead, socket, [&, socket] {
                const bool found = socket->readAll().contains("fide.dmg");
                socket->write(found ? "HTTP/1.1 200 OK\r\n" : "HTTP/1.1 404 No\r\n");
                socket->write("Connection: close\r\nContent-Length: " + QByteArray::number(found ? installer.size() : 0) + "\r\n\r\n");
                if (slow) { // progress is only reported now and then
                    socket->write(installer.first(1000));
                    return QTimer::singleShot(300, socket, [&, socket] { socket->write(installer.sliced(1000, 1000)); });
                }
                if (found)
                    socket->write(installer);
                socket->disconnectFromHost();
            });
        });
        const QString address = QStringLiteral("http://127.0.0.1:%1/").arg(server.serverPort());
        const QUrl file(address + QStringLiteral("fide.dmg"));
        const QString sum = QString::fromLatin1(QCryptographicHash::hash(installer, QCryptographicHash::Sha256).toHex());
        Updates *updates = Updates::instance();
        const auto stop = qScopeGuard([&] { updates->cancel(); });

        // Nothing stays if it is not the expected file, or not there.
        for (const auto &[url, expected] : {std::pair(file, QString(64, u'0')), std::pair(file, QString()), std::pair(QUrl(address + QStringLiteral("missing")), sum)}) {
            updates->download(url, expected);
            QCOMPARE(updates->state(), Updates::Downloading);
            QTRY_COMPARE(updates->state(), Updates::Idle);
            QVERIFY(!updates->error().isEmpty());
        }
        slow = true;
        updates->download(file, sum);
        QTRY_VERIFY(!updates->progress().isEmpty());
        updates->cancel();
        QCOMPARE(updates->state(), Updates::Idle);
        QCOMPARE(updates->error(), QString());

        slow = false;
        updates->download(file, sum);
        QTRY_VERIFY_WITH_TIMEOUT(updates->state() == Updates::Ready || updates->state() == Updates::Idle, 60000);
        QCOMPARE(updates->error(), QString());
        QCOMPARE(updates->state(), Updates::Ready);
        QCOMPARE(updates->finish(), QString()); // the user has not asked for it yet
#ifdef Q_OS_MACOS
        QVERIFY(read(QStringLiteral("apps/Fide.app/Contents/MacOS/fide")).contains("old"));
#endif
#ifndef Q_OS_WIN // it would start the installer
        updates->installAtExit({path(QStringLiteral("p")), path(QStringLiteral("q"))});
        QCOMPARE(updates->finish(), QString());
#ifdef Q_OS_MACOS
        QVERIFY(read(QStringLiteral("apps/Fide.app/Contents/MacOS/fide")).contains("new"));
#endif
        QCOMPARE(Updates::projectsToOpen(), QStringList({path(QStringLiteral("p")), path(QStringLiteral("q"))}));
        QCOMPARE(Updates::projectsToOpen(), QStringList());
#endif
        delete updates; // removes what it downloaded
        QCOMPARE(QDir(path(QStringLiteral("apps"))).entryList(QDir::AllEntries | QDir::Hidden | QDir::NoDotAndDotDot).size(),
                 Updates::appForTesting.isEmpty() ? 0 : 1);
    }

    void replacesProgram()
    {
        const auto fresh = [this] { return read(QStringLiteral("Fide.app/x")); };
        write(QStringLiteral("Fide.app/x"), "old");
        QVERIFY(!Updates::replace(path(QStringLiteral("Fide.app")), path(QStringLiteral("none.app")), path(QStringLiteral("old.app"))));
        QCOMPARE(fresh(), QByteArray("old"));
        write(QStringLiteral("new.app/x"), "new");
        QVERIFY(Updates::replace(path(QStringLiteral("Fide.app")), path(QStringLiteral("new.app")), path(QStringLiteral("old.app"))));
        QCOMPARE(fresh(), QByteArray("new"));
        QCOMPARE(read(QStringLiteral("old.app/x")), QByteArray("old"));
    }

    void releaseNotes()
    {
        const QString log = QStringLiteral("# Notes\n\nIntro\n\n## 2.10.0\n\n- ten\n\n## 2.9.1\n\n- nine\n\n## 2.9.0\n\n- old\n");
        const auto between = [&log](const char *after, const char *upTo) { return ReleaseNotes::between(log, QString::fromLatin1(after), QString::fromLatin1(upTo)); };
        QCOMPARE(between("2.9.0", "2.10.0"), QStringLiteral("## 2.10.0\n\n- ten\n\n## 2.9.1\n\n- nine"));
        QCOMPARE(between("2.9.0", "2.9.1"), QStringLiteral("## 2.9.1\n\n- nine"));
        QCOMPARE(between("", "2.9.0"), QStringLiteral("## 2.9.0\n\n- old"));
        QCOMPARE(between("2.10.0", "2.9.0"), QString());

        const auto reset = qScopeGuard([] { QCoreApplication::setApplicationVersion({}); });
        QCoreApplication::setApplicationVersion(QStringLiteral("2.1.1"));
        QCOMPARE(ReleaseNotes::unseen(), QString()); // Fide was just installed
        QCoreApplication::setApplicationVersion(QStringLiteral("2.2.1"));
        const QString notes = ReleaseNotes::unseen();
        QVERIFY(notes.startsWith(u"## 2.2.1") && notes.contains(u"## 2.2.0") && !notes.contains(u"## 2.1.1"));
        QCOMPARE(ReleaseNotes::unseen(), QString()); // only once
        QVERIFY(ReleaseNotes::all().contains(u"## 2.0.0"));

        // From a version that did not write down which one it was.
        Settings::setPluginState(QStringLiteral("notes"), {});
        Settings::addRecentProject(path(QStringLiteral("p")));
        const QString own = ReleaseNotes::unseen();
        QVERIFY(own.startsWith(u"## 2.2.1") && !own.contains(u"## 2.2.0"));

        ReleaseNotes dialog(notes, QStringLiteral("New"));
        QVERIFY(dialog.findChild<QTextBrowser *>()->toPlainText().contains(QStringLiteral("Chat with AI agents")));
    }
};

QTEST_MAIN(Features)
#include "features.moc"
