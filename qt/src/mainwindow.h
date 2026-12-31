#pragma once

#include "lspclient.h"

#include <QMainWindow>
#include <QMap>
#include <QTimer>

class CodeEditor;
class FileTree;
class Intellisense;
class QLabel;
class QMenu;
class QSplitter;
class QTabWidget;
class QToolButton;
class QTreeWidget;

class MainWindow : public QMainWindow
{
    Q_OBJECT

public:
    explicit MainWindow(QWidget *parent = nullptr);

    // Returns false if the user kept the current project because of unsaved changes.
    bool openProject(const QString &path);
    CodeEditor *openFile(const QString &path);
    CodeEditor *currentEditor() const;
    QString project() const { return m_project; }

    static void applySettingsToAll();
    // Turned off by tests that do not need the Dart SDK.
    static inline bool languageServerEnabled = true;

protected:
    void changeEvent(QEvent *event) override;
    void closeEvent(QCloseEvent *event) override;

private:
    void createMenus();
    void fillRecentMenu();
    void applySettings();
    void updateActions();
    void updateTab(CodeEditor *editor);

    QList<CodeEditor *> editors() const;
    CodeEditor *editorFor(const QString &path) const;
    bool save(CodeEditor *editor, bool automatic = false);
    void saveAll();
    bool closeEditor(CodeEditor *editor);
    void removeEditor(CodeEditor *editor);
    static Intellisense *intellisense(const CodeEditor *editor);
    // Asks about unsaved changes; false means cancel.
    bool confirmUnsaved(const QList<CodeEditor *> &editors);
    void saveWorkspace() const;
    void quit();

    void startLanguageServer();
    void stopLanguageServer();
    void openLocation(const QString &path, QPoint position);
    bool applyWorkspaceEdit(const QJsonObject &edit);
    void showProblems();
    void togglePanel();

    void createItem(const QString &folder, bool isFolder);
    void renameItem(const QString &path);
    void deleteItem(const QString &path);
    void showError(const QString &title, const QString &text);

    QString m_project;
    FileTree *m_tree;
    QTabWidget *m_tabs;
    QLabel *m_position;
    QLabel *m_serverStatus;
    QToolButton *m_problemsButton;
    QTreeWidget *m_problems;
    QTabWidget *m_panel;
    QMenu *m_recentMenu = nullptr;
    QList<QAction *> m_editorActions;
    QList<QAction *> m_dartActions;
    QTimer m_autoSave;
    QTimer m_problemsTimer;
    QPointer<LspClient> m_client;
    QMap<QString, QList<Diagnostic>> m_diagnostics; // by path
    bool m_showWelcomeOnClose = true;
};
