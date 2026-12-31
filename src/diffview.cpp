#include "diffview.h"

#include "settings.h"

#include <QCoreApplication>
#include <QKeyEvent>
#include <QRegularExpression>
#include <QScrollBar>
#include <QTextBlock>

namespace {
constexpr qsizetype kMaxLines = 20000;
}

QList<DiffLine> DiffLine::parse(const QString &diff)
{
    static const QRegularExpression hunk(QStringLiteral("^@@ -\\d+(?:,(\\d+))? \\+(\\d+)(?:,(\\d+))? @@ ?(.*)$"));
    QList<DiffLine> out, notes;
    // The counts of a hunk tell its lines from the headers of the next file, which look alike.
    int removed = 0, added = 0, line = 0;
    for (QString text : diff.split(u'\n')) {
        if (text.endsWith(u'\r'))
            text.chop(1);
        const QChar first = text.isEmpty() ? u' ' : text[0]; // some tools drop the space of empty lines
        if (removed > 0 || added > 0) {
            if (first == u'-') {
                out << DiffLine{Removed, text, line, {}};
                --removed;
            } else if (first == u'+') {
                out << DiffLine{Added, text, line++, {}};
                --added;
            } else if (first == u' ') {
                out << DiffLine{Same, text, line++, {}};
                --removed;
                --added;
            } else {
                out << DiffLine{Note, text.mid(2), -1, {}}; // "\ No newline at end of file"
            }
        } else if (const auto match = hunk.match(text); match.hasMatch()) {
            removed = match.capturedView(1).isEmpty() ? 1 : match.captured(1).toInt();
            added = match.capturedView(3).isEmpty() ? 1 : match.captured(3).toInt();
            line = qMax(0, match.captured(2).toInt() - 1);
            out << DiffLine{Hunk, QStringLiteral("@@ %1 @@ %2").arg(line + 1).arg(match.captured(4)).trimmed(), line, {}};
        } else if (first == u'\\') {
            out << DiffLine{Note, text.mid(2), -1, {}};
        } else if (!text.isEmpty() && !text.startsWith(u"diff --git ") && !text.startsWith(u"index ")
                   && !text.startsWith(u"--- ") && !text.startsWith(u"+++ ")) {
            notes << DiffLine{Note, text, -1, {}};
        }
        if (out.size() >= kMaxLines) {
            out << DiffLine{Note, QCoreApplication::translate("DiffLine", "There is more, which is not shown."), -1, {}};
            break;
        }
    }
    return notes + out;
}

QList<DiffLine> DiffLine::parsePatch(const QString &patch)
{
    QList<DiffLine> out;
    static const QRegularExpression start(QStringLiteral("^diff --git .*$"), QRegularExpression::MultilineOption);
    QList<qsizetype> starts;
    for (auto it = start.globalMatch(patch); it.hasNext();)
        starts << it.next().capturedStart();
    const QString message = patch.left(starts.isEmpty() ? patch.size() : starts.first()).trimmed();
    for (const QString &line : message.split(u'\n'))
        out << DiffLine{Note, line, -1, {}};
    for (qsizetype i = 0; i < starts.size() && out.size() < kMaxLines; ++i) {
        const QString part = patch.mid(starts[i], i + 1 < starts.size() ? starts[i + 1] - starts[i] : -1);
        static const QRegularExpression name(QStringLiteral("^(?:\\+\\+\\+ b/|rename to |Binary files .* and b/)(.*?)(?: differ)?\\t?$"), QRegularExpression::MultilineOption);
        static const QRegularExpression removed(QStringLiteral("^(?:--- a/|Binary files a/)(.*?)(?: and /dev/null differ)?\\t?$"), QRegularExpression::MultilineOption);
        const QString header = part.left(part.indexOf(QStringLiteral("\n@@ ")));
        auto match = name.match(header);
        if (!match.hasMatch())
            match = removed.match(header);
        // An empty file has neither.
        const QString file = match.hasMatch() ? match.captured(1) : header.section(u'\n', 0, 0).section(QStringLiteral(" b/"), -1);
        out << DiffLine{Note, {}, -1, {}} << DiffLine{File, file, 0, file};
        for (DiffLine line : parse(part)) {
            line.file = file;
            out << line;
        }
    }
    return out;
}

DiffView::DiffView(QWidget *parent) : QPlainTextEdit(parent)
{
    setObjectName(QStringLiteral("diff"));
    setReadOnly(true);
    setTextInteractionFlags(Qt::TextSelectableByMouse | Qt::TextSelectableByKeyboard);
    setFrameShape(QFrame::NoFrame);
    setLineWrapMode(QPlainTextEdit::NoWrap);
}

void DiffView::setPath(const QString &path)
{
    if (path == m_path)
        return;
    m_path = path;
    m_diff.clear();
    m_lines.clear();
    m_root.clear();
    clear();
}

void DiffView::setPatch(const QString &patch, const QString &root)
{
    m_diff = patch;
    m_root = root;
    m_lines = DiffLine::parsePatch(patch);
    showLines();
    verticalScrollBar()->setValue(0);
}

void DiffView::setDiff(const QString &diff)
{
    if (diff == m_diff && !m_lines.isEmpty())
        return;
    m_diff = diff;
    m_lines = DiffLine::parse(diff);
    if (m_lines.isEmpty())
        m_lines << DiffLine{DiffLine::Note, tr("There are no changes to show."), -1, {}};
    showLines();
}

void DiffView::showLines()
{
    setFont(Settings::editor().font);

    const int scrolled = verticalScrollBar()->value();
    clear();
    QTextCursor cursor(document());
    cursor.beginEditBlock();
    for (qsizetype i = 0; i < m_lines.size(); ++i) {
        // Transparent, so that they suit light and dark colors.
        QTextBlockFormat block;
        QTextCharFormat text;
        switch (m_lines[i].kind) {
        case DiffLine::Added: block.setBackground(QColor(46, 194, 126, 60)); break;
        case DiffLine::Removed: block.setBackground(QColor(224, 27, 36, 55)); break;
        case DiffLine::Hunk: block.setBackground(QColor(53, 132, 228, 40)); break;
        case DiffLine::Note: text.setForeground(palette().placeholderText()); break;
        case DiffLine::File: text.setFontWeight(QFont::Bold); break;
        case DiffLine::Same: break;
        }
        if (i == 0)
            cursor.setBlockFormat(block);
        else
            cursor.insertBlock(block, text);
        cursor.insertText(m_lines[i].text, text);
    }
    cursor.endEditBlock();
    moveCursor(QTextCursor::Start);
    verticalScrollBar()->setValue(scrolled);
}

void DiffView::activate()
{
    const DiffLine line = m_lines.value(textCursor().blockNumber(), DiffLine{DiffLine::Note, {}, -1, {}});
    if (line.line >= 0)
        emit lineActivated(line.file.isEmpty() ? m_path : m_root + u'/' + line.file, {0, line.line});
}

void DiffView::mouseDoubleClickEvent(QMouseEvent *event)
{
    setTextCursor(cursorForPosition(event->position().toPoint()));
    activate();
}

void DiffView::keyPressEvent(QKeyEvent *event)
{
    if (event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter)
        activate();
    else
        QPlainTextEdit::keyPressEvent(event);
}
