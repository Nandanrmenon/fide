#pragma once

#include <QMainWindow>
#include <QTimer>

class CodeEditor;
class FileTree;
class QLabel;
class QMenu;
class QSplitter;
class QTabWidget;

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
    // Asks about unsaved changes; false means cancel.
    bool confirmUnsaved(const QList<CodeEditor *> &editors);
    void saveWorkspace() const;
    void quit();

    void createItem(const QString &folder, bool isFolder);
    void renameItem(const QString &path);
    void deleteItem(const QString &path);
    void showError(const QString &title, const QString &text);

    QString m_project;
    FileTree *m_tree;
    QTabWidget *m_tabs;
    QLabel *m_position;
    QMenu *m_recentMenu = nullptr;
    QList<QAction *> m_editorActions;
    QTimer m_autoSave;
    bool m_showWelcomeOnClose = true;
};
