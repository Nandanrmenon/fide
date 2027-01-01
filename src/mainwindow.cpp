#include "mainwindow.h"

#include "aboutdialog.h"
#include "backups.h"
#include "chatpanel.h"
#include "clonedialog.h"
#include "codeeditor.h"
#include "debugger.h"
#include "debugpanel.h"
#include "diffview.h"
#include "emulatorpanel.h"
#include "filetree.h"
#include "findbar.h"
#include "gitpanel.h"
#include "historyview.h"
#include "icons.h"
#include "imageview.h"
#include "intellisense.h"
#include "languages.h"
#include "managedservers.h"
#include "markdown.h"
#include "newprojectdialog.h"
#include "outline.h"
#include "outputview.h"
#include "plugins.h"
#include "pluginsdialog.h"
#include "preferencesdialog.h"
#include "project.h"
#include "releasenotes.h"
#include "quickopen.h"
#include "runcontroller.h"
#include "searchpanel.h"
#include "settings.h"
#include "shortcuts.h"
#include "sidepanel.h"
#include "terminalpanel.h"
#include "testfinder.h"
#include "terminalview.h"
#include "textfile.h"
#include "updates.h"
#include "welcomewindow.h"

#include <QApplication>
#include <QClipboard>
#include <QCloseEvent>
#include <QDesktopServices>
#include <QDir>
#include <QFileDialog>
#include <QFileSystemWatcher>
#include <QHeaderView>
#include <QInputDialog>
#include <QLabel>
#include <QMenuBar>
#include <QMessageBox>
#include <QPushButton>
#include <QSaveFile>
#include <QSplitter>
#include <QStatusBar>
#include <QTabBar>
#include <QTabWidget>
#include <QToolBar>
#include <QToolButton>
#include <QToolTip>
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
    : QMainWindow(parent), m_suggestion(new QFrame), m_suggestionText(new QLabel), m_update(new QFrame), m_updateText(new QLabel), m_updateButton(new QPushButton), m_updateSkip(new QPushButton), m_recovery(new QFrame), m_recoveryText(new QLabel), m_notice(new QFrame), m_noticeText(new QLabel),
      m_noticeReload(new QPushButton), m_noticeKeep(new QPushButton), m_watcher(new QFileSystemWatcher(this)), m_tree(new FileTree), m_tabs(new QTabWidget), m_markdownBar(new MarkdownBar),
      m_markdownPreview(new MarkdownPreview), m_sidebar(new QTabWidget), m_outline(new Outline), m_chat(new ChatPanel),
      m_git(new GitPanel), m_history(new HistoryView(this)), m_conflicts(new QFrame), m_conflictsText(new QLabel), m_resolved(new QPushButton(tr("Mark as Resolved"))), m_diff(new DiffView(this)), m_search(new SearchPanel), m_findBar(new FindBar), m_debugger(new Debugger(this)), m_run(new RunController(m_debugger, this)),
      m_side(new SidePanel),
      m_console(new OutputView(true)), m_output(new OutputView(false)), m_terminals(new TerminalPanel), m_position(new QLabel),
      m_serverStatus(new QLabel), m_problemsButton(new QToolButton), m_problems(new QTreeWidget),
      m_references(new QTreeWidget), m_quickOpen(new QuickOpen(this)),
      m_panel(new QTabWidget)
{
    setAttribute(Qt::WA_DeleteOnClose);
    setWindowTitle(QStringLiteral("Fide"));
    resize(1400, 900);

    m_groups = {m_tabs, new QTabWidget};
    m_tabs->setObjectName(QStringLiteral("editors"));
    m_groups[1]->setObjectName(QStringLiteral("otherEditors"));
    m_groups[1]->hide();
    for (QTabWidget *group : std::as_const(m_groups)) {
        group->setTabsClosable(true);
        group->setMovable(true);
        group->setDocumentMode(true);
        connect(group, &QTabWidget::tabCloseRequested, this, [this, group](int index) { closeTab(group->widget(index)); });
        connect(group, &QTabWidget::currentChanged, this, [this, group] {
            if (group != m_tabs)
                return; // the other side goes on as it is
            pageChanged();
            if (QWidget *page = m_tabs->currentWidget())
                page->setFocus();
        });
        group->tabBar()->setContextMenuPolicy(Qt::CustomContextMenu);
        connect(group->tabBar(), &QWidget::customContextMenuRequested, this, [this, group](const QPoint &at) {
            QWidget *page = group->widget(group->tabBar()->tabAt(at));
            if (!page)
                return;
            QMenu menu;
            menu.addAction(tr("Close"), this, [this, page] { closeTab(page); });
            menu.addAction(tr("Close Others"), this, [this, group, page] {
                for (int i = group->count() - 1; i >= 0; --i)
                    if (group->widget(i) != page && !closeTab(group->widget(i)))
                        return;
            })->setEnabled(group->count() > 1);
            menu.addAction(Shortcuts::command(QStringLiteral("view.split")).name, this, [this, page] { moveToOtherSide(page); })
                ->setEnabled(m_groups[0]->count() + m_groups[1]->count() > 1);
            menu.exec(group->tabBar()->mapToGlobal(at));
        });
    }
    m_diff->hide();
    m_history->hide();
    connect(qApp, &QApplication::focusChanged, this, [this](const QWidget *, const QWidget *now) {
        for (QTabWidget *group : std::as_const(m_groups))
            if (now && group != m_tabs && group->isAncestorOf(now)) {
                m_tabs = group;
                pageChanged();
            }
    });
    m_outlineTimer.setSingleShot(true);
    m_outlineTimer.setInterval(500);
    connect(&m_outlineTimer, &QTimer::timeout, this, &MainWindow::updateOutline);
    connect(m_outline, &Outline::chosen, this, [this](QPoint position) {
        if (CodeEditor *editor = currentEditor()) {
            rememberPlace();
            editor->setCursorPosition(position);
            editor->setFocus();
        }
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
    m_quickOpen->fileSymbols = [this](QuickOpen::Found found) { fileSymbols(std::move(found)); };
    m_quickOpen->projectSymbols = [this](const QString &query, const QuickOpen::Found &found) {
        for (LspClient *client : std::as_const(m_clients))
            if (client && client->isReady() && client->supports(u"workspaceSymbolProvider"))
                client->request(QStringLiteral("workspace/symbol"), {{QStringLiteral("query"), query}}, m_quickOpen,
                                [found](const QJsonValue &result) { found(symbolsFromJson(result)); });
    };
    m_quickOpen->commands = [this] {
        QList<QAction *> found;
        QStringList groups;
        const QList<QAction *> menus = menuBar()->actions();
        for (const QAction *menu : menus)
            if (menu->menu())
                collectCommands(menu->menu(), menu->text().remove(u'&'), &found, &groups);
        QList<QuickOpen::Command> out;
        for (qsizetype i = 0; i < found.size(); ++i) {
            QString name = found[i]->text().replace(QStringLiteral("&&"), QStringLiteral("\n")).remove(u'&').replace(u'\n', u'&');
            if (found[i]->isCheckable() && found[i]->isChecked())
                name += QStringLiteral(" ✓");
            out << QuickOpen::Command{groups[i], name, found[i]->shortcut().toString(QKeySequence::NativeText), found[i]};
        }
        return out;
    };
    connect(m_quickOpen, &QuickOpen::commandChosen, this, [](QAction *action) { action->trigger(); });
    connect(m_quickOpen, &QuickOpen::symbolChosen, this, [this](const QString &path, QPoint position) {
        if (!path.isEmpty())
            openLocation(path, position);
        else if (currentEditor())
            openLocation(currentEditor()->path(), position);
    });
    connect(m_quickOpen, &QuickOpen::chosen, this, [this](const QString &path, int line) {
        if (!path.isEmpty() || line >= 0)
            rememberPlace();
        CodeEditor *editor = path.isEmpty() ? currentEditor() : openFile(path);
        if (editor && line >= 0)
            editor->setCursorPosition({0, line});
        if (editor)
            editor->setFocus();
    });

    m_update->setObjectName(QStringLiteral("update"));
    m_update->setAutoFillBackground(true);
    m_update->setBackgroundRole(QPalette::AlternateBase);
    auto *updateRow = new QHBoxLayout(m_update);
    updateRow->setContentsMargins(12, 6, 12, 6);
    m_updateText->setWordWrap(true);
    m_updateText->setTextFormat(Qt::RichText);
    m_updateText->setOpenExternalLinks(true);
    updateRow->addWidget(m_updateText, 1);
    updateRow->addWidget(m_updateButton);
    updateRow->addWidget(m_updateSkip);
    connect(m_updateButton, &QPushButton::clicked, this, [this] {
        if (!Updates::canInstall()) {
            QDesktopServices::openUrl(QUrl(Updates::page()));
        } else if (Updates::instance()->state() == Updates::Ready) {
            QStringList projects;
            for (const MainWindow *window : mainWindows())
                if (!window->project().isEmpty())
                    projects << window->project();
            if (quit())
                Updates::instance()->installAtExit(projects);
        } else {
            Updates::instance()->download();
        }
    });
    connect(m_updateSkip, &QPushButton::clicked, this, [] {
        if (Updates::instance()->state() == Updates::Downloading)
            Updates::instance()->cancel();
        else
            Updates::skip(Updates::available());
    });
    connect(Updates::instance(), &Updates::changed, this, &MainWindow::updateUpdate);
    updateUpdate();
    Updates::instance()->check();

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

    m_recovery->setObjectName(QStringLiteral("recovery"));
    m_recovery->setAutoFillBackground(true);
    m_recovery->setBackgroundRole(QPalette::AlternateBase);
    auto *recoveryRow = new QHBoxLayout(m_recovery);
    recoveryRow->setContentsMargins(12, 6, 12, 6);
    m_recoveryText->setWordWrap(true);
    m_recoveryText->setTextFormat(Qt::PlainText);
    auto *restore = new QPushButton(tr("Restore"));
    restore->setToolTip(tr("Opens the files with these changes. They are not saved until you do it."));
    auto *discard = new QPushButton(tr("Discard"));
    recoveryRow->addWidget(m_recoveryText, 1);
    recoveryRow->addWidget(restore);
    recoveryRow->addWidget(discard);
    m_recovery->hide();
    connect(restore, &QPushButton::clicked, this, &MainWindow::restoreBackups);
    connect(discard, &QPushButton::clicked, this, [this] {
        if (QMessageBox::question(this, tr("Discard"), tr("Delete these unsaved changes for good?"),
                                  QMessageBox::Discard | QMessageBox::Cancel, QMessageBox::Cancel)
            != QMessageBox::Discard)
            return;
        for (const Backups::Backup &backup : leftBackups())
            Backups::discard(backup);
        offerBackups();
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
        m_search->refresh();
        m_git->refresh();
        m_checkFiles.start();
    });

    auto *editorColumn = new QWidget;
    auto *column = new QVBoxLayout(editorColumn);
    column->setContentsMargins(0, 0, 0, 0);
    column->setSpacing(0);
    column->addWidget(m_update);
    column->addWidget(m_suggestion);
    column->addWidget(m_recovery);
    column->addWidget(m_notice);
    column->addWidget(m_conflicts);
    column->addWidget(m_findBar);
    column->addWidget(m_markdownBar);
    auto *pages = new QSplitter;
    for (QTabWidget *group : std::as_const(m_groups))
        pages->addWidget(group);
    pages->addWidget(m_markdownPreview);
    pages->setChildrenCollapsible(false);
    pages->setSizes({500, 500, 500});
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
    SidePanel::addIconTab(m_sidebar, m_tree, Icons::get(Icons::Files), tr("Files"));
    SidePanel::addIconTab(m_sidebar, m_git, Icons::get(Icons::Branch), tr("Git"));
    SidePanel::addIconTab(m_sidebar, m_search, Icons::get(Icons::Search), tr("Search"));
    m_side->addFixed(m_outline, Icons::get(Icons::List), tr("Outline"));
    m_side->addFixed(m_chat, Icons::get(Icons::Chat), tr("Chat"));
    setUpChat();
    connect(m_side, &QTabWidget::currentChanged, this, &MainWindow::updateOutline);
    splitter->addWidget(m_sidebar);
    splitter->addWidget(editorArea);
    splitter->addWidget(m_side);
    splitter->setStretchFactor(1, 1);
    splitter->setSizes({280, 860, 260});
    splitter->setCollapsible(1, false);
    m_sidebar->setVisible(Settings::panelShown(QStringLiteral("leftPanel")));
    m_side->setVisible(Settings::panelShown(QStringLiteral("rightPanel")));
    // They are also shown by what needs them, and can be dragged shut.
    m_sidebar->installEventFilter(this);
    m_side->installEventFilter(this);
    connect(splitter, &QSplitter::splitterMoved, this, &MainWindow::updateSides);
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
    m_conflicts->setObjectName(QStringLiteral("conflicts"));
    m_conflicts->setAutoFillBackground(true);
    m_conflicts->setBackgroundRole(QPalette::AlternateBase);
    auto *conflictRow = new QHBoxLayout(m_conflicts);
    conflictRow->setContentsMargins(12, 6, 12, 6);
    conflictRow->addWidget(m_conflictsText, 1);
    const auto conflictButton = [&](const QString &text, const QString &toolTip, auto action) {
        auto *button = new QPushButton(text);
        button->setToolTip(toolTip);
        conflictRow->addWidget(button);
        m_conflictButtons << button;
        connect(button, &QPushButton::clicked, this, [this, action] {
            if (CodeEditor *editor = currentEditor()) {
                action(editor);
                editor->setFocus();
            }
        });
    };
    conflictButton(tr("Next"), tr("Go to the next conflict"), [](CodeEditor *editor) { editor->stepConflict(1); });
    conflictButton(tr("Keep Mine"), tr("The green lines, which this branch has"), [](CodeEditor *editor) { editor->resolveConflict(Conflict::Ours); });
    conflictButton(tr("Keep Theirs"), tr("The blue lines, which come in"), [](CodeEditor *editor) { editor->resolveConflict(Conflict::Theirs); });
    conflictButton(tr("Keep Both"), tr("One after the other"), [](CodeEditor *editor) { editor->resolveConflict(Conflict::Both); });
    conflictRow->addWidget(m_resolved);
    m_conflicts->hide();
    connect(m_resolved, &QPushButton::clicked, this, [this] {
        if (CodeEditor *editor = currentEditor(); editor && (!editor->document()->isModified() || save(editor)))
            m_git->markResolved(editor->path());
    });
    m_history->git = [this](const QStringList &arguments, HistoryView::Answer answer) { m_git->git(arguments, std::move(answer)); };
    connect(m_history, &HistoryView::lineActivated, this, &MainWindow::openLocation);
    connect(m_history, &HistoryView::menuRequested, m_git, [this](const QString &commit, QPoint at) { m_git->showCommitMenu(commit, at, false); });
    connect(m_git, &GitPanel::commitRequested, this, [this](const QString &commit, const QString &subject) {
        showPatchTab(subject.size() > 30 ? subject.left(29) + u'…' : subject);
        m_history->showOnly(m_git->topLevel(), commit);
    });
    connect(m_git, &GitPanel::patchRequested, this, [this](const QString &title, const QString &patch) {
        showPatchTab(title);
        m_history->showText(m_git->topLevel(), patch);
    });
    connect(m_git, &GitPanel::terminalRequested, this, [this](const QString &command) {
        showPanel(m_terminals);
        m_terminals->open()->send(command.toUtf8() + '\r');
        m_terminals->activate();
    });
    connect(m_git, &GitPanel::message, this, [this](const QString &text) { statusBar()->showMessage(text, 8000); });
    connect(m_git, &GitPanel::failed, this, [this] { showPanel(m_output); });
    connect(m_git, &GitPanel::historyRequested, this, [this](const QString &path) { showHistory(path); });
    connect(m_git, &GitPanel::stashRequested, this, [this](const QString &commit) {
        showPatchTab(tr("Stash"));
        m_history->showText(m_git->topLevel(), {}); // not those of the commit before
        m_history->showPatch({QStringLiteral("stash"), QStringLiteral("show"), QStringLiteral("--include-untracked"), QStringLiteral("-p"), commit});
    });
    connect(m_git, &GitPanel::saveRequested, this, &MainWindow::saveAll);
    connect(m_git, &GitPanel::statusChanged, this, [this] {
        readCommitted();
        updateConflicts();
        if (groupOf(m_history))
            m_history->refresh();
        if (groupOf(m_diff))
            m_git->readChanges(m_diff->path());
    });
    connect(m_diff, &DiffView::lineActivated, this, &MainWindow::openLocation);
    connect(m_git, &GitPanel::pulled, this, &MainWindow::refreshProject);
    connect(m_git, &GitPanel::output, m_output, &OutputView::append);
    m_search->editorFor = [this](const QString &path) { return editorFor(path); };
    connect(m_search, &SearchPanel::filesChanged, m_git, &GitPanel::refresh);
    connect(m_search, &SearchPanel::matchActivated, this, [this](const QString &path, QPoint position, int length) {
        rememberPlace();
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
        m_run->toolBar()->insertAction(m_toolBarSpace, action);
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

    m_backupTimer.setSingleShot(true);
    m_backupTimer.setInterval(1500);
    connect(&m_backupTimer, &QTimer::timeout, this, &MainWindow::backUp);

    createMenus();
    QToolBar *bar = m_run->toolBar();
    auto *gap = new QWidget;
    gap->setFixedWidth(6);
    bar->insertAction(bar->insertWidget(bar->actions().constFirst(), gap), m_leftAction);
    auto *space = new QWidget;
    space->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    m_toolBarSpace = bar->addWidget(space);
    bar->addAction(m_rightAction);
    setUpDebugger();
    applySettings();
    updateActions();
}

void MainWindow::createMenus()
{
    // Names and keys come from the list of commands.
    const auto add = [this](QMenu *menu, const char *id, auto slot) {
        QAction *action = Shortcuts::action(QString::fromLatin1(id), menu);
        connect(action, &QAction::triggered, this, slot);
        menu->addAction(action);
        return action;
    };

    QMenu *file = menuBar()->addMenu(tr("&File"));
    const auto newItem = [this](bool isFolder) {
        const QString selected = m_tree->selectedPath();
        const QFileInfo info(selected);
        createItem(selected.isEmpty() ? m_project : info.isDir() ? selected : info.path(), isFolder);
    };
    add(file, "file.new", [newItem] { newItem(false); });
    add(file, "file.newFolder", [newItem] { newItem(true); });
    file->addSeparator();
    add(file, "file.newProject", [this] { newProject(); });
    add(file, "file.open", [this] {
        const QString path = QFileDialog::getExistingDirectory(this, tr("Open Project"));
        if (!path.isEmpty())
            openProject(path);
    });
    add(file, "file.clone", [this] {
        CloneDialog dialog(this);
        if (dialog.exec() == QDialog::Accepted)
            openProject(dialog.folder());
    });
    add(file, "file.goTo", [this] { quickOpen(); });
    m_recentMenu = file->addMenu(tr("Recent Projects"));
    connect(m_recentMenu, &QMenu::aboutToShow, this, &MainWindow::fillRecentMenu);
    file->addSeparator();
    m_editorActions << add(file, "file.save", [this] { saveCurrent(); });
    m_editorActions << add(file, "file.saveAll",
                           [this] { saveAll(); });
    add(file, "file.closeTab", [this] { closeTab(m_tabs->currentWidget()); });
    add(file, "file.reopenTab", [this] { reopenTab(); });
    add(file, "file.closeProject", [this] { close(); });
    file->addSeparator();
    add(file, "file.quit", [this] { quit(); })->setMenuRole(QAction::QuitRole);

    QMenu *edit = menuBar()->addMenu(tr("&Edit"));
    const auto edits = [&](const char *id, auto change) {
        m_editorActions << add(edit, id, [this, change] {
            // The file filter has its own text to edit.
            if (CodeEditor *editor = currentEditor(); editor && editor->hasFocus())
                change(editor);
        });
    };
    const auto standard = [&](const char *id) {
        edits(id, [id](CodeEditor *editor) { editor->runEditCommand(QString::fromLatin1(id)); });
    };
    standard("edit.undo");
    standard("edit.redo");
    edit->addSeparator();
    standard("edit.cut");
    standard("edit.copy");
    standard("edit.paste");
    standard("edit.selectAll");
    edit->addSeparator();
    edits("edit.duplicateLine", [](CodeEditor *editor) { editor->duplicateLines(); });
    edits("edit.moveLineUp", [](CodeEditor *editor) { editor->moveLines(false); });
    edits("edit.moveLineDown", [](CodeEditor *editor) { editor->moveLines(true); });
    edits("edit.deleteLine", [](CodeEditor *editor) { editor->deleteLines(); });
    edit->addSeparator();
    edits("edit.nextMatch", [](CodeEditor *editor) { editor->selectNextMatch(); });
    edits("edit.allMatches", [](CodeEditor *editor) { editor->selectAllMatches(); });
    edits("edit.cursorAbove", [](CodeEditor *editor) { editor->addCursor(false); });
    edits("edit.cursorBelow", [](CodeEditor *editor) { editor->addCursor(true); });
    edit->addSeparator();
    m_editorActions << add(edit, "edit.find", [this] { m_findBar->open(false); });
    m_editorActions << add(edit, "edit.replace", [this] { m_findBar->open(true); });
    m_editorActions << add(edit, "edit.findNext", [this] { m_findBar->step(1); });
    m_editorActions << add(edit, "edit.findPrevious",
                           [this] { m_findBar->step(-1); });
    add(edit, "edit.findInFiles", [this] {
        const QString selected = currentEditor() ? currentEditor()->textCursor().selectedText() : QString();
        showSide(m_sidebar);
        m_sidebar->setCurrentWidget(m_search);
        m_search->activate(selected.contains(QChar::ParagraphSeparator) ? QString() : selected);
    });
    edit->addSeparator();
    add(edit, "edit.plugins", [this] { PluginsDialog::manage(this); });
    add(edit, "edit.preferences", [this] { showPreferences(this);})->setMenuRole(QAction::PreferencesRole);

    QMenu *code = menuBar()->addMenu(tr("&Code"));
    const auto service = [&](const char *id, void (Intellisense::*slot)()) {
        m_serverActions << add(code, id, [this, slot] {
            if (Intellisense *current = intellisense(currentEditor()))
                (current->*slot)();
        });
    };
    service("code.complete", &Intellisense::triggerCompletion);
    service("code.definition", &Intellisense::goToDefinition);
    service("code.references", &Intellisense::findReferences);
    add(code, "code.back", [this] { goThroughHistory(m_back, m_forward); });
    add(code, "code.forward", [this] { goThroughHistory(m_forward, m_back); });
    code->addSeparator();
    m_editorActions << add(code, "code.symbol", [this] { quickOpen(QStringLiteral("@")); });
    add(code, "code.projectSymbol", [this] { quickOpen(QStringLiteral("#")); });
    code->addSeparator();
    m_serverActions << add(code, "code.rename", [this] {
        // The same key renames a file in the tree.
        if (const QString path = m_tree->selectedPath(); m_tree->isAncestorOf(QApplication::focusWidget()) && !path.isEmpty())
            renameItem(path);
        else if (Intellisense *current = intellisense(currentEditor()))
            current->renameSymbol();
    });
    service("code.format", &Intellisense::format);
    service("code.actions", &Intellisense::triggerCodeActions);
    m_editorActions << add(code, "code.comment", [this] {
        if (CodeEditor *editor = currentEditor())
            editor->toggleComment();
    });
    code->addSeparator();
    const auto folding = [&](const char *id, void (CodeEditor::*slot)()) {
        m_editorActions << add(code, id, [this, slot] {
            if (CodeEditor *editor = currentEditor())
                (editor->*slot)();
        });
    };
    folding("code.fold", &CodeEditor::foldHere);
    folding("code.unfold", &CodeEditor::unfoldHere);
    folding("code.foldAll", &CodeEditor::foldAll);
    folding("code.unfoldAll", &CodeEditor::unfoldAll);
    code->addSeparator();
    add(code, "code.restartServers", [this] { restartServers(); });

    QMenu *gitMenu = menuBar()->addMenu(tr("&Git"));
    add(gitMenu, "git.commit", [this] {
        showSide(m_sidebar);
        m_sidebar->setCurrentWidget(m_git);
        m_git->focusMessage();
    });
    add(gitMenu, "git.pull", [this] { m_git->pull(); });
    add(gitMenu, "git.push", [this] { m_git->push(); });
    add(gitMenu, "git.fetch", [this] { m_git->fetch(); });
    add(gitMenu, "git.stash", [this] { m_git->askForStash(); });
    add(gitMenu, "git.unstash", [this] { m_git->unstash(); });
    add(gitMenu, "git.history", [this] { showHistory({}); });
    gitMenu->addSeparator();
    const auto ofFile = [&](const char *id, auto slot) {
        QAction *action = add(gitMenu, id, [this, slot] {
            if (CodeEditor *editor = currentEditor())
                slot(editor);
        });
        m_editorActions << action;
        return action;
    };
    ofFile("git.fileHistory", [this](const CodeEditor *editor) { showHistory(editor->path()); });
    ofFile("git.changes", [this](const CodeEditor *editor) { showChanges(editor->path()); });
    m_blameAction = add(gitMenu, "git.blame", [this] { updateBlame(); });
    m_blameAction->setCheckable(true);
    ofFile("git.nextChange", [](CodeEditor *editor) { editor->stepChange(1); });
    ofFile("git.previousChange", [](CodeEditor *editor) { editor->stepChange(-1); });
    ofFile("git.undoChange", [](CodeEditor *editor) { editor->undoChange(); });
    gitMenu->addSeparator();
    ofFile("git.web", [this](const CodeEditor *) { withWebAddress([](const QUrl &url) { ForgePage::openUrl(url); }); });
    ofFile("git.copyWeb", [this](const CodeEditor *) {
        withWebAddress([this](const QUrl &url) {
            QApplication::clipboard()->setText(url.toString(QUrl::FullyEncoded));
            statusBar()->showMessage(tr("The link was copied"), 5000);
        });
    });

    m_run->fillMenu(menuBar()->addMenu(tr("&Project")));

    QMenu *debug = menuBar()->addMenu(tr("&Debug"));
    debug->addAction(m_run->debugAction());
    m_editorActions << add(debug, "debug.test", [this] { runTestAtCursor(true); });
    m_programAction = add(debug, "debug.program", [this] { debugProgram(); });
    debug->addSeparator();
    const auto step = [&](const char *id, Icons::Shape shape, auto slot) {
        QAction *action = add(debug, id, slot);
        action->setIcon(Icons::get(shape));
        action->setIconVisibleInMenu(false);
        return action;
    };
    m_pauseAction = step("debug.pause", Icons::Pause, [this] { m_debugger->pause(); });
    m_stepActions << step("debug.over", Icons::StepOver, [this] { m_debugger->stepOver(); })
                  << step("debug.into", Icons::StepInto, [this] { m_debugger->stepInto(); })
                  << step("debug.out", Icons::StepOut, [this] { m_debugger->stepOut(); })
                  << add(debug, "debug.runToCursor", [this] {
                         if (const CodeEditor *editor = currentEditor(); editor && editor->isDebuggable())
                             m_debugger->runTo(editor->path(), editor->cursorPosition().y());
                     });
    debug->addSeparator();
    m_editorActions << add(debug, "debug.breakpoint", [this] {
        if (CodeEditor *editor = currentEditor())
            editor->toggleBreakpoint(editor->cursorPosition().y());
    });

    QMenu *view = menuBar()->addMenu(tr("&View"));
    add(view, "view.commands", [this] { quickOpen(QStringLiteral(">")); });
    view->addSeparator();
    const auto side = [&](const char *id, Icons::Shape shape, QWidget *panel, const QString &setting) {
        QAction *action = add(view, id, [this, panel, setting] { toggleSide(panel, setting); });
        action->setIcon(Icons::get(shape));
        action->setIconVisibleInMenu(false);
        action->setCheckable(true);
        Shortcuts::showInToolTip(action);
        return action;
    };
    m_leftAction = side("view.sidebar", Icons::LeftPanel, m_sidebar, QStringLiteral("leftPanel"));
    m_rightAction = side("view.rightPanel", Icons::RightPanel, m_side, QStringLiteral("rightPanel"));
    updateSides();
    add(view, "view.panel", [this] { togglePanel(); });
    m_chatAction = add(view, "view.chat", [this] {
        showSide(m_side);
        if (m_side->width() < 300)
            SidePanel::setWidthOf(m_side, 340);
        m_side->setCurrentWidget(m_chat);
        m_chat->activate();
    });
    updateServices();
    add(view, "view.terminal", [this] { toggleTerminal(); });
    add(view, "view.newTerminal", [this] {
        const bool first = !m_terminals->current();
        showPanel(m_terminals); // this opens the first one
        if (!first)
            m_terminals->open();
        m_terminals->activate();
    });
    m_markdownAction = add(view, "view.markdown",
                           [this] { toggleMarkdownPreview(); });
    m_markdownAction->setEnabled(false);
    m_hintsAction = add(view, "view.hints", [this] {
        Settings::setHints(m_hintsAction->isChecked());
        applySettingsToAll();
    });
    m_hintsAction->setCheckable(true);
    add(view, "view.split", [this] { moveToOtherSide(m_tabs->currentWidget()); });
    add(view, "view.otherSide", [this] {
        QTabWidget *other = m_groups[m_tabs == m_groups[0] ? 1 : 0];
        if (other->count())
            showPage(other->currentWidget());
    });
    view->addSeparator();
    add(view, "view.zoomIn", [this] { zoom(1); });
    add(view, "view.zoomOut", [this] { zoom(-1); });
    add(view, "view.zoomReset", [this] { zoom(0); });
    view->addSeparator();
    QMenu *panels = view->addMenu(tr("Side Panel"));
    connect(panels, &QMenu::aboutToShow, this, [this, panels] {
        panels->clear();
        m_side->fillMenu(panels);
        if (panels->isEmpty())
            panels->addAction(tr("Get Panels…"), this, [this] { PluginsDialog::manage(this); });
    });

    QMenu *help = menuBar()->addMenu(tr("&Help"));
    add(help, "help.notes", [this] { ReleaseNotes(ReleaseNotes::all(), tr("Release Notes"), this).exec(); });
    add(help, "help.about", [this] { AboutDialog(this).exec(); })->setMenuRole(QAction::AboutRole);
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

void MainWindow::zoom(int steps)
{
    Settings::zoom(steps);
    applySettingsToAll();
}

void MainWindow::applySettings()
{
    const Settings::Editor settings = Settings::editor();
    m_hintsAction->setChecked(settings.hints);
    for (CodeEditor *editor : editors()) {
        const bool hadHints = editor->settings().hints;
        editor->applySettings(settings);
        if (Intellisense *service = intellisense(editor); service && settings.hints && !hadHints)
            service->updateHints();
    }
    updateMarkdown(); // its buttons show their keys
    m_terminals->setTerminalFont(settings.font);
    m_chat->setTerminalFont(settings.font);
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

// The parts of Fide that are there only with their plugin.
void MainWindow::updateServices()
{
    const bool chat = Plugins::isInstalled(QStringLiteral("ai-agents"));
    if (!chat)
        m_chat->newConversation(); // ends the agent
    m_side->setTabVisible(m_side->indexOf(m_chat), chat);
    m_chatAction->setVisible(chat);
    m_chatAction->setEnabled(chat);
    m_git->updateService();
}

void MainWindow::reloadPlugins()
{
    updateServices();
    stopServers();
    for (CodeEditor *editor : editors()) {
        editor->reloadLanguage();
        setUpIntellisense(editor);
        showBreakpoints(editor);
        findTests(editor);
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

void MainWindow::updateUpdate()
{
    const QString version = Updates::available();
    m_update->setHidden(version.isEmpty());
    if (version.isEmpty())
        return;
    const auto link = [](const QString &address, const QString &text) { return QStringLiteral(" <a href=\"%1\">%2</a>").arg(address, text); };
    const Updates *updates = Updates::instance();
    const Updates::State state = updates->state();
    QString text = tr("Fide %1 is available. You have %2.").arg(version, QCoreApplication::applicationVersion());
    if (state == Updates::Downloading)
        text = updates->progress().isEmpty() ? tr("Downloading Fide %1…").arg(version) : tr("Downloading Fide %1, %2").arg(version, updates->progress());
    else if (state == Updates::Unpacking)
        text = tr("Unpacking Fide %1…").arg(version);
    else if (state == Updates::Ready)
        text = tr("Fide %1 is ready to be installed. Your projects open again afterwards.").arg(version);
    else if (!updates->error().isEmpty())
        text = tr("Fide %1 could not be installed.").arg(version) + u' ' + updates->error().toHtmlEscaped() + link(Updates::page(), tr("Download page"));
    m_updateText->setText(text + link(Updates::notesPage(version), tr("What is new")));
    m_updateButton->setText(!Updates::canInstall()          ? tr("Open Download Page")
                            : state == Updates::Ready       ? tr("Restart and Update")
                            : !updates->error().isEmpty()   ? tr("Try Again")
                                                            : tr("Update"));
    m_updateButton->setVisible(state == Updates::Idle || state == Updates::Ready);
    m_updateSkip->setText(state == Updates::Downloading ? tr("Cancel") : tr("Skip This Version"));
    m_updateSkip->setVisible(state == Updates::Idle || state == Updates::Downloading);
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
        if (groupOf(m_diff))
            removePage(m_diff);
        if (groupOf(m_history))
            removePage(m_history);
        m_back.clear();
        m_forward.clear();
    }

    stopServers();
    m_run->stopAll();
    m_terminals->closeAll();
    m_terminals->setFolder(project);
    if (m_panel->currentWidget() == m_terminals)
        m_panel->hide();
    m_console->clear();
    m_output->clear();
    m_closedTabs.clear();
    m_project = project;
    Settings::addRecentProject(project);
    const Settings::Workspace state = Settings::workspace(project);
    m_tree->setRoot(project, state.expandedFolders);
    m_debugger->restore(state.debug);
    m_debugPanel->setRoot(project);
    m_debugPanel->setWatches(QVariant(state.debug[u"watches"].toArray().toVariantList()).toStringList());
    m_debuggedProgram = state.debug[u"program"].toString();
    for (const QString &file : state.openFiles) {
        if (!QFileInfo(file).isFile())
            continue;
        CodeEditor *editor = openFile(file);
        if (editor && state.cursors.contains(file))
            editor->setCursorPosition(state.cursors[file]);
    }
    for (QWidget *page : pages())
        if (state.otherSide.contains(pagePath(page)))
            moveToOtherSide(page);
    for (QWidget *page : pages())
        if (!state.activeFile.isEmpty() && pagePath(page) == state.activeFile)
            showPage(page);
    updateActions();
    m_git->setRoot(project);
    m_search->setRoot(project);
    m_chat->setProject(project);
    const Project details = Project::detect(project);
    m_run->setProject(details);
    m_side->setProject(project);
    m_projectServers = details.servers;
    startServers();
    suggestPlugins();
    offerBackups();
    return true;
}

void MainWindow::refreshProject()
{
    if (m_project.isEmpty())
        return;
    m_tree->refresh();
    m_search->refresh();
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
    for (const QWidget *page : pages()) {
        const QString path = pagePath(page);
        if (path.isEmpty() || state.openFiles.contains(path))
            continue;
        state.openFiles << path;
        if (groupOf(page) == m_groups[1])
            state.otherSide << path;
    }
    for (const CodeEditor *editor : editors())
        state.cursors[editor->path()] = editor->cursorPosition();
    state.activeFile = pagePath(m_tabs->currentWidget());
    state.expandedFolders = m_tree->expandedFolders();
    state.debug = m_debugger->save();
    state.debug[u"watches"] = QJsonArray::fromStringList(m_debugPanel->watches());
    state.debug[u"program"] = m_debuggedProgram;
    Settings::saveWorkspace(m_project, state);
}

void MainWindow::closeEvent(QCloseEvent *event)
{
    if (!confirmUnsaved(editors())) {
        event->ignore();
        return;
    }
    saveWorkspace();
    for (const CodeEditor *editor : editors()) // the user chose to lose the changes, if there are any
        Backups::remove(editor->path());
    m_backupTimer.stop();
    stopServers();
    m_run->stopAll();
    m_terminals->closeAll();
    if (mainWindows().size() == 1)
        EmulatorPanel::stopStarted();
    if (m_showWelcomeOnClose && mainWindows().size() == 1)
        (new WelcomeWindow)->show();
    event->accept();
}

bool MainWindow::quit()
{
    const QList<MainWindow *> windows = mainWindows();
    for (MainWindow *window : windows) {
        window->m_showWelcomeOnClose = false;
        if (!window->close()) {
            window->m_showWelcomeOnClose = true;
            return false;
        }
    }
    QApplication::quit();
    return true;
}

void MainWindow::changeEvent(QEvent *event)
{
    QMainWindow::changeEvent(event);
    // Pick up files changed by other programs while Fide was in the background.
    if (event->type() == QEvent::ActivationChange && isActiveWindow() && !m_project.isEmpty()) {
        m_tree->refresh();
        m_search->refresh();
        m_git->refresh();
        m_checkFiles.start();
    }
}

// ---- Backups ----

void MainWindow::backUp()
{
    static constexpr char kRevision[] = "backupRevision"; // of the text in the backup
    for (CodeEditor *editor : editors()) {
        const int revision = editor->document()->revision();
        if (!editor->document()->isModified() || editor->property(kRevision) == revision)
            continue;
        Backups::save(editor->path(), editor->text(), editor->checksum());
        editor->setProperty(kRevision, revision);
    }
}

QList<Backups::Backup> MainWindow::leftBackups() const
{
    const QStringList open = Settings::workspace(m_project).openFiles; // may be outside of the project
    return Backups::leftBehind([&](const QString &path) { return isWithin(path, m_project) || open.contains(path); });
}

void MainWindow::offerBackups()
{
    QStringList names;
    for (const Backups::Backup &backup : leftBackups()) {
        // Nothing is lost if the file has the same text by now.
        TextFile file;
        QString error;
        if (TextFile::load(backup.path, &file, &error) && file.text == backup.text)
            Backups::discard(backup);
        else
            names << QDir(m_project).relativeFilePath(backup.path);
    }
    names.removeDuplicates();
    m_recoveryText->setText(tr("Fide ended without saving your changes to %1. It kept a copy of them.").arg(names.join(QStringLiteral(", "))));
    m_recovery->setHidden(names.isEmpty());
}

void MainWindow::restoreBackups()
{
    QStringList changed;
    for (const Backups::Backup &backup : leftBackups()) {
        if (!QFileInfo::exists(backup.path)) { // the editor needs a file
            QFile file(backup.path);
            if (!QDir().mkpath(QFileInfo(backup.path).path()) || !file.open(QIODevice::WriteOnly | QIODevice::NewOnly)) {
                showError(tr("Could not restore %1").arg(QFileInfo(backup.path).fileName()), file.errorString());
                continue;
            }
        }
        CodeEditor *editor = openFile(backup.path);
        if (!editor)
            continue; // the copy stays
        if (editor->checksum() != backup.checksum)
            changed << QFileInfo(backup.path).fileName();
        editor->replaceText(backup.text);
        if (editor->document()->isModified())
            Backups::save(editor->path(), backup.text, editor->checksum()); // before the old one goes
        Backups::discard(backup);
    }
    offerBackups();
    if (!changed.isEmpty())
        statusBar()->showMessage(tr("Changed on disk since then: %1. Undo shows that version.").arg(changed.join(QStringLiteral(", "))), 15000);
}

// ---- Files changed by other programs ----

void MainWindow::watchFiles()
{
    // A file that is replaced, as most programs do to save, is not watched any longer.
    QStringList wanted, extra = m_watcher->files();
    QSet<QString> open;
    for (const QWidget *page : pages())
        if (const QString path = pagePath(page); !path.isEmpty())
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
    for (QWidget *page : pages())
        if (auto *editor = qobject_cast<CodeEditor *>(page))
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
        showPage(existing);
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
    connect(editor, &QPlainTextEdit::modificationChanged, this, [this, editor](bool modified) {
        updateTab(editor);
        if (!modified)
            Backups::remove(editor->path());
    });
    connect(editor, &QPlainTextEdit::textChanged, this, [this, editor] {
        if (!m_backupTimer.isActive()) // also while the user keeps on typing
            m_backupTimer.start();
        m_outlineTimer.start();
        m_search->fileChanged(editor->path());
    });
    connect(editor, &QPlainTextEdit::cursorPositionChanged, this, [this, editor] {
        if (editor != currentEditor())
            return;
        updateActions();
        if (m_outlineEditor == editor)
            m_outline->follow(editor->cursorPosition().y());
    });
    connect(editor, &QPlainTextEdit::selectionChanged, this, [this, editor] {
        if (editor == currentEditor())
            m_chat->updateContext();
    });
    connect(editor, &CodeEditor::testRequested, this, [this, editor](const TestMark &test, bool debug) { m_run->runTest(test, editor->path(), debug); });
    connect(editor, &CodeEditor::compared, this, [this, editor] {
        findTests(editor);
        if (editor == currentEditor())
            updateConflicts();
    });
    connect(editor, &CodeEditor::commitRequested, this, [this, editor](const QString &commit) { showHistory(editor->path(), commit); });
    connect(editor, &CodeEditor::zoomRequested, this, &MainWindow::zoom);
    showBreakpoints(editor);
    connect(editor, &CodeEditor::breakpointsEdited, this, [this, editor] { m_debugger->setBreakpoints(editor->path(), editor->breakpoints()); });
    setUpIntellisense(editor);
    if (Intellisense *service = intellisense(editor)) {
        service->setClient(clientFor(editor));
        editor->setDiagnostics(m_diagnostics.value(path));
    }
    const int index = m_tabs->addTab(editor, QString());
    m_tabs->setTabToolTip(index, QDir::toNativeSeparators(path));
    updateTab(editor);
    m_tabs->setCurrentIndex(index);
    showPausedLine(false);
    watchFiles();
    return editor;
}

QList<ImageView *> MainWindow::images() const
{
    QList<ImageView *> out;
    for (QWidget *page : pages())
        if (auto *image = qobject_cast<ImageView *>(page))
            out << image;
    return out;
}

QString MainWindow::pagePath(const QWidget *page)
{
    if (const auto *editor = qobject_cast<const CodeEditor *>(page))
        return editor->path();
    if (const auto *image = qobject_cast<const ImageView *>(page))
        return image->path();
    return {};
}

void MainWindow::showImage(const QString &path)
{
    for (ImageView *image : images())
        if (image->path() == path)
            return showPage(image);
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
    removePage(image);
    image->deleteLater();
    watchFiles();
}

void MainWindow::setUpIntellisense(CodeEditor *editor)
{
    delete intellisense(editor);
    editor->setHints({});
    if (editor->language()->server.isEmpty())
        return;
    auto *service = new Intellisense(editor);
    connect(service, &Intellisense::opened, &m_outlineTimer, qOverload<>(&QTimer::start));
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
    if (QTabWidget *group = groupOf(editor))
        group->setTabText(group->indexOf(editor), name);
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
    if (editor->save(&error, !automatic)) {
        if (QFileInfo(editor->path()).fileName() == u".editorconfig")
            applySettingsToAll();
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
        m_search->fileChanged(editor->path());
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
    m_closedTabs << QPair(editor->path(), editor->cursorPosition());
    removeEditor(editor);
    return true;
}

void MainWindow::reopenTab()
{
    while (!m_closedTabs.isEmpty()) {
        const auto [path, position] = m_closedTabs.takeLast();
        if (!QFileInfo(path).isFile() || editorFor(path))
            continue;
        if (CodeEditor *editor = openFile(path)) {
            editor->setCursorPosition(position);
            editor->setFocus();
        }
        return;
    }
    statusBar()->showMessage(tr("There is no closed tab to reopen"), 4000);
}

bool MainWindow::closeTab(QWidget *page)
{
    if (auto *editor = qobject_cast<CodeEditor *>(page))
        return closeEditor(editor);
    if (auto *image = qobject_cast<ImageView *>(page)) {
        m_closedTabs << QPair(image->path(), QPoint());
        removeImage(image);
    } else if (page) {
        removePage(page);
    }
    return true;
}

// ---- Two sides ----

QList<QWidget *> MainWindow::pages() const
{
    QList<QWidget *> out;
    for (const QTabWidget *group : m_groups)
        for (int i = 0; i < group->count(); ++i)
            out << group->widget(i);
    return out;
}

QTabWidget *MainWindow::groupOf(const QWidget *page) const
{
    for (QTabWidget *group : m_groups)
        if (group->indexOf(page) >= 0)
            return group;
    return nullptr;
}

void MainWindow::pageChanged()
{
    updateActions();
    m_findBar->setEditor(currentEditor());
    updateMarkdown();
    suggestPlugins();
    updateNotice();
    updateOutline();
    updateConflicts();
    readCommitted();
    m_chat->updateContext();
}

void MainWindow::showPage(QWidget *page)
{
    QTabWidget *group = groupOf(page);
    if (!group)
        return;
    const bool other = group != m_tabs;
    m_tabs = group;
    group->setCurrentWidget(page);
    if (other)
        pageChanged();
    page->setFocus();
}

void MainWindow::removePage(QWidget *page)
{
    if (QTabWidget *group = groupOf(page))
        group->removeTab(group->indexOf(page));
    tidySides();
}

void MainWindow::tidySides()
{
    // The first side is never the empty one.
    QTabWidget *first = m_groups[0], *second = m_groups[1];
    if (!first->count() && second->count()) {
        QWidget *current = second->currentWidget();
        m_tabs = first;
        while (second->count())
            movePage(second->widget(0), first);
        first->setCurrentWidget(current);
    }
    second->setVisible(second->count());
    if (!m_tabs->count() && m_tabs != first) {
        m_tabs = first;
        pageChanged();
        if (first->currentWidget())
            first->currentWidget()->setFocus();
    }
}

void MainWindow::movePage(QWidget *page, QTabWidget *target)
{
    QTabWidget *from = groupOf(page);
    const int index = from->indexOf(page);
    const QString text = from->tabText(index), toolTip = from->tabToolTip(index);
    from->removeTab(index);
    target->setTabToolTip(target->addTab(page, text), toolTip);
}

void MainWindow::moveToOtherSide(QWidget *page)
{
    QTabWidget *from = groupOf(page);
    if (!from)
        return;
    QTabWidget *target = m_groups[from == m_groups[0] ? 1 : 0];
    if (from->count() == 1 && !target->count()) {
        statusBar()->showMessage(tr("Open another file first, to have two side by side"), 6000);
        return;
    }
    movePage(page, target);
    target->show();
    showPage(page);
    tidySides();
}

// ---- Going back ----

void MainWindow::rememberPlace()
{
    const CodeEditor *editor = currentEditor();
    if (!editor)
        return;
    const Place place(editor->path(), editor->cursorPosition());
    if (m_back.isEmpty() || m_back.last() != place)
        m_back << place;
    if (m_back.size() > 100)
        m_back.removeFirst();
    m_forward.clear();
}

void MainWindow::goThroughHistory(QList<Place> &from, QList<Place> &to)
{
    const Place here = currentEditor() ? Place(currentEditor()->path(), currentEditor()->cursorPosition()) : Place();
    while (!from.isEmpty()) {
        const Place place = from.takeLast();
        if (place == here || !QFileInfo(place.first).isFile())
            continue;
        if (!here.first.isEmpty())
            to << here;
        if (CodeEditor *editor = openFile(place.first)) {
            editor->setCursorPosition(place.second);
            editor->setFocus();
        }
        return;
    }
}

// ---- Outline ----

void MainWindow::fileSymbols(std::function<void(const QList<Symbol> &)> done)
{
    CodeEditor *editor = currentEditor();
    if (editor && editor->isMarkdown())
        done(markdownSymbols(editor->text()));
    else if (Intellisense *service = intellisense(editor))
        service->requestSymbols(std::move(done));
}

void MainWindow::updateOutline()
{
    if (m_side->isHidden() || m_side->currentWidget() != m_outline)
        return;
    const QPointer<CodeEditor> editor = currentEditor();
    if (editor != m_outlineEditor) {
        m_outline->setSymbols({}); // not those of another file while waiting
        m_outlineEditor = editor;
    }
    fileSymbols([this, editor](const QList<Symbol> &symbols) {
        if (!editor || editor != currentEditor())
            return;
        m_outline->setSymbols(symbols);
        m_outline->follow(editor->cursorPosition().y());
    });
}

void MainWindow::showChanges(const QString &path)
{
    m_diff->setPath(path);
    const QString title = tr("Changes: %1").arg(QFileInfo(path).fileName()).replace(u'&', QStringLiteral("&&"));
    if (!groupOf(m_diff))
        m_tabs->addTab(m_diff, title);
    QTabWidget *group = groupOf(m_diff);
    group->setTabText(group->indexOf(m_diff), title);
    group->setTabToolTip(group->indexOf(m_diff), QDir::toNativeSeparators(path) + u'\n' + tr("Double-click a line to open it"));
    showPage(m_diff);
    m_git->readChanges(path);
}

void MainWindow::showHistory(const QString &path, const QString &commit)
{
    const QString title = path.isEmpty() ? tr("History") : tr("History: %1").arg(QFileInfo(path).fileName()).replace(u'&', QStringLiteral("&&"));
    if (!groupOf(m_history))
        m_tabs->addTab(m_history, title);
    QTabWidget *group = groupOf(m_history);
    group->setTabText(group->indexOf(m_history), title);
    showPage(m_history);
    m_history->show(m_git->topLevel(), path, commit);
}

void MainWindow::setUpChat()
{
    m_chat->context = [this] {
        ChatPanel::Context out;
        const CodeEditor *editor = currentEditor();
        if (!editor || !ChatPanel::isInside(editor->path(), m_project))
            return out;
        out.path = editor->path();
        const QTextCursor cursor = editor->textCursor();
        out.firstLine = editor->pointAt(cursor.selectionStart()).y();
        out.lastLine = editor->pointAt(cursor.selectionEnd()).y();
        out.selection = cursor.selectedText().replace(QChar::ParagraphSeparator, u'\n');
        return out;
    };
    m_chat->readFile = [this](const QString &path) -> std::optional<QString> {
        if (const CodeEditor *editor = editorFor(path))
            return editor->text();
        QFile file(path);
        if (!file.open(QIODevice::ReadOnly))
            return {};
        return QString::fromUtf8(file.readAll());
    };
    m_chat->writeFile = [this](const QString &path, const QString &text) {
        // In an editor it can be undone.
        if (CodeEditor *editor = editorFor(path)) {
            editor->replaceText(text);
            return save(editor, true) ? QString() : tr("The file was changed by another program");
        }
        QDir().mkpath(QFileInfo(path).path());
        QSaveFile file(path);
        if (!file.open(QIODevice::WriteOnly) || file.write(text.toUtf8()) < 0 || !file.commit())
            return file.errorString();
        return QString();
    };
    connect(m_chat, &ChatPanel::fileRequested, this, [this](const QString &path, int line) {
        if (QFileInfo(path).isFile())
            openLocation(path, {0, line});
    });
    connect(m_chat, &ChatPanel::patchRequested, this, [this](const QString &title, const QString &patch) {
        showPatchTab(title);
        m_history->showText(m_project, patch);
    });
    connect(m_chat, &ChatPanel::terminalRequested, this, [this](const QString &command) {
        showPanel(m_terminals);
        m_terminals->open()->send(command.toUtf8() + '\r');
        m_terminals->activate();
    });
    connect(m_git, &GitPanel::pluginsRequested, this, [this] { PluginsDialog::manage(this); });
    connect(m_chat, &ChatPanel::message, this, [this](const QString &text) { statusBar()->showMessage(text, 8000); });
    connect(m_chat, &ChatPanel::saveRequested, this, &MainWindow::saveAll);
    connect(m_chat, &ChatPanel::filesChanged, this, &MainWindow::refreshProject);
}

void MainWindow::showPatchTab(const QString &title)
{
    const QString text = QString(title).replace(u'&', QStringLiteral("&&"));
    if (!groupOf(m_history))
        m_tabs->addTab(m_history, text);
    QTabWidget *group = groupOf(m_history);
    group->setTabText(group->indexOf(m_history), text);
    showPage(m_history);
}

void MainWindow::withWebAddress(std::function<void(const QUrl &)> done)
{
    const CodeEditor *editor = currentEditor();
    m_git->readWebAddress(editor->path(), editor->cursorPosition().y(), [this, done](const QUrl &url) {
        if (url.isEmpty())
            statusBar()->showMessage(tr("This project is on no website that Fide knows."), 8000);
        else
            done(url);
    });
}

void MainWindow::readCommitted()
{
    for (const QTabWidget *group : std::as_const(m_groups)) {
        const QPointer<CodeEditor> editor = qobject_cast<CodeEditor *>(group->currentWidget());
        if (!editor)
            continue;
        m_git->readCommitted(editor->path(), [this, editor](bool ok, const QString &text) {
            if (!editor)
                return;
            editor->setCommitted(ok, text);
            updateBlame();
        });
    }
}

void MainWindow::updateBlame()
{
    for (const QTabWidget *group : std::as_const(m_groups)) {
        const QPointer<CodeEditor> editor = qobject_cast<CodeEditor *>(group->currentWidget());
        if (!editor || editor->showsBlame() == m_blameAction->isChecked())
            continue;
        if (!m_blameAction->isChecked())
            editor->setBlame({});
        else
            m_git->readBlame(editor->path(), [this, editor](bool ok, const QByteArray &output) {
                if (editor && ok && m_blameAction->isChecked())
                    editor->setBlame(BlameLine::parse(output));
            });
    }
}

void MainWindow::updateConflicts()
{
    const CodeEditor *editor = currentEditor();
    const int count = editor ? int(editor->conflicts().size()) : 0;
    const bool unsolved = editor && m_git->isConflicted(editor->path());
    m_conflicts->setVisible(count || unsolved);
    m_conflictsText->setText(count ? tr("Conflicts to solve in this file: %1").arg(count) : tr("All conflicts in this file are solved."));
    for (QWidget *button : std::as_const(m_conflictButtons))
        button->setVisible(count);
    m_resolved->setVisible(!count && unsolved);
}

// ---- Debugging ----

void MainWindow::setUpDebugger()
{
    m_debugPanel = new DebugPanel(m_debugger, QList<QAction *>{m_run->debugAction(), m_pauseAction} + m_stepActions.first(3));
    m_debugPanel->setObjectName(QStringLiteral("debug"));
    m_panel->addTab(m_debugPanel, tr("Debug"));
    connect(m_run, &RunController::testRequested, this, [this] { runTestAtCursor(false); });
    connect(m_run, &RunController::testFinished, this, [this](const QString &path, const QString &id, bool passed) {
        if (CodeEditor *editor = editorFor(path))
            editor->setTestResult(id, passed);
    });
    connect(m_debugPanel, &DebugPanel::locationRequested, this, &MainWindow::openLocation);
    const auto update = [this] {
        m_pauseAction->setEnabled(m_debugger->state() == Debugger::Running);
        for (QAction *action : std::as_const(m_stepActions))
            action->setEnabled(m_debugger->state() == Debugger::Paused);
    };
    update();
    connect(m_debugger, &Debugger::stateChanged, this, [this, update] {
        update();
        if (m_debugger->state() == Debugger::Paused) {
            showPanel(m_debugPanel);
            QApplication::alert(this);
        } else {
            showPausedLine(false);
        }
    });
    connect(m_debugger, &Debugger::frameChanged, this, [this] { showPausedLine(true); });
    connect(m_debugger, &Debugger::breakpointsChanged, this, [this](const QString &path) {
        if (CodeEditor *editor = editorFor(path))
            showBreakpoints(editor);
    });
}

void MainWindow::findTests(CodeEditor *editor)
{
    const QJsonObject entry = m_project.isEmpty() ? QJsonObject() : TestFinder::entryFor(editor->path(), m_project);
    editor->setTests(entry.isEmpty() ? QList<TestMark>() : TestFinder::find(entry, editor->text()));
}

void MainWindow::runTestAtCursor(bool debug)
{
    CodeEditor *editor = currentEditor();
    if (!editor)
        return;
    findTests(editor);
    if (const TestMark *test = editor->testAtCursor())
        m_run->runTest(TestMark(*test), editor->path(), debug);
    else
        statusBar()->showMessage(tr("There is no test at the cursor that Fide knows how to run."), 6000);
}

void MainWindow::showBreakpoints(CodeEditor *editor)
{
    editor->setDebuggable(!Debugger::forLanguage(editor->language()->id).key.isEmpty());
    const QList<Breakpoint> breakpoints = m_debugger->breakpoints().value(editor->path());
    QSet<int> unverified;
    for (const Breakpoint &breakpoint : breakpoints)
        if (!m_debugger->isVerified(editor->path(), breakpoint.line))
            unverified << breakpoint.line;
    editor->setBreakpoints(breakpoints, unverified);
}

void MainWindow::showPausedLine(bool open)
{
    const bool paused = m_debugger->state() == Debugger::Paused;
    const StackFrame frame = paused ? m_debugger->frames().value(m_debugger->frame()) : StackFrame();
    if (open && !frame.path.isEmpty())
        if (CodeEditor *editor = openFile(frame.path)) // this calls it again
            editor->setCursorPosition(frame.position);
    for (CodeEditor *editor : editors()) {
        const bool here = !frame.path.isEmpty() && editor->path() == frame.path;
        editor->setPausedLine(here ? frame.position.y() : -1, m_debugger->frame() == 0);
        editor->showValue = nullptr;
        if (paused && editor->isDebuggable())
            editor->showValue = [this, editor = QPointer<CodeEditor>(editor)](const QString &expression, QPoint place) {
                m_debugger->evaluate(expression, QStringLiteral("hover"), [editor, expression, place](bool ok, const DebugVariable &value) {
                    if (ok && editor && editor->isVisible())
                        QToolTip::showText(place, QStringLiteral("<p style='white-space:pre-wrap'>%1 = %2</p>")
                                                      .arg(expression.toHtmlEscaped(), value.value.left(1000).toHtmlEscaped()), editor->viewport());
                });
            };
    }
}

void MainWindow::debugProgram()
{
    const QString path = QFileDialog::getOpenFileName(this, tr("Debug a Program"), m_debuggedProgram.isEmpty() ? m_project : m_debuggedProgram);
    if (path.isEmpty())
        return;
    m_debuggedProgram = path;
    m_run->debugProgram(path);
}

void MainWindow::removeEditor(CodeEditor *editor)
{
    // Close the document now: the same file may be opened again before the editor is deleted.
    if (Intellisense *service = intellisense(editor))
        service->setClient(nullptr);
    Backups::remove(editor->path());
    removePage(editor);
    editor->deleteLater();
    m_search->fileChanged(editor->path()); // what was not saved is gone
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
        if (!analyzing)
            m_outlineTimer.start(); // it may not have known the file before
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
    QJsonObject options;
    for (const ServerInfo &server : Languages::servers())
        if (server.key == key)
            options = server.data[u"options"].toObject();
    client->start(commands[candidate], m_project, options);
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
    rememberPlace();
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
        showPage(current);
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

void MainWindow::quickOpen(const QString &text)
{
    // The other open files first, so that Return goes back and forth between two.
    QStringList first;
    for (const QWidget *page : pages())
        if (const QString path = pagePath(page); page != m_tabs->currentWidget() && !path.isEmpty())
            first << path;
    m_quickOpen->open(m_project, first, text);
}

void MainWindow::collectCommands(QMenu *menu, const QString &group, QList<QAction *> *found, QStringList *groups)
{
    emit menu->aboutToShow(); // some are only filled then
    const QList<QAction *> actions = menu->actions();
    for (QAction *action : actions) {
        if (action->isSeparator() || !action->isVisible() || !action->isEnabled())
            continue;
        if (action->menu()) {
            collectCommands(action->menu(), action->text().remove(u'&'), found, groups);
        } else if (action->text() != Shortcuts::command(QStringLiteral("view.commands")).name) {
            *found << action;
            *groups << group;
        }
    }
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

void MainWindow::showSide(QWidget *side)
{
    if (SidePanel::widthOf(side) == 0) // also after it was dragged shut
        SidePanel::reveal(side, 200);
    updateSides();
}

void MainWindow::toggleSide(QWidget *side, const QString &setting)
{
    const bool show = SidePanel::widthOf(side) == 0;
    Settings::setPanelShown(setting, show);
    if (show)
        showSide(side);
    else
        side->hide();
    updateSides(); // the click already changed the button
}

void MainWindow::updateSides()
{
    if (!m_rightAction)
        return;
    // Before the window is shown nothing has a width yet.
    const auto shown = [this](const QWidget *side) { return isVisible() ? SidePanel::widthOf(side) > 0 : !side->isHidden(); };
    m_leftAction->setChecked(shown(m_sidebar));
    m_rightAction->setChecked(shown(m_side));
}

bool MainWindow::eventFilter(QObject *watched, QEvent *event)
{
    if ((watched == m_sidebar || watched == m_side) && (event->type() == QEvent::ShowToParent || event->type() == QEvent::HideToParent)) {
        // Once the splitter has made room.
        QMetaObject::invokeMethod(this, [this] {
            updateSides();
            updateOutline();
        }, Qt::QueuedConnection);
    }
    return QMainWindow::eventFilter(watched, event);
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
    m_search->refresh();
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
    const auto breakpoints = m_debugger->breakpoints();
    for (auto it = breakpoints.cbegin(); it != breakpoints.cend(); ++it) {
        if (!isWithin(it.key(), path))
            continue;
        m_debugger->setBreakpoints(it.key(), {});
        m_debugger->setBreakpoints(target + it.key().mid(path.size()), it.value());
    }
    for (CodeEditor *editor : std::as_const(affected)) {
        const QString newPath = target + editor->path().mid(path.size());
        const QPoint cursor = editor->cursorPosition();
        removePage(editor);
        editor->deleteLater();
        if (CodeEditor *reopened = openFile(newPath))
            reopened->setCursorPosition(cursor);
    }
    for (ImageView *image : images()) {
        if (!isWithin(image->path(), path))
            continue;
        image->setPath(target + image->path().mid(path.size()));
        QTabWidget *group = groupOf(image);
        const int index = group->indexOf(image);
        group->setTabText(index, QFileInfo(image->path()).fileName().replace(u'&', QStringLiteral("&&")));
        group->setTabToolTip(index, QDir::toNativeSeparators(image->path()));
    }
    watchFiles();
    updateActions();
    m_tree->refresh();
    m_search->refresh();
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
    const QStringList debugged = m_debugger->breakpoints().keys();
    for (const QString &file : debugged)
        if (isWithin(file, path))
            m_debugger->setBreakpoints(file, {});
    for (ImageView *image : images())
        if (isWithin(image->path(), path))
            removeImage(image);
    m_tree->refresh();
    m_search->refresh();
    m_git->refresh();
}
