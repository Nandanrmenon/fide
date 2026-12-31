#include "highlighter.h"

#include <QFileInfo>
#include <QRegularExpression>
#include <QSet>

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

Highlighter::Highlighter(QTextDocument *document, Language language)
    : QSyntaxHighlighter(document), m_language(language)
{
    setDark(false);
}

Highlighter::Language Highlighter::languageFor(const QString &fileName)
{
    const QString ext = QFileInfo(fileName).suffix().toLower();
    if (ext == u"dart")
        return Language::Dart;
    if (ext == u"yaml" || ext == u"yml" || fileName.endsWith(u"pubspec.lock"))
        return Language::Yaml;
    if (ext == u"json" || ext == u"arb")
        return Language::Json;
    if (ext == u"xml" || ext == u"html" || ext == u"plist" || ext == u"svg")
        return Language::Xml;
    if (ext == u"md")
        return Language::Markdown;
    return Language::None;
}

void Highlighter::setDark(bool dark)
{
    static constexpr QRgb light[TokenCount] = {0xff9141ac, 0xff1a5fb4, 0xff26794a, 0xffb1460a,
                                               0xff77767b, 0xff005f87, 0xff8a6100, 0xff1a5fb4};
    static constexpr QRgb darkColors[TokenCount] = {0xffdc8add, 0xff78aeed, 0xff8ff0a4, 0xffffa348,
                                                    0xff9a9996, 0xff7fd4e8, 0xfff8e45c, 0xff99c1f1};
    for (int i = 0; i < TokenCount; ++i)
        m_formats[i].setForeground(QColor(dark ? darkColors[i] : light[i]));
    m_formats[Comment].setFontItalic(true);
    if (m_language != Language::None)
        rehighlight();
}

void Highlighter::paint(qsizetype start, qsizetype end, Token token)
{
    setFormat(int(start), int(end - start), m_formats[token]);
}

void Highlighter::highlightBlock(const QString &text)
{
    setCurrentBlockState(kNormal);
    switch (m_language) {
    case Language::Dart: dart(text); break;
    case Language::Yaml: yaml(text); break;
    case Language::Json: json(text); break;
    case Language::Xml: xml(text); break;
    case Language::Markdown: markdown(text); break;
    case Language::None: break;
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
    for (auto it = inlineToken.globalMatch(text); it.hasNext();) {
        const auto m = it.next();
        paint(m.capturedStart(), m.capturedEnd(),
              m.hasCaptured(1) ? String : m.hasCaptured(2) ? Type : Function);
    }
}
