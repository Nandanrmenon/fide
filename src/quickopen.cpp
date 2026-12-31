#include "quickopen.h"

#include "popuplist.h"
#include "projectfiles.h"

#include <QDir>
#include <QKeyEvent>
#include <QLineEdit>
#include <QRegularExpression>
#include <QVBoxLayout>

namespace {

constexpr int kMaxRows = 100;
constexpr int kMargin = 6;

bool hasInOrder(const QString &text, const QString &letters)
{
    qsizetype at = 0;
    for (const QChar c : letters) {
        at = text.indexOf(c, at, Qt::CaseInsensitive);
        if (at < 0)
            return false;
        ++at;
    }
    return true;
}

} // namespace

int fileScore(const QString &query, const QString &path)
{
    const QString name = path.section(u'/', -1);
    if (name.startsWith(query, Qt::CaseInsensitive))
        return 0;
    if (name.contains(query, Qt::CaseInsensitive))
        return 1;
    if (path.contains(query, Qt::CaseInsensitive))
        return 2;
    if (hasInOrder(name, query))
        return 3;
    return hasInOrder(path, query) ? 4 : -1;
}

QuickOpen::QuickOpen(QWidget *window) : QFrame(window), m_query(new QLineEdit(this)), m_list(new PopupList(this))
{
    setObjectName(QStringLiteral("quickOpen"));
    setFrameShape(QFrame::StyledPanel);
    setAutoFillBackground(true);
    m_query->setPlaceholderText(tr("File name, or :line"));
    m_query->installEventFilter(this);
    connect(m_query, &QLineEdit::textChanged, this, &QuickOpen::filter);
    connect(m_list, &PopupList::activated, this, &QuickOpen::accept);
    hide();
}

void QuickOpen::open(const QString &root, const QStringList &first)
{
    m_root = root;
    m_files.clear();
    const QDir dir(root);
    if (!root.isEmpty()) {
        for (const QString &path : first)
            m_files << dir.relativeFilePath(path);
        for (const QString &path : projectFiles(root))
            m_files << dir.relativeFilePath(path);
        m_files.removeDuplicates();
    }
    {
        const QSignalBlocker blocker(m_query);
        m_query->clear();
    }
    filter();
    show();
    raise();
    m_query->setFocus();
}

void QuickOpen::filter()
{
    static const QRegularExpression withLine(QStringLiteral("^(.*?):(\\d*)$"));
    QString query = m_query->text().trimmed();
    m_line = -1;
    bool lineOnly = false;
    if (const auto match = withLine.match(query); match.hasMatch()) {
        query = match.captured(1).trimmed();
        m_line = match.captured(2).toInt() - 1;
        lineOnly = query.isEmpty();
    }
    query.replace(u'\\', u'/');
    query.remove(u' ');

    struct Found { int id; int score; qsizetype length; };
    QList<Found> found;
    for (int id = 0; id < m_files.size() && !lineOnly; ++id)
        if (const int score = fileScore(query, m_files[id]); score >= 0)
            found << Found{id, score, query.isEmpty() ? 0 : m_files[id].size()};
    std::stable_sort(found.begin(), found.end(), [](const Found &a, const Found &b) {
        return a.score != b.score ? a.score < b.score : a.length < b.length;
    });
    QList<PopupList::Row> rows;
    for (const Found &f : std::as_const(found).first(qMin<qsizetype>(found.size(), kMaxRows)))
        rows << PopupList::Row{{}, {}, m_files[f.id].section(u'/', -1), m_files[f.id].section(u'/', 0, -2), f.id};
    if (rows.isEmpty())
        rows << PopupList::Row{{}, {}, !lineOnly ? tr("No file fits") : m_line < 0 ? tr("Type a line number")
                                                                                 : tr("Go to line %1").arg(m_line + 1), {}, -1};
    m_list->setFooter({});
    m_list->setRows(rows);
    m_query->setGeometry(kMargin, kMargin, m_list->width(), m_query->sizeHint().height());
    m_list->move(kMargin, m_query->geometry().bottom() + kMargin);
    m_list->show();
    resize(m_list->width() + 2 * kMargin, m_list->geometry().bottom() + 1 + kMargin);
    move(qMax(0, (parentWidget()->width() - width()) / 2), 60);
}

void QuickOpen::accept(int id)
{
    if (id < 0 && m_line < 0)
        return;
    if (id < 0 && !m_query->text().trimmed().startsWith(u':'))
        return;
    hide();
    emit chosen(id < 0 ? QString() : QDir::cleanPath(QDir(m_root).filePath(m_files[id])), m_line);
}

bool QuickOpen::eventFilter(QObject *watched, QEvent *event)
{
    if (event->type() == QEvent::FocusOut) {
        hide();
    } else if (event->type() == QEvent::KeyPress) {
        switch (static_cast<QKeyEvent *>(event)->key()) {
        case Qt::Key_Down: m_list->move(1); return true;
        case Qt::Key_Up: m_list->move(-1); return true;
        case Qt::Key_PageDown: m_list->move(8); return true;
        case Qt::Key_PageUp: m_list->move(-8); return true;
        case Qt::Key_Return:
        case Qt::Key_Enter: accept(m_list->currentId()); return true;
        case Qt::Key_Escape:
            hide();
            emit chosen({}, -1); // gives the focus back
            return true;
        default: break;
        }
    }
    return QFrame::eventFilter(watched, event);
}
