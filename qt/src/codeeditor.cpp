#include "codeeditor.h"

#include "highlighter.h"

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
    : QPlainTextEdit(parent), m_path(path),
      m_highlighter(new Highlighter(document(), Highlighter::languageFor(path))),
      m_gutter(new Gutter(this))
{
    setFrameShape(QFrame::NoFrame);
    setLineWrapMode(QPlainTextEdit::NoWrap);
    connect(this, &QPlainTextEdit::blockCountChanged, this, &CodeEditor::layoutGutter);
    connect(this, &QPlainTextEdit::cursorPositionChanged, this, &CodeEditor::updateCurrentLine);
    connect(this, &QPlainTextEdit::updateRequest, this, [this](const QRect &rect, int dy) {
        if (dy)
            m_gutter->scroll(0, dy);
        else
            m_gutter->update(0, rect.y(), m_gutter->width(), rect.height());
    });
    updateColors();
    applySettings(Settings::editor());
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
    TextFile file = m_file;
    file.text = text();
    if (!file.save(m_path, error))
        return false;
    document()->setModified(false);
    return true;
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
    QTextBlock block = document()->findBlockByNumber(position.y());
    if (!block.isValid())
        block = document()->lastBlock();
    QTextCursor cursor(block);
    cursor.setPosition(block.position() + qBound(0, position.x(), block.length() - 1));
    setTextCursor(cursor);
    centerCursor();
}

void CodeEditor::applySettings(const Settings::Editor &settings)
{
    m_settings = settings;
    setFont(settings.font);
    setTabStopDistance(QFontMetricsF(settings.font).horizontalAdvance(u' ') * settings.tabWidth);
    layoutGutter();
    updateCurrentLine();
    viewport()->update();
}

// ---- Editing ----

void CodeEditor::keyPressEvent(QKeyEvent *event)
{
    const bool plain = !(event->modifiers() & ~(Qt::ShiftModifier | Qt::KeypadModifier));
    if (plain && (event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter)) {
        newLine(); // also for Shift+Enter, which would insert a soft line break
        return;
    }
    if (plain && event->key() == Qt::Key_Backtab) {
        indentSelection(false);
        return;
    }
    if (event->modifiers() == Qt::NoModifier && event->key() == Qt::Key_Tab) {
        const QTextCursor c = textCursor();
        const auto blockAt = [this](int pos) { return document()->findBlock(pos); };
        if (blockAt(c.selectionStart()) != blockAt(c.selectionEnd()))
            indentSelection(true);
        else
            insertIndent();
        return;
    }
    QPlainTextEdit::keyPressEvent(event);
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
    updateCurrentLine();
}

void CodeEditor::updateCurrentLine()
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
