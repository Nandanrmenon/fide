#include "codeeditor.h"
#include "filetree.h"
#include "fluttersdk.h"
#include "highlighter.h"
#include "intellisense.h"
#include "lspclient.h"
#include "mainwindow.h"
#include "popuplist.h"
#include "settings.h"
#include "textfile.h"

#include <QApplication>
#include <QHelpEvent>
#include <QJsonArray>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QMessageBox>
#include <QTabWidget>
#include <QTemporaryDir>
#include <QTest>
#include <QTextBlock>
#include <QToolTip>
#include <QTreeWidget>

class Tests : public QObject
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

    static QStringList labels(const FileTree &tree)
    {
        QStringList out;
        for (QTreeWidgetItemIterator it(tree.findChild<QTreeWidget *>()); *it; ++it)
            out << (*it)->text(0);
        return out;
    }

    // Answers the next message box.
    static void answer(QMessageBox::StandardButton button)
    {
        QTimer::singleShot(50, [button] {
            auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget());
            QVERIFY(box);
            box->button(button)->click();
        });
    }

    static QJsonObject edit(QPoint start, QPoint end, const QString &text)
    {
        return {{QStringLiteral("range"), QJsonObject{{QStringLiteral("start"), Lsp::toJson(start)},
                                                      {QStringLiteral("end"), Lsp::toJson(end)}}},
                {QStringLiteral("newText"), text}};
    }

    // A window with the project p, connected to the real Dart language server.
    std::unique_ptr<MainWindow> dartWindow()
    {
        MainWindow::languageServerEnabled = true;
        auto window = std::make_unique<MainWindow>();
        window->setAttribute(Qt::WA_DeleteOnClose, false);
        window->show();
        window->activateWindow();
        window->openProject(path(QStringLiteral("p")));
        return window;
    }

    static PopupList *visiblePopup(const MainWindow &window)
    {
        const QList<PopupList *> popups = window.findChildren<PopupList *>();
        for (PopupList *popup : popups)
            if (popup->isVisible())
                return popup;
        return nullptr;
    }

private slots:
    void init()
    {
        m_dir = std::make_unique<QTemporaryDir>();
        Settings::setDirForTesting(path(QStringLiteral("config")));
        MainWindow::languageServerEnabled = false;
    }

    void textFileRoundTrip_data()
    {
        QTest::addColumn<QByteArray>("bytes");
        QTest::newRow("lf") << QByteArray("a\nb\n");
        QTest::newRow("crlf") << QByteArray("a\r\nb\r\n");
        QTest::newRow("bom") << QByteArray("\xEF\xBB\xBF" "a\n");
        QTest::newRow("no final newline") << QByteArray("a\nb");
        QTest::newRow("nbsp and emoji") << QByteArray("a\xC2\xA0" "b \xF0\x9F\x98\x80\n");
        QTest::newRow("empty") << QByteArray();
    }

    void textFileRoundTrip()
    {
        QFETCH(QByteArray, bytes);
        write(QStringLiteral("a.dart"), bytes);
        CodeEditor editor(path(QStringLiteral("a.dart")));
        QString error;
        QVERIFY2(editor.load(&error), qPrintable(error));
        QVERIFY(!editor.document()->isModified());
        QVERIFY2(editor.save(&error), qPrintable(error));
        QCOMPARE(read(QStringLiteral("a.dart")), bytes);
    }

    void binaryFilesAreRefused()
    {
        write(QStringLiteral("nul"), QByteArray("a\0b", 3));
        write(QStringLiteral("latin1"), "caf\xE9");
        TextFile file;
        QString error;
        QVERIFY(!TextFile::load(path(QStringLiteral("nul")), &file, &error));
        QVERIFY(!TextFile::load(path(QStringLiteral("latin1")), &file, &error));
    }

    void typing()
    {
        CodeEditor editor(path(QStringLiteral("a.dart")));
        QTest::keyClicks(&editor, QStringLiteral("  f() {}"));
        QTest::keyClick(&editor, Qt::Key_Left);
        QTest::keyClick(&editor, Qt::Key_Return);
        QTest::keyClicks(&editor, QStringLiteral("x;"));
        QCOMPARE(editor.text(), QStringLiteral("  f() {\n    x;\n  }"));

        editor.selectAll();
        QTest::keyClick(&editor, Qt::Key_Backtab, Qt::ShiftModifier);
        QCOMPARE(editor.text(), QStringLiteral("f() {\n  x;\n}"));
        QTest::keyClick(&editor, Qt::Key_Tab);
        QCOMPARE(editor.text(), QStringLiteral("  f() {\n    x;\n  }"));
        editor.undo();
        QCOMPARE(editor.text(), QStringLiteral("f() {\n  x;\n}"));
    }

    void tabAlignsToTheNextStop()
    {
        CodeEditor editor(path(QStringLiteral("a.dart")));
        QTest::keyClicks(&editor, QStringLiteral("abc"));
        QTest::keyClick(&editor, Qt::Key_Tab);
        QCOMPARE(editor.text(), QStringLiteral("abc "));
    }

    void dartHighlighting()
    {
        const QStringList lines = {
            QStringLiteral("class Foo { /* a /* b */"),
            QStringLiteral("still */ final x = 'v ${m['k']} w';"),
            QStringLiteral("var s = '''one"),
            QStringLiteral("two''' + 0xFF;"),
            QStringLiteral("var r = r'\\'; int y;"),
        };
        QTextDocument doc(lines.join(u'\n'));
        Highlighter h(&doc, Highlighter::Language::Dart);
        const auto check = [&](int line, const QString &word, Highlighter::Token token) {
            const QTextBlock block = doc.findBlockByNumber(line);
            const int at = int(block.text().indexOf(word));
            QVERIFY(at >= 0);
            for (const auto &range : block.layout()->formats()) {
                if (at >= range.start && at < range.start + range.length) {
                    QCOMPARE(range.format.foreground().color(), h.color(token));
                    return;
                }
            }
            QFAIL(qPrintable(word + QStringLiteral(" is not highlighted")));
        };
        check(0, QStringLiteral("class"), Highlighter::Keyword);
        check(0, QStringLiteral("Foo"), Highlighter::Type);
        check(1, QStringLiteral("still"), Highlighter::Comment);
        check(1, QStringLiteral("final"), Highlighter::Keyword);
        check(1, QStringLiteral("${"), Highlighter::Property);
        check(1, QStringLiteral("w'"), Highlighter::String);
        check(3, QStringLiteral("two"), Highlighter::String);
        check(3, QStringLiteral("0xFF"), Highlighter::Number);
        check(4, QStringLiteral("int"), Highlighter::Type);
    }

    void allLanguagesTerminate()
    {
        const QString text = QStringLiteral("<!-- a\n\n--> <b c=\"d\">\n```\n\nkey: 'v' # c\n{\"a\": -1.5}\n'''\n/*\n\"\\");
        for (int i = 0; i <= int(Highlighter::Language::Markdown); ++i) {
            QTextDocument doc(text);
            Highlighter h(&doc, Highlighter::Language(i));
            h.setDark(true);
        }
    }

    void tree()
    {
        write(QStringLiteral("p/lib/src/b.dart"));
        write(QStringLiteral("p/lib/file10.dart"));
        write(QStringLiteral("p/lib/file9.dart"));
        write(QStringLiteral("p/build/x.dart"));
        write(QStringLiteral("p/pubspec.yaml"));
        write(QStringLiteral("p/image.png"));
        FileTree tree;
        tree.setRoot(path(QStringLiteral("p")));
        QCOMPARE(labels(tree), QStringList({QStringLiteral("lib"), QStringLiteral("pubspec.yaml")}));

        tree.setRoot(path(QStringLiteral("p")), {QStringLiteral("lib")});
        QCOMPARE(labels(tree), QStringList({QStringLiteral("lib"), QStringLiteral("src"), QStringLiteral("file9.dart"),
                                            QStringLiteral("file10.dart"), QStringLiteral("pubspec.yaml")}));
        QCOMPARE(tree.expandedFolders(), QStringList({QStringLiteral("lib")}));

        tree.findChild<QLineEdit *>()->setText(QStringLiteral("B.D"));
        tree.refresh();
        QCOMPARE(labels(tree), QStringList({QStringLiteral("lib"), QStringLiteral("src"), QStringLiteral("b.dart")}));
        QCOMPARE(tree.expandedFolders(), QStringList({QStringLiteral("lib")}));
    }

    void configKeepsOtherKeys()
    {
        Settings::setConfigValue(QStringLiteral("chromePath"), QStringLiteral("/x"));
        Settings::setConfigValue(QStringLiteral("autoSave"), true);
        QCOMPARE(Settings::config()[u"chromePath"].toString(), QStringLiteral("/x"));
        QVERIFY(Settings::autoSave());
    }

    void colorSchemeApplies()
    {
        const auto isDark = [] { return QApplication::palette().color(QPalette::Base).lightnessF() < 0.5; };
        const bool system = isDark();
        for (const QString &scheme : {QStringLiteral("dark"), QStringLiteral("light"), QStringLiteral("dark")}) {
            Settings::setConfigValue(QStringLiteral("colorScheme"), scheme);
            Settings::applyColorScheme();
            QTRY_COMPARE(isDark(), scheme == u"dark");
        }
        Settings::setConfigValue(QStringLiteral("colorScheme"), QStringLiteral("system"));
        Settings::applyColorScheme();
        QTRY_COMPARE(isDark(), system);
    }

    void configuredSdkWins()
    {
#ifdef Q_OS_WIN
        const QString flutter = QStringLiteral("sdk/bin/flutter.bat");
        const QString dart = QStringLiteral("sdk/bin/cache/dart-sdk/bin/dart.exe");
#else
        const QString flutter = QStringLiteral("sdk/bin/flutter");
        const QString dart = QStringLiteral("sdk/bin/cache/dart-sdk/bin/dart");
#endif
        QCOMPARE(FlutterSdk::flutterInSdk(path(QStringLiteral("sdk"))), QString());
        for (const QString &tool : {flutter, dart}) {
            write(tool, "#!/bin/sh\n");
            QFile::setPermissions(path(tool), QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
        }
        FlutterSdk::saveConfigured(FlutterSdk::flutterInSdk(path(QStringLiteral("sdk"))));
        QCOMPARE(FlutterSdk::findFlutter(), path(flutter));
        QCOMPARE(QFileInfo(FlutterSdk::findDart()), QFileInfo(path(dart)));
    }

    void messagesAreSplit()
    {
        QByteArray buffer = "Content-Length: 2\r\n\r\n{}content-length:4\r\nX: y\r\n\r\n\xC3\xA9";
        QByteArray body;
        QVERIFY(Lsp::takeMessage(buffer, &body));
        QCOMPARE(body, QByteArray("{}"));
        QVERIFY(!Lsp::takeMessage(buffer, &body));
        buffer += "ab";
        QVERIFY(Lsp::takeMessage(buffer, &body));
        QCOMPARE(body, QByteArray("\xC3\xA9" "ab"));
        QVERIFY(buffer.isEmpty());
        buffer = "Bad: 1\r\n\r\nContent-Length: 1\r\n\r\nx";
        QVERIFY(Lsp::takeMessage(buffer, &body));
        QCOMPARE(body, QByteArray("x"));
    }

    void uris()
    {
        const QString file = path(QStringLiteral("a b#ü.dart"));
        QCOMPARE(Lsp::pathFromUri(Lsp::uriFromPath(file)), file);
#ifdef Q_OS_WIN
        QCOMPARE(Lsp::pathFromUri(QStringLiteral("file:///c%3A/x/y.dart")), QStringLiteral("C:/x/y.dart"));
#endif
    }

    void snippets_data()
    {
        QTest::addColumn<QString>("source");
        QTest::addColumn<QString>("text");
        QTest::addColumn<int>("start");
        QTest::addColumn<int>("length");
        QTest::newRow("plain") << "abc" << "abc" << -1 << 0;
        QTest::newRow("stops") << "f($2, ${1:x})$0" << "f(, x)" << 4 << 1;
        QTest::newRow("only end") << "f($0);" << "f();" << 2 << 0;
        QTest::newRow("nested") << "${1:a ${2:b} c}" << "a b c" << 0 << 5;
        QTest::newRow("choice") << "${1|one,two|}!" << "one!" << 0 << 3;
        QTest::newRow("escaped") << "\\$1 \\} $x" << "$1 } $x" << -1 << 0;
    }

    void snippets()
    {
        QFETCH(QString, source);
        const Snippet snippet = Snippet::expand(source);
        QTEST(snippet.text, "text");
        QTEST(int(snippet.start), "start");
        QTEST(int(snippet.length), "length");
    }

    void completionScores()
    {
        QCOMPARE(completionScore(QStringLiteral("set"), QStringLiteral("setState")), 0);
        QCOMPARE(completionScore(QStringLiteral("SET"), QStringLiteral("setState")), 1);
        QCOMPARE(completionScore(QStringLiteral("ss"), QStringLiteral("setState")), 2);
        QCOMPARE(completionScore(QStringLiteral("sx"), QStringLiteral("setState")), -1);
        QCOMPARE(completionScore(QStringLiteral("t"), QStringLiteral("setState")), -1);
    }

    void editsUseOriginalCoordinates()
    {
        CodeEditor editor(path(QStringLiteral("a.dart")));
        editor.setPlainText(QStringLiteral("one\ntwo\n"));
        editor.applyEdits({edit({0, 0}, {0, 0}, QStringLiteral("A")), edit({0, 0}, {0, 0}, QStringLiteral("B")),
                           edit({0, 1}, {3, 1}, QStringLiteral("2\n2")), edit({0, 9}, {0, 9}, QStringLiteral("end"))});
        QCOMPARE(editor.text(), QStringLiteral("ABone\n2\n2\nend"));
        editor.undo();
        QCOMPARE(editor.text(), QStringLiteral("one\ntwo\n"));
    }

    void comments()
    {
        CodeEditor editor(path(QStringLiteral("a.dart")));
        editor.setPlainText(QStringLiteral("  a\n\n// b"));
        editor.selectAll();
        editor.toggleComment();
        QCOMPARE(editor.text(), QStringLiteral("//   a\n\n// // b"));
        editor.toggleComment();
        QCOMPARE(editor.text(), QStringLiteral("  a\n\n// b"));
    }

    void languageServer()
    {
        if (FlutterSdk::findDart().isEmpty())
            QSKIP("needs the Dart SDK");
        write(QStringLiteral("p/pubspec.yaml"), "name: p\nenvironment:\n  sdk: ^3.0.0\n");
        write(QStringLiteral("p/lib/other.dart"), "/// Says **hi**.\nvoid greet(String name, int times) {}\n");
        write(QStringLiteral("p/lib/a.dart"),
              "import 'other.dart';\n\nvoid main() {\n  greet('x', 1);\n  int n = 'text';\n  \n}\n");
        const auto window = dartWindow();
        CodeEditor *editor = window->openFile(path(QStringLiteral("p/lib/a.dart")));
        auto *problems = window->findChild<QTreeWidget *>(QStringLiteral("problems"));

        // Diagnostics
        QTRY_VERIFY_WITH_TIMEOUT(!editor->diagnosticTextAt(editor->positionAt({12, 4})).isEmpty(), 30000);
        QTRY_VERIFY(problems->topLevelItemCount() > 0);

        // Completion of a class that needs an import
        editor->setFocus();
        editor->setCursorPosition({2, 5});
        QTest::keyClicks(editor, QStringLiteral("JsonEnc"));
        QTRY_VERIFY_WITH_TIMEOUT(visiblePopup(*window), 15000);
        QTRY_VERIFY(visiblePopup(*window)->texts().value(0).startsWith(QStringLiteral("JsonEncoder")));
        QTest::keyClick(editor, Qt::Key_Return);
        QVERIFY(!visiblePopup(*window));
        QVERIFY(editor->text().contains(QStringLiteral("\n  JsonEncoder")));
        QTRY_VERIFY_WITH_TIMEOUT(editor->text().startsWith(QStringLiteral("import 'dart:convert';\n")), 10000);
        QVERIFY(editor->textCursor().block().text().startsWith(QStringLiteral("  JsonEncoder")));

        // Signature help
        QTest::keyClicks(editor, QStringLiteral(";"));
        QTest::keyClick(editor, Qt::Key_Return);
        QTest::keyClicks(editor, QStringLiteral("greet('a',"));
        const auto signature = [&] {
            const QList<QLabel *> labels = window->findChildren<QLabel *>();
            for (const QLabel *label : labels)
                if (label->isVisible() && label->text().contains(QStringLiteral("<b><u>int times")))
                    return true;
            return false;
        };
        QTRY_VERIFY_WITH_TIMEOUT(signature(), 10000);
        QTest::keyClick(editor, Qt::Key_Escape);
        QVERIFY(!signature());
        QTest::keyClicks(editor, QStringLiteral(" 2);"));

        // Code actions
        const int call = int(editor->text().indexOf(QStringLiteral("int n")));
        editor->setCursorPosition(editor->pointAt(call + 4));
        editor->findChild<Intellisense *>()->triggerCodeActions();
        QTRY_VERIFY_WITH_TIMEOUT(visiblePopup(*window), 15000);
        PopupList *actions = visiblePopup(*window);
        const qsizetype remove = actions->texts().indexOf(QRegularExpression(QStringLiteral("^Remove .*unused.*|^Remove variable.*")));
        QVERIFY2(remove >= 0, qPrintable(actions->texts().join(u'|')));
        actions->move(int(remove));
        QTest::keyClick(editor, Qt::Key_Return);
        QTRY_VERIFY_WITH_TIMEOUT(!editor->text().contains(QStringLiteral("int n")), 10000);

        // Hover
        editor->setCursorPosition(editor->pointAt(int(editor->text().indexOf(QStringLiteral("greet"))) + 1));
        const QPoint point = editor->cursorRect().center() + QPoint(2, 0);
        QHelpEvent help(QEvent::ToolTip, point, editor->viewport()->mapToGlobal(point));
        QApplication::sendEvent(editor->viewport(), &help);
        QTRY_VERIFY_WITH_TIMEOUT(QToolTip::text().contains(QStringLiteral("Says")), 10000);
        QToolTip::hideText();

        // Go to definition in another file
        editor->findChild<Intellisense *>()->goToDefinition();
        QTRY_COMPARE_WITH_TIMEOUT(window->currentEditor()->path(), path(QStringLiteral("p/lib/other.dart")), 10000);
        QCOMPARE(window->currentEditor()->cursorPosition(), QPoint(5, 1));

        answer(QMessageBox::Discard);
        QVERIFY(window->close());
    }

    void workspaceIsRestored()
    {
        write(QStringLiteral("p/a b.dart"), "one\ntwo\n");
        write(QStringLiteral("p/c.dart"), "x\n");
        const QString project = path(QStringLiteral("p"));
        {
            MainWindow window;
            window.setAttribute(Qt::WA_DeleteOnClose, false);
            QVERIFY(window.openProject(project));
            window.openFile(path(QStringLiteral("p/a b.dart")))->setCursorPosition({2, 1});
            window.openFile(path(QStringLiteral("p/c.dart")));
            window.openFile(path(QStringLiteral("p/a b.dart")));
            window.close();
        }
        MainWindow window;
        window.openProject(project);
        QCOMPARE(window.findChild<QTabWidget *>(QStringLiteral("editors"))->count(), 2);
        QCOMPARE(window.currentEditor()->path(), path(QStringLiteral("p/a b.dart")));
        QCOMPARE(window.currentEditor()->cursorPosition(), QPoint(2, 1));
        QCOMPARE(Settings::recentProjects(), QStringList({project}));
    }

    void panelShortcut()
    {
        MainWindow window;
        window.setAttribute(Qt::WA_DeleteOnClose, false);
        window.show();
        window.activateWindow();
        QVERIFY(QTest::qWaitForWindowActive(&window));
        auto *problems = window.findChild<QTreeWidget *>(QStringLiteral("problems"));
        QVERIFY(!problems->isVisible());
        QTest::keyClick(&window, Qt::Key_J, Qt::ControlModifier);
        QVERIFY(problems->isVisible());
        QVERIFY(problems->height() > 50);
        QTest::keyClick(&window, Qt::Key_J, Qt::ControlModifier);
        QVERIFY(!problems->isVisible());
    }

    void unsavedChangesAreNotLost()
    {
        write(QStringLiteral("p/a.dart"), "x\n");
        MainWindow window;
        window.setAttribute(Qt::WA_DeleteOnClose, false);
        window.openProject(path(QStringLiteral("p")));
        window.show();
        window.openFile(path(QStringLiteral("p/a.dart")))->insertPlainText(QStringLiteral("new "));

        answer(QMessageBox::Cancel);
        QVERIFY(!window.close());
        QCOMPARE(read(QStringLiteral("p/a.dart")), QByteArray("x\n"));
        answer(QMessageBox::Save);
        QVERIFY(window.close());
        QCOMPARE(read(QStringLiteral("p/a.dart")), QByteArray("new x\n"));
    }
};

QTEST_MAIN(Tests)
#include "tests.moc"
