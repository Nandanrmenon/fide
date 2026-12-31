#pragma once

#include <QHash>
#include <QSet>
#include <QTimer>
#include <QWidget>

#include <functional>

class QLabel;
class QLineEdit;
class QPushButton;
class QTreeWidget;
class QTreeWidgetItem;

struct GitChange {
    QString path; // relative to the repository
    QString from; // the old path of a renamed file
    QChar staged;
    QChar unstaged;

    // One letter for the file tree: M, A, D, R, U (untracked) or C (conflict).
    QChar letter() const;
};

struct GitStatus {
    QString branch; // with ahead/behind information
    QList<GitChange> changes;

    // Parses `git status --porcelain=v1 -z -b`.
    static GitStatus parse(const QByteArray &output);
};

struct GitBranch {
    QString name; // with the name of the remote if it is only there
    bool remote = false;
    bool current = false;

    // The format parse() reads.
    static QStringList arguments();
    static QList<GitBranch> parse(const QByteArray &output);
};

class GitPanel : public QWidget
{
    Q_OBJECT

public:
    explicit GitPanel(QWidget *parent = nullptr);
    ~GitPanel() override;

    void setRoot(const QString &path);
    // Reads the state again shortly; calls close together are combined.
    void refresh() { m_refresh.start(); }
    void commit(const QString &message);
    void focusMessage();
    // Answers with changesRead. The diff is empty if the file has no changes.
    void readChanges(const QString &path);
    void switchTo(const GitBranch &branch);
    void createBranch(const QString &name);
    // Asks first. Files that git does not know go to the trash.
    void discard(const QStringList &paths);
    void stash(const QString &message);
    void askForStash();
    void revertCommit(const QString &commit);
    // Tells git that the conflicts in a file are solved.
    void markResolved(const QString &path);
    bool isConflicted(const QString &path) const { return m_conflicted.contains(path); }
    bool isRepository() const { return m_isRepository; }
    // The folder with the repository, which the project may be only a part of.
    QString topLevel() const { return m_topLevel; }

    using Callback = std::function<void(bool ok, const QByteArray &output)>;
    // Runs a git command that only reads.
    void git(const QStringList &arguments, Callback callback, bool mergeErrors = false);
    // The text of a file in the last commit, and who wrote it. Not ok if it is not in there.
    void readCommitted(const QString &path, std::function<void(bool ok, const QString &text)> done);
    void readBlame(const QString &path, Callback done);

signals:
    void statusChanged(const QHash<QString, QChar> &byPath);
    void fileActivated(const QString &path);
    void changesRequested(const QString &path);
    void changesRead(const QString &path, const QString &diff);
    // Output of commands the user started.
    void output(const QString &text);
    // Files may have changed on disk.
    void pulled();
    void historyRequested(const QString &path);
    void stashRequested(const QString &name);
    // A command is about to work with the files on disk.
    void saveRequested();

private:
    void command(const QStringList &arguments, std::function<void()> onSuccess = {});
    void readStatus();
    void showStatus(const GitStatus &status, const QString &prefix);
    void setStaged(const QStringList &paths, bool staged);
    void updateButtons();
    void showBranches();
    void showMenu(QPoint position);
    void askForBranch();
    void showMore();
    void readOperation();
    QStringList selectedPaths() const;

    QString m_root;
    QTimer m_refresh;
    int m_request = 0;
    bool m_busy = false;
    bool m_filling = false;
    QLabel *m_branch;
    QPushButton *m_branches;
    QLineEdit *m_message;
    QPushButton *m_commit;
    QPushButton *m_stageAll;
    QPushButton *m_pull;
    QPushButton *m_push;
    QPushButton *m_init;
    QPushButton *m_more;
    QPushButton *m_continue; // a merge and the like, when there is one
    QPushButton *m_abort;
    QString m_operation; // merge, rebase, cherry-pick or revert
    QSet<QString> m_conflicted;
    bool m_isRepository = false;
    QString m_topLevel;
    QTreeWidget *m_changes;
};
