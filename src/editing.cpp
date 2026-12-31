#include "editing.h"

#include "highlighter.h"

#include <QTextBlock>
#include <QTextDocument>
#include <QTextLayout>

namespace Editing {

QPair<QTextBlock, QTextBlock> selectedLines(const QTextCursor &cursor)
{
    const QTextBlock first = cursor.document()->findBlock(cursor.selectionStart());
    QTextBlock last = cursor.document()->findBlock(cursor.selectionEnd());
    if (last != first && cursor.selectionEnd() == last.position())
        last = last.previous();
    return {first, last};
}

void newLine(QTextCursor &cursor, const Settings::Editor &settings)
{
    cursor.beginEditBlock();
    cursor.removeSelectedText();
    QString indent;
    QString closing;
    if (settings.autoIndent) {
        const QString line = cursor.block().text();
        const QString before = line.left(cursor.positionInBlock());
        while (indent.size() < before.size() && (before[indent.size()] == u' ' || before[indent.size()] == u'\t'))
            indent += before[indent.size()];
        const QString trimmed = before.trimmed();
        const qsizetype pair = trimmed.isEmpty() ? -1 : QStringView(u"{([").indexOf(trimmed.back());
        if (pair >= 0) {
            const QString after = line.mid(cursor.positionInBlock()).trimmed();
            // Between a pair of brackets, put the closing one on its own line.
            if (!after.isEmpty() && after[0] == QStringView(u"})]")[pair])
                closing = u'\n' + indent;
            indent += settings.insertSpaces ? QString(settings.tabWidth, u' ') : QStringLiteral("\t");
        }
    }
    cursor.insertText(u'\n' + indent);
    const int position = cursor.position();
    cursor.insertText(closing);
    cursor.setPosition(position);
    cursor.endEditBlock();
}

void insertIndent(QTextCursor &cursor, const Settings::Editor &settings)
{
    if (!settings.insertSpaces) {
        cursor.insertText(QStringLiteral("\t"));
        return;
    }
    const int start = cursor.selectionStart();
    const int column = start - cursor.document()->findBlock(start).position();
    cursor.insertText(QString(settings.tabWidth - column % settings.tabWidth, u' '));
}

void duplicateLines(QTextCursor &cursor)
{
    const auto [first, last] = selectedLines(cursor);
    const int anchor = cursor.anchor(), position = cursor.position();
    QTextCursor edit(cursor.document());
    edit.setPosition(first.position());
    const int end = last.position() + last.length() - 1;
    edit.setPosition(end, QTextCursor::KeepAnchor);
    const QString text = edit.selectedText();
    edit.setPosition(end);
    edit.insertText(QChar(QChar::ParagraphSeparator) + text);
    // The cursor goes along to the copy.
    const int moved = int(text.size()) + 1;
    cursor.setPosition(anchor + moved);
    cursor.setPosition(position + moved, QTextCursor::KeepAnchor);
}

bool moveLines(QTextCursor &cursor, bool down)
{
    const auto [first, last] = selectedLines(cursor);
    const QTextBlock other = down ? last.next() : first.previous();
    if (!other.isValid())
        return false;
    const int anchor = cursor.anchor(), position = cursor.position();
    const QString text = other.text();
    const int moved = down ? other.length() : -other.length();
    const int start = first.position();
    // The line next to them goes to their other side.
    QTextCursor edit(cursor.document());
    edit.beginEditBlock();
    if (down) {
        edit.setPosition(other.position() - 1);
        edit.setPosition(other.position() + int(text.size()), QTextCursor::KeepAnchor);
        edit.removeSelectedText();
        edit.setPosition(start);
        edit.insertText(text + u'\n');
    } else {
        const int end = last.position() + last.length() - 1;
        edit.setPosition(end);
        edit.insertText(u'\n' + text);
        edit.setPosition(other.position());
        edit.setPosition(start, QTextCursor::KeepAnchor);
        edit.removeSelectedText();
    }
    edit.endEditBlock();
    const int max = cursor.document()->characterCount() - 1;
    cursor.setPosition(qBound(0, anchor + moved, max));
    cursor.setPosition(qBound(0, position + moved, max), QTextCursor::KeepAnchor);
    return true;
}

void deleteLines(QTextCursor &cursor)
{
    const auto [first, last] = selectedLines(cursor);
    const int column = cursor.positionInBlock();
    int start = first.position(), end = last.position() + last.length();
    if (!last.next().isValid()) { // the line break before it goes instead
        --end;
        start = qMax(0, start - 1);
    }
    cursor.setPosition(start);
    cursor.setPosition(end, QTextCursor::KeepAnchor);
    cursor.removeSelectedText();
    const QTextBlock block = cursor.block();
    cursor.setPosition(block.position() + qMin(column, block.length() - 1));
}

QString expressionAt(const QString &line, int column)
{
    const auto isWord = [](QChar c) { return c.isLetterOrNumber() || c == u'_' || c == u'$'; };
    if (column < 0 || column >= line.size() || !isWord(line[column]))
        return {};
    qsizetype start = column, end = column;
    while (end < line.size() && isWord(line[end]))
        ++end;
    while (true) {
        while (start > 0 && isWord(line[start - 1]))
            --start;
        const QStringView before = QStringView(line).first(start);
        const qsizetype joint = before.endsWith(u"?.") || before.endsWith(u"->") || before.endsWith(u"::") ? 2 : before.endsWith(u'.') ? 1 : 0;
        if (!joint || start - joint <= 0 || !isWord(line[start - joint - 1]))
            break;
        start -= joint;
    }
    return line[start].isDigit() ? QString() : line.sliced(start, end - start);
}

int tokenAt(const QTextBlock &block, int column)
{
    const QList<QTextLayout::FormatRange> formats = block.layout()->formats();
    for (const QTextLayout::FormatRange &range : formats)
        if (column >= range.start && column < range.start + range.length && range.format.hasProperty(Highlighter::TokenProperty))
            return range.format.intProperty(Highlighter::TokenProperty);
    return -1;
}

int matchingBracket(const QTextDocument *document, int position)
{
    constexpr QStringView open = u"([{", close = u")]}";
    constexpr int maxLines = 5000; // this runs whenever the cursor moves
    QTextBlock block = document->findBlock(position);
    if (!block.isValid())
        return -1;
    int column = position - block.position();
    QString text = block.text();
    if (column >= text.size())
        return -1;
    const bool forward = open.contains(text[column]);
    const qsizetype kind = (forward ? open : close).indexOf(text[column]);
    if (kind < 0)
        return -1;
    const QChar same = text[column], other = (forward ? close : open)[kind];
    const auto isCode = [](const QTextBlock &b, int c) {
        const int token = tokenAt(b, c);
        return token != Highlighter::String && token != Highlighter::Comment;
    };
    const bool code = isCode(block, column);
    int depth = 0;
    for (int lines = 0; lines < maxLines; ++lines) {
        for (; column >= 0 && column < text.size(); column += forward ? 1 : -1) {
            const QChar c = text[column];
            if ((c != same && c != other) || isCode(block, column) != code)
                continue;
            depth += c == same ? 1 : -1;
            if (depth == 0)
                return block.position() + column;
        }
        block = forward ? block.next() : block.previous();
        if (!block.isValid())
            return -1;
        text = block.text();
        column = forward ? 0 : int(text.size()) - 1;
    }
    return -1;
}

namespace {

// The bracket at the end of a line whose partner is on a later one, or -1.
int openBracket(const QTextBlock &block)
{
    const QString text = block.text();
    qsizetype last = text.size() - 1;
    while (last >= 0 && (text[last].isSpace() || tokenAt(block, int(last)) == Highlighter::Comment))
        --last;
    return last >= 0 && QStringView(u"([{").contains(text[last]) && tokenAt(block, int(last)) != Highlighter::String ? int(last) : -1;
}

QTextBlock nextWithText(QTextBlock block)
{
    do
        block = block.next();
    while (block.isValid() && block.text().trimmed().isEmpty());
    return block;
}

} // namespace

bool startsFold(const QTextBlock &block, int tabWidth)
{
    const int columns = leadingColumns(block.text(), tabWidth);
    if (columns < 0)
        return false;
    const QTextBlock next = nextWithText(block);
    if (!next.isValid())
        return false;
    if (leadingColumns(next.text(), tabWidth) > columns)
        return true;
    // Such as a namespace, whose contents are not indented.
    return openBracket(block) >= 0 && !QStringView(u")]}").contains(next.text().trimmed()[0]);
}

QTextBlock foldEnd(const QTextBlock &block, int tabWidth)
{
    if (!startsFold(block, tabWidth))
        return {};
    if (const int bracket = openBracket(block); bracket >= 0) {
        const int other = matchingBracket(block.document(), block.position() + bracket);
        // The line with the closing bracket stays.
        if (other >= 0) {
            const QTextBlock end = block.document()->findBlock(other).previous();
            return end == block ? QTextBlock() : end;
        }
    }
    const int columns = leadingColumns(block.text(), tabWidth);
    QTextBlock end;
    for (QTextBlock next = nextWithText(block); next.isValid() && leadingColumns(next.text(), tabWidth) > columns; next = nextWithText(next))
        end = next;
    return end;
}

int leadingColumns(const QString &text, int tabWidth)
{
    int columns = 0;
    for (const QChar c : text) {
        if (c == u' ')
            ++columns;
        else if (c == u'\t')
            columns += tabWidth - columns % tabWidth;
        else
            return columns;
    }
    return -1;
}

} // namespace Editing
