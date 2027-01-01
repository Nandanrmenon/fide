#pragma once

#include "forge.h"

#include <QHash>
#include <QSet>
#include <QTimer>
#include <QWidget>

#include <functional>

class CommitList;
class QCheckBox;
class QLabel;
class QListWidget;
class QMenu;
class QPlainTextEdit;
class QPushButton;
class QStackedWidget;
class QTabBar;
class QToolButton;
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
    QString name; // only that of the branch; empty without one
    QString upstream; // the branch on a server; empty if there is none or it is gone
    int ahead = 0;
    int behind = 0;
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
    void commit(const QString &message, bool andPush = false);
    void focusMessage();
    void fetch();
    void pull();
    // A new branch is also created on the server. Asks for an address if there is no server.
    void push();
    void undoLastCommit();
    void createTag(const QString &name, const QString &commit = {});
    void deleteBranch(const QString &name);
    void addRemote(const QString &url);
    // Has git leave out files it does not know.
    void ignore(const QStringList &paths);
    // The same menu for every list of commits.
    void showCommitMenu(const QString &commit, QPoint position, bool otherBranches);
    const Forge &forge() const { return m_forge; }
    // After a plugin was installed or removed.
    void updateService();
    // To a server that the project is not on yet.
    void publishTo(const QString &address);
    // Where a file is on the website; empty if it is not there.
    void readWebAddress(const QString &path, int line, std::function<void(const QUrl &)> done);
    // Answers with changesRead. The diff is empty if the file has no changes.
    void readChanges(const QString &path);
    void switchTo(const GitBranch &branch);
    void createBranch(const QString &name, const QString &commit = {});
    // Asks first. Files that git does not know go to the trash.
    void discard(const QStringList &paths);
    // Puts changes aside: all, or only those of some files.
    void stash(const QString &message, const QStringList &paths = {});
    void askForStash(const QStringList &paths = {});
    // Brings them back, those of the newest stash if none is named. It is deleted then, unless it
    // is to be kept or there are conflicts.
    void unstash(const QString &commit = {}, bool keep = false);
    void deleteStash(const QString &commit);
    void revertCommit(const QString &commit);
    // Tells git that the conflicts in a file are solved.
    void markResolved(const QString &path);
    bool isConflicted(const QString &path) const { return m_conflicted.contains(path); }
    bool isRepository() const { return m_isRepository; }
    // The folder with the repository, which the project may be only a part of.
    QString topLevel() const { return m_topLevel; }

    using Callback = std::function<void(bool ok, const QByteArray &output)>;
    // Runs a git command that only reads.
    void git(const QStringList &arguments, Callback callback, bool mergeErrors = false, const QHash<QString, QString> &variables = {});
    // The text of a file in the last commit, and who wrote it. Not ok if it is not in there.
    void readCommitted(const QString &path, std::function<void(bool ok, const QString &text)> done);
    void readBlame(const QString &path, Callback done);

signals:
    void statusChanged(const QHash<QString, QChar> &byPath);
    void fileActivated(const QString &path);
    void changesRequested(const QString &path);
    void changesRead(const QString &path, const QString &diff);
    // Output of commands the user started, and what became of them.
    void output(const QString &text);
    void message(const QString &text);
    void failed();
    // Files may have changed on disk.
    void pulled();
    void historyRequested(const QString &path);
    void stashRequested(const QString &commit);
    void commitRequested(const QString &commit, const QString &subject);
    void patchRequested(const QString &title, const QString &patch);
    void terminalRequested(const QString &command);
    void pluginsRequested();
    // A command is about to work with the files on disk.
    void saveRequested();

protected:
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    enum Page { Changes, History, Service };

    QWidget *changesPage();
    void command(const QStringList &arguments, std::function<void()> onSuccess = {});
    // Any program, in the project.
    using Result = std::function<void(bool ok, const QByteArray &output, const QByteArray &errors)>;
    void execute(const QString &program, const QStringList &arguments, Result done);
    void start(const QString &program, const QStringList &arguments, std::function<void(bool ok, const QString &output)> done);
    // For commands that talk to a server. If git has no password for it, the account of Fide is used.
    void gitOnline(const QStringList &arguments, Callback callback);
    void checkOutRequest(const QString &number);
    void readStatus();
    void readRemotes();
    QWidget *stashBox();
    void readStashes();
    void updateStashes();
    void showStashMenu(QPoint position);
    // The number of a stash changes with each new one, so its commit says which one is meant.
    void withStash(const QString &commit, std::function<void(const QString &name)> use);
    QStringList pathsOf(const QList<QTreeWidgetItem *> &items) const;
    QList<QTreeWidgetItem *> chosenItems() const;
    void showStatus(const GitStatus &status, const QString &prefix);
    void setStaged(const QStringList &paths, bool staged);
    void stageAll(bool staged);
    void setAmend(bool on);
    void updateButtons();
    void showBranches();
    void showMenu(QPoint position);
    void ask(const QString &title, const QString &text, std::function<void(const QString &)> done);
    void showMore();
    void readOperation();
    bool isPushed() const { return !m_status.upstream.isEmpty() && m_status.ahead == 0; }
    QString remote() const;
    QStringList selectedPaths() const;
    QStringList allPaths() const;

    QString m_root;
    QTimer m_refresh;
    int m_request = 0;
    bool m_busy = false;
    bool m_filling = false;
    GitStatus m_status;
    QHash<QString, QString> m_remotes; // addresses by name
    Forge m_forge;
    QWidget *m_content;
    QWidget *m_noRepository;
    QToolButton *m_branch;
    QToolButton *m_pull;
    QToolButton *m_push;
    QToolButton *m_more;
    QTabBar *m_tabs;
    QStackedWidget *m_pages;
    QCheckBox *m_all;
    QToolButton *m_stash;
    QToolButton *m_discardAll;
    QLabel *m_clean; // instead of an empty list
    QWidget *m_stashBox; // when there are some
    QToolButton *m_stashTitle;
    QToolButton *m_unstash;
    QListWidget *m_stashes;
    QPlainTextEdit *m_message;
    QCheckBox *m_amend;
    QPushButton *m_commit;
    QPushButton *m_commitAndPush;
    CommitList *m_commits;
    ForgePage *m_service;
    QWidget *m_operationBar; // for a merge and the like, when there is one
    QLabel *m_operationText;
    QPushButton *m_continue;
    QPushButton *m_abort;
    QString m_operation; // merge, rebase, cherry-pick or revert
    QSet<QString> m_conflicted;
    bool m_isRepository = false;
    QString m_topLevel;
    QTreeWidget *m_changes;
};
