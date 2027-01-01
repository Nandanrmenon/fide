#include "gitpanel.h"

#include "publishdialog.h"

#include "accounts.h"
#include "commitlist.h"
#include "icons.h"
#include "listrows.h"
#include "processrunner.h"
#include "tools.h"

#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QDir>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QLabel>
#include <QKeyEvent>
#include <QListWidget>
#include <QMenu>
#include <QMessageBox>
#include <QPainter>
#include <QPlainTextEdit>
#include <QProcess>
#include <QPushButton>
#include <QRegularExpression>
#include <QScrollBar>
#include <QSet>
#include <QStackedWidget>
#include <QStyledItemDelegate>
#include <QTabBar>
#include <QTimer>
#include <QToolButton>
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
            static const QRegularExpression counts(QStringLiteral(" \\[(.+)\\]$")), ahead(QStringLiteral("ahead (\\d+)")),
                behind(QStringLiteral("behind (\\d+)"));
            QString names = part.mid(3);
            const QString about = counts.match(names).captured(1);
            names.remove(counts);
            names.remove(QStringLiteral("No commits yet on "));
            if (!names.startsWith(u"HEAD (")) {
                status.name = names.section(QStringLiteral("..."), 0, 0);
                if (about != u"gone")
                    status.upstream = names.section(QStringLiteral("..."), 1);
            }
            status.ahead = ahead.match(about).captured(1).toInt();
            status.behind = behind.match(about).captured(1).toInt();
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

namespace {

enum Role { PathRole = Qt::UserRole, PathsRole, NewRole, LetterRole, FolderRole };

// A file with its check box, its folder in gray, and the letter for what happened at the end.
class ChangeDelegate : public QStyledItemDelegate
{
public:
    using QStyledItemDelegate::QStyledItemDelegate;

    QSize sizeHint(const QStyleOptionViewItem &option, const QModelIndex &) const override
    {
        return {100, option.fontMetrics.height() + 10};
    }

    void paint(QPainter *painter, const QStyleOptionViewItem &option, const QModelIndex &index) const override
    {
        QStyleOptionViewItem item(option);
        initStyleOption(&item, index);
        item.rect.setLeft(item.rect.left() + inset(item));
        const QStyle *style = item.widget->style();
        const QRect text = style->subElementRect(QStyle::SE_ItemViewItemText, &item, item.widget).adjusted(4, 0, -6, 0);
        item.text.clear();
        style->drawControl(QStyle::CE_ItemViewItem, &item, painter, item.widget);

        const QColor color = ListRows::textColor(item);
        const QChar letter = index.data(LetterRole).toChar();
        const QFontMetrics &metrics = item.fontMetrics;
        painter->save();
        painter->setFont(item.font);
        painter->setPen(ListRows::isStrong(item) ? color : letterColor(letter));
        painter->drawText(text, Qt::AlignRight | Qt::AlignVCenter, letter);
        const QRect names = text.adjusted(0, 0, -metrics.horizontalAdvance(u'M') - 10, 0);
        const QString name = metrics.elidedText(index.data().toString(), Qt::ElideMiddle, names.width());
        painter->setPen(color);
        painter->drawText(names, Qt::AlignLeft | Qt::AlignVCenter | Qt::TextSingleLine, name);
        const int used = metrics.horizontalAdvance(name) + 8;
        if (names.width() - used > 20) {
            QColor muted = color;
            muted.setAlphaF(0.6f);
            painter->setPen(muted);
            painter->drawText(names.adjusted(used, 0, 0, 0), Qt::AlignLeft | Qt::AlignVCenter | Qt::TextSingleLine,
                              metrics.elidedText(index.data(FolderRole).toString(), Qt::ElideLeft, names.width() - used));
        }
        painter->restore();
    }

protected:
    bool editorEvent(QEvent *event, QAbstractItemModel *model, const QStyleOptionViewItem &option, const QModelIndex &index) override
    {
        // The box is clicked where it is drawn.
        QStyleOptionViewItem item(option);
        initStyleOption(&item, index);
        QStyleOptionViewItem moved(option);
        moved.rect.setLeft(moved.rect.left() + inset(item));
        return QStyledItemDelegate::editorEvent(event, model, moved, index);
    }

private:
    // Styles put the box at different places; it belongs below the one that chooses all files.
    static int inset(const QStyleOptionViewItem &item)
    {
        const QRect box = item.widget->style()->subElementRect(QStyle::SE_ItemViewItemCheckIndicator, &item, item.widget);
        return qMax(0, 8 - (box.left() - item.rect.left()));
    }

    static QColor letterColor(QChar letter)
    {
        switch (letter.unicode()) {
        case u'A':
        case u'U': return QColor(0xff2ec27e);
        case u'D':
        case u'C': return QColor(0xffd94f4f);
        case u'R': return QColor(0xff3a8fdc);
        default: return QColor(0xffd9930d);
        }
    }
};

QString describe(QChar letter)
{
    switch (letter.unicode()) {
    case u'A': return GitPanel::tr("Added");
    case u'U': return GitPanel::tr("New, not known to Git yet");
    case u'D': return GitPanel::tr("Deleted");
    case u'C': return GitPanel::tr("Has conflicts");
    case u'R': return GitPanel::tr("Renamed");
    default: return GitPanel::tr("Changed");
    }
}

QToolButton *smallButton(Icons::Shape icon, const QString &toolTip)
{
    auto *button = new QToolButton;
    button->setIcon(Icons::get(icon));
    button->setIconSize({16, 16});
    button->setAutoRaise(true);
    button->setToolTip(toolTip);
    button->setMinimumSize(28, 28);
    return button;
}

} // namespace

GitPanel::GitPanel(QWidget *parent)
    : QWidget(parent), m_content(new QWidget), m_noRepository(new QWidget), m_branch(new SideButton(Icons::get(Icons::Branch), {})),
      m_pull(smallButton(Icons::Down, tr("Pull"))), m_push(smallButton(Icons::Up, tr("Push"))), m_more(smallButton(Icons::More, tr("More"))),
      m_tabs(new QTabBar), m_pages(new QStackedWidget), m_all(new QCheckBox), m_stash(smallButton(Icons::Layers, tr("Stash: put changes aside for later"))),
      m_discardAll(smallButton(Icons::Undo, tr("Discard all changes…"))),
      m_clean(new QLabel(tr("No changes since the last commit."))), m_stashBox(new QWidget), m_stashTitle(new SideButton({}, {})),
      m_unstash(new QToolButton), m_stashes(new QListWidget), m_message(new QPlainTextEdit), m_amend(new QCheckBox(tr("Change the last commit"))),
      m_commit(new QPushButton(tr("Commit"))), m_commitAndPush(new QPushButton(tr("Commit && Push"))), m_commits(new CommitList), m_service(new ForgePage),
      m_operationBar(new QWidget), m_operationText(new QLabel), m_continue(new QPushButton), m_abort(new QPushButton), m_changes(new QTreeWidget)
{
    m_branch->setObjectName(QStringLiteral("branch"));
    m_branch->setMinimumWidth(60);
    m_branch->setFixedHeight(28);
    for (QToolButton *button : {m_pull, m_push})
        button->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    m_pull->setObjectName(QStringLiteral("pull"));
    m_push->setObjectName(QStringLiteral("push"));
    m_more->setObjectName(QStringLiteral("more"));
    auto *top = new QHBoxLayout;
    top->setContentsMargins(6, 6, 6, 2);
    top->setSpacing(2);
    top->addWidget(m_branch, 1);
    top->addWidget(m_pull);
    top->addWidget(m_push);
    top->addWidget(m_more);

    m_tabs->setDocumentMode(true);
    m_tabs->setExpanding(false);
    m_tabs->setDrawBase(true);
    m_tabs->setElideMode(Qt::ElideNone);
    m_tabs->setUsesScrollButtons(false);
    m_tabs->addTab(tr("Changes"));
    m_tabs->addTab(tr("History"));
    m_tabs->addTab(QString());
    m_tabs->setTabVisible(Service, false);
    m_pages->addWidget(changesPage());
    m_pages->addWidget(m_commits);
    m_pages->addWidget(m_service);
    connect(m_tabs, &QTabBar::currentChanged, m_pages, &QStackedWidget::setCurrentIndex);

    auto *operation = new QVBoxLayout(m_operationBar);
    operation->setContentsMargins(8, 4, 8, 8);
    m_operationText->setWordWrap(true);
    operation->addWidget(m_operationText);
    auto *operationButtons = new QHBoxLayout;
    operationButtons->addWidget(m_continue);
    operationButtons->addWidget(m_abort);
    operation->addLayout(operationButtons);
    m_operationBar->hide();

    auto *content = new QVBoxLayout(m_content);
    content->setContentsMargins(0, 0, 0, 0);
    content->setSpacing(0);
    content->addLayout(top);
    content->addWidget(m_operationBar);
    content->addWidget(m_tabs);
    content->addWidget(m_pages, 1);

    auto *none = new QVBoxLayout(m_noRepository);
    none->setContentsMargins(20, 20, 20, 20);
    auto *noneText = new QLabel(tr("This folder is not a Git repository."));
    noneText->setWordWrap(true);
    noneText->setAlignment(Qt::AlignCenter);
    auto *create = new QPushButton(tr("Create Git Repository"));
    none->addStretch();
    none->addWidget(noneText);
    none->addWidget(create, 0, Qt::AlignCenter);
    none->addStretch();
    connect(create, &QPushButton::clicked, this, [this] { command({QStringLiteral("init")}); });
    m_noRepository->hide();
    m_content->hide();

    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->addWidget(m_content);
    layout->addWidget(m_noRepository);

    m_refresh.setSingleShot(true);
    m_refresh.setInterval(200);
    connect(&m_refresh, &QTimer::timeout, this, &GitPanel::readStatus);
    connect(m_branch, &QToolButton::clicked, this, &GitPanel::showBranches);
    connect(m_pull, &QToolButton::clicked, this, &GitPanel::pull);
    connect(m_push, &QToolButton::clicked, this, &GitPanel::push);
    connect(m_more, &QToolButton::clicked, this, &GitPanel::showMore);
    connect(m_continue, &QPushButton::clicked, this, [this] {
        // The message that git prepared is fine; an editor could not be shown here.
        emit saveRequested();
        command({QStringLiteral("-c"), QStringLiteral("core.editor=true"), m_operation, QStringLiteral("--continue")});
    });
    connect(m_abort, &QPushButton::clicked, this, [this] {
        if (QMessageBox::question(this, m_abort->text(), tr("Go back to how everything was before the %1? What you did to solve its conflicts is lost.").arg(m_operation),
                                  QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel)
            == QMessageBox::Yes)
            command({m_operation, QStringLiteral("--abort")});
    });

    m_commits->git = [this](const QStringList &arguments, CommitList::Answer answer) { git(arguments, std::move(answer)); };
    connect(m_commits, &CommitList::commitChosen, this, &GitPanel::commitRequested);
    connect(m_commits, &CommitList::menuRequested, this,
            [this](const QString &commit, QPoint at) { showCommitMenu(commit, at, m_commits->showsAll()); });
    m_service->run = [this](const QString &program, const QStringList &arguments, ForgePage::Answer answer) { execute(program, arguments, std::move(answer)); };
    connect(m_service, &ForgePage::patchRead, this, &GitPanel::patchRequested);
    connect(m_service, &ForgePage::signInRequested, this, &GitPanel::terminalRequested);
    connect(m_service, &ForgePage::noteRead, this, &GitPanel::message);
    connect(m_service, &ForgePage::requestCheckOutRequested, this, &GitPanel::checkOutRequest);
    connect(m_service, &ForgePage::checkOutRequested, this, [this](const QStringList &arguments) {
        emit saveRequested();
        start(m_forge.program(), arguments, {});
    });
    updateButtons();
}

QWidget *GitPanel::changesPage()
{
    auto *page = new QWidget;
    m_all->setObjectName(QStringLiteral("stageAll"));
    m_all->setTristate(true);
    m_all->setToolTip(tr("Choose all files for the commit, or none"));
    m_changes->setObjectName(QStringLiteral("changes"));
    m_changes->setItemDelegate(new ChangeDelegate(m_changes));
    m_changes->setHeaderHidden(true);
    m_changes->setRootIsDecorated(false);
    m_changes->setIndentation(0);
    m_changes->setUniformRowHeights(true);
    m_changes->setFrameShape(QFrame::NoFrame);
    m_changes->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_changes->setSelectionMode(QAbstractItemView::ExtendedSelection);
    m_changes->setContextMenuPolicy(Qt::CustomContextMenu);
    m_clean->setWordWrap(true);
    m_clean->setAlignment(Qt::AlignCenter);
    m_clean->setForegroundRole(QPalette::PlaceholderText);
    m_message->setObjectName(QStringLiteral("message"));
    m_message->setPlaceholderText(tr("What did you change?"));
    m_message->setToolTip(tr("%1 commits").arg(QKeySequence(Qt::CTRL | Qt::Key_Return).toString(QKeySequence::NativeText)));
    m_message->setTabChangesFocus(true);
    m_message->setFixedHeight(4 * m_message->fontMetrics().lineSpacing() + 12);
    m_message->installEventFilter(this);
    m_amend->setObjectName(QStringLiteral("amend"));
    m_amend->setToolTip(tr("Adds the chosen files to the last commit, and replaces its message"));
    m_commit->setObjectName(QStringLiteral("commit"));
    m_commitAndPush->setObjectName(QStringLiteral("commitAndPush"));

    auto *head = new QHBoxLayout;
    head->setContentsMargins(8, 4, 6, 4);
    head->addWidget(m_all, 1);
    head->addWidget(m_stash);
    head->addWidget(m_discardAll);
    auto *box = new QVBoxLayout;
    box->setContentsMargins(8, 8, 8, 8);
    box->addWidget(m_message);
    box->addWidget(m_amend);
    auto *buttons = new QHBoxLayout;
    buttons->addWidget(m_commit, 1);
    buttons->addWidget(m_commitAndPush, 1);
    box->addLayout(buttons);
    auto *layout = new QVBoxLayout(page);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    layout->addLayout(head);
    layout->addWidget(m_changes, 1);
    layout->addWidget(m_clean, 1);
    layout->addWidget(stashBox());
    layout->addLayout(box);

    connect(m_changes, &QTreeWidget::customContextMenuRequested, this, &GitPanel::showMenu);
    connect(m_all, &QCheckBox::clicked, this, [this] {
        // What a click means depends on the files, not on the order of the three states.
        bool every = true;
        for (int i = 0; i < m_changes->topLevelItemCount(); ++i)
            every = every && (m_changes->topLevelItem(i)->checkState(0) == Qt::Checked || m_changes->topLevelItem(i)->data(0, LetterRole).toChar() == u'C');
        stageAll(!every);
    });
    m_stash->setObjectName(QStringLiteral("stash"));
    connect(m_stash, &QToolButton::clicked, this, [this] {
        // Only a part is chosen: it is not clear which changes are meant.
        const QList<QTreeWidgetItem *> chosen = chosenItems();
        if (chosen.isEmpty() || chosen.size() == m_changes->topLevelItemCount())
            return askForStash();
        QMenu menu;
        menu.addAction(tr("Stash All Changes…"), this, [this] { askForStash(); });
        menu.addAction(tr("Stash %1 Chosen Files…").arg(chosen.size()), this, [this] { askForStash(pathsOf(chosenItems())); });
        menu.exec(m_stash->mapToGlobal(QPoint(0, m_stash->height())));
    });
    connect(m_discardAll, &QToolButton::clicked, this, [this] { discard(allPaths()); });
    connect(m_message, &QPlainTextEdit::textChanged, this, &GitPanel::updateButtons);
    connect(m_amend, &QCheckBox::toggled, this, &GitPanel::setAmend);
    connect(m_commit, &QPushButton::clicked, this, [this] { commit(m_message->toPlainText().trimmed()); });
    connect(m_commitAndPush, &QPushButton::clicked, this, [this] { commit(m_message->toPlainText().trimmed(), true); });
    connect(m_changes, &QTreeWidget::itemChanged, this, [this](const QTreeWidgetItem *item) {
        if (m_filling)
            return;
        // A box of several selected files is for all of them.
        QStringList paths = item->data(0, PathsRole).toStringList();
        if (item->isSelected())
            for (const QTreeWidgetItem *other : m_changes->selectedItems())
                if (other != item)
                    paths << other->data(0, PathsRole).toStringList();
        setStaged(paths, item->checkState(0) == Qt::Checked);
    });
    connect(m_changes, &QTreeWidget::itemActivated, this, [this](const QTreeWidgetItem *item) {
        emit changesRequested(item->data(0, PathRole).toString());
    });
    return page;
}

bool GitPanel::eventFilter(QObject *watched, QEvent *event)
{
    if (watched == m_message && event->type() == QEvent::KeyPress) {
        const auto *key = static_cast<QKeyEvent *>(event);
        if ((key->key() == Qt::Key_Return || key->key() == Qt::Key_Enter) && key->modifiers() & Qt::ControlModifier) {
            m_commit->click();
            return true;
        }
    }
    return QWidget::eventFilter(watched, event);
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
    m_commits->clear();
    m_stashes->clear();
    m_stashBox->hide();
    m_remotes.clear();
    m_forge = {};
    m_service->setForge({});
    m_tabs->setCurrentIndex(Changes);
    m_tabs->setTabVisible(Service, false);
    m_amend->setChecked(false);
    refresh();
}

void GitPanel::git(const QStringList &arguments, Callback callback, bool mergeErrors, const QHash<QString, QString> &variables)
{
    const QString program = Tools::find(QStringLiteral("git"));
    if (program.isEmpty()) {
        QTimer::singleShot(0, this, [callback] { callback(false, "git was not found\n"); });
        return;
    }
    auto *process = new QProcess(this);
    process->setWorkingDirectory(m_root);
    QProcessEnvironment environment = Tools::environment();
    for (auto it = variables.begin(); it != variables.end(); ++it)
        environment.insert(it.key(), it.value());
    process->setProcessEnvironment(environment);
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

void GitPanel::execute(const QString &program, const QStringList &arguments, Result done)
{
    const QString found = Tools::find(program);
    if (found.isEmpty()) {
        QTimer::singleShot(0, this, [done, program] { done(false, {}, program.toUtf8() + " was not found\n"); });
        return;
    }
    auto *process = new QProcess(this);
    process->setWorkingDirectory(m_root);
    // Nobody could answer questions here.
    QProcessEnvironment environment = Tools::environment();
    environment.insert(QStringLiteral("GIT_TERMINAL_PROMPT"), QStringLiteral("0"));
    environment.insert(QStringLiteral("GH_PROMPT_DISABLED"), QStringLiteral("1"));
    environment.insert(QStringLiteral("NO_PROMPT"), QStringLiteral("1"));
    environment.insert(QStringLiteral("NO_COLOR"), QStringLiteral("1"));
    process->setProcessEnvironment(environment);
    connect(process, &QProcess::finished, this, [process, done](int code, QProcess::ExitStatus status) {
        process->deleteLater();
        done(status == QProcess::NormalExit && code == 0, process->readAllStandardOutput(), process->readAllStandardError());
    });
    connect(process, &QProcess::errorOccurred, this, [process, done, program](QProcess::ProcessError error) {
        if (error != QProcess::FailedToStart)
            return;
        process->deleteLater();
        done(false, {}, program.toUtf8() + " could not be started\n");
    });
    process->start(found, arguments);
    process->closeWriteChannel();
}

void GitPanel::start(const QString &program, const QStringList &arguments, std::function<void(bool, const QString &)> done)
{
    if (m_busy || m_root.isEmpty())
        return;
    m_busy = true;
    updateButtons();
    const QString line = program + u' ' + arguments.join(u' ');
    emit output(QStringLiteral("\n$ %1\n").arg(line));
    emit message(tr("%1…").arg(line.section(u'\n', 0, 0).left(80)));
    const auto finished = [this, done](bool ok, const QString &text) {
        m_busy = false;
        emit output(text + (ok ? tr("Done.\n") : tr("There was an error.\n")));
        emit message(ok ? tr("Done") : tr("That did not work"));
        if (done)
            done(ok, text);
        else if (!ok)
            emit failed();
        emit pulled(); // even a failed one may have changed files, such as a merge with conflicts
        updateButtons();
        refresh();
    };
    static const QStringList online = {QStringLiteral("fetch"), QStringLiteral("pull"), QStringLiteral("push")};
    if (program == u"git" && online.contains(arguments.value(0)))
        gitOnline(arguments, [finished](bool ok, const QByteArray &text) { finished(ok, QString::fromUtf8(text)); });
    else if (program == u"git")
        git(arguments, [finished](bool ok, const QByteArray &text) { finished(ok, QString::fromUtf8(text)); }, true);
    else
        execute(program, arguments, [finished](bool ok, const QByteArray &text, const QByteArray &errors) { finished(ok, QString::fromUtf8(text + errors)); });
}

void GitPanel::gitOnline(const QStringList &arguments, Callback callback)
{
    const QString url = m_remotes.value(remote());
    const Forge server = Forge::parse(url);
    if (!url.startsWith(u"https://") || !server.canSignIn() || !server.isInstalled())
        return git(arguments, std::move(callback), true);
    // What works without Fide's account stays as it is. Git's messages are not translated, so that
    // the one about a password is recognized.
    QHash<QString, QString> variables = {{QStringLiteral("LANGUAGE"), QStringLiteral("en")}, {QStringLiteral("GIT_TERMINAL_PROMPT"), QStringLiteral("0")}};
    if (server.isSignedIn())
        variables[QStringLiteral("GIT_ASKPASS")] = QString(); // no window that asks for a password
    git(arguments, [this, arguments, callback, server, variables](bool ok, const QByteArray &output) {
        static const QRegularExpression refused(QStringLiteral("could not read (Username|Password)|Authentication failed|Repository not found|returned error: 40[13]"));
        if (ok || !refused.match(QString::fromUtf8(output)).hasMatch())
            return callback(ok, output);
        const auto hint = [server] {
            return tr("\nSign in on the %1 page of the Git panel, so that Fide can use your account for this.\n").arg(server.name()).toUtf8();
        };
        if (!server.isSignedIn())
            return callback(false, output + hint());
        Accounts::instance()->token(server.host, [this, arguments, callback, server, variables, output, hint](const QString &token) {
            if (token.isEmpty())
                return callback(false, output + hint());
            QHash<QString, QString> all = variables;
            all[QStringLiteral("FIDE_TOKEN")] = token;
            git(Accounts::gitArguments(server.host) + arguments, callback, true, all);
        });
    }, true, variables);
}

void GitPanel::checkOutRequest(const QString &number)
{
    // Never over commits that are only here: git refuses to fetch then.
    const QString branch = m_forge.requestBranch(number);
    emit saveRequested();
    command({QStringLiteral("fetch"), remote(), m_forge.requestRef(number) + QStringLiteral(":refs/heads/") + branch},
            [this, branch] { QTimer::singleShot(0, this, [this, branch] { command({QStringLiteral("switch"), branch}); }); });
}

void GitPanel::command(const QStringList &arguments, std::function<void()> onSuccess)
{
    start(QStringLiteral("git"), arguments, [this, onSuccess](bool ok, const QString &) {
        if (!ok)
            emit failed();
        else if (onSuccess)
            onSuccess();
    });
}

void GitPanel::commit(const QString &message, bool andPush)
{
    if (message.isEmpty() || m_busy)
        return;
    const bool amend = m_amend->isChecked();
    if (amend && isPushed()
        && QMessageBox::question(this, tr("Change the Last Commit"),
                                 tr("The last commit is already on the server. If you change it, the next push has to replace it there, "
                                    "which gets in the way of others who have it. Change it anyway?"),
                                 QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel)
            != QMessageBox::Yes)
        return;
    QStringList arguments = {QStringLiteral("commit")};
    if (amend)
        arguments << QStringLiteral("--amend");
    command(arguments << QStringLiteral("-m") << message, [this, andPush] {
        m_message->clear();
        m_amend->setChecked(false);
        if (andPush)
            push();
    });
}

void GitPanel::setAmend(bool on)
{
    updateButtons();
    if (!on || !m_message->toPlainText().trimmed().isEmpty())
        return;
    git({QStringLiteral("log"), QStringLiteral("-1"), QStringLiteral("--format=%B")}, [this](bool ok, const QByteArray &output) {
        if (ok && m_amend->isChecked() && m_message->toPlainText().isEmpty())
            m_message->setPlainText(QString::fromUtf8(output).trimmed());
    });
}

void GitPanel::focusMessage()
{
    m_tabs->setCurrentIndex(Changes);
    m_message->setFocus();
}

// ---- Servers ----

void GitPanel::fetch()
{
    command({QStringLiteral("fetch"), QStringLiteral("--all"), QStringLiteral("--prune")});
}

void GitPanel::pull()
{
    emit saveRequested();
    command({QStringLiteral("pull")});
}

QString GitPanel::remote() const
{
    // Names may contain slashes, so the longest one that fits is meant.
    QString out;
    for (auto it = m_remotes.begin(); it != m_remotes.end(); ++it)
        if (m_status.upstream.startsWith(it.key() + u'/') && it.key().size() > out.size())
            out = it.key();
    if (!out.isEmpty())
        return out;
    if (m_remotes.contains(QStringLiteral("origin")))
        return QStringLiteral("origin");
    QStringList names = m_remotes.keys();
    names.sort();
    return names.value(0);
}

void GitPanel::push()
{
    if (!m_status.upstream.isEmpty())
        return command({QStringLiteral("push")});
    if (m_remotes.isEmpty())
        return git({QStringLiteral("rev-parse"), QStringLiteral("--verify"), QStringLiteral("HEAD")}, [this](bool ok, const QByteArray &) {
            if (!ok) {
                emit message(tr("Commit something first: there is nothing to push."));
                return;
            }
            if (findChild<PublishDialog *>())
                return;
            auto *dialog = new PublishDialog(m_topLevel, this);
            dialog->setAttribute(Qt::WA_DeleteOnClose);
            dialog->setWindowModality(Qt::WindowModal);
            connect(dialog, &PublishDialog::ready, this, &GitPanel::publishTo);
            dialog->open();
        });
    if (m_status.name.isEmpty()) {
        emit message(tr("Create a branch first: there is none to push."));
        return;
    }
    command({QStringLiteral("push"), QStringLiteral("--set-upstream"), remote(), m_status.name});
}

void GitPanel::publishTo(const QString &address)
{
    const QString name = QStringLiteral("origin");
    command({QStringLiteral("remote"), QStringLiteral("add"), name, address}, [this, name, address] {
        m_remotes[name] = address; // before it is read again
        QTimer::singleShot(0, this, &GitPanel::push);
    });
}

void GitPanel::addRemote(const QString &url)
{
    const QString address = url.trimmed();
    if (address.isEmpty() || address.startsWith(u'-'))
        return;
    QString name = QStringLiteral("origin");
    for (int i = 2; m_remotes.contains(name); ++i)
        name = QStringLiteral("origin%1").arg(i);
    command({QStringLiteral("remote"), QStringLiteral("add"), name, address});
}

void GitPanel::readRemotes()
{
    git({QStringLiteral("remote"), QStringLiteral("-v")}, [this](bool, const QByteArray &output) {
        m_remotes.clear();
        for (const QString &line : QString::fromUtf8(output).split(u'\n', Qt::SkipEmptyParts))
            if (line.endsWith(u"(fetch)"))
                m_remotes[line.section(u'\t', 0, 0)] = line.section(u'\t', 1).chopped(8);
        m_forge = Forge::parse(m_remotes.value(remote()));
        updateService();
        updateButtons();
    });
}

void GitPanel::updateService()
{
    const bool shown = m_forge.kind != Forge::None && m_forge.isInstalled();
    m_service->setForge(shown ? m_forge : Forge());
    m_service->setBranch(m_status.name);
    m_tabs->setTabText(Service, m_forge.name());
    if (!shown && m_tabs->currentIndex() == Service)
        m_tabs->setCurrentIndex(Changes);
    m_tabs->setTabVisible(Service, shown);
}

void GitPanel::readWebAddress(const QString &path, int line, std::function<void(const QUrl &)> done)
{
    const QString relative = QDir(m_topLevel).relativeFilePath(path);
    if (m_forge.kind == Forge::None || relative.startsWith(u".."))
        return done({});
    // A commit the server has, so that the line stays right when others push.
    git({QStringLiteral("merge-base"), QStringLiteral("HEAD"), m_status.upstream.isEmpty() ? QStringLiteral("HEAD") : m_status.upstream},
        [this, relative, line, done](bool ok, const QByteArray &output) {
            done(ok ? m_forge.file(QString::fromLatin1(output.trimmed()), relative, line) : QUrl());
        });
}

void GitPanel::setStaged(const QStringList &paths, bool staged)
{
    // Names are not patterns.
    QStringList arguments = {QStringLiteral("--literal-pathspecs")};
    arguments << (staged ? QStringList{QStringLiteral("add"), QStringLiteral("-A")} : QStringList{QStringLiteral("reset"), QStringLiteral("-q")});
    arguments << QStringLiteral("--") << paths;
    git(arguments, [this](bool ok, const QByteArray &text) {
        if (!ok)
            emit output(QString::fromUtf8(text));
        refresh();
    }, true);
}

void GitPanel::stageAll(bool staged)
{
    if (m_conflicted.isEmpty())
        return setStaged({m_root}, staged);
    // Those with conflicts are left out, as choosing them would say that they are solved.
    QStringList paths;
    for (int i = 0; i < m_changes->topLevelItemCount(); ++i)
        if (const QTreeWidgetItem *item = m_changes->topLevelItem(i); !m_conflicted.contains(item->data(0, PathRole).toString()))
            paths << item->data(0, PathsRole).toStringList();
    if (!paths.isEmpty())
        setStaged(paths, staged);
    else
        refresh();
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
        m_isRepository = ok;
        m_content->setVisible(ok);
        m_noRepository->setVisible(!ok);
        if (!ok) {
            m_changes->clear();
            m_conflicted.clear();
            m_status = {};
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
    // The list is made again, but what the user chose there stays.
    const QStringList selected = selectedPaths();
    const QString current = m_changes->currentItem() ? m_changes->currentItem()->data(0, PathRole).toString() : QString();
    const int scroll = m_changes->verticalScrollBar()->value();
    m_filling = true;
    m_changes->clear();
    m_conflicted.clear();
    m_status = status;
    m_branch->setText(status.name.isEmpty() ? tr("No branch") : status.name);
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
        const QString relative = root.relativeFilePath(path);
        auto *item = new QTreeWidgetItem({relative.section(u'/', -1)});
        const bool staged = change.staged != u' ' && change.staged != u'?';
        const bool conflict = change.letter() == u'C' && change.staged != u'C';
        item->setCheckState(0, !staged || conflict ? Qt::Unchecked
                                : change.unstaged == u' ' ? Qt::Checked : Qt::PartiallyChecked);
        QStringList paths = {path};
        if (!change.from.isEmpty())
            paths << absolute(change.from);
        item->setData(0, PathRole, path);
        item->setData(0, PathsRole, paths);
        item->setData(0, NewRole, change.staged == u'?');
        item->setData(0, LetterRole, change.letter());
        item->setData(0, FolderRole, relative.section(u'/', 0, -2));
        item->setData(0, Qt::AccessibleDescriptionRole, describe(change.letter()));
        item->setToolTip(0, QStringLiteral("<p>%1<br>%2</p>")
                                .arg((change.from.isEmpty() ? change.path : change.from + QStringLiteral(" → ") + change.path).toHtmlEscaped(),
                                     describe(change.letter())));
        m_changes->addTopLevelItem(item);
        if (path == current)
            m_changes->setCurrentItem(item, 0, QItemSelectionModel::NoUpdate);
        item->setSelected(selected.contains(path));
    }
    m_changes->verticalScrollBar()->setValue(scroll);
    m_filling = false;
    updateButtons();
    readRemotes();
    readStashes();
    m_commits->refresh();
    emit statusChanged(letters);
}

void GitPanel::updateButtons()
{
    const int count = m_changes->topLevelItemCount();
    int staged = 0, whole = 0;
    for (int i = 0; i < count; ++i) {
        staged += m_changes->topLevelItem(i)->checkState(0) != Qt::Unchecked;
        whole += m_changes->topLevelItem(i)->checkState(0) == Qt::Checked;
    }
    m_all->setCheckState(count && whole == count ? Qt::Checked : staged ? Qt::PartiallyChecked : Qt::Unchecked);
    m_all->setText(!count ? tr("No files") : staged ? tr("%1 of %2 chosen").arg(staged).arg(count) : tr("Choose all %1").arg(count));
    m_all->setEnabled(!m_busy && count);
    m_discardAll->setEnabled(!m_busy && count);
    m_stash->setEnabled(!m_busy && count && m_conflicted.isEmpty());
    m_unstash->setEnabled(!m_busy);
    m_changes->setVisible(count);
    m_clean->setVisible(!count);
    m_tabs->setTabText(Changes, count ? tr("Changes (%1)").arg(count) : tr("Changes"));

    const bool hasMessage = !m_message->toPlainText().trimmed().isEmpty();
    const bool ready = !m_busy && (staged || m_amend->isChecked()) && hasMessage && m_conflicted.isEmpty();
    for (QPushButton *button : {m_commit, m_commitAndPush}) {
        button->setEnabled(ready);
        button->setToolTip(ready || m_busy             ? QString()
                               : !m_conflicted.isEmpty() ? tr("Solve the conflicts first")
                               : !staged                 ? tr("Choose files in the list first")
                                                         : tr("Write a message first"));
    }
    // Without a server there is nothing to push to, and push() asks for one.
    m_commitAndPush->setVisible(!m_remotes.isEmpty());
    m_pull->setEnabled(!m_busy && !m_status.upstream.isEmpty());
    m_push->setEnabled(!m_busy);
    m_pull->setText(m_status.behind ? QString::number(m_status.behind) : QString());
    m_push->setText(m_status.ahead ? QString::number(m_status.ahead) : QString());
    for (QToolButton *button : {m_pull, m_push})
        button->setToolButtonStyle(button->text().isEmpty() ? Qt::ToolButtonIconOnly : Qt::ToolButtonTextBesideIcon);
    m_pull->setToolTip(m_status.behind ? tr("Pull: get %1 new commits").arg(m_status.behind) : tr("Pull"));
    m_push->setToolTip(m_status.upstream.isEmpty() ? tr("Push this branch to a server for the first time")
                           : m_status.ahead        ? tr("Push %1 commits to %2").arg(m_status.ahead).arg(m_status.upstream)
                                                   : tr("Push"));
    m_branch->setToolTip(m_status.upstream.isEmpty() ? tr("Switch to another branch") : tr("Switch to another branch. This one belongs to %1.").arg(m_status.upstream));
    m_branch->setEnabled(!m_busy);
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
    const QString path = item->data(0, PathRole).toString();
    QStringList paths, unknown;
    bool staged = false, unstaged = false;
    const QList<QTreeWidgetItem *> selected = m_changes->selectedItems();
    for (const QTreeWidgetItem *one : selected) {
        paths << one->data(0, PathsRole).toStringList();
        staged = staged || one->checkState(0) != Qt::Unchecked;
        unstaged = unstaged || one->checkState(0) != Qt::Checked;
        if (one->data(0, NewRole).toBool())
            unknown << one->data(0, PathRole).toString();
    }
    QMenu menu;
    if (selected.size() == 1) {
        menu.addAction(tr("Show Changes"), this, [&] { emit changesRequested(path); });
        menu.addAction(tr("Open File"), this, [&] { emit fileActivated(path); })->setEnabled(QFileInfo(path).isFile());
        menu.addAction(tr("History"), this, [&] { emit historyRequested(path); })->setEnabled(!item->data(0, NewRole).toBool());
        menu.addSeparator();
    }
    if (m_conflicted.contains(path))
        menu.addAction(tr("Mark as Resolved"), this, [&] { markResolved(path); });
    else if (unstaged)
        menu.addAction(tr("Choose for the Commit"), this, [&] { setStaged(paths, true); });
    if (staged)
        menu.addAction(tr("Leave out of the Commit"), this, [&] { setStaged(paths, false); });
    menu.addAction(tr("Select All"), m_changes, &QTreeWidget::selectAll);
    menu.addSeparator();
    menu.addAction(tr("Copy Path"), this, [this] {
        QStringList names;
        for (const QString &one : selectedPaths())
            names << QDir::toNativeSeparators(one);
        QApplication::clipboard()->setText(names.join(u'\n'));
    });
    if (!unknown.isEmpty())
        menu.addAction(tr("Ignore"), this, [&] { ignore(unknown); })->setToolTip(tr("Adds it to .gitignore"));
    menu.addAction(tr("Stash…"), this, [&] { askForStash(paths); })->setEnabled(!m_busy && m_conflicted.isEmpty());
    menu.addAction(tr("Discard Changes…"), this, [this] { discard(selectedPaths()); })->setEnabled(!m_busy);
    menu.exec(m_changes->viewport()->mapToGlobal(position));
}

void GitPanel::ignore(const QStringList &paths)
{
    QFile file(m_topLevel + QStringLiteral("/.gitignore"));
    if (!file.open(QIODevice::ReadWrite)) {
        emit message(file.errorString());
        return;
    }
    const QByteArray before = file.readAll();
    QByteArray text = before.isEmpty() || before.endsWith('\n') ? "" : "\n";
    static const QRegularExpression special(QStringLiteral("([\\\\*?\\[\\]]| $)"));
    for (const QString &path : paths)
        text += '/' + QDir(m_topLevel).relativeFilePath(path).replace(special, QStringLiteral("\\\\1")).toUtf8() + '\n';
    file.write(text); // at the end, where reading stopped
    file.close();
    emit pulled(); // it may be open
    refresh();
}

void GitPanel::readChanges(const QString &path)
{
    const QTreeWidgetItem *found = nullptr;
    for (int i = 0; i < m_changes->topLevelItemCount() && !found; ++i)
        if (m_changes->topLevelItem(i)->data(0, PathRole).toString() == path)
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
    if (found->data(0, NewRole).toBool()) {
        whole();
        return;
    }
    // Against the last commit, so staged or not makes no difference.
    git(diff({QStringLiteral("-M"), QStringLiteral("HEAD"), QStringLiteral("--")})
            + found->data(0, PathsRole).toStringList(),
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
        out << item->data(0, PathRole).toString();
    return out;
}

QStringList GitPanel::pathsOf(const QList<QTreeWidgetItem *> &items) const
{
    QStringList out;
    for (const QTreeWidgetItem *item : items)
        out << item->data(0, PathsRole).toStringList();
    return out;
}

QList<QTreeWidgetItem *> GitPanel::chosenItems() const
{
    QList<QTreeWidgetItem *> out;
    for (int i = 0; i < m_changes->topLevelItemCount(); ++i)
        if (m_changes->topLevelItem(i)->checkState(0) != Qt::Unchecked)
            out << m_changes->topLevelItem(i);
    return out;
}

QStringList GitPanel::allPaths() const
{
    QStringList out;
    for (int i = 0; i < m_changes->topLevelItemCount(); ++i)
        out << m_changes->topLevelItem(i)->data(0, PathRole).toString();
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
                             tr("Go back to the last commit for these files? Your changes to them are lost. New files go to the trash.\n\n%1").arg(names.join(u'\n')),
                             QMessageBox::Discard | QMessageBox::Cancel, QMessageBox::Cancel)
        != QMessageBox::Discard)
        return;
    // Git would delete new files for good, so it only handles those of the last commit.
    QStringList known, added;
    for (int i = 0; i < m_changes->topLevelItemCount(); ++i) {
        const QTreeWidgetItem *item = m_changes->topLevelItem(i);
        const QString path = item->data(0, PathRole).toString();
        if (!paths.contains(path))
            continue;
        const QStringList both = item->data(0, PathsRole).toStringList();
        const bool isNew = item->data(0, NewRole).toBool() || item->data(0, LetterRole).toChar() == u'A' || both.size() > 1;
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

void GitPanel::stash(const QString &message, const QStringList &paths)
{
    if (m_busy)
        return;
    emit saveRequested();
    QStringList arguments = {QStringLiteral("stash"), QStringLiteral("push"), QStringLiteral("--include-untracked")};
    if (!message.trimmed().isEmpty())
        arguments << QStringLiteral("-m") << message.trimmed();
    if (paths.isEmpty())
        return command(arguments);
    // Git would copy what is chosen for the commit into the stash too, also of the other files, and it
    // does not find files that are deleted or renamed there. So that is put away meanwhile.
    m_busy = true;
    updateButtons();
    git({QStringLiteral("write-tree")}, [this, arguments, paths](bool ok, const QByteArray &tree) {
        if (!ok) {
            m_busy = false;
            emit this->message(tr("That did not work"));
            return refresh();
        }
        git({QStringLiteral("reset"), QStringLiteral("-q")}, [this, arguments, paths, chosen = QString::fromLatin1(tree).trimmed()](bool, const QByteArray &) {
            const QString literal = QStringLiteral("--literal-pathspecs");
            m_busy = false;
            start(QStringLiteral("git"), QStringList{literal} + arguments + QStringList{QStringLiteral("--")} + paths, [this, literal, paths, chosen](bool stashed, const QString &) {
                if (!stashed)
                    emit failed();
                m_busy = true;
                const auto done = [this](bool, const QByteArray &) {
                    m_busy = false;
                    updateButtons();
                    refresh();
                };
                git({QStringLiteral("read-tree"), chosen}, [this, literal, paths, stashed, done](bool ok, const QByteArray &output) {
                    if (!stashed)
                        return done(ok, output);
                    git(QStringList{literal, QStringLiteral("reset"), QStringLiteral("-q"), QStringLiteral("--")} + paths, done, true);
                });
            });
        }, true);
    });
}

void GitPanel::askForStash(const QStringList &paths)
{
    ask(tr("Stash Changes"),
        (paths.isEmpty() ? tr("Puts all changes aside, so that the files are as in the last commit.")
                         : tr("Puts the changes of the chosen files aside. The other files stay as they are."))
            + u'\n' + tr("A note about them, if you like:"),
        [this, paths](const QString &note) { stash(note, paths); });
}

void GitPanel::withStash(const QString &commit, std::function<void(const QString &)> use)
{
    git({QStringLiteral("stash"), QStringLiteral("list"), QStringLiteral("--format=%H")}, [this, commit, use](bool, const QByteArray &output) {
        const QStringList all = QString::fromLatin1(output).split(u'\n', Qt::SkipEmptyParts);
        const qsizetype index = commit.isEmpty() ? 0 : all.indexOf(commit);
        if (index >= 0 && index < all.size())
            return use(QStringLiteral("stash@{%1}").arg(index));
        emit message(all.isEmpty() ? tr("There are no stashes.") : tr("This stash does not exist any more."));
        refresh();
    });
}

void GitPanel::unstash(const QString &commit, bool keep)
{
    withStash(commit, [this, keep](const QString &name) {
        emit saveRequested();
        start(QStringLiteral("git"), {QStringLiteral("stash"), keep ? QStringLiteral("apply") : QStringLiteral("pop"), name},
              [this](bool ok, const QString &text) {
                  if (ok)
                      return;
                  if (text.contains(u"CONFLICT"))
                      emit message(tr("Solve the conflicts in the files marked C. The stash is kept until you delete it."));
                  emit failed();
              });
    });
}

void GitPanel::deleteStash(const QString &commit)
{
    QString text;
    for (int i = 0; i < m_stashes->count(); ++i)
        if (m_stashes->item(i)->data(Qt::UserRole).toString() == commit)
            text = m_stashes->item(i)->text();
    if (QMessageBox::question(this, tr("Delete Stash"), tr("Delete these changes for good?\n\n%1").arg(text),
                              QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel)
        == QMessageBox::Yes)
        withStash(commit, [this](const QString &name) { command({QStringLiteral("stash"), QStringLiteral("drop"), name}); });
}

QWidget *GitPanel::stashBox()
{
    m_stashes->setObjectName(QStringLiteral("stashes"));
    m_stashes->setItemDelegate(new RowDelegate(m_stashes));
    m_stashes->setFrameShape(QFrame::NoFrame);
    m_stashes->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_stashes->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    m_stashes->setContextMenuPolicy(Qt::CustomContextMenu);
    m_stashTitle->setAutoRaise(true);
    m_stashTitle->setCheckable(true);
    m_stashTitle->setToolTip(tr("Show or hide the changes that are put aside"));
    m_stashTitle->setIcon(Icons::get(Icons::Layers));
    m_stashTitle->setIconSize({16, 16});
    m_unstash->setObjectName(QStringLiteral("unstash"));
    m_unstash->setAutoRaise(true);
    m_unstash->setText(tr("Unstash"));

    auto *head = new QHBoxLayout;
    head->setContentsMargins(0, 2, 6, 2);
    head->addWidget(m_stashTitle, 1);
    head->addWidget(m_unstash);
    auto *layout = new QVBoxLayout(m_stashBox);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    layout->addLayout(head);
    layout->addWidget(m_stashes);
    m_stashBox->hide();

    connect(m_stashTitle, &QToolButton::clicked, this, [this] { m_stashes->setVisible(m_stashes->isHidden()); m_stashTitle->setChecked(false); });
    connect(m_unstash, &QToolButton::clicked, this, [this] {
        const QListWidgetItem *item = m_stashes->currentItem();
        unstash(item ? item->data(Qt::UserRole).toString() : QString());
    });
    const auto show = [this](const QListWidgetItem *item) { emit stashRequested(item->data(Qt::UserRole).toString()); };
    connect(m_stashes, &QListWidget::itemClicked, this, show);
    connect(m_stashes, &QListWidget::itemActivated, this, show);
    connect(m_stashes, &QListWidget::currentItemChanged, this, &GitPanel::updateStashes);
    connect(m_stashes, &QListWidget::customContextMenuRequested, this, &GitPanel::showStashMenu);
    return m_stashBox;
}

void GitPanel::readStashes()
{
    git({QStringLiteral("stash"), QStringLiteral("list"), QStringLiteral("--format=%H%x1f%ct%x1f%gs")}, [this, root = m_root](bool, const QByteArray &output) {
        if (root != m_root)
            return;
        const QString current = m_stashes->currentItem() ? m_stashes->currentItem()->data(Qt::UserRole).toString() : QString();
        const int scroll = m_stashes->verticalScrollBar()->value();
        m_stashes->clear();
        for (const QString &line : QString::fromUtf8(output).split(u'\n', Qt::SkipEmptyParts)) {
            // "On main: the note", or "WIP on main: 1234567 the last commit" without one.
            const QString about = line.section(QChar(0x1f), 2);
            const bool noted = !about.startsWith(u"WIP on ");
            const QString text = about.section(QStringLiteral(": "), 1);
            QString branch = about.section(QStringLiteral(": "), 0, 0);
            branch.remove(0, noted ? 3 : 7);
            auto *item = new QListWidgetItem(Icons::get(Icons::Layers), noted && !text.isEmpty() ? text : tr("Changes without a note"), m_stashes);
            const QString detail = branch + QStringLiteral(" · ") + ListRows::ago(QDateTime::fromSecsSinceEpoch(line.section(QChar(0x1f), 1, 1).toLongLong()));
            item->setData(RowDelegate::DetailRole, detail);
            item->setData(Qt::AccessibleDescriptionRole, detail);
            item->setData(Qt::UserRole, line.section(QChar(0x1f), 0, 0));
            item->setToolTip(QStringLiteral("<p>%1</p>").arg(about.toHtmlEscaped()));
            if (!current.isEmpty() && item->data(Qt::UserRole).toString() == current)
                m_stashes->setCurrentItem(item);
        }
        const int count = m_stashes->count();
        m_stashTitle->setText(tr("Stashes (%1)").arg(count));
        m_stashes->setFixedHeight(qMin(count, 3) * qMax(0, m_stashes->sizeHintForRow(0)));
        m_stashes->verticalScrollBar()->setValue(scroll);
        m_stashBox->setVisible(count);
        updateStashes();
    });
}

void GitPanel::updateStashes()
{
    const QListWidgetItem *item = m_stashes->currentItem();
    m_unstash->setToolTip(item ? tr("Bring back “%1”").arg(item->text().toHtmlEscaped()) : tr("Bring back the newest one"));
}

void GitPanel::showStashMenu(QPoint position)
{
    const QListWidgetItem *item = m_stashes->itemAt(position);
    if (!item)
        return;
    const QString commit = item->data(Qt::UserRole).toString();
    QMenu menu;
    menu.addAction(tr("Show Changes"), this, [&] { emit stashRequested(commit); });
    menu.addSeparator();
    const QList<QAction *> changing = {
        menu.addAction(tr("Unstash"), this, [&] { unstash(commit); }),
        menu.addAction(tr("Unstash and Keep a Copy"), this, [&] { unstash(commit, true); }),
        menu.addAction(tr("Unstash on a New Branch…"), this, [this, commit] {
            ask(tr("New Branch"), tr("Name of the new branch, which starts where the changes were made:"), [this, commit](const QString &name) {
                const QString branch = name.simplified().replace(u' ', u'-');
                if (branch.isEmpty() || branch.startsWith(u'-'))
                    return;
                withStash(commit, [this, branch](const QString &stash) {
                    emit saveRequested();
                    command({QStringLiteral("stash"), QStringLiteral("branch"), branch, stash});
                });
            });
        }),
        menu.addAction(tr("Delete…"), this, [&] { deleteStash(commit); }),
    };
    for (QAction *action : changing)
        action->setEnabled(!m_busy);
    menu.exec(m_stashes->viewport()->mapToGlobal(position));
}

void GitPanel::ask(const QString &title, const QString &text, std::function<void(const QString &)> done)
{
    auto *dialog = new QInputDialog(this);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->setWindowModality(Qt::WindowModal);
    dialog->setWindowTitle(title);
    dialog->setLabelText(text);
    connect(dialog, &QInputDialog::textValueSelected, this, std::move(done));
    dialog->open();
}

// ---- Commits ----

void GitPanel::undoLastCommit()
{
    if (isPushed()
        && QMessageBox::question(this, tr("Undo Last Commit"),
                                 tr("The last commit is already on the server, and stays there. To undo it for everyone, revert it instead. Undo it only here?"),
                                 QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel)
            != QMessageBox::Yes)
        return;
    git({QStringLiteral("log"), QStringLiteral("-1"), QStringLiteral("--format=%B")}, [this](bool, const QByteArray &text) {
        // The files stay as they are, and what was committed is chosen for the next one.
        command({QStringLiteral("reset"), QStringLiteral("--soft"), QStringLiteral("HEAD~1")}, [this, text] {
            if (m_message->toPlainText().trimmed().isEmpty())
                m_message->setPlainText(QString::fromUtf8(text).trimmed());
            m_tabs->setCurrentIndex(Changes);
        });
    });
}

void GitPanel::createTag(const QString &name, const QString &commit)
{
    const QString tag = name.simplified().replace(u' ', u'-');
    if (!tag.isEmpty())
        command(QStringList{QStringLiteral("tag"), QStringLiteral("--"), tag} + (commit.isEmpty() ? QStringList() : QStringList{commit}));
}

void GitPanel::showCommitMenu(const QString &commit, QPoint position, bool otherBranches)
{
    QMenu menu;
    menu.addAction(tr("Copy Hash"), this, [&] { QApplication::clipboard()->setText(commit); });
    if (m_forge.kind != Forge::None)
        menu.addAction(tr("Open on %1").arg(m_forge.name()), this, [&] { ForgePage::openUrl(m_forge.commit(commit)); });
    menu.addSeparator();
    menu.addAction(tr("New Branch from Here…"), this, [this, commit] {
        ask(tr("New Branch"), tr("Name of the new branch:"), [this, commit](const QString &name) { createBranch(name, commit); });
    });
    menu.addAction(tr("New Tag Here…"), this, [this, commit] {
        ask(tr("New Tag"), tr("Name of the tag, such as v1.0:"), [this, commit](const QString &name) { createTag(name, commit); });
    });
    menu.addSeparator();
    if (otherBranches)
        menu.addAction(tr("Copy to This Branch (Cherry-Pick)"), this, [&] {
            emit saveRequested();
            command({QStringLiteral("cherry-pick"), commit});
        });
    menu.addAction(tr("Revert This Commit"), this, [&] { revertCommit(commit); });
    for (QAction *action : menu.actions())
        if (m_busy)
            action->setEnabled(false);
    menu.exec(position);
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
        m_operationText->setText(tr("%1 in progress. Solve the conflicts in the files marked C, then finish it.").arg(shown));
        m_operationBar->setVisible(!m_operation.isEmpty());
        updateButtons();
    });
}

void GitPanel::showMore()
{
    auto *menu = new QMenu(this);
    menu->setAttribute(Qt::WA_DeleteOnClose);
    menu->setObjectName(QStringLiteral("gitMore"));
    if (m_forge.kind != Forge::None) {
        menu->addAction(tr("Open on %1").arg(m_forge.name()), this, [this] { ForgePage::openUrl(m_forge.home()); });
        menu->addAction(m_forge.kind == Forge::GitLab ? tr("New Merge Request…") : tr("New Pull Request…"), this,
                        [this] { ForgePage::openUrl(m_forge.newRequest(m_status.name)); })
            ->setEnabled(!m_status.upstream.isEmpty());
        if (!m_forge.isInstalled())
            menu->addAction(tr("Get the %1 Plugin…").arg(m_forge.name()), this, &GitPanel::pluginsRequested);
        menu->addSeparator();
    }
    const bool hasServer = !m_remotes.isEmpty();
    menu->addAction(tr("Fetch"), this, &GitPanel::fetch)->setEnabled(hasServer);
    menu->addAction(tr("Pull with Rebase"), this, [this] {
        emit saveRequested();
        command({QStringLiteral("pull"), QStringLiteral("--rebase")});
    })->setEnabled(!m_status.upstream.isEmpty());
    menu->addAction(tr("Force Push…"), this, [this] {
        if (QMessageBox::warning(this, tr("Force Push"),
                                 tr("Replace %1 with your branch? Commits that are only there are lost. Git refuses if somebody pushed since your last fetch.")
                                     .arg(m_status.upstream),
                                 QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel)
            == QMessageBox::Yes)
            command({QStringLiteral("push"), QStringLiteral("--force-with-lease")});
    })->setEnabled(!m_status.upstream.isEmpty());
    menu->addAction(tr("Push Tags"), this, [this] { command({QStringLiteral("push"), remote(), QStringLiteral("--tags")}); })->setEnabled(hasServer);
    menu->addAction(tr("Add Server…"), this, [this] {
        ask(tr("Add Server"), tr("Address of the repository:"), [this](const QString &url) { addRemote(url); });
    });
    menu->addSeparator();
    menu->addAction(tr("Full History"), this, [this] { emit historyRequested({}); });
    menu->addAction(tr("Undo Last Commit"), this, &GitPanel::undoLastCommit);
    menu->addAction(tr("New Tag…"), this, [this] {
        ask(tr("New Tag"), tr("Name of the tag, such as v1.0:"), [this](const QString &name) { createTag(name); });
    });
    menu->addAction(tr("Discard Selected Changes…"), this, [this] { discard(selectedPaths()); })->setEnabled(!selectedPaths().isEmpty());
    menu->addSeparator();
    menu->addAction(tr("Stash Changes…"), this, [this] { askForStash(); })->setEnabled(m_stash->isEnabled());
    menu->addAction(tr("Unstash Newest"), this, [this] { unstash(); })->setEnabled(m_stashes->count());
    menu->popup(m_more->mapToGlobal(QPoint(0, m_more->height())));
}

// ---- Branches ----

void GitPanel::showBranches()
{
    git(GitBranch::arguments(), [this](bool, const QByteArray &output) {
        auto *menu = new QMenu(this);
        menu->setAttribute(Qt::WA_DeleteOnClose);
        menu->setObjectName(QStringLiteral("branches"));
        menu->addAction(tr("New Branch…"), this, [this] {
            ask(tr("New Branch"), tr("Name of the new branch, which starts from here:"), [this](const QString &name) { createBranch(name); });
        });
        menu->addAction(tr("Rename This Branch…"), this, [this] {
            ask(tr("Rename Branch"), tr("New name for %1:").arg(m_status.name), [this](const QString &name) {
                if (const QString branch = name.simplified().replace(u' ', u'-'); !branch.isEmpty())
                    command({QStringLiteral("branch"), QStringLiteral("-m"), QStringLiteral("--"), branch});
            });
        })->setEnabled(!m_status.name.isEmpty());
        QMenu *merge = menu->addMenu(tr("Merge Into This One"));
        QMenu *rebase = menu->addMenu(tr("Rebase This One onto"));
        QMenu *remove = menu->addMenu(tr("Delete"));
        menu->addSeparator();
        bool remote = false;
        for (const GitBranch &branch : GitBranch::parse(output)) {
            const QString shown = QString(branch.name).replace(u'&', QStringLiteral("&&"));
            if (!branch.current)
                rebase->addAction(shown, this, [this, name = branch.name] {
                    emit saveRequested();
                    command({QStringLiteral("rebase"), name});
                });
            if (!branch.current && !branch.remote)
                remove->addAction(shown, this, [this, name = branch.name] { deleteBranch(name); });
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
        for (QMenu *one : {merge, rebase, remove})
            one->setEnabled(!one->isEmpty());
        menu->popup(m_branch->mapToGlobal(QPoint(0, m_branch->height())));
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

void GitPanel::createBranch(const QString &name, const QString &commit)
{
    const QString branch = name.simplified().replace(u' ', u'-');
    if (!branch.isEmpty())
        command(QStringList{QStringLiteral("switch"), QStringLiteral("-c"), branch} + (commit.isEmpty() ? QStringList() : QStringList{commit}));
}

void GitPanel::deleteBranch(const QString &name)
{
    if (QMessageBox::question(this, tr("Delete Branch"), tr("Delete the branch %1 on this computer?").arg(name),
                              QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel)
        != QMessageBox::Yes)
        return;
    start(QStringLiteral("git"), {QStringLiteral("branch"), QStringLiteral("-d"), QStringLiteral("--"), name}, [this, name](bool ok, const QString &text) {
        if (ok)
            return;
        if (!text.contains(u"-D")) // git names it if only the commits are in the way
            emit failed();
        else if (QMessageBox::warning(this, tr("Delete Branch"), tr("%1 has commits that are in no other branch. They are lost if you delete it.").arg(name),
                                      QMessageBox::Discard | QMessageBox::Cancel, QMessageBox::Cancel)
                 == QMessageBox::Discard)
            command({QStringLiteral("branch"), QStringLiteral("-D"), QStringLiteral("--"), name});
    });
}
