#include "commitlist.h"

#include "icons.h"
#include "listrows.h"

#include <QDateTime>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QScrollBar>
#include <QToolButton>

namespace {
constexpr int kStep = 200; // commits that are loaded at once
enum Role { HashRole = Qt::UserRole }; // empty for "Show more"
}

CommitList::CommitList(QWidget *parent)
    : QWidget(parent), m_search(new QLineEdit), m_all(new QToolButton), m_list(new QListWidget), m_none(new QLabel(tr("No commits found."))),
      m_count(kStep)
{
    setObjectName(QStringLiteral("commits"));
    m_search->setPlaceholderText(tr("Search commit messages…"));
    m_search->setClearButtonEnabled(true);
    m_all->setIcon(Icons::get(Icons::Branch));
    m_all->setIconSize({16, 16});
    m_all->setAutoRaise(true);
    m_all->setCheckable(true);
    m_all->setToolTip(tr("Commits of all branches"));
    m_list->setItemDelegate(new RowDelegate(m_list));
    m_list->setFrameShape(QFrame::NoFrame);
    m_list->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_list->setUniformItemSizes(false);
    m_list->setContextMenuPolicy(Qt::CustomContextMenu);
    m_none->setAlignment(Qt::AlignCenter);
    m_none->setForegroundRole(QPalette::PlaceholderText);
    m_none->hide();

    auto *top = new QHBoxLayout;
    top->setContentsMargins(8, 8, 8, 8);
    top->addWidget(m_search, 1);
    top->addWidget(m_all);
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    layout->addLayout(top);
    layout->addWidget(m_list, 1);
    layout->addWidget(m_none, 1);

    m_typing.setSingleShot(true);
    m_typing.setInterval(250);
    connect(&m_typing, &QTimer::timeout, this, &CommitList::load);
    connect(m_search, &QLineEdit::textChanged, this, [this] {
        m_count = kStep;
        m_typing.start();
    });
    connect(m_all, &QToolButton::toggled, this, &CommitList::load);
    connect(m_list, &QListWidget::itemClicked, this, &CommitList::choose);
    connect(m_list, &QListWidget::itemActivated, this, &CommitList::choose);
    connect(m_list, &QListWidget::customContextMenuRequested, this, [this](const QPoint &at) {
        const QListWidgetItem *item = m_list->itemAt(at);
        if (item && !item->data(HashRole).toString().isEmpty())
            emit menuRequested(item->data(HashRole).toString(), m_list->viewport()->mapToGlobal(at));
    });
}

bool CommitList::showsAll() const
{
    return m_all->isChecked();
}

void CommitList::choose(const QListWidgetItem *item)
{
    const QString commit = item->data(HashRole).toString();
    if (commit.isEmpty()) {
        m_count += kStep;
        load();
        return;
    }
    emit commitChosen(commit, item->text());
    m_list->setFocus(); // to go on with the arrow keys
}

void CommitList::refresh()
{
    m_stale = true;
    if (isVisible())
        load();
}

void CommitList::clear()
{
    ++m_request;
    m_list->clear();
    m_search->clear();
    m_typing.stop();
    m_count = kStep;
    m_stale = true;
}

void CommitList::showEvent(QShowEvent *event)
{
    QWidget::showEvent(event);
    if (m_stale)
        load();
}

void CommitList::load()
{
    m_stale = false;
    const int request = ++m_request;
    // Those the server does not have; fails without one, and then none is marked.
    git({QStringLiteral("rev-list"), QStringLiteral("--max-count=1000"), QStringLiteral("@{upstream}..HEAD")}, [this, request](bool ok, const QByteArray &output) {
        if (request != m_request)
            return;
        m_local.clear();
        if (ok)
            for (const QByteArray &line : output.split('\n'))
                m_local << QString::fromLatin1(line);
        QStringList arguments = {QStringLiteral("log"), QStringLiteral("--max-count=%1").arg(m_count + 1),
                                 QStringLiteral("--format=%H%x1f%an%x1f%at%x1f%D%x1f%s")};
        if (const QString text = m_search->text().trimmed(); !text.isEmpty())
            arguments << QStringLiteral("--regexp-ignore-case") << QStringLiteral("--fixed-strings") << QStringLiteral("--grep=") + text;
        if (m_all->isChecked())
            arguments << QStringLiteral("--branches") << QStringLiteral("--remotes") << QStringLiteral("--tags");
        git(arguments, [this, request](bool ok, const QByteArray &output) {
            if (request != m_request)
                return;
            const QString chosen = m_list->currentItem() ? m_list->currentItem()->data(HashRole).toString() : QString();
            const int scroll = m_list->verticalScrollBar()->value();
            m_list->clear();
            const QStringList lines = ok ? QString::fromUtf8(output).split(u'\n', Qt::SkipEmptyParts) : QStringList();
            for (const QString &line : lines) {
                const QStringList parts = line.split(QChar(0x1f));
                if (parts.size() < 5)
                    continue;
                if (m_list->count() == m_count) {
                    new QListWidgetItem(Icons::get(Icons::More), tr("Show more"), m_list);
                    break;
                }
                const QDateTime time = QDateTime::fromSecsSinceEpoch(parts[2].toLongLong());
                const QString subject = parts.mid(4).join(QChar(0x1f));
                const bool local = m_local.contains(parts[0]);
                QStringList detail = {parts[1], ListRows::ago(time)};
                // The branches and tags that are here.
                QString refs = parts[3];
                refs.remove(QStringLiteral("HEAD -> ")).remove(QStringLiteral("tag: "));
                if (!refs.isEmpty())
                    detail.prepend(refs);
                auto *item = new QListWidgetItem(Icons::get(local ? Icons::Up : Icons::Commit), subject, m_list);
                item->setData(HashRole, parts[0]);
                item->setData(RowDelegate::DetailRole, detail.join(QStringLiteral(" · ")));
                item->setData(Qt::AccessibleDescriptionRole, detail.join(QStringLiteral(", ")));
                item->setToolTip(QStringLiteral("<p><b>%1</b></p><p>%2<br>%3<br>%4</p>")
                                     .arg(subject.toHtmlEscaped(), parts[1].toHtmlEscaped(),
                                          QLocale().toString(time, QLocale::ShortFormat), parts[0].left(10))
                                 + (local ? QStringLiteral("<p>%1</p>").arg(tr("Not pushed yet")) : QString()));
                if (parts[0] == chosen)
                    m_list->setCurrentItem(item);
            }
            m_list->verticalScrollBar()->setValue(scroll);
            m_list->setVisible(m_list->count());
            m_none->setVisible(!m_list->count());
        });
    });
}
