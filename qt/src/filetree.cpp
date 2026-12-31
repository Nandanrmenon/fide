#include "filetree.h"

#include <QCollator>
#include <QDir>
#include <QHeaderView>
#include <QKeyEvent>
#include <QLineEdit>
#include <QMenu>
#include <QScrollBar>
#include <QStyle>
#include <QTreeWidget>
#include <QVBoxLayout>

namespace {

constexpr int kPath = Qt::UserRole;
constexpr int kIsFolder = Qt::UserRole + 1;

// Generated folders that are large and never edited by hand.
const QSet<QString> kSkippedFolders = {QStringLiteral(".dart_tool"), QStringLiteral(".git"),
                                       QStringLiteral("node_modules"), QStringLiteral("build")};
const QSet<QString> kShownSuffixes = {
    QStringLiteral("dart"), QStringLiteral("yaml"), QStringLiteral("yml"), QStringLiteral("md"),
    QStringLiteral("json"), QStringLiteral("arb"), QStringLiteral("lock"),
    QStringLiteral("properties"), QStringLiteral("xml")};

struct Entry { QString path, name, suffix; bool folder; };

QList<Entry> entriesOf(const QString &folder)
{
    QList<Entry> out;
    const QFileInfoList infos = QDir(folder).entryInfoList(
        QDir::AllEntries | QDir::Hidden | QDir::NoDotAndDotDot, QDir::NoSort);
    for (const QFileInfo &info : infos) {
        const QString name = info.fileName();
        if (info.isDir()) {
            // Linked folders can form loops or lead outside the project.
            if (!info.isSymLink() && !info.isJunction() && !kSkippedFolders.contains(name))
                out << Entry{info.filePath(), name, {}, true};
        } else if (info.isFile()) {
            const QString suffix = info.suffix().toLower();
            if (name.startsWith(u'.') || kShownSuffixes.contains(suffix))
                out << Entry{info.filePath(), name, suffix, false};
        }
    }
    QCollator collator;
    collator.setNumericMode(true);
    collator.setCaseSensitivity(Qt::CaseInsensitive);
    std::sort(out.begin(), out.end(), [&](const Entry &a, const Entry &b) {
        if (a.folder != b.folder)
            return a.folder;
        if (a.suffix != b.suffix)
            return a.suffix < b.suffix;
        return collator.compare(a.name, b.name) < 0;
    });
    return out;
}

} // namespace

FileTree::FileTree(QWidget *parent)
    : QWidget(parent), m_filter(new QLineEdit), m_tree(new QTreeWidget)
{
    m_filter->setPlaceholderText(tr("Filter files…"));
    m_filter->setClearButtonEnabled(true);
    m_tree->setHeaderHidden(true);
    m_tree->setFrameShape(QFrame::NoFrame);
    m_tree->setIndentation(16);
    m_tree->setExpandsOnDoubleClick(false);
    m_tree->setContextMenuPolicy(Qt::CustomContextMenu);
    m_tree->installEventFilter(this);

    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    auto *filterBox = new QVBoxLayout;
    filterBox->setContentsMargins(8, 8, 8, 8);
    filterBox->addWidget(m_filter);
    layout->addLayout(filterBox);
    layout->addWidget(m_tree);

    m_filterTimer.setSingleShot(true);
    m_filterTimer.setInterval(150);
    connect(m_filter, &QLineEdit::textChanged, &m_filterTimer, qOverload<>(&QTimer::start));
    connect(&m_filterTimer, &QTimer::timeout, this, &FileTree::refresh);

    connect(m_tree, &QTreeWidget::itemClicked, this, &FileTree::activate);
    connect(m_tree, &QTreeWidget::customContextMenuRequested, this, &FileTree::showMenu);
    connect(m_tree, &QTreeWidget::itemExpanded, this, [this](QTreeWidgetItem *item) {
        if (m_rebuilding)
            return;
        const QString path = item->data(0, kPath).toString();
        if (m_filter->text().trimmed().isEmpty())
            m_expanded.insert(path);
        if (item->childCount() == 0)
            addChildren(item, path);
    });
    connect(m_tree, &QTreeWidget::itemCollapsed, this, [this](QTreeWidgetItem *item) {
        if (!m_rebuilding && m_filter->text().trimmed().isEmpty())
            m_expanded.remove(item->data(0, kPath).toString());
    });
}

void FileTree::setRoot(const QString &path, const QStringList &expandedFolders)
{
    m_root = path;
    m_expanded.clear();
    for (const QString &relative : expandedFolders)
        m_expanded.insert(QDir::cleanPath(QDir(path).filePath(relative)));
    m_filter->clear();
    m_tree->clear();
    refresh();
}

void FileTree::refresh()
{
    m_filterTimer.stop();
    const QString selected = selectedPath();
    const int scroll = m_tree->verticalScrollBar()->value();
    const QString query = m_filter->text().trimmed();

    m_rebuilding = true;
    m_tree->setUpdatesEnabled(false);
    m_tree->clear();
    if (!m_root.isEmpty()) {
        if (query.isEmpty())
            addChildren(m_tree->invisibleRootItem(), m_root);
        else
            addMatches(m_tree->invisibleRootItem(), m_root, query);
    }
    for (QTreeWidgetItemIterator it(m_tree); *it; ++it)
        if ((*it)->data(0, kPath).toString() == selected)
            m_tree->setCurrentItem(*it);
    m_tree->setUpdatesEnabled(true);
    m_tree->verticalScrollBar()->setValue(scroll);
    m_rebuilding = false;
}

QTreeWidgetItem *FileTree::makeItem(const QString &path, bool isFolder) const
{
    auto *item = new QTreeWidgetItem({QFileInfo(path).fileName()});
    item->setIcon(0, style()->standardIcon(isFolder ? QStyle::SP_DirIcon : QStyle::SP_FileIcon));
    item->setData(0, kPath, path);
    item->setData(0, kIsFolder, isFolder);
    item->setToolTip(0, QDir::toNativeSeparators(path));
    if (isFolder)
        item->setChildIndicatorPolicy(QTreeWidgetItem::ShowIndicator);
    return item;
}

void FileTree::addChildren(QTreeWidgetItem *parent, const QString &folder)
{
    const QList<Entry> entries = entriesOf(folder);
    for (const Entry &entry : entries) {
        QTreeWidgetItem *item = makeItem(entry.path, entry.folder);
        parent->addChild(item);
        if (entry.folder && m_expanded.contains(entry.path)) {
            addChildren(item, entry.path);
            item->setExpanded(true);
        }
    }
}

bool FileTree::addMatches(QTreeWidgetItem *parent, const QString &folder, const QString &query)
{
    bool any = false;
    const QList<Entry> entries = entriesOf(folder);
    for (const Entry &entry : entries) {
        QTreeWidgetItem *item = makeItem(entry.path, entry.folder);
        parent->addChild(item);
        const bool below = entry.folder && addMatches(item, entry.path, query);
        if (below)
            item->setExpanded(true);
        if (below || entry.name.contains(query, Qt::CaseInsensitive))
            any = true;
        else
            delete item;
    }
    return any;
}

QStringList FileTree::expandedFolders() const
{
    QStringList out;
    const QDir root(m_root);
    for (const QString &path : m_expanded)
        if (QFileInfo(path).isDir())
            out << root.relativeFilePath(path);
    out.sort();
    return out;
}

QString FileTree::selectedPath() const
{
    const QTreeWidgetItem *item = m_tree->currentItem();
    return item ? item->data(0, kPath).toString() : QString();
}

void FileTree::expandFolder(const QString &path)
{
    if (path != m_root)
        m_expanded.insert(path);
}

void FileTree::activate(QTreeWidgetItem *item)
{
    if (!item)
        return;
    if (item->data(0, kIsFolder).toBool())
        item->setExpanded(!item->isExpanded());
    else
        emit fileActivated(item->data(0, kPath).toString());
}

bool FileTree::eventFilter(QObject *watched, QEvent *event)
{
    if (watched == m_tree && event->type() == QEvent::KeyPress) {
        const int key = static_cast<QKeyEvent *>(event)->key();
        const QString path = selectedPath();
        if (key == Qt::Key_Return || key == Qt::Key_Enter) {
            activate(m_tree->currentItem());
            return true;
        }
        if (key == Qt::Key_F2 && !path.isEmpty()) {
            emit renameRequested(path);
            return true;
        }
        if (key == Qt::Key_Delete && !path.isEmpty()) {
            emit deleteRequested(path);
            return true;
        }
    }
    return QWidget::eventFilter(watched, event);
}

void FileTree::showMenu(const QPoint &position)
{
    if (m_root.isEmpty())
        return;
    // Keep paths, not items: the tree may be rebuilt while the menu is open.
    QString path;
    QString folder = m_root;
    if (QTreeWidgetItem *item = m_tree->itemAt(position)) {
        m_tree->setCurrentItem(item);
        path = item->data(0, kPath).toString();
        folder = item->data(0, kIsFolder).toBool() ? path : QFileInfo(path).path();
    }
    QMenu menu;
    menu.addAction(tr("New File…"), this, [&] { emit createRequested(folder, false); });
    menu.addAction(tr("New Folder…"), this, [&] { emit createRequested(folder, true); });
    if (!path.isEmpty()) {
        menu.addSeparator();
        menu.addAction(tr("Rename…"), this, [&] { emit renameRequested(path); });
        menu.addAction(tr("Delete…"), this, [&] { emit deleteRequested(path); });
    }
    menu.exec(m_tree->viewport()->mapToGlobal(position));
}
