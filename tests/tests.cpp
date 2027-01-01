#include "shortcuts.h"
#include "forge.h"
#include "codeeditor.h"
#include "diffview.h"
#include "filetree.h"
#include "findbar.h"
#include "flatstyle.h"
#include "devices.h"
#include "emulatorclient.h"
#include "gitpanel.h"
#include "highlighter.h"
#include "imageview.h"
#include "intellisense.h"
#include "lspclient.h"
#include "mainwindow.h"
#include "managedservers.h"
#include "markdown.h"
#include "newprojectdialog.h"
#include "outputview.h"
#include "plugins.h"
#include "pluginsdialog.h"
#include "popuplist.h"
#include "processrunner.h"
#include "project.h"
#include "projectfiles.h"
#include "quickopen.h"
#include "runcontroller.h"
#include "searchpanel.h"
#include "preferencesdialog.h"
#include "settings.h"
#include "sidepanel.h"
#include "terminalpanel.h"
#include "terminalscreen.h"
#include "terminalview.h"
#include "textfile.h"
#include "textsearch.h"
#include "tools.h"
#include "welcomewindow.h"

#include <QApplication>
#include <QBuffer>
#include <QClipboard>
#include <QCryptographicHash>
#include <QJsonDocument>
#include <QProcess>
#include <QHelpEvent>
#include <QJsonArray>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPushButton>
#include <QComboBox>
#include <QSignalSpy>
#include <QMenu>
#include <QMessageBox>
#include <QTabWidget>
#include <QTcpServer>
#include <QTcpSocket>
#include <QScopeGuard>
#include <QScrollBar>
#include <QStyleOption>
#include <QTemporaryDir>
#include <QTest>
#include <QTextBlock>
#include <QToolBar>
#include <QToolButton>
#include <QToolTip>
#include <QTreeWidget>

#ifdef Q_OS_UNIX
#include <csignal>
#endif

#ifdef Q_OS_MACOS
constexpr Qt::KeyboardModifiers kTerminalControl = Qt::MetaModifier;
constexpr Qt::KeyboardModifiers kTerminalCopy = Qt::ControlModifier;
#else
[[maybe_unused]] constexpr Qt::KeyboardModifiers kTerminalControl = Qt::ControlModifier;
[[maybe_unused]] constexpr Qt::KeyboardModifiers kTerminalCopy = Qt::ControlModifier | Qt::ShiftModifier;
#endif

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

    // Chooses an entry of the menus. Unlike a shortcut this works in a window that is not active.
    static void trigger(const MainWindow &window, const QString &text)
    {
        for (QAction *action : window.findChildren<QAction *>())
            if (action->text() == text)
                return action->trigger();
        QFAIL("no such action");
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
        MainWindow::languageServersEnabled = true;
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

    QString git(const QStringList &arguments) const
    {
        QProcess process;
        process.setWorkingDirectory(path(QStringLiteral("p")));
        process.start(QStringLiteral("git"), arguments);
        process.waitForFinished();
        return QString::fromUtf8(process.readAllStandardOutput()).trimmed();
    }

    static QStringList names(const QList<Command> &commands)
    {
        QStringList out;
        for (const Command &c : commands)
            out << c.name;
        return out;
    }

    // Opens a file, checks for an error in line 2 and completes a member after a dot.
    void checkServer(const QString &file, const QByteArray &source, const QString &member, int errorColumn)
    {
        write(QStringLiteral("p/") + file, source);
        MainWindow::languageServersEnabled = true;
        MainWindow window;
        window.setAttribute(Qt::WA_DeleteOnClose, false);
        window.show();
        window.activateWindow();
        window.openProject(path(QStringLiteral("p")));
        CodeEditor *editor = window.openFile(path(QStringLiteral("p/") + file));
        editor->setFocus();
        editor->setCursorPosition({1000, 2});
        QTest::keyClicks(editor, QStringLiteral("."));
        // Servers may need a moment before they know the types, so ask again.
        QTRY_VERIFY_WITH_TIMEOUT([&] {
            editor->findChild<Intellisense *>()->triggerCompletion();
            QTest::qWait(400);
            return visiblePopup(window) && visiblePopup(window)->texts().contains(member);
        }(), 25000);
        QTRY_VERIFY_WITH_TIMEOUT(!editor->diagnosticTextAt(editor->positionAt({errorColumn, 1})).isEmpty(), 15000);
        answer(QMessageBox::Discard);
        QVERIFY(window.close());
    }

    static QStringList ids(const QList<Plugin> &plugins)
    {
        QStringList out;
        for (const Plugin &plugin : plugins)
            out << plugin.id;
        return out;
    }

    void makeProgram(const QString &name, const QByteArray &script = "#!/bin/sh\n")
    {
        write(name, script);
        QFile::setPermissions(path(name), QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
    }

    // Adds a plugin with one language server.
    void addServer(const QJsonObject &managed, const QString &program = QStringLiteral("fide-test-server"))
    {
        const QJsonObject server = {{"id", "test"}, {"name", "Test"}, {"commands", QJsonArray{program + " --stdio"}},
                                    {"install", "Get it"}, {"managed", managed}, {"checks", QJsonObject{{program, "^works"}}}};
        write(QStringLiteral("test.json"),
              QJsonDocument(QJsonObject{{"id", "test"}, {"name", "Test"}, {"description", "Test"}, {"category", "Languages"},
                                        {"servers", QJsonArray{server}}}).toJson());
        QCOMPARE(Plugins::addFile(path(QStringLiteral("test.json"))), QString());
    }

    // Returns the error message.
    static QString installServer(const ServerInfo &server)
    {
        QString result = QStringLiteral("nothing happened");
        QObject context;
        connect(ManagedServers::instance(), &ManagedServers::finished, &context,
                [&](const ServerInfo &, const QString &error) { result = error; });
        QSignalSpy spy(ManagedServers::instance(), &ManagedServers::finished);
        ManagedServers::instance()->install(server);
        return spy.wait(20000) ? result : QStringLiteral("timed out");
    }

private slots:
    void init()
    {
        m_dir = std::make_unique<QTemporaryDir>();
        Settings::setDirForTesting(path(QStringLiteral("config")));
        if (!QByteArray(QTest::currentTestFunction()).startsWith("plugin"))
            Plugins::install(ids(Plugins::all()));
        MainWindow::languageServersEnabled = false;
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
        write(QStringLiteral("zero"), QByteArray("a\0b", 3));
        write(QStringLiteral("latin1"), "caf\xE9");
        TextFile file;
        QString error;
        QVERIFY(!TextFile::load(path(QStringLiteral("zero")), &file, &error));
        QVERIFY(!TextFile::load(path(QStringLiteral("latin1")), &file, &error));
    }

    void imagesOpenInTabs()
    {
        QDir().mkpath(path(QStringLiteral("p")));
        QImage image(400, 200, QImage::Format_ARGB32);
        image.fill(Qt::red);
        const QString file = path(QStringLiteral("p/a.png"));
        QVERIFY(image.save(file));
        write(QStringLiteral("p/b.svg"), "<svg xmlns='http://www.w3.org/2000/svg' width='10' height='20'/>");
        MainWindow::languageServersEnabled = false;
        const auto open = [&](MainWindow &window) {
            window.setAttribute(Qt::WA_DeleteOnClose, false);
            window.show();
            window.openProject(path(QStringLiteral("p")));
        };
        {
            MainWindow window;
            open(window);
            QVERIFY(window.openFile(path(QStringLiteral("p/b.svg")))); // is text
            QVERIFY(!window.openFile(file));
            QVERIFY(!window.openFile(file)); // the same tab again
            auto *tabs = window.findChild<QTabWidget *>(QStringLiteral("editors"));
            QCOMPARE(tabs->count(), 2);
            auto *view = qobject_cast<ImageView *>(tabs->currentWidget());
            QVERIFY(view);
            QCOMPARE(view->imageSize(), QSize(400, 200));
            QVERIFY(window.windowTitle().startsWith(u"a.png"));
            // Another program changes it.
            QVERIFY(image.scaled(300, 300).save(file));
            QTRY_COMPARE(view->imageSize(), QSize(300, 300));
            QVERIFY(window.close());
        }
        MainWindow window;
        open(window);
        auto *tabs = window.findChild<QTabWidget *>(QStringLiteral("editors"));
        QCOMPARE(tabs->count(), 2);
        QVERIFY(qobject_cast<ImageView *>(tabs->currentWidget()));
        trigger(window, QStringLiteral("Close Tab"));
        QCOMPARE(tabs->count(), 1);
        QVERIFY(window.close());
    }

    void imagesZoom()
    {
        QImage image(400, 200, QImage::Format_RGB32);
        image.fill(Qt::blue);
        QVERIFY(image.save(path(QStringLiteral("a.png"))));
        ImageView view(path(QStringLiteral("a.png")));
        view.resize(200, 200);
        view.show();
        QString error;
        QVERIFY2(view.load(&error), qPrintable(error));
        QCOMPARE(view.scale(), 0.5);
        QCOMPARE(view.horizontalScrollBar()->maximum(), 0);
        QTest::keyClick(&view, Qt::Key_1);
        QCOMPARE(view.scale(), 1.0);
        QCOMPARE(view.horizontalScrollBar()->value(), view.horizontalScrollBar()->maximum() / 2);
        QTest::keyClick(&view, Qt::Key_0);
        QCOMPARE(view.scale(), 0.5);

        write(QStringLiteral("bad.png"), QByteArray("\x89PNG\r\n\x1a\n\0\0", 10));
        ImageView bad(path(QStringLiteral("bad.png")));
        QVERIFY(!bad.load(&error));
        QVERIFY(!error.isEmpty());
        write(QStringLiteral("b.svg"), "<svg xmlns='http://www.w3.org/2000/svg' width='10' height='20'/>");
        ImageView drawing(path(QStringLiteral("b.svg")));
        QVERIFY2(drawing.load(&error), qPrintable(error));
        QCOMPARE(drawing.imageSize(), QSize(10, 20));
    }

    void markdownEditing()
    {
        CodeEditor editor(path(QStringLiteral("a.md")));
        const auto select = [&](int from, int to) {
            QTextCursor cursor = editor.textCursor();
            cursor.setPosition(from);
            cursor.setPosition(to, QTextCursor::KeepAnchor);
            editor.setTextCursor(cursor);
        };
        editor.setPlainText(QStringLiteral("one two"));
        select(3, 7); // with the space
        QTest::keyClick(&editor, Qt::Key_B, Qt::ControlModifier);
        QCOMPARE(editor.text(), QStringLiteral("one **two**"));
        QTest::keyClick(&editor, Qt::Key_B, Qt::ControlModifier);
        QCOMPARE(editor.text(), QStringLiteral("one two"));
        select(1, 1); // the word at the cursor
        QTest::keyClick(&editor, Qt::Key_I, Qt::ControlModifier);
        QCOMPARE(editor.text(), QStringLiteral("_one_ two"));
        select(6, 9);
        QTest::keyClick(&editor, Qt::Key_K, Qt::ControlModifier);
        QCOMPARE(editor.text(), QStringLiteral("_one_ [two](url)"));
        QCOMPARE(editor.textCursor().selectedText(), QStringLiteral("url"));

        editor.setPlainText(QStringLiteral("a\n\nb"));
        editor.selectAll();
        Markdown::toggleLines(&editor, Markdown::Line::Number);
        QCOMPARE(editor.text(), QStringLiteral("1. a\n\n2. b"));
        editor.selectAll();
        Markdown::toggleLines(&editor, Markdown::Line::Task);
        QCOMPARE(editor.text(), QStringLiteral("- [ ] a\n\n- [ ] b"));
        editor.selectAll();
        Markdown::toggleLines(&editor, Markdown::Line::Task);
        QCOMPARE(editor.text(), QStringLiteral("a\n\nb"));
        select(0, 0);
        for (const char *expected : {"# a", "## a", "### a", "a"}) {
            Markdown::cycleHeading(&editor);
            QCOMPARE(editor.text(), QLatin1String(expected) + QStringLiteral("\n\nb"));
        }

        editor.setPlainText(QStringLiteral("  9. a"));
        editor.moveCursor(QTextCursor::End);
        QTest::keyClick(&editor, Qt::Key_Return);
        QCOMPARE(editor.text(), QStringLiteral("  9. a\n  10. "));
        QTest::keyClick(&editor, Qt::Key_Return);
        QCOMPARE(editor.text(), QStringLiteral("  9. a\n"));
        editor.setPlainText(QStringLiteral("- [x] a"));
        editor.moveCursor(QTextCursor::End);
        QTest::keyClick(&editor, Qt::Key_Return);
        QCOMPARE(editor.text(), QStringLiteral("- [x] a\n- [ ] "));
        QCOMPARE(Markdown::anchor(QStringLiteral("Build from source!")), QStringLiteral("build-from-source"));
    }

    void markdownSnippets()
    {
        CodeEditor editor(path(QStringLiteral("a.md")));
        editor.setPlainText(QStringLiteral("```bash\none\n\n  two\n```\n```bash\nthree\n```\n\n- a\n\n  ```\n  four\n  ```\n"));
        MarkdownPreview preview;
        preview.resize(400, 600);
        preview.show();
        preview.setEditor(&editor);
        const QList<QToolButton *> buttons = preview.findChildren<QToolButton *>(QStringLiteral("copyCode"));
        const QStringList expected = {QStringLiteral("one\n\n  two"), QStringLiteral("three"), QStringLiteral("four")};
        QCOMPARE(buttons.size(), expected.size());
        for (qsizetype i = 0; i < buttons.size(); ++i) {
            QVERIFY(buttons[i]->isVisible());
            QVERIFY(preview.viewport()->rect().contains(buttons[i]->geometry()));
            buttons[i]->click();
            QCOMPARE(QGuiApplication::clipboard()->text(), expected[i]);
        }
    }

    void markdownHtml()
    {
        CodeEditor editor(path(QStringLiteral("a.md")));
        editor.setPlainText(QStringLiteral("<p align=\"center\">\n<img\n src=\"a.png\" width=\"60\">\n</p>\n\none<BR>two `<br>`\n\n"
                                           "<hr>\n\n```\n<img src=\"b\">\n```\n\n<h2 align=\"center\">Title</h2>\n\nlast"));
        MarkdownPreview preview;
        preview.setEditor(&editor);
        const QString text = preview.toPlainText();
        QVERIFY2(text.contains(u"one\ntwo <br>"), qPrintable(text));
        QVERIFY2(text.contains(u"<img src=\"b\">"), qPrintable(text));
        QVERIFY2(text.endsWith(u"Title\nlast"), qPrintable(text));
    }

    void markdownImages()
    {
        const auto png = [](QColor color) {
            QImage image(40, 30, QImage::Format_RGB32);
            image.fill(color);
            QByteArray bytes;
            QBuffer buffer(&bytes);
            image.save(&buffer, "PNG");
            return bytes;
        };
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        QStringList requests;
        connect(&server, &QTcpServer::newConnection, this, [&] {
            QTcpSocket *socket = server.nextPendingConnection();
            connect(socket, &QTcpSocket::readyRead, socket, [&, socket] {
                const QString target = QString::fromLatin1(socket->readAll().split(' ').value(1));
                requests << target;
                const QByteArray body = target.startsWith(u"/web.png") ? png(Qt::green) : QByteArray();
                socket->write((body.isEmpty() ? "HTTP/1.1 404 Not Found" : "HTTP/1.1 200 OK") + QByteArray("\r\nContent-Length: ")
                              + QByteArray::number(body.size()) + "\r\nConnection: close\r\n\r\n" + body);
                socket->disconnectFromHost();
            });
        });
        const QString address = QStringLiteral("http://127.0.0.1:%1/").arg(server.serverPort());
        write(QStringLiteral("p/top.png"), png(Qt::red));
        QDir().mkpath(path(QStringLiteral("p/.git")));
        QDir().mkpath(path(QStringLiteral("p/docs")));
        CodeEditor editor(path(QStringLiteral("p/docs/a.md")));
        MarkdownPreview preview;
        preview.resize(400, 400);
        preview.show();
        const auto shows = [&](QColor color) {
            const QImage shown = preview.viewport()->grab().toImage();
            for (int y = 0; y < shown.height(); ++y)
                for (int x = 0; x < shown.width(); ++x)
                    if (shown.pixelColor(x, y) == color)
                        return true;
            return false;
        };
        editor.setPlainText(QStringLiteral("![a](/top.png)\n\n![b](%1web.png?ref=heads)\n\n![c](%1missing.png)").arg(address));
        preview.setEditor(&editor);
        QVERIFY(shows(Qt::red)); // from the top of the repository
        QTRY_VERIFY(shows(Qt::green));
        // Neither again when the text changes, not even the one that failed.
        editor.appendPlainText(QStringLiteral("more"));
        QTRY_VERIFY(preview.toPlainText().contains(u"more"));
        QTest::qWait(1200);
        requests.sort();
        QCOMPARE(requests, (QStringList{QStringLiteral("/missing.png"), QStringLiteral("/web.png?ref=heads")}));
        QVERIFY(shows(Qt::green));
        // One that is still loading when the file is closed.
        editor.setPlainText(QStringLiteral("![d](%1web.png?2)").arg(address));
        QTRY_COMPARE(requests.size(), 3);
        preview.setEditor(nullptr);
        QTest::qWait(100);
    }

    // The buttons of snippets must not outlive the text they belong to.
    void markdownChangesWhileScrolled()
    {
        const QString code = QStringLiteral("```\ncode\n```\n\ntext\n\n");
        CodeEditor editor(path(QStringLiteral("a.md")));
        editor.resize(400, 300);
        editor.show();
        editor.setPlainText(code.repeated(50));
        MarkdownPreview preview;
        preview.resize(400, 300);
        preview.show();
        const auto buttons = [&] { return preview.findChildren<QToolButton *>(QStringLiteral("copyCode")).size(); };
        const auto scrollDown = [&] {
            QTRY_VERIFY(preview.verticalScrollBar()->maximum() > 0);
            preview.verticalScrollBar()->setValue(preview.verticalScrollBar()->maximum());
        };
        preview.setEditor(&editor);
        scrollDown();
        editor.setPlainText(code.repeated(40)); // typing
        QTRY_COMPARE(buttons(), 40);
        scrollDown();
        preview.resize(300, 300); // renders again too
        QTest::qWait(300);
        scrollDown();
        editor.setPlainText(QStringLiteral("nothing"));
        QTRY_COMPARE(buttons(), 0);
        editor.setPlainText(code.repeated(50));
        QTRY_COMPARE(buttons(), 50);
        scrollDown();
        preview.setEditor(nullptr); // the tab was closed
        QTRY_COMPARE(buttons(), 0);
    }

    void markdownPreview()
    {
        write(QStringLiteral("p/a.md"), "---\ntitle: hidden\n---\n# Title\n\nSome `code`\n");
        write(QStringLiteral("p/b.txt"), "text");
        QImage wide(3000, 100, QImage::Format_RGB32);
        wide.fill(Qt::red);
        QVERIFY(wide.save(path(QStringLiteral("p/wide.png"))));
        write(QStringLiteral("p/c.md"), "![a](wide.png)\n\n| A | B |\n| - | - |\n| ![a](wide.png) | ![b](wide.png) |\n\n"
                                            + QByteArray("line\n\n").repeated(100));
        MainWindow::languageServersEnabled = false;
        MainWindow window;
        window.setAttribute(Qt::WA_DeleteOnClose, false);
        window.show();
        window.openProject(path(QStringLiteral("p")));
        auto *preview = window.findChild<MarkdownPreview *>();
        QVERIFY(!preview->isVisible());
        CodeEditor *editor = window.openFile(path(QStringLiteral("p/a.md")));
        QVERIFY(preview->isVisible());
        QCOMPARE(preview->toPlainText(), QStringLiteral("Title\nSome code"));
        editor->moveCursor(QTextCursor::End);
        editor->insertPlainText(QStringLiteral("\nMore"));
        QTRY_COMPARE(preview->toPlainText(), QStringLiteral("Title\nSome code\nMore"));
        // It shows the same section as the editor.
        const QString filler = QStringLiteral("line\n\n").repeated(60);
        editor->setPlainText(filler + QStringLiteral("## Second\n\n") + filler.repeated(3));
        QTRY_VERIFY(preview->toPlainText().contains(u"Second"));
        editor->setCursorPosition({0, 120});
        editor->verticalScrollBar()->setValue(120);
        QTRY_VERIFY(preview->cursorForPosition({30, 30}).block().text() == u"Second"
                    || preview->cursorForPosition({30, 5}).block().text() == u"Second");
        trigger(window, QStringLiteral("Markdown Preview"));
        QVERIFY(!preview->isVisible());
        trigger(window, QStringLiteral("Markdown Preview"));
        QVERIFY(preview->isVisible());
        window.openFile(path(QStringLiteral("p/b.txt")));
        QVERIFY(!preview->isVisible());
        window.openFile(path(QStringLiteral("p/c.md")));
        QTRY_VERIFY(preview->verticalScrollBar()->maximum() > 0);
        QTRY_COMPARE(preview->horizontalScrollBar()->maximum(), 0);
        editor->document()->setModified(false);
        QVERIFY(window.close());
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
        Highlighter h(&doc, Languages::forFile(QStringLiteral("a.dart")));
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
        QVERIFY(Languages::all().size() > 30);
        for (const Language &language : Languages::all()) {
            QTextDocument doc(text);
            Highlighter h(&doc, language);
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
        QCOMPARE(labels(tree), QStringList({QStringLiteral("lib"), QStringLiteral("image.png"), QStringLiteral("pubspec.yaml")}));

        tree.setRoot(path(QStringLiteral("p")), {QStringLiteral("lib")});
        QCOMPARE(labels(tree), QStringList({QStringLiteral("lib"), QStringLiteral("src"), QStringLiteral("file9.dart"),
                                            QStringLiteral("file10.dart"), QStringLiteral("image.png"), QStringLiteral("pubspec.yaml")}));
        QCOMPARE(tree.expandedFolders(), QStringList({QStringLiteral("lib")}));

        tree.findChild<QLineEdit *>()->setText(QStringLiteral("B.D"));
        tree.refresh();
        QCOMPARE(labels(tree), QStringList({QStringLiteral("lib"), QStringLiteral("src"), QStringLiteral("b.dart")}));
        QCOMPARE(tree.expandedFolders(), QStringList({QStringLiteral("lib")}));
    }

    void filesSortNaturallyWithoutALanguage()
    {
        const QLocale before;
        const auto restore = qScopeGuard([&] { QLocale::setDefault(before); });
        QLocale::setDefault(QLocale::c());
        for (const char *name : {"p/a10.txt", "p/B1.txt", "p/a9.txt"})
            write(QString::fromLatin1(name));
        QStringList names;
        for (const ProjectEntry &entry : projectEntries(path(QStringLiteral("p"))))
            names << entry.name;
        QCOMPARE(names, QStringList({QStringLiteral("a9.txt"), QStringLiteral("a10.txt"), QStringLiteral("B1.txt")}));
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
#ifndef Q_OS_LINUX
        // Elsewhere the system's own Qt plugin changes the colors, which this one does not do.
        if (QGuiApplication::platformName() == u"offscreen")
            QSKIP("needs a screen");
#endif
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

    void flatStyleReplacesOnlyFusion()
    {
#ifdef Q_OS_MACOS
        QSKIP("macOS always has its own style");
#endif
        const auto isFlat = [] { return qobject_cast<FlatStyle *>(QApplication::style()) != nullptr; };
        Settings::applyColorScheme();
        QCOMPARE(isFlat(), !Settings::hasSystemStyle() || Settings::ownStyle());
        PreferencesDialog dialog;
        auto *choice = dialog.findChild<QComboBox *>(QStringLiteral("style"));
        QCOMPARE(choice != nullptr, Settings::hasSystemStyle());
        if (choice) {
            choice->setCurrentIndex(1);
            QVERIFY(isFlat());
            choice->setCurrentIndex(0);
            QVERIFY(!isFlat());
        }
        Settings::setOwnStyle(true);
        Settings::applyColorScheme();
        const auto restore = qScopeGuard([] {
            Settings::setOwnStyle(false);
            Settings::applyColorScheme();
        });
        QVERIFY(isFlat());

        QScrollBar bar(Qt::Vertical);
        bar.resize(12, 200);
        bar.setRange(0, 100);
        bar.setPageStep(100);
        QStyleOptionSlider option;
        option.initFrom(&bar);
        option.orientation = Qt::Vertical;
        option.maximum = 100;
        option.pageStep = 100;
        const auto slider = [&](int position) {
            option.sliderPosition = position;
            return QApplication::style()->subControlRect(QStyle::CC_ScrollBar, &option, QStyle::SC_ScrollBarSlider, &bar);
        };
        QCOMPARE(slider(0), QRect(0, 0, 12, 100));
        QCOMPARE(slider(100), QRect(0, 100, 12, 100));
    }

    void configuredProgramWins()
    {
#ifdef Q_OS_WIN
        const QString flutter = QStringLiteral("sdk/bin/flutter.bat");
        const QString dart = QStringLiteral("sdk/bin/cache/dart-sdk/bin/dart.exe");
#else
        const QString flutter = QStringLiteral("sdk/bin/flutter");
        const QString dart = QStringLiteral("sdk/bin/cache/dart-sdk/bin/dart");
#endif
        const QString name = QStringLiteral("flutter");
        QVERIFY(!Tools::setConfiguredPath(name, m_dir->path()));
        makeProgram(flutter);
        makeProgram(dart);
        QVERIFY(Tools::setConfiguredPath(name, path(QStringLiteral("sdk"))));
        QCOMPARE(QFileInfo(Tools::find(name)), QFileInfo(path(flutter)));
        QCOMPARE(QFileInfo(Tools::find(QStringLiteral("dart"))), QFileInfo(path(dart)));
        // The former GTK version's choice counts if there is none here.
        QVERIFY(Tools::setConfiguredPath(name, {}));
        QVERIFY(QFileInfo(Tools::find(name)) != QFileInfo(path(flutter)));
        write(QStringLiteral("config/flutter-sdk"), path(flutter).toUtf8());
        QCOMPARE(QFileInfo(Tools::find(name)), QFileInfo(path(flutter)));
    }

    void chosenProgramBringsItsNeighbours()
    {
#ifdef Q_OS_WIN
        const QString end = QStringLiteral(".exe");
#else
        const QString end;
#endif
        const QString node = QStringLiteral("node"), npm = QStringLiteral("npm");
        for (const char *name : {"old/node", "old/npm", "new/bin/node", "new/bin/npm", "other/npm"})
            makeProgram(QString::fromLatin1(name) + end);
        const QByteArray oldPath = qgetenv("PATH");
        const auto restore = qScopeGuard([&] { qputenv("PATH", oldPath); });
        qputenv("PATH", QDir::toNativeSeparators(path(QStringLiteral("old"))).toUtf8());
        const auto is = [&](const QString &program, const QString &file) {
            return QFileInfo(Tools::find(program)) == QFileInfo(path(file + end));
        };
        const auto first = [] {
            return QDir::fromNativeSeparators(Tools::environment().value(QStringLiteral("PATH")).section(QDir::listSeparator(), 0, 0));
        };
        QVERIFY(is(npm, QStringLiteral("old/npm")));
        QCOMPARE(first(), path(QStringLiteral("old")));
        QVERIFY(Tools::setConfiguredPath(node, path(QStringLiteral("new"))));
        QVERIFY(is(node, QStringLiteral("new/bin/node")));
        QVERIFY(is(npm, QStringLiteral("new/bin/npm")));
        QCOMPARE(first(), path(QStringLiteral("new/bin")));
        // An own choice counts more than a neighbour.
        QVERIFY(Tools::setConfiguredPath(npm, path(QStringLiteral("other"))));
        QVERIFY(is(npm, QStringLiteral("other/npm")));
        QVERIFY(is(node, QStringLiteral("new/bin/node")));
    }

    void pluginAndroidSdk()
    {
#ifdef Q_OS_WIN
        const QString end = QStringLiteral(".exe");
#else
        const QString end;
#endif
        const QByteArray oldHome = qgetenv("ANDROID_HOME");
        const auto restore = qScopeGuard([&] { qputenv("ANDROID_HOME", oldHome); });
        qputenv("ANDROID_HOME", path(QStringLiteral("given")).toUtf8());
        Plugins::install({QStringLiteral("android"), QStringLiteral("android-emulator")});
        const QString adb = QStringLiteral("adb");
        makeProgram(QStringLiteral("sdk/platform-tools/adb") + end);
        QJsonObject sdk;
        for (const QJsonObject &setting : Tools::settings())
            if (setting[u"key"].toString() == u"androidSdk")
                sdk = setting;
        QCOMPARE(Tools::settings().size(), 2); // the SDK once, and the JDK
        QCOMPARE(Tools::setting(sdk), path(QStringLiteral("given")));
        QVERIFY(!Tools::setSetting(sdk, m_dir->path()));
        QVERIFY(Tools::setSetting(sdk, path(QStringLiteral("sdk"))));
        QCOMPARE(QFileInfo(Tools::find(adb)), QFileInfo(path(QStringLiteral("sdk/platform-tools/adb") + end)));
        QCOMPARE(QDir::fromNativeSeparators(Tools::environment().value(QStringLiteral("ANDROID_HOME"))), path(QStringLiteral("sdk")));
        QVERIFY(Tools::setSetting(sdk, {}));
        QCOMPARE(Tools::setting(sdk), path(QStringLiteral("given")));
    }

    void pluginAndroidRuns()
    {
        Plugins::install({QStringLiteral("android")});
        QCOMPARE(ids(Plugins::companions(QStringLiteral("android"))), QStringList({"android-emulator"}));
        write(QStringLiteral("p/app/src/main/AndroidManifest.xml"));
        write(QStringLiteral("p/app/build.gradle.kts"));
        QCOMPARE(ids(Plugins::suggestedForProject(path(QStringLiteral("p")))), QStringList({"android-emulator"}));
        const Project project = Project::detect(path(QStringLiteral("p")));
        QCOMPARE(names(project.runs), QStringList({"Android App"}));
        QCOMPARE(project.runs[0].folder, path(QStringLiteral("p/app"))); // the tool runs the module it is started in
        const QJsonObject source = project.runs[0].details[u"devices"].toObject();
        const QList<Device> devices = Devices::parseDevices(source,
            "List of devices attached\r\n"
            "emulator-5554          device product:sdk model:sdk_gphone64 device:emu transport_id:1\r\n"
            "R58M         device usb:1-1 product:x model:SM_G973F device:beyond1 transport_id:2\r\n"
            "X1           unauthorized usb:1-2 transport_id:3\r\n"
            "emulator-5556          offline transport_id:4\r\n\r\n");
        QCOMPARE(devices.size(), 2);
        QCOMPARE(devices[0].id, QStringLiteral("emulator-5554"));
        QVERIFY(devices[0].emulator && !devices[1].emulator);
        QCOMPARE(devices[1].name, QStringLiteral("SM G973F"));
        const QList<Device> emulators = Devices::parseEmulators(source, "INFO    | Storing crashdata in: /tmp\nPixel_7a\r\nTV.1\n");
        QCOMPARE(emulators.size(), 2);
        QCOMPARE(emulators[0].id, QStringLiteral("Pixel_7a"));

        Plugins::turnDown({QStringLiteral("android-emulator")});
        QVERIFY(Plugins::suggestedForProject(path(QStringLiteral("p"))).isEmpty());
    }

    void preferencesFromTheWelcomeWindow()
    {
        WelcomeWindow window;
        window.setAttribute(Qt::WA_DeleteOnClose, false);
        window.show();
        bool found = false;
        QTimer::singleShot(100, [&] {
            auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
            QVERIFY(dialog);
            found = dialog->findChild<QLineEdit *>(QStringLiteral("androidSdk")) && dialog->findChild<QLineEdit *>(QStringLiteral("git"));
            dialog->close();
        });
        window.findChild<QAbstractButton *>(QStringLiteral("preferences"))->click();
        QVERIFY(found);
    }

    void recentProjectsInTheWelcomeWindow()
    {
        {
            WelcomeWindow window;
            window.setAttribute(Qt::WA_DeleteOnClose, false);
            window.show();
            QVERIFY(window.findChild<QListWidget *>()->isHidden());
        }
        for (const QString &name : {QStringLiteral("one"), QStringLiteral("two")}) {
            QDir().mkpath(path(name));
            Settings::addRecentProject(path(name));
        }
        WelcomeWindow window;
        window.setAttribute(Qt::WA_DeleteOnClose, false);
        window.show();
        const auto *list = window.findChild<QListWidget *>();
        QVERIFY(list->isVisible());
        QCOMPARE(list->count(), 2);
        QVERIFY(!list->item(0)->icon().isNull());
        QCOMPARE(list->currentItem()->data(Qt::UserRole).toString(), path(QStringLiteral("two"))); // the last one
        for (const QAbstractButton *button : window.findChildren<QToolButton *>())
            QVERIFY(!button->icon().isNull());
    }

    // Everything a plugin starts can be set in the preferences.
    void pluginProgramsCanBeChosen()
    {
        const QList<Plugin> all = Plugins::all(); // a copy, as installing reads the plugins again
        for (const Plugin &plugin : all) {
            QVERIFY(Plugins::installed().isEmpty());
            Plugins::install({plugin.id});
            const QStringList known = Tools::names();
            QVERIFY(known.contains(QStringLiteral("git")));
            const std::function<void(const QJsonValue &, QJsonObject)> check = [&](const QJsonValue &value, QJsonObject variables) {
                if (value.isArray())
                    for (const QJsonValue &item : value.toArray())
                        check(item, variables);
                const QJsonObject object = value.toObject();
                if (object.contains(u"variables"))
                    variables = object[u"variables"].toObject();
                for (auto it = object.begin(); it != object.end(); ++it) {
                    check(it.value(), variables);
                    if (!it->isString() || !QStringList{"command", "list", "emulators", "startEmulator"}.contains(it.key()))
                        continue;
                    const QString word = it->toString().section(u' ', 0, 0);
                    QStringList programs = {word};
                    if (word.startsWith(u"${")) {
                        programs.clear();
                        for (const QJsonValue &choice : variables[word.mid(2).chopped(1)].toArray())
                            programs << choice[u"value"].toString();
                        QVERIFY2(!programs.isEmpty(), qPrintable(plugin.id + u' ' + word));
                    }
                    for (const QString &program : std::as_const(programs))
                        if (!program.contains(u'/') && !program.contains(u'\\')) // the project's own
                            QVERIFY2(known.contains(program), qPrintable(plugin.id + u' ' + program));
                }
            };
            for (const QString &key : {QStringLiteral("projects"), QStringLiteral("templates"), QStringLiteral("panels")})
                check(plugin.data[key], {});
            for (const ServerInfo &server : Languages::servers())
                for (const QJsonValue &program : server.managed[u"needs"].toArray())
                    QVERIFY2(known.contains(program.toString()), qPrintable(plugin.id + u' ' + program.toString()));
            for (const QString &id : ids(Plugins::installed()))
                Plugins::remove(id);
        }
    }

    void projectPythonWins()
    {
#ifdef Q_OS_WIN
        const QString python = QStringLiteral("p/.venv/Scripts/python.exe");
#else
        const QString python = QStringLiteral("p/.venv/bin/python");
#endif
        makeProgram(python);
        QCOMPARE(QFileInfo(Tools::find(QStringLiteral("python"), path(QStringLiteral("p")))), QFileInfo(path(python)));
        QVERIFY(QFileInfo(Tools::find(QStringLiteral("python"))) != QFileInfo(path(python)));
    }

    // ---- Plugins. Tests called plugin... start without any installed. ----

    void pluginsForServices()
    {
        const auto suggested = [this](const char *address) {
            write(QStringLiteral("p/.git/config"), QByteArray("[core]\n\tbare = false\n[remote \"origin\"]\n\turl = ") + address + "\n\tfetch = +refs/heads/*:refs/remotes/origin/*\n");
            return ids(Plugins::suggestedForProject(path(QStringLiteral("p"))));
        };
        QCOMPARE(suggested("git@github.com:me/app.git"), QStringList({"github"}));
        QCOMPARE(suggested("https://github.com/me/app"), QStringList({"github"}));
        QCOMPARE(suggested("https://gitlab.com/me/app.git"), QStringList({"gitlab"}));
        QCOMPARE(suggested("ssh://git@gitlab.example.com:2222/me/app.git"), QStringList({"gitlab"}));
        QCOMPARE(suggested("https://example.com/me/github.git"), QStringList());
        QVERIFY(!Forge::parse(QStringLiteral("https://github.com/me/app")).isInstalled());
        Plugins::install({QStringLiteral("github")});
        QVERIFY(Forge::parse(QStringLiteral("https://github.com/me/app")).isInstalled());
        QVERIFY(!Forge::parse(QStringLiteral("https://gitlab.com/me/app")).isInstalled());
        QCOMPARE(suggested("https://github.com/me/app"), QStringList());
    }

    void pluginFilesAreValid()
    {
        const QStringList keys = {"id", "name", "version", "description", "category", "requires", "suggests", "languages", "servers", "debuggers", "tests",
                                  "tools", "paths", "environment", "settings", "projects", "templates", "panels", "suggestFor"};
        const QStringList commandKeys = {"name", "command", "folder", "when", "each", "options", "devices", "controls", "ask", "preview", "before", "debug"};
        static const QRegularExpression placeholder(QStringLiteral("\\$\\{(\\w+)\\}"));
        QVERIFY(Plugins::all().size() > 30);
        for (const Plugin &plugin : Plugins::all()) {
            const auto where = [&](const QString &what) { return qPrintable(plugin.id + QStringLiteral(": ") + what); };
            for (const QString &key : plugin.data.keys())
                QVERIFY2(keys.contains(key), where(key));
            for (const QString &id : plugin.needs)
                QVERIFY2(ids(Plugins::all()).contains(id), where(id));
            QVERIFY2(!plugin.description.isEmpty(), where(QStringLiteral("description")));
            for (const QJsonValue &project : plugin.data[u"projects"].toArray()) {
                QVERIFY2(project[u"when"].isObject() || project[u"when"].isArray(), where(project[u"name"].toString()));
                QStringList known = project[u"variables"].toObject().keys() + QStringList{"item", "device", "cores"};
                for (const QString &list : {QStringLiteral("run"), QStringLiteral("tasks")}) {
                    for (const QJsonValue &command : project[list].toArray()) {
                        const QString line = command[u"command"].toString();
                        for (const QString &key : command.toObject().keys())
                            QVERIFY2(commandKeys.contains(key), where(key));
                        QStringList names = known;
                        for (const QString &source : {QStringLiteral("options"), QStringLiteral("ask")})
                            for (const QJsonValue &option : command[source].toArray())
                                names << option[u"id"].toString();
                        for (auto it = placeholder.globalMatch(line); it.hasNext();) {
                            const QString name = it.next().captured(1);
                            QVERIFY2(names.contains(name), where(line));
                        }
                    }
                }
            }
            for (const QJsonValue &entry : plugin.data[u"templates"].toArray())
                QVERIFY2(entry[u"command"].toString().contains(u"${name}") || !entry[u"files"].toObject().isEmpty(),
                         where(entry[u"name"].toString()));
        }
        // Every pattern in every plugin is a valid regular expression, and every server is defined.
        Plugins::install(ids(Plugins::all()));
        QStringList servers;
        for (const ServerInfo &server : Languages::servers()) {
            servers << server.key;
            QVERIFY(!server.commands.isEmpty() && !server.installHint.isEmpty());
            for (const QJsonValue &pattern : server.checks)
                QVERIFY2(QRegularExpression(pattern.toString()).isValid(), qPrintable(server.key));
            if (server.managed.isEmpty())
                continue;
            QVERIFY2(!ManagedServers::folder(server).isEmpty(), qPrintable(server.key));
            QVERIFY2(server.managed.contains(u"commands") != server.managed.contains(u"files"), qPrintable(server.key));
            for (const QJsonValue &item : server.managed[u"files"].toObject()) {
                static const QRegularExpression sum(QStringLiteral("^[0-9a-f]{64}$"));
                if (item.isString())
                    QVERIFY2(server.managed.contains(u"github"), qPrintable(server.key));
                else
                    QVERIFY2(sum.match(item[u"sha256"].toString()).hasMatch()
                                 && item[u"url"].toString().startsWith(u"https://"), qPrintable(server.key));
            }
        }
        for (const Language &language : Languages::all())
            QVERIFY2(language->server.isEmpty() || servers.contains(language->server), qPrintable(language->id));
        const std::function<void(const QJsonValue &)> check = [&](const QJsonValue &value) {
            if (value.isArray())
                for (const QJsonValue &item : value.toArray())
                    check(item);
            const QJsonObject object = value.toObject();
            for (auto it = object.begin(); it != object.end(); ++it) {
                if (QStringList{"pattern", "namePattern", "emulatorPattern", "matching", "excluding", "openFrom", "preview"}.contains(it.key())
                    || (it.key() == u"lines"))
                    QVERIFY2(QRegularExpression(it->toString()).isValid(), qPrintable(it->toString()));
                check(it.value());
            }
        };
        for (const Plugin &plugin : Plugins::all())
            check(plugin.data);
    }

    void pluginManagedDownload()
    {
#ifdef Q_OS_WIN
        const QString program = QStringLiteral("fide-test-server.exe");
        const QString tar = qEnvironmentVariable("SystemRoot") + QStringLiteral("/System32/tar.exe");
#else
        const QString program = QStringLiteral("fide-test-server");
        const QString tar = QStringLiteral("tar");
#endif
        makeProgram(QStringLiteral("in/server-1.0/bin/") + program);
        QCOMPARE(QProcess::execute(tar, {"-czf", path(QStringLiteral("a.tar.gz")), "-C", path(QStringLiteral("in")), "server-1.0"}), 0);
        const QString sum = QString::fromLatin1(
            QCryptographicHash::hash(read(QStringLiteral("a.tar.gz")), QCryptographicHash::Sha256).toHex());
        const auto managed = [&](const QString &sha256) {
            return QJsonObject{{"files", QJsonObject{{"any", QJsonObject{
                {"url", QUrl::fromLocalFile(path(QStringLiteral("a.tar.gz"))).toString()}, {"sha256", sha256}}}}}};
        };

        // Another file than the one that was expected is not even unpacked.
        addServer(managed(QString(64, u'0')));
        ServerInfo server = Languages::servers().constFirst();
        QVERIFY(ManagedServers::available(server));
        QVERIFY(installServer(server).contains(QStringLiteral("checksum")));
        QVERIFY(!QFileInfo::exists(ManagedServers::folder(server)));
        addServer(managed({}));
        QVERIFY(installServer(Languages::servers().constFirst()).contains(QStringLiteral("checksum")));

        addServer(managed(sum));
        server = Languages::servers().constFirst();
        QVERIFY(Languages::serverCommands(QStringLiteral("test")).isEmpty());
        QCOMPARE(installServer(server), QString());
        const QString installed = ManagedServers::folder(server) + QStringLiteral("/server-1.0/bin/") + program;
        QCOMPARE(Languages::serverCommands(QStringLiteral("test")), QList<QStringList>({{installed, "--stdio"}}));
        QVERIFY(!QFileInfo::exists(ManagedServers::folder(server) + QStringLiteral("/download.archive")));

        // Without the mark that is written last it does not count.
        QVERIFY(QFile::rename(ManagedServers::folder(server) + QStringLiteral("/.fide-installed"), path(QStringLiteral("mark"))));
        QVERIFY(Languages::serverCommands(QStringLiteral("test")).isEmpty());
        QCOMPARE(installServer(server), QString());

        QCOMPARE(ManagedServers::instance()->remove(server), QString());
        QVERIFY(!QFileInfo::exists(ManagedServers::folder(server)));
        QVERIFY(Languages::serverCommands(QStringLiteral("test")).isEmpty());
    }

    void pluginManagedCommands()
    {
#ifdef Q_OS_WIN
        QSKIP("uses sh");
#endif
        const auto managed = [](const QJsonArray &commands, const QString &needs = QStringLiteral("sh")) {
            return QJsonObject{{"needs", QJsonArray{needs}}, {"commands", commands},
                               {"environment", QJsonObject{{"TEST_HOME", "${dir}/home"}}}};
        };
        addServer(managed({"sh -c true"}, QStringLiteral("fide-no-such-program")));
        QVERIFY(installServer(Languages::servers().constFirst()).contains(QStringLiteral("fide-no-such-program")));
        addServer(managed({"sh -c \"echo went wrong; exit 3\"", "touch bin"}));
        ServerInfo server = Languages::servers().constFirst();
        QVERIFY(installServer(server).endsWith(QStringLiteral("went wrong")));
        QVERIFY(!QFileInfo::exists(ManagedServers::folder(server)));
        addServer(managed({"sh -c true"}));
        QVERIFY(installServer(Languages::servers().constFirst()).contains(QStringLiteral("not in it")));

        // The second command runs a program of the first.
        addServer(managed({"sh -c \"mkdir bin; printf '#!/bin/sh\\necho works $TEST_HOME' > bin/fide-test-server; chmod +x bin/fide-test-server\"",
                           "sh -c \"echo $TEST_HOME > where\"", "fide-test-server"}));
        server = Languages::servers().constFirst();
        QCOMPARE(installServer(server), QString());
        const QString folder = ManagedServers::folder(server);
        QFile where(folder + QStringLiteral("/where"));
        QVERIFY(where.open(QIODevice::ReadOnly));
        QCOMPARE(QString::fromUtf8(where.readAll()).trimmed(), folder + QStringLiteral("/home"));
        QCOMPARE(ManagedServers::environment(folder + QStringLiteral("/bin/fide-test-server"))[QStringLiteral("TEST_HOME")],
                 folder + QStringLiteral("/home"));
        QVERIFY(ManagedServers::environment(QStringLiteral("/usr/bin/fide-test-server")).isEmpty());

        // The folder's name comes from the plugin and must stay inside Fide's own.
        QJsonObject outside = managed({"sh -c true"});
        for (const char *name : {"../x", "..", "/tmp/x", "a/b", ""}) {
            outside[u"folder"] = QString::fromLatin1(name);
            addServer(outside);
            QVERIFY(!ManagedServers::available(Languages::servers().constFirst()));
        }
    }

    void pluginInstallButton()
    {
#ifdef Q_OS_WIN
        QSKIP("uses sh");
#endif
        const QString slow = QStringLiteral("sh -c \"echo $$ > ../pid; sleep 30\"");
        const QString quick = QStringLiteral("sh -c \"echo > fide-test-server; chmod +x fide-test-server\"");
        const auto managed = [](const QString &command) { return QJsonObject{{"commands", QJsonArray{command}}}; };
        // One that is there but is something else does not count, see ServerInfo::checks.
        makeProgram(QStringLiteral("found/fide-test-server"), "#!/bin/sh\necho other\n");
        const QByteArray before = qgetenv("PATH");
        const auto restore = qScopeGuard([&] { qputenv("PATH", before); });
        qputenv("PATH", path(QStringLiteral("found")).toLocal8Bit() + ':' + before);

        for (const QString &command : {slow, quick}) {
            addServer(managed(command));
            const ServerInfo server = Languages::servers().constFirst();
            PreferencesDialog dialog;
            dialog.findChild<QListWidget *>(QStringLiteral("pages"))->setCurrentRow(4); // Languages
            dialog.show();
            const QTreeWidgetItem *item = dialog.findChild<QTreeWidget *>(QStringLiteral("languages"))->topLevelItem(0);
            auto *button = dialog.findChild<QPushButton *>(QStringLiteral("test"));
            QCOMPARE(item->text(2), QStringLiteral("Installed"));
            QVERIFY(!button->isVisible());
            QTRY_COMPARE(item->text(2), QStringLiteral("Not installed"));
            QVERIFY(button->isVisible());
            QCOMPARE(button->text(), QStringLiteral("Install"));
            QCOMPARE(item->text(1), QString());
            button->click();
            QCOMPARE(button->text(), QStringLiteral("Cancel"));
            if (command == slow) {
                const QString pid = QFileInfo(ManagedServers::folder(server)).path() + QStringLiteral("/pid");
                QTRY_VERIFY(QFileInfo(pid).size() > 0);
                button->click();
                QTRY_COMPARE(button->text(), QStringLiteral("Install"));
                QVERIFY(!QFileInfo::exists(ManagedServers::folder(server)));
                QFile file(pid);
                QVERIFY(file.open(QIODevice::ReadOnly));
                QVERIFY(QProcess::execute(QStringLiteral("sh"), {"-c", "kill -0 " + QString::fromUtf8(file.readAll()).trimmed()}) != 0);
                continue;
            }
            QTRY_COMPARE(item->text(2), QStringLiteral("Installed by Fide"));
            QVERIFY(item->text(1).startsWith(ManagedServers::folder(server)));
            QCOMPARE(button->text(), QStringLiteral("Remove"));
            answer(QMessageBox::Yes);
            button->click();
            QCOMPARE(item->text(2), QStringLiteral("Not installed"));
            QVERIFY(!QFileInfo::exists(ManagedServers::folder(server)));

            // With a command of the user's own there is nothing to install.
            Languages::setConfiguredCommand(QStringLiteral("test"), QStringLiteral("nowhere"));
            PreferencesDialog again;
            again.findChild<QListWidget *>(QStringLiteral("pages"))->setCurrentRow(4);
            again.show();
            QVERIFY(!again.findChild<QPushButton *>(QStringLiteral("test"))->isVisible());
        }
    }

    void pluginInstallAndRemove()
    {
        QVERIFY(Plugins::installed().isEmpty());
        QCOMPARE(Languages::forFile(QStringLiteral("a.dart"))->id, QStringLiteral("plaintext"));
        QCOMPARE(Languages::forFile(QStringLiteral("a.json"))->id, QStringLiteral("json")); // part of the base
        QVERIFY(Languages::servers().isEmpty());

        Plugins::install({QStringLiteral("flutter")});
        QCOMPARE(ids(Plugins::installed()), QStringList({"flutter", "dart"}));
        QCOMPARE(Languages::forFile(QStringLiteral("a.dart"))->server, QStringLiteral("dart"));
        QCOMPARE(ids(Plugins::dependents(QStringLiteral("dart"))), QStringList({"flutter"}));
        QVERIFY(Plugins::dependents(QStringLiteral("flutter")).isEmpty());

        Plugins::remove(QStringLiteral("flutter"));
        QCOMPARE(ids(Plugins::installed()), QStringList({"dart"}));
        Plugins::install({QStringLiteral("flutter")});
        Plugins::remove(QStringLiteral("dart"));
        QVERIFY(Plugins::installed().isEmpty());
        QCOMPARE(Languages::forFile(QStringLiteral("a.dart"))->id, QStringLiteral("plaintext"));
    }

    void pluginFromFile()
    {
        write(QStringLiteral("bad.json"), "{\"id\": \"../x\", \"name\": \"X\"}");
        QVERIFY(!Plugins::addFile(path(QStringLiteral("bad.json"))).isEmpty());
        write(QStringLiteral("bad.json"), "{");
        QVERIFY(!Plugins::addFile(path(QStringLiteral("bad.json"))).isEmpty());
        write(QStringLiteral("bad.json"), "{\"id\": \"x\", \"name\": \"X\", \"requires\": [\"nope\"]}");
        QVERIFY(Plugins::addFile(path(QStringLiteral("bad.json"))).contains(QStringLiteral("nope")));
        QVERIFY(Plugins::installed().isEmpty());

        write(QStringLiteral("mine.json"), "{\"id\": \"mine\", \"name\": \"Mine\", \"requires\": [\"make\"],\n"
            "            \"languages\": [{\"id\": \"foo\", \"name\": \"Foo\", \"suffixes\": [\"foo\"], \"keywords\": \"let\"}],\n"
            "            \"projects\": [{\"name\": \"Foo\", \"when\": {\"files\": [\"*.foo\"]},\n"
            "                          \"run\": [{\"name\": \"Run ${item}\", \"command\": \"foo ${item} \\\"a b\\\"\", \"each\": {\"folders\": \"apps\"}}]}]}");
        QCOMPARE(Plugins::addFile(path(QStringLiteral("mine.json"))), QString());
        QCOMPARE(ids(Plugins::installed()), QStringList({"mine", "make"}));
        QCOMPARE(Languages::forFile(QStringLiteral("x.foo"))->name, QStringLiteral("Foo"));
        write(QStringLiteral("p/x.foo"));
        write(QStringLiteral("p/apps/one two/y"));
        const Project project = Project::detect(path(QStringLiteral("p")));
        QCOMPARE(names(project.runs), QStringList({"Run one two"}));
        QCOMPARE(project.runs[0].arguments, QStringList({"one two", "a b"}));

        // A file with the id of an official plugin replaces it.
        write(QStringLiteral("make.json"), "{\"id\": \"make\", \"name\": \"My Make\"}");
        QCOMPARE(Plugins::addFile(path(QStringLiteral("make.json"))), QString());
        QCOMPARE(Plugins::installed()[1].name, QStringLiteral("My Make"));
        QVERIFY(!Plugins::installed()[1].official);
    }

    void pluginSuggestions()
    {
        write(QStringLiteral("p/pubspec.yaml"), "dependencies:\n  flutter:\n    sdk: flutter\n");
        write(QStringLiteral("p/a.dart"), "void main() {}\n");
        write(QStringLiteral("p/tool.rs"), "fn main() {}\n");
        MainWindow window;
        window.setAttribute(Qt::WA_DeleteOnClose, false);
        window.show();
        window.openProject(path(QStringLiteral("p")));
        CodeEditor *editor = window.openFile(path(QStringLiteral("p/a.dart")));
        auto *bar = window.findChild<QWidget *>(QStringLiteral("suggestion"));
        auto *targets = window.findChild<RunController *>()->toolBar()->findChild<QComboBox *>();
        const auto text = [&] { return bar->findChild<QLabel *>()->text(); };
        const auto click = [&](const QString &label) {
            for (QPushButton *button : bar->findChildren<QPushButton *>())
                if (button->text() == label)
                    button->click();
        };
        QVERIFY(bar->isVisible());
        QVERIFY2(text().endsWith(QStringLiteral(": Flutter")), qPrintable(text())); // Dart comes along
        QCOMPARE(targets->count(), 1);
        QCOMPARE(editor->language()->id, QStringLiteral("plaintext"));

        editor->insertPlainText(QStringLiteral("// "));
        click(QStringLiteral("Install"));
        QCOMPARE(ids(Plugins::installed()), QStringList({"flutter", "dart"}));
        QVERIFY(!bar->isVisible());
        QCOMPARE(targets->currentText(), QStringLiteral("Flutter App"));
        QCOMPARE(editor->language()->id, QStringLiteral("dart"));
        QVERIFY(!editor->document()->firstBlock().layout()->formats().isEmpty());
        QVERIFY(editor->document()->isModified());
        editor->undo();
        QVERIFY(!editor->document()->isModified());

        window.openFile(path(QStringLiteral("p/tool.rs")));
        QVERIFY(bar->isVisible());
        QVERIFY(text().endsWith(QStringLiteral(": Rust")));
        click(QStringLiteral("No Thanks"));
        QVERIFY(!bar->isVisible());
        QVERIFY(Plugins::suggestedForFile(QStringLiteral("a.rs")).isEmpty());
        QVERIFY(!Plugins::isInstalled(QStringLiteral("rust")));
        window.close();
    }

    void pluginDialog()
    {
        PluginsDialog dialog;
        dialog.show();
        const auto rows = [&] {
            QStringList out;
            for (QTreeWidgetItemIterator it(dialog.findChild<QTreeWidget *>(), QTreeWidgetItemIterator::NotHidden); *it; ++it)
                out << (*it)->text(0);
            return out;
        };
        dialog.findChild<QLineEdit *>()->setText(QStringLiteral("flutt"));
        QCOMPARE(rows(), QStringList({"Frameworks", "Flutter"}));
        dialog.findChild<QPushButton *>(QStringLiteral("flutter"))->click();
        QTRY_COMPARE(rows(), QStringList({"Installed", "Flutter"}));
        QVERIFY(Plugins::isInstalled(QStringLiteral("dart")));
        // A category has its plugins whether they are installed or not.
        auto *categories = dialog.findChild<QListWidget *>();
        const auto choose = [categories](const QString &name) { categories->setCurrentItem(categories->findItems(name, Qt::MatchExactly).value(0)); };
        choose(QStringLiteral("Frameworks"));
        QCOMPARE(rows(), QStringList({"Installed", "Flutter"}));
        choose(QStringLiteral("Languages"));
        QVERIFY(dialog.findChild<QTreeWidget *>()->isHidden()); // it says so instead
        dialog.findChild<QLineEdit *>()->clear();
        choose(QStringLiteral("Installed"));
        QCOMPARE(rows(), QStringList({"Installed", "Dart", "Flutter"}));
        choose(QStringLiteral("All"));
        answer(QMessageBox::Cancel);
        dialog.findChild<QPushButton *>(QStringLiteral("dart"))->click();
        QTest::qWait(150);
        QVERIFY(Plugins::isInstalled(QStringLiteral("dart")));
        answer(QMessageBox::Ok);
        dialog.findChild<QPushButton *>(QStringLiteral("dart"))->click();
        QTRY_VERIFY(Plugins::installed().isEmpty());
    }

    void pluginDevicesAndReload()
    {
#ifdef Q_OS_WIN
        QSKIP("uses shell scripts");
#endif
        // A stand-in for the Flutter tool, driven by the real Flutter plugin.
        makeProgram(QStringLiteral("sdk/bin/flutter"), "#!/bin/sh\n"
            "case \"$1\" in\n"
            "  devices) echo '[{\"id\":\"one\",\"name\":\"Device One\"},{\"id\":\"two\",\"name\":\"Device Two\"}]' ;;\n"
            "  emulators) echo 'none' ;;\n"
            "  run) echo \"args: $* in $PWD\"; echo \"Flutter run key commands.\"\n"
            "       while c=$(dd bs=1 count=1 2>/dev/null) && [ -n \"$c\" ]; do echo \"key $c\"; done ;;\n"
            "esac\n");
        Plugins::install({QStringLiteral("flutter")});
        QVERIFY(Tools::setConfiguredPath(QStringLiteral("flutter"), path(QStringLiteral("sdk"))));
        write(QStringLiteral("p/pubspec.yaml"), "dependencies:\n  flutter:\n    sdk: flutter\n");
        write(QStringLiteral("p/example/pubspec.yaml"), "name: e\n");
        write(QStringLiteral("p/a.dart"), "x\n");
        MainWindow window;
        window.setAttribute(Qt::WA_DeleteOnClose, false);
        window.show();
        window.openProject(path(QStringLiteral("p")));
        CodeEditor *editor = window.openFile(path(QStringLiteral("p/a.dart")));
        auto *run = window.findChild<RunController *>();
        const auto box = [&](const QString &tip) -> QComboBox * {
            for (QComboBox *candidate : run->toolBar()->findChildren<QComboBox *>())
                if (candidate->toolTip() == tip)
                    return candidate;
            return nullptr;
        };
        const auto action = [&](const QString &text) -> QAction * {
            for (QAction *candidate : run->toolBar()->actions())
                if (candidate->text() == text)
                    return candidate;
            return nullptr;
        };
        const auto console = [&] { return window.findChild<OutputView *>(QStringLiteral("console"))->text(); };
        QTRY_COMPARE(box(QStringLiteral("Device"))->count(), 2);
        box(QStringLiteral("Device"))->setCurrentIndex(1);
        box(QStringLiteral("Build mode"))->setCurrentText(QStringLiteral("Release"));
        QVERIFY(!action(QStringLiteral("Hot Reload"))->isEnabled());
        run->run();
        QTRY_VERIFY(console().contains(QStringLiteral("args: run --release -d two in ") + QFileInfo(path(QStringLiteral("p/example"))).canonicalFilePath()));
        QTRY_VERIFY(action(QStringLiteral("Hot Reload"))->isEnabled());
        action(QStringLiteral("Hot Reload"))->trigger();
        QTRY_VERIFY(console().contains(QStringLiteral("key r")));
        action(QStringLiteral("Hot Restart"))->trigger();
        QTRY_VERIFY(console().contains(QStringLiteral("key R")));
        editor->insertPlainText(QStringLiteral("y"));
        QTest::keyClick(&window, Qt::Key_S, Qt::ControlModifier); // saving reloads
        QTRY_COMPARE(console().count(QStringLiteral("key r")), 2);
        run->stop();
        QTRY_VERIFY(!run->isRunning());
        box(QStringLiteral("What to run"))->setCurrentText(QStringLiteral("Current File"));
        QVERIFY(!action(QStringLiteral("Hot Reload"))->isVisible());
        QVERIFY(!box(QStringLiteral("Build mode")));
        window.close();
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

    // The details of an item are asked for a moment after it is selected. The list may be gone by then.
    void typingOnAfterCompletions()
    {
#ifdef Q_OS_WIN
        QSKIP("the server is a shell script");
#endif
        makeProgram(QStringLiteral("server"), "#!/bin/sh\n"
                    "while read -r name length; do\n"
                    "    read -r blank\n"
                    "    body=$(dd bs=1 count=\"${length%?}\" 2>/dev/null)\n"
                    "    id=$(printf %s \"$body\" | sed 's/^{\"id\":\\([0-9]*\\),.*/\\1/')\n"
                    "    case $body in\n"
                    "    *'\"method\":\"initialize\"'*) result='{\"capabilities\":{\"completionProvider\":{}}}' ;;\n"
                    "    *'\"method\":\"textDocument/completion\"'*) result='[{\"label\":\"func\",\"data\":1}]' ;;\n"
                    "    *'\"method\":\"completionItem/resolve\"'*) result='{\"label\":\"func\",\"detail\":\"resolved\"}' ;;\n"
                    "    *) continue ;;\n"
                    "    esac\n"
                    "    answer=\"{\\\"id\\\":$id,\\\"result\\\":$result}\"\n"
                    "    printf 'Content-Length: %d\\r\\n\\r\\n%s' ${#answer} \"$answer\"\n"
                    "done\n");
        CodeEditor editor(path(QStringLiteral("a.go")));
        editor.resize(600, 400);
        editor.show();
        LspClient client;
        Intellisense service(&editor);
        service.setClient(&client);
        QSignalSpy opened(&service, &Intellisense::opened);
        client.start({path(QStringLiteral("server"))}, m_dir->path());
        QTRY_COMPARE(opened.size(), 1);

        const auto list = [&]() -> PopupList * {
            const QList<PopupList *> popups = editor.findChildren<PopupList *>();
            for (PopupList *popup : popups)
                if (popup->isVisible())
                    return popup;
            return nullptr;
        };
        QTest::keyClicks(&editor, QStringLiteral("f"));
        QVERIFY(QTest::qWaitFor([&] { return list() != nullptr; })); // looks more often than QTRY_VERIFY
        QTest::keyClicks(&editor, QStringLiteral(" ")); // closes the list before the details are asked for
        QVERIFY(!list());
        QTest::qWait(300);

        QTest::keyClicks(&editor, QStringLiteral("f"));
        QTRY_VERIFY(list());
        QTRY_COMPARE(list()->findChild<QLabel *>()->text(), QStringLiteral("resolved"));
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
        if (Tools::find(QStringLiteral("dart")).isEmpty())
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

    void languageServerEdits()
    {
        if (Tools::find(QStringLiteral("dart")).isEmpty())
            QSKIP("needs the Dart SDK");
        write(QStringLiteral("p/pubspec.yaml"), "name: p\nenvironment:\n  sdk: ^3.0.0\n");
        write(QStringLiteral("p/lib/other.dart"), "void greet(String name) {}\n");
        write(QStringLiteral("p/lib/a.dart"), "import 'other.dart';\n\nvoid main() {\n      greet('x');\n  greet('y');\n}\n");
        const auto window = dartWindow();
        CodeEditor *editor = window->openFile(path(QStringLiteral("p/lib/a.dart")));
        auto *service = editor->findChild<Intellisense *>();
        QTRY_VERIFY_WITH_TIMEOUT(service->canFormat(), 30000);

        // Saving formats, and does not move the cursor to another line.
        Settings::setFormatOnSave(true);
        editor->setCursorPosition({3, 4});
        trigger(*window, QStringLiteral("Save"));
        const QByteArray formatted = "import 'other.dart';\n\nvoid main() {\n  greet('x');\n  greet('y');\n}\n";
        QTRY_COMPARE_WITH_TIMEOUT(read(QStringLiteral("p/lib/a.dart")), formatted, 10000);
        QCOMPARE(editor->cursorPosition().y(), 4);
        QVERIFY(!editor->document()->isModified());

        service->findReferences();
        auto *references = window->findChild<QTreeWidget *>(QStringLiteral("references"));
        QTRY_COMPARE_WITH_TIMEOUT(references->topLevelItemCount(), 2, 20000);
        QCOMPARE(references->topLevelItem(0)->childCount(), 2);
        QCOMPARE(references->topLevelItem(0)->child(1)->text(0), QStringLiteral("5: greet('y');"));
        QVERIFY(references->isVisible());

        service->renameSymbol();
        QInputDialog *dialog = nullptr;
        QTRY_VERIFY_WITH_TIMEOUT((dialog = window->findChild<QInputDialog *>()), 10000);
        QCOMPARE(dialog->textValue(), QStringLiteral("greet"));
        dialog->setTextValue(QStringLiteral("welcome"));
        dialog->accept();
        QTRY_VERIFY_WITH_TIMEOUT(editor->text().contains(QStringLiteral("welcome('y')")), 20000);
        QVERIFY(!editor->text().contains(QStringLiteral("greet")));
        CodeEditor *other = window->openFile(path(QStringLiteral("p/lib/other.dart")));
        QCOMPARE(other->text(), QStringLiteral("void welcome(String name) {}\n"));
        QVERIFY(other->document()->isModified());
        QCOMPARE(read(QStringLiteral("p/lib/other.dart")), QByteArray("void greet(String name) {}\n"));
        answer(QMessageBox::Discard);
        QVERIFY(window->close());
    }

    void changesByOtherPrograms()
    {
        write(QStringLiteral("p/a.txt"), "one\ntwo\nthree\n");
        write(QStringLiteral("p/b.txt"), "b\n");
        MainWindow window;
        window.setAttribute(Qt::WA_DeleteOnClose, false);
        window.show();
        window.openProject(path(QStringLiteral("p")));
        CodeEditor *editor = window.openFile(path(QStringLiteral("p/a.txt")));
        auto *notice = window.findChild<QFrame *>(QStringLiteral("notice"));
        const auto press = [&](const QString &text) {
            for (QPushButton *button : notice->findChildren<QPushButton *>())
                if (button->text() == text)
                    return button->click();
            QFAIL("no such button");
        };

        // Without changes here it is reloaded, keeps the cursor and can be undone.
        editor->setCursorPosition({2, 2});
        write(QStringLiteral("p/a.txt"), "zero\none\ntwo\nthree\n");
        QTRY_COMPARE(editor->text(), QStringLiteral("zero\none\ntwo\nthree\n"));
        QCOMPARE(editor->cursorPosition(), QPoint(2, 3));
        QVERIFY(!editor->document()->isModified());
        QVERIFY(notice->isHidden());
        editor->undo();
        QCOMPARE(editor->text(), QStringLiteral("one\ntwo\nthree\n"));
        QVERIFY(editor->document()->isModified());
        editor->redo();
        QVERIFY(!editor->document()->isModified());

        // As most programs save: another file takes its place. Twice, as it has to be watched again.
        for (const QByteArray &text : {QByteArray("X \xF0\x9F\x98\x80\r\n"), QByteArray("X \xF0\x9F\x98\x81\r\n")}) {
            write(QStringLiteral("p/new"), text);
            QFile::remove(path(QStringLiteral("p/a.txt")));
            QVERIFY(QFile::rename(path(QStringLiteral("p/new")), path(QStringLiteral("p/a.txt"))));
            QTRY_COMPARE(editor->text(), QString::fromUtf8(text).replace(QStringLiteral("\r\n"), QStringLiteral("\n")));
        }
        editor->selectAll();
        editor->insertPlainText(QStringLiteral("mine\n"));

        // With changes here nothing is replaced on either side without asking.
        write(QStringLiteral("p/a.txt"), "theirs\n");
        QTRY_VERIFY(!notice->isHidden());
        QCOMPARE(editor->text(), QStringLiteral("mine\n"));
        window.openFile(path(QStringLiteral("p/b.txt")));
        QVERIFY(notice->isHidden()); // it is about the other file
        window.openFile(path(QStringLiteral("p/a.txt")));
        QVERIFY(!notice->isHidden());
        answer(QMessageBox::Cancel);
        trigger(window, QStringLiteral("Save"));
        QCOMPARE(read(QStringLiteral("p/a.txt")), QByteArray("theirs\n"));
        QVERIFY(editor->document()->isModified());
        press(QStringLiteral("Reload"));
        QCOMPARE(editor->text(), QStringLiteral("theirs\n"));
        QVERIFY(notice->isHidden());

        editor->undo();
        QCOMPARE(editor->text(), QStringLiteral("mine\n"));
        write(QStringLiteral("p/a.txt"), "again\n");
        QTRY_VERIFY(!notice->isHidden());
        press(QStringLiteral("Keep Mine"));
        QVERIFY(notice->isHidden());
        trigger(window, QStringLiteral("Save")); // does not ask again
        QCOMPARE(read(QStringLiteral("p/a.txt")), QByteArray("mine\n"));

        // Saved at once, before the change was even noticed.
        editor->insertPlainText(QStringLiteral("more "));
        write(QStringLiteral("p/a.txt"), "quick\n");
        answer(QMessageBox::Save);
        trigger(window, QStringLiteral("Save"));
        QVERIFY(read(QStringLiteral("p/a.txt")).contains("more"));

        // The same text from another program is not a conflict.
        editor->insertPlainText(QStringLiteral("same "));
        write(QStringLiteral("p/a.txt"), editor->text().toUtf8());
        QTRY_VERIFY(!editor->document()->isModified());
        QVERIFY(notice->isHidden());

        QFile::remove(path(QStringLiteral("p/a.txt")));
        QTRY_VERIFY(!notice->isHidden());
        press(QStringLiteral("Save Again"));
        QVERIFY(QFileInfo::exists(path(QStringLiteral("p/a.txt"))));
        QVERIFY(notice->isHidden());
        QFile::remove(path(QStringLiteral("p/a.txt")));
        QTRY_VERIFY(!notice->isHidden());
        press(QStringLiteral("Close"));
        QCOMPARE(window.currentEditor()->path(), path(QStringLiteral("p/b.txt")));
        QVERIFY(notice->isHidden());
        window.close();
    }

    void autoSaveKeepsOtherChanges()
    {
        write(QStringLiteral("p/a.txt"), "one\n");
        Settings::setConfigValue(QStringLiteral("autoSave"), true);
        MainWindow window;
        window.setAttribute(Qt::WA_DeleteOnClose, false);
        window.openProject(path(QStringLiteral("p")));
        CodeEditor *editor = window.openFile(path(QStringLiteral("p/a.txt")));
        editor->insertPlainText(QStringLiteral("mine "));
        write(QStringLiteral("p/a.txt"), "theirs\n");
        QTest::qWait(5500);
        QCOMPARE(read(QStringLiteral("p/a.txt")), QByteArray("theirs\n"));
        QVERIFY(editor->document()->isModified());
        answer(QMessageBox::Discard);
        window.close();
    }

    void quickOpen()
    {
        QCOMPARE(fileScore(QStringLiteral("main"), QStringLiteral("lib/main.dart")), 0);
        QCOMPARE(fileScore(QStringLiteral("DART"), QStringLiteral("lib/main.dart")), 1);
        QCOMPARE(fileScore(QStringLiteral("lib/m"), QStringLiteral("lib/main.dart")), 2);
        QCOMPARE(fileScore(QStringLiteral("mdt"), QStringLiteral("lib/main.dart")), 3);
        QCOMPARE(fileScore(QStringLiteral("lmd"), QStringLiteral("lib/main.dart")), 4);
        QCOMPARE(fileScore(QStringLiteral("xyz"), QStringLiteral("lib/main.dart")), -1);

        write(QStringLiteral("p/lib/main.txt"), "1\n2\n3\n");
        write(QStringLiteral("p/lib/domain.txt"));
        write(QStringLiteral("p/other.txt"), "1\n2\n");
        write(QStringLiteral("p/node_modules/main.txt"));
        MainWindow window;
        window.setAttribute(Qt::WA_DeleteOnClose, false);
        window.show();
        window.activateWindow();
        window.openProject(path(QStringLiteral("p")));
        window.openFile(path(QStringLiteral("p/lib/domain.txt")));
        window.openFile(path(QStringLiteral("p/other.txt")));
        auto *box = window.findChild<QuickOpen *>();
        auto *query = box->findChild<QLineEdit *>();
        auto *list = box->findChild<PopupList *>();
        QVERIFY(QTest::qWaitForWindowActive(&window));
        const auto open = [&] { trigger(window, QStringLiteral("Go to File…")); };

        open();
        QVERIFY(box->isVisible() && query->hasFocus());
        QCOMPARE(list->texts(), QStringList({"domain.txt", "main.txt", "other.txt"})); // the other open one first
        QTest::keyClicks(query, QStringLiteral("main"));
        QCOMPARE(list->texts(), QStringList({"main.txt", "domain.txt"}));
        QTest::keyClicks(query, QStringLiteral(":3"));
        QTest::keyClick(query, Qt::Key_Return);
        QVERIFY(!box->isVisible());
        QCOMPARE(window.currentEditor()->path(), path(QStringLiteral("p/lib/main.txt")));
        QCOMPARE(window.currentEditor()->cursorPosition(), QPoint(0, 2));

        open();
        QTest::keyClicks(query, QStringLiteral(":2"));
        QTest::keyClick(query, Qt::Key_Return);
        QCOMPARE(window.currentEditor()->cursorPosition(), QPoint(0, 1));
        open();
        QTest::keyClicks(query, QStringLiteral("nothing"));
        QTest::keyClick(query, Qt::Key_Return);
        QVERIFY(box->isVisible());
        QTest::keyClick(query, Qt::Key_Escape);
        QVERIFY(!box->isVisible());
        QVERIFY(window.currentEditor()->hasFocus());
        window.close();
    }

    void typescriptServer()
    {
        if (Languages::serverCommands(QStringLiteral("typescript")).isEmpty())
            QSKIP("needs a TypeScript language server");
        write(QStringLiteral("p/tsconfig.json"), "{\"compilerOptions\": {\"strict\": true}}");
        checkServer(QStringLiteral("a.ts"), "const text = 'x';\nconst n: number = 'y';\ntext", QStringLiteral("toUpperCase"), 6);
    }

    void pythonServer()
    {
        if (Languages::serverCommands(QStringLiteral("python")).isEmpty())
            QSKIP("needs a Python language server");
        checkServer(QStringLiteral("a.py"), "text = 'x'\nnumber: int = 'y'\ntext", QStringLiteral("upper"), 14);
    }

    void serverFallsBackToNextCommand()
    {
#ifdef Q_OS_WIN
        QSKIP("uses a shell script");
#endif
        // The first candidate, tsc, rejects the option; there must be no crash and no hang.
        write(QStringLiteral("bin/tsc"), "#!/bin/sh\nexit 1\n");
        QFile::setPermissions(path(QStringLiteral("bin/tsc")), QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
        write(QStringLiteral("bin/typescript-language-server"), "#!/bin/sh\ntouch \"$PWD/started\"\nexit 1\n");
        QFile::setPermissions(path(QStringLiteral("bin/typescript-language-server")),
                              QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
        const QByteArray oldPath = qgetenv("PATH");
        qputenv("PATH", path(QStringLiteral("bin")).toUtf8() + ":/usr/bin:/bin");
        write(QStringLiteral("p/a.ts"), "x\n");
        MainWindow::languageServersEnabled = true;
        MainWindow window;
        window.setAttribute(Qt::WA_DeleteOnClose, false);
        window.openProject(path(QStringLiteral("p")));
        window.openFile(path(QStringLiteral("p/a.ts")));
        QTRY_VERIFY(QFileInfo::exists(path(QStringLiteral("p/started"))));
        QTest::qWait(100);
        window.close();
        qputenv("PATH", oldPath);
    }

    void genericHighlighting_data()
    {
        QTest::addColumn<QString>("file");
        QTest::addColumn<QString>("text");
        QTest::addColumn<QString>("word");
        QTest::addColumn<int>("token");
        QTest::newRow("python docstring") << "a.py" << "x = \"\"\"a\nstill\n\"\"\"" << "still" << int(Highlighter::String);
        QTest::newRow("after docstring") << "a.py" << "\"\"\"a\nb\"\"\"; def f(): pass" << "def" << int(Highlighter::Keyword);
        QTest::newRow("js template") << "a.js" << "`a\nstill` + 1" << "still" << int(Highlighter::String);
        QTest::newRow("c comment") << "a.c" << "/* a\nstill */ int x;" << "still" << int(Highlighter::Comment);
        QTest::newRow("c include") << "a.c" << "#include <x.h>" << "#include" << int(Highlighter::Keyword);
        QTest::newRow("rust lifetime") << "a.rs" << "fn f<'a>(x: &'a str) {}" << "str" << int(Highlighter::Keyword);
        QTest::newRow("rust char") << "a.rs" << "let c = '\"'; let d = 1;" << "1" << int(Highlighter::Number);
        QTest::newRow("lua block") << "a.lua" << "--[[ a\nstill ]] local x" << "still" << int(Highlighter::Comment);
        QTest::newRow("sql case") << "a.sql" << "select 1" << "select" << int(Highlighter::Keyword);
        QTest::newRow("shell $#") << "a.sh" << "if [ $# -eq 0 ]; then" << "then" << int(Highlighter::Keyword);
    }

    void genericHighlighting()
    {
        QFETCH(QString, file);
        QFETCH(QString, text);
        QFETCH(QString, word);
        QFETCH(int, token);
        QTextDocument doc(text);
        Highlighter h(&doc, Languages::forFile(file));
        for (QTextBlock block = doc.begin(); block.isValid(); block = block.next()) {
            const int at = int(block.text().indexOf(word));
            if (at < 0)
                continue;
            for (const auto &range : block.layout()->formats())
                if (at >= range.start && at < range.start + range.length) {
                    QCOMPARE(range.format.foreground().color(), h.color(Highlighter::Token(token)));
                    return;
                }
        }
        QFAIL("not highlighted");
    }

    void projectDetection_data()
    {
        QTest::addColumn<QString>("file");
        QTest::addColumn<QByteArray>("content");
        QTest::addColumn<QString>("kind");
        QTest::addColumn<QStringList>("runs");
        QTest::newRow("flutter") << "pubspec.yaml" << QByteArray("dependencies:\n  flutter:\n    sdk: flutter\n") << "Flutter" << QStringList({"Flutter App"});
        QTest::newRow("dart") << "pubspec.yaml" << QByteArray("name: x\nenvironment:\n  sdk: ^3.0.0\n") << "Dart" << QStringList();
        QTest::newRow("next") << "package.json" << QByteArray("{\"scripts\":{\"build\":\"b\",\"dev\":\"d\",\"start\":\"s\"},\"dependencies\":{\"react\":\"1\",\"next\":\"1\"}}")
                              << "Next.js" << QStringList({"dev", "start"});
        QTest::newRow("broken json") << "package.json" << QByteArray("{") << "Node.js" << QStringList();
        QTest::newRow("rust") << "Cargo.toml" << QByteArray() << "Rust" << QStringList({"cargo run", "cargo run (release)"});
        QTest::newRow("cmd folders") << "go.mod" << QByteArray() << "Go" << QStringList({"cmd/x"});
        QTest::newRow("tauri") << "src-tauri/Cargo.toml" << QByteArray() << "Tauri" << QStringList();
        QTest::newRow("fastapi") << "requirements.txt" << QByteArray("FastAPI==1\n") << "FastAPI" << QStringList();
        QTest::newRow("spring") << "build.gradle" << QByteArray("id 'org.springframework.boot'") << "Spring Boot" << QStringList({"bootRun"});
        QTest::newRow("django") << "manage.py" << QByteArray() << "Django" << QStringList({"runserver"});
        QTest::newRow("dotnet") << "a.csproj" << QByteArray() << ".NET" << QStringList({"dotnet run", "dotnet watch"});
        QTest::newRow("make") << "Makefile" << QByteArray("X := 1\nall: a\n\tb: c\nrun:\n") << "Make" << QStringList({"make run"});
        QTest::newRow("custom") << ".fide.json" << QByteArray("{\"run\":[{\"name\":\"A\",\"command\":\"x \\\"b c\\\"\"}]}") << "" << QStringList({"A"});
        QTest::newRow("nothing") << "notes.txt" << QByteArray() << "" << QStringList();
    }

    void projectDetection()
    {
        QFETCH(QString, file);
        QFETCH(QByteArray, content);
        write(QStringLiteral("p/") + file, content);
        if (file == u"go.mod")
            write(QStringLiteral("p/cmd/x/main.go"));
        const Project project = Project::detect(path(QStringLiteral("p")));
        QTEST(project.kinds.value(0), "kind");
        QTEST(names(project.runs), "runs");
        QCOMPARE(project.servers.contains(QStringLiteral("dart")), file == u"pubspec.yaml");
        if (file == u".fide.json")
            QCOMPARE(project.runs[0].arguments, QStringList({QStringLiteral("b c")}));
    }

    void flutterDevices()
    {
        QJsonObject source;
        for (const Plugin &plugin : Plugins::all())
            if (plugin.id == u"flutter")
                source = plugin.data[u"projects"][0][u"run"][0][u"devices"].toObject();
        const auto devices = Devices::parseDevices(source,
            "A new version is available [x]\n[\n{\"name\":\"Pixel\",\"id\":\"emulator-5554\",\"emulator\":true},"
            "{\"id\":\"old\",\"isSupported\":false}\n]\n");
        QCOMPARE(devices.size(), 1);
        QCOMPARE(devices[0].id, QStringLiteral("emulator-5554"));
        QVERIFY(devices[0].emulator);
        QVERIFY(Devices::parseDevices(source, "error").isEmpty());
        const auto emulators = Devices::parseEmulators(source,
            QStringLiteral("1 available emulator:\n\nId • Name • Manufacturer • Platform\n\nPixel_8 • Pixel 8 • Google • android\n").toUtf8());
        QCOMPARE(emulators.size(), 1);
        QCOMPARE(emulators[0].name, QStringLiteral("Pixel 8"));
        QVERIFY(emulators[0].offline);
    }

    void outputIsCleaned()
    {
        QCOMPARE(ProcessRunner::clean(QStringLiteral("\x1b[1;32mok\x1b[0m\r\n10%\r20%\rdone\n")), QStringLiteral("ok\ndone\n"));
    }

    void processAndItsChildrenAreStopped()
    {
#ifdef Q_OS_WIN
        QSKIP("uses a shell script");
#else
        ProcessRunner runner;
        QString output;
        connect(&runner, &ProcessRunner::output, this, [&](const QString &text) { output += text; });
        QSignalSpy finished(&runner, &ProcessRunner::finished);
        const QStringList script = {QStringLiteral("-c"), QStringLiteral("sleep 60 & echo child $!; read x; echo got $x; wait")};
        QCOMPARE(runner.start(QStringLiteral("sh"), script, m_dir->path()), QString());
        QTRY_VERIFY(output.contains(u'\n'));
        runner.write("hi\n");
        QTRY_VERIFY(output.contains(QStringLiteral("got hi")));
        const QString child = output.section(u' ', 1).section(u'\n', 0, 0);
        QVERIFY(QProcess::execute(QStringLiteral("kill"), {QStringLiteral("-0"), child}) == 0);
        runner.stop();
        QTRY_COMPARE(finished.size(), 1);
        QCOMPARE(finished[0][1].toBool(), true);
        QProcess state;
        state.start(QStringLiteral("ps"), {QStringLiteral("-o"), QStringLiteral("stat="), QStringLiteral("-p"), child});
        state.waitForFinished();
        const QByteArray left = state.readAllStandardOutput().trimmed();
        QVERIFY2(left.isEmpty() || left.startsWith('Z'), left.constData());

        QVERIFY(!runner.start(QStringLiteral("no-such-program"), {}, m_dir->path()).isEmpty());
#endif
    }

    void runningCommands()
    {
        write(QStringLiteral("p/.fide.json"), "{\"run\":[{\"name\":\"Hello\",\"command\":\"git --version\"}]}");
        MainWindow window;
        window.setAttribute(Qt::WA_DeleteOnClose, false);
        window.show();
        window.openProject(path(QStringLiteral("p")));
        auto *run = window.findChild<RunController *>();
        QCOMPARE(run->toolBar()->findChild<QComboBox *>()->currentText(), QStringLiteral("Hello"));
        run->run();
        const auto console = [&] {
            QString all;
            for (const OutputView *view : window.findChildren<OutputView *>())
                all += view->text();
            return all;
        };
        QTRY_VERIFY(console().contains(QStringLiteral("git version")));
        QTRY_VERIFY(console().contains(QStringLiteral("exit code 0")));
        QTRY_VERIFY(!run->isRunning());
        window.close();
    }

    void closingWhileProgramsRun()
    {
#ifdef Q_OS_WIN
        QSKIP("uses shell scripts");
#endif
        // They answer when they are ended, which must not reach a window that is half gone.
        makeProgram(QStringLiteral("slow/git"), "#!/bin/sh\necho > \"$(dirname \"$0\")/started\"\nexec sleep 30\n");
        QVERIFY(Tools::setConfiguredPath(QStringLiteral("git"), path(QStringLiteral("slow"))));
        write(QStringLiteral("p/a.txt"));
        {
            MainWindow window;
            window.setAttribute(Qt::WA_DeleteOnClose, false);
            window.show();
            window.openProject(path(QStringLiteral("p")));
            QTRY_VERIFY(QFileInfo::exists(path(QStringLiteral("slow/started"))));
        }

        makeProgram(QStringLiteral("slow/tsc"), "#!/bin/sh\necho > \"$(dirname \"$0\")/checked\"\nexec sleep 30\n");
        PreferencesDialog dialog;
        QTRY_VERIFY(QFileInfo::exists(path(QStringLiteral("slow/checked"))));
    }

    void textSearch()
    {
        const QString text = QStringLiteral("Foo foo\nfoobar $1\n");
        using namespace TextSearch;
        QCOMPARE(find(text, pattern(QStringLiteral("foo"), {})).size(), 3);
        QCOMPARE(find(text, pattern(QStringLiteral("foo"), {true, true, false})).size(), 1);
        QCOMPARE(find(text, pattern(QStringLiteral("$1"), {})).size(), 1);
        QCOMPARE(find(text, pattern(QStringLiteral("x*"), {false, false, true})).size(), 0);
        const auto swapped = find(text, pattern(QStringLiteral("(f)(oo)"), {true, false, true}), QStringLiteral("$2$1$$$&"), true);
        QCOMPARE(replaced(text, swapped), QStringLiteral("Foo oof$foo\noof$foobar $1\n"));
        const auto plain = find(text, pattern(QStringLiteral("foo"), {true, false, false}), QStringLiteral("$1"));
        QCOMPARE(replaced(text, plain), QStringLiteral("Foo $1\n$1bar $1\n"));
    }

    void findBar()
    {
        write(QStringLiteral("p/a.txt"), "one two one\none\n");
        MainWindow window;
        window.setAttribute(Qt::WA_DeleteOnClose, false);
        window.show();
        window.openProject(path(QStringLiteral("p")));
        CodeEditor *editor = window.openFile(path(QStringLiteral("p/a.txt")));
        auto *bar = window.findChild<FindBar *>();
        bar->open(true);
        const QList<QLineEdit *> edits = bar->findChildren<QLineEdit *>();
        QTest::keyClicks(edits[0], QStringLiteral("one"));
        QCOMPARE(editor->textCursor().selectionStart(), 0);
        bar->step(1);
        QCOMPARE(editor->textCursor().selectionStart(), 8);
        bar->step(1);
        bar->step(1); // wraps around
        QCOMPARE(editor->textCursor().selectionStart(), 0);
        bar->step(-1);
        QCOMPARE(editor->textCursor().selectionStart(), 12);
        edits[1]->setText(QStringLiteral("1"));
        for (QPushButton *button : bar->findChildren<QPushButton *>())
            if (button->text() == u"Replace All")
                button->click();
        QCOMPARE(editor->text(), QStringLiteral("1 two 1\n1\n"));
        editor->undo();
        QCOMPARE(editor->text(), QStringLiteral("one two one\none\n"));
    }

    void replaceInFiles()
    {
        write(QStringLiteral("p/open.txt"), "disk\n");
        write(QStringLiteral("p/closed.txt"), "old\r\nx old\r\n");
        write(QStringLiteral("p/node_modules/m.js"), "old\n");
        MainWindow window;
        window.setAttribute(Qt::WA_DeleteOnClose, false);
        window.openProject(path(QStringLiteral("p")));
        CodeEditor *editor = window.openFile(path(QStringLiteral("p/open.txt")));
        editor->selectAll();
        editor->insertPlainText(QStringLiteral("unsaved old"));
        auto *panel = window.findChild<SearchPanel *>();
        const QList<QLineEdit *> edits = panel->findChildren<QLineEdit *>();
        edits[0]->setText(QStringLiteral("old"));
        auto *results = panel->findChild<QTreeWidget *>();
        QTRY_COMPARE(results->topLevelItemCount(), 2);
        edits[1]->setText(QStringLiteral("new"));
        QCOMPARE(panel->replaceAll(), QStringList());
        QCOMPARE(read(QStringLiteral("p/closed.txt")), QByteArray("new\r\nx new\r\n"));
        QCOMPARE(editor->text(), QStringLiteral("unsaved new"));
        QCOMPARE(read(QStringLiteral("p/open.txt")), QByteArray("disk\n"));
        QCOMPARE(read(QStringLiteral("p/node_modules/m.js")), QByteArray("old\n"));
        answer(QMessageBox::Discard);
        window.close();
    }

    void searchResultsFollowChanges()
    {
        write(QStringLiteral("p/a.txt"), "find me\nother\nfind me\n");
        write(QStringLiteral("p/b.txt"), "nothing\n");
        write(QStringLiteral("p/c.txt"), "find me\n");
        write(QStringLiteral("p/node_modules/m.js"), "find me\n");
        MainWindow window;
        window.setAttribute(Qt::WA_DeleteOnClose, false);
        window.show();
        window.openProject(path(QStringLiteral("p")));
        auto *panel = window.findChild<SearchPanel *>();
        auto *results = panel->findChild<QTreeWidget *>();
        auto *tabs = qobject_cast<QTabWidget *>(panel->parentWidget()->parentWidget());
        QVERIFY(tabs);
        tabs->setCurrentWidget(panel);
        const auto saveAll = [&] {
            for (QAction *action : window.findChildren<QAction *>())
                if (action->text() == Shortcuts::command(QStringLiteral("file.saveAll")).name)
                    return action->trigger(); // it makes other actions anew
        };
        const auto shown = [&] {
            QStringList out;
            for (int i = 0; i < results->topLevelItemCount(); ++i)
                out << results->topLevelItem(i)->text(0);
            return out;
        };
        panel->findChildren<QLineEdit *>()[0]->setText(QStringLiteral("find me"));
        QTRY_COMPARE(shown(), QStringList({"a.txt  (2)", "c.txt  (1)"}));
        results->topLevelItem(1)->setExpanded(false);

        // Code is removed and saved.
        CodeEditor *editor = window.openFile(path(QStringLiteral("p/a.txt")));
        editor->replaceText(QStringLiteral("new\nother\nfind me\n"));
        QTRY_COMPARE(shown(), QStringList({"a.txt  (1)", "c.txt  (1)"}));
        QCOMPARE(results->topLevelItem(0)->child(0)->text(0), QStringLiteral("3: find me"));
        QVERIFY(results->topLevelItem(0)->isExpanded() && !results->topLevelItem(1)->isExpanded());
        editor->replaceText(QStringLiteral("gone\n"));
        saveAll();
        QTRY_COMPARE(shown(), QStringList({"c.txt  (1)"}));

        // Text is added, in the order of the files.
        editor->replaceText(QStringLiteral("find me\n"));
        CodeEditor *other = window.openFile(path(QStringLiteral("p/b.txt")));
        other->replaceText(QStringLiteral("find me, find me\n"));
        QTRY_COMPARE(shown(), QStringList({"a.txt  (1)", "b.txt  (2)", "c.txt  (1)"}));
        saveAll();

        // Other programs change files, and the user is at another page meanwhile.
        tabs->setCurrentIndex(0);
        write(QStringLiteral("p/c.txt"), "no\n");
        write(QStringLiteral("p/d.txt"), "find me\n");
        emit window.findChild<GitPanel *>()->pulled();
        QTest::qWait(400);
        QCOMPARE(results->topLevelItemCount(), 3);
        tabs->setCurrentWidget(panel);
        QTRY_COMPARE(shown(), QStringList({"a.txt  (1)", "b.txt  (2)", "d.txt  (1)"}));

        // Files that are not searched stay out.
        window.openFile(path(QStringLiteral("p/node_modules/m.js")))->replaceText(QStringLiteral("find me twice: find me\n"));
        saveAll();
        QTest::qWait(700);
        QCOMPARE(shown(), QStringList({"a.txt  (1)", "b.txt  (2)", "d.txt  (1)"}));
        for (const QLabel *label : panel->findChildren<QLabel *>())
            if (!label->text().isEmpty())
                QCOMPARE(label->text(), QStringLiteral("4 results in 3 files"));
    }

    void gitStatusParsing()
    {
        const GitStatus status = GitStatus::parse(QByteArrayLiteral("## main...origin/main [ahead 1]\0 M a b.txt\0R  new\0old\0?? u\0UU c\0"));
        QCOMPARE(status.branch, QStringLiteral("main → origin/main [ahead 1]"));
        QCOMPARE(status.name, QStringLiteral("main"));
        QCOMPARE(status.upstream, QStringLiteral("origin/main"));
        QCOMPARE(status.ahead, 1);
        QCOMPARE(status.behind, 0);
        const GitStatus both = GitStatus::parse("## a/b...up/a/b [ahead 2, behind 13]");
        QCOMPARE(both.name, QStringLiteral("a/b"));
        QCOMPARE(both.upstream, QStringLiteral("up/a/b"));
        QCOMPARE(both.ahead, 2);
        QCOMPARE(both.behind, 13);
        QCOMPARE(GitStatus::parse("## a...origin/a [gone]").upstream, QString());
        QCOMPARE(GitStatus::parse("## No commits yet on main").name, QStringLiteral("main"));
        QCOMPARE(GitStatus::parse("## HEAD (no branch)").name, QString());
        QCOMPARE(status.changes.size(), 4);
        QCOMPARE(status.changes[0].path, QStringLiteral("a b.txt"));
        QCOMPARE(status.changes[1].from, QStringLiteral("old"));
        QCOMPARE(status.changes[2].letter(), QChar(u'U'));
        QCOMPARE(status.changes[3].letter(), QChar(u'C'));
    }

    void gitStageAndCommit()
    {
        if (Tools::find(QStringLiteral("git")).isEmpty())
            QSKIP("needs git");
        // The project is a folder inside the repository.
        write(QStringLiteral("p/sub/a b.txt"), "1\n");
        write(QStringLiteral("p/other.txt"), "1\n");
        git({QStringLiteral("init"), QStringLiteral("-q")});
        git({QStringLiteral("config"), QStringLiteral("user.name"), QStringLiteral("T")});
        git({QStringLiteral("config"), QStringLiteral("user.email"), QStringLiteral("t@example.com")});
        git({QStringLiteral("config"), QStringLiteral("commit.gpgsign"), QStringLiteral("false")});
        GitPanel panel;
        QHash<QString, QChar> letters;
        connect(&panel, &GitPanel::statusChanged, this, [&](const QHash<QString, QChar> &l) { letters = l; });
        panel.setRoot(path(QStringLiteral("p/sub")));
        const QString file = path(QStringLiteral("p/sub/a b.txt"));
        QTRY_COMPARE(letters, (QHash<QString, QChar>{{file, u'U'}}));
        auto *list = panel.findChild<QTreeWidget *>();
        list->topLevelItem(0)->setCheckState(0, Qt::Checked);
        QTRY_COMPARE(letters.value(file), QChar(u'A'));
        list->topLevelItem(0)->setCheckState(0, Qt::Unchecked);
        QTRY_COMPARE(letters.value(file), QChar(u'U'));
        list->topLevelItem(0)->setCheckState(0, Qt::Checked);
        QTRY_COMPARE(letters.value(file), QChar(u'A'));
        panel.commit(QStringLiteral("It's \"quoted\" $HOME"));
        QTRY_VERIFY(letters.isEmpty());
        QCOMPARE(git({QStringLiteral("log"), QStringLiteral("--format=%s")}), QStringLiteral("It's \"quoted\" $HOME"));
        QCOMPARE(git({QStringLiteral("show"), QStringLiteral("--name-only"), QStringLiteral("--format=")}), QStringLiteral("sub/a b.txt"));
    }

    void diffParsing()
    {
        const QList<DiffLine> lines = DiffLine::parse(QStringLiteral(
            "diff --git a/a b/a\nindex 1..2 100644\n--- a/a\n+++ b/a\n@@ -1,3 +1,3 @@\n x\r\n--- old\n+++ new\n y\n"
            "\\ No newline at end of file\n@@ -20 +20,2 @@ void f()\n-1\n+1\n+2\n"));
        QStringList kinds;
        for (const DiffLine &line : lines)
            kinds << QString::number(line.kind) + u' ' + line.text + u' ' + QString::number(line.line);
        QCOMPARE(kinds, QStringList({"3 @@ 1 @@ 0", "0  x 0", "2 --- old 1", "1 +++ new 1", "0  y 2",
                                     "4 No newline at end of file -1", "3 @@ 20 @@ void f() 19", "2 -1 19", "1 +1 19", "1 +2 20"}));
        QCOMPARE(DiffLine::parse(QStringLiteral("diff --git a/a b/a\nBinary files a/a and b/a differ\n")).size(), 1);
        QVERIFY(DiffLine::parse({}).isEmpty());
    }

    void gitBranchParsing()
    {
        const QList<GitBranch> branches = GitBranch::parse(
            "*refs/heads/main\n refs/heads/fix/a\n refs/remotes/origin/HEAD\n refs/remotes/origin/main\n refs/remotes/origin/fix/b\n");
        QCOMPARE(branches.size(), 3);
        QCOMPARE(branches[0].name, QStringLiteral("main"));
        QVERIFY(branches[0].current && !branches[1].current);
        QCOMPARE(branches[1].name, QStringLiteral("fix/a"));
        QCOMPARE(branches[2].name, QStringLiteral("origin/fix/b"));
        QVERIFY(branches[2].remote);
    }

    void gitChangesAndBranches()
    {
        if (Tools::find(QStringLiteral("git")).isEmpty())
            QSKIP("needs git");
        const auto run = [this](const QString &line) { return git(line.split(u' ')); };
        write(QStringLiteral("p/[a].txt"), "one\ntwo\n");
        write(QStringLiteral("p/a.txt"), "other\n");
        run(QStringLiteral("init -q -b main"));
        run(QStringLiteral("config user.name T"));
        run(QStringLiteral("config user.email t@example.com"));
        run(QStringLiteral("config commit.gpgsign false"));
        run(QStringLiteral("config core.autocrlf false"));
        // Settings of a downloaded repository must not start programs.
        run(QStringLiteral("config diff.external false"));

        MainWindow window;
        window.setAttribute(Qt::WA_DeleteOnClose, false);
        window.show();
        window.openProject(path(QStringLiteral("p")));
        auto *panel = window.findChild<GitPanel *>();
        auto *diff = window.findChild<DiffView *>();
        auto *tabs = window.findChild<QTabWidget *>(QStringLiteral("editors"));
        const QString file = path(QStringLiteral("p/[a].txt"));
        const auto shows = [&](const QString &text) { return diff->toPlainText() == text; };
        QTRY_COMPARE(panel->findChild<QTreeWidget *>()->topLevelItemCount(), 2);

        // Before the first commit, and staged there
        emit panel->changesRequested(file);
        QCOMPARE(tabs->currentWidget(), diff);
        QTRY_VERIFY(diff->toPlainText().endsWith(QStringLiteral("@@ 1 @@\n+one\n+two")));
        run(QStringLiteral("add -A"));
        panel->refresh();
        QTest::qWait(500);
        QVERIFY(diff->toPlainText().endsWith(QStringLiteral("@@ 1 @@\n+one\n+two")));
        run(QStringLiteral("commit -q -m first"));
        panel->refresh();
        QTRY_VERIFY(shows(QStringLiteral("There are no changes to show.")));

        // The tab follows what is saved. The name is no pattern, which would also show a.txt.
        write(QStringLiteral("p/a.txt"), "changed\n");
        write(QStringLiteral("p/[a].txt"), "one\n2\n");
        panel->refresh();
        QTRY_VERIFY(shows(QStringLiteral("@@ 1 @@\n one\n-two\n+2")));
        diff->moveCursor(QTextCursor::End);
        QTest::keyClick(diff, Qt::Key_Return);
        QVERIFY(window.currentEditor());
        QCOMPARE(window.currentEditor()->path(), file);
        QCOMPARE(window.currentEditor()->cursorPosition(), QPoint(0, 1));
        emit panel->changesRequested(file);
        QCOMPARE(tabs->count(), 2);
        QVERIFY(!window.currentEditor());
        trigger(window, QStringLiteral("Close Tab"));
        QCOMPARE(tabs->count(), 1);

        // Branches. Open files follow.
        panel->createBranch(QStringLiteral("my work"));
        QTRY_COMPARE(run(QStringLiteral("branch --show-current")), QStringLiteral("my-work"));
        run(QStringLiteral("commit -q -a -m second"));
        QTRY_VERIFY(panel->findChild<QToolButton *>(QStringLiteral("branch"))->isEnabled());
        const auto choose = [&](const QString &name) {
            panel->findChild<QToolButton *>(QStringLiteral("branch"))->click();
            QMenu *menu = nullptr;
            QTRY_VERIFY((menu = panel->findChild<QMenu *>(QStringLiteral("branches"))));
            for (QAction *action : menu->actions())
                if (action->text() == name)
                    action->trigger();
            menu->close();
            QTRY_VERIFY(!panel->findChild<QMenu *>(QStringLiteral("branches")));
        };
        choose(QStringLiteral("main"));
        QTRY_COMPARE(run(QStringLiteral("branch --show-current")), QStringLiteral("main"));
        QTRY_COMPARE(window.currentEditor()->text(), QStringLiteral("one\ntwo\n"));

        // One that is only on a server
        run(QStringLiteral("update-ref refs/remotes/origin/far refs/heads/my-work"));
        run(QStringLiteral("remote add origin nowhere"));
        QTest::qWait(500);
        choose(QStringLiteral("origin/far"));
        QTRY_COMPARE(run(QStringLiteral("branch --show-current")), QStringLiteral("far"));
        QTRY_COMPARE(window.currentEditor()->text(), QStringLiteral("one\n2\n"));
        window.close();
    }

    void newProjectValidation()
    {
        if (Tools::find(QStringLiteral("flutter")).isEmpty())
            QSKIP("needs Flutter");
        NewProjectDialog dialog;
        dialog.select(QStringLiteral("Flutter"));
        QPushButton *create = nullptr;
        for (QPushButton *button : dialog.findChildren<QPushButton *>())
            if (button->text() == u"Create")
                create = button;
        auto *name = dialog.findChild<QLineEdit *>(QStringLiteral("name"));
        auto *location = dialog.findChild<QLineEdit *>(QStringLiteral("location"));
        location->setText(m_dir->path());
        name->setText(QStringLiteral("My-App"));
        QVERIFY(!create->isEnabled());
        name->setText(QStringLiteral("my_app"));
        QVERIFY(create->isEnabled());
        QCOMPARE(dialog.project().command.program, QStringLiteral("flutter"));
        QCOMPARE(dialog.project().command.arguments,
                 QStringList({"create", "--org=com.example", "--template=app",
                              "--platforms=android,ios,web,linux,macos,windows", "my_app"}));
        dialog.findChild<QComboBox *>()->setCurrentText(QStringLiteral("package")); // has no platforms
        QCOMPARE(dialog.project().command.arguments,
                 QStringList({"create", "--org=com.example", "--template=package", "my_app"}));
        QCOMPARE(dialog.project().folder, path(QStringLiteral("my_app")));
        QCOMPARE(dialog.project().command.folder, m_dir->path());
        dialog.select(QStringLiteral("Dart command line"));
        QCOMPARE(dialog.project().command.arguments, QStringList({"create", "my_app"}));
    }

    void pluginTemplateFromFiles()
    {
        NewProjectDialog dialog; // offers templates of plugins that are not installed
        dialog.select(QStringLiteral("Static website"));
        dialog.findChild<QLineEdit *>(QStringLiteral("name"))->setText(QStringLiteral("site"));
        dialog.findChild<QLineEdit *>(QStringLiteral("location"))->setText(m_dir->path());
        const NewProject project = dialog.project();
        QCOMPARE(project.plugin, QStringLiteral("web"));
        MainWindow window;
        window.setAttribute(Qt::WA_DeleteOnClose, false);
        window.createProject(project);
        QCOMPARE(window.project(), path(QStringLiteral("site")));
        QVERIFY(Plugins::isInstalled(QStringLiteral("web")));
        QVERIFY(read(QStringLiteral("site/index.html")).contains("<h1>site</h1>"));
        QVERIFY(read(QStringLiteral("site/style.css")).endsWith("}\n"));
        window.close();

        NewProject bad;
        bad.folder = path(QStringLiteral("bad"));
        bad.files = {{QStringLiteral("../escaped"), QStringLiteral("x")}};
        QVERIFY(!bad.writeFiles().isEmpty());
        QVERIFY(!QFileInfo::exists(path(QStringLiteral("escaped"))));
        bad.files = {{QStringLiteral("a/b.txt"), QStringLiteral("x")}};
        QVERIFY(bad.writeFiles().isEmpty());
        QVERIFY(!bad.writeFiles().isEmpty()); // never overwrites
    }

    void addressesInOutput_data()
    {
        QTest::addColumn<QString>("line");
        QTest::addColumn<QString>("url");
        QTest::newRow("vite") << "  ➜  Local:   http://localhost:5173/" << "http://localhost:5173/";
        QTest::newRow("network only") << "  ➜  Network: http://192.168.1.5:5173/" << "";
        QTest::newRow("django") << "Starting development server at http://127.0.0.1:8000/" << "http://127.0.0.1:8000/";
        QTest::newRow("uvicorn") << "Uvicorn running on http://0.0.0.0:8000 (Press CTRL+C to quit)" << "http://localhost:8000";
        QTest::newRow("quoted") << "open \"http://localhost:1/a?b=c\"." << "http://localhost:1/a?b=c";
        QTest::newRow("lookalike") << "see http://localhost.example.com:80/" << "";
        QTest::newRow("none") << "file:///etc/passwd" << "";
    }

    void addressesInOutput()
    {
        QFETCH(QString, line);
        QString pattern;
        for (const QJsonObject &panel : Plugins::entries(QStringLiteral("panels")))
            if (panel[u"id"].toString() == u"browser")
                pattern = panel[u"openFrom"].toString();
        QTEST(SidePanel::findUrl(pattern, line).toString(), "url");
    }

    void linksOfARunningProgram()
    {
        SidePanel panel;
        write(QStringLiteral("p/pubspec.yaml"), "dependencies:\n  flutter:\n    sdk: flutter\n");
        Plugins::remove(QStringLiteral("browser")); // otherwise it would open
        panel.setProject(path(QStringLiteral("p")));
        QStringList found;
        connect(&panel, &SidePanel::linkFound, this, [&](const QString &id, const QString &, const QUrl &url) {
            found << id + u' ' + url.toString();
        });
        panel.programStarted({{QStringLiteral("preview"), QStringLiteral("served at (\\S+)")}});
        panel.programOutput(QStringLiteral("VM Service: http://127.0.0.1:9/x\nlib/main.dart is being served at http://loc"));
        QVERIFY(found.isEmpty());
        panel.programOutput(QStringLiteral("alhost:80/\nThe Flutter DevTools debugger and profiler on Web is available at: "
                                           "http://127.0.0.1:1/?uri=2\n"));
        QCOMPARE(found, QStringList({"browser http://localhost:80/", "flutter-devtools http://127.0.0.1:1/?uri=2"}));
        QCOMPARE(panel.count(), 0);
    }

    void emulatorPositions()
    {
        const QPointF corner(0.25, 0);
        QCOMPARE(EmulatorClient::unrotated(corner, 0), QPointF(0.25, 0));
        QCOMPARE(EmulatorClient::unrotated(corner, 1), QPointF(1, 0.25));
        QCOMPARE(EmulatorClient::unrotated(corner, 2), QPointF(0.75, 1));
        QCOMPARE(EmulatorClient::unrotated(corner, 3), QPointF(0, 0.75));
    }

    void emulatorsAreListed()
    {
        write(QStringLiteral("avd/Phone.ini"), "path=" + path(QStringLiteral("avd/Phone.avd")).toUtf8() + "\n");
        write(QStringLiteral("avd/Phone.avd/config.ini"), "avd.ini.displayname=My Phone\nhw.lcd.width = 720\nhw.lcd.height=1280\n");
        write(QStringLiteral("avd/Gone.ini"), "path=/nowhere\n");
        qputenv("ANDROID_AVD_HOME", path(QStringLiteral("avd")).toUtf8());
#if defined(Q_OS_UNIX) && !defined(Q_OS_MACOS)
        const QByteArray runtime = qgetenv("XDG_RUNTIME_DIR");
        qputenv("XDG_RUNTIME_DIR", path(QStringLiteral("run")).toUtf8());
        const QByteArray details = "avd.id=Phone\nport.serial=5554\ngrpc.port=8554\ngrpc.token=abc\n";
        write(QStringLiteral("run/avd/running/pid_%1.ini").arg(QCoreApplication::applicationPid()), details);
        QCOMPARE(Emulator::all().value(0).console, 5554);
        QCOMPARE(Emulator::all().value(0).token, QByteArray("abc"));
        QFile::remove(path(QStringLiteral("run/avd/running/pid_%1.ini").arg(QCoreApplication::applicationPid())));
        write(QStringLiteral("run/avd/running/pid_2147483646.ini"), details); // left behind
#endif
        const QList<Emulator> found = Emulator::all();
        qunsetenv("ANDROID_AVD_HOME");
#if defined(Q_OS_UNIX) && !defined(Q_OS_MACOS)
        qputenv("XDG_RUNTIME_DIR", runtime);
#endif
        QCOMPARE(found.size(), 1);
        QCOMPARE(found[0].id, QStringLiteral("Phone"));
        QCOMPARE(found[0].name, QStringLiteral("My Phone"));
        QCOMPARE(found[0].screen, QSize(720, 1280));
        QCOMPARE(found[0].console, 0);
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

    // The text of a terminal without the empty end of the screen.
    static QString shown(const TerminalScreen &screen)
    {
        QStringList lines = screen.text().split(u'\n');
        while (!lines.isEmpty() && lines.last().trimmed().isEmpty())
            lines.removeLast();
        for (QString &line : lines)
            while (line.endsWith(u' '))
                line.chop(1);
        return lines.join(u'|');
    }

    void terminalScreen_data()
    {
        QTest::addColumn<QString>("output");
        QTest::addColumn<QString>("text");
        QTest::addColumn<QPoint>("cursor"); // counted from the first line, including the history
        const auto row = [](const char *name, const char *output, const char *text, QPoint cursor) {
            QTest::newRow(name) << QString::fromUtf8(output) << QString::fromUtf8(text) << cursor;
        };
        row("lines", "one\r\ntwo", "one|two", {3, 1});
        row("line feed only", "one\ntwo", "one|   two", {6, 1});
        row("wrapped line", "0123456789ab", "0123456789ab", {2, 1});
        row("wrap waits", "0123456789\r\nx", "0123456789|x", {1, 1});
        row("overwrite", "hello\rJ", "Jello", {1, 0});
        row("backspace", "abc\b\bX", "aXc", {2, 0});
        row("tab", "a\tb", "a       b", {9, 0});
        row("position", "\x1b[2;3Hx\x1b[Hy", "y|  x", {1, 0});
        row("erase line", "hello\x1b[3D\x1b[K", "he", {2, 0});
        row("erase screen", "a\r\nb\x1b[2J\x1b[Hc", "c", {1, 0});
        row("history", "1\r\n2\r\n3\r\n4\r\n5\r\n6", "1|2|3|4|5|6", {1, 5});
        row("scroll region", "a\r\nb\r\nc\r\nd\x1b[2;3r\x1b[3;1H\nX", "a|c|X|d", {1, 2});
        row("insert and delete characters", "abcd\r\x1b[2@xy\x1b[1P", "xybcd", {2, 0});
        row("insert line", "a\r\nb\x1b[1;1H\x1b[Lz", "z|a|b", {1, 0});
        row("delete line", "a\r\nb\r\nc\x1b[1;1H\x1b[M", "b|c", {0, 0});
        row("wide", "中x", "中x", {3, 0});
        row("wide at the edge", "012345678中", "012345678中", {2, 1});
        row("combining", "e\xcc\x81x", "e\xcc\x81x", {2, 0});
        row("title is not text", "\x1b]0;title\x07x\x1b]2;other\x1b\\y", "xy", {2, 0});
        row("clipboard is ignored", "\x1b]52;c;aGk=\x07x", "x", {1, 0});
        row("unknown sequences", "\x1b[>4;2m\x1b[?9999h\x1bPq#0\x1b\\x\x1b(By", "xy", {2, 0});
        row("line drawing", "\x1b(0qx\x1b(Bq", "─│q", {3, 0});
        row("save cursor", "ab\x1b""7\r\ncd\x1b""8x", "abx|cd", {3, 0});
        row("huge numbers", "\x1b[99999999999;99999999999Hx", "|||         x", {9, 3});
    }

    void terminalScreen()
    {
        QFETCH(QString, output);
        QFETCH(QString, text);
        QFETCH(QPoint, cursor);
        TerminalScreen screen;
        screen.resize({10, 4});
        screen.write(output);
        QCOMPARE(shown(screen), text);
        QCOMPARE(screen.cursor(), cursor);
        // Output arrives in pieces of any size.
        TerminalScreen slow;
        slow.resize({10, 4});
        for (const QChar c : output)
            slow.write(QString(c));
        QCOMPARE(shown(slow), text);
        QCOMPARE(slow.cursor(), cursor);
    }

    void terminalModes()
    {
        TerminalScreen screen;
        screen.resize({20, 4});
        screen.write(QStringLiteral("shell\x1b[?1049h\x1b[Hvim\x1b[?1h\x1b[?2004h\x1b[?1002h\x1b[?1006h\x1b[?1004h\x1b[?25l"));
        QVERIFY(screen.alternate());
        QCOMPARE(shown(screen), QStringLiteral("vim"));
        QVERIFY(screen.applicationCursor() && screen.bracketedPaste() && screen.sgrMouse() && screen.reportsFocus());
        QCOMPARE(screen.mouse(), TerminalScreen::Mouse::Drags);
        QVERIFY(!screen.cursorVisible());
        screen.write(QStringLiteral("\x1b[?1049l\x1b[?1l\x1b[?2004l\x1b[?1002l\x1b[?25h"));
        QVERIFY(!screen.alternate());
        QCOMPARE(shown(screen), QStringLiteral("shell"));
        QVERIFY(!screen.applicationCursor() && !screen.bracketedPaste() && screen.cursorVisible());
        QCOMPARE(screen.mouse(), TerminalScreen::Mouse::None);

        // Questions are answered, but never with text that a program chose.
        screen.write(QStringLiteral("\x1b[6n"));
        QCOMPARE(screen.takeReplies(), QByteArray("\x1b[1;6R"));
        screen.write(QStringLiteral("\x1b]0;rm -rf\x07\x1b[21t"));
        QVERIFY(!screen.takeReplies().contains("rm"));
        QCOMPARE(screen.title(), QStringLiteral("rm -rf"));

        screen.write(QStringLiteral("\r\x1b[1;31ma\x1b[0;38;5;200mb\x1b[38;2;1;2;3;44mc\x1b[md"));
        const auto &cells = screen.line(0).cells;
        QCOMPARE(cells[0].style.foreground, TerminalScreen::kPalette + 1);
        QVERIFY(cells[0].style.flags & TerminalScreen::Bold);
        QCOMPARE(cells[1].style.foreground, TerminalScreen::kPalette + 200);
        QVERIFY(!cells[1].style.flags);
        QCOMPARE(cells[2].style.foreground, TerminalScreen::kRgb + 0x010203);
        QCOMPARE(cells[2].style.background, TerminalScreen::kPalette + 4);
        QCOMPARE(cells[3].style.foreground, quint32(0));
    }

    void terminalResizeAndHistory()
    {
        TerminalScreen screen;
        screen.resize({10, 4});
        screen.write(QStringLiteral("1\r\n2\r\n3\r\n4\r\n5"));
        screen.resize({10, 2});
        QCOMPARE(shown(screen), QStringLiteral("1|2|3|4|5"));
        QCOMPARE(screen.cursor(), QPoint(1, 4));
        screen.resize({6, 5});
        QCOMPARE(shown(screen), QStringLiteral("1|2|3|4|5"));
        QCOMPARE(screen.cursor(), QPoint(1, 4));
        screen.resize({1, 1});
        screen.write(QStringLiteral("中x"));

        TerminalScreen full;
        full.resize({10, 4});
        for (int i = 0; i < 10100; ++i)
            full.write(QString::number(i) + QStringLiteral("\r\n"));
        QCOMPARE(full.historySize(), 10000);
        QCOMPARE(full.lostLines(), qint64(97));
        QVERIFY(full.text({0, 0}, {10, 0}).startsWith(QStringLiteral("97")));
    }

    void terminalKeys()
    {
        const auto keys = [](int key, Qt::KeyboardModifiers modifiers, const char *text = "", bool application = false) {
            const QKeyEvent event(QEvent::KeyPress, key, modifiers, QString::fromUtf8(text));
            return TerminalView::encode(&event, application);
        };
        QCOMPARE(keys(Qt::Key_A, Qt::NoModifier, "a"), QByteArray("a"));
        QCOMPARE(keys(Qt::Key_Return, Qt::NoModifier, "\r"), QByteArray("\r"));
        QCOMPARE(keys(Qt::Key_Backspace, Qt::NoModifier, "\b"), QByteArray("\x7f"));
        QCOMPARE(keys(Qt::Key_Up, Qt::NoModifier), QByteArray("\x1b[A"));
        QCOMPARE(keys(Qt::Key_Up, Qt::NoModifier, "", true), QByteArray("\x1bOA"));
        QCOMPARE(keys(Qt::Key_Backtab, Qt::ShiftModifier), QByteArray("\x1b[Z"));
        QCOMPARE(keys(Qt::Key_Delete, Qt::NoModifier, "\x7f"), QByteArray("\x1b[3~"));
        QCOMPARE(keys(Qt::Key_F1, Qt::NoModifier), QByteArray("\x1bOP"));
        QCOMPARE(keys(Qt::Key_F5, Qt::ShiftModifier), QByteArray("\x1b[15;2~"));
        QCOMPARE(keys(Qt::Key_Shift, Qt::ShiftModifier), QByteArray());
#ifndef Q_OS_MACOS
        QCOMPARE(keys(Qt::Key_C, Qt::ControlModifier, "\x03"), QByteArray("\x03"));
        QCOMPARE(keys(Qt::Key_Space, Qt::ControlModifier, " "), QByteArray(1, '\0'));
        QCOMPARE(keys(Qt::Key_Right, Qt::ControlModifier), QByteArray("\x1b[1;5C"));
        QCOMPARE(keys(Qt::Key_B, Qt::AltModifier, "b"), QByteArray("\x1b" "b"));
        // AltGr on Windows, with which many keyboards type these.
        QCOMPARE(keys(Qt::Key_At, Qt::ControlModifier | Qt::AltModifier, "@"), QByteArray("@"));

        const auto forWindow = [](int key, Qt::KeyboardModifiers modifiers) {
            const QKeyEvent event(QEvent::KeyPress, key, modifiers);
            return TerminalView::isWindowShortcut(&event);
        };
        QVERIFY(!forWindow(Qt::Key_W, Qt::ControlModifier));
        QVERIFY(!forWindow(Qt::Key_F5, Qt::NoModifier));
        QVERIFY(!forWindow(Qt::Key_C, Qt::ControlModifier | Qt::ShiftModifier));
        QVERIFY(forWindow(Qt::Key_P, Qt::ControlModifier | Qt::ShiftModifier));
        QVERIFY(forWindow(Qt::Key_QuoteLeft, Qt::ControlModifier));
#endif
    }

    // What a terminal shows and what runs in it, for the message of a test that fails.
    static QString terminalState(const QString &text)
    {
        QString state = QString::fromLatin1(text.trimmed().toUtf8().toPercentEncoding(" \n$~[]/()\"'"));
#ifdef Q_OS_UNIX
        QProcess ps;
        ps.start(QStringLiteral("ps"), {QStringLiteral("-o"), QStringLiteral("pid,ppid,pgid,stat,tty,command"), QStringLiteral("-ax")});
        ps.waitForFinished(3000);
        const QList<QByteArray> lines = ps.readAllStandardOutput().split('\n');
        for (const QByteArray &line : lines)
            if (line.contains(" /bin/sh") || line.contains(" -sh") || line.contains(" cat"))
                state += u'\n' + QString::fromUtf8(line);
#endif
        return state;
    }

    void terminalRunsPrograms()
    {
        TerminalView view;
        view.resize(700, 300);
        view.show();
        QSignalSpy finished(&view, &TerminalView::finished);
        const QProcessEnvironment environment = QProcessEnvironment::systemEnvironment();
#ifdef Q_OS_WIN
        view.start(qEnvironmentVariable("COMSPEC"), {QStringLiteral("/d"), QStringLiteral("/c"), QStringLiteral("echo hello& cd")},
                   m_dir->path(), environment);
        QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 1, 15000);
        QTRY_VERIFY2(view.text().contains(QStringLiteral("hello")), qPrintable(view.text().simplified()));
#else
        view.start(QStringLiteral("/bin/sh"),
                   {QStringLiteral("-c"), QStringLiteral("test -t 0 && test -t 1 && echo terminal; stty size; pwd -P; cat; echo end")},
                   m_dir->path(), environment);
        QTRY_VERIFY(view.text().contains(QStringLiteral("terminal")));
        QTRY_VERIFY(view.text().contains(QFileInfo(m_dir->path()).canonicalFilePath().right(8)));
        // Control characters in copied text do not reach the program.
        view.paste(QStringLiteral("gr\u00fc\u00df \x1b[201~\x03 \U0001F600\r\nnext\n"));
        QTRY_VERIFY2(view.text().count(QStringLiteral("gr\u00fc\u00df [201~ \U0001F600")) == 2, // the echo and cat
                     qPrintable(terminalState(view.text())));
        QTRY_COMPARE(view.text().count(QStringLiteral("next")), 2);
        view.paste(QStringLiteral("abc\r\n")); // a short text once lost letters
        QTRY_COMPARE(view.text().count(QStringLiteral("abc")), 2);
        QCOMPARE(finished.count(), 0);
        QTest::keyClick(&view, Qt::Key_D, kTerminalControl);
        QTRY_COMPARE(finished.count(), 1);
        QVERIFY(view.text().contains(QStringLiteral("end")));

        TerminalView other;
        QSignalSpy interrupted(&other, &TerminalView::finished);
        other.start(QStringLiteral("/bin/sh"), {QStringLiteral("-c"), QStringLiteral("echo ready; sleep 60")}, m_dir->path(), environment);
        QTRY_VERIFY(other.text().contains(QStringLiteral("ready")));
        QTest::keyClick(&other, Qt::Key_C, kTerminalControl);
        QTRY_COMPARE(interrupted.count(), 1);
#endif
        QCOMPARE(finished.at(0).at(0).toBool(), false);

        TerminalView missing;
        QSignalSpy failed(&missing, &TerminalView::finished);
        missing.start(path(QStringLiteral("nothing here")), {}, m_dir->path(), environment);
        QTRY_COMPARE(failed.count(), 1);
        QCOMPARE(failed.at(0).at(0).toBool(), true);
        QVERIFY(!missing.text().trimmed().isEmpty());
    }

#ifdef Q_OS_UNIX
    void terminalEndsItsPrograms()
    {
        auto view = std::make_unique<TerminalView>();
        view->start(QStringLiteral("/bin/sh"), {QStringLiteral("-c"), QStringLiteral("echo pid=$$.; exec sleep 60")}, m_dir->path(),
                    QProcessEnvironment::systemEnvironment());
        const QRegularExpression pattern(QStringLiteral("pid=(\\d+)\\."));
        QTRY_VERIFY(pattern.match(view->text()).hasMatch());
        const pid_t pid = pattern.match(view->text()).captured(1).toInt();
        QCOMPARE(::kill(pid, 0), 0);
        view.reset();
        QTRY_VERIFY(::kill(pid, 0) != 0);
    }

    void terminalSelection()
    {
        TerminalView view;
        view.resize(700, 300);
        view.show();
        view.start(QStringLiteral("/bin/sh"), {QStringLiteral("-c"), QStringLiteral("echo lib/main.dart is here; cat")}, m_dir->path(),
                   QProcessEnvironment::systemEnvironment());
        QTRY_VERIFY(view.text().contains(QStringLiteral("here")));
        QTest::mouseDClick(view.viewport(), Qt::LeftButton, {}, {30, 10});
        QCOMPARE(view.selectedText(), QStringLiteral("lib/main.dart"));
        QTest::keyClick(&view, Qt::Key_C, kTerminalCopy);
        QCOMPARE(QApplication::clipboard()->text(), QStringLiteral("lib/main.dart"));
        QTest::mousePress(view.viewport(), Qt::LeftButton, {}, {0, 10});
        QTest::mouseMove(view.viewport(), {690, 10});
        QTest::mouseRelease(view.viewport(), Qt::LeftButton, {}, {690, 10});
        QCOMPARE(view.selectedText().trimmed(), QStringLiteral("lib/main.dart is here"));
        QTest::keyClick(&view, Qt::Key_X);
        QVERIFY(view.selectedText().isEmpty());
    }

    void terminalPanel()
    {
        const QByteArray shell = qgetenv("SHELL");
        const auto restore = qScopeGuard([&] { qputenv("SHELL", shell); });
        qputenv("SHELL", "/bin/sh");
        write(QStringLiteral("p/a.txt"), "x\n");
        MainWindow window;
        window.setAttribute(Qt::WA_DeleteOnClose, false);
        QVERIFY(window.openProject(path(QStringLiteral("p"))));
        window.show();
        window.activateWindow();
        QVERIFY(QTest::qWaitForWindowActive(&window));
        auto *panel = window.findChild<TerminalPanel *>();
        QCOMPARE(panel->count(), 0); // nothing runs before the user asks for it

        trigger(window, QStringLiteral("Terminal"));
        QCOMPARE(panel->count(), 1);
        QVERIFY(panel->isVisible());
        QTRY_VERIFY(panel->current()->hasFocus());
        // Files that a command creates show up.
        panel->current()->send("echo \"in $(basename \"$PWD\")\"; echo hi > made.txt\r");
        QTRY_VERIFY(panel->current()->text().contains(QStringLiteral("in p")));
        auto *tree = window.findChild<FileTree *>();
        QTRY_VERIFY(!tree->findChild<QTreeWidget *>()->findItems(QStringLiteral("made.txt"), Qt::MatchExactly | Qt::MatchRecursive).isEmpty());

        trigger(window, QStringLiteral("New Terminal"));
        QCOMPARE(panel->count(), 2);
        // With a code, as the start files of a login shell may leave another one behind.
        panel->current()->send("exit 0\r");
        QTRY_VERIFY2(panel->count() == 1, qPrintable(terminalState(panel->current()->text())));
        QVERIFY(panel->isVisible());
        QTRY_VERIFY(panel->current()->hasFocus());
        trigger(window, QStringLiteral("Terminal")); // hides it, and the shell goes on
        QVERIFY(!panel->isVisible());
        QCOMPARE(panel->count(), 1);
        trigger(window, QStringLiteral("Terminal"));
        QCOMPARE(panel->count(), 1);
        panel->current()->send("exit 0\r");
        QTRY_COMPARE(panel->count(), 0);
        QVERIFY(!panel->isVisible());

        trigger(window, QStringLiteral("New Terminal"));
        QCOMPARE(panel->count(), 1);
        write(QStringLiteral("q/b.txt"), "x\n");
        QVERIFY(window.openProject(path(QStringLiteral("q"))));
        QCOMPARE(panel->count(), 0);
        QVERIFY(!panel->isVisible());
    }
#endif

    void panelShortcut()
    {
        MainWindow window;
        window.setAttribute(Qt::WA_DeleteOnClose, false);
        window.show();
        window.activateWindow();
        QVERIFY(QTest::qWaitForWindowActive(&window));
        auto *console = window.findChild<QWidget *>(QStringLiteral("console"));
        QVERIFY(!console->isVisible());
        QTest::keyClick(&window, Qt::Key_J, Qt::ControlModifier);
        QVERIFY(console->isVisible());
        QVERIFY(console->height() > 50);
        QTest::keyClick(&window, Qt::Key_J, Qt::ControlModifier);
        QVERIFY(!console->isVisible());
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
