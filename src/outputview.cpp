#include "outputview.h"

#include <QFontDatabase>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QScrollBar>
#include <QVBoxLayout>

OutputView::OutputView(bool withInput, QWidget *parent) : QWidget(parent), m_text(new QPlainTextEdit)
{
    const QFont font = QFontDatabase::systemFont(QFontDatabase::FixedFont);
    m_text->setReadOnly(true);
    m_text->setFrameShape(QFrame::NoFrame);
    m_text->setFont(font);
    m_text->setMaximumBlockCount(10000);
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    layout->addWidget(m_text);
    if (withInput) {
        m_input = new QLineEdit;
        m_input->setFont(font);
        m_input->setPlaceholderText(tr("Type input for the running program and press Enter"));
        connect(m_input, &QLineEdit::returnPressed, this, [this] {
            const QString line = m_input->text();
            m_input->clear();
            append(line + u'\n');
            emit inputEntered(line);
        });
        layout->addWidget(m_input);
        setInputEnabled(false);
    }
}

void OutputView::append(const QString &text)
{
    // Follow the output unless the user has scrolled up to read something.
    QScrollBar *bar = m_text->verticalScrollBar();
    const bool follow = bar->value() >= bar->maximum() - 2;
    QTextCursor cursor(m_text->document());
    cursor.movePosition(QTextCursor::End);
    cursor.insertText(text);
    if (follow)
        bar->setValue(bar->maximum());
}

void OutputView::clear()
{
    m_text->clear();
}

void OutputView::setInputEnabled(bool enabled)
{
    if (m_input)
        m_input->setVisible(enabled);
}

QString OutputView::text() const
{
    return m_text->toPlainText();
}
