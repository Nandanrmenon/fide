#include "mainwindow.h"

#include "codeeditor.h"
#include "diffview.h"
#include "emulatorpanel.h"
#include "filetree.h"
#include "findbar.h"
#include "gitpanel.h"
#include "imageview.h"
#include "intellisense.h"
#include "languages.h"
#include "managedservers.h"
#include "markdown.h"
#include "newprojectdialog.h"
#include "outputview.h"
#include "plugins.h"
#include "pluginsdialog.h"
#include "preferencesdialog.h"
#include "project.h"
#include "quickopen.h"
#include "runcontroller.h"
#include "searchpanel.h"
#include "settings.h"
#include "sidepanel.h"
#include "terminalpanel.h"
#include "terminalview.h"
#include "textfile.h"
#include "welcomewindow.h"

#include <QApplication>
#include <QCloseEvent>
#include <QDir>
#include <QFileDialog>
#include <QFileSystemWatcher>
#include <QHeaderView>
#include <QInputDialog>
#include <QLabel>
#include <QMenuBar>
#include <QMessageBox>
#include <QPushButton>
#include <QSplitter>
#include <QStatusBar>
#include <QTabWidget>
#include <QToolBar>
#include <QToolButton>
#include <QTreeWidget>
#include <QVBoxLayout>

namespace {

// Whether path is folder itself or somewhere below it.
bool isWithin(const QString &path, const QString &folder)
{
    return path == folder || path.startsWith(folder + u'/');
}

QList<MainWindow *> mainWindows()
{
    QList<MainWindow *> out;
    const QWidgetList widgets = QApplication::topLevelWidgets();
    for (QWidget *widget : widgets)
        if (auto *window = qobject_cast<MainWindow *>(widget))
            out << window;
    return out;
}

} // namespace

MainWindow::MainWindow(QWidget *parent)
    : QMainWindow(parent), m_suggestion(new QFrame), m_suggestionText(new QLabel), m_notice(new QFrame), m_noticeText(new QLabel),
      m_noticeReload(new QPushButton), m_noticeKeep(new QPushButton), m_watcher(new QFileSystemWatcher(this)), m_tree(new FileTree), m_tabs(new QTabWidget), m_markdownBar(new MarkdownBar),
      m_markdownPreview(new MarkdownPreview), m_sidebar(new QTabWidget),
      m_git(new GitPanel), m_diff(new DiffView(this)), m_search(new SearchPanel), m_findBar(new FindBar), m_run(new RunController(this)),
      m_side(new SidePanel),
      m_console(new OutputView(true)), m_output(new OutputView(false)), m_terminals(new TerminalPanel), m_position(new QLabel),
      m_serverStatus(new QLabel), m_problemsButton(new QToolButton), m_problems(new QTreeWidget),
      m_references(new QTreeWidget), m_quickOpen(new QuickOpen(this)),
      m_panel(new QTabWidget)
{
    setAttribute(Qt::WA_DeleteOnClose);
    setWindowTitle(QStringLiteral("Fide"));
    resize(1400, 900);

    m_tabs->setObjectName(QStringLiteral("editors"));
    m_tabs->setTabsClosable(true);
    m_tabs->setMovable(true);
    m_tabs->setDocumentMode(true);
    connect(m_tabs, &QTabWidget::tabCloseRequested, this,
            &MainWindow::closeTab);
    m_diff->hide();
    connect(m_tabs, &QTabWidget::currentChanged, this, [this] {
        updateActions();
        m_findBar->setEditor(currentEditor());
        updateMarkdown();
        if (CodeEditor *editor = currentEditor())
            editor->setFocus();
        else if (auto *image = qobject_cast<ImageView *>(m_tabs->currentWidget()))
            image->setFocus();
        suggestPlugins();
        updateNotice();
    });

    m_notice->setObjectName(QStringLiteral("notice"));
    m_notice->setAutoFillBackground(true);
    m_notice->setBackgroundRole(QPalette::AlternateBase);
    auto *noticeRow = new QHBoxLayout(m_notice);
    noticeRow->setContentsMargins(12, 6, 12, 6);
    m_noticeText->setWordWrap(true);
    m_noticeText->setTextFormat(Qt::PlainText);
    noticeRow->addWidget(m_noticeText, 1);
    noticeRow->addWidget(m_noticeReload);
    noticeRow->addWidget(m_noticeKeep);
    m_notice->hide();
    connect(m_noticeReload, &QPushButton::clicked, this, [this] {
        CodeEditor *editor = currentEditor();
        if (editor && editor->disk() == CodeEditor::Disk::Gone)
            closeEditor(editor);
        else if (editor)
            reload(editor);
    });
    connect(m_noticeKeep, &QPushButton::clicked, this, [this] {
        CodeEditor *editor = currentEditor();
        if (editor && editor->disk() == CodeEditor::Disk::Gone)
            save(editor);
        else if (editor)
            editor->keepText();
        updateNotice();
    });
    m_checkFiles.setSingleShot(true);
    m_checkFiles.setInterval(200); // many programs write a file in several steps
    connect(&m_checkFiles, &QTimer::timeout, this, &MainWindow::checkFiles);
    connect(m_watcher, &QFileSystemWatcher::fileChanged, &m_checkFiles, qOverload<>(&QTimer::start));
    connect(m_quickOpen, &QuickOpen::chosen, this, [this](const QString &path, int line) {
        CodeEditor *editor = path.isEmpty() ? currentEditor() : openFile(path);
        if (editor && line >= 0)
            editor->setCursorPosition({0, line});
        if (editor)
            editor->setFocus();
    });

    m_suggestion->setObjectName(QStringLiteral("suggestion"));
    m_suggestion->setAutoFillBackground(true);
    m_suggestion->setBackgroundRole(QPalette::AlternateBase);
    auto *suggestionRow = new QHBoxLayout(m_suggestion);
    suggestionRow->setContentsMargins(12, 6, 12, 6);
    m_suggestionText->setWordWrap(true);
    m_suggestionText->setTextFormat(Qt::PlainText);
    auto *install = new QPushButton(tr("Install"));
    auto *noThanks = new QPushButton(tr("No Thanks"));
    noThanks->setToolTip(tr("Edit > Plugins has them if you change your mind"));
    suggestionRow->addWidget(m_suggestionText, 1);
    suggestionRow->addWidget(install);
    suggestionRow->addWidget(noThanks);
    m_suggestion->hide();
    connect(install, &QPushButton::clicked, this, [this] {
        Plugins::install(m_suggested);
        pluginsChanged();
    });
    connect(noThanks, &QPushButton::clicked, this, [this] {
        Plugins::turnDown(m_suggested);
        for (MainWindow *window : mainWindows())
            window->suggestPlugins();
    });

    connect(ManagedServers::instance(), &ManagedServers::finished, this, [this](const ServerInfo &server, const QString &error) {
        if (!error.isEmpty()) {
            statusBar()->showMessage(tr("%1: the language server could not be installed").arg(server.name), 10000);
        } else if (ManagedServers::isInstalled(server)) {
            m_clients.removeIf([](const auto &client) { return !client.value(); }); // try those again
            startServers();
        }
    });

    m_problems->setObjectName(QStringLiteral("problems"));
    m_problems->setHeaderLabels({tr("Problem"), tr("Location")});
    m_problems->setRootIsDecorated(false);
    m_problems->setUniformRowHeights(true);
    m_problems->setFrameShape(QFrame::NoFrame);
    m_problems->header()->setStretchLastSection(false);
    m_problems->header()->setSectionResizeMode(0, QHeaderView::Stretch);
    m_problems->header()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
    connect(m_problems, &QTreeWidget::itemActivated, this, [this](const QTreeWidgetItem *item) {
        openLocation(item->data(0, Qt::UserRole).toString(), item->data(1, Qt::UserRole).toPoint());
    });
    m_references->setObjectName(QStringLiteral("references"));
    m_references->setHeaderHidden(true);
    m_references->setUniformRowHeights(true);
    m_references->setFrameShape(QFrame::NoFrame);
    const auto openReference = [this](const QTreeWidgetItem *item) {
        if (item->parent())
            openLocation(item->parent()->data(0, Qt::UserRole).toString(), item->data(0, Qt::UserRole).toPoint());
    };
    connect(m_references, &QTreeWidget::itemActivated, this, openReference);
    connect(m_references, &QTreeWidget::itemClicked, this, openReference);
    m_panel->setDocumentMode(true);
    m_console->setObjectName(QStringLiteral("console"));
    m_panel->addTab(m_console, tr("Console"));
    m_panel->addTab(m_output, tr("Output"));
    m_panel->addTab(m_problems, tr("Problems"));
    m_panel->addTab(m_references, tr("References"));
    m_panel->addTab(m_terminals, tr("Terminal"));
    m_panel->hide();
    connect(m_panel, &QTabWidget::currentChanged, this, [this] {
        if (m_terminals->isVisible())
            m_terminals->activate();
    });
    connect(m_terminals, &TerminalPanel::emptied, this, [this] {
        if (m_terminals->isVisible())
            togglePanel();
    });
    connect(m_terminals, &TerminalPanel::settled, this, [this] {
        // Commands there change files and branches without the window losing the focus.
        if (m_project.isEmpty())
            return;
        m_tree->refresh();
        m_git->refresh();
        m_checkFiles.start();
    });

    auto *editorColumn = new QWidget;
    auto *column = new QVBoxLayout(editorColumn);
    column->setContentsMargins(0, 0, 0, 0);
    column->setSpacing(0);
    column->addWidget(m_suggestion);
    column->addWidget(m_notice);
    column->addWidget(m_findBar);
    column->addWidget(m_markdownBar);
    auto *pages = new QSplitter;
    pages->addWidget(m_tabs);
    pages->addWidget(m_markdownPreview);
    pages->setChildrenCollapsible(false);
    pages->setSizes({500, 500});
    m_markdownPreview->hide();
    column->addWidget(pages, 1);
    connect(m_markdownBar, &MarkdownBar::previewToggled, this, &MainWindow::toggleMarkdownPreview);
    connect(m_markdownPreview, &MarkdownPreview::fileRequested, this, &MainWindow::openFile);
    auto *editorArea = new QSplitter(Qt::Vertical);
    editorArea->addWidget(editorColumn);
    editorArea->addWidget(m_panel);
    editorArea->setStretchFactor(0, 1);
    editorArea->setSizes({650, 220});
    editorArea->setCollapsible(0, false);

    auto *splitter = new QSplitter;
    m_sidebar->setDocumentMode(true);
    m_sidebar->addTab(m_tree, tr("Files"));
    m_sidebar->addTab(m_git, tr("Git"));
    m_sidebar->addTab(m_search, tr("Search"));
    splitter->addWidget(m_sidebar);
    splitter->addWidget(editorArea);
    splitter->addWidget(m_side);
    splitter->setStretchFactor(1, 1);
    splitter->setSizes({280, 1120, 440});
    splitter->setCollapsible(1, false);
    setCentralWidget(splitter);
    m_problemsButton->setAutoRaise(true);
    m_problemsButton->setToolTip(tr("Show or hide the problems panel"));
    connect(m_problemsButton, &QToolButton::clicked, this, [this] {
        if (m_problems->isVisible())
            togglePanel();
        else
            showPanel(m_problems);
    });
    statusBar()->addPermanentWidget(m_serverStatus);
    statusBar()->addPermanentWidget(m_problemsButton);
    statusBar()->addPermanentWidget(m_position);
    m_problemsTimer.setSingleShot(true);
    m_problemsTimer.setInterval(100);
    connect(&m_problemsTimer, &QTimer::timeout, this, &MainWindow::showProblems);
    showProblems();

    connect(m_tree, &FileTree::fileActivated, this, &MainWindow::openFile);
    connect(m_tree, &FileTree::imageRequested, this, &MainWindow::showImage);
    connect(m_tree, &FileTree::createRequested, this, &MainWindow::createItem);
    connect(m_tree, &FileTree::renameRequested, this, &MainWindow::renameItem);
    connect(m_tree, &FileTree::deleteRequested, this, &MainWindow::deleteItem);

    connect(m_git, &GitPanel::statusChanged, m_tree, &FileTree::setGitStatus);
    connect(m_git, &GitPanel::fileActivated, this, &MainWindow::openFile);
    connect(m_git, &GitPanel::changesRequested, this, &MainWindow::showChanges);
    connect(m_git, &GitPanel::changesRead, this, [this](const QString &path, const QString &diff) {
        if (path == m_diff->path())
            m_diff->setDiff(diff);
    });
    connect(m_git, &GitPanel::statusChanged, this, [this] {
        if (m_tabs->indexOf(m_diff) >= 0)
            m_git->readChanges(m_diff->path());
    });
    connect(m_diff, &DiffView::lineActivated, this, &MainWindow::openLocation);
    connect(m_git, &GitPanel::pulled, this, &MainWindow::refreshProject);
    connect(m_git, &GitPanel::output, this, [this](const QString &text) {
        showPanel(m_output);
        m_output->append(text);
    });
    m_search->editorFor = [this](const QString &path) { return editorFor(path); };
    connect(m_search, &SearchPanel::filesChanged, m_git, &GitPanel::refresh);
    connect(m_search, &SearchPanel::matchActivated, this, [this](const QString &path, QPoint position, int length) {
        CodeEditor *editor = openFile(path);
        if (!editor)
            return;
        editor->setCursorPosition(position);
        QTextCursor cursor = editor->textCursor();
        cursor.movePosition(QTextCursor::NextCharacter, QTextCursor::KeepAnchor, length);
        editor->setTextCursor(cursor);
    });

    addToolBar(m_run->toolBar());
    m_run->currentFile = [this] { return currentEditor() ? currentEditor()->path() : QString(); };
    connect(m_run, &RunController::aboutToRun, this, &MainWindow::saveAll);
    m_run->openEmulator = [this](const QString &id) { return m_side->openEmulator(id); };
    connect(m_run, &RunController::previewRequested, this,
            [this](const QString &path) { m_side->openUrl(QStringLiteral("browser"), QUrl::fromLocalFile(path)); });
    const auto clearLinks = [this] {
        qDeleteAll(m_linkActions);
        m_linkActions.clear();
    };
    connect(m_run, &RunController::started, this, [this, clearLinks](const QJsonObject &command) {
        clearLinks();
        m_side->programStarted(command);
    });
    connect(m_run, &RunController::runningChanged, this, [clearLinks](bool running) {
        if (!running)
            clearLinks();
    });
    connect(m_run, &RunController::consoleOutput, m_side, &SidePanel::programOutput);
    connect(m_side, &SidePanel::linkFound, this, [this](const QString &id, const QString &name, const QUrl &url) {
        auto *action = new QAction(tr("Open %1").arg(name), this);
        action->setToolTip(url.toDisplayString());
        connect(action, &QAction::triggered, m_side, [this, id, url] { m_side->openUrl(id, url); });
        m_run->toolBar()->addAction(action);
        m_linkActions << action;
    });
    connect(m_run, &RunController::consoleOutput, m_console, &OutputView::append);
    connect(m_run, &RunController::taskOutput, m_output, &OutputView::append);
    connect(m_run, &RunController::consoleRequested, this, [this] { showPanel(m_console); });
    connect(m_run, &RunController::taskOutputRequested, this, [this] { showPanel(m_output); });
    connect(m_run, &RunController::runningChanged, m_console, &OutputView::setInputEnabled);
    connect(m_run, &RunController::taskFinished, this, &MainWindow::refreshProject);
    connect(m_run, &RunController::editCommandsRequested, this, &MainWindow::editProjectCommands);
    connect(m_console, &OutputView::inputEntered, m_run, &RunController::sendInput);

    m_autoSave.setInterval(5000);
    connect(&m_autoSave, &QTimer::timeout, this, [this] {
        for (CodeEditor *editor : editors())
            if (editor->document()->isModified())
                save(editor, true);
    });

    createMenus();
    applySettings();
    updateActions();
}

void MainWindow::createMenus()
{
    const auto add = [this](QMenu *menu, const QString &text, const QKeySequence &shortcut, auto slot) {
        QAction *action = menu->addAction(text, this, slot);
        action->setShortcut(shortcut);
        return action;
    };
    const auto key = [](int k) { return QKeySequence(Qt::CTRL | Qt::Key(k)); };

    QMenu *file = menuBar()->addMenu(tr("&File"));
    const auto newItem = [this](bool isFolder) {
        const QString selected = m_tree->selectedPath();
        const QFileInfo info(selected);
        createItem(selected.isEmpty() ? m_project : info.isDir() ? selected : info.path(), isFolder);
    };
    add(file, tr("New File…"), key(Qt::Key_N), [newItem] { newItem(false); });
    add(file, tr("New Folder…"), {}, [newItem] { newItem(true); });
    file->addSeparator();
    add(file, tr("New Project…"), {}, [this] { newProject(); });
    add(file, tr("Open Folder…"), key(Qt::Key_O), [this] {
        const QString path = QFileDialog::getExistingDirectory(this, tr("Open Project"));
        if (!path.isEmpty())
            openProject(path);
    });
    add(file, tr("Go to File…"), key(Qt::Key_P), [this] { quickOpen(); });
    m_recentMenu = file->addMenu(tr("Recent Projects"));
    connect(m_recentMenu, &QMenu::aboutToShow, this, &MainWindow::fillRecentMenu);
    file->addSeparator();
    m_editorActions << add(file, tr("Save"), key(Qt::Key_S), [this] { saveCurrent(); });
    m_editorActions << add(file, tr("Save All"), QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_S),
                           [this] { saveAll(); });
    add(file, tr("Close Tab"), key(Qt::Key_W), [this] { closeTab(m_tabs->currentIndex()); });
    add(file, tr("Close Project"), {}, [this] { close(); });
    file->addSeparator();
    add(file, tr("Quit"), key(Qt::Key_Q), [this] { quit(); })->setMenuRole(QAction::QuitRole);

    QMenu *edit = menuBar()->addMenu(tr("&Edit"));
    const auto edits = [&](const QString &text, QKeySequence::StandardKey shortcut, void (QPlainTextEdit::*slot)()) {
        m_editorActions << add(edit, text, shortcut, [this, slot] {
            // The file filter has its own text to edit.
            if (CodeEditor *editor = currentEditor(); editor && editor->hasFocus())
                (editor->*slot)();
        });
    };
    edits(tr("Undo"), QKeySequence::Undo, &QPlainTextEdit::undo);
    edits(tr("Redo"), QKeySequence::Redo, &QPlainTextEdit::redo);
    edit->addSeparator();
    edits(tr("Cut"), QKeySequence::Cut, &QPlainTextEdit::cut);
    edits(tr("Copy"), QKeySequence::Copy, &QPlainTextEdit::copy);
    edits(tr("Paste"), QKeySequence::Paste, &QPlainTextEdit::paste);
    edits(tr("Select All"), QKeySequence::SelectAll, &QPlainTextEdit::selectAll);
    edit->addSeparator();
#ifdef Q_OS_MACOS
    const QKeySequence replaceKey(Qt::CTRL | Qt::ALT | Qt::Key_F); // Cmd+H hides the app
#else
    const QKeySequence replaceKey(Qt::CTRL | Qt::Key_H);
#endif
    m_editorActions << add(edit, tr("Find…"), key(Qt::Key_F), [this] { m_findBar->open(false); });
    m_editorActions << add(edit, tr("Replace…"), replaceKey, [this] { m_findBar->open(true); });
    m_editorActions << add(edit, tr("Find Next"), QKeySequence(Qt::Key_F3), [this] { m_findBar->step(1); });
    m_editorActions << add(edit, tr("Find Previous"), QKeySequence(Qt::SHIFT | Qt::Key_F3),
                           [this] { m_findBar->step(-1); });
    add(edit, tr("Find in Files…"), QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_F), [this] {
        const QString selected = currentEditor() ? currentEditor()->textCursor().selectedText() : QString();
        m_sidebar->show();
        m_sidebar->setCurrentWidget(m_search);
        m_search->activate(selected.contains(QChar::ParagraphSeparator) ? QString() : selected);
    });
    edit->addSeparator();
    add(edit, tr("Plugins…"), {}, [this] { PluginsDialog::manage(this); });
    add(edit, tr("Preferences…"), key(Qt::Key_Comma), [this] { showPreferences(this);})->setMenuRole(QAction::PreferencesRole);

    QMenu *code = menuBar()->addMenu(tr("&Code"));
    const auto service = [&](const QString &text, const QKeySequence &shortcut, void (Intellisense::*slot)()) {
        m_serverActions << add(code, text, shortcut, [this, slot] {
            if (Intellisense *current = intellisense(currentEditor()))
                (current->*slot)();
        });
    };
#ifdef Q_OS_MACOS
    const QKeySequence completionKey(Qt::META | Qt::Key_Space); // Cmd+Space opens Spotlight
#else
    const QKeySequence completionKey(Qt::CTRL | Qt::Key_Space);
#endif
    service(tr("Trigger Completion"), completionKey, &Intellisense::triggerCompletion);
    service(tr("Go to Definition"), QKeySequence(Qt::Key_F12), &Intellisense::goToDefinition);
    service(tr("Find References"), QKeySequence(Qt::SHIFT | Qt::Key_F12), &Intellisense::findReferences);
    m_serverActions << add(code, tr("Rename Symbol…"), QKeySequence(Qt::Key_F2), [this] {
        // The same key renames a file in the tree.
        if (const QString path = m_tree->selectedPath(); m_tree->isAncestorOf(QApplication::focusWidget()) && !path.isEmpty())
            renameItem(path);
        else if (Intellisense *current = intellisense(currentEditor()))
            current->renameSymbol();
    });
    service(tr("Format"), QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_I), &Intellisense::format);
    service(tr("Code Actions…"), key(Qt::Key_Period), &Intellisense::triggerCodeActions);
    m_editorActions << add(code, tr("Toggle Comment"), key(Qt::Key_Slash), [this] {
        if (CodeEditor *editor = currentEditor())
            editor->toggleComment();
    });
    code->addSeparator();
    add(code, tr("Restart Language Servers"), {}, [this] { restartServers(); });

    m_run->fillMenu(menuBar()->addMenu(tr("&Project")));

    QMenu *view = menuBar()->addMenu(tr("&View"));
    add(view, tr("Toggle Sidebar"), key(Qt::Key_B), [this] { m_sidebar->setVisible(m_sidebar->isHidden()); });
    add(view, tr("Toggle Bottom Panel"), key(Qt::Key_J), [this] { togglePanel(); });
#ifdef Q_OS_MACOS
    const auto terminalKey = Qt::META; // Cmd+` goes to the next window
#else
    const auto terminalKey = Qt::CTRL;
#endif
    add(view, tr("Terminal"), QKeySequence(terminalKey | Qt::Key_QuoteLeft), [this] { toggleTerminal(); });
    add(view, tr("New Terminal"), QKeySequence(terminalKey | Qt::SHIFT | Qt::Key_QuoteLeft), [this] {
        const bool first = !m_terminals->current();
        showPanel(m_terminals); // this opens the first one
        if (!first)
            m_terminals->open();
        m_terminals->activate();
    });
    m_markdownAction = add(view, tr("Markdown Preview"), QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_M),
                           [this] { toggleMarkdownPreview(); });
    m_markdownAction->setEnabled(false);
    QMenu *panels = view->addMenu(tr("Side Panel"));
    connect(panels, &QMenu::aboutToShow, this, [this, panels] {
        panels->clear();
        m_side->fillMenu(panels);
        if (panels->isEmpty())
            panels->addAction(tr("Get Panels…"), this, [this] { PluginsDialog::manage(this); });
        if (m_side->count()) {
            panels->addSeparator();
            panels->addAction(m_side->isHidden() ? tr("Show") : tr("Hide"), this,
                              [this] { m_side->setVisible(m_side->isHidden()); });
        }
    });
}

void MainWindow::fillRecentMenu()
{
    m_recentMenu->clear();
    const QStringList paths = Settings::recentProjects();
    for (const QString &path : paths) {
        if (path == m_project)
            continue;
        QString label = QDir(path).dirName();
        QMenu *menu = m_recentMenu->addMenu(label.replace(u'&', QStringLiteral("&&")));
        menu->menuAction()->setToolTip(QDir::toNativeSeparators(path));
        menu->setEnabled(QFileInfo(path).isDir());
        menu->addAction(tr("Open in This Window"), this, [this, path] { openProject(path); });
        menu->addAction(tr("Open in New Window"), this, [path] {
            auto *window = new MainWindow;
            window->openProject(path);
            window->show();
        });
    }
    if (m_recentMenu->isEmpty())
        m_recentMenu->addAction(tr("No other projects"))->setEnabled(false);
}

// ---- Settings ----

void MainWindow::showPreferences(QWidget *parent)
{
    PreferencesDialog dialog(parent);
    const auto servers = [] {
        QList<QList<QStringList>> commands;
        for (const ServerInfo &server : Languages::servers())
            commands << Languages::serverCommands(server.key);
        return commands;
    };
    const auto before = servers();
    const QJsonObject programs = Settings::pluginState();
    connect(&dialog, &PreferencesDialog::changed, &MainWindow::applySettingsToAll);
    dialog.exec();
    const bool serversChanged = servers() != before;
    const bool programsChanged = Settings::pluginState() != programs;
    for (MainWindow *window : mainWindows()) {
        if (serversChanged)
            window->restartServers();
        if (programsChanged)
            window->m_run->refreshDevices();
    }
}

void MainWindow::applySettingsToAll()
{
    for (MainWindow *window : mainWindows())
        window->applySettings();
}

void MainWindow::applySettings()
{
    const Settings::Editor settings = Settings::editor();
    for (CodeEditor *editor : editors())
        editor->applySettings(settings);
    m_terminals->setTerminalFont(settings.font);
    if (!Settings::autoSave())
        m_autoSave.stop();
    else if (!m_autoSave.isActive())
        m_autoSave.start();
}

// ---- Plugins ----

void MainWindow::pluginsChanged()
{
    for (MainWindow *window : mainWindows())
        window->reloadPlugins();
}

void MainWindow::reloadPlugins()
{
    stopServers();
    for (CodeEditor *editor : editors()) {
        editor->reloadLanguage();
        setUpIntellisense(editor);
    }
    if (!m_project.isEmpty()) {
        const Project details = Project::detect(m_project);
        m_projectServers = details.servers;
        m_run->setProject(details);
        startServers();
        m_side->setProject(m_project);
    }
    updateActions();
    updateMarkdown();
    suggestPlugins();
}

void MainWindow::suggestPlugins()
{
    m_suggested.clear();
    QStringList names;
    const CodeEditor *editor = currentEditor();
    QList<Plugin> plugins = m_project.isEmpty() ? QList<Plugin>() : Plugins::suggestedForProject(m_project);
    const bool forProject = !plugins.isEmpty();
    if (!forProject && editor)
        plugins = Plugins::suggestedForFile(editor->path());
    for (const Plugin &plugin : std::as_const(plugins)) {
        m_suggested << plugin.id;
        names << plugin.name;
    }
    const QString list = names.join(QStringLiteral(", "));
    m_suggestionText->setText(forProject ? tr("Fide has plugins for this project: %1", nullptr, int(names.size())).arg(list)
                                         : tr("Fide has a plugin for this file: %1").arg(list));
    m_suggestion->setHidden(names.isEmpty());
}

// ---- Project ----

bool MainWindow::openProject(const QString &path)
{
    const QString project = QDir::cleanPath(QFileInfo(path).absoluteFilePath());
    if (!m_project.isEmpty()) {
        if (!confirmUnsaved(editors()))
            return false;
        saveWorkspace();
        for (CodeEditor *editor : editors()) {
            removeEditor(editor);
        }
        for (ImageView *image : images())
            removeImage(image);
        closeTab(m_tabs->indexOf(m_diff));
    }

    stopServers();
    m_run->stopAll();
    m_terminals->closeAll();
    m_terminals->setFolder(project);
    if (m_panel->currentWidget() == m_terminals)
        m_panel->hide();
    m_console->clear();
    m_output->clear();
    m_project = project;
    Settings::addRecentProject(project);
    const Settings::Workspace state = Settings::workspace(project);
    m_tree->setRoot(project, state.expandedFolders);
    for (const QString &file : state.openFiles) {
        if (!QFileInfo(file).isFile())
            continue;
        CodeEditor *editor = openFile(file);
        if (editor && state.cursors.contains(file))
            editor->setCursorPosition(state.cursors[file]);
    }
    for (int i = 0; i < m_tabs->count(); ++i)
        if (!state.activeFile.isEmpty() && tabPath(i) == state.activeFile)
            m_tabs->setCurrentIndex(i);
    updateActions();
    m_git->setRoot(project);
    m_search->setRoot(project);
    const Project details = Project::detect(project);
    m_run->setProject(details);
    m_side->setProject(project);
    m_projectServers = details.servers;
    startServers();
    suggestPlugins();
    return true;
}

void MainWindow::refreshProject()
{
    if (m_project.isEmpty())
        return;
    m_tree->refresh();
    m_git->refresh();
    m_checkFiles.start();
    m_run->setProject(Project::detect(m_project));
    suggestPlugins();
}

void MainWindow::newProject()
{
    NewProjectDialog dialog(this);
    if (dialog.exec() == QDialog::Accepted)
        createProject(dialog.project());
}

void MainWindow::createProject(const NewProject &project)
{
    if (!project.plugin.isEmpty() && !Plugins::isInstalled(project.plugin)) {
        Plugins::install({project.plugin});
        pluginsChanged();
    }
    if (const QString error = project.writeFiles(); !error.isEmpty()) {
        showError(tr("New Project"), error);
        return;
    }
    const QString folder = project.folder;
    // Written files are worth opening even if the command after them fails.
    const bool hasFiles = !project.files.isEmpty();
    if (project.command.program.isEmpty()) {
        openProject(folder);
        return;
    }
    const bool started = m_run->runTask(project.command, [this, folder, hasFiles](bool ok) {
        if ((ok || hasFiles) && QFileInfo(folder).isDir())
            openProject(folder);
    });
    if (!started && hasFiles)
        openProject(folder);
}

void MainWindow::editProjectCommands()
{
    const QString path = Project::commandsFile(m_project);
    if (!QFileInfo::exists(path)) {
        QFile file(path);
        if (!file.open(QIODevice::WriteOnly | QIODevice::NewOnly) || file.write(Project::commandsTemplate()) < 0) {
            showError(tr("Edit Project Commands"), file.errorString());
            return;
        }
        file.close();
        refreshProject();
    }
    openFile(path);
}

void MainWindow::saveWorkspace() const
{
    if (m_project.isEmpty())
        return;
    Settings::Workspace state;
    for (int i = 0; i < m_tabs->count(); ++i)
        if (const QString path = tabPath(i); !path.isEmpty() && !state.openFiles.contains(path))
            state.openFiles << path;
    for (const CodeEditor *editor : editors())
        state.cursors[editor->path()] = editor->cursorPosition();
    state.activeFile = tabPath(m_tabs->currentIndex());
    state.expandedFolders = m_tree->expandedFolders();
    Settings::saveWorkspace(m_project, state);
}

void MainWindow::closeEvent(QCloseEvent *event)
{
    if (!confirmUnsaved(editors())) {
        event->ignore();
        return;
    }
    saveWorkspace();
    stopServers();
    m_run->stopAll();
    m_terminals->closeAll();
    if (mainWindows().size() == 1)
        EmulatorPanel::stopStarted();
    if (m_showWelcomeOnClose && mainWindows().size() == 1)
        (new WelcomeWindow)->show();
    event->accept();
}

void MainWindow::quit()
{
    const QList<MainWindow *> windows = mainWindows();
    for (MainWindow *window : windows) {
        window->m_showWelcomeOnClose = false;
        if (!window->close()) {
            window->m_showWelcomeOnClose = true;
            return;
        }
    }
    QApplication::quit();
}

void MainWindow::changeEvent(QEvent *event)
{
    QMainWindow::changeEvent(event);
    // Pick up files changed by other programs while Fide was in the background.
    if (event->type() == QEvent::ActivationChange && isActiveWindow() && !m_project.isEmpty()) {
        m_tree->refresh();
        m_git->refresh();
        m_checkFiles.start();
    }
}

// ---- Files changed by other programs ----

void MainWindow::watchFiles()
{
    // A file that is replaced, as most programs do to save, is not watched any longer.
    QStringList wanted, extra = m_watcher->files();
    QSet<QString> open;
    for (int i = 0; i < m_tabs->count(); ++i)
        if (const QString path = tabPath(i); !path.isEmpty())
            open << path;
    for (const QString &path : std::as_const(open))
        if (!extra.removeOne(path) && QFileInfo::exists(path))
            wanted << path;
    if (!extra.isEmpty())
        m_watcher->removePaths(extra);
    if (!wanted.isEmpty())
        m_watcher->addPaths(wanted);
}

void MainWindow::unwatch(const QString &path)
{
    for (const QString &file : m_watcher->files())
        if (isWithin(file, path))
            m_watcher->removePath(file);
}

void MainWindow::checkFiles()
{
    watchFiles(); // first, so that nothing is missed in between
    for (CodeEditor *editor : editors()) {
        QString error; // shown if the user asks for it
        if (editor->checkDisk() != CodeEditor::Disk::Changed || editor->document()->isModified() || !editor->reload(&error))
            continue;
        if (Intellisense *service = intellisense(editor))
            service->saved();
        if (QFileInfo(editor->path()).path() == m_project)
            m_run->setProject(Project::detect(m_project));
    }
    for (ImageView *image : images())
        image->checkDisk();
    updateNotice();
}

void MainWindow::reload(CodeEditor *editor)
{
    QString error;
    if (!editor->reload(&error))
        showError(tr("Could not open %1").arg(QFileInfo(editor->path()).fileName()), error);
    else if (Intellisense *service = intellisense(editor))
        service->saved();
    updateNotice();
}

void MainWindow::updateMarkdown()
{
    CodeEditor *editor = currentEditor();
    if (editor && !editor->isMarkdown())
        editor = nullptr;
    const bool preview = Settings::markdownPreview();
    m_markdownBar->setEditor(editor);
    m_markdownBar->setPreviewShown(preview);
    m_markdownPreview->setVisible(editor && preview);
    m_markdownPreview->setEditor(preview ? editor : nullptr);
    if (m_markdownAction)
        m_markdownAction->setEnabled(editor);
}

void MainWindow::toggleMarkdownPreview()
{
    Settings::setMarkdownPreview(!Settings::markdownPreview());
    for (MainWindow *window : mainWindows())
        window->updateMarkdown();
}

void MainWindow::updateNotice()
{
    const CodeEditor *editor = currentEditor();
    m_notice->setHidden(!editor || editor->disk() == CodeEditor::Disk::Same);
    if (m_notice->isHidden())
        return;
    const QString name = QFileInfo(editor->path()).fileName();
    const bool gone = editor->disk() == CodeEditor::Disk::Gone;
    m_noticeText->setText(gone ? tr("%1 was deleted or moved by another program.").arg(name)
                               : tr("%1 was changed by another program, and you have unsaved changes to it.").arg(name));
    m_noticeReload->setText(gone ? tr("Close") : tr("Reload"));
    m_noticeReload->setToolTip(gone ? QString() : tr("Replaces your changes. Undo brings them back."));
    m_noticeKeep->setText(gone ? tr("Save Again") : tr("Keep Mine"));
    m_noticeKeep->setToolTip(gone ? QString() : tr("Saving then replaces the other changes."));
}

// ---- Editors ----

QList<CodeEditor *> MainWindow::editors() const
{
    QList<CodeEditor *> out;
    for (int i = 0; i < m_tabs->count(); ++i)
        if (auto *editor = qobject_cast<CodeEditor *>(m_tabs->widget(i)))
            out << editor;
    return out;
}

CodeEditor *MainWindow::currentEditor() const
{
    return qobject_cast<CodeEditor *>(m_tabs->currentWidget());
}

CodeEditor *MainWindow::editorFor(const QString &path) const
{
    for (CodeEditor *editor : editors())
        if (editor->path() == path)
            return editor;
    return nullptr;
}

CodeEditor *MainWindow::openFile(const QString &path)
{
    if (CodeEditor *existing = editorFor(path)) {
        m_tabs->setCurrentWidget(existing);
        return existing;
    }
    auto *editor = new CodeEditor(path);
    QString error;
    if (!editor->load(&error)) {
        delete editor;
        if (ImageView::isImage(path)) {
            showImage(path);
            return nullptr;
        }
        showError(tr("Could not open %1").arg(QFileInfo(path).fileName()), error);
        return nullptr;
    }
    connect(editor, &QPlainTextEdit::modificationChanged, this, [this, editor] { updateTab(editor); });
    connect(editor, &QPlainTextEdit::cursorPositionChanged, this, [this, editor] {
        if (editor == currentEditor())
            updateActions();
    });
    setUpIntellisense(editor);
    if (Intellisense *service = intellisense(editor)) {
        service->setClient(clientFor(editor));
        editor->setDiagnostics(m_diagnostics.value(path));
    }
    const int index = m_tabs->addTab(editor, QString());
    m_tabs->setTabToolTip(index, QDir::toNativeSeparators(path));
    updateTab(editor);
    m_tabs->setCurrentIndex(index);
    watchFiles();
    return editor;
}

QList<ImageView *> MainWindow::images() const
{
    QList<ImageView *> out;
    for (int i = 0; i < m_tabs->count(); ++i)
        if (auto *image = qobject_cast<ImageView *>(m_tabs->widget(i)))
            out << image;
    return out;
}

QString MainWindow::tabPath(int index) const
{
    if (const auto *editor = qobject_cast<CodeEditor *>(m_tabs->widget(index)))
        return editor->path();
    if (const auto *image = qobject_cast<ImageView *>(m_tabs->widget(index)))
        return image->path();
    return {};
}

void MainWindow::showImage(const QString &path)
{
    for (ImageView *image : images())
        if (image->path() == path)
            return m_tabs->setCurrentWidget(image);
    auto *image = new ImageView(path);
    QString error;
    if (!image->load(&error)) {
        delete image;
        showError(tr("Could not open %1").arg(QFileInfo(path).fileName()), error);
        return;
    }
    connect(image, &ImageView::changed, this, [this, image] {
        if (image == m_tabs->currentWidget())
            updateActions();
    });
    const int index = m_tabs->addTab(image, QFileInfo(path).fileName().replace(u'&', QStringLiteral("&&")));
    m_tabs->setTabToolTip(index, QDir::toNativeSeparators(path) + u'\n'
                                     + tr("Ctrl+wheel, + and - zoom, 0 fits it, 1 shows the real size"));
    m_tabs->setCurrentIndex(index);
    watchFiles();
}

void MainWindow::removeImage(ImageView *image)
{
    m_tabs->removeTab(m_tabs->indexOf(image));
    image->deleteLater();
    watchFiles();
}

void MainWindow::setUpIntellisense(CodeEditor *editor)
{
    delete intellisense(editor);
    if (editor->language()->server.isEmpty())
        return;
    auto *service = new Intellisense(editor);
    connect(service, &Intellisense::locationRequested, this, &MainWindow::openLocation);
    connect(service, &Intellisense::editRequested, this, &MainWindow::applyWorkspaceEdit);
    connect(service, &Intellisense::renameRequested, this, &MainWindow::renameEverywhere);
    connect(service, &Intellisense::referencesFound, this, &MainWindow::showReferences);
    connect(service, &Intellisense::message, this, [this](const QString &text) { statusBar()->showMessage(text, 6000); });
}

void MainWindow::updateTab(CodeEditor *editor)
{
    QString name = QFileInfo(editor->path()).fileName().replace(u'&', QStringLiteral("&&"));
    if (editor->document()->isModified())
        name.prepend(QStringLiteral("● "));
    m_tabs->setTabText(m_tabs->indexOf(editor), name);
    updateActions();
}

void MainWindow::updateActions()
{
    const CodeEditor *editor = currentEditor();
    for (QAction *action : std::as_const(m_editorActions))
        action->setEnabled(editor);
    for (QAction *action : std::as_const(m_serverActions))
        action->setEnabled(intellisense(editor));
    QStringList title;
    if (editor)
        title << QFileInfo(editor->path()).fileName() + QStringLiteral("[*]");
    const auto *image = qobject_cast<ImageView *>(m_tabs->currentWidget());
    if (image)
        title << QFileInfo(image->path()).fileName();
    if (!m_project.isEmpty())
        title << QDir(m_project).dirName();
    title << QStringLiteral("Fide");
    setWindowTitle(title.join(QStringLiteral(" — ")));
    setWindowModified(editor && editor->document()->isModified());
    updateServerStatus();
    const QPoint position = editor ? editor->cursorPosition() : QPoint();
    m_position->setText(editor ? tr("Ln %1, Col %2").arg(position.y() + 1).arg(position.x() + 1)
                               : image ? image->description() : QString());
}

bool MainWindow::save(CodeEditor *editor, bool automatic)
{
    if (!editor)
        return true;
    const CodeEditor::Disk disk = editor->checkDisk();
    if (automatic && disk != CodeEditor::Disk::Same) {
        updateNotice();
        return false; // the user decides
    }
    if (disk == CodeEditor::Disk::Changed) {
        const QString name = QFileInfo(editor->path()).fileName();
        QMessageBox box(QMessageBox::Warning, tr("File changed"),
                        tr("%1 was changed by another program since you opened it.\n\n"
                           "Replace those changes with your text, or reload the file and lose yours?").arg(name),
                        QMessageBox::Save | QMessageBox::Discard | QMessageBox::Cancel, this);
        box.button(QMessageBox::Save)->setText(tr("Replace"));
        box.button(QMessageBox::Discard)->setText(tr("Reload"));
        box.setDefaultButton(QMessageBox::Cancel);
        const int choice = box.exec();
        if (choice == QMessageBox::Discard)
            reload(editor);
        updateNotice();
        if (choice != QMessageBox::Save)
            return choice == QMessageBox::Discard && editor->disk() == CodeEditor::Disk::Same;
    }
    QString error;
    if (editor->save(&error)) {
        updateNotice();
        watchFiles();
        if (Intellisense *service = intellisense(editor))
            service->saved();
        if (!automatic)
            m_run->fileSaved(editor->path());
        m_side->fileSaved();
        if (editor->path() == Project::commandsFile(m_project)
            || QFileInfo(editor->path()).path() == m_project) // a manifest may have changed
            m_run->setProject(Project::detect(m_project));
        m_git->refresh();
        return true;
    }
    const QString title = tr("Could not save %1").arg(QFileInfo(editor->path()).fileName());
    if (automatic) // a dialog every five seconds would be unusable
        statusBar()->showMessage(title + QStringLiteral(": ") + error, 10000);
    else
        showError(title, error);
    return false;
}

void MainWindow::saveCurrent()
{
    CodeEditor *editor = currentEditor();
    Intellisense *service = intellisense(editor);
    if (Settings::formatOnSave() && service && service->canFormat())
        service->format([this, editor] { save(editor); }); // not called if the editor is gone
    else
        save(editor);
}

void MainWindow::saveAll()
{
    for (CodeEditor *editor : editors())
        if (editor->document()->isModified())
            save(editor);
}

bool MainWindow::confirmUnsaved(const QList<CodeEditor *> &editors)
{
    QList<CodeEditor *> modified;
    QStringList names;
    for (CodeEditor *editor : editors) {
        if (editor->document()->isModified()) {
            modified << editor;
            names << QFileInfo(editor->path()).fileName();
        }
    }
    if (modified.isEmpty())
        return true;
    const auto choice = QMessageBox::question(
        this, tr("Unsaved changes"),
        tr("Save changes to these files?\n\n%1").arg(names.join(u'\n')),
        QMessageBox::Save | QMessageBox::Discard | QMessageBox::Cancel, QMessageBox::Save);
    if (choice == QMessageBox::Discard)
        return true;
    if (choice != QMessageBox::Save)
        return false;
    for (CodeEditor *editor : std::as_const(modified))
        if (!save(editor))
            return false;
    return true;
}

bool MainWindow::closeEditor(CodeEditor *editor)
{
    if (!editor)
        return true;
    if (!confirmUnsaved({editor}))
        return false;
    removeEditor(editor);
    return true;
}

void MainWindow::closeTab(int index)
{
    if (auto *editor = qobject_cast<CodeEditor *>(m_tabs->widget(index)))
        closeEditor(editor);
    else if (auto *image = qobject_cast<ImageView *>(m_tabs->widget(index)))
        removeImage(image);
    else if (index >= 0)
        m_tabs->removeTab(index);
}

void MainWindow::showChanges(const QString &path)
{
    m_diff->setPath(path);
    const QString title = tr("Changes: %1").arg(QFileInfo(path).fileName()).replace(u'&', QStringLiteral("&&"));
    int index = m_tabs->indexOf(m_diff);
    if (index < 0)
        index = m_tabs->addTab(m_diff, title);
    m_tabs->setTabText(index, title);
    m_tabs->setTabToolTip(index, QDir::toNativeSeparators(path) + u'\n' + tr("Double-click a line to open it"));
    m_tabs->setCurrentIndex(index);
    m_diff->setFocus();
    m_git->readChanges(path);
}

void MainWindow::removeEditor(CodeEditor *editor)
{
    // Close the document now: the same file may be opened again before the editor is deleted.
    if (Intellisense *service = intellisense(editor))
        service->setClient(nullptr);
    m_tabs->removeTab(m_tabs->indexOf(editor));
    editor->deleteLater();
    watchFiles();
}

Intellisense *MainWindow::intellisense(const CodeEditor *editor)
{
    return editor ? editor->findChild<Intellisense *>() : nullptr;
}

// ---- Language server ----

LspClient *MainWindow::clientFor(const CodeEditor *editor)
{
    const QString key = editor->language()->server;
    if (key.isEmpty() || m_project.isEmpty())
        return nullptr;
    const auto it = m_clients.constFind(key);
    return it != m_clients.constEnd() ? *it : startServer(key);
}

LspClient *MainWindow::startServer(const QString &key, int candidate)
{
    if (!languageServersEnabled)
        return nullptr;
    const QList<QStringList> commands = Languages::serverCommands(key);
    if (candidate >= commands.size()) {
        m_clients[key] = nullptr; // do not try again for every file
        if (candidate == 0)
            setServerStatus(key, tr("not installed (see Preferences > Languages)"));
        return nullptr;
    }
    auto *client = new LspClient(this);
    m_clients[key] = client;
    client->applyEdit = [this](const QJsonObject &edit) { return applyWorkspaceEdit(edit); };
    connect(client, &LspClient::ready, this, [this, key] { setServerStatus(key, tr("ready")); });
    connect(client, &LspClient::analyzingChanged, this, [this, key](bool analyzing) {
        setServerStatus(key, analyzing ? tr("analyzing…") : tr("ready"));
    });
    const auto wasReady = std::make_shared<bool>(false);
    connect(client, &LspClient::ready, this, [wasReady] { *wasReady = true; });
    connect(client, &LspClient::failed, this, [=, this](const QString &reason) {
        client->stop();
        clearDiagnostics(key);
        LspClient *next = nullptr;
        if (*wasReady)
            m_clients[key] = nullptr;
        else
            next = startServer(key, candidate + 1);
        if (next) {
            for (CodeEditor *editor : editors())
                if (Intellisense *service = intellisense(editor); service && editor->language()->server == key)
                    service->setClient(next);
        } else {
            setServerStatus(key, tr("stopped"));
            statusBar()->showMessage(reason, 10000);
        }
    });
    connect(client, &LspClient::diagnosticsPublished, this,
            [this](const QString &path, const QList<Diagnostic> &diagnostics) {
                if (diagnostics.isEmpty())
                    m_diagnostics.remove(path);
                else
                    m_diagnostics[path] = diagnostics;
                if (CodeEditor *editor = editorFor(path))
                    editor->setDiagnostics(diagnostics);
                m_problemsTimer.start();
            });
    setServerStatus(key, tr("starting…"));
    client->start(commands[candidate], m_project);
    return m_clients.value(key); // starting may already have failed and moved on
}

void MainWindow::stopServers()
{
    for (CodeEditor *editor : editors()) {
        if (Intellisense *service = intellisense(editor))
            service->setClient(nullptr);
        editor->setDiagnostics({});
    }
    for (LspClient *client : std::as_const(m_clients))
        if (client)
            client->stop();
    m_clients.clear();
    m_serverStatuses.clear();
    m_diagnostics.clear();
    updateServerStatus();
    showProblems();
}

void MainWindow::restartServers()
{
    stopServers();
    startServers();
}

void MainWindow::startServers()
{
    // Some servers report problems for the whole project, so they start before a file is opened.
    for (const QString &key : std::as_const(m_projectServers))
        if (!m_clients.contains(key))
            startServer(key);
    for (CodeEditor *editor : editors())
        if (Intellisense *service = intellisense(editor))
            service->setClient(clientFor(editor));
}

void MainWindow::clearDiagnostics(const QString &server)
{
    for (auto it = m_diagnostics.begin(); it != m_diagnostics.end();) {
        if (Languages::forFile(it.key())->server != server) {
            ++it;
            continue;
        }
        if (CodeEditor *editor = editorFor(it.key()))
            editor->setDiagnostics({});
        it = m_diagnostics.erase(it);
    }
    m_problemsTimer.start();
}

void MainWindow::setServerStatus(const QString &key, const QString &status)
{
    m_serverStatuses[key] = status;
    updateServerStatus();
}

void MainWindow::updateServerStatus()
{
    // Shows the server of the current file.
    const CodeEditor *editor = currentEditor();
    QString key = editor ? editor->language()->server : QString();
    if (!editor && !m_projectServers.isEmpty())
        key = m_projectServers.first();
    QString text = editor ? editor->language()->name : QString();
    if (m_serverStatuses.contains(key))
        for (const ServerInfo &server : Languages::servers())
            if (server.key == key)
                text = QStringLiteral("%1: %2").arg(editor ? editor->language()->name : server.name, m_serverStatuses[key]);
    m_serverStatus->setText(text);
}

void MainWindow::openLocation(const QString &path, QPoint position)
{
    if (CodeEditor *editor = openFile(path)) {
        editor->setCursorPosition(position);
        editor->setFocus();
    }
}

bool MainWindow::applyWorkspaceEdit(const QJsonObject &edit)
{
    QList<QPair<QString, QJsonArray>> files;
    const QJsonObject changes = edit[u"changes"].toObject();
    for (auto it = changes.begin(); it != changes.end(); ++it)
        files.append({Lsp::pathFromUri(it.key()), it.value().toArray()});
    const QJsonArray documents = edit[u"documentChanges"].toArray();
    for (const QJsonValue &document : documents) {
        if (!document[u"edits"].isArray())
            return false; // creating or renaming files is not supported
        files.append({Lsp::pathFromUri(document[u"textDocument"][u"uri"].toString()), document[u"edits"].toArray()});
    }

    // Open everything first, so a file that cannot be opened leaves the others untouched.
    CodeEditor *current = currentEditor();
    QList<CodeEditor *> targets;
    for (const auto &file : std::as_const(files)) {
        CodeEditor *editor = openFile(file.first);
        if (!editor)
            return false;
        targets << editor;
    }
    for (qsizetype i = 0; i < files.size(); ++i)
        targets[i]->applyEdits(files[i].second);
    if (current)
        m_tabs->setCurrentWidget(current);
    return true;
}

void MainWindow::renameEverywhere(const QJsonObject &edit)
{
    const int files = int(edit[u"documentChanges"].isArray() ? edit[u"documentChanges"].toArray().size()
                                                             : edit[u"changes"].toObject().size());
    if (applyWorkspaceEdit(edit))
        statusBar()->showMessage(tr("Renamed in %1 files, which are not saved yet").arg(files), 10000);
    else
        showError(tr("Rename Symbol"), tr("Not all of the files could be changed, so nothing was renamed."));
}

void MainWindow::showReferences(const QString &name, const QJsonArray &locations)
{
    m_references->clear();
    const QDir root(m_project);
    QMap<QString, QList<QPoint>> files;
    for (const QJsonValue &location : locations)
        files[Lsp::pathFromUri(location[u"uri"].toString())] << Lsp::toPoint(location[u"range"][u"start"]);
    for (auto it = files.begin(); it != files.end(); ++it) {
        QString text;
        if (const CodeEditor *editor = editorFor(it.key())) {
            text = editor->text();
        } else {
            TextFile file;
            QString error;
            if (TextFile::load(it.key(), &file, &error))
                text = file.text;
        }
        const QStringList lines = text.split(u'\n');
        auto *parent = new QTreeWidgetItem(m_references, {QStringLiteral("%1  (%2)").arg(root.relativeFilePath(it.key())).arg(it->size())});
        parent->setData(0, Qt::UserRole, it.key());
        std::sort(it->begin(), it->end(), [](QPoint a, QPoint b) { return a.y() != b.y() ? a.y() < b.y() : a.x() < b.x(); });
        for (const QPoint &point : std::as_const(*it)) {
            auto *item = new QTreeWidgetItem(
                parent, {QStringLiteral("%1: %2").arg(point.y() + 1).arg(lines.value(point.y()).trimmed().left(200))});
            item->setData(0, Qt::UserRole, point);
        }
        parent->setExpanded(true);
    }
    showPanel(m_references);
    statusBar()->showMessage(tr("%1 references to %2 in %3 files").arg(locations.size()).arg(name).arg(files.size()), 6000);
}

void MainWindow::quickOpen()
{
    // The other open files first, so that Return goes back and forth between two.
    QStringList first;
    for (int i = 0; i < m_tabs->count(); ++i)
        if (const QString path = tabPath(i); i != m_tabs->currentIndex() && !path.isEmpty())
            first << path;
    m_quickOpen->open(m_project, first);
}

void MainWindow::showProblems()
{
    m_problems->clear();
    const QDir root(m_project);
    QList<QTreeWidgetItem *> items;
    for (auto it = m_diagnostics.cbegin(); it != m_diagnostics.cend(); ++it) {
        for (const Diagnostic &d : it.value()) {
            auto *item = new QTreeWidgetItem(
                {d.message.simplified(),
                 QStringLiteral("%1:%2").arg(root.relativeFilePath(it.key())).arg(d.start.y() + 1)});
            item->setIcon(0, style()->standardIcon(d.severity == Diagnostic::Error     ? QStyle::SP_MessageBoxCritical
                                                   : d.severity == Diagnostic::Warning ? QStyle::SP_MessageBoxWarning
                                                                                       : QStyle::SP_MessageBoxInformation));
            item->setToolTip(0, d.message);
            item->setData(0, Qt::UserRole, it.key());
            item->setData(1, Qt::UserRole, d.start);
            item->setData(0, Qt::UserRole + 1, int(d.severity));
            items << item;
        }
    }
    std::stable_sort(items.begin(), items.end(), [](const QTreeWidgetItem *a, const QTreeWidgetItem *b) {
        return a->data(0, Qt::UserRole + 1).toInt() < b->data(0, Qt::UserRole + 1).toInt();
    });
    m_problems->addTopLevelItems(items);
    m_problemsButton->setText(items.isEmpty() ? tr("No problems") : tr("Problems: %1").arg(items.size()));
}

void MainWindow::showPanel(QWidget *page)
{
    m_panel->setCurrentWidget(page);
    if (m_panel->isHidden())
        togglePanel();
}

void MainWindow::togglePanel()
{
    m_panel->setVisible(m_panel->isHidden());
    // A splitter gives a panel that starts out hidden no space.
    auto *splitter = qobject_cast<QSplitter *>(m_panel->parentWidget());
    if (!m_panel->isHidden() && splitter->sizes().last() < 80)
        splitter->setSizes({qMax(200, splitter->height() - 220), 220});
    if (m_panel->isHidden() && currentEditor())
        currentEditor()->setFocus();
    else if (m_terminals->isVisible())
        m_terminals->activate();
}

void MainWindow::toggleTerminal()
{
    if (m_terminals->isVisible() && m_terminals->isAncestorOf(QApplication::focusWidget())) {
        togglePanel();
        return;
    }
    showPanel(m_terminals);
    m_terminals->activate();
}

// ---- File operations ----

void MainWindow::showError(const QString &title, const QString &text)
{
    QMessageBox::warning(this, title, title + QStringLiteral("\n\n") + text);
}

void MainWindow::createItem(const QString &folder, bool isFolder)
{
    if (m_project.isEmpty())
        return;
    const QString title = isFolder ? tr("New Folder") : tr("New File");
    const QString shown = QDir(m_project).relativeFilePath(folder);
    const QString name = QInputDialog::getText(this, title, tr("Name, in %1:").arg(shown)).trimmed();
    if (name.isEmpty())
        return;
    const QString path = QDir::cleanPath(QDir(folder).filePath(name));
    if (QFileInfo::exists(path)) {
        showError(title, tr("%1 already exists.").arg(name));
        return;
    }
    if (isFolder) {
        if (!QDir().mkpath(path)) {
            showError(title, tr("The folder could not be created."));
            return;
        }
    } else {
        QFile file(path);
        if (!QDir().mkpath(QFileInfo(path).path()) || !file.open(QIODevice::WriteOnly | QIODevice::NewOnly)) {
            showError(title, file.errorString());
            return;
        }
    }
    m_tree->expandFolder(folder);
    m_tree->refresh();
    m_git->refresh();
    if (!isFolder)
        openFile(path);
}

void MainWindow::renameItem(const QString &path)
{
    const QFileInfo info(path);
    const QString name = QInputDialog::getText(this, tr("Rename"), tr("New name:"), QLineEdit::Normal,
                                               info.fileName()).trimmed();
    if (name.isEmpty() || name == info.fileName())
        return;
    const QString target = QDir::cleanPath(info.dir().filePath(name));
    // Changing only the case finds the same file on Windows and macOS.
    if (QFileInfo::exists(target) && target.compare(path, Qt::CaseInsensitive) != 0) {
        showError(tr("Rename"), tr("%1 already exists.").arg(name));
        return;
    }

    QList<CodeEditor *> affected;
    for (CodeEditor *editor : editors())
        if (isWithin(editor->path(), path))
            affected << editor;
    if (!confirmUnsaved(affected))
        return;
    unwatch(path);
    if (!QDir().rename(path, target)) {
        watchFiles();
        showError(tr("Rename"), tr("%1 could not be renamed.").arg(info.fileName()));
        return;
    }
    for (CodeEditor *editor : std::as_const(affected)) {
        const QString newPath = target + editor->path().mid(path.size());
        const QPoint cursor = editor->cursorPosition();
        m_tabs->removeTab(m_tabs->indexOf(editor));
        editor->deleteLater();
        if (CodeEditor *reopened = openFile(newPath))
            reopened->setCursorPosition(cursor);
    }
    for (ImageView *image : images()) {
        if (!isWithin(image->path(), path))
            continue;
        image->setPath(target + image->path().mid(path.size()));
        const int index = m_tabs->indexOf(image);
        m_tabs->setTabText(index, QFileInfo(image->path()).fileName().replace(u'&', QStringLiteral("&&")));
        m_tabs->setTabToolTip(index, QDir::toNativeSeparators(image->path()));
    }
    watchFiles();
    updateActions();
    m_tree->refresh();
    m_git->refresh();
}

void MainWindow::deleteItem(const QString &path)
{
    const QString name = QFileInfo(path).fileName();
    if (QMessageBox::question(this, tr("Delete"), tr("Move \"%1\" to the trash?").arg(name),
                              QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel)
        != QMessageBox::Yes)
        return;
    unwatch(path);
    QFile file(path);
    if (!file.moveToTrash()) {
        watchFiles();
        showError(tr("Delete"), tr("%1 could not be moved to the trash.").arg(name));
        return;
    }
    for (CodeEditor *editor : editors()) {
        if (isWithin(editor->path(), path)) {
            removeEditor(editor);
        }
    }
    for (ImageView *image : images())
        if (isWithin(image->path(), path))
            removeImage(image);
    m_tree->refresh();
    m_git->refresh();
}
