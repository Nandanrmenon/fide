#pragma once

#include <QSyntaxHighlighter>

#include <array>

class Highlighter : public QSyntaxHighlighter
{
    Q_OBJECT

public:
    enum class Language { None, Dart, Yaml, Json, Xml, Markdown };
    enum Token { Keyword, Type, String, Number, Comment, Function, Annotation, Property, TokenCount };

    Highlighter(QTextDocument *document, Language language);

    static Language languageFor(const QString &fileName);
    void setDark(bool dark);
    QColor color(Token token) const { return m_formats[token].foreground().color(); }

protected:
    void highlightBlock(const QString &text) override;

private:
    void dart(const QString &text);
    void yaml(const QString &text);
    void json(const QString &text);
    void xml(const QString &text);
    void markdown(const QString &text);
    void paint(qsizetype start, qsizetype end, Token token);

    Language m_language;
    std::array<QTextCharFormat, TokenCount> m_formats;
};
