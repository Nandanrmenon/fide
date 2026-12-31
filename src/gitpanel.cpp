#include "gitpanel.h"

#include "processrunner.h"
#include "tools.h"

#include <QDir>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QProcess>
#include <QPushButton>
#include <QSet>
#include <QTimer>
#include <QTreeWidget>
#include <QVBoxLayout>

QChar GitChange::letter() const
{
    if (staged == u'?')
        return u'U';
    if (staged == u'U' || unstaged == u'U' || (staged == unstaged && (staged == u'A' || staged == u'D')))
        return u'C';
    return staged != u' ' ? staged : unstaged;
}

GitStatus GitStatus::parse(const QByteArray &output)
{
    GitStatus status;
    const QList<QByteArray> parts = output.split('\0');
    for (qsizetype i = 0; i < parts.size(); ++i) {
        const QString part = QString::fromUtf8(parts[i]);
        if (part.startsWith(u"## ")) {
            status.branch = part.mid(3).replace(QStringLiteral("..."), QStringLiteral(" → "));
        } else if (part.size() > 3) {
            GitChange change{part.mid(3), {}, part[0], part[1]};
            if ((part[0] == u'R' || part[0] == u'C' || part[1] == u'R') && i + 1 < parts.size())
                change.from = QString::fromUtf8(parts[++i]);
            status.changes << change;
        }
    }
    return status;
}

QStringList GitBranch::arguments()
{
    return {QStringLiteral("for-each-ref"), QStringLiteral("--sort=-committerdate"),
            QStringLiteral("--format=%(HEAD)%(refname)"), QStringLiteral("refs/heads"), QStringLiteral("refs/remotes")};
}

QList<GitBranch> GitBranch::parse(const QByteArray &output)
{
    const QString heads = QStringLiteral("refs/heads/"), remotes = QStringLiteral("refs/remotes/");
    QList<GitBranch> local, remote;
    QSet<QString> names;
    const QStringList lines = QString::fromUtf8(output).split(u'\n', Qt::SkipEmptyParts);
    for (const QString &line : lines) {
        const QString ref = line.mid(1).trimmed(); // after a * for the current one
        if (ref.startsWith(heads)) {
            local << GitBranch{ref.mid(heads.size()), false, line[0] == u'*'};
            names << local.last().name;
        } else if (ref.startsWith(remotes) && !ref.endsWith(u"/HEAD")) {
            remote << GitBranch{ref.mid(remotes.size()), true, false};
        }
    }
    remote.removeIf([&](const GitBranch &branch) { return names.contains(branch.name.section(u'/', 1)); });
    return local + remote;
}

GitPanel::GitPanel(QWidget *parent)
    : QWidget(parent), m_branch(new QLabel), m_branches(new QPushButton(tr("Branches"))), m_message(new QLineEdit), m_commit(new QPushButton(tr("Commit"))),
      m_stageAll(new QPushButton(tr("Stage All"))), m_pull(new QPushButton(tr("Pull"))),
      m_push(new QPushButton(tr("Push"))), m_init(new QPushButton(tr("Create Git Repository"))), m_more(new QPushButton(tr("More"))), m_continue(new QPushButton), m_abort(new QPushButton),
      m_changes(new QTreeWidget)
{
    m_branch->setWordWrap(true);
    m_branch->setTextFormat(Qt::PlainText);
    m_message->setPlaceholderText(tr("Commit message"));
    m_changes->setHeaderHidden(true);
    m_changes->setRootIsDecorated(false);
    m_changes->setFrameShape(QFrame::NoFrame);
    m_changes->setSelectionMode(QAbstractItemView::ExtendedSelection);
    m_changes->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(m_changes, &QTreeWidget::customContextMenuRequested, this, &GitPanel::showMenu);
    connect(m_more, &QPushButton::clicked, this, &GitPanel::showMore);
    connect(m_continue, &QPushButton::clicked, this, [this] {
        // The message that git prepared is fine; an editor could not be shown here.
        emit saveRequested();
        command({QStringLiteral("-c"), QStringLiteral("core.editor=true"), m_operation, QStringLiteral("--continue")}, [this] { emit pulled(); });
    });
    connect(m_abort, &QPushButton::clicked, this, [this] {
        if (QMessageBox::question(this, m_abort->text(), tr("Go back to how everything was before the %1? What you did to solve its conflicts is lost.").arg(m_operation),
                                  QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel)
            == QMessageBox::Yes)
            command({m_operation, QStringLiteral("--abort")}, [this] { emit pulled(); });
    });
    connect(m_branches, &QPushButton::clicked, this, &GitPanel::showBranches);
    m_changes->setToolTip(tr("Checked files are staged and will be committed"));

    auto *first = new QHBoxLayout;
    first->addWidget(m_commit);
    first->addWidget(m_stageAll);
    auto *second = new QHBoxLayout;
    second->addWidget(m_pull);
    second->addWidget(m_push);
    second->addWidget(m_more);
    auto *operation = new QHBoxLayout;
    operation->addWidget(m_continue);
    operation->addWidget(m_abort);
    m_continue->hide();
    m_abort->hide();
    auto *top = new QVBoxLayout;
    top->setContentsMargins(8, 8, 8, 4);
    auto *branchRow = new QHBoxLayout;
    branchRow->addWidget(m_branch, 1);
    branchRow->addWidget(m_branches);
    top->addLayout(branchRow);
    top->addWidget(m_init);
    top->addLayout(operation);
    top->addWidget(m_message);
    top->addLayout(first);
    top->addLayout(second);
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->addLayout(top);
    layout->addWidget(m_changes, 1);

    m_refresh.setSingleShot(true);
    m_refresh.setInterval(200);
    connect(&m_refresh, &QTimer::timeout, this, &GitPanel::readStatus);
    connect(m_message, &QLineEdit::textChanged, this, &GitPanel::updateButtons);
    connect(m_message, &QLineEdit::returnPressed, m_commit, &QPushButton::click);
    connect(m_commit, &QPushButton::clicked, this, [this] { commit(m_message->text().trimmed()); });
    connect(m_stageAll, &QPushButton::clicked, this, [this] { setStaged({m_root}, true); });
    connect(m_pull, &QPushButton::clicked, this, [this] {
        command({QStringLiteral("pull")});
    });
    connect(m_push, &QPushButton::clicked, this, [this] { command({QStringLiteral("push")}); });
    connect(m_init, &QPushButton::clicked, this, [this] { command({QStringLiteral("init")}); });
    connect(m_changes, &QTreeWidget::itemChanged, this, [this](const QTreeWidgetItem *item) {
        if (!m_filling)
            setStaged(item->data(0, Qt::UserRole + 1).toStringList(), item->checkState(0) == Qt::Checked);
    });
    connect(m_changes, &QTreeWidget::itemActivated, this, [this](const QTreeWidgetItem *item) {
        emit changesRequested(item->data(0, Qt::UserRole).toString());
    });
    updateButtons();
}

GitPanel::~GitPanel()
{
    endProcesses(this);
}

void GitPanel::setRoot(const QString &path)
{
    m_root = path;
    m_message->clear();
    m_changes->clear();
    refresh();
}

void GitPanel::git(const QStringList &arguments, Callback callback, bool mergeErrors)
{
    const QString program = Tools::find(QStringLiteral("git"));
    if (program.isEmpty()) {
        QTimer::singleShot(0, this, [callback] { callback(false, "git was not found\n"); });
        return;
    }
    auto *process = new QProcess(this);
    process->setWorkingDirectory(m_root);
    process->setProcessEnvironment(Tools::environment());
    if (mergeErrors)
        process->setProcessChannelMode(QProcess::MergedChannels);
    connect(process, &QProcess::finished, this, [process, callback](int code, QProcess::ExitStatus status) {
        process->deleteLater();
        callback(status == QProcess::NormalExit && code == 0, process->readAllStandardOutput());
    });
    connect(process, &QProcess::errorOccurred, this, [process, callback](QProcess::ProcessError error) {
        if (error != QProcess::FailedToStart)
            return;
        process->deleteLater();
        callback(false, "git could not be started\n");
    });
    // fsmonitor is turned off because a repository's own settings could name a program to run.
    process->start(program,
                   QStringList{QStringLiteral("--no-optional-locks"), QStringLiteral("-c"),
                               QStringLiteral("core.fsmonitor=false")} + arguments);
    process->closeWriteChannel();
}

void GitPanel::command(const QStringList &arguments, std::function<void()> onSuccess)
{
    if (m_busy || m_root.isEmpty())
        return;
    m_busy = true;
    updateButtons();
    emit output(QStringLiteral("\n$ git %1\n").arg(arguments.join(u' ')));
    git(arguments, [this, onSuccess](bool ok, const QByteArray &text) {
        m_busy = false;
        emit output(QString::fromUtf8(text) + (ok ? tr("Done.\n") : tr("Git reported an error.\n")));
        if (ok && onSuccess)
            onSuccess();
        emit pulled(); // even a failed one may have changed files, such as a merge with conflicts
        updateButtons();
        refresh();
    }, true);
}

void GitPanel::commit(const QString &message)
{
    if (!message.isEmpty())
        command({QStringLiteral("commit"), QStringLiteral("-m"), message}, [this] { m_message->clear(); });
}

void GitPanel::focusMessage()
{
    m_message->setFocus();
}

void GitPanel::setStaged(const QStringList &paths, bool staged)
{
    QStringList arguments = staged ? QStringList{QStringLiteral("add"), QStringLiteral("-A")}
                                   : QStringList{QStringLiteral("reset"), QStringLiteral("-q")};
    arguments << QStringLiteral("--") << paths;
    git(arguments, [this](bool ok, const QByteArray &text) {
        if (!ok)
            emit output(QString::fromUtf8(text));
        refresh();
    }, true);
}

void GitPanel::readStatus()
{
    if (m_root.isEmpty())
        return;
    const int request = ++m_request;
    // The project may be a folder inside a larger repository.
    git({QStringLiteral("rev-parse"), QStringLiteral("--show-prefix")}, [this, request](bool ok, const QByteArray &output) {
        if (request != m_request)
            return;
        m_init->setVisible(!ok);
        m_isRepository = ok;
        for (QWidget *w : std::initializer_list<QWidget *>{m_branches, m_message, m_commit, m_stageAll, m_pull, m_push, m_more})
            w->setVisible(ok);
        if (!ok) {
            m_branch->setText(tr("This folder is not a Git repository."));
            m_changes->clear();
            m_conflicted.clear();
            m_continue->hide();
            m_abort->hide();
            emit statusChanged({});
            return;
        }
        const QString prefix = QString::fromUtf8(output).chopped(output.endsWith('\n') ? 1 : 0);
        m_topLevel = QDir::cleanPath(m_root + u'/' + QStringLiteral("../").repeated(prefix.count(u'/')));
        readOperation();
        git({QStringLiteral("status"), QStringLiteral("--porcelain=v1"), QStringLiteral("-z"), QStringLiteral("-b"),
             QStringLiteral("--untracked-files=all"), QStringLiteral("--"), QStringLiteral(".")},
            [this, request, prefix](bool ok, const QByteArray &output) {
                if (ok && request == m_request)
                    showStatus(GitStatus::parse(output), prefix);
            });
    });
}

void GitPanel::showStatus(const GitStatus &status, const QString &prefix)
{
    m_filling = true;
    m_changes->clear();
    m_conflicted.clear();
    m_branch->setText(status.branch);
    QHash<QString, QChar> letters;
    const QDir root(m_root);
    const auto absolute = [&](const QString &path) {
        return QDir::cleanPath(root.filePath(path.startsWith(prefix) ? path.mid(prefix.size()) : path));
    };
    for (const GitChange &change : status.changes) {
        const QString path = absolute(change.path);
        letters[path] = change.letter();
        if (change.letter() == u'C' && change.staged != u'C')
            m_conflicted << path;
        auto *item = new QTreeWidgetItem(
            {QStringLiteral("%1  %2").arg(change.letter()).arg(root.relativeFilePath(path))});
        const bool staged = change.staged != u' ' && change.staged != u'?';
        const bool conflict = change.letter() == u'C' && change.staged != u'C';
        item->setCheckState(0, !staged || conflict ? Qt::Unchecked
                                : change.unstaged == u' ' ? Qt::Checked : Qt::PartiallyChecked);
        QStringList paths = {path};
        if (!change.from.isEmpty())
            paths << absolute(change.from);
        item->setData(0, Qt::UserRole, path);
        item->setData(0, Qt::UserRole + 1, paths);
        item->setData(0, Qt::UserRole + 2, change.staged == u'?');
        item->setToolTip(0, change.from.isEmpty() ? change.path : change.from + QStringLiteral(" → ") + change.path);
        m_changes->addTopLevelItem(item);
    }
    m_filling = false;
    updateButtons();
    emit statusChanged(letters);
}

void GitPanel::updateButtons()
{
    bool staged = false;
    for (int i = 0; i < m_changes->topLevelItemCount(); ++i)
        staged = staged || m_changes->topLevelItem(i)->checkState(0) != Qt::Unchecked;
    m_commit->setEnabled(!m_busy && staged && !m_message->text().trimmed().isEmpty());
    m_stageAll->setEnabled(!m_busy && m_changes->topLevelItemCount() > 0);
    m_pull->setEnabled(!m_busy);
    m_push->setEnabled(!m_busy);
    m_branches->setEnabled(!m_busy);
    m_more->setEnabled(!m_busy);
    m_continue->setEnabled(!m_busy && m_conflicted.isEmpty());
    m_abort->setEnabled(!m_busy);
}

// ---- Changes of a file ----

void GitPanel::showMenu(QPoint position)
{
    const QTreeWidgetItem *item = m_changes->itemAt(position);
    if (!item)
        return;
    const QString path = item->data(0, Qt::UserRole).toString();
    QMenu menu;
    menu.addAction(tr("Show Changes"), this, [&] { emit changesRequested(path); });
    menu.addAction(tr("Open File"), this, [&] { emit fileActivated(path); })->setEnabled(QFileInfo(path).isFile());
    menu.addAction(tr("History"), this, [&] { emit historyRequested(path); })->setEnabled(!item->data(0, Qt::UserRole + 2).toBool());
    menu.addSeparator();
    if (m_conflicted.contains(path))
        menu.addAction(tr("Mark as Resolved"), this, [&] { markResolved(path); });
    menu.addAction(tr("Discard Changes…"), this, [this] { discard(selectedPaths()); })->setEnabled(!m_busy);
    menu.exec(m_changes->viewport()->mapToGlobal(position));
}

void GitPanel::readChanges(const QString &path)
{
    const QTreeWidgetItem *found = nullptr;
    for (int i = 0; i < m_changes->topLevelItemCount() && !found; ++i)
        if (m_changes->topLevelItem(i)->data(0, Qt::UserRole).toString() == path)
            found = m_changes->topLevelItem(i);
    if (!found) {
        emit changesRead(path, {});
        return;
    }
    // A repository's own settings could name programs for showing changes. Names are not patterns.
    const auto diff = [](const QStringList &more) {
        return QStringList{QStringLiteral("--literal-pathspecs"), QStringLiteral("diff"), QStringLiteral("--no-ext-diff"),
                           QStringLiteral("--no-textconv"), QStringLiteral("--no-color")} + more;
    };
    const auto show = [this, path](const QByteArray &output) { emit changesRead(path, QString::fromUtf8(output)); };
    // For files git does not know, and before the first commit. It reports a difference as a failure.
    const auto whole = [this, diff, path, show] {
        git(diff({QStringLiteral("--no-index"), QStringLiteral("--"), QStringLiteral("/dev/null"), path}),
            [show](bool, const QByteArray &output) { show(output); });
    };
    if (found->data(0, Qt::UserRole + 2).toBool()) {
        whole();
        return;
    }
    // Against the last commit, so staged or not makes no difference.
    git(diff({QStringLiteral("-M"), QStringLiteral("HEAD"), QStringLiteral("--")})
            + found->data(0, Qt::UserRole + 1).toStringList(),
        [show, whole](bool ok, const QByteArray &output) {
            if (ok)
                show(output);
            else
                whole();
        });
}

QStringList GitPanel::selectedPaths() const
{
    QStringList out;
    for (const QTreeWidgetItem *item : m_changes->selectedItems())
        out << item->data(0, Qt::UserRole).toString();
    return out;
}

void GitPanel::readCommitted(const QString &path, std::function<void(bool, const QString &)> done)
{
    const QString relative = QDir(m_root).relativeFilePath(path);
    if (!m_isRepository || relative.startsWith(u".."))
        return done(false, {});
    git({QStringLiteral("show"), QStringLiteral("--no-textconv"), QStringLiteral("HEAD:./") + relative}, [done](bool ok, const QByteArray &output) {
        constexpr qsizetype most = 4 * 1024 * 1024;
        if (!ok || output.size() > most || output.contains('\0'))
            return done(false, {});
        // As the editor has it.
        QString text = QString::fromUtf8(output);
        if (text.startsWith(QChar(QChar::ByteOrderMark)))
            text.remove(0, 1);
        done(true, text.replace(QStringLiteral("\r\n"), QStringLiteral("\n")));
    });
}

void GitPanel::readBlame(const QString &path, Callback done)
{
    git({QStringLiteral("blame"), QStringLiteral("--porcelain"), QStringLiteral("HEAD"), QStringLiteral("--"),
         QDir(m_root).relativeFilePath(path)}, std::move(done));
}

void GitPanel::discard(const QStringList &paths)
{
    if (paths.isEmpty() || m_busy)
        return;
    QStringList names;
    for (const QString &path : paths)
        names << QDir(m_root).relativeFilePath(path);
    if (names.size() > 12)
        names = names.first(12) << tr("and %1 more").arg(paths.size() - 12);
    if (QMessageBox::warning(this, tr("Discard Changes"),
                             tr("Go back to the last commit for these files? Your changes to them are lost.\n\n%1").arg(names.join(u'\n')),
                             QMessageBox::Discard | QMessageBox::Cancel, QMessageBox::Cancel)
        != QMessageBox::Discard)
        return;
    // Git would delete new files for good, so it only handles those of the last commit.
    QStringList known, added;
    for (int i = 0; i < m_changes->topLevelItemCount(); ++i) {
        const QTreeWidgetItem *item = m_changes->topLevelItem(i);
        const QString path = item->data(0, Qt::UserRole).toString();
        if (!paths.contains(path))
            continue;
        const QStringList both = item->data(0, Qt::UserRole + 1).toStringList();
        const bool isNew = item->data(0, Qt::UserRole + 2).toBool() || item->text(0).startsWith(u'A') || both.size() > 1;
        (isNew ? added : known) << path;
        if (both.size() > 1) // the old name of a renamed file comes back
            known << both[1];
    }
    for (const QString &path : std::as_const(added)) {
        QFile file(path);
        if (file.exists() && !file.moveToTrash())
            emit output(tr("%1 could not be moved to the trash.\n").arg(path));
    }
    const auto restore = [this, known] {
        if (!known.isEmpty())
            command(QStringList{QStringLiteral("--literal-pathspecs"), QStringLiteral("restore"), QStringLiteral("--source=HEAD"),
                                QStringLiteral("--staged"), QStringLiteral("--worktree"), QStringLiteral("--")} + known);
        else
            emit pulled();
        refresh();
    };
    if (added.isEmpty())
        return restore();
    git(QStringList{QStringLiteral("--literal-pathspecs"), QStringLiteral("rm"), QStringLiteral("--cached"), QStringLiteral("-q"),
                    QStringLiteral("--ignore-unmatch"), QStringLiteral("--")} + added,
        [restore](bool, const QByteArray &) { restore(); });
}

// ---- Stashes, merges and more ----

void GitPanel::stash(const QString &message)
{
    emit saveRequested();
    QStringList arguments = {QStringLiteral("stash"), QStringLiteral("push"), QStringLiteral("--include-untracked")};
    if (!message.trimmed().isEmpty())
        arguments << QStringLiteral("-m") << message.trimmed();
    command(arguments);
}

void GitPanel::askForStash()
{
    auto *dialog = new QInputDialog(this);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->setWindowModality(Qt::WindowModal);
    dialog->setWindowTitle(tr("Stash Changes"));
    dialog->setLabelText(tr("Puts all changes aside, so that the files are as in the last commit.\nA note about them, if you like:"));
    connect(dialog, &QInputDialog::textValueSelected, this, &GitPanel::stash);
    dialog->open();
}

void GitPanel::revertCommit(const QString &commit)
{
    emit saveRequested();
    command({QStringLiteral("revert"), QStringLiteral("--no-edit"), commit});
}

void GitPanel::markResolved(const QString &path)
{
    setStaged({path}, true);
}

void GitPanel::readOperation()
{
    static const QList<QPair<QString, QString>> files = {{QStringLiteral("rebase-merge"), QStringLiteral("rebase")},
                                                         {QStringLiteral("rebase-apply"), QStringLiteral("rebase")},
                                                         {QStringLiteral("MERGE_HEAD"), QStringLiteral("merge")},
                                                         {QStringLiteral("CHERRY_PICK_HEAD"), QStringLiteral("cherry-pick")},
                                                         {QStringLiteral("REVERT_HEAD"), QStringLiteral("revert")}};
    git({QStringLiteral("rev-parse"), QStringLiteral("--absolute-git-dir")}, [this](bool ok, const QByteArray &output) {
        const QString dir = QString::fromUtf8(output).trimmed();
        m_operation.clear();
        for (const auto &[file, name] : files)
            if (ok && m_operation.isEmpty() && QFileInfo::exists(dir + u'/' + file))
                m_operation = name;
        const QString shown = m_operation == u"merge" ? tr("Merge") : m_operation == u"rebase" ? tr("Rebase") : m_operation == u"revert" ? tr("Revert") : tr("Cherry-Pick");
        m_continue->setText(tr("Finish %1").arg(shown));
        m_abort->setText(tr("Cancel %1").arg(shown));
        m_continue->setToolTip(tr("Possible once all conflicts are solved"));
        m_continue->setVisible(!m_operation.isEmpty());
        m_abort->setVisible(!m_operation.isEmpty());
        updateButtons();
    });
}

void GitPanel::showMore()
{
    git({QStringLiteral("stash"), QStringLiteral("list"), QStringLiteral("--format=%gd%x1f%gs")}, [this](bool, const QByteArray &output) {
        auto *menu = new QMenu(this);
        menu->setAttribute(Qt::WA_DeleteOnClose);
        menu->setObjectName(QStringLiteral("gitMore"));
        menu->addAction(tr("History"), this, [this] { emit historyRequested({}); });
        menu->addAction(tr("Fetch"), this, [this] { command({QStringLiteral("fetch"), QStringLiteral("--all"), QStringLiteral("--prune")}); });
        menu->addAction(tr("Discard Selected Changes…"), this, [this] { discard(selectedPaths()); })->setEnabled(!selectedPaths().isEmpty());
        menu->addSeparator();
        menu->addAction(tr("Stash Changes…"), this, &GitPanel::askForStash)->setEnabled(m_changes->topLevelItemCount());
        const QStringList stashes = QString::fromUtf8(output).split(u'\n', Qt::SkipEmptyParts);
        for (const QString &line : stashes) {
            const QString name = line.section(QChar(0x1f), 0, 0), text = line.section(QChar(0x1f), 1);
            QMenu *one = menu->addMenu(QString(text).replace(u'&', QStringLiteral("&&")));
            one->addAction(tr("Bring Back"), this, [this, name] {
                emit saveRequested();
                command({QStringLiteral("stash"), QStringLiteral("pop"), name});
            });
            one->addAction(tr("Show"), this, [this, name] { emit stashRequested(name); });
            one->addAction(tr("Delete…"), this, [this, name, text] {
                if (QMessageBox::question(this, tr("Delete Stash"), tr("Delete these changes for good?\n\n%1").arg(text),
                                          QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel)
                    == QMessageBox::Yes)
                    command({QStringLiteral("stash"), QStringLiteral("drop"), name});
            });
        }
        menu->popup(m_more->mapToGlobal(QPoint(0, m_more->height())));
    });
}

// ---- Branches ----

void GitPanel::showBranches()
{
    git(GitBranch::arguments(), [this](bool, const QByteArray &output) {
        auto *menu = new QMenu(this);
        menu->setAttribute(Qt::WA_DeleteOnClose);
        menu->setObjectName(QStringLiteral("branches"));
        menu->addAction(tr("New Branch…"), this, &GitPanel::askForBranch);
        QMenu *merge = menu->addMenu(tr("Merge Into This One"));
        menu->addSeparator();
        bool remote = false;
        for (const GitBranch &branch : GitBranch::parse(output)) {
            if (!branch.current)
                merge->addAction(QString(branch.name).replace(u'&', QStringLiteral("&&")), this, [this, name = branch.name] {
                    emit saveRequested();
                    command({QStringLiteral("merge"), QStringLiteral("--no-edit"), name});
                });
            if (branch.remote && !remote)
                menu->addSeparator();
            remote = branch.remote;
            QAction *action = menu->addAction(QString(branch.name).replace(u'&', QStringLiteral("&&")), this,
                                              [this, branch] { switchTo(branch); });
            action->setCheckable(branch.current);
            action->setChecked(branch.current);
        }
        menu->popup(m_branches->mapToGlobal(QPoint(0, m_branches->height())));
    });
}

void GitPanel::switchTo(const GitBranch &branch)
{
    if (branch.current)
        return;
    QStringList arguments = {QStringLiteral("switch")};
    if (branch.remote)
        arguments << QStringLiteral("--track"); // creates a local branch of the same name
    command(arguments << branch.name, [this] { emit pulled(); });
}

void GitPanel::createBranch(const QString &name)
{
    const QString branch = name.simplified().replace(u' ', u'-');
    if (!branch.isEmpty())
        command({QStringLiteral("switch"), QStringLiteral("-c"), branch});
}

void GitPanel::askForBranch()
{
    auto *dialog = new QInputDialog(this);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->setWindowModality(Qt::WindowModal);
    dialog->setWindowTitle(tr("New Branch"));
    dialog->setLabelText(tr("Name of the new branch, which starts from here:"));
    connect(dialog, &QInputDialog::textValueSelected, this, &GitPanel::createBranch);
    dialog->open();
}
