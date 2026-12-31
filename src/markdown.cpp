#include "markdown.h"

#include "codeeditor.h"
#include "icons.h"
#include "settings.h"
#include "shortcuts.h"

#include <QClipboard>
#include <QDesktopServices>
#include <QDir>
#include <QFileInfo>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QImageReader>
#include <QNetworkAccessManager>
#include <QNetworkDiskCache>
#include <QNetworkReply>
#include <QPainter>
#include <QRegularExpression>
#include <QScrollBar>
#include <QAbstractTextDocumentLayout>
#include <QTextBlock>
#include <QTextTable>
#include <QToolButton>

#include <algorithm>
#include <optional>
#include <utility>

namespace {

// Spaces, the marker of a list item or quote, and the box of a task.
const QRegularExpression &itemPattern()
{
    static const QRegularExpression pattern(
        QStringLiteral(R"(^(\s*)(?:([-*+])\s+(\[[ xX]\]\s+)?|(\d{1,9})([.)])\s+|(>)\s?))"));
    return pattern;
}

void select(QPlainTextEdit *editor, int from, int to)
{
    QTextCursor cursor = editor->textCursor();
    cursor.setPosition(from);
    cursor.setPosition(to, QTextCursor::KeepAnchor);
    editor->setTextCursor(cursor);
}

QString textBetween(const QTextDocument *document, int from, int to)
{
    if (from < 0 || to >= document->characterCount())
        return {};
    QTextCursor cursor(document->findBlock(from));
    cursor.setPosition(from);
    cursor.setPosition(to, QTextCursor::KeepAnchor);
    return cursor.selectedText();
}

constexpr int kCodePadding = 12;
constexpr int kButton = 26;

bool isCode(const QTextBlock &block)
{
    const QTextBlockFormat format = block.blockFormat();
    return block.isValid() && (format.hasProperty(QTextFormat::BlockCodeFence)
                               || format.hasProperty(QTextFormat::BlockCodeLanguage) || format.nonBreakableLines());
}

// For neighbours. prepare() gives every snippet a language of its own.
bool sameSnippet(const QTextBlock &a, const QTextBlock &b)
{
    return isCode(a) && isCode(b)
        && a.blockFormat().stringProperty(QTextFormat::BlockCodeLanguage)
        == b.blockFormat().stringProperty(QTextFormat::BlockCodeLanguage);
}

// Qt waits for the end of tags such as <img> that have none, and loses the text after them.
QString closeTags(const QString &text)
{
    // Code comes first, so that tags in it are skipped.
    static const QRegularExpression tag(
        QStringLiteral(R"((`+)(?:(?!\n\s*\n)[^`])*\1|<(img|br|hr|input|source|wbr|col)\b([^<>]*?)\s*/?>)"),
        QRegularExpression::CaseInsensitiveOption);
    QString out;
    qsizetype done = 0;
    for (auto it = tag.globalMatch(text); it.hasNext();) {
        const auto match = it.next();
        if (!match.hasCaptured(2))
            continue;
        out += QStringView(text).sliced(done, match.capturedStart() - done);
        out += u'<' + match.captured(2) + match.captured(3) + QStringLiteral(" />");
        done = match.capturedEnd();
    }
    out += QStringView(text).sliced(done);
    return out;
}

// Changes what Qt would get wrong. The languages of code become numbers, or two snippets in
// a row would look like one.
QString prepare(const QString &text)
{
    static const QRegularExpression fence(QStringLiteral(R"(^((?:\s|>|[-*+]\s|\d+[.)]\s)*)(`{3,}|~{3,})([^`]*)$)"));
    QStringList lines = text.split(u'\n');
    QString open;
    int number = 0;
    QStringList out, prose;
    const auto finishProse = [&] {
        if (!prose.isEmpty())
            out << closeTags(prose.join(u'\n'));
        prose.clear();
    };
    for (QString &line : lines) {
        const auto match = fence.match(line);
        if (!match.hasMatch()) {
            (open.isEmpty() ? prose : out) << line;
            continue;
        }
        finishProse();
        const QString marker = match.captured(2);
        if (open.isEmpty()) {
            open = marker;
            line = match.captured(1) + marker + QString::number(++number);
        } else if (marker.startsWith(open) && match.captured(3).trimmed().isEmpty()) {
            open.clear();
        }
        out << line;
    }
    finishProse();
    return out.join(u'\n');
}

bool hasImage(const QTextBlock &block)
{
    for (auto it = block.begin(); !it.atEnd(); ++it)
        if (it.fragment().charFormat().isImageFormat())
            return true;
    return false;
}

// The lines of the selection. One that ends at the start of a line does not include it.
QList<QTextBlock> selectedBlocks(const QPlainTextEdit *editor)
{
    const QTextCursor cursor = editor->textCursor();
    QTextBlock block = editor->document()->findBlock(cursor.selectionStart());
    QList<QTextBlock> out = {block};
    while ((block = block.next()).isValid() && block.position() < cursor.selectionEnd())
        out << block;
    return out;
}

} // namespace

// ---- Editing ----

void Markdown::toggleInline(QPlainTextEdit *editor, const QString &marker)
{
    const QTextDocument *document = editor->document();
    QTextCursor cursor = editor->textCursor();
    const int length = int(marker.size());
    if (!cursor.hasSelection())
        cursor.select(QTextCursor::WordUnderCursor);
    int from = cursor.selectionStart(), to = cursor.selectionEnd();
    // The spaces around it stay outside, or it would not count as Markdown.
    const QString selected = textBetween(document, from, to);
    if (const QString trimmed = selected.trimmed(); !trimmed.isEmpty()) {
        from += int(selected.indexOf(trimmed));
        to = from + int(trimmed.size());
    }
    const QString text = textBetween(document, from, to);

    cursor.beginEditBlock();
    if (textBetween(document, from - length, from) == marker && textBetween(document, to, to + length) == marker) {
        cursor.setPosition(from - length);
        cursor.setPosition(to + length, QTextCursor::KeepAnchor);
        cursor.insertText(text);
        from -= length;
        to -= length;
    } else if (text.size() > 2 * length && text.startsWith(marker) && text.endsWith(marker)) {
        cursor.setPosition(from);
        cursor.setPosition(to, QTextCursor::KeepAnchor);
        cursor.insertText(text.mid(length, text.size() - 2 * length));
        to -= 2 * length;
    } else {
        cursor.setPosition(to);
        cursor.insertText(marker);
        cursor.setPosition(from);
        cursor.insertText(marker);
        from += length;
        to += length;
    }
    cursor.endEditBlock();
    select(editor, from, to);
}

void Markdown::insertLink(QPlainTextEdit *editor)
{
    QTextCursor cursor = editor->textCursor();
    const QString text = cursor.selectedText();
    const int start = cursor.selectionStart();
    static const QRegularExpression address(QStringLiteral(R"(^(https?://|mailto:)\S+$)"));
    if (address.match(text).hasMatch()) {
        cursor.insertText(QStringLiteral("[](%1)").arg(text));
        select(editor, start + 1, start + 1);
        return;
    }
    const QString target = QStringLiteral("url");
    cursor.insertText(u'[' + text + QStringLiteral("](") + target + u')');
    if (text.isEmpty())
        select(editor, start + 1, start + 1);
    else
        select(editor, cursor.position() - 1 - int(target.size()), cursor.position() - 1);
}

void Markdown::cycleHeading(QPlainTextEdit *editor)
{
    static const QRegularExpression heading(QStringLiteral(R"(^(#{1,6})\s+)"));
    QTextCursor cursor(editor->textCursor().block());
    const auto match = heading.match(cursor.block().text());
    const qsizetype level = match.capturedLength(1);
    cursor.setPosition(cursor.position() + int(match.capturedLength()), QTextCursor::KeepAnchor);
    cursor.insertText(level >= 3 ? QString() : QString(level + 1, u'#') + u' ');
}

void Markdown::toggleLines(QPlainTextEdit *editor, Line kind)
{
    QList<QTextBlock> blocks = selectedBlocks(editor);
    if (blocks.size() > 1)
        blocks.removeIf([](const QTextBlock &block) { return block.text().trimmed().isEmpty(); });
    const auto kindOf = [](const QRegularExpressionMatch &m) -> std::optional<Line> {
        if (!m.hasMatch())
            return {};
        return m.hasCaptured(6) ? Line::Quote : m.hasCaptured(4) ? Line::Number
            : m.hasCaptured(3)  ? Line::Task : Line::Bullet;
    };
    const bool remove = std::all_of(blocks.begin(), blocks.end(), [&](const QTextBlock &block) {
        return kindOf(itemPattern().match(block.text())) == kind;
    });
    QTextCursor cursor = editor->textCursor();
    cursor.beginEditBlock();
    int number = 1;
    for (const QTextBlock &block : std::as_const(blocks)) {
        const auto match = itemPattern().match(block.text());
        const QString text = block.text();
        qsizetype indent = 0;
        while (indent < text.size() && text[indent].isSpace())
            ++indent;
        // One kind of list replaces another, but a quote goes around it.
        const bool replace = remove || (kind != Line::Quote && match.hasMatch() && !match.hasCaptured(6));
        cursor.setPosition(block.position() + int(indent));
        if (replace)
            cursor.setPosition(block.position() + int(match.capturedEnd()), QTextCursor::KeepAnchor);
        cursor.insertText(remove ? QString()
                          : kind == Line::Bullet ? QStringLiteral("- ")
                          : kind == Line::Task   ? QStringLiteral("- [ ] ")
                          : kind == Line::Quote  ? QStringLiteral("> ")
                                                 : QStringLiteral("%1. ").arg(number++));
    }
    cursor.endEditBlock();
}

bool Markdown::newLine(QPlainTextEdit *editor)
{
    QTextCursor cursor = editor->textCursor();
    const QString line = cursor.block().text();
    const auto match = itemPattern().match(line);
    if (cursor.hasSelection() || !match.hasMatch() || cursor.positionInBlock() < match.capturedEnd())
        return false;
    cursor.beginEditBlock();
    if (QStringView(line).sliced(match.capturedEnd()).trimmed().isEmpty()) {
        cursor.movePosition(QTextCursor::StartOfBlock);
        cursor.movePosition(QTextCursor::EndOfBlock, QTextCursor::KeepAnchor);
        cursor.removeSelectedText();
    } else {
        QString next = match.captured();
        if (match.hasCaptured(3))
            next.replace(QChar(u'x'), QChar(u' '), Qt::CaseInsensitive);
        else if (match.hasCaptured(4))
            next = match.captured(1) + QString::number(match.captured(4).toInt() + 1) + match.captured(5) + u' ';
        cursor.insertText(u'\n' + next);
    }
    cursor.endEditBlock();
    editor->setTextCursor(cursor);
    editor->ensureCursorVisible();
    return true;
}

QString Markdown::anchor(const QString &heading)
{
    QString out;
    for (const QChar c : heading.trimmed().toLower())
        if (c.isLetterOrNumber() || c == u'-' || c == u'_')
            out += c;
        else if (c == u' ')
            out += u'-';
    return out;
}

// ---- Preview ----

MarkdownPreview::MarkdownPreview(QWidget *parent) : QTextBrowser(parent)
{
    setObjectName(QStringLiteral("markdownPreview"));
    setFrameShape(QFrame::NoFrame);
    setOpenLinks(false);
    setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOn); // or the width would change with the text
    document()->setDocumentMargin(20);
    m_timer.setSingleShot(true);
    m_timer.setInterval(200);
    connect(&m_timer, &QTimer::timeout, this, &MarkdownPreview::render);
    m_download.setSingleShot(true);
    connect(&m_download, &QTimer::timeout, this, &MarkdownPreview::download);
    connect(this, &QTextBrowser::anchorClicked, this, &MarkdownPreview::open);
}

void MarkdownPreview::setEditor(CodeEditor *editor)
{
    if (editor == m_editor)
        return;
    if (m_editor) {
        m_editor->disconnect(this);
        m_editor->document()->disconnect(this);
        m_editor->verticalScrollBar()->disconnect(this);
    }
    m_editor = editor;
    m_timer.stop();
    m_download.stop();
    m_download.setInterval(0);
    m_wanted.clear();
    m_downloaded.clear();
    m_replies = std::make_unique<QObject>();
    if (!editor) {
        forgetSnippets();
        m_headings.clear();
        clear();
        return;
    }
    connect(editor->document(), &QTextDocument::contentsChanged, this, [this] {
        m_download.setInterval(1000); // not for every letter of an address
        m_timer.start();
    });
    connect(editor->verticalScrollBar(), &QScrollBar::valueChanged, this, &MarkdownPreview::follow);
    render();
}

void MarkdownPreview::render()
{
    if (!m_editor)
        return;
    QString text = m_editor->text();
    // Settings of site generators at the start are not part of the page.
    static const QRegularExpression frontMatter(QStringLiteral(R"(\A---\n(?:.*\n)*?---(?:\n|\z))"));
    const qsizetype skipped = frontMatter.match(text).capturedLength();
    const int firstLine = int(QStringView(text).first(skipped).count(u'\n'));
    text.remove(0, skipped);
    // GitHub's notes, which Qt does not know.
    static const QRegularExpression note(QStringLiteral(R"(^(\s*>\s*)\[!(NOTE|TIP|IMPORTANT|WARNING|CAUTION)\][ \t]*$)"),
                                         QRegularExpression::MultilineOption);
    const QString source = text;
    text.replace(note, QStringLiteral("\\1**\\2**  "));
    m_width = viewport()->width();
    m_download.stop();
    m_wanted.clear();
    forgetSnippets();
    m_headings.clear();
    document()->clear(); // and with it images that may have changed
    document()->setMarkdown(prepare(text), QTextDocument::MarkdownDialectGitHub);
    style();
    findSnippets();
    findHeadings(source, firstLine);
    follow();
}

void MarkdownPreview::forgetSnippets()
{
    for (const Snippet &snippet : std::as_const(m_snippets)) {
        snippet.button->hide();
        snippet.button->deleteLater();
    }
    m_snippets.clear();
}

void MarkdownPreview::findSnippets()
{
    forgetSnippets();
    for (QTextBlock block = document()->begin(); block.isValid(); block = block.next()) {
        if (!isCode(block))
            continue;
        const int first = block.blockNumber();
        QStringList lines = {block.text()};
        while (sameSnippet(block, block.next())) {
            block = block.next();
            lines << block.text();
        }
        auto *button = new QToolButton(viewport());
        button->setObjectName(QStringLiteral("copyCode"));
        button->setIcon(Icons::get(Icons::Copy));
        button->setToolTip(tr("Copy"));
        button->setAccessibleName(tr("Copy"));
        button->setAutoRaise(true);
        button->setCursor(Qt::ArrowCursor);
        button->setFocusPolicy(Qt::NoFocus);
        button->resize(kButton, kButton);
        connect(button, &QToolButton::clicked, button, [button, code = lines.join(u'\n')] {
            QGuiApplication::clipboard()->setText(code);
            button->setIcon(Icons::get(Icons::Check));
            QTimer::singleShot(1500, button, [button] { button->setIcon(Icons::get(Icons::Copy)); });
        });
        m_snippets << Snippet{first, block.blockNumber(), button};
    }
    placeButtons();
}

QRectF MarkdownPreview::area(const Snippet &snippet) const
{
    const QAbstractTextDocumentLayout *layout = document()->documentLayout();
    const QTextBlock first = document()->findBlockByNumber(snippet.first);
    const QRectF top = layout->blockBoundingRect(first);
    const QRectF bottom = layout->blockBoundingRect(document()->findBlockByNumber(snippet.last));
    // The rectangles of blocks ignore the indentation in lists.
    const qreal left = first.layout()->lineCount() ? top.left() + first.layout()->lineAt(0).x() : top.left();
    const qreal right = viewport()->width() - document()->documentMargin();
    return QRectF(QPointF(left - kCodePadding, top.top() - kCodePadding), QPointF(right, bottom.bottom() + kCodePadding))
        .translated(-horizontalScrollBar()->value(), -verticalScrollBar()->value());
}

void MarkdownPreview::placeButtons()
{
    for (const Snippet &snippet : std::as_const(m_snippets)) {
        const QRectF code = area(snippet);
        snippet.button->move(int(code.right()) - kButton - 5, int(code.top()) + 7);
        snippet.button->show();
    }
}

void MarkdownPreview::paintEvent(QPaintEvent *event)
{
    {
        QPainter painter(viewport());
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setPen(Qt::NoPen);
        QColor color = palette().color(QPalette::Text);
        color.setAlphaF(0.07f);
        painter.setBrush(color);
        for (const Snippet &snippet : std::as_const(m_snippets))
            if (const QRectF code = area(snippet); code.intersects(event->rect()))
                painter.drawRoundedRect(code, 6, 6);
    }
    QTextBrowser::paintEvent(event);
}

void MarkdownPreview::scrollContentsBy(int dx, int dy)
{
    QTextBrowser::scrollContentsBy(dx, dy);
    placeButtons();
}

void MarkdownPreview::findHeadings(const QString &text, int firstLine)
{
    static const QRegularExpression heading(QStringLiteral(R"(^ {0,3}(#{1,6}(\s|$)|<h[1-6][\s>]))"));
    static const QRegularExpression fence(QStringLiteral(R"(^\s*(```|~~~))"));
    QList<int> lines, blocks;
    bool code = false;
    int number = firstLine;
    for (const QStringView line : QStringView(text).split(u'\n')) {
        if (fence.matchView(line).hasMatch())
            code = !code;
        else if (!code && heading.matchView(line).hasMatch())
            lines << number;
        ++number;
    }
    for (QTextBlock block = document()->begin(); block.isValid(); block = block.next())
        if (block.blockFormat().headingLevel() > 0)
            blocks << block.blockNumber();
    m_headings.clear();
    if (lines.size() == blocks.size())
        for (qsizetype i = 0; i < lines.size(); ++i)
            m_headings << qMakePair(lines[i], blocks[i]);
}

// Images are already as wide as the page at most, but columns are narrower.
void MarkdownPreview::fitImages(QTextTable *table)
{
    const double space = (viewport()->width() - 2 * document()->documentMargin()) / table->columns() - 16;
    QTextCursor cursor(document());
    for (QTextBlock block = table->firstCursorPosition().block();
         block.isValid() && block.position() <= table->lastPosition(); block = block.next()) {
        QList<QTextFragment> images;
        for (auto it = block.begin(); !it.atEnd(); ++it)
            if (it.fragment().charFormat().isImageFormat())
                images << it.fragment();
        for (const QTextFragment &fragment : std::as_const(images)) {
            QTextImageFormat format = fragment.charFormat().toImageFormat();
            const QImage image = loadResource(QTextDocument::ImageResource, QUrl(format.name())).value<QImage>();
            if (image.width() <= space)
                continue;
            format.setWidth(space);
            format.setHeight(image.height() * space / image.width());
            cursor.setPosition(fragment.position());
            cursor.setPosition(fragment.position() + fragment.length(), QTextCursor::KeepAnchor);
            cursor.setCharFormat(format);
        }
    }
}

// Qt only sets the fonts.
void MarkdownPreview::style()
{
    const QColor codeColor = [this] {
        QColor color = palette().color(QPalette::Text);
        color.setAlphaF(0.08f);
        return color;
    }();
    QColor quoteColor = palette().color(QPalette::Text);
    quoteColor.setAlphaF(0.65f);
    QTextCursor cursor(document());
    cursor.beginEditBlock();
    for (QTextBlock block = document()->begin(); block.isValid(); block = block.next()) {
        const QTextBlockFormat old = block.blockFormat();
        const bool code = isCode(block);
        QTextBlockFormat format;
        if (code) {
            // The background is painted around these margins, see findSnippets().
            const bool first = !sameSnippet(block.previous(), block), last = !sameSnippet(block, block.next());
            format.setTopMargin(first ? kCodePadding + 6 : 0);
            // Of two margins only the larger one counts, so it has to hold the padding of both.
            format.setBottomMargin(!last ? 0 : isCode(block.next()) ? 2 * kCodePadding + 8 : kCodePadding + 12);
            format.setLeftMargin(old.leftMargin() + kCodePadding);
            format.setRightMargin(kCodePadding + kButton); // the text stays clear of the button
            format.setNonBreakableLines(false);
            format.setProperty(QTextFormat::BlockCodeFence, QStringLiteral("`")); // still tells that it is code
        } else {
            if (!hasImage(block)) // it would add space below the image
                format.setLineHeight(125, QTextBlockFormat::ProportionalHeight);
            if (old.headingLevel() > 0) {
                format.setTopMargin(18);
                format.setBottomMargin(8);
            }
        }
        cursor.setPosition(block.position());
        cursor.mergeBlockFormat(format);
        const bool quote = old.intProperty(QTextFormat::BlockQuoteLevel) > 0;
        QList<QPair<int, int>> inlineCode;
        for (auto it = block.begin(); !it.atEnd(); ++it)
            if (!code && it.fragment().charFormat().fontFixedPitch())
                inlineCode << qMakePair(it.fragment().position(), it.fragment().length());
        if (quote) {
            QTextCharFormat muted;
            muted.setForeground(quoteColor);
            cursor.movePosition(QTextCursor::EndOfBlock, QTextCursor::KeepAnchor);
            cursor.mergeCharFormat(muted);
        }
        for (const auto &[position, length] : std::as_const(inlineCode)) {
            QTextCharFormat background;
            background.setBackground(codeColor);
            cursor.setPosition(position);
            cursor.setPosition(position + length, QTextCursor::KeepAnchor);
            cursor.mergeCharFormat(background);
        }
    }
    const QList<QTextFrame *> frames = document()->rootFrame()->childFrames();
    for (QTextFrame *frame : frames) {
        if (auto *table = qobject_cast<QTextTable *>(frame)) {
            QTextTableFormat format = table->format();
            format.setCellPadding(6);
            format.setCellSpacing(0);
            format.setBorder(1);
            format.setBorderCollapse(true);
            format.setBorderStyle(QTextFrameFormat::BorderStyle_Solid);
            format.setBorderBrush(palette().color(QPalette::Mid));
            table->setFormat(format);
            fitImages(table);
        }
    }
    cursor.endEditBlock();
}

void MarkdownPreview::follow()
{
    if (!m_editor)
        return;
    const QScrollBar *from = m_editor->verticalScrollBar();
    if (from->value() == from->minimum() || from->value() == from->maximum()) {
        verticalScrollBar()->setValue(from->value() == from->minimum() ? 0 : verticalScrollBar()->maximum());
        return;
    }
    // Between the headings around the first visible line, in proportion.
    const int line = m_editor->cursorForPosition(QPoint(0, 0)).blockNumber();
    double before = 0, after = m_editor->blockCount();
    double top = 0, bottom = document()->size().height();
    for (const auto &[editorLine, blockNumber] : std::as_const(m_headings)) {
        const double y = document()->documentLayout()->blockBoundingRect(document()->findBlockByNumber(blockNumber)).top();
        if (editorLine > line) {
            after = editorLine;
            bottom = y;
            break;
        }
        before = editorLine;
        top = y;
    }
    verticalScrollBar()->setValue(qRound(top + (bottom - top) * (line - before) / qMax(1.0, after - before)));
}

QVariant MarkdownPreview::loadResource(int type, const QUrl &name)
{
    if (type != QTextDocument::ImageResource || !m_editor)
        return {};
    const QImage found = image(name);
    if (found.isNull())
        return {};
    const int space = qMax(50, viewport()->width() - 2 * int(document()->documentMargin()) - 4);
    return found.width() > space ? found.scaledToWidth(space, Qt::SmoothTransformation) : found;
}

QImage MarkdownPreview::image(const QUrl &url)
{
    if (url.scheme() == u"https" || url.scheme() == u"http") {
        if (const auto known = m_downloaded.constFind(url); known != m_downloaded.constEnd())
            return *known;
        m_wanted << url;
        m_download.start();
        return {};
    }
    if (!url.isRelative() && !url.isLocalFile())
        return {};
    const QString name = url.isLocalFile() ? url.toLocalFile() : url.path(QUrl::FullyDecoded);
    QDir folder = QFileInfo(m_editor->path()).dir();
    QString file = folder.filePath(name);
    // On GitLab and GitHub these start at the top of the repository.
    if (url.isRelative() && name.startsWith(u'/')) {
        while (!folder.exists(QStringLiteral(".git")) && !QFileInfo::exists(folder.path() + name) && folder.cdUp()) { }
        file = folder.path() + name;
    }
    QImageReader reader(file);
    reader.setDecideFormatFromContent(true);
    reader.setAutoTransform(true);
    return reader.read();
}

void MarkdownPreview::download()
{
    static QNetworkAccessManager *network = [] {
        auto *manager = new QNetworkAccessManager(qApp);
        auto *cache = new QNetworkDiskCache(manager);
        cache->setCacheDirectory(Settings::dataDir() + QStringLiteral("/image-cache"));
        manager->setCache(cache);
        return manager;
    }();
    constexpr qint64 largest = 20 * 1024 * 1024;
    for (const QUrl &url : std::exchange(m_wanted, {})) {
        m_downloaded.insert(url, {});
        QNetworkRequest request(url);
        request.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("Fide"));
        request.setAttribute(QNetworkRequest::CookieLoadControlAttribute, QNetworkRequest::Manual);
        request.setAttribute(QNetworkRequest::CookieSaveControlAttribute, QNetworkRequest::Manual);
        request.setTransferTimeout(20000);
        QNetworkReply *reply = network->get(request);
        reply->setParent(m_replies.get());
        connect(reply, &QNetworkReply::downloadProgress, reply, [reply](qint64 received, qint64) {
            if (received > largest)
                reply->abort();
        });
        connect(reply, &QNetworkReply::finished, this, [this, reply, url] {
            reply->deleteLater();
            if (reply->error() != QNetworkReply::NoError)
                return;
            QImageReader reader(reply);
            reader.setDecideFormatFromContent(true);
            reader.setAutoTransform(true);
            const QImage image = reader.read();
            if (image.isNull())
                return;
            m_downloaded[url] = image;
            m_timer.start(); // renders once for several that arrive together
        });
    }
}

void MarkdownPreview::open(const QUrl &url)
{
    const QString scheme = url.scheme();
    if (scheme == u"http" || scheme == u"https" || scheme == u"mailto") {
        QDesktopServices::openUrl(url);
    } else if (url.isRelative() && url.path().isEmpty()) {
        const QString wanted = url.fragment(QUrl::FullyDecoded).toLower();
        for (QTextBlock block = document()->begin(); block.isValid(); block = block.next()) {
            if (block.blockFormat().headingLevel() > 0 && Markdown::anchor(block.text()) == wanted) {
                const QRectF area = document()->documentLayout()->blockBoundingRect(block);
                verticalScrollBar()->setValue(int(area.top()));
                return;
            }
        }
    } else if (m_editor && (url.isRelative() || url.isLocalFile())) {
        const QString file = url.isLocalFile() ? url.toLocalFile() : url.path(QUrl::FullyDecoded);
        const QFileInfo info(QFileInfo(m_editor->path()).dir(), file);
        if (info.isFile())
            emit fileRequested(QDir::cleanPath(info.absoluteFilePath()));
    }
}

void MarkdownPreview::changeEvent(QEvent *event)
{
    QTextBrowser::changeEvent(event);
    if (event->type() == QEvent::PaletteChange || event->type() == QEvent::FontChange)
        m_timer.start();
}

void MarkdownPreview::resizeEvent(QResizeEvent *event)
{
    QTextBrowser::resizeEvent(event);
    placeButtons();
    if (viewport()->width() != m_width) // images are as wide as there is space
        m_timer.start();
}

// ---- Buttons ----

MarkdownBar::MarkdownBar(QWidget *parent) : QWidget(parent), m_preview(new QToolButton)
{
    setObjectName(QStringLiteral("markdownBar"));
    // The buttons that do not fit are cut off instead of making the window wider.
    setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
    auto *layout = new QHBoxLayout(this);
    layout->setContentsMargins(8, 4, 8, 4);
    layout->setSpacing(2);
    const auto add = [&](const QString &text, const QString &toolTip, auto action) {
        auto *button = new QToolButton;
        button->setText(text);
        button->setToolTip(toolTip);
        button->setAutoRaise(true);
        button->setFocusPolicy(Qt::NoFocus);
        connect(button, &QToolButton::clicked, this, [this, action] {
            if (m_editor) {
                action(m_editor.data());
                m_editor->setFocus();
            }
        });
        layout->addWidget(button);
        return button;
    };
    const auto inlined = [](const char *marker) {
        return [marker](QPlainTextEdit *editor) { Markdown::toggleInline(editor, QString::fromLatin1(marker)); };
    };
    const auto lines = [](Markdown::Line kind) {
        return [kind](QPlainTextEdit *editor) { Markdown::toggleLines(editor, kind); };
    };
    QToolButton *bold = add(tr("B"), tr("Bold"), inlined("**"));
    QToolButton *italic = add(tr("I"), tr("Italic"), inlined("_"));
    QToolButton *strike = add(tr("S"), tr("Strikethrough"), inlined("~~"));
    QFont font = bold->font();
    font.setBold(true);
    bold->setFont(font);
    font = italic->font();
    font.setItalic(true);
    italic->setFont(font);
    font = strike->font();
    font.setStrikeOut(true);
    strike->setFont(font);
    add(tr("Code"), tr("Code"), inlined("`"));
    QToolButton *link = add(tr("Link"), tr("Link"), Markdown::insertLink);
    m_shortcuts = {{bold, QStringLiteral("markdown.bold")}, {italic, QStringLiteral("markdown.italic")}, {link, QStringLiteral("markdown.link")}};
    add(tr("Heading"), tr("Heading; again for a smaller one"), Markdown::cycleHeading);
    add(tr("List"), tr("Bulleted list"), lines(Markdown::Line::Bullet));
    add(tr("Numbers"), tr("Numbered list"), lines(Markdown::Line::Number));
    add(tr("Tasks"), tr("List with checkboxes"), lines(Markdown::Line::Task));
    add(tr("Quote"), tr("Quote"), lines(Markdown::Line::Quote));
    layout->addStretch(1);
    m_preview->setText(tr("Preview"));
    m_preview->setCheckable(true);
    m_preview->setAutoRaise(true);
    m_preview->setFocusPolicy(Qt::NoFocus);
    connect(m_preview, &QToolButton::clicked, this, &MarkdownBar::previewToggled);
    layout->addWidget(m_preview);
    hide();
}

void MarkdownBar::setEditor(CodeEditor *editor)
{
    m_editor = editor;
    setVisible(editor);
    for (const auto &[button, id] : std::as_const(m_shortcuts)) { // the user may have changed them
        const QString name = Shortcuts::command(id).name, keys = Shortcuts::keys(id).toString(QKeySequence::NativeText);
        button->setToolTip(keys.isEmpty() ? name : QStringLiteral("%1 (%2)").arg(name, keys));
    }
}

void MarkdownBar::setPreviewShown(bool shown)
{
    m_preview->setChecked(shown);
}
