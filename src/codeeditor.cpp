#include "codeeditor.h"

#include "editing.h"
#include "editorconfig.h"
#include "highlighter.h"
#include "markdown.h"
#include "shortcuts.h"

#include <QApplication>
#include <QClipboard>
#include <QFileInfo>
#include <QHelpEvent>
#include <QKeyEvent>
#include <QMimeData>
#include <QInputDialog>
#include <QMenu>
#include <QPainter>
#include <QPlainTextDocumentLayout>
#include <QMap>
#include <QSet>
#include <QTextBlock>
#include <QTextLayout>
#include <QToolTip>

#include <algorithm>
#include <cmath>

namespace {

class Gutter : public QWidget
{
public:
    explicit Gutter(CodeEditor *editor) : QWidget(editor), m_editor(editor) { }
    QSize sizeHint() const override { return {m_editor->gutterWidth(), 0}; }

protected:
    void paintEvent(QPaintEvent *event) override { m_editor->paintGutter(event); }
    void mousePressEvent(QMouseEvent *event) override { m_editor->gutterPressed(event); }
    void wheelEvent(QWheelEvent *event) override { QApplication::sendEvent(m_editor->viewport(), event); }
    bool event(QEvent *event) override
    {
        if (event->type() != QEvent::ToolTip)
            return QWidget::event(event);
        const auto *help = static_cast<QHelpEvent *>(event);
        QToolTip::showText(help->globalPos(), m_editor->gutterToolTip(help->pos()), this);
        return true;
    }

private:
    CodeEditor *m_editor;
};

constexpr int kFoldWidth = 16; // right of the line numbers
constexpr int kChangeWidth = 5; // of the marks at the very right
constexpr int kBreakWidth = 16; // of the breakpoints, left of the line numbers

QColor withAlpha(QColor color, qreal alpha)
{
    color.setAlphaF(float(alpha));
    return color;
}

// Commands that the editor also gets as keys, because Qt handles them there.
const QStringList kOwnCommands = {QStringLiteral("edit.undo"), QStringLiteral("edit.redo"),  QStringLiteral("edit.cut"),
                                  QStringLiteral("edit.copy"), QStringLiteral("edit.paste"), QStringLiteral("edit.selectAll")};

// The one that the pressed keys stand for, or an empty string.
QString editCommand(const QKeyEvent *event)
{
    static constexpr QKeySequence::StandardKey standard[] = {QKeySequence::Undo, QKeySequence::Redo,  QKeySequence::Cut,
                                                             QKeySequence::Copy, QKeySequence::Paste, QKeySequence::SelectAll};
    for (qsizetype i = 0; i < kOwnCommands.size(); ++i)
        if (event->matches(standard[i]) || Shortcuts::matches(event, kOwnCommands[i]))
            return kOwnCommands[i];
    return {};
}

// The text that a key would insert, or an empty string.
QString typedText(const QKeyEvent *event)
{
    const Qt::KeyboardModifiers modifiers = event->modifiers() & ~(Qt::ShiftModifier | Qt::KeypadModifier | Qt::GroupSwitchModifier);
    // Ctrl and Alt together are AltGr on Windows.
    if (modifiers != Qt::NoModifier && modifiers != (Qt::ControlModifier | Qt::AltModifier))
        return {};
    const QString text = event->text();
    return !text.isEmpty() && (text[0].isPrint() || text[0].isSurrogate()) ? text : QString();
}

bool isWord(QChar c)
{
    return c.isLetterOrNumber() || c == u'_';
}

} // namespace

CodeEditor::CodeEditor(const QString &path, QWidget *parent)
    : QPlainTextEdit(parent), m_path(path), m_language(Languages::forFile(path)),
      m_highlighter(new Highlighter(document(), m_language)),
      m_gutter(new Gutter(this))
{
    m_gutter->setObjectName(QStringLiteral("gutter"));
    setFrameShape(QFrame::NoFrame);
    setLineWrapMode(isMarkdown() ? QPlainTextEdit::WidgetWidth : QPlainTextEdit::NoWrap);
    connect(this, &QPlainTextEdit::blockCountChanged, this, &CodeEditor::layoutGutter);
    connect(this, &QPlainTextEdit::cursorPositionChanged, this, &CodeEditor::updateSelections);
    connect(this, &QPlainTextEdit::cursorPositionChanged, this, &CodeEditor::showCursorLine);
    connect(document(), &QTextDocument::contentsChanged, this, [this] {
        if (!m_folds.isEmpty())
            applyFolds();
        m_compareTimer.start();
        if (!m_samePlaces.isEmpty())
            showSamePlaces({});
        m_placesTimer.start();
    });
    m_placesTimer.setSingleShot(true);
    m_placesTimer.setInterval(200);
    connect(&m_placesTimer, &QTimer::timeout, this, &CodeEditor::findSamePlaces);
    connect(this, &QPlainTextEdit::cursorPositionChanged, this, [this] {
        // They stay while the cursor is in one of them.
        const int at = textCursor().position();
        const bool inside = std::any_of(m_samePlaces.cbegin(), m_samePlaces.cend(), [at](const QTextCursor &place) {
            return at >= place.selectionStart() && at <= place.selectionEnd();
        });
        if (inside && !textCursor().hasSelection())
            return;
        if (!m_samePlaces.isEmpty())
            showSamePlaces({});
        m_placesTimer.start();
    });
    m_compareTimer.setSingleShot(true);
    m_compareTimer.setInterval(200);
    connect(&m_compareTimer, &QTimer::timeout, this, &CodeEditor::compare);
    connect(this, &QPlainTextEdit::updateRequest, this, [this](const QRect &rect, int dy) {
        if (dy)
            m_gutter->scroll(0, dy);
        else
            m_gutter->update(0, rect.y(), m_gutter->width(), rect.height());
    });
    setUpHighlighter();
    updateColors();
    applySettings(Settings::editor());
}

void CodeEditor::setUpHighlighter()
{
    m_highlighter->spaces = [this](int line) {
        QList<QPair<int, qreal>> out;
        const int start = document()->findBlockByNumber(line).position();
        auto hint = std::lower_bound(m_hints.cbegin(), m_hints.cend(), start,
                                     [](const ShownHint &hint, int position) { return hint.at.position() < position; });
        for (; hint != m_hints.cend() && hint->at.blockNumber() == line; ++hint) {
            const int column = hint->at.positionInBlock() - 1;
            if (!out.isEmpty() && out.last().first == column)
                out.last().second += hint->width;
            else
                out << qMakePair(column, hint->width);
        }
        return out;
    };
}

void CodeEditor::reloadLanguage()
{
    m_language = Languages::forFile(m_path);
    delete m_highlighter;
    m_highlighter = new Highlighter(document(), m_language);
    setUpHighlighter();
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

bool CodeEditor::save(QString *error, bool tidied)
{
    const EditorConfig::Rules rules = EditorConfig::rulesFor(m_path);
    if (tidied)
        tidy();
    if (const QString ending = rules.value(QStringLiteral("end_of_line")); ending == u"lf" || ending == u"crlf")
        m_file.crlf = ending == u"crlf";
    if (const QString charset = rules.value(QStringLiteral("charset")); charset == u"utf-8" || charset == u"utf-8-bom")
        m_file.bom = charset == u"utf-8-bom";
    m_file.text = text();
    const bool saved = m_file.save(m_path, error);
    m_file.text.clear();
    if (!saved)
        return false;
    m_disk = Disk::Same;
    document()->setModified(false);
    return true;
}

void CodeEditor::tidy()
{
    const EditorConfig::Rules rules = EditorConfig::rulesFor(m_path);
    QTextCursor cursor(document());
    cursor.beginEditBlock();
    if (rules.value(QStringLiteral("trim_trailing_whitespace")) == u"true") {
        for (QTextBlock block = document()->begin(); block.isValid(); block = block.next()) {
            const QString line = block.text();
            qsizetype end = line.size();
            while (end > 0 && (line[end - 1] == u' ' || line[end - 1] == u'\t'))
                --end;
            if (end == line.size())
                continue;
            cursor.setPosition(block.position() + int(end));
            cursor.movePosition(QTextCursor::EndOfBlock, QTextCursor::KeepAnchor);
            cursor.removeSelectedText();
        }
    }
    if (rules.value(QStringLiteral("insert_final_newline")) == u"true" && !document()->lastBlock().text().isEmpty()) {
        const QTextCursor before = textCursor();
        cursor.movePosition(QTextCursor::End);
        cursor.insertBlock();
        if (before.atEnd()) { // it stays in its line
            QTextCursor back = before;
            back.movePosition(QTextCursor::PreviousCharacter);
            setTextCursor(back);
        }
    }
    cursor.endEditBlock();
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
    replaceText(file.text);
    file.text.clear();
    m_file = file;
    m_disk = Disk::Same;
    document()->setModified(false);
    return true;
}

void CodeEditor::replaceText(const QString &text)
{
    // Only the part that differs is replaced, so that the cursor and the marks stay in place.
    const QString old = this->text();
    const qsizetype shorter = qMin(old.size(), text.size());
    qsizetype start = 0;
    while (start < shorter && old[start] == text[start])
        ++start;
    qsizetype end = 0;
    while (end < shorter - start && old[old.size() - 1 - end] == text[text.size() - 1 - end])
        ++end;
    if (old != text) {
        // Half of a character that takes two would become a replacement character.
        while (start > 0 && old[start - 1].isHighSurrogate())
            --start;
        while (end > 0 && old[old.size() - end].isLowSurrogate())
            --end;
        QTextCursor cursor(document());
        cursor.setPosition(int(start));
        cursor.setPosition(int(old.size() - end), QTextCursor::KeepAnchor);
        cursor.insertText(text.mid(start, text.size() - end - start));
    }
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
    clearCursors();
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
    m_settings = EditorConfig::applied(settings, EditorConfig::rulesFor(m_path));
    const QList<Hint> hints = this->hints();
    const bool otherFont = font() != settings.font;
    setFont(settings.font);
    if (!m_settings.hints)
        setHints({});
    else if (otherFont && !hints.isEmpty()) { // they have another width
        setHints({});
        setHints(hints);
    }
    findSamePlaces();
    setTabStopDistance(QFontMetricsF(settings.font).horizontalAdvance(u' ') * m_settings.tabWidth);
    layoutGutter();
    updateSelections();
    viewport()->update();
}

// ---- Editing ----

bool CodeEditor::event(QEvent *event)
{
    if (event->type() == QEvent::ShortcutOverride) {
        const auto *key = static_cast<QKeyEvent *>(event);
        // In Markdown these win over the menus, where Ctrl+B is the sidebar.
        if (handleMarkdownKey(key, false)) {
            event->accept();
            return true;
        }
        // Qt's own editing keys would win over the ones of the menus.
        if (const QString command = Shortcuts::find(key); !command.isEmpty() && !kOwnCommands.contains(command)) {
            event->ignore();
            return true;
        }
    }
    return QPlainTextEdit::event(event);
}

bool CodeEditor::handleMarkdownKey(const QKeyEvent *event, bool apply)
{
    if (!isMarkdown())
        return false;
    if (Shortcuts::matches(event, QStringLiteral("markdown.bold"))) {
        if (apply)
            Markdown::toggleInline(this, QStringLiteral("**"));
    } else if (Shortcuts::matches(event, QStringLiteral("markdown.italic"))) {
        if (apply)
            Markdown::toggleInline(this, QStringLiteral("_"));
    } else if (Shortcuts::matches(event, QStringLiteral("markdown.link"))) {
        if (apply)
            Markdown::insertLink(this);
    } else {
        return false;
    }
    return true;
}

void CodeEditor::keyPressEvent(QKeyEvent *event)
{
    const int revision = document()->revision();
    const int position = textCursor().position();
    if (!m_folds.isEmpty() && !textCursor().visualNavigation()) { // Up and Down pass over folds
        QTextCursor cursor = textCursor();
        cursor.setVisualNavigation(true);
        setTextCursor(cursor);
    }
    if (!handleEditingKey(event))
        QPlainTextEdit::keyPressEvent(event);
    // Going past a closing bracket counts as typing it.
    if (document()->revision() != revision || (!typedText(event).isEmpty() && textCursor().position() != position))
        emit typed();
}

void CodeEditor::inputMethodEvent(QInputMethodEvent *event)
{
    QPlainTextEdit::inputMethodEvent(event);
    if (event->commitString().isEmpty())
        return;
    for (QTextCursor &cursor : m_cursors)
        cursor.insertText(event->commitString());
    emit typed();
}

bool CodeEditor::handleEditingKey(QKeyEvent *event)
{
    if (handleMarkdownKey(event, true))
        return true;
    if (const QString command = editCommand(event); !command.isEmpty()) {
        // Qt would still obey the usual keys after the user chose others.
        if (!Shortcuts::isChanged(command) || Shortcuts::matches(event, command))
            runEditCommand(command);
        return true;
    }
    if (!m_cursors.isEmpty() && handleKeyForAll(event))
        return true;
    if (const QString text = typedText(event); text.size() == 1) {
        QTextCursor cursor = textCursor();
        if (typePair(cursor, text[0])) {
            setTextCursor(cursor);
            ensureCursorVisible();
            return true;
        }
    }
    if (event->key() == Qt::Key_Backspace && event->modifiers() == Qt::NoModifier) {
        QTextCursor cursor = textCursor();
        if (deletePair(cursor))
            return true;
    }
    const bool plain = !(event->modifiers() & ~(Qt::ShiftModifier | Qt::KeypadModifier));
    if (plain && (event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter)) {
        if (isMarkdown() && event->modifiers() != Qt::ShiftModifier && Markdown::newLine(this))
            return true;
        // Also for Shift+Enter, which would insert a soft line break.
        QTextCursor cursor = textCursor();
        Editing::newLine(cursor, m_settings);
        setTextCursor(cursor);
        ensureCursorVisible();
        return true;
    }
    if (plain && event->key() == Qt::Key_Backtab) {
        indentSelection(false);
        return true;
    }
    if (event->key() == Qt::Key_Escape && isInSnippet()) {
        leaveSnippet();
        return true;
    }
    if (event->modifiers() == Qt::NoModifier && event->key() == Qt::Key_Tab) {
        if (nextStop() || expandSnippet())
            return true;
        const QTextCursor c = textCursor();
        const auto blockAt = [this](int pos) { return document()->findBlock(pos); };
        if (blockAt(c.selectionStart()) != blockAt(c.selectionEnd())) {
            indentSelection(true);
        } else {
            QTextCursor cursor = textCursor();
            Editing::insertIndent(cursor, m_settings);
            ensureCursorVisible();
        }
        return true;
    }
    return false;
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

void CodeEditor::runEditCommand(const QString &command)
{
    if (command == u"edit.undo" || command == u"edit.redo") {
        clearCursors();
        command == u"edit.undo" ? undo() : redo();
    } else if (command == u"edit.selectAll") {
        clearCursors();
        selectAll();
    } else if (m_cursors.isEmpty()) {
        command == u"edit.cut" ? cut() : command == u"edit.copy" ? copy() : paste();
    } else if (command == u"edit.paste") {
        const QString text = QApplication::clipboard()->text();
        const QStringList lines = text.split(u'\n');
        // As many lines as cursors, as after copying with them: one for each.
        const bool each = lines.size() == m_cursors.size() + 1;
        qsizetype i = 0;
        editAll([&](QTextCursor &cursor) { cursor.insertText(each ? lines[i++] : text); });
    } else {
        QStringList parts;
        QList<QTextCursor> all = m_cursors;
        all << textCursor();
        std::sort(all.begin(), all.end());
        for (const QTextCursor &cursor : std::as_const(all))
            parts << cursor.selectedText().replace(QChar::ParagraphSeparator, u'\n');
        if (!parts.join(QString()).isEmpty())
            QApplication::clipboard()->setText(parts.join(u'\n'));
        if (command == u"edit.cut")
            editAll([](QTextCursor &cursor) { cursor.removeSelectedText(); });
    }
}

void CodeEditor::duplicateLines()
{
    clearCursors();
    QTextCursor cursor = textCursor();
    Editing::duplicateLines(cursor);
    setTextCursor(cursor);
    ensureCursorVisible();
}

void CodeEditor::moveLines(bool down)
{
    clearCursors();
    QTextCursor cursor = textCursor();
    if (Editing::moveLines(cursor, down))
        setTextCursor(cursor);
    ensureCursorVisible();
}

void CodeEditor::deleteLines()
{
    clearCursors();
    QTextCursor cursor = textCursor();
    Editing::deleteLines(cursor);
    setTextCursor(cursor);
    ensureCursorVisible();
}

// ---- Pairs ----

bool CodeEditor::typePair(QTextCursor &cursor, QChar c)
{
    if (!m_settings.autoClose)
        return false;
    constexpr QStringView opening = u"([{\"'`", closing = u")]}\"'`";
    const bool quote = c == u'"' || c == u'\'' || c == u'`';
    const qsizetype kind = opening.indexOf(c);
    const QTextBlock block = document()->findBlock(cursor.selectionStart());
    const QString line = block.text();
    const int column = cursor.selectionStart() - block.position();
    const QChar next = column < line.size() ? line[column] : QChar();

    if (cursor.hasSelection()) {
        if (kind < 0)
            return false;
        const int start = cursor.selectionStart(), end = cursor.selectionEnd();
        cursor.beginEditBlock();
        cursor.setPosition(end);
        cursor.insertText(closing[kind]);
        cursor.setPosition(start);
        cursor.insertText(c);
        cursor.endEditBlock();
        cursor.setPosition(start + 1);
        cursor.setPosition(end + 1, QTextCursor::KeepAnchor);
        return true;
    }
    // Type over a closing one that was put here for the user, but not over others.
    m_closers.removeIf([&](const QTextCursor &closer) { return closer.block() != block && m_cursors.isEmpty(); });
    if (next == c && closing.contains(c)) {
        const auto it = std::find_if(m_closers.begin(), m_closers.end(),
                                     [&](const QTextCursor &closer) { return closer.position() == cursor.position(); });
        if (it != m_closers.end()) {
            m_closers.erase(it);
            cursor.movePosition(QTextCursor::NextCharacter);
            return true;
        }
    }
    if (kind < 0 || !(next.isNull() || next.isSpace() || QStringView(u")]},;:.").contains(next)))
        return false;
    if (quote) {
        const LanguageInfo::Grammar grammar = m_language->grammar;
        const bool prose = grammar == LanguageInfo::Grammar::Plain || grammar == LanguageInfo::Grammar::Markdown;
        if (c == u'\'' && (prose || m_language->lifetimes))
            return false; // more often an apostrophe or a lifetime
        const int token = Editing::tokenAt(block, column > 0 ? column - 1 : 0);
        if (column > 0 && (token == Highlighter::Comment || line[column - 1] == c || line[column - 1] == u'\\'))
            return false;
        // The end of a string that has no other quote, or a word such as don't. A prefix as in f"" is fine.
        int start = column;
        while (start > 0 && isWord(line[start - 1]))
            --start;
        const QStringView word = QStringView(line).sliced(start, column - start);
        const bool prefix = word.size() <= 2 && std::all_of(word.begin(), word.end(), [](QChar w) { return QStringView(u"rbfuRBFUL").contains(w); });
        if (!prefix || QStringView(line).first(column).count(c) % 2)
            return false;
    }
    cursor.insertText(QString(c) + closing[kind]);
    cursor.movePosition(QTextCursor::PreviousCharacter);
    m_closers << cursor;
    return true;
}

bool CodeEditor::deletePair(QTextCursor &cursor)
{
    if (!m_settings.autoClose || cursor.hasSelection() || cursor.atBlockStart() || cursor.atBlockEnd())
        return false;
    const QString line = cursor.block().text();
    const int column = cursor.positionInBlock();
    const qsizetype kind = QStringView(u"([{\"'`").indexOf(line[column - 1]);
    if (kind < 0 || line[column] != QStringView(u")]}\"'`")[kind])
        return false;
    cursor.beginEditBlock();
    cursor.deletePreviousChar();
    cursor.deleteChar();
    cursor.endEditBlock();
    return true;
}

// ---- Folding ----

qsizetype CodeEditor::foldAt(const QTextBlock &block) const
{
    for (qsizetype i = 0; i < m_folds.size(); ++i)
        if (m_folds[i].block() == block)
            return i;
    return -1;
}

void CodeEditor::toggleFold(const QTextBlock &block)
{
    if (const qsizetype at = foldAt(block); at >= 0) {
        m_folds.removeAt(at);
    } else {
        const QTextBlock end = Editing::foldEnd(block, m_settings.tabWidth);
        if (!end.isValid())
            return;
        clearCursors();
        // Not left in what is hidden, or it would open again.
        if (QTextCursor cursor = textCursor(); cursor.selectionEnd() > block.position() + block.length() - 1
            && cursor.selectionStart() < end.position() + end.length()) {
            cursor.setPosition(block.position() + block.length() - 1);
            setTextCursor(cursor);
        }
        m_folds << QTextCursor(block);
    }
    applyFolds();
}

void CodeEditor::foldHere()
{
    const QTextBlock here = textCursor().block();
    for (QTextBlock block = here; block.isValid(); block = block.previous()) {
        if (foldAt(block) >= 0 || !Editing::startsFold(block, m_settings.tabWidth))
            continue;
        if (const QTextBlock end = Editing::foldEnd(block, m_settings.tabWidth); block == here || (end.isValid() && end.blockNumber() >= here.blockNumber()))
            return toggleFold(block);
    }
}

void CodeEditor::unfoldHere()
{
    if (foldAt(textCursor().block()) >= 0)
        toggleFold(textCursor().block());
}

void CodeEditor::foldAll()
{
    m_folds.clear();
    for (QTextBlock block = document()->begin(); block.isValid(); block = block.next())
        if (Editing::startsFold(block, m_settings.tabWidth))
            m_folds << QTextCursor(block);
    applyFolds();
    // The cursor goes to the line that is left of where it was.
    QTextCursor cursor = textCursor();
    QTextBlock block = cursor.block();
    while (!block.isVisible() && block.previous().isValid())
        block = block.previous();
    if (block != cursor.block()) {
        cursor.setPosition(block.position() + block.length() - 1);
        setTextCursor(cursor);
    }
    ensureCursorVisible();
}

void CodeEditor::unfoldAll()
{
    m_folds.clear();
    applyFolds();
    ensureCursorVisible();
}

void CodeEditor::applyFolds()
{
    std::sort(m_folds.begin(), m_folds.end());
    QTextBlock hiddenUntil; // the last line of the fold around the current one
    qsizetype next = 0;
    bool changed = false;
    QList<QTextCursor> kept;
    for (QTextBlock block = document()->begin(); block.isValid(); block = block.next()) {
        const bool hidden = hiddenUntil.isValid();
        bool folded = false;
        for (; next < m_folds.size() && m_folds[next].block() == block; ++next)
            folded = true;
        if (folded) {
            // Inside of another fold its end is of no interest yet.
            const QTextBlock end = hidden ? QTextBlock() : Editing::foldEnd(block, m_settings.tabWidth);
            if (hidden || end.isValid())
                kept << QTextCursor(block);
            if (!hidden)
                hiddenUntil = end;
        }
        if (block.isVisible() == hidden) {
            block.setVisible(!hidden);
            block.setLineCount(hidden ? 0 : qMax(1, block.layout()->lineCount()));
            changed = true;
        }
        if (hidden && block == hiddenUntil)
            hiddenUntil = {};
    }
    m_folds = kept;
    if (changed) {
        auto *layout = qobject_cast<QPlainTextDocumentLayout *>(document()->documentLayout());
        layout->requestUpdate();
        emit layout->documentSizeChanged(layout->documentSize()); // for the scroll bar
    }
    viewport()->update();
    m_gutter->update();
}

void CodeEditor::showCursorLine()
{
    if (m_folds.isEmpty() || textCursor().block().isVisible())
        return;
    const int line = textCursor().blockNumber();
    m_folds.removeIf([&](const QTextCursor &fold) {
        const QTextBlock end = Editing::foldEnd(fold.block(), m_settings.tabWidth);
        return fold.blockNumber() < line && end.isValid() && end.blockNumber() >= line;
    });
    applyFolds();
}

QTextBlock CodeEditor::blockAtY(qreal y) const
{
    qreal top = blockBoundingGeometry(firstVisibleBlock()).translated(contentOffset()).top();
    for (QTextBlock block = firstVisibleBlock(); block.isValid(); block = block.next()) {
        const qreal height = block.isVisible() ? blockBoundingRect(block).height() : 0;
        if (y < top + height)
            return block;
        top += height;
    }
    return {};
}

void CodeEditor::gutterPressed(const QMouseEvent *event)
{
    const QTextBlock block = blockAtY(event->position().y());
    if (block.isValid() && event->button() == Qt::RightButton && markWidth())
        return showBreakpointMenu(block.blockNumber(), event->globalPosition().toPoint());
    if (!block.isValid() || event->button() != Qt::LeftButton)
        return;
    const qreal x = event->position().x();
    if (x >= blameWidth() && x < blameWidth() + markWidth()) {
        const int line = block.blockNumber();
        const bool stops = std::any_of(m_stops.cbegin(), m_stops.cend(), [line](const Stop &stop) { return stop.at.blockNumber() == line; });
        if (const TestMark *test = stops ? nullptr : testAt(line)) {
            const TestMark copy = *test; // running it saves the file, which finds the tests again
            emit testRequested(copy, false);
            return;
        }
        return toggleBreakpoint(line);
    }
    const BlameLine *blame = x < blameWidth() ? blameOf(block.blockNumber()) : nullptr;
    if (blame) {
        emit commitRequested(blame->commit);
    } else if (x >= m_gutter->width() - kFoldWidth - kChangeWidth) {
        toggleFold(block);
    } else {
        clearCursors();
        setTextCursor(QTextCursor(block));
        setFocus();
    }
}

// ---- Compared with the last commit ----

void CodeEditor::setCommitted(bool known, const QString &text)
{
    const QStringList lines = known ? text.split(u'\n') : QStringList();
    if (known == m_isCommitted && lines == m_committed)
        return;
    m_isCommitted = known;
    m_committed = lines;
    m_blame.clear(); // it belongs to the other text
    compare();
    layoutGutter();
}

void CodeEditor::compare()
{
    const QStringList lines = text().split(u'\n');
    m_changes = m_isCommitted ? compareLines(m_committed, lines) : QList<LineChange>();
    const bool had = !m_conflicts.isEmpty();
    m_conflicts = Conflict::find(lines);
    if (had || !m_conflicts.isEmpty())
        updateSelections();
    m_gutter->update();
    emit compared();
    if (std::any_of(m_stops.cbegin(), m_stops.cend(), [](const Stop &stop) { return stop.at.blockNumber() != stop.breakpoint.line; }))
        emit breakpointsEdited();
}

qsizetype CodeEditor::changeAt(int line) const
{
    for (qsizetype i = 0; i < m_changes.size(); ++i) {
        const LineChange &change = m_changes[i];
        // Removed lines belong to the one that follows, or to the last one.
        if (line >= change.start && line < change.start + qMax(1, change.count))
            return i;
        if (!change.count && change.start == blockCount() && line == change.start - 1)
            return i;
    }
    return -1;
}

void CodeEditor::stepChange(int direction)
{
    compare();
    if (m_changes.isEmpty())
        return;
    const int line = textCursor().blockNumber();
    qsizetype next = -1;
    if (direction > 0) {
        for (qsizetype i = 0; i < m_changes.size() && next < 0; ++i)
            if (m_changes[i].start > line)
                next = i;
        next = qMax<qsizetype>(0, next); // around to the first one
    } else {
        for (qsizetype i = 0; i < m_changes.size(); ++i)
            if (m_changes[i].start + qMax(1, m_changes[i].count) <= line)
                next = i;
        if (next < 0)
            next = m_changes.size() - 1;
    }
    setCursorPosition({0, qMin(m_changes[next].start, blockCount() - 1)});
}

void CodeEditor::undoChange()
{
    compare();
    const qsizetype at = changeAt(textCursor().blockNumber());
    if (at < 0)
        return;
    const LineChange change = m_changes[at];
    QStringList lines = text().split(u'\n');
    const QStringList old = m_committed.mid(change.oldStart, change.oldCount);
    lines.remove(change.start, change.count);
    for (qsizetype i = 0; i < old.size(); ++i)
        lines.insert(change.start + i, old[i]);
    replaceText(lines.join(u'\n'));
    setCursorPosition({0, qMin(change.start, blockCount() - 1)});
    compare();
    emit typed();
}

void CodeEditor::setBlame(const QList<BlameLine> &blame)
{
    m_blame = blame;
    layoutGutter();
}

int CodeEditor::blameWidth() const
{
    return m_blame.isEmpty() ? 0 : fontMetrics().horizontalAdvance(u'0') * 28;
}

const BlameLine *CodeEditor::blameOf(int line) const
{
    const int old = oldLine(m_changes, line);
    return old >= 0 && old < m_blame.size() ? &m_blame[old] : nullptr;
}

QString CodeEditor::gutterToolTip(QPoint position) const
{
    const QTextBlock block = blockAtY(position.y());
    if (!block.isValid())
        return {};
    if (position.x() < blameWidth()) {
        const BlameLine *line = blameOf(block.blockNumber());
        return line ? QStringLiteral("%1\n%2, %3\n%4").arg(line->summary, line->author, line->date.toString(Qt::ISODate), line->commit.left(8))
                    : tr("Not committed yet");
    }
    if (const TestMark *test = position.x() < blameWidth() + markWidth() ? testAt(block.blockNumber()) : nullptr)
        return m_debuggable ? tr("Run %1. Right-click to debug it.").arg(test->id) : tr("Run %1").arg(test->id);
    const qsizetype at = changeAt(block.blockNumber());
    if (position.x() < m_gutter->width() - kChangeWidth - 2 || at < 0)
        return {};
    const LineChange &change = m_changes[at];
    if (!change.oldCount)
        return tr("New since the last commit");
    QStringList old = m_committed.mid(change.oldStart, qMin(change.oldCount, 20));
    if (change.oldCount > 20)
        old << QStringLiteral("…");
    return tr("In the last commit:") + u'\n' + old.join(u'\n');
}

// ---- Debugging ----

void CodeEditor::setDebuggable(bool on)
{
    if (m_debuggable == on)
        return;
    m_debuggable = on;
    layoutGutter();
}

QList<Breakpoint> CodeEditor::breakpoints() const
{
    QMap<int, Breakpoint> out; // those of removed lines end up in one line
    for (const Stop &stop : m_stops) {
        Breakpoint breakpoint = stop.breakpoint;
        breakpoint.line = stop.at.blockNumber();
        out.insert(breakpoint.line, breakpoint);
    }
    return out.values();
}

void CodeEditor::setBreakpoints(const QList<Breakpoint> &breakpoints, const QSet<int> &unverified)
{
    m_stops.clear();
    for (const Breakpoint &breakpoint : breakpoints)
        if (breakpoint.line >= 0 && breakpoint.line < blockCount())
            m_stops << Stop{QTextCursor(document()->findBlockByNumber(breakpoint.line)), breakpoint, !unverified.contains(breakpoint.line)};
    m_gutter->update();
}

void CodeEditor::toggleBreakpoint(int line)
{
    if (!m_debuggable)
        return;
    if (!m_stops.removeIf([line](const Stop &stop) { return stop.at.blockNumber() == line; }))
        m_stops << Stop{QTextCursor(document()->findBlockByNumber(line)), Breakpoint{line, true, {}, {}}, true};
    m_gutter->update();
    emit breakpointsEdited();
}

void CodeEditor::editBreakpoint(int line, bool log)
{
    const auto find = [this, line] {
        return std::find_if(m_stops.begin(), m_stops.end(), [line](const Stop &stop) { return stop.at.blockNumber() == line; });
    };
    const auto old = find();
    const Breakpoint before = old == m_stops.end() ? Breakpoint() : old->breakpoint;
    bool ok = false;
    const QString text = QInputDialog::getText(this, tr("Breakpoint"),
                                               log ? tr("Print this instead of stopping. Expressions go in braces, such as {count}:")
                                                   : tr("Stop only if this is true:"),
                                               QLineEdit::Normal, log ? before.log : before.condition, &ok).trimmed();
    if (!ok)
        return;
    if (find() == m_stops.end()) {
        if (text.isEmpty())
            return;
        m_stops << Stop{QTextCursor(document()->findBlockByNumber(line)), Breakpoint{line, true, {}, {}}, true};
    }
    (log ? find()->breakpoint.log : find()->breakpoint.condition) = text;
    m_gutter->update();
    emit breakpointsEdited();
}

void CodeEditor::showBreakpointMenu(int line, QPoint place)
{
    const auto stop = std::find_if(m_stops.cbegin(), m_stops.cend(), [line](const Stop &s) { return s.at.blockNumber() == line; });
    const bool there = stop != m_stops.cend(), enabled = there && stop->breakpoint.enabled;
    QMenu menu;
    if (const TestMark *test = testAt(line)) {
        menu.addAction(tr("Run Test"), this, [this, copy = *test] { emit testRequested(copy, false); });
        menu.addAction(tr("Debug Test"), this, [this, copy = *test] { emit testRequested(copy, true); })->setEnabled(m_debuggable);
        menu.addSeparator();
    }
    if (!m_debuggable) {
        if (!menu.isEmpty())
            menu.exec(place);
        return;
    }
    menu.addAction(there ? tr("Remove Breakpoint") : tr("Add Breakpoint"), this, [this, line] { toggleBreakpoint(line); });
    if (there)
        menu.addAction(enabled ? tr("Disable Breakpoint") : tr("Enable Breakpoint"), this, [this, line, enabled] {
            for (Stop &s : m_stops)
                if (s.at.blockNumber() == line)
                    s.breakpoint.enabled = !enabled;
            m_gutter->update();
            emit breakpointsEdited();
        });
    menu.addAction(tr("Condition…"), this, [this, line] { editBreakpoint(line, false); });
    menu.addAction(tr("Print a Message…"), this, [this, line] { editBreakpoint(line, true); });
    menu.exec(place);
}

int CodeEditor::markWidth() const
{
    return m_debuggable || !m_tests.isEmpty() ? kBreakWidth : 0;
}

void CodeEditor::setTests(const QList<TestMark> &tests)
{
    if (tests == m_tests)
        return;
    m_tests = tests;
    layoutGutter();
}

const TestMark *CodeEditor::testAt(int line) const
{
    const auto it = std::find_if(m_tests.cbegin(), m_tests.cend(), [line](const TestMark &test) { return test.line == line; });
    return it == m_tests.cend() ? nullptr : &*it;
}

const TestMark *CodeEditor::testAtCursor() const
{
    const TestMark *out = nullptr;
    for (const TestMark &test : m_tests)
        if (test.line <= textCursor().blockNumber())
            out = &test;
    return out;
}

void CodeEditor::setTestResult(const QString &id, bool passed)
{
    m_testResults[id] = passed;
    m_gutter->update();
}

void CodeEditor::setPausedLine(int line, bool top)
{
    if (line == pausedLine() && top == m_pausedTop)
        return;
    m_pausedTop = top;
    m_pausedLine = line < 0 || line >= blockCount() ? QTextCursor() : QTextCursor(document()->findBlockByNumber(line));
    updateSelections();
}

bool CodeEditor::viewportEvent(QEvent *event)
{
    if (event->type() == QEvent::ToolTip && showValue) {
        const auto *help = static_cast<QHelpEvent *>(event);
        const QTextCursor cursor = cursorForPosition(help->pos());
        // Past the end of the line it would be the last name in it.
        const bool inText = cursorRect(cursor).adjusted(-fontMetrics().averageCharWidth(), 0, fontMetrics().averageCharWidth(), 0).contains(help->pos());
        int column = cursor.positionInBlock();
        if (cursorRect(cursor).left() > help->pos().x())
            --column; // the nearest gap between letters may be the one after it
        if (const QString expression = inText ? Editing::expressionAt(cursor.block().text(), column) : QString(); !expression.isEmpty())
            showValue(expression, help->globalPos());
        else
            QToolTip::hideText();
        return true;
    }
    return QPlainTextEdit::viewportEvent(event);
}

// ---- Merge conflicts ----

void CodeEditor::stepConflict(int direction)
{
    if (m_conflicts.isEmpty())
        return;
    const int line = textCursor().blockNumber();
    const Conflict *next = direction > 0 ? &m_conflicts.first() : &m_conflicts.last();
    if (direction > 0) {
        for (const Conflict &conflict : std::as_const(m_conflicts))
            if (conflict.start > line) {
                next = &conflict;
                break;
            }
    } else {
        for (const Conflict &conflict : std::as_const(m_conflicts))
            if (conflict.end < line)
                next = &conflict;
    }
    setCursorPosition({0, next->start});
}

void CodeEditor::resolveConflict(Conflict::Keep keep)
{
    compare(); // the text may have changed just now
    const int line = textCursor().blockNumber();
    const auto here = std::find_if(m_conflicts.cbegin(), m_conflicts.cend(), [line](const Conflict &c) { return c.end >= line; });
    if (m_conflicts.isEmpty())
        return;
    const Conflict conflict = here == m_conflicts.cend() ? m_conflicts.first() : *here;
    QStringList lines = text().split(u'\n');
    const QStringList kept = conflict.kept(lines, keep);
    lines = lines.first(conflict.start) + kept + lines.mid(conflict.end + 1);
    replaceText(lines.join(u'\n'));
    setCursorPosition({0, qMin(conflict.start, blockCount() - 1)});
    compare();
}

// ---- Several cursors ----

void CodeEditor::clearCursors()
{
    if (m_cursors.isEmpty())
        return;
    m_cursors.clear();
    updateSelections();
    viewport()->update();
}

void CodeEditor::cursorsChanged()
{
    // Those that met become one.
    QList<QTextCursor> kept = {textCursor()};
    for (const QTextCursor &cursor : std::as_const(m_cursors)) {
        const bool apart = std::all_of(kept.cbegin(), kept.cend(), [&](const QTextCursor &other) {
            if (!cursor.hasSelection() && !other.hasSelection())
                return cursor.position() != other.position();
            return cursor.selectionEnd() <= other.selectionStart() || cursor.selectionStart() >= other.selectionEnd();
        });
        if (apart)
            kept << cursor;
    }
    m_cursors = kept.mid(1);
    updateSelections();
    viewport()->update();
}

void CodeEditor::editAll(const std::function<void(QTextCursor &)> &change)
{
    // From the top down, which is the order in which lines are pasted.
    QTextCursor main = textCursor();
    QList<QTextCursor *> all = {&main};
    for (QTextCursor &cursor : m_cursors)
        all << &cursor;
    std::sort(all.begin(), all.end(), [](const QTextCursor *a, const QTextCursor *b) { return *a < *b; });
    QTextCursor group(document());
    group.beginEditBlock();
    for (QTextCursor *cursor : std::as_const(all))
        change(*cursor);
    group.endEditBlock();
    setTextCursor(main);
    ensureCursorVisible();
    cursorsChanged();
}

bool CodeEditor::handleKeyForAll(const QKeyEvent *event)
{
    if (event->key() == Qt::Key_Escape) {
        clearCursors();
        return true;
    }
    using Move = QTextCursor::MoveOperation;
    static constexpr struct { QKeySequence::StandardKey key; Move move; bool select; } moves[] = {
        {QKeySequence::MoveToNextChar, Move::Right, false},
        {QKeySequence::MoveToPreviousChar, Move::Left, false},
        {QKeySequence::SelectNextChar, Move::Right, true},
        {QKeySequence::SelectPreviousChar, Move::Left, true},
        {QKeySequence::MoveToNextWord, Move::NextWord, false},
        {QKeySequence::MoveToPreviousWord, Move::PreviousWord, false},
        {QKeySequence::SelectNextWord, Move::NextWord, true},
        {QKeySequence::SelectPreviousWord, Move::PreviousWord, true},
        {QKeySequence::MoveToNextLine, Move::Down, false},
        {QKeySequence::MoveToPreviousLine, Move::Up, false},
        {QKeySequence::SelectNextLine, Move::Down, true},
        {QKeySequence::SelectPreviousLine, Move::Up, true},
        {QKeySequence::MoveToStartOfLine, Move::StartOfLine, false},
        {QKeySequence::MoveToEndOfLine, Move::EndOfLine, false},
        {QKeySequence::SelectStartOfLine, Move::StartOfLine, true},
        {QKeySequence::SelectEndOfLine, Move::EndOfLine, true}};
    for (const auto &[key, move, select] : moves) {
        if (!event->matches(key))
            continue;
        editAll([move, select](QTextCursor &cursor) {
            // Without Shift an arrow goes to the end of the selection first.
            if (!select && cursor.hasSelection() && (move == Move::Left || move == Move::Right))
                cursor.setPosition(move == Move::Left ? cursor.selectionStart() : cursor.selectionEnd());
            else
                cursor.movePosition(move, select ? QTextCursor::KeepAnchor : QTextCursor::MoveAnchor);
        });
        return true;
    }
    const auto remove = [this](Move move) {
        editAll([move](QTextCursor &cursor) {
            if (!cursor.hasSelection())
                cursor.movePosition(move, QTextCursor::KeepAnchor);
            cursor.removeSelectedText();
        });
        return true;
    };
    if (event->matches(QKeySequence::DeleteStartOfWord))
        return remove(Move::PreviousWord);
    if (event->matches(QKeySequence::DeleteEndOfWord))
        return remove(Move::NextWord);
    if (event->matches(QKeySequence::Delete))
        return remove(Move::NextCharacter);
    const bool plain = !(event->modifiers() & ~(Qt::ShiftModifier | Qt::KeypadModifier));
    if (plain && event->key() == Qt::Key_Backspace) {
        editAll([this](QTextCursor &cursor) {
            if (!deletePair(cursor))
                cursor.deletePreviousChar();
        });
        return true;
    }
    if (plain && (event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter)) {
        editAll([this](QTextCursor &cursor) { Editing::newLine(cursor, m_settings); });
        return true;
    }
    if (event->modifiers() == Qt::NoModifier && event->key() == Qt::Key_Tab) {
        editAll([this](QTextCursor &cursor) { Editing::insertIndent(cursor, m_settings); });
        return true;
    }
    if (const QString text = typedText(event); !text.isEmpty()) {
        editAll([&](QTextCursor &cursor) {
            if (text.size() != 1 || !typePair(cursor, text[0]))
                cursor.insertText(text);
        });
        return true;
    }
    // Others, such as Page Down, only make sense for one.
    if (event->key() == Qt::Key_PageUp || event->key() == Qt::Key_PageDown || event->key() == Qt::Key_Home
        || event->key() == Qt::Key_End || event->key() == Qt::Key_Backtab)
        clearCursors();
    return false;
}

void CodeEditor::selectNextMatch()
{
    QTextCursor cursor = textCursor();
    if (!cursor.hasSelection()) {
        cursor.select(QTextCursor::WordUnderCursor);
        if (cursor.hasSelection())
            setTextCursor(cursor);
        return;
    }
    const QString all = document()->toRawText(), wanted = cursor.selectedText();
    const auto isTaken = [&](qsizetype at) {
        const auto same = [&](const QTextCursor &c) { return c.selectionStart() < at + wanted.size() && c.selectionEnd() > at; };
        return same(cursor) || std::any_of(m_cursors.cbegin(), m_cursors.cend(), same);
    };
    // Once around, from here.
    qsizetype at = all.indexOf(wanted, cursor.selectionEnd());
    for (bool wrapped = false;;) {
        if (at < 0) {
            if (wrapped)
                return;
            wrapped = true;
            at = all.indexOf(wanted);
        } else if (wrapped && at >= cursor.selectionStart()) {
            return;
        } else if (isTaken(at)) {
            at = all.indexOf(wanted, at + 1);
        } else {
            break;
        }
    }
    m_cursors << cursor;
    cursor.setPosition(int(at));
    cursor.setPosition(int(at + wanted.size()), QTextCursor::KeepAnchor);
    setTextCursor(cursor);
    ensureCursorVisible();
    cursorsChanged();
}

void CodeEditor::selectAllMatches()
{
    constexpr int most = 5000;
    QTextCursor cursor = textCursor();
    if (!cursor.hasSelection())
        cursor.select(QTextCursor::WordUnderCursor);
    if (!cursor.hasSelection())
        return;
    const QString all = document()->toRawText(), wanted = cursor.selectedText();
    m_cursors.clear();
    for (qsizetype at = all.indexOf(wanted); at >= 0 && m_cursors.size() < most; at = all.indexOf(wanted, at + wanted.size())) {
        if (at < cursor.selectionEnd() && at + wanted.size() > cursor.selectionStart())
            continue;
        QTextCursor match(document());
        match.setPosition(int(at));
        match.setPosition(int(at + wanted.size()), QTextCursor::KeepAnchor);
        m_cursors << match;
    }
    setTextCursor(cursor);
    updateSelections(); // they cannot overlap
    viewport()->update();
}

void CodeEditor::addCursor(bool below)
{
    // Next to the outermost one in that direction.
    QTextCursor outer = textCursor();
    for (const QTextCursor &cursor : std::as_const(m_cursors))
        if (below ? cursor > outer : cursor < outer)
            outer = cursor;
    outer.clearSelection();
    if (!outer.movePosition(below ? QTextCursor::Down : QTextCursor::Up))
        return;
    m_cursors << textCursor();
    setTextCursor(outer);
    ensureCursorVisible();
    cursorsChanged();
}

void CodeEditor::mousePressEvent(QMouseEvent *event)
{
    if (event->button() == Qt::LeftButton && event->modifiers() == Qt::AltModifier) {
        const QTextCursor clicked = cursorForPosition(event->position().toPoint());
        const qsizetype before = m_cursors.size();
        // A second click takes it away again.
        m_cursors.removeIf([&](const QTextCursor &cursor) { return cursor.position() == clicked.position(); });
        if (m_cursors.size() == before) {
            m_cursors << textCursor();
            setTextCursor(clicked);
        }
        cursorsChanged();
        return;
    }
    clearCursors();
    QPlainTextEdit::mousePressEvent(event);
}

void CodeEditor::wheelEvent(QWheelEvent *event)
{
    if (event->modifiers() == Qt::ControlModifier && event->angleDelta().y()) {
        emit zoomRequested(event->angleDelta().y() > 0 ? 1 : -1);
        event->accept();
        return;
    }
    QPlainTextEdit::wheelEvent(event);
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

// ---- Snippets ----

void CodeEditor::insertSnippet(int start, int end, const Snippet &snippet)
{
    QTextCursor cursor = textCursor();
    cursor.beginEditBlock();
    cursor.setPosition(start);
    cursor.setPosition(end, QTextCursor::KeepAnchor);
    cursor.insertText(snippet.text);
    cursor.endEditBlock();
    const int inserted = cursor.position() - int(snippet.text.size());
    if (snippet.stops.isEmpty()) { // it may be a word inside of a snippet
        setTextCursor(cursor);
        ensureCursorVisible();
        return;
    }
    leaveSnippet();
    m_snippetStart = QTextCursor(document());
    m_snippetStart.setPosition(inserted);
    m_snippetStart.setKeepPositionOnInsert(true);
    m_snippetEnd = cursor;
    const auto place = [&](QPair<qsizetype, qsizetype> stop) {
        QTextCursor out(document());
        out.setPosition(inserted + int(stop.first));
        out.setPosition(inserted + int(stop.first + stop.second), QTextCursor::KeepAnchor);
        return out;
    };
    setTextCursor(place(snippet.stops.first()));
    for (qsizetype i = 1; i < snippet.stops.size(); ++i)
        m_stopsAhead << place(snippet.stops[i]);
    ensureCursorVisible();
}

void CodeEditor::leaveSnippet()
{
    m_stopsAhead.clear();
}

bool CodeEditor::nextStop()
{
    if (m_stopsAhead.isEmpty())
        return false;
    const QTextCursor cursor = textCursor();
    if (hasSeveralCursors() || cursor.selectionStart() < m_snippetStart.position() || cursor.selectionEnd() > m_snippetEnd.position()) {
        leaveSnippet(); // the user went on elsewhere
        return false;
    }
    setTextCursor(m_stopsAhead.takeFirst());
    ensureCursorVisible();
    return true;
}

bool CodeEditor::expandSnippet()
{
    const QTextCursor cursor = textCursor();
    if (cursor.hasSelection() || hasSeveralCursors())
        return false;
    const QString line = cursor.block().text(), before = line.left(cursor.positionInBlock());
    const Snippets::Entry entry = Snippets::before(before, m_language->id);
    if (entry.word.isEmpty())
        return false;
    const QString indentation = line.left(std::find_if(line.cbegin(), line.cend(), [](QChar c) { return !c.isSpace(); }) - line.cbegin());
    const QString step = m_settings.insertSpaces ? QString(m_settings.tabWidth, u' ') : QStringLiteral("\t");
    insertSnippet(cursor.position() - int(entry.word.size()), cursor.position(),
                  Snippet::expand(Snippets::indented(entry.text, indentation, step)));
    emit typed();
    return true;
}

// ---- The other places of a name ----

CodeEditor::Places CodeEditor::samePlaces() const
{
    Places out;
    for (const QTextCursor &place : m_samePlaces)
        out << qMakePair(place.selectionStart(), place.selectionEnd() - place.selectionStart());
    return out;
}

void CodeEditor::showSamePlaces(const Places &places)
{
    ++m_placesRequest;
    if (places.isEmpty() && m_samePlaces.isEmpty())
        return;
    m_samePlaces.clear();
    for (const auto &[start, length] : places) {
        QTextCursor place(document());
        place.setPosition(start);
        place.setPosition(start + length, QTextCursor::KeepAnchor);
        m_samePlaces << place;
    }
    updateSelections();
}

void CodeEditor::findSamePlaces()
{
    using Grammar = LanguageInfo::Grammar;
    constexpr int most = 2000;
    m_placesTimer.stop();
    const QTextCursor cursor = textCursor();
    const QString line = cursor.block().text();
    qsizetype start = cursor.positionInBlock(), end = start;
    while (start > 0 && isWord(line[start - 1]))
        --start;
    while (end < line.size() && isWord(line[end]))
        ++end;
    const auto isName = [](const QTextBlock &block, qsizetype column) {
        const int token = Editing::tokenAt(block, int(column));
        return token != Highlighter::Keyword && token != Highlighter::String && token != Highlighter::Comment && token != Highlighter::Number;
    };
    const bool prose = m_language->grammar == Grammar::Plain || m_language->grammar == Grammar::Markdown;
    if (!m_settings.sameNames || prose || cursor.hasSelection() || hasSeveralCursors() || start == end || line[start].isDigit()
        || !isName(cursor.block(), start))
        return showSamePlaces({});

    const QString name = line.sliced(start, end - start);
    const auto search = [this, name, isName] {
        Places out;
        const QString all = document()->toRawText();
        for (qsizetype at = all.indexOf(name); at >= 0 && out.size() < most; at = all.indexOf(name, at + name.size())) {
            const qsizetype after = at + name.size();
            if ((at > 0 && isWord(all[at - 1])) || (after < all.size() && isWord(all[after])))
                continue;
            const QTextBlock block = document()->findBlock(int(at));
            if (isName(block, at - block.position()))
                out << qMakePair(int(at), int(name.size()));
        }
        return out;
    };
    // One place alone is where the cursor is anyway.
    const auto show = [this](const Places &places) { showSamePlaces(places.size() > 1 ? places : Places()); };
    const int request = ++m_placesRequest;
    const bool asked = askForPlaces && askForPlaces(cursorPosition(), [this, request, search, show](const Places &places) {
        if (request == m_placesRequest)
            show(places.isEmpty() ? search() : places); // it may still be reading the project
    });
    if (!asked)
        show(search());
}

// ---- Hints ----

QFont CodeEditor::hintFont() const
{
    QFont small = font();
    small.setPointSizeF(qMax(6.0, Settings::pointSize(small) * 0.85));
    return small;
}

QList<Hint> CodeEditor::hints() const
{
    QList<Hint> out;
    for (const ShownHint &hint : m_hints)
        out << Hint{{hint.at.positionInBlock(), hint.at.blockNumber()}, hint.text};
    return out;
}

void CodeEditor::setHints(const QList<Hint> &hints)
{
    QList<Hint> wanted = m_settings.hints ? hints : QList<Hint>();
    // They take their room from the character before them.
    wanted.removeIf([this](const Hint &hint) {
        return hint.text.isEmpty() || hint.position.x() <= 0 || hint.position.y() >= document()->blockCount()
            || hint.position.x() > document()->findBlockByNumber(hint.position.y()).length() - 1;
    });
    std::stable_sort(wanted.begin(), wanted.end(), [](const Hint &a, const Hint &b) {
        return a.position.y() != b.position.y() ? a.position.y() < b.position.y() : a.position.x() < b.position.x();
    });
    const QList<Hint> old = this->hints();
    if (wanted == old)
        return;
    QMap<int, QList<Hint>> before, after;
    for (const Hint &hint : old)
        before[hint.position.y()] << hint;
    for (const Hint &hint : std::as_const(wanted))
        after[hint.position.y()] << hint;
    m_hints.clear();
    const QFontMetricsF metrics(hintFont());
    for (const Hint &hint : std::as_const(wanted)) {
        QTextCursor at(document());
        at.setPosition(positionAt(hint.position));
        m_hints << ShownHint{at, hint.text, std::ceil(metrics.horizontalAdvance(hint.text)) + 10};
    }
    QSet<int> lines;
    for (const auto &map : {before, after})
        for (auto it = map.cbegin(); it != map.cend(); ++it)
            if (before.value(it.key()) != after.value(it.key()))
                lines << it.key();
    // The text is the same, but Qt would say that it changed. The layout is told in another way.
    const QSignalBlocker blocker(document());
    for (const int line : std::as_const(lines))
        m_highlighter->rehighlightBlock(document()->findBlockByNumber(line));
    viewport()->update();
}

void CodeEditor::drawHints()
{
    if (m_hints.isEmpty())
        return;
    QPainter painter(viewport());
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setFont(hintFont());
    const QColor text = palette().color(QPalette::Text);
    const int first = firstVisibleBlock().position();
    auto hint = std::lower_bound(m_hints.cbegin(), m_hints.cend(), first,
                                 [](const ShownHint &hint, int position) { return hint.at.position() < position; });
    while (hint != m_hints.cend()) {
        const QTextBlock block = hint->at.block();
        // Those at the same place stand next to each other.
        auto next = hint;
        qreal width = 0;
        for (; next != m_hints.cend() && next->at.position() == hint->at.position(); ++next)
            width += next->width;
        if (block.isVisible() && !hint->at.atBlockStart()) {
            const QRect at = cursorRect(hint->at);
            if (at.top() > viewport()->height())
                break;
            qreal left = at.left() - width;
            for (; hint != next; ++hint) {
                const QRectF box(left + 3, at.top() + 1, hint->width - 5, at.height() - 2);
                painter.setPen(Qt::NoPen);
                painter.setBrush(withAlpha(text, 0.08));
                painter.drawRoundedRect(box, 3, 3);
                painter.setPen(withAlpha(text, 0.6));
                painter.drawText(box, Qt::AlignCenter, hint->text);
                left += hint->width;
            }
        }
        hint = next;
    }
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
    if (!m_pausedLine.isNull()) {
        QTextEdit::ExtraSelection paused;
        paused.cursor = m_pausedLine;
        paused.format.setProperty(QTextFormat::FullWidthSelection, true);
        paused.format.setBackground(withAlpha(m_pausedTop ? QColor(0xffe5a50a) : QColor(0xff2ec27e), 0.25));
        selections << paused;
    }
    for (const Conflict &conflict : std::as_const(m_conflicts)) {
        for (int line = conflict.start; line <= conflict.end; ++line) {
            const bool ours = line < (conflict.base < 0 ? conflict.middle : conflict.base), theirs = line > conflict.middle;
            QTextEdit::ExtraSelection side;
            side.cursor = QTextCursor(document()->findBlockByNumber(line));
            side.format.setProperty(QTextFormat::FullWidthSelection, true);
            const qreal strength = line == conflict.start || line == conflict.middle || line == conflict.end ? 0.35 : 0.15;
            side.format.setBackground(withAlpha(ours ? QColor(0xff2ec27e) : theirs ? QColor(0xff3584e4) : QColor(0xff808080), strength));
            selections << side;
        }
    }
    for (const QTextCursor &place : std::as_const(m_samePlaces)) {
        QTextEdit::ExtraSelection same;
        same.cursor = place;
        same.format.setBackground(withAlpha(palette().color(QPalette::Highlight), 0.22));
        selections << same;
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
    // The brackets at the cursor. The one before it counts if there is none after it.
    const int position = textCursor().position();
    for (const int at : {position, position - 1}) {
        const int other = at >= 0 ? Editing::matchingBracket(document(), at) : -1;
        if (other < 0)
            continue;
        for (const int bracket : {at, other}) {
            QTextEdit::ExtraSelection box;
            box.cursor = QTextCursor(document());
            box.cursor.setPosition(bracket);
            box.cursor.setPosition(bracket + 1, QTextCursor::KeepAnchor);
            box.format.setBackground(withAlpha(palette().color(QPalette::Text), 0.18));
            selections << box;
        }
        break;
    }
    for (const QTextCursor &cursor : std::as_const(m_cursors)) {
        QTextEdit::ExtraSelection selected;
        selected.cursor = cursor;
        selected.format.setBackground(palette().color(QPalette::Highlight));
        selected.format.setForeground(palette().color(QPalette::HighlightedText));
        if (cursor.hasSelection())
            selections << selected;
    }
    setExtraSelections(selections);
    m_gutter->update();
}

int CodeEditor::gutterWidth() const
{
    if (!m_settings.lineNumbers)
        return blameWidth() + markWidth() + kFoldWidth + kChangeWidth;
    const int digits = qMax(3, int(QString::number(blockCount()).size()));
    return blameWidth() + qMax(10, markWidth()) + kFoldWidth + kChangeWidth + fontMetrics().horizontalAdvance(u'9') * digits;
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
        if (!block.isVisible())
            continue;
        const qreal height = blockBoundingRect(block).height();
        const qreal line = fontMetrics().height(); // a wrapped one is higher
        if (m_settings.lineNumbers) {
            painter.setPen(withAlpha(text, block.blockNumber() == current ? 0.9 : 0.4));
            painter.drawText(QRectF(0, top, m_gutter->width() - kFoldWidth - kChangeWidth, qMin(height, line)), Qt::AlignRight | Qt::AlignVCenter,
                             QString::number(block.blockNumber() + 1));
        }
        const int number = block.blockNumber();
        bool stops = false;
        for (const Stop &stop : std::as_const(m_stops)) {
            stops = stops || stop.at.blockNumber() == number;
            if (!m_debuggable || stop.at.blockNumber() != number)
                continue;
            const Breakpoint &breakpoint = stop.breakpoint;
            const QColor red(0xe0, 0x1b, 0x24);
            const QPointF middle(blameWidth() + kBreakWidth / 2.0, top + qMin(height, line) / 2);
            painter.setRenderHint(QPainter::Antialiasing);
            painter.setPen(QPen(withAlpha(red, breakpoint.enabled ? 1 : 0.6), 1.4));
            // Hollow if it does nothing; with a dot if there is a condition.
            painter.setBrush(breakpoint.enabled && stop.verified ? QBrush(red) : QBrush(Qt::NoBrush));
            if (breakpoint.log.isEmpty())
                painter.drawEllipse(middle, 4.5, 4.5);
            else
                painter.drawPolygon(QPolygonF({middle + QPointF(0, -5.5), middle + QPointF(5.5, 0), middle + QPointF(0, 5.5), middle + QPointF(-5.5, 0)}));
            if (!breakpoint.condition.isEmpty()) {
                painter.setPen(Qt::NoPen);
                painter.setBrush(breakpoint.enabled && stop.verified ? QColor(Qt::white) : red);
                painter.drawEllipse(middle, 1.6, 1.6);
            }
            painter.setBrush(Qt::NoBrush);
            painter.setRenderHint(QPainter::Antialiasing, false);
        }
        if (const TestMark *test = stops || number == pausedLine() ? nullptr : testAt(number)) {
            const QPointF middle(blameWidth() + kBreakWidth / 2.0, top + qMin(height, line) / 2);
            const QColor green(0x2e, 0xa0, 0x5a), red(0xd9, 0x4f, 0x4f);
            painter.setRenderHint(QPainter::Antialiasing);
            const auto result = m_testResults.constFind(test->id);
            painter.setPen(QPen(result != m_testResults.cend() && !*result ? red : green, result == m_testResults.cend() ? 1.3 : 1.8,
                                Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
            if (result == m_testResults.cend()) {
                painter.drawPolygon(QPolygonF({middle + QPointF(-2.5, -4), middle + QPointF(4, 0), middle + QPointF(-2.5, 4)}));
            } else if (*result) {
                painter.drawPolyline(QPolygonF({middle + QPointF(-4, 0.5), middle + QPointF(-1, 3.5), middle + QPointF(4.5, -3.5)}));
            } else {
                painter.drawLine(middle + QPointF(-3.5, -3.5), middle + QPointF(3.5, 3.5));
                painter.drawLine(middle + QPointF(-3.5, 3.5), middle + QPointF(3.5, -3.5));
            }
            painter.setRenderHint(QPainter::Antialiasing, false);
        }
        if (m_debuggable && number == pausedLine()) {
            const QPointF middle(blameWidth() + kBreakWidth / 2.0, top + qMin(height, line) / 2);
            painter.setRenderHint(QPainter::Antialiasing);
            painter.setPen(QPen(palette().color(QPalette::Base), 1));
            painter.setBrush(m_pausedTop ? QColor(0xe5, 0xa5, 0x0a) : QColor(0x2e, 0xc2, 0x7e));
            painter.drawPolygon(QPolygonF({middle + QPointF(-3, -5), middle + QPointF(4.5, 0), middle + QPointF(-3, 5)}));
            painter.setBrush(Qt::NoBrush);
            painter.setRenderHint(QPainter::Antialiasing, false);
        }
        if (!m_blame.isEmpty()) {
            const BlameLine *blame = blameOf(number), *above = number > 0 && block != firstVisibleBlock() ? blameOf(number - 1) : nullptr;
            // Only where it is another commit than in the line above.
            if (blame && (!above || above->commit != blame->commit)) {
                painter.setPen(withAlpha(text, 0.6));
                const QString date = blame->date.toString(Qt::ISODate);
                const int space = fontMetrics().horizontalAdvance(u'0'), width = blameWidth() - 2 * space;
                const int name = width - fontMetrics().horizontalAdvance(date) - space;
                painter.drawText(QRectF(space, top, name, qMin(height, line)), Qt::AlignLeft | Qt::AlignVCenter,
                                 fontMetrics().elidedText(blame->author, Qt::ElideRight, name));
                painter.drawText(QRectF(space, top, width, qMin(height, line)), Qt::AlignRight | Qt::AlignVCenter, date);
            }
        }
        if (const qsizetype at = changeAt(number); at >= 0) {
            const LineChange &change = m_changes[at];
            const qreal left = m_gutter->width() - kChangeWidth + 1;
            if (change.count)
                painter.fillRect(QRectF(left, top, 3, height), change.oldCount ? QColor(0xff3584e4) : QColor(0xff2ec27e));
            else // something was removed above this line, or below the last one
                painter.fillRect(QRectF(left - 5, change.start > number ? top + height - 2 : top - 1, 8, 3), QColor(0xffe01b24));
        }
        const bool folded = foldAt(block) >= 0;
        if (folded || Editing::startsFold(block, m_settings.tabWidth)) {
            // A small arrow, to the right if there is something hidden.
            const QPointF middle(m_gutter->width() - kChangeWidth - kFoldWidth / 2.0, top + qMin(height, line) / 2);
            const QPolygonF arrow = folded ? QPolygonF({middle + QPointF(-1.5, -3.5), middle + QPointF(2, 0), middle + QPointF(-1.5, 3.5)})
                                           : QPolygonF({middle + QPointF(-3.5, -1.5), middle + QPointF(0, 2), middle + QPointF(3.5, -1.5)});
            painter.setRenderHint(QPainter::Antialiasing);
            painter.setPen(QPen(withAlpha(text, folded ? 0.9 : 0.35), 1.4));
            painter.drawPolyline(arrow);
            painter.setRenderHint(QPainter::Antialiasing, false);
        }
        top += height;
    }
}

void CodeEditor::paintEvent(QPaintEvent *event)
{
    QPlainTextEdit::paintEvent(event);
    drawIndentGuides(event);
    drawHints();
    if (m_cursors.isEmpty() && m_folds.isEmpty())
        return;
    QPainter painter(viewport());
    painter.setPen(withAlpha(palette().color(QPalette::Text), 0.6));
    for (const QTextCursor &fold : std::as_const(m_folds)) {
        QTextCursor end = fold;
        end.movePosition(QTextCursor::EndOfBlock);
        const QRect at = end.block().isVisible() ? cursorRect(end) : QRect();
        if (at.isEmpty() || !viewport()->rect().intersects(at))
            continue;
        const QRect dots(at.left() + 6, at.top() + at.height() / 5, fontMetrics().horizontalAdvance(u'…') + 10, at.height() * 3 / 5);
        painter.fillRect(dots, withAlpha(palette().color(QPalette::Text), 0.12));
        painter.drawText(dots, Qt::AlignCenter, QStringLiteral("…"));
    }
    for (const QTextCursor &cursor : std::as_const(m_cursors))
        painter.fillRect(cursorRect(cursor).intersected(viewport()->rect()), palette().color(QPalette::Text));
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
        if (!block.isVisible())
            continue;
        const qreal height = blockBoundingRect(block).height();
        lines << Line{top, height, Editing::leadingColumns(block.text(), m_settings.tabWidth)};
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
