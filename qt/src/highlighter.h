#pragma once

#include "languages.h"

#include <QSet>
#include <QSyntaxHighlighter>

#include <array>

class Highlighter : public QSyntaxHighlighter
{
    Q_OBJECT

public:
    enum Token { Keyword, Type, String, Number, Comment, Function, Annotation, Property, TokenCount };

    Highlighter(QTextDocument *document, const LanguageInfo *language);

    void setDark(bool dark);
    QColor color(Token token) const { return m_formats[token].foreground().color(); }

protected:
    void highlightBlock(const QString &text) override;

private:
    void generic(const QString &text);
    void dart(const QString &text);
    void yaml(const QString &text);
    void json(const QString &text);
    void xml(const QString &text);
    void markdown(const QString &text);
    void paint(qsizetype start, qsizetype end, Token token);

    const LanguageInfo *m_language;
    QSet<QString> m_keywords;
    std::array<QTextCharFormat, TokenCount> m_formats;
};
