#include "codeeditor.h"
#include "filetree.h"
#include "fluttersdk.h"
#include "highlighter.h"
#include "mainwindow.h"
#include "settings.h"
#include "textfile.h"

#include <QApplication>
#include <QLineEdit>
#include <QPushButton>
#include <QMessageBox>
#include <QTabWidget>
#include <QTemporaryDir>
#include <QTest>
#include <QTextBlock>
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

private slots:
    void init()
    {
        m_dir = std::make_unique<QTemporaryDir>();
        Settings::setDirForTesting(path(QStringLiteral("config")));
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
        QCOMPARE(window.findChild<QTabWidget *>()->count(), 2);
        QCOMPARE(window.currentEditor()->path(), path(QStringLiteral("p/a b.dart")));
        QCOMPARE(window.currentEditor()->cursorPosition(), QPoint(2, 1));
        QCOMPARE(Settings::recentProjects(), QStringList({project}));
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
