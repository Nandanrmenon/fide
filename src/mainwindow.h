#pragma once

#include "lspclient.h"

#include <QMainWindow>
#include <QMap>
#include <QTimer>

class CodeEditor;
class DiffView;
class FileTree;
class FindBar;
class GitPanel;
class ImageView;
class Intellisense;
class MarkdownBar;
class MarkdownPreview;
class OutputView;
class QFileSystemWatcher;
class QFrame;
class QLabel;
class QMenu;
class QPushButton;
class QSplitter;
class QTabWidget;
class QToolButton;
class QTreeWidget;
class QuickOpen;
class RunController;
class SearchPanel;
class SidePanel;
class TerminalPanel;
struct NewProject;

class MainWindow : public QMainWindow
{
    Q_OBJECT

public:
    explicit MainWindow(QWidget *parent = nullptr);

    // Returns false if the user kept the current project because of unsaved changes.
    bool openProject(const QString &path);
    // Creates a project and opens it if that worked.
    void createProject(const NewProject &project);
    // Images are shown in a tab too, but only an editor is returned.
    CodeEditor *openFile(const QString &path);
    CodeEditor *currentEditor() const;
    QString project() const { return m_project; }

    static void applySettingsToAll();
    static void showPreferences(QWidget *parent);
    // Applies newly installed or removed plugins to all windows.
    static void pluginsChanged();
    // Turned off by tests that do not need them.
    static inline bool languageServersEnabled = true;

protected:
    void changeEvent(QEvent *event) override;
    void closeEvent(QCloseEvent *event) override;

private:
    void createMenus();
    void fillRecentMenu();
    void applySettings();
    void reloadPlugins();
    // Offers plugins for the project or the current file, if there are any.
    void suggestPlugins();
    void setUpIntellisense(CodeEditor *editor);
    void updateActions();
    void updateTab(CodeEditor *editor);

    QList<CodeEditor *> editors() const;
    CodeEditor *editorFor(const QString &path) const;
    QList<ImageView *> images() const;
    void showImage(const QString &path);
    void removeImage(ImageView *image);
    // Of the editor or image in a tab, empty for others.
    QString tabPath(int index) const;
    bool save(CodeEditor *editor, bool automatic = false);
    void saveAll();
    // Saves the current file for the user, formatted first if they want that.
    void saveCurrent();
    // Takes over what other programs did to the open files.
    void checkFiles();
    void watchFiles();
    // Before a file or folder is moved: Windows would refuse it.
    void unwatch(const QString &path);
    void reload(CodeEditor *editor);
    void updateNotice();
    // Shows the buttons and the preview if the current file is Markdown.
    void updateMarkdown();
    void toggleMarkdownPreview();
    bool closeEditor(CodeEditor *editor);
    void removeEditor(CodeEditor *editor);
    void closeTab(int index);
    void showChanges(const QString &path);
    static Intellisense *intellisense(const CodeEditor *editor);
    // Asks about unsaved changes; false means cancel.
    bool confirmUnsaved(const QList<CodeEditor *> &editors);
    void saveWorkspace() const;
    void quit();

    void newProject();
    void refreshProject();
    void editProjectCommands();

    // The server for a file, started on first use. May be null.
    LspClient *clientFor(const CodeEditor *editor);
    LspClient *startServer(const QString &key, int candidate = 0);
    // Starts those that work without an open file, and connects the open ones.
    void startServers();
    void restartServers();
    void stopServers();
    void setServerStatus(const QString &key, const QString &status);
    void updateServerStatus();
    void clearDiagnostics(const QString &server);
    void openLocation(const QString &path, QPoint position);
    bool applyWorkspaceEdit(const QJsonObject &edit);
    void renameEverywhere(const QJsonObject &edit);
    void showReferences(const QString &name, const QJsonArray &locations);
    void quickOpen();
    void showProblems();
    void togglePanel();
    void showPanel(QWidget *page);
    // Shows the terminal, or hides it if the user is in it.
    void toggleTerminal();

    void createItem(const QString &folder, bool isFolder);
    void renameItem(const QString &path);
    void deleteItem(const QString &path);
    void showError(const QString &title, const QString &text);

    QString m_project;
    QStringList m_projectServers;
    QFrame *m_suggestion;
    QLabel *m_suggestionText;
    QStringList m_suggested; // plugin ids
    QFrame *m_notice; // the current file was changed by another program
    QLabel *m_noticeText;
    QPushButton *m_noticeReload;
    QPushButton *m_noticeKeep;
    QFileSystemWatcher *m_watcher;
    QTimer m_checkFiles;
    FileTree *m_tree;
    QTabWidget *m_tabs;
    MarkdownBar *m_markdownBar;
    MarkdownPreview *m_markdownPreview;
    QAction *m_markdownAction = nullptr;
    QTabWidget *m_sidebar;
    GitPanel *m_git;
    DiffView *m_diff; // in a tab while it is used
    SearchPanel *m_search;
    FindBar *m_findBar;
    RunController *m_run;
    SidePanel *m_side;
    QList<QAction *> m_linkActions; // to pages of the running program
    OutputView *m_console;
    OutputView *m_output;
    TerminalPanel *m_terminals;
    QLabel *m_position;
    QLabel *m_serverStatus;
    QToolButton *m_problemsButton;
    QTreeWidget *m_problems;
    QTreeWidget *m_references;
    QuickOpen *m_quickOpen;
    QTabWidget *m_panel;
    QMenu *m_recentMenu = nullptr;
    QList<QAction *> m_editorActions;
    QList<QAction *> m_serverActions;
    QTimer m_autoSave;
    QTimer m_problemsTimer;
    QHash<QString, LspClient *> m_clients; // by server key; null if none could be started
    QHash<QString, QString> m_serverStatuses;
    QMap<QString, QList<Diagnostic>> m_diagnostics; // by path
    bool m_showWelcomeOnClose = true;
};
