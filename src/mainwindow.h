#pragma once

#include "backups.h"
#include "lspclient.h"

#include <QMainWindow>
#include <QMap>
#include <QPointer>
#include <QTimer>

#include <functional>

class ChatPanel;
class CodeEditor;
class DebugPanel;
class Debugger;
class DiffView;
class FileTree;
class FindBar;
class GitPanel;
class HistoryView;
class ImageView;
class Intellisense;
class MarkdownBar;
class MarkdownPreview;
class Outline;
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
struct Symbol;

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
    bool eventFilter(QObject *watched, QEvent *event) override;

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
    // Of an editor or image, empty for others.
    static QString pagePath(const QWidget *page);

    // The tabs of both sides. m_tabs is the side the user is in.
    QList<QWidget *> pages() const;
    QTabWidget *groupOf(const QWidget *page) const;
    void pageChanged();
    void showPage(QWidget *page);
    void removePage(QWidget *page);
    void movePage(QWidget *page, QTabWidget *target);
    void tidySides();
    void moveToOtherSide(QWidget *page);

    // Where the user was before jumping elsewhere: a file and the cursor in it.
    using Place = QPair<QString, QPoint>;
    void rememberPlace();
    void goThroughHistory(QList<Place> &from, QList<Place> &to);

    void fileSymbols(std::function<void(const QList<Symbol> &)> done);
    void updateOutline();
    // The panels to the left and right of the editor.
    void showSide(QWidget *side);
    void toggleSide(QWidget *side, const QString &setting);
    void updateSides();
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
    // Keeps copies of unsaved text, and offers those that a crash left.
    void backUp();
    QList<Backups::Backup> leftBackups() const;
    void offerBackups();
    void restoreBackups();
    // Shows the buttons and the preview if the current file is Markdown.
    void updateMarkdown();
    void toggleMarkdownPreview();
    bool closeEditor(CodeEditor *editor);
    void removeEditor(CodeEditor *editor);
    // Returns false if the user kept it.
    bool closeTab(QWidget *page);
    void reopenTab();
    void zoom(int steps);
    void showChanges(const QString &path);
    // An empty path is for the whole project.
    void showHistory(const QString &path, const QString &commit = {});
    // The tab of the history, for something else with changes.
    void showPatchTab(const QString &title);
    void withWebAddress(std::function<void(const QUrl &)> done);
    // Marks what changed since the last commit in the files that can be seen.
    void readCommitted();
    void updateBlame();
    void updateConflicts();
    void setUpDebugger();
    void setUpChat();
    void updateServices();
    void findTests(CodeEditor *editor);
    void runTestAtCursor(bool debug);
    void updateUpdate();
    void showBreakpoints(CodeEditor *editor);
    // Shows where the program is paused, if it is.
    void showPausedLine(bool open);
    void debugProgram();
    static Intellisense *intellisense(const CodeEditor *editor);
    // Asks about unsaved changes; false means cancel.
    bool confirmUnsaved(const QList<CodeEditor *> &editors);
    void saveWorkspace() const;
    // Returns false if the user wants to keep a window.
    bool quit();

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
    void quickOpen(const QString &text = {});
    // What the menus offer now, with the menus as their groups.
    void collectCommands(QMenu *menu, const QString &group, QList<QAction *> *found, QStringList *groups);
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
    QFrame *m_update; // a new version of Fide
    QLabel *m_updateText;
    QPushButton *m_updateButton;
    QPushButton *m_updateSkip; // or cancel
    QFrame *m_recovery;
    QLabel *m_recoveryText;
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
    QAction *m_hintsAction = nullptr;
    QAction *m_leftAction = nullptr;
    QAction *m_rightAction = nullptr;
    QAction *m_toolBarSpace = nullptr; // keeps the last button at the right
    QList<QTabWidget *> m_groups;
    QTabWidget *m_sidebar;
    Outline *m_outline;
    ChatPanel *m_chat;
    QAction *m_chatAction;
    QPointer<CodeEditor> m_outlineEditor; // whose symbols it shows
    QTimer m_outlineTimer;
    GitPanel *m_git;
    HistoryView *m_history; // the same
    QFrame *m_conflicts;
    QLabel *m_conflictsText;
    QPushButton *m_resolved;
    QList<QWidget *> m_conflictButtons;
    QAction *m_blameAction = nullptr;
    DiffView *m_diff; // in a tab while it is used
    SearchPanel *m_search;
    FindBar *m_findBar;
    Debugger *m_debugger;
    DebugPanel *m_debugPanel = nullptr;
    QList<QAction *> m_stepActions; // while it is paused
    QAction *m_pauseAction = nullptr;
    QAction *m_programAction = nullptr;
    QString m_debuggedProgram;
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
    QList<QPair<QString, QPoint>> m_closedTabs; // path and cursor, the last one last
    QList<Place> m_back;
    QList<Place> m_forward;
    QTimer m_autoSave;
    QTimer m_backupTimer;
    QTimer m_problemsTimer;
    QHash<QString, LspClient *> m_clients; // by server key; null if none could be started
    QHash<QString, QString> m_serverStatuses;
    QMap<QString, QList<Diagnostic>> m_diagnostics; // by path
    bool m_showWelcomeOnClose = true;
};
