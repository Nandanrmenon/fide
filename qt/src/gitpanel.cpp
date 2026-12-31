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
      m_push(new QPushButton(tr("Push"))), m_init(new QPushButton(tr("Create Git Repository"))),
      m_changes(new QTreeWidget)
{
    m_branch->setWordWrap(true);
    m_branch->setTextFormat(Qt::PlainText);
    m_message->setPlaceholderText(tr("Commit message"));
    m_changes->setHeaderHidden(true);
    m_changes->setRootIsDecorated(false);
    m_changes->setFrameShape(QFrame::NoFrame);
    m_changes->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(m_changes, &QTreeWidget::customContextMenuRequested, this, &GitPanel::showMenu);
    connect(m_branches, &QPushButton::clicked, this, &GitPanel::showBranches);
    m_changes->setToolTip(tr("Checked files are staged and will be committed"));

    auto *first = new QHBoxLayout;
    first->addWidget(m_commit);
    first->addWidget(m_stageAll);
    auto *second = new QHBoxLayout;
    second->addWidget(m_pull);
    second->addWidget(m_push);
    auto *top = new QVBoxLayout;
    top->setContentsMargins(8, 8, 8, 4);
    auto *branchRow = new QHBoxLayout;
    branchRow->addWidget(m_branch, 1);
    branchRow->addWidget(m_branches);
    top->addLayout(branchRow);
    top->addWidget(m_init);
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
        command({QStringLiteral("pull")}, [this] { emit pulled(); });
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
        updateButtons();
        refresh();
    }, true);
}

void GitPanel::commit(const QString &message)
{
    if (!message.isEmpty())
        command({QStringLiteral("commit"), QStringLiteral("-m"), message}, [this] { m_message->clear(); });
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
        for (QWidget *w : std::initializer_list<QWidget *>{m_branches, m_message, m_commit, m_stageAll, m_pull, m_push})
            w->setVisible(ok);
        if (!ok) {
            m_branch->setText(tr("This folder is not a Git repository."));
            m_changes->clear();
            emit statusChanged({});
            return;
        }
        const QString prefix = QString::fromUtf8(output).chopped(output.endsWith('\n') ? 1 : 0);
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
    m_branch->setText(status.branch);
    QHash<QString, QChar> letters;
    const QDir root(m_root);
    const auto absolute = [&](const QString &path) {
        return QDir::cleanPath(root.filePath(path.startsWith(prefix) ? path.mid(prefix.size()) : path));
    };
    for (const GitChange &change : status.changes) {
        const QString path = absolute(change.path);
        letters[path] = change.letter();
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

// ---- Branches ----

void GitPanel::showBranches()
{
    git(GitBranch::arguments(), [this](bool, const QByteArray &output) {
        auto *menu = new QMenu(this);
        menu->setAttribute(Qt::WA_DeleteOnClose);
        menu->setObjectName(QStringLiteral("branches"));
        menu->addAction(tr("New Branch…"), this, &GitPanel::askForBranch);
        menu->addSeparator();
        bool remote = false;
        for (const GitBranch &branch : GitBranch::parse(output)) {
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
