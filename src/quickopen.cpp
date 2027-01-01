#include "quickopen.h"

#include "projectfiles.h"

#include <QDir>
#include <QKeyEvent>
#include <QLineEdit>
#include <QRegularExpression>
#include <QVBoxLayout>

#include <memory>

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

int commandScore(const QString &query, const QString &group, const QString &name)
{
    if (name.startsWith(query, Qt::CaseInsensitive))
        return 0;
    if (name.contains(query, Qt::CaseInsensitive))
        return 1;
    // Any order, so that "git commit" and "line move" find something.
    const QString all = group + u' ' + name;
    const QStringList words = query.split(u' ', Qt::SkipEmptyParts);
    if (std::all_of(words.cbegin(), words.cend(), [&](const QString &word) { return all.contains(word, Qt::CaseInsensitive); }))
        return 2;
    return hasInOrder(name, words.join(QString())) ? 3 : -1;
}

QuickOpen::QuickOpen(QWidget *window) : QFrame(window), m_query(new QLineEdit(this)), m_list(new PopupList(this))
{
    setObjectName(QStringLiteral("quickOpen"));
    setFrameShape(QFrame::StyledPanel);
    setAutoFillBackground(true);
    m_query->setPlaceholderText(tr("File name, :line, @symbol in this file, #symbol in the project or >command"));
    m_query->installEventFilter(this);
    connect(m_query, &QLineEdit::textChanged, this, &QuickOpen::filter);
    connect(m_list, &PopupList::activated, this, &QuickOpen::accept);
    m_askTimer.setSingleShot(true);
    m_askTimer.setInterval(150);
    connect(&m_askTimer, &QTimer::timeout, this, &QuickOpen::askProject);
    hide();
}

void QuickOpen::open(const QString &root, const QStringList &first, const QString &text)
{
    if (QWidget *focused = window()->focusWidget(); focused != m_query)
        m_focused = focused;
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
        m_query->setText(text);
    }
    m_mode = {};
    m_symbols.clear();
    ++m_request;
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
    const QChar mode = query.isEmpty() || !QStringView(u"@#>").contains(query[0]) ? QChar() : query[0];
    if (mode != m_mode) {
        m_mode = mode;
        m_symbols.clear();
        const int request = ++m_request;
        if (mode == u'>' && commands)
            m_commands = commands();
        if (mode == u'@' && fileSymbols)
            fileSymbols([this, request](const QList<Symbol> &symbols) {
                if (request != m_request)
                    return;
                m_symbols = symbols;
                filter();
            });
    }
    if (mode == u'>')
        return filterCommands(query.sliced(1).trimmed());
    if (!mode.isNull())
        return filterSymbols(query.sliced(1).trimmed());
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
    showRows(rows);
}

void QuickOpen::filterSymbols(const QString &query)
{
    if (m_mode == u'#' && !query.isEmpty())
        m_askTimer.start(); // what is there already is shown meanwhile
    struct Fitting { int id; int score; };
    QList<Fitting> fitting;
    for (int id = 0; id < m_symbols.size(); ++id)
        if (const int score = fileScore(query, m_symbols[id].name); score >= 0) {
            // Those of the project come before the ones of its libraries.
            const QString &path = m_symbols[id].path;
            fitting << Fitting{id, 2 * score + (!path.isEmpty() && !path.startsWith(m_root + u'/'))};
        }
    if (!query.isEmpty()) // otherwise in the order of the file
        std::stable_sort(fitting.begin(), fitting.end(), [](const Fitting &a, const Fitting &b) { return a.score < b.score; });
    QList<PopupList::Row> rows;
    for (const Fitting &f : std::as_const(fitting).first(qMin<qsizetype>(fitting.size(), kMaxRows))) {
        const Symbol &symbol = m_symbols[f.id];
        const QString place = symbol.path.isEmpty() || m_mode == u'@' ? symbol.container : QDir(m_root).relativeFilePath(symbol.path);
        rows << PopupList::Row{symbol.badge(), symbol.color(), (query.isEmpty() ? QString(2 * symbol.depth, u' ') : QString()) + symbol.name, place, f.id};
    }
    if (rows.isEmpty())
        rows << PopupList::Row{{}, {}, m_mode == u'#' && query.isEmpty() ? tr("Type a part of the name") : tr("No symbol found"), {}, -1};
    showRows(rows);
}

void QuickOpen::filterCommands(const QString &query)
{
    struct Fitting { int id; int score; };
    QList<Fitting> fitting;
    for (int id = 0; id < m_commands.size(); ++id) {
        const Command &command = m_commands[id];
        const int score = commandScore(query, command.group, command.name);
        if (score < 0)
            continue;
        // Those used last come first among the ones that fit equally well.
        const qsizetype last = m_lastCommands.indexOf(command.group + command.name);
        fitting << Fitting{id, 100 * (query.isEmpty() ? 0 : score) + int(last < 0 ? 99 : last)};
    }
    std::stable_sort(fitting.begin(), fitting.end(), [](const Fitting &a, const Fitting &b) { return a.score < b.score; });
    QList<PopupList::Row> rows; // all of them, to look around
    for (const Fitting &f : std::as_const(fitting)) {
        const Command &command = m_commands[f.id];
        rows << PopupList::Row{{}, {}, command.group.isEmpty() ? command.name : command.group + QStringLiteral(": ") + command.name,
                               command.keys, f.id};
    }
    if (rows.isEmpty())
        rows << PopupList::Row{{}, {}, tr("No command fits"), {}, -1};
    showRows(rows);
}

void QuickOpen::askProject()
{
    const QString query = m_query->text().trimmed().mid(1).trimmed();
    if (isHidden() || m_mode != u'#' || !projectSymbols || query.isEmpty())
        return;
    const int request = ++m_request;
    const auto fresh = std::make_shared<bool>(true);
    // Every language server of the project answers for itself.
    projectSymbols(query, [this, request, fresh](const QList<Symbol> &symbols) {
        if (request != m_request)
            return;
        if (std::exchange(*fresh, false))
            m_symbols.clear();
        m_symbols << symbols;
        m_askTimer.stop();
        const QString now = m_query->text().trimmed().mid(1).trimmed();
        filterSymbols(now);
        m_askTimer.stop(); // it was asked for just now
    });
}

void QuickOpen::showRows(const QList<PopupList::Row> &rows)
{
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
    if (m_mode == u'>') {
        if (id < 0 || id >= m_commands.size())
            return;
        const Command command = m_commands[id];
        const QString name = command.group + command.name;
        m_lastCommands.removeAll(name);
        m_lastCommands.prepend(name);
        m_lastCommands = m_lastCommands.mid(0, 20);
        hide();
        // Many commands are for what has the keyboard.
        if (m_focused)
            m_focused->setFocus();
        if (command.action)
            emit commandChosen(command.action);
        return;
    }
    if (!m_mode.isNull()) {
        if (id < 0 || id >= m_symbols.size())
            return;
        const Symbol symbol = m_symbols[id];
        hide();
        emit symbolChosen(symbol.path, symbol.position);
        return;
    }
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
