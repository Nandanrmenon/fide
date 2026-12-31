#include "codeeditor.h"

#include "highlighter.h"
#include "markdown.h"

#include <QFileInfo>
#include <QKeyEvent>
#include <QPainter>
#include <QTextBlock>

namespace {

class Gutter : public QWidget
{
public:
    explicit Gutter(CodeEditor *editor) : QWidget(editor), m_editor(editor) { }
    QSize sizeHint() const override { return {m_editor->gutterWidth(), 0}; }

protected:
    void paintEvent(QPaintEvent *event) override { m_editor->paintGutter(event); }

private:
    CodeEditor *m_editor;
};

QColor withAlpha(QColor color, qreal alpha)
{
    color.setAlphaF(float(alpha));
    return color;
}

} // namespace

CodeEditor::CodeEditor(const QString &path, QWidget *parent)
    : QPlainTextEdit(parent), m_path(path), m_language(Languages::forFile(path)),
      m_highlighter(new Highlighter(document(), m_language)),
      m_gutter(new Gutter(this))
{
    setFrameShape(QFrame::NoFrame);
    setLineWrapMode(isMarkdown() ? QPlainTextEdit::WidgetWidth : QPlainTextEdit::NoWrap);
    connect(this, &QPlainTextEdit::blockCountChanged, this, &CodeEditor::layoutGutter);
    connect(this, &QPlainTextEdit::cursorPositionChanged, this, &CodeEditor::updateSelections);
    connect(this, &QPlainTextEdit::updateRequest, this, [this](const QRect &rect, int dy) {
        if (dy)
            m_gutter->scroll(0, dy);
        else
            m_gutter->update(0, rect.y(), m_gutter->width(), rect.height());
    });
    updateColors();
    applySettings(Settings::editor());
}

void CodeEditor::reloadLanguage()
{
    m_language = Languages::forFile(m_path);
    delete m_highlighter;
    m_highlighter = new Highlighter(document(), m_language);
    updateColors();
}

bool CodeEditor::load(QString *error)
{
    if (!TextFile::load(m_path, &m_file, error))
        return false;
    setPlainText(m_file.text);
    m_file.text.clear();
    document()->setModified(false);
    return true;
}

bool CodeEditor::save(QString *error)
{
    m_file.text = text();
    const bool saved = m_file.save(m_path, error);
    m_file.text.clear();
    if (!saved)
        return false;
    m_disk = Disk::Same;
    document()->setModified(false);
    return true;
}

CodeEditor::Disk CodeEditor::checkDisk()
{
    if (!QFileInfo::exists(m_path))
        return m_disk = Disk::Gone;
    TextFile file;
    QString error;
    const bool isText = TextFile::load(m_path, &file, &error);
    if (file.checksum.isEmpty()) // it cannot be read, perhaps only for now
        return m_disk;
    if (file.checksum == m_file.checksum)
        return m_disk = Disk::Same;
    if (!isText || file.text != text())
        return m_disk = Disk::Changed;
    // Another program wrote the same text.
    file.text.clear();
    m_file = file;
    document()->setModified(false);
    return m_disk = Disk::Same;
}

bool CodeEditor::reload(QString *error)
{
    TextFile file;
    if (!TextFile::load(m_path, &file, error))
        return false;
    // Only the part that differs is replaced, so that the cursor and the marks stay in place.
    const QString old = text();
    const qsizetype shorter = qMin(old.size(), file.text.size());
    qsizetype start = 0;
    while (start < shorter && old[start] == file.text[start])
        ++start;
    qsizetype end = 0;
    while (end < shorter - start && old[old.size() - 1 - end] == file.text[file.text.size() - 1 - end])
        ++end;
    if (old != file.text) {
        // Half of a character that takes two would become a replacement character.
        while (start > 0 && old[start - 1].isHighSurrogate())
            --start;
        while (end > 0 && old[old.size() - end].isLowSurrogate())
            --end;
        QTextCursor cursor(document());
        cursor.setPosition(int(start));
        cursor.setPosition(int(old.size() - end), QTextCursor::KeepAnchor);
        cursor.insertText(file.text.mid(start, file.text.size() - end - start));
    }
    file.text.clear();
    m_file = file;
    m_disk = Disk::Same;
    document()->setModified(false);
    return true;
}

void CodeEditor::keepText()
{
    TextFile file;
    QString error;
    TextFile::load(m_path, &file, &error);
    m_file.checksum = file.checksum;
    m_disk = Disk::Same;
    document()->setModified(true);
}

QString CodeEditor::text() const
{
    QString raw = document()->toRawText();
    raw.replace(QChar::ParagraphSeparator, u'\n');
    raw.replace(QChar::LineSeparator, u'\n');
    return raw;
}

QPoint CodeEditor::cursorPosition() const
{
    const QTextCursor cursor = textCursor();
    return {cursor.positionInBlock(), cursor.blockNumber()};
}

void CodeEditor::setCursorPosition(QPoint position)
{
    QTextCursor cursor(document());
    cursor.setPosition(positionAt(position));
    setTextCursor(cursor);
    centerCursor();
}

int CodeEditor::positionAt(QPoint point) const
{
    const QTextBlock block = document()->findBlockByNumber(point.y());
    if (!block.isValid())
        return point.y() < 0 ? 0 : document()->characterCount() - 1;
    return block.position() + qBound(0, point.x(), block.length() - 1);
}

QPoint CodeEditor::pointAt(int position) const
{
    const QTextBlock block = document()->findBlock(position);
    return {position - block.position(), block.blockNumber()};
}

void CodeEditor::applySettings(const Settings::Editor &settings)
{
    m_settings = settings;
    setFont(settings.font);
    setTabStopDistance(QFontMetricsF(settings.font).horizontalAdvance(u' ') * settings.tabWidth);
    layoutGutter();
    updateSelections();
    viewport()->update();
}

// ---- Editing ----

bool CodeEditor::event(QEvent *event)
{
    // In Markdown these win over the menus, where Ctrl+B is the sidebar.
    if (event->type() == QEvent::ShortcutOverride && handleMarkdownKey(static_cast<QKeyEvent *>(event), false)) {
        event->accept();
        return true;
    }
    return QPlainTextEdit::event(event);
}

bool CodeEditor::handleMarkdownKey(const QKeyEvent *event, bool apply)
{
    if (!isMarkdown() || event->modifiers() != Qt::ControlModifier)
        return false;
    switch (event->key()) {
    case Qt::Key_B:
        if (apply)
            Markdown::toggleInline(this, QStringLiteral("**"));
        return true;
    case Qt::Key_I:
        if (apply)
            Markdown::toggleInline(this, QStringLiteral("_"));
        return true;
    case Qt::Key_K:
        if (apply)
            Markdown::insertLink(this);
        return true;
    default:
        return false;
    }
}

void CodeEditor::keyPressEvent(QKeyEvent *event)
{
    const int revision = document()->revision();
    if (!handleEditingKey(event))
        QPlainTextEdit::keyPressEvent(event);
    if (document()->revision() != revision)
        emit typed();
}

void CodeEditor::inputMethodEvent(QInputMethodEvent *event)
{
    QPlainTextEdit::inputMethodEvent(event);
    if (!event->commitString().isEmpty())
        emit typed();
}

bool CodeEditor::handleEditingKey(QKeyEvent *event)
{
    if (handleMarkdownKey(event, true))
        return true;
    const bool plain = !(event->modifiers() & ~(Qt::ShiftModifier | Qt::KeypadModifier));
    if (plain && (event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter)) {
        if (isMarkdown() && event->modifiers() != Qt::ShiftModifier && Markdown::newLine(this))
            return true;
        newLine(); // also for Shift+Enter, which would insert a soft line break
        return true;
    }
    if (plain && event->key() == Qt::Key_Backtab) {
        indentSelection(false);
        return true;
    }
    if (event->modifiers() == Qt::NoModifier && event->key() == Qt::Key_Tab) {
        const QTextCursor c = textCursor();
        const auto blockAt = [this](int pos) { return document()->findBlock(pos); };
        if (blockAt(c.selectionStart()) != blockAt(c.selectionEnd()))
            indentSelection(true);
        else
            insertIndent();
        return true;
    }
    return false;
}

void CodeEditor::newLine()
{
    QTextCursor cursor = textCursor();
    cursor.beginEditBlock();
    cursor.removeSelectedText();
    QString indent;
    QString closing;
    if (m_settings.autoIndent) {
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
            indent += m_settings.insertSpaces ? QString(m_settings.tabWidth, u' ') : QStringLiteral("\t");
        }
    }
    cursor.insertText(u'\n' + indent);
    const int position = cursor.position();
    cursor.insertText(closing);
    cursor.setPosition(position);
    cursor.endEditBlock();
    setTextCursor(cursor);
    ensureCursorVisible();
}

void CodeEditor::insertIndent()
{
    QTextCursor cursor = textCursor();
    if (!m_settings.insertSpaces) {
        cursor.insertText(QStringLiteral("\t"));
    } else {
        const int column = cursor.selectionStart() - document()->findBlock(cursor.selectionStart()).position();
        cursor.insertText(QString(m_settings.tabWidth - column % m_settings.tabWidth, u' '));
    }
    ensureCursorVisible();
}

void CodeEditor::indentSelection(bool indent)
{
    QTextCursor cursor = textCursor();
    QTextBlock block = document()->findBlock(cursor.selectionStart());
    QTextBlock last = document()->findBlock(cursor.selectionEnd());
    // A selection ending at the start of a line does not include that line.
    if (last != block && cursor.selectionEnd() == last.position())
        last = last.previous();
    const int lastNumber = last.blockNumber();

    cursor.beginEditBlock();
    for (; block.isValid() && block.blockNumber() <= lastNumber; block = block.next()) {
        QTextCursor edit(block);
        const QString text = block.text();
        if (indent) {
            if (!text.isEmpty())
                edit.insertText(m_settings.insertSpaces ? QString(m_settings.tabWidth, u' ') : QStringLiteral("\t"));
        } else {
            int remove = text.startsWith(u'\t') ? 1 : 0;
            if (!remove)
                while (remove < m_settings.tabWidth && remove < text.size() && text[remove] == u' ')
                    ++remove;
            edit.movePosition(QTextCursor::Right, QTextCursor::KeepAnchor, remove);
            edit.removeSelectedText();
        }
    }
    cursor.endEditBlock();
}

void CodeEditor::applyEdits(const QJsonArray &edits)
{
    struct Edit { int start, end; QString text; };
    QList<Edit> list;
    for (const QJsonValue &edit : edits)
        list << Edit{positionAt(Lsp::toPoint(edit[u"range"][u"start"])),
                     positionAt(Lsp::toPoint(edit[u"range"][u"end"])), edit[u"newText"].toString()};
    // From the bottom up, so earlier positions stay valid. Insertions at the same place
    // are applied last to first, which leaves them in the order they were given.
    std::reverse(list.begin(), list.end());
    std::stable_sort(list.begin(), list.end(), [](const Edit &a, const Edit &b) { return a.start > b.start; });

    QTextCursor cursor(document());
    cursor.beginEditBlock();
    for (const Edit &edit : std::as_const(list)) {
        cursor.setPosition(edit.start);
        cursor.setPosition(edit.end, QTextCursor::KeepAnchor);
        cursor.insertText(edit.text);
    }
    cursor.endEditBlock();
}

void CodeEditor::toggleComment()
{
    const QString marker = m_language->lineComment;
    if (marker.isEmpty())
        return;

    QTextCursor cursor = textCursor();
    const QTextBlock first = document()->findBlock(cursor.selectionStart());
    QTextBlock last = document()->findBlock(cursor.selectionEnd());
    if (last != first && cursor.selectionEnd() == last.position())
        last = last.previous();

    QList<QTextBlock> blocks;
    bool allCommented = true;
    for (QTextBlock block = first; block.isValid(); block = block.next()) {
        if (const QString text = block.text().trimmed(); !text.isEmpty()) {
            blocks << block;
            allCommented = allCommented && text.startsWith(marker);
        }
        if (block == last)
            break;
    }
    cursor.beginEditBlock();
    for (const QTextBlock &block : std::as_const(blocks)) {
        QTextCursor edit(block);
        if (allCommented) {
            const QString text = block.text();
            const qsizetype at = text.indexOf(marker);
            const bool space = text.mid(at + marker.size()).startsWith(u' ');
            edit.setPosition(block.position() + int(at));
            edit.movePosition(QTextCursor::Right, QTextCursor::KeepAnchor, int(marker.size()) + space);
            edit.removeSelectedText();
        } else {
            edit.insertText(marker + u' ');
        }
    }
    cursor.endEditBlock();
}

void CodeEditor::setSearchMatches(const QList<QPair<int, int>> &matches)
{
    m_matches.clear();
    for (const auto &[start, length] : matches) {
        QTextCursor cursor(document());
        cursor.setPosition(start);
        cursor.setPosition(start + length, QTextCursor::KeepAnchor);
        m_matches << cursor;
    }
    updateSelections();
}

// ---- Diagnostics ----

void CodeEditor::setDiagnostics(const QList<Diagnostic> &diagnostics)
{
    m_marks.clear();
    for (const Diagnostic &diagnostic : diagnostics) {
        QTextCursor range(document());
        const int start = positionAt(diagnostic.start);
        const int end = positionAt(diagnostic.end);
        range.setPosition(start);
        range.setPosition(end, QTextCursor::KeepAnchor);
        if (start == end) { // make empty ranges visible
            range.movePosition(QTextCursor::NextCharacter, QTextCursor::KeepAnchor);
            if (!range.hasSelection())
                range.movePosition(QTextCursor::PreviousCharacter, QTextCursor::KeepAnchor);
        }
        m_marks << Mark{range, diagnostic};
    }
    updateSelections();
}

bool CodeEditor::containsPosition(const Mark &mark, int position) const
{
    return position >= mark.range.selectionStart() && position <= mark.range.selectionEnd();
}

QJsonArray CodeEditor::diagnosticsAt(int position) const
{
    QJsonArray out;
    for (const Mark &mark : m_marks)
        if (containsPosition(mark, position))
            out << mark.diagnostic.json;
    return out;
}

QString CodeEditor::diagnosticTextAt(int position) const
{
    QStringList out;
    for (const Mark &mark : m_marks)
        if (containsPosition(mark, position))
            out << mark.diagnostic.message;
    return out.join(u'\n');
}

// ---- Painting ----

void CodeEditor::changeEvent(QEvent *event)
{
    QPlainTextEdit::changeEvent(event);
    if (event->type() == QEvent::PaletteChange)
        updateColors();
}

void CodeEditor::updateColors()
{
    m_highlighter->setDark(palette().color(QPalette::Base).lightnessF() < 0.5);
    updateSelections();
}

void CodeEditor::updateSelections()
{
    QList<QTextEdit::ExtraSelection> selections;
    if (m_settings.highlightLine) {
        QTextEdit::ExtraSelection line;
        line.format.setBackground(withAlpha(palette().color(QPalette::Text), 0.06));
        line.format.setProperty(QTextFormat::FullWidthSelection, true);
        line.cursor = textCursor();
        line.cursor.clearSelection();
        selections << line;
    }
    for (const QTextCursor &match : std::as_const(m_matches)) {
        QTextEdit::ExtraSelection found;
        found.cursor = match;
        found.format.setBackground(withAlpha(QColor(0xffe5a50a), 0.35));
        selections << found;
    }
    for (const Mark &mark : std::as_const(m_marks)) {
        QTextEdit::ExtraSelection underline;
        underline.cursor = mark.range;
        underline.format.setUnderlineStyle(QTextCharFormat::WaveUnderline);
        underline.format.setUnderlineColor(mark.diagnostic.severity == Diagnostic::Error     ? QColor(0xffe01b24)
                                           : mark.diagnostic.severity == Diagnostic::Warning ? QColor(0xffe5a50a)
                                                                                             : QColor(0xff3584e4));
        selections << underline;
    }
    setExtraSelections(selections);
    m_gutter->update();
}

int CodeEditor::gutterWidth() const
{
    if (!m_settings.lineNumbers)
        return 0;
    const int digits = qMax(3, int(QString::number(blockCount()).size()));
    return 20 + fontMetrics().horizontalAdvance(u'9') * digits;
}

void CodeEditor::layoutGutter()
{
    setViewportMargins(gutterWidth(), 0, 0, 0);
    const QRect area = contentsRect();
    m_gutter->setGeometry(area.left(), area.top(), gutterWidth(), area.height());
    m_gutter->update();
}

void CodeEditor::resizeEvent(QResizeEvent *event)
{
    QPlainTextEdit::resizeEvent(event);
    layoutGutter();
}

void CodeEditor::paintGutter(QPaintEvent *event)
{
    QPainter painter(m_gutter);
    painter.fillRect(event->rect(), palette().color(QPalette::Base));
    painter.setFont(font());
    const QColor text = palette().color(QPalette::Text);
    const int current = textCursor().blockNumber();
    qreal top = blockBoundingGeometry(firstVisibleBlock()).translated(contentOffset()).top();
    for (QTextBlock block = firstVisibleBlock(); block.isValid() && top <= event->rect().bottom();
         block = block.next()) {
        const qreal height = blockBoundingRect(block).height();
        painter.setPen(withAlpha(text, block.blockNumber() == current ? 0.9 : 0.4));
        painter.drawText(QRectF(0, top, m_gutter->width() - 10, height), Qt::AlignRight | Qt::AlignVCenter,
                         QString::number(block.blockNumber() + 1));
        top += height;
    }
}

void CodeEditor::paintEvent(QPaintEvent *event)
{
    QPlainTextEdit::paintEvent(event);
    drawIndentGuides(event);
}

// The indentation in columns, or -1 for a blank line.
int CodeEditor::leadingColumns(const QString &text) const
{
    int columns = 0;
    for (const QChar c : text) {
        if (c == u' ')
            ++columns;
        else if (c == u'\t')
            columns += m_settings.tabWidth - columns % m_settings.tabWidth;
        else
            return columns;
    }
    return -1;
}

void CodeEditor::drawIndentGuides(QPaintEvent *event)
{
    if (isMarkdown())
        return; // they would cross the wrapped lines
    struct Line { qreal top, height; int columns; };
    QList<Line> lines;
    qreal top = blockBoundingGeometry(firstVisibleBlock()).translated(contentOffset()).top();
    for (QTextBlock block = firstVisibleBlock(); block.isValid() && top <= viewport()->height();
         block = block.next()) {
        const qreal height = blockBoundingRect(block).height();
        lines << Line{top, height, leadingColumns(block.text())};
        top += height;
    }

    // Blank lines take the smaller neighbouring indent, so guides are not interrupted.
    for (qsizetype i = 0; i < lines.size(); ++i) {
        if (lines[i].columns >= 0)
            continue;
        qsizetype end = i;
        while (end < lines.size() && lines[end].columns < 0)
            ++end;
        const int before = i > 0 ? lines[i - 1].columns : 0;
        const int columns = qMin(before, end < lines.size() ? lines[end].columns : 0);
        for (; i < end; ++i)
            lines[i].columns = columns;
    }

    QPainter painter(viewport());
    painter.setClipRect(event->rect());
    const QColor color = withAlpha(palette().color(QPalette::Text), 0.14);
    const qreal step = QFontMetricsF(font()).horizontalAdvance(u' ') * m_settings.tabWidth;
    const qreal left = contentOffset().x() + document()->documentMargin();
    for (const Line &line : std::as_const(lines))
        for (int level = 0; level * m_settings.tabWidth < line.columns; ++level)
            painter.fillRect(QRectF(qRound(left + level * step), line.top, 1, line.height), color);
}
