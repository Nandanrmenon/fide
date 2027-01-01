#include "historyview.h"

#include "diffview.h"

#include <QDir>
#include <QHeaderView>
#include <QTreeWidget>

namespace {
constexpr int kStep = 300; // commits that are loaded at once
const QString kMore = QStringLiteral("more");
}

HistoryView::HistoryView(QWidget *parent) : QSplitter(Qt::Vertical, parent), m_commits(new QTreeWidget), m_diff(new DiffView), m_count(kStep)
{
    setObjectName(QStringLiteral("history"));
    m_commits->setHeaderLabels({tr("Commit"), tr("Author"), tr("Date"), tr("Hash")});
    m_commits->setRootIsDecorated(false);
    m_commits->setUniformRowHeights(true);
    m_commits->setFrameShape(QFrame::NoFrame);
    m_commits->header()->setStretchLastSection(false);
    m_commits->header()->setSectionResizeMode(0, QHeaderView::Stretch);
    for (int i = 1; i < 4; ++i)
        m_commits->header()->setSectionResizeMode(i, QHeaderView::ResizeToContents);
    m_commits->setContextMenuPolicy(Qt::CustomContextMenu);
    addWidget(m_commits);
    addWidget(m_diff);
    setSizes({250, 450});
    setChildrenCollapsible(false);
    setFocusProxy(m_commits);

    connect(m_commits, &QTreeWidget::currentItemChanged, this, [this](const QTreeWidgetItem *item) {
        if (item && item->data(0, Qt::UserRole).toString() != kMore)
            showCommit(item->data(0, Qt::UserRole).toString());
    });
    const auto more = [this](const QTreeWidgetItem *item) {
        if (item->data(0, Qt::UserRole).toString() != kMore)
            return;
        m_count += kStep;
        load();
    };
    connect(m_commits, &QTreeWidget::itemClicked, this, more);
    connect(m_commits, &QTreeWidget::itemActivated, this, more);
    connect(m_commits, &QTreeWidget::customContextMenuRequested, this, [this](const QPoint &at) {
        const QTreeWidgetItem *item = m_commits->itemAt(at);
        const QString commit = item ? item->data(0, Qt::UserRole).toString() : QString();
        if (commit.isEmpty() || commit == kMore)
            return;
        emit menuRequested(commit, m_commits->viewport()->mapToGlobal(at));
    });
    connect(m_diff, &DiffView::lineActivated, this, &HistoryView::lineActivated);
}

void HistoryView::show(const QString &root, const QString &path, const QString &commit)
{
    if (root != m_root || path != m_path) {
        m_commits->clear();
        m_count = kStep;
    }
    m_root = root;
    m_path = path;
    m_wanted = commit;
    m_commits->show();
    m_diff->setPath(path.isEmpty() ? root : path);
    if (!commit.isEmpty())
        showCommit(commit); // even if it is not among those that are loaded
    load();
}

void HistoryView::showOnly(const QString &root, const QString &commit)
{
    ++m_request; // commits that are still being read would take its place
    m_root = root;
    m_diff->setPath(root);
    showCommit(commit);
    m_commits->hide();
}

void HistoryView::showText(const QString &root, const QString &patch)
{
    ++m_request;
    ++m_diffRequest;
    m_root = root;
    m_diff->setPath(root);
    m_commits->hide();
    m_diff->setPatch(patch, root);
}

void HistoryView::refresh()
{
    if (!m_root.isEmpty() && m_commits->isVisibleTo(this))
        load();
}

void HistoryView::load()
{
    const int request = ++m_request;
    QStringList arguments = {QStringLiteral("log"), QStringLiteral("--max-count=%1").arg(m_count + 1),
                             QStringLiteral("--date=format-local:%Y-%m-%d %H:%M"), QStringLiteral("--format=%H%x1f%an%x1f%ad%x1f%D%x1f%s")};
    if (!m_path.isEmpty())
        arguments << QStringLiteral("--follow") << QStringLiteral("--") << m_path;
    git(arguments, [this, request](bool ok, const QByteArray &output) {
        if (request != m_request)
            return;
        const QTreeWidgetItem *current = m_commits->currentItem();
        const QString chosen = !m_wanted.isEmpty() ? m_wanted : current ? current->data(0, Qt::UserRole).toString() : QString();
        m_wanted.clear();
        QList<QTreeWidgetItem *> items;
        QTreeWidgetItem *again = nullptr;
        const QStringList lines = ok ? QString::fromUtf8(output).split(u'\n', Qt::SkipEmptyParts) : QStringList();
        for (const QString &line : lines) {
            const QStringList parts = line.split(QChar(0x1f));
            if (parts.size() < 5)
                continue;
            if (items.size() == m_count) {
                auto *item = new QTreeWidgetItem({tr("Show more")});
                item->setData(0, Qt::UserRole, kMore);
                items << item;
                break;
            }
            // Branches and tags in front, as git log does.
            const QString subject = parts.mid(4).join(QChar(0x1f));
            auto *item = new QTreeWidgetItem({parts[3].isEmpty() ? subject : QStringLiteral("[%1] %2").arg(parts[3], subject), parts[1],
                                              parts[2], parts[0].left(8)});
            item->setData(0, Qt::UserRole, parts[0]);
            item->setToolTip(0, subject);
            if (parts[0] == chosen)
                again = item;
            items << item;
        }
        {
            const QSignalBlocker blocker(m_commits);
            m_commits->clear();
            m_commits->addTopLevelItems(items);
            if (again) {
                m_commits->setCurrentItem(again);
                m_commits->scrollToItem(again);
            }
        }
        if (!again && chosen.isEmpty() && !items.isEmpty())
            m_commits->setCurrentItem(items.first());
        if (items.isEmpty())
            m_diff->setPatch({}, m_root);
    });
}

void HistoryView::showCommit(const QString &commit)
{
    // Merges are shown as what they brought to the branch.
    showPatch(QStringList{QStringLiteral("show"), QStringLiteral("--first-parent"), QStringLiteral("-m"), QStringLiteral("-M"),
                          QStringLiteral("--date=format-local:%Y-%m-%d %H:%M"), QStringLiteral("--format=%H%n%an <%ae>, %ad%n%n%B"), commit});
    m_commits->show();
}

void HistoryView::showPatch(const QStringList &arguments)
{
    m_commits->hide();
    const int request = ++m_diffRequest;
    // A repository's own settings could name programs for showing changes.
    const qsizetype words = arguments.first() == u"stash" ? 2 : 1; // of the command, before its options
    git(arguments.first(words) + QStringList{QStringLiteral("--no-ext-diff"), QStringLiteral("--no-textconv"), QStringLiteral("--no-color")}
            + arguments.mid(words),
        [this, request](bool, const QByteArray &output) {
            if (request == m_diffRequest)
                m_diff->setPatch(QString::fromUtf8(output), m_root);
        });
}
