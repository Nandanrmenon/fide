#include "highlighter.h"

#include <QRegularExpression>

namespace {

// Block states. A block comment stores its nesting depth above kComment.
enum State { kNormal = 0, kTripleSingle = 1, kTripleDouble = 2, kRawFlag = 4, kInside = 8, kComment = 16 };

bool isIdentStart(QChar c)
{
    return c.isLetter() || c == u'_' || c == u'$';
}

bool isIdent(QChar c)
{
    return isIdentStart(c) || c.isDigit();
}

const QSet<QString> &dartKeywords()
{
    static const QSet<QString> words = [] {
        const QString list = QStringLiteral(
            "abstract as assert async await base break case catch class const continue covariant "
            "default deferred do dynamic else enum export extends extension external factory false "
            "final finally for get hide if implements import in interface is late library mixin new "
            "null on operator part required rethrow return sealed set show static super switch sync "
            "this throw true try typedef var void when while with yield");
        const QStringList split = list.split(u' ');
        return QSet<QString>(split.begin(), split.end());
    }();
    return words;
}

const QSet<QString> &dartBuiltinTypes()
{
    static const QSet<QString> words = {QStringLiteral("int"), QStringLiteral("double"),
                                        QStringLiteral("num"), QStringLiteral("bool")};
    return words;
}

qsizetype skipString(const QString &text, qsizetype i);

// i is just after "${"; returns the position after the matching "}".
qsizetype skipInterpolation(const QString &text, qsizetype i)
{
    int depth = 1;
    while (i < text.size()) {
        const QChar c = text[i];
        if (c == u'\'' || c == u'"') {
            i = skipString(text, i);
            continue;
        }
        ++i;
        if (c == u'{')
            ++depth;
        else if (c == u'}' && --depth == 0)
            break;
    }
    return i;
}

// i is at the opening quote; returns the position after the closing one.
qsizetype skipString(const QString &text, qsizetype i)
{
    const QChar quote = text[i++];
    while (i < text.size()) {
        if (text[i] == u'\\') {
            i += 2;
        } else if (text[i] == u'$' && i + 1 < text.size() && text[i + 1] == u'{') {
            i = skipInterpolation(text, i + 2);
        } else if (text[i++] == quote) {
            break;
        }
    }
    return qMin(i, text.size());
}

} // namespace

Highlighter::Highlighter(QTextDocument *document, const Language &language)
    : QSyntaxHighlighter(document), m_language(language),
      m_keywords(language->keywords.begin(), language->keywords.end())
{
    setDark(false);
}

void Highlighter::setDark(bool dark)
{
    static constexpr QRgb light[TokenCount] = {0xff9141ac, 0xff1a5fb4, 0xff26794a, 0xffb1460a,
                                               0xff77767b, 0xff005f87, 0xff8a6100, 0xff1a5fb4};
    static constexpr QRgb darkColors[TokenCount] = {0xffdc8add, 0xff78aeed, 0xff8ff0a4, 0xffffa348,
                                                    0xff9a9996, 0xff7fd4e8, 0xfff8e45c, 0xff99c1f1};
    for (int i = 0; i < TokenCount; ++i) {
        m_formats[i].setForeground(QColor(dark ? darkColors[i] : light[i]));
        m_formats[i].setProperty(TokenProperty, i);
    }
    m_formats[Comment].setFontItalic(true);
    if (m_language->grammar != LanguageInfo::Grammar::Plain)
        rehighlight();
}

void Highlighter::paint(qsizetype start, qsizetype end, Token token)
{
    setFormat(int(start), int(end - start), m_formats[token]);
}

void Highlighter::highlightBlock(const QString &text)
{
    colorBlock(text);
    if (!spaces)
        return;
    const QList<QPair<int, qreal>> wanted = spaces(currentBlock().blockNumber());
    for (const auto &[column, width] : wanted) {
        if (column < 0 || column >= text.size())
            continue;
        QTextCharFormat wide = format(column);
        wide.setFontLetterSpacingType(QFont::AbsoluteSpacing);
        wide.setFontLetterSpacing(width);
        setFormat(column, 1, wide);
    }
}

void Highlighter::colorBlock(const QString &text)
{
    using Grammar = LanguageInfo::Grammar;
    setCurrentBlockState(kNormal);
    switch (m_language->grammar) {
    case Grammar::Dart: dart(text); break;
    case Grammar::Yaml: yaml(text); break;
    case Grammar::Json: json(text); break;
    case Grammar::Xml: xml(text); break;
    case Grammar::Markdown: markdown(text); break;
    case Grammar::Generic: generic(text); break;
    case Grammar::Plain: break;
    }
}

void Highlighter::dart(const QString &text)
{
    const qsizetype n = text.size();
    qsizetype i = 0;

    // Both return the position after the construct, or the end of the line with the state set.
    auto comment = [&](qsizetype start, qsizetype pos, int depth) {
        while (pos < n && depth > 0) { // Dart block comments nest
            const QStringView rest = QStringView(text).mid(pos, 2);
            if (rest == u"/*") {
                ++depth;
                pos += 2;
            } else if (rest == u"*/") {
                --depth;
                pos += 2;
            } else {
                ++pos;
            }
        }
        paint(start, pos, Comment);
        if (depth > 0)
            setCurrentBlockState(kComment + depth);
        return pos;
    };
    auto string = [&](qsizetype start, qsizetype pos, QChar quote, bool triple, bool raw) {
        qsizetype from = start;
        while (pos < n) {
            const QChar c = text[pos];
            if (!raw && c == u'\\') {
                pos = qMin(pos + 2, n);
            } else if (!raw && c == u'$' && pos + 1 < n
                       && (text[pos + 1] == u'{' || isIdentStart(text[pos + 1]))) {
                paint(from, pos, String);
                from = pos;
                if (text[pos + 1] == u'{') {
                    pos = skipInterpolation(text, pos + 2);
                } else {
                    ++pos;
                    while (pos < n && isIdent(text[pos]) && text[pos] != u'$')
                        ++pos;
                }
                paint(from, pos, Property);
                from = pos;
            } else if (c == quote
                       && (!triple
                           || (pos + 2 < n && text[pos + 1] == quote && text[pos + 2] == quote))) {
                pos += triple ? 3 : 1;
                paint(from, pos, String);
                return pos;
            } else {
                ++pos;
            }
        }
        paint(from, n, String);
        if (triple)
            setCurrentBlockState(kInside | (quote == u'\'' ? kTripleSingle : kTripleDouble)
                                 | (raw ? kRawFlag : 0));
        return n;
    };

    const int previous = previousBlockState();
    if (previous > kComment)
        i = comment(0, 0, previous - kComment);
    else if (previous > 0 && (previous & kInside))
        i = string(0, 0, previous & kTripleSingle ? u'\'' : u'"', true, previous & kRawFlag);

    while (i < n) {
        const QChar c = text[i];
        const QChar next = i + 1 < n ? text[i + 1] : QChar();
        if (c == u'/' && next == u'/') {
            paint(i, n, Comment);
            return;
        }
        if (c == u'/' && next == u'*') {
            i = comment(i, i + 2, 1);
            continue;
        }
        const bool raw = c == u'r' && (next == u'\'' || next == u'"');
        if (raw || c == u'\'' || c == u'"') {
            const qsizetype q = raw ? i + 1 : i;
            const bool triple = q + 2 < n && text[q + 1] == text[q] && text[q + 2] == text[q];
            i = string(i, q + (triple ? 3 : 1), text[q], triple, raw);
            continue;
        }
        if (c.isDigit()) {
            static const QRegularExpression number(
                QStringLiteral(R"(0[xX][0-9a-fA-F_]+|[0-9][0-9_]*(\.[0-9][0-9_]*)?([eE][+-]?[0-9]+)?)"));
            const auto m = number.match(text, i, QRegularExpression::NormalMatch,
                                        QRegularExpression::AnchorAtOffsetMatchOption);
            paint(i, m.capturedEnd(), Number);
            i = m.capturedEnd();
            continue;
        }
        if (c == u'@' && isIdentStart(next)) {
            const qsizetype start = i++;
            while (i < n && (isIdent(text[i]) || text[i] == u'.'))
                ++i;
            paint(start, i, Annotation);
            continue;
        }
        if (isIdentStart(c)) {
            const qsizetype start = i;
            while (i < n && isIdent(text[i]))
                ++i;
            const QString word = text.mid(start, i - start);
            QStringView bare(word);
            while (bare.startsWith(u'_'))
                bare = bare.mid(1);
            if (dartKeywords().contains(word))
                paint(start, i, Keyword);
            else if (dartBuiltinTypes().contains(word) || (!bare.isEmpty() && bare[0].isUpper()))
                paint(start, i, Type);
            else if (i < n && text[i] == u'(')
                paint(start, i, Function);
            continue;
        }
        ++i;
    }
}

// Good enough for most languages, driven by what the plugin says.
void Highlighter::generic(const QString &text)
{
    enum { InComment = 1, InTripleSingle, InTripleDouble, InMultiline };
    const LanguageInfo &l = *m_language;
    const qsizetype n = text.size();
    qsizetype i = 0;

    const auto comment = [&](qsizetype start, qsizetype pos) {
        const qsizetype end = text.indexOf(l.blockClose, pos);
        if (end < 0)
            setCurrentBlockState(InComment);
        pos = end < 0 ? n : end + l.blockClose.size();
        paint(start, pos, Comment);
        return pos;
    };
    // state: what to remember if the string continues on the next line, or 0.
    const auto string = [&](qsizetype start, qsizetype pos, const QString &close, int state) {
        while (pos < n) {
            if (text[pos] == u'\\') {
                pos += 2;
            } else if (QStringView(text).sliced(pos).startsWith(close)) {
                pos += close.size();
                paint(start, pos, String);
                return pos;
            } else {
                ++pos;
            }
        }
        paint(start, n, String);
        if (state)
            setCurrentBlockState(state);
        return n;
    };

    const int previous = previousBlockState();
    if (previous == InComment)
        i = comment(0, 0);
    else if (previous == InTripleSingle || previous == InTripleDouble)
        i = string(0, 0, QString(3, previous == InTripleSingle ? u'\'' : u'"'), previous);
    else if (previous >= InMultiline && previous - InMultiline < l.multilineQuotes.size())
        i = string(0, 0, l.multilineQuotes.mid(previous - InMultiline, 1), previous);

    while (i < n) {
        const QChar c = text[i];
        const QStringView rest = QStringView(text).sliced(i);
        // Block comments first: in Lua "--[[" also starts with the line comment "--".
        if (!l.blockOpen.isEmpty() && rest.startsWith(l.blockOpen)) {
            i = comment(i, i + l.blockOpen.size());
            continue;
        }
        if (!l.lineComment.isEmpty() && rest.startsWith(l.lineComment)
            && !(l.commentAfterSpace && i > 0 && !text[i - 1].isSpace() && text[i - 1] != u';')) { // $# is not a comment
            paint(i, n, Comment);
            return;
        }
        if (c == u'"' || c == u'\'' || c == u'`') {
            if (rest.startsWith(u"\"\"\"") || (l.tripleSingleQuotes && rest.startsWith(u"'''"))) {
                i = string(i, i + 3, QString(3, c), c == u'"' ? InTripleDouble : InTripleSingle);
                continue;
            }
            if (l.lifetimes && c == u'\'') { // a character, or a lifetime such as 'a
                static const QRegularExpression character(QStringLiteral(R"('(\\[^']+|[^'\\])')"));
                const auto m = character.match(text, i, QRegularExpression::NormalMatch,
                                               QRegularExpression::AnchorAtOffsetMatchOption);
                if (!m.hasMatch()) {
                    ++i;
                    continue;
                }
            }
            const qsizetype multiline = l.multilineQuotes.indexOf(c);
            i = string(i, i + 1, c, multiline < 0 ? 0 : InMultiline + int(multiline));
            continue;
        }
        if (c.isDigit()) {
            const qsizetype start = i;
            while (i < n && (text[i].isLetterOrNumber() || text[i] == u'_'
                             || (text[i] == u'.' && i + 1 < n && text[i + 1].isDigit())))
                ++i;
            paint(start, i, Number);
            continue;
        }
        const bool prefixed = (c == u'#' || c == u'@' || c == u'!') && i + 1 < n && isIdentStart(text[i + 1]);
        if (prefixed || isIdentStart(c)) {
            const qsizetype start = i++;
            while (i < n && (isIdent(text[i]) || (c == u'@' && text[i] == u'-')))
                ++i;
            const QString word = text.sliced(start, i - start);
            if (m_keywords.contains(l.ignoreCase ? word.toUpper() : word))
                paint(start, i, Keyword);
            else if (c == u'@')
                paint(start, i, Annotation);
            else if (c == u'$')
                paint(start, i, Property);
            else if (c.isUpper())
                paint(start, i, Type);
            else if (!prefixed && i < n && text[i] == u'(')
                paint(start, i, Function);
            continue;
        }
        ++i;
    }
}

void Highlighter::yaml(const QString &text)
{
    static const QRegularExpression key(QStringLiteral(R"(^\s*(?:- +)*([\w.\-/ ]+|"[^"]*"|'[^']*')\s*:(?=\s|$))"));
    static const QRegularExpression value(QStringLiteral(
        R"("(?:\\.|[^"\\])*"|'(?:''|[^'])*'|(?:(?<=\s)|^)#.*$|(?<=[\s\[,])(?:true|false|null|[\^~<>=]*\d[\w.+\-]*)(?=[\s,\]]|$))"));
    qsizetype from = 0;
    if (const auto m = key.match(text); m.hasMatch()) {
        paint(m.capturedStart(1), m.capturedEnd(1), Property);
        from = m.capturedEnd();
    }
    for (auto it = value.globalMatch(text, from); it.hasNext();) {
        const auto m = it.next();
        const QChar c = m.capturedView().at(0);
        paint(m.capturedStart(), m.capturedEnd(),
              c == u'#' ? Comment : c == u'"' || c == u'\'' ? String : Number);
    }
}

void Highlighter::json(const QString &text)
{
    static const QRegularExpression token(QStringLiteral(
        R"(("(?:\\.|[^"\\])*")(\s*:)?|-?\b\d[\d.eE+\-]*|\b(?:true|false|null)\b)"));
    for (auto it = token.globalMatch(text); it.hasNext();) {
        const auto m = it.next();
        if (m.hasCaptured(1))
            paint(m.capturedStart(1), m.capturedEnd(1), m.hasCaptured(2) ? Property : String);
        else
            paint(m.capturedStart(), m.capturedEnd(), m.capturedView().at(0).isLetter() ? Keyword : Number);
    }
}

void Highlighter::xml(const QString &text)
{
    static const QRegularExpression token(QStringLiteral(
        R"(</?[\w:.\-]+|/?>|([\w:.\-]+)\s*=|"[^"]*"|'[^']*')"));
    qsizetype pos = 0;
    bool inComment = previousBlockState() > 0;
    while (pos < text.size() || inComment) {
        if (inComment) {
            const qsizetype end = text.indexOf(QStringLiteral("-->"), pos);
            const qsizetype start = qMax<qsizetype>(0, pos);
            if (end < 0) {
                paint(start, text.size(), Comment);
                setCurrentBlockState(1);
                return;
            }
            paint(start, end + 3, Comment);
            pos = end + 3;
            inComment = false;
            continue;
        }
        const qsizetype open = text.indexOf(QStringLiteral("<!--"), pos);
        const qsizetype stop = open < 0 ? text.size() : open;
        for (auto it = token.globalMatch(text, pos); it.hasNext();) {
            const auto m = it.next();
            if (m.capturedStart() >= stop)
                break;
            const QChar c = m.capturedView().at(0);
            if (m.hasCaptured(1))
                paint(m.capturedStart(1), m.capturedEnd(1), Property);
            else
                paint(m.capturedStart(), m.capturedEnd(), c == u'"' || c == u'\'' ? String : Keyword);
        }
        pos = stop;
        inComment = open >= 0;
    }
}

void Highlighter::markdown(const QString &text)
{
    static const QRegularExpression inlineToken(QStringLiteral(
        R"((`[^`]+`)|(\*\*[^*]+\*\*)|(!?\[[^\]]*\]\([^)]*\)))"));
    const bool fence = text.trimmed().startsWith(u"```");
    const bool inside = previousBlockState() == 1;
    if (fence || inside) {
        paint(0, text.size(), String);
        setCurrentBlockState(fence != inside ? 1 : 0);
        return;
    }
    if (text.startsWith(u'#')) {
        paint(0, text.size(), Keyword);
        return;
    }
    static const QRegularExpression item(QStringLiteral(R"(^\s*(?:[-*+](?:\s+\[[ xX]\])?|\d{1,9}[.)]|>)(?=\s|$))"));
    if (const auto m = item.match(text); m.hasMatch())
        paint(0, m.capturedEnd(), Number);
    for (auto it = inlineToken.globalMatch(text); it.hasNext();) {
        const auto m = it.next();
        paint(m.capturedStart(), m.capturedEnd(),
              m.hasCaptured(1) ? String : m.hasCaptured(2) ? Type : Function);
    }
}
