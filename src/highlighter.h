#pragma once

#include "languages.h"

#include <QSet>
#include <QSyntaxHighlighter>

#include <array>
#include <functional>

class Highlighter : public QSyntaxHighlighter
{
    Q_OBJECT

public:
    enum Token { Keyword, Type, String, Number, Comment, Function, Annotation, Property, TokenCount };

    // In the formats of a block, so that others can tell code from strings and comments.
    static constexpr int TokenProperty = QTextFormat::UserProperty + 1;

    Highlighter(QTextDocument *document, const Language &language);

    void setDark(bool dark);
    // Room to leave in a line for hints: the column of a character, and the width after it.
    std::function<QList<QPair<int, qreal>>(int line)> spaces;
    QColor color(Token token) const { return m_formats[token].foreground().color(); }

protected:
    void highlightBlock(const QString &text) override;

private:
    void colorBlock(const QString &text);
    void generic(const QString &text);
    void dart(const QString &text);
    void yaml(const QString &text);
    void json(const QString &text);
    void xml(const QString &text);
    void markdown(const QString &text);
    void paint(qsizetype start, qsizetype end, Token token);

    Language m_language;
    QSet<QString> m_keywords;
    std::array<QTextCharFormat, TokenCount> m_formats;
};
