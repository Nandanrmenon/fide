#include "mainwindow.h"

#include "codeeditor.h"
#include "filetree.h"
#include "preferencesdialog.h"
#include "settings.h"
#include "welcomewindow.h"

#include <QApplication>
#include <QCloseEvent>
#include <QDir>
#include <QFileDialog>
#include <QInputDialog>
#include <QLabel>
#include <QMenuBar>
#include <QMessageBox>
#include <QSplitter>
#include <QStatusBar>
#include <QTabWidget>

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
    : QMainWindow(parent), m_tree(new FileTree), m_tabs(new QTabWidget), m_position(new QLabel)
{
    setAttribute(Qt::WA_DeleteOnClose);
    setWindowTitle(QStringLiteral("Fide"));
    resize(1400, 900);

    m_tabs->setTabsClosable(true);
    m_tabs->setMovable(true);
    m_tabs->setDocumentMode(true);
    connect(m_tabs, &QTabWidget::tabCloseRequested, this,
            [this](int index) { closeEditor(qobject_cast<CodeEditor *>(m_tabs->widget(index))); });
    connect(m_tabs, &QTabWidget::currentChanged, this, [this] {
        updateActions();
        if (CodeEditor *editor = currentEditor())
            editor->setFocus();
    });

    auto *splitter = new QSplitter;
    splitter->addWidget(m_tree);
    splitter->addWidget(m_tabs);
    splitter->setStretchFactor(1, 1);
    splitter->setSizes({280, 1120});
    splitter->setCollapsible(1, false);
    setCentralWidget(splitter);
    statusBar()->addPermanentWidget(m_position);

    connect(m_tree, &FileTree::fileActivated, this, &MainWindow::openFile);
    connect(m_tree, &FileTree::createRequested, this, &MainWindow::createItem);
    connect(m_tree, &FileTree::renameRequested, this, &MainWindow::renameItem);
    connect(m_tree, &FileTree::deleteRequested, this, &MainWindow::deleteItem);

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
    add(file, tr("Open Folder…"), key(Qt::Key_O), [this] {
        const QString path = QFileDialog::getExistingDirectory(this, tr("Open Flutter Project"));
        if (!path.isEmpty())
            openProject(path);
    });
    m_recentMenu = file->addMenu(tr("Recent Projects"));
    connect(m_recentMenu, &QMenu::aboutToShow, this, &MainWindow::fillRecentMenu);
    file->addSeparator();
    m_editorActions << add(file, tr("Save"), key(Qt::Key_S), [this] { save(currentEditor()); });
    m_editorActions << add(file, tr("Save All"), QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_S),
                           [this] { saveAll(); });
    m_editorActions << add(file, tr("Close Tab"), key(Qt::Key_W), [this] { closeEditor(currentEditor()); });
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
    add(edit, tr("Preferences…"), key(Qt::Key_Comma), [this] {
        PreferencesDialog dialog(this);
        connect(&dialog, &PreferencesDialog::changed, &MainWindow::applySettingsToAll);
        dialog.exec();
    })->setMenuRole(QAction::PreferencesRole);

    QMenu *view = menuBar()->addMenu(tr("&View"));
    add(view, tr("Toggle Sidebar"), key(Qt::Key_B), [this] { m_tree->setVisible(m_tree->isHidden()); });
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
    if (!Settings::autoSave())
        m_autoSave.stop();
    else if (!m_autoSave.isActive())
        m_autoSave.start();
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
            m_tabs->removeTab(m_tabs->indexOf(editor));
            editor->deleteLater();
        }
    }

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
    if (CodeEditor *active = editorFor(state.activeFile))
        m_tabs->setCurrentWidget(active);
    updateActions();
    return true;
}

void MainWindow::saveWorkspace() const
{
    if (m_project.isEmpty())
        return;
    Settings::Workspace state;
    for (const CodeEditor *editor : editors()) {
        state.openFiles << editor->path();
        state.cursors[editor->path()] = editor->cursorPosition();
    }
    if (const CodeEditor *editor = currentEditor())
        state.activeFile = editor->path();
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
    if (event->type() == QEvent::ActivationChange && isActiveWindow() && !m_project.isEmpty())
        m_tree->refresh();
}

// ---- Editors ----

QList<CodeEditor *> MainWindow::editors() const
{
    QList<CodeEditor *> out;
    for (int i = 0; i < m_tabs->count(); ++i)
        out << qobject_cast<CodeEditor *>(m_tabs->widget(i));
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
        showError(tr("Could not open %1").arg(QFileInfo(path).fileName()), error);
        return nullptr;
    }
    connect(editor, &QPlainTextEdit::modificationChanged, this, [this, editor] { updateTab(editor); });
    connect(editor, &QPlainTextEdit::cursorPositionChanged, this, [this, editor] {
        if (editor == currentEditor())
            updateActions();
    });
    const int index = m_tabs->addTab(editor, QString());
    m_tabs->setTabToolTip(index, QDir::toNativeSeparators(path));
    updateTab(editor);
    m_tabs->setCurrentIndex(index);
    return editor;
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
    QStringList title;
    if (editor)
        title << QFileInfo(editor->path()).fileName() + QStringLiteral("[*]");
    if (!m_project.isEmpty())
        title << QDir(m_project).dirName();
    title << QStringLiteral("Fide");
    setWindowTitle(title.join(QStringLiteral(" — ")));
    setWindowModified(editor && editor->document()->isModified());
    const QPoint position = editor ? editor->cursorPosition() : QPoint();
    m_position->setText(editor ? tr("Ln %1, Col %2").arg(position.y() + 1).arg(position.x() + 1) : QString());
}

bool MainWindow::save(CodeEditor *editor, bool automatic)
{
    if (!editor)
        return true;
    QString error;
    if (editor->save(&error))
        return true;
    const QString title = tr("Could not save %1").arg(QFileInfo(editor->path()).fileName());
    if (automatic) // a dialog every five seconds would be unusable
        statusBar()->showMessage(title + QStringLiteral(": ") + error, 10000);
    else
        showError(title, error);
    return false;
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
    m_tabs->removeTab(m_tabs->indexOf(editor));
    editor->deleteLater();
    return true;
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
    if (!QDir().rename(path, target)) {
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
    m_tree->refresh();
}

void MainWindow::deleteItem(const QString &path)
{
    const QString name = QFileInfo(path).fileName();
    if (QMessageBox::question(this, tr("Delete"), tr("Move \"%1\" to the trash?").arg(name),
                              QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel)
        != QMessageBox::Yes)
        return;
    QFile file(path);
    if (!file.moveToTrash()) {
        showError(tr("Delete"), tr("%1 could not be moved to the trash.").arg(name));
        return;
    }
    for (CodeEditor *editor : editors()) {
        if (isWithin(editor->path(), path)) {
            m_tabs->removeTab(m_tabs->indexOf(editor));
            editor->deleteLater();
        }
    }
    m_tree->refresh();
}
