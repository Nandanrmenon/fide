#include "findbar.h"

#include "codeeditor.h"

#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QToolButton>
#include <QVBoxLayout>

QToolButton *makeSearchOption(const QString &text, const QString &toolTip)
{
    auto *button = new QToolButton;
    button->setText(text);
    button->setToolTip(toolTip);
    button->setCheckable(true);
    button->setAutoRaise(true);
    return button;
}

FindBar::FindBar(QWidget *parent)
    : QWidget(parent), m_query(new QLineEdit), m_replacement(new QLineEdit), m_replaceRow(new QWidget),
      m_count(new QLabel), m_case(makeSearchOption(QStringLiteral("Aa"), tr("Match case"))),
      m_word(makeSearchOption(QStringLiteral("\\b"), tr("Whole words"))),
      m_regex(makeSearchOption(QStringLiteral(".*"), tr("Regular expression")))
{
    m_query->setPlaceholderText(tr("Find"));
    m_replacement->setPlaceholderText(tr("Replace with"));
    const auto button = [](const QString &text, const QString &toolTip) {
        auto *b = new QToolButton;
        b->setText(text);
        b->setToolTip(toolTip);
        b->setAutoRaise(true);
        return b;
    };
    auto *previous = button(QStringLiteral("↑"), tr("Previous match (Shift+F3)"));
    auto *next = button(QStringLiteral("↓"), tr("Next match (F3)"));
    auto *close = button(QStringLiteral("✕"), tr("Close (Esc)"));
    auto *one = new QPushButton(tr("Replace"));
    auto *all = new QPushButton(tr("Replace All"));

    auto *findRow = new QHBoxLayout;
    findRow->addWidget(m_query, 1);
    for (QWidget *w : std::initializer_list<QWidget *>{m_case, m_word, m_regex, m_count, previous, next, close})
        findRow->addWidget(w);
    auto *replaceLayout = new QHBoxLayout(m_replaceRow);
    replaceLayout->setContentsMargins(0, 0, 0, 0);
    replaceLayout->addWidget(m_replacement, 1);
    replaceLayout->addWidget(one);
    replaceLayout->addWidget(all);
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(8, 6, 8, 6);
    layout->addLayout(findRow);
    layout->addWidget(m_replaceRow);
    hide();

    m_timer.setSingleShot(true);
    m_timer.setInterval(150);
    connect(&m_timer, &QTimer::timeout, this, &FindBar::search);
    connect(m_query, &QLineEdit::textEdited, this, [this] {
        search();
        // Go to the first match at or after the selection.
        if (m_editor && !m_matches.isEmpty() && selectedMatch() < 0) {
            QTextCursor cursor = m_editor->textCursor();
            cursor.setPosition(cursor.selectionStart());
            m_editor->setTextCursor(cursor);
            step(1);
        }
    });
    for (QToolButton *option : {m_case, m_word, m_regex})
        connect(option, &QToolButton::toggled, this, &FindBar::search);
    connect(previous, &QToolButton::clicked, this, [this] { step(-1); });
    connect(next, &QToolButton::clicked, this, [this] { step(1); });
    connect(close, &QToolButton::clicked, this, &QWidget::hide);
    connect(one, &QPushButton::clicked, this, &FindBar::replaceOne);
    connect(all, &QPushButton::clicked, this, &FindBar::replaceAll);
    m_query->installEventFilter(this);
    m_replacement->installEventFilter(this);
}

void FindBar::setEditor(CodeEditor *editor)
{
    if (m_editor == editor)
        return;
    if (m_editor) {
        m_editor->setSearchMatches({});
        m_editor->disconnect(this);
        m_editor->document()->disconnect(&m_timer);
    }
    m_editor = editor;
    if (!editor) {
        hide();
        return;
    }
    connect(editor->document(), &QTextDocument::contentsChanged, &m_timer, qOverload<>(&QTimer::start));
    connect(editor, &QPlainTextEdit::selectionChanged, this, &FindBar::updateCount);
    search();
}

void FindBar::open(bool replace)
{
    if (!m_editor)
        return;
    const QString selected = m_editor->textCursor().selectedText();
    if (!selected.isEmpty() && !selected.contains(QChar::ParagraphSeparator))
        m_query->setText(selected);
    m_replaceRow->setVisible(replace);
    show();
    search();
    m_query->setFocus();
    m_query->selectAll();
}

void FindBar::search()
{
    m_matches.clear();
    if (!m_editor)
        return;
    QList<QPair<int, int>> ranges;
    if (isVisible()) {
        const QRegularExpression regex = TextSearch::pattern(
            m_query->text(), {m_case->isChecked(), m_word->isChecked(), m_regex->isChecked()});
        if (!m_query->text().isEmpty())
            m_matches = TextSearch::find(m_editor->text(), regex, m_replacement->text(), m_regex->isChecked(), 10000);
        for (const TextSearch::Match &m : std::as_const(m_matches))
            ranges << qMakePair(m_editor->positionAt({m.column, m.line}), m.length);
        m_query->setToolTip(regex.isValid() ? QString() : regex.errorString());
    }
    m_editor->setSearchMatches(ranges);
    updateCount();
}

qsizetype FindBar::selectedMatch() const
{
    const QTextCursor cursor = m_editor->textCursor();
    const QPoint start = m_editor->pointAt(cursor.selectionStart());
    const int length = cursor.selectionEnd() - cursor.selectionStart();
    for (qsizetype i = 0; i < m_matches.size(); ++i)
        if (m_matches[i].line == start.y() && m_matches[i].column == start.x() && m_matches[i].length == length)
            return i;
    return -1;
}

void FindBar::updateCount()
{
    if (!m_editor || !isVisible())
        return;
    if (m_query->text().isEmpty())
        m_count->clear();
    else if (m_matches.isEmpty())
        m_count->setText(m_query->toolTip().isEmpty() ? tr("No results") : tr("Invalid pattern"));
    else if (const qsizetype current = selectedMatch(); current >= 0)
        m_count->setText(tr("%1 of %2").arg(current + 1).arg(m_matches.size()));
    else
        m_count->setText(tr("%n results", nullptr, int(m_matches.size())));
}

void FindBar::select(const TextSearch::Match &match)
{
    QTextCursor cursor = m_editor->textCursor();
    const int start = m_editor->positionAt({match.column, match.line});
    cursor.setPosition(start);
    cursor.setPosition(start + match.length, QTextCursor::KeepAnchor);
    m_editor->setTextCursor(cursor);
    m_editor->ensureCursorVisible();
}

void FindBar::step(int direction)
{
    if (!m_editor)
        return;
    if (!isVisible()) {
        open(false);
        return;
    }
    search();
    if (m_matches.isEmpty())
        return;
    const QTextCursor cursor = m_editor->textCursor();
    const qsizetype count = m_matches.size();
    if (const qsizetype current = selectedMatch(); current >= 0) {
        select(m_matches[(current + direction + count) % count]);
        return;
    }
    const auto before = [&](const TextSearch::Match &m, int position) {
        return m_editor->positionAt({m.column, m.line}) < position;
    };
    const auto next = std::partition_point(m_matches.cbegin(), m_matches.cend(), [&](const TextSearch::Match &m) {
        return before(m, cursor.selectionStart());
    });
    const qsizetype index = next - m_matches.cbegin();
    select(m_matches[direction > 0 ? index % count : (index - 1 + count) % count]);
}

void FindBar::replaceOne()
{
    search();
    if (!m_editor || m_matches.isEmpty())
        return;
    const qsizetype current = selectedMatch();
    if (current < 0) {
        step(1);
        return;
    }
    QTextCursor cursor = m_editor->textCursor();
    cursor.insertText(m_matches[current].replacement);
    m_editor->setTextCursor(cursor);
    step(1);
}

void FindBar::replaceAll()
{
    search();
    if (m_editor && !m_matches.isEmpty())
        m_editor->applyEdits(TextSearch::edits(m_matches));
}

bool FindBar::eventFilter(QObject *watched, QEvent *event)
{
    if (event->type() == QEvent::KeyPress) {
        const auto *key = static_cast<QKeyEvent *>(event);
        if (key->key() == Qt::Key_Escape) {
            hide();
            return true;
        }
        if (key->key() == Qt::Key_Return || key->key() == Qt::Key_Enter) {
            if (watched == m_replacement)
                replaceOne();
            else
                step(key->modifiers() & Qt::ShiftModifier ? -1 : 1);
            return true;
        }
    }
    return QWidget::eventFilter(watched, event);
}

void FindBar::hideEvent(QHideEvent *event)
{
    QWidget::hideEvent(event);
    m_matches.clear();
    if (m_editor) {
        m_editor->setSearchMatches({});
        m_editor->setFocus();
    }
}
