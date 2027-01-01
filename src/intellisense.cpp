#include "intellisense.h"

#include "codeeditor.h"
#include "lspclient.h"
#include "popuplist.h"

#include <QHelpEvent>
#include <QInputDialog>
#include <QJsonArray>
#include <QLabel>
#include <QRegularExpression>
#include <QScrollBar>
#include <QTextBlock>
#include <QTextDocument>
#include <QToolTip>

#include <functional>
#include <memory>

namespace {

constexpr int kMaxCompletions = 80;

bool isWord(QChar c)
{
    return c.isLetterOrNumber() || c == u'_' || c == u'$';
}

// The column where the word that ends at the end of the text starts.
int wordStart(const QString &before)
{
    qsizetype i = before.size();
    while (i > 0 && isWord(before[i - 1]))
        --i;
    return int(i);
}

struct Kind { const char16_t *badge; QRgb color; };

Kind kindOf(int kind)
{
    static constexpr QRgb blue = 0xff3584e4, green = 0xff2ec27e, orange = 0xffe66100, gray = 0xff808080,
                          purple = 0xff9141ac;
    switch (kind) {
    case 2: return {u"m", blue};
    case 3: return {u"ƒ", blue};
    case 4: return {u"c", blue};
    case 5: case 10: return {u"p", green};
    case 6: return {u"v", green};
    case 7: case 22: return {u"C", orange};
    case 8: return {u"I", orange};
    case 13: case 20: return {u"E", orange};
    case 14: return {u"k", purple};
    case 15: return {u"s", purple};
    case 21: return {u"K", green};
    case 25: return {u"T", orange};
    default: return {u"·", gray};
    }
}

QString detailOf(const QJsonObject &item)
{
    const QString description = item[u"labelDetails"][u"description"].toString();
    return description.isEmpty() ? item[u"detail"].toString() : description;
}

QString hoverText(const QJsonValue &contents)
{
    if (contents.isString())
        return contents.toString();
    if (contents.isArray()) {
        QStringList parts;
        const QJsonArray array = contents.toArray();
        for (const QJsonValue &part : array)
            parts << hoverText(part);
        parts.removeAll(QString());
        return parts.join(QStringLiteral("\n\n"));
    }
    const QString value = contents[u"value"].toString();
    const QString language = contents[u"language"].toString();
    return language.isEmpty() ? value : QStringLiteral("```%1\n%2\n```").arg(language, value);
}

// The snippets of the user in the form of the ones a server sends.
QList<QJsonObject> ownSnippets(const CodeEditor *editor)
{
    QList<QJsonObject> out;
    const QString line = editor->textCursor().block().text();
    qsizetype blank = 0;
    while (blank < line.size() && line[blank].isSpace())
        ++blank;
    const Settings::Editor &settings = editor->settings();
    const QString step = settings.insertSpaces ? QString(settings.tabWidth, u' ') : QStringLiteral("\t");
    const QList<Snippets::Entry> entries = Snippets::forLanguage(editor->language()->id);
    for (const Snippets::Entry &entry : entries)
        out << QJsonObject{{QStringLiteral("label"), entry.word},
                           {QStringLiteral("kind"), 15},
                           {QStringLiteral("detail"), entry.text.simplified().left(60)},
                           {QStringLiteral("insertText"), Snippets::indented(entry.text, line.left(blank), step)},
                           {QStringLiteral("insertTextFormat"), 2}};
    return out;
}

QString markdownToHtml(const QString &markdown)
{
    QTextDocument doc;
    doc.setMarkdown(markdown, QTextDocument::MarkdownFeatures(QTextDocument::MarkdownDialectGitHub)
                                  | QTextDocument::MarkdownNoHTML);
    return doc.toHtml();
}

} // namespace

// ---- Helpers with their own tests ----

int completionScore(const QString &query, const QString &text)
{
    if (query.isEmpty() || text.startsWith(query))
        return 0;
    if (text.startsWith(query, Qt::CaseInsensitive))
        return 1;
    if (text.isEmpty() || text[0].toLower() != query[0].toLower())
        return -1;
    qsizetype at = 0;
    for (const QChar c : query) {
        at = text.indexOf(c, at, Qt::CaseInsensitive);
        if (at < 0)
            return -1;
        ++at;
    }
    return 2;
}

// ---- Setup and document sync ----

Intellisense::Intellisense(CodeEditor *editor)
    : QObject(editor), m_editor(editor), m_uri(Lsp::uriFromPath(editor->path())), m_completion(new PopupList(editor)), m_actions(new PopupList(editor)),
      m_signature(new QLabel(editor))
{
    m_signature->setTextFormat(Qt::RichText);
    m_signature->setFrameShape(QFrame::Box);
    m_signature->setAutoFillBackground(true);
    m_signature->setBackgroundRole(QPalette::ToolTipBase);
    m_signature->setForegroundRole(QPalette::ToolTipText);
    m_signature->setMargin(6);
    m_signature->setWordWrap(true);
    m_signature->hide();
    m_editor->viewport()->setMouseTracking(true);

    m_syncTimer.setSingleShot(true);
    m_syncTimer.setInterval(300);
    connect(&m_syncTimer, &QTimer::timeout, this, &Intellisense::flush);
    m_updateTimer.setSingleShot(true);
    m_updateTimer.setInterval(90);
    connect(&m_updateTimer, &QTimer::timeout, this, [this] { update(false); });
    m_resolveTimer.setSingleShot(true);
    m_resolveTimer.setInterval(120);
    connect(&m_resolveTimer, &QTimer::timeout, this, [this] {
        const int id = m_completion->currentId();
        // The list may have been closed, and its items dropped, since the timer was started.
        if (!isReady() || !m_completion->isVisible() || id < 0 || id >= m_session.items.size() || m_resolved.contains(id)
            || !m_session.items[id].contains(u"data"))
            return;
        const int request = m_completionRequest;
        flush();
        m_client->request(QStringLiteral("completionItem/resolve"), m_session.items[id], this,
                          [this, id, request](const QJsonValue &result) {
                              if (request != m_completionRequest || !result.isObject())
                                  return;
                              m_resolved[id] = result.toObject();
                              if (m_completion->isVisible() && m_completion->currentId() == id)
                                  completionSelected();
                          });
    });

    m_hintsTimer.setSingleShot(true);
    m_hintsTimer.setInterval(500);
    connect(&m_hintsTimer, &QTimer::timeout, this, &Intellisense::requestHints);
    // It outlives this when the language of the file changes.
    editor->askForPlaces = [self = QPointer(this)](QPoint position, const std::function<void(const QList<QPair<int, int>> &)> &done) {
        return self && self->requestPlaces(position, done);
    };

    connect(editor->document(), &QTextDocument::contentsChanged, this, [this] {
        m_dirty = true;
        m_syncTimer.start();
        m_hintsTimer.start();
    });
    connect(editor, &CodeEditor::typed, &m_updateTimer, qOverload<>(&QTimer::start));
    connect(editor, &QPlainTextEdit::cursorPositionChanged, this, [this] {
        m_actions->hide();
        if (!m_completion->isVisible())
            return;
        const QPoint cursor = m_editor->cursorPosition();
        const QString before = m_editor->textCursor().block().text().left(cursor.x());
        if (QPoint(wordStart(before), cursor.y()) != m_session.start)
            m_completion->hide();
    });
    connect(editor, &QPlainTextEdit::updateRequest, this, [this](const QRect &, int dy) {
        if (dy)
            hidePopups();
    });
    connect(m_completion, &PopupList::currentChanged, this, &Intellisense::completionSelected);
    connect(m_completion, &PopupList::activated, this, [this](int id) { accept(m_session.items[id]); });
    editor->installEventFilter(this);
    editor->viewport()->installEventFilter(this);
}

Intellisense::~Intellisense()
{
    leaveClient(); // the editor may be half gone already
    delete m_completion;
    delete m_actions;
    delete m_signature;
}

bool Intellisense::isReady() const
{
    return m_client && m_client->isReady() && m_version > 0;
}

void Intellisense::leaveClient()
{
    if (!m_client)
        return;
    if (isReady())
        m_client->notify(QStringLiteral("textDocument/didClose"), documentParams());
    m_client->disconnect(this);
}

void Intellisense::setClient(LspClient *client)
{
    leaveClient();
    m_client = client;
    m_version = 0;
    ++m_completionRequest;
    ++m_hintsRequest;
    m_editor->setHints({});
    if (!client)
        return;
    connect(client, &LspClient::ready, this, &Intellisense::open);
    connect(client, &LspClient::hintsChanged, this, &Intellisense::updateHints);
    connect(client, &LspClient::analyzingChanged, this, [this](bool analyzing) {
        if (!analyzing)
            updateHints();
    });
    if (client->isReady())
        open();
}

void Intellisense::open()
{
    m_version = 1;
    m_dirty = false;
    m_client->notify(QStringLiteral("textDocument/didOpen"),
                     {{QStringLiteral("textDocument"),
                       QJsonObject{{QStringLiteral("uri"), m_uri},
                                   {QStringLiteral("languageId"), m_editor->language()->id},
                                   {QStringLiteral("version"), m_version},
                                   {QStringLiteral("text"), m_editor->text()}}}});
    m_client->requestDiagnostics(m_editor->path());
    updateHints();
    emit opened();
}

void Intellisense::flush()
{
    m_syncTimer.stop();
    if (!m_dirty || !isReady())
        return;
    m_dirty = false;
    m_client->notify(QStringLiteral("textDocument/didChange"),
                     {{QStringLiteral("textDocument"),
                       QJsonObject{{QStringLiteral("uri"), m_uri},
                                   {QStringLiteral("version"), ++m_version}}},
                      {QStringLiteral("contentChanges"),
                       QJsonArray{QJsonObject{{QStringLiteral("text"), m_editor->text()}}}}});
    m_client->requestDiagnostics(m_editor->path());
}

void Intellisense::saved()
{
    flush();
    if (isReady())
        m_client->notify(QStringLiteral("textDocument/didSave"), documentParams());
}

QJsonObject Intellisense::documentParams() const
{
    return {{QStringLiteral("textDocument"),
             QJsonObject{{QStringLiteral("uri"), m_uri}}}};
}

QJsonObject Intellisense::positionParams(QPoint position) const
{
    QJsonObject params = documentParams();
    params[u"position"] = Lsp::toJson(position);
    return params;
}

// ---- Completion ----

void Intellisense::triggerCompletion()
{
    update(true);
}

void Intellisense::update(bool manual)
{
    if (!isReady() || m_editor->textCursor().hasSelection() || m_editor->hasSeveralCursors())
        return;
    const QPoint cursor = m_editor->cursorPosition();
    const QString before = m_editor->textCursor().block().text().left(cursor.x());
    const int start = wordStart(before);
    const QString prefix = before.mid(start);
    const QChar previous = start > 0 ? before[start - 1] : QChar();
    // Spaces and brackets are triggers for some servers, but a list after each is a nuisance.
    const bool triggered = !previous.isNull() && !previous.isSpace() && !QStringView(u"()[]{},;").contains(previous)
        && m_client->triggerCharacters(u"completionProvider").contains(previous);

    if (m_client->supports(u"signatureHelpProvider")
        && (before.endsWith(u'(') || before.endsWith(u',') || m_signature->isVisible()))
        requestSignature(cursor, before);
    if (!m_client->supports(u"completionProvider"))
        return;

    if (!manual && ((!prefix.isEmpty() && prefix[0].isDigit()) || (prefix.isEmpty() && !triggered))) {
        ++m_completionRequest; // ignore an answer that is still on its way
        m_completion->hide();
        m_session.items.clear();
        return;
    }
    const bool sameWord = !m_session.items.isEmpty() && m_session.start == QPoint(start, cursor.y());
    if (sameWord && !manual) {
        showCompletions();
        if (!m_session.incomplete)
            return;
    }
    requestCompletion(cursor, start, triggered && prefix.isEmpty() ? previous : QChar());
}

void Intellisense::requestCompletion(QPoint position, int startColumn, QChar trigger, int attempts)
{
    flush();
    QJsonObject params = positionParams(position);
    params[u"context"] = !trigger.isNull() ? QJsonObject{{QStringLiteral("triggerKind"), 2},
                                                         {QStringLiteral("triggerCharacter"), QString(trigger)}}
                                           : QJsonObject{{QStringLiteral("triggerKind"), 1}};
    const int request = ++m_completionRequest;
    m_client->request(QStringLiteral("textDocument/completion"), params, this,
                      [=, this](const QJsonValue &result) {
                          if (request != m_completionRequest)
                              return;
                          const QJsonArray items = result.isArray() ? result.toArray() : result[u"items"].toArray();
                          m_session.start = {startColumn, position.y()};
                          m_session.incomplete = result[u"isIncomplete"].toBool();
                          m_session.items.clear();
                          m_session.items.reserve(items.size());
                          for (const QJsonValue &item : items)
                              m_session.items << item.toObject();
                          if (trigger.isNull())
                              m_session.items << ownSnippets(m_editor);
                          m_resolved.clear();
                          showCompletions();
                          // A busy server gives up early and says so. Nobody would ask again until the next key.
                          if (items.isEmpty() && m_session.incomplete && attempts > 1)
                              QTimer::singleShot(400, this, [=, this] {
                                  if (request == m_completionRequest && isReady() && m_editor->cursorPosition() == position)
                                      requestCompletion(position, startColumn, trigger, attempts - 1);
                              });
                      });
}

void Intellisense::showCompletions()
{
    const QPoint cursor = m_editor->cursorPosition();
    const QString before = m_editor->textCursor().block().text().left(cursor.x());
    const int start = wordStart(before);
    if (QPoint(start, cursor.y()) != m_session.start) {
        m_completion->hide();
        return;
    }

    struct Ranked { int id; int score; QString sort; };
    QList<Ranked> ranked;
    const QString prefix = before.mid(start);
    for (int id = 0; id < m_session.items.size(); ++id) {
        const QJsonObject &item = m_session.items[id];
        const QString label = item[u"label"].toString();
        const int score = completionScore(prefix, item[u"filterText"].toString(label));
        if (score >= 0)
            ranked << Ranked{id, score, item[u"sortText"].toString(label)};
    }
    std::stable_sort(ranked.begin(), ranked.end(), [](const Ranked &a, const Ranked &b) {
        return a.score != b.score ? a.score < b.score : a.sort < b.sort;
    });
    if (ranked.isEmpty()) {
        m_completion->hide();
        return;
    }

    QList<PopupList::Row> rows;
    for (const Ranked &r : std::as_const(ranked).first(qMin<qsizetype>(ranked.size(), kMaxCompletions))) {
        const QJsonObject &item = m_session.items[r.id];
        const Kind kind = kindOf(item[u"kind"].toInt());
        rows << PopupList::Row{QString::fromUtf16(kind.badge), QColor(kind.color), item[u"label"].toString(),
                               detailOf(item), r.id};
    }
    m_actions->hide();
    m_completion->setRows(rows);
    showPopup(m_completion, m_editor->positionAt(m_session.start), false);
}

void Intellisense::completionSelected()
{
    const int id = m_completion->currentId();
    if (id < 0 || id >= m_session.items.size())
        return;
    // The resolved detail names the import that accepting would add.
    const QString detail = m_resolved.value(id)[u"detail"].toString();
    m_completion->setFooter(detail.isEmpty() ? detailOf(m_session.items[id]) : detail);
    if (!m_resolved.contains(id))
        m_resolveTimer.start();
}

void Intellisense::accept(QJsonObject item)
{
    const int id = m_completion->currentId();
    const QJsonObject resolved = m_resolved.value(id);
    m_completion->hide();
    m_session.items.clear();
    m_resolved.clear();
    ++m_completionRequest;
    m_resolveTimer.stop();

    int start = m_editor->positionAt(m_session.start);
    int end = m_editor->textCursor().position();
    QString text = item[u"insertText"].toString(item[u"label"].toString());
    if (const QJsonObject edit = item[u"textEdit"].toObject(); !edit.isEmpty()) {
        text = edit[u"newText"].toString();
        start = m_editor->positionAt(Lsp::toPoint(edit[u"range"][u"start"]));
        // The user may have typed more since the server computed the range.
        end = qMax(end, m_editor->positionAt(Lsp::toPoint(edit[u"range"][u"end"])));
    }
    const Snippet snippet = item[u"insertTextFormat"].toInt() == 2 ? Snippet::expand(text) : Snippet{text, -1, 0, {}};
    const int line = m_editor->document()->findBlock(start).blockNumber();

    m_editor->insertSnippet(start, end, snippet);
    const int inserted = start;

    // Imports arrive as extra edits, usually only after resolving the item.
    QTextCursor marker(m_editor->document());
    marker.setPosition(inserted);
    marker.setKeepPositionOnInsert(true);
    QJsonArray extra = item[u"additionalTextEdits"].toArray();
    if (extra.isEmpty())
        extra = resolved[u"additionalTextEdits"].toArray();
    if (!extra.isEmpty()) {
        applyLateEdits(extra, marker, line);
    } else if (resolved.isEmpty() && item.contains(u"data") && isReady()) {
        m_syncTimer.stop(); // the item belongs to the text the server has now
        m_client->request(QStringLiteral("completionItem/resolve"), item, this,
                          [this, marker, line](const QJsonValue &result) {
                              applyLateEdits(result[u"additionalTextEdits"].toArray(), marker, line);
                              flush();
                          });
        return;
    }
    flush();
}

// Applies edits made for the text before the completion was inserted. Those above the
// insertion are still correct if no lines were added or removed there in the meantime.
void Intellisense::applyLateEdits(const QJsonArray &edits, const QTextCursor &inserted, int originalLine)
{
    if (edits.isEmpty() || inserted.blockNumber() != originalLine)
        return;
    for (const QJsonValue &edit : edits) {
        const QPoint end = Lsp::toPoint(edit[u"range"][u"end"]);
        if (end.y() > originalLine || (end.y() == originalLine && end.x() > inserted.positionInBlock()))
            return;
    }
    m_editor->applyEdits(edits);
}

// ---- Signature help ----

void Intellisense::requestSignature(QPoint position, const QString &before)
{
    flush();
    const int request = ++m_signatureRequest;
    m_client->request(
        QStringLiteral("textDocument/signatureHelp"), positionParams(position), this,
        [this, request, position, before](const QJsonValue &help) {
            if (request != m_signatureRequest)
                return;
            const QJsonArray signatures = help[u"signatures"].toArray();
            if (signatures.isEmpty() || !m_editor->hasFocus()) {
                m_signature->hide();
                return;
            }
            const qsizetype index = qBound(0, help[u"activeSignature"].toInt(), int(signatures.size()) - 1);
            const QJsonObject signature = signatures[index].toObject();
            const QString label = signature[u"label"].toString();
            const int active = signature[u"activeParameter"].toInt(help[u"activeParameter"].toInt(-1));
            const QJsonArray parameters = signature[u"parameters"].toArray();

            qsizetype from = -1, to = -1;
            if (active >= 0 && active < parameters.size()) {
                const QJsonValue parameter = parameters[active][u"label"];
                if (parameter.isArray()) {
                    from = parameter[0].toInt();
                    to = parameter[1].toInt();
                } else if (const QString name = parameter.toString(); !name.isEmpty()) {
                    from = label.indexOf(name);
                    to = from + name.size();
                }
            }
            m_signature->setText(from < 0 ? label.toHtmlEscaped()
                                          : label.first(from).toHtmlEscaped() + QStringLiteral("<b><u>")
                                                + label.sliced(from, to - from).toHtmlEscaped()
                                                + QStringLiteral("</u></b>") + label.sliced(to).toHtmlEscaped());

            // Line it up with the parenthesis that opened the call.
            int column = position.x();
            for (int i = int(before.size()) - 1, depth = 0; i >= 0; --i) {
                if (before[i] == u')') {
                    ++depth;
                } else if (before[i] == u'(' && depth-- == 0) {
                    column = i;
                    break;
                }
            }
            const int width = qMin(640, m_signature->fontMetrics().horizontalAdvance(label) + 40);
            m_signature->resize(width, m_signature->heightForWidth(width));
            showPopup(m_signature, m_editor->positionAt({column, position.y()}), true);
        });
}

// ---- Hints and the places of a name ----

void Intellisense::requestHints()
{
    if (!isReady() || !m_client->supports(u"inlayHintProvider") || !m_editor->settings().hints)
        return;
    flush();
    const int request = ++m_hintsRequest, version = m_version;
    QJsonObject params = documentParams();
    params[u"range"] = QJsonObject{{QStringLiteral("start"), Lsp::toJson({0, 0})},
                                   {QStringLiteral("end"), Lsp::toJson(m_editor->pointAt(m_editor->document()->characterCount() - 1))}};
    m_client->request(QStringLiteral("textDocument/inlayHint"), params, this, [this, request, version](const QJsonValue &result) {
        // An answer for an older text would be in the wrong places.
        if (request != m_hintsRequest || version != m_version || m_dirty)
            return;
        constexpr int longest = 30, most = 5000;
        QList<Hint> hints;
        const QJsonArray items = result.toArray();
        for (const QJsonValue &item : items) {
            QString text = item[u"label"].toString();
            const QJsonArray parts = item[u"label"].toArray();
            for (const QJsonValue &part : parts)
                text += part[u"value"].toString();
            text = text.simplified();
            if (text.size() > longest)
                text = text.left(longest - 1) + u'…';
            if (hints.size() < most)
                hints << Hint{Lsp::toPoint(item[u"position"]), text};
        }
        m_editor->setHints(hints);
    });
}

bool Intellisense::requestPlaces(QPoint position, const std::function<void(const QList<QPair<int, int>> &)> &done)
{
    if (!isReady() || !m_client->supports(u"documentHighlightProvider"))
        return false;
    flush();
    const int version = m_version;
    m_client->request(QStringLiteral("textDocument/documentHighlight"), positionParams(position), this,
                      [this, version, done](const QJsonValue &result) {
                          if (version != m_version || m_dirty)
                              return;
                          QList<QPair<int, int>> places;
                          const QJsonArray items = result.toArray();
                          for (const QJsonValue &item : items) {
                              const int start = m_editor->positionAt(Lsp::toPoint(item[u"range"][u"start"]));
                              const int end = m_editor->positionAt(Lsp::toPoint(item[u"range"][u"end"]));
                              if (end > start)
                                  places << qMakePair(start, end - start);
                          }
                          done(places);
                      });
    return true;
}

// ---- Hover, definition and code actions ----

int Intellisense::wordPositionAt(QPoint point) const
{
    QTextCursor cursor = m_editor->cursorForPosition(point);
    // The nearest position may be just after the character under the mouse.
    if (m_editor->cursorRect(cursor).left() > point.x() && !cursor.atBlockStart())
        cursor.movePosition(QTextCursor::PreviousCharacter);
    const QString line = cursor.block().text();
    const int column = cursor.positionInBlock();
    if (column >= line.size() || !isWord(line[column]) || !m_editor->cursorRect(cursor).adjusted(-20, 0, 20, 0).contains(point))
        return -1;
    return cursor.position();
}

void Intellisense::showHover(const QHelpEvent *event)
{
    const int position = wordPositionAt(event->pos());
    const QString problems = m_editor->diagnosticTextAt(m_editor->cursorForPosition(event->pos()).position());
    const QPoint global = event->globalPos();
    const QRect area = QRect(event->pos(), QSize(1, 1)).adjusted(-12, -8, 12, 8);
    const int request = ++m_hoverRequest;
    const auto show = [this, global, area, problems](const QString &markdown) {
        QStringList parts;
        if (!problems.isEmpty())
            parts << QStringLiteral("<p>%1</p>").arg(problems.toHtmlEscaped().replace(u'\n', QStringLiteral("<br>")));
        if (!markdown.isEmpty())
            parts << markdownToHtml(markdown);
        if (parts.isEmpty())
            QToolTip::hideText();
        else
            QToolTip::showText(global, parts.join(QStringLiteral("<hr>")), m_editor->viewport(), area);
    };
    if (position < 0 || !isReady() || m_completion->isVisible() || !m_client->supports(u"hoverProvider")) {
        show({});
        return;
    }
    flush();
    m_client->request(QStringLiteral("textDocument/hover"), positionParams(m_editor->pointAt(position)), this,
                      [this, request, show](const QJsonValue &result) {
                          if (request == m_hoverRequest)
                              show(hoverText(result[u"contents"]).trimmed().left(2000));
                      });
}

void Intellisense::goToDefinition(int documentPosition)
{
    if (!isReady() || !m_client->supports(u"definitionProvider"))
        return;
    if (documentPosition < 0)
        documentPosition = m_editor->textCursor().position();
    flush();
    m_client->request(QStringLiteral("textDocument/definition"), positionParams(m_editor->pointAt(documentPosition)),
                      this, [this](const QJsonValue &result) {
                          const QJsonObject location = (result.isArray() ? result[0] : result).toObject();
                          const bool link = location.contains(u"targetUri");
                          const QString uri = location[link ? u"targetUri" : u"uri"].toString();
                          if (!uri.isEmpty())
                              emit locationRequested(
                                  Lsp::pathFromUri(uri),
                                  Lsp::toPoint(location[link ? u"targetSelectionRange" : u"range"][u"start"]));
                      });
}

QString Intellisense::wordAtCursor() const
{
    const QTextCursor cursor = m_editor->textCursor();
    const QString line = cursor.block().text();
    const int start = wordStart(line.left(cursor.positionInBlock()));
    qsizetype end = cursor.positionInBlock();
    while (end < line.size() && isWord(line[end]))
        ++end;
    return line.mid(start, end - start);
}

void Intellisense::findReferences()
{
    if (!isReady() || !m_client->supports(u"referencesProvider")) {
        emit message(tr("The language server cannot find references"));
        return;
    }
    flush();
    QJsonObject params = positionParams(m_editor->cursorPosition());
    params[u"context"] = QJsonObject{{QStringLiteral("includeDeclaration"), true}};
    m_client->request(QStringLiteral("textDocument/references"), params, this,
                      [this, name = wordAtCursor()](const QJsonValue &result) {
                          if (result.toArray().isEmpty())
                              emit message(tr("No references found"));
                          else
                              emit referencesFound(name, result.toArray());
                      });
}

void Intellisense::requestSymbols(std::function<void(const QList<Symbol> &)> done)
{
    if (!isReady() || !m_client->supports(u"documentSymbolProvider"))
        return;
    flush();
    m_client->request(QStringLiteral("textDocument/documentSymbol"), documentParams(), this,
                      [done](const QJsonValue &result) {
                          if (result.isArray())
                              done(symbolsFromJson(result));
                      });
}

void Intellisense::renameSymbol()
{
    if (!isReady() || !m_client->supports(u"renameProvider")) {
        emit message(tr("The language server cannot rename"));
        return;
    }
    flush();
    const QPoint position = m_editor->cursorPosition();
    const QString word = wordAtCursor();
    if (!m_client->canPrepareRename()) {
        if (!word.isEmpty())
            askForName(position, word);
        return;
    }
    m_client->request(QStringLiteral("textDocument/prepareRename"), positionParams(position), this,
                      [this, position, word](const QJsonValue &result) {
                          if (!result.isObject()) {
                              emit message(tr("This cannot be renamed"));
                              return;
                          }
                          const QJsonValue range = result[u"range"].isObject() ? result[u"range"] : result;
                          QString name = result[u"placeholder"].toString();
                          if (name.isEmpty() && range[u"start"].isObject()) {
                              const int start = m_editor->positionAt(Lsp::toPoint(range[u"start"]));
                              name = m_editor->text().mid(start, m_editor->positionAt(Lsp::toPoint(range[u"end"])) - start);
                          }
                          askForName(position, name.isEmpty() ? word : name);
                      });
}

void Intellisense::askForName(QPoint position, const QString &name)
{
    // Not exec(): the window stays alive, and the file may be closed or its server end meanwhile.
    auto *dialog = new QInputDialog(m_editor->window());
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->setWindowModality(Qt::WindowModal);
    dialog->setWindowTitle(tr("Rename Symbol"));
    dialog->setLabelText(tr("New name:"));
    dialog->setTextValue(name);
    connect(dialog, &QInputDialog::textValueSelected, this, [this, position, name](const QString &value) {
        const QString newName = value.trimmed();
        if (newName.isEmpty() || newName == name || !isReady())
            return;
        flush();
        QJsonObject params = positionParams(position);
        params[u"newName"] = newName;
        m_client->request(QStringLiteral("textDocument/rename"), params, this,
                          [this, version = m_version](const QJsonValue &result) {
                              if (m_dirty || version != m_version)
                                  emit message(tr("Nothing was renamed, because the text changed meanwhile"));
                              else if (!result.isObject())
                                  emit message(tr("The language server did not accept that name"));
                              else
                                  emit renameRequested(result.toObject());
                          });
    });
    dialog->open();
}

bool Intellisense::canFormat() const
{
    return isReady() && m_client->supports(u"documentFormattingProvider");
}

void Intellisense::format(std::function<void()> done)
{
    // Exactly one of the answer and the timer gets to finish.
    const auto finished = std::make_shared<bool>(false);
    const auto finish = [finished, done] {
        if (*finished)
            return false;
        *finished = true;
        if (done)
            done();
        return true;
    };
    if (!canFormat()) {
        if (!done)
            emit message(tr("The language server cannot format this file"));
        finish();
        return;
    }
    flush();
    const Settings::Editor settings = m_editor->settings(); // with what an .editorconfig says
    QJsonObject params = documentParams();
    params[u"options"] = QJsonObject{{QStringLiteral("tabSize"), settings.tabWidth},
                                     {QStringLiteral("insertSpaces"), settings.insertSpaces}};
    const QTextCursor cursor = m_editor->textCursor();
    // Saving formats the whole file, whatever is selected.
    const bool range = !done && cursor.hasSelection() && m_client->supports(u"documentRangeFormattingProvider");
    if (range)
        params[u"range"] = QJsonObject{{QStringLiteral("start"), Lsp::toJson(m_editor->pointAt(cursor.selectionStart()))},
                                       {QStringLiteral("end"), Lsp::toJson(m_editor->pointAt(cursor.selectionEnd()))}};
    m_client->request(range ? QStringLiteral("textDocument/rangeFormatting") : QStringLiteral("textDocument/formatting"),
                      params, this, [this, finished, finish, version = m_version](const QJsonValue &result) {
                          if (*finished)
                              return;
                          if (!m_dirty && version == m_version) { // else it is for an older text
                              // Some servers replace the whole text, which would move the cursor.
                              const QPoint position = m_editor->cursorPosition();
                              const int scrolled = m_editor->verticalScrollBar()->value();
                              const QJsonArray edits = result.toArray();
                              if (!edits.isEmpty())
                                  m_editor->applyEdits(edits);
                              if (edits.size() == 1) {
                                  m_editor->setCursorPosition(position);
                                  m_editor->verticalScrollBar()->setValue(scrolled);
                              }
                          }
                          finish();
                      });
    QTimer::singleShot(3000, this, finish);
}

void Intellisense::triggerCodeActions()
{
    if (!isReady() || !m_client->supports(u"codeActionProvider"))
        return;
    hidePopups();
    flush();
    const QTextCursor cursor = m_editor->textCursor();
    QJsonObject params = documentParams();
    params[u"range"] = QJsonObject{{QStringLiteral("start"), Lsp::toJson(m_editor->pointAt(cursor.selectionStart()))},
                                   {QStringLiteral("end"), Lsp::toJson(m_editor->pointAt(cursor.selectionEnd()))}};
    params[u"context"] = QJsonObject{{QStringLiteral("diagnostics"), m_editor->diagnosticsAt(cursor.position())}};
    const int request = ++m_actionRequest;
    const int position = cursor.position();
    m_client->request(QStringLiteral("textDocument/codeAction"), params, this,
                      [this, request, position](const QJsonValue &result) {
                          if (request != m_actionRequest || m_editor->textCursor().position() != position)
                              return;
                          const QJsonArray actions = result.toArray();
                          QList<PopupList::Row> rows;
                          for (int i = 0; i < actions.size(); ++i)
                              rows << PopupList::Row{{}, {}, actions[i][u"title"].toString(), {}, i};
                          if (rows.isEmpty())
                              rows << PopupList::Row{{}, {}, tr("No code actions here"), {}, -1};
                          m_actions->disconnect(this);
                          connect(m_actions, &PopupList::activated, this, [this, actions](int id) {
                              m_actions->hide();
                              if (id >= 0)
                                  runCodeAction(actions[id].toObject());
                          });
                          m_actions->setFooter({});
                          m_actions->setRows(rows);
                          showPopup(m_actions, position, false);
                      });
}

void Intellisense::runCodeAction(const QJsonObject &action)
{
    if (!isReady())
        return;
    // A plain command has a string here, a code action an object.
    const bool plainCommand = action[u"command"].isString();
    if (!plainCommand && !action.contains(u"edit") && !action.contains(u"command") && action.contains(u"data")) {
        m_client->request(QStringLiteral("codeAction/resolve"), action, this, [this](const QJsonValue &resolved) {
            QJsonObject object = resolved.toObject();
            object.remove(u"data"); // resolved, so never ask again
            if (!object.isEmpty())
                runCodeAction(object);
        });
        return;
    }
    if (action.contains(u"edit"))
        emit editRequested(action[u"edit"].toObject());
    const QJsonObject command = plainCommand ? action : action[u"command"].toObject();
    if (command.isEmpty())
        return;
    flush();
    m_client->request(QStringLiteral("workspace/executeCommand"),
                      {{QStringLiteral("command"), command[u"command"]},
                       {QStringLiteral("arguments"), command[u"arguments"].toArray()}},
                      this, {});
}

// ---- Popups and input ----

void Intellisense::showPopup(QWidget *popup, int documentPosition, bool above)
{
    QWidget *window = m_editor->window();
    if (popup->parentWidget() != window)
        popup->setParent(window);
    QTextCursor cursor(m_editor->document());
    cursor.setPosition(documentPosition);
    const QRect line = m_editor->cursorRect(cursor);
    const QPoint origin = m_editor->viewport()->mapTo(window, line.topLeft());
    const int over = origin.y() - popup->height() - 2;
    const int under = origin.y() + line.height() + 2;
    int y = above ? over : under;
    if (above && over < 0)
        y = under;
    else if (!above && under + popup->height() > window->height() && over >= 0)
        y = over;
    popup->move(qBound(0, origin.x(), qMax(0, window->width() - popup->width())), y);
    popup->show();
    popup->raise();
}

void Intellisense::hidePopups()
{
    m_completion->hide();
    m_actions->hide();
    m_signature->hide();
    ++m_signatureRequest;
    ++m_actionRequest;
}

bool Intellisense::handleKey(const QKeyEvent *event)
{
    const int key = event->key();
    if (key == Qt::Key_Escape) {
        const bool any = m_completion->isVisible() || m_actions->isVisible() || m_signature->isVisible();
        hidePopups();
        ++m_completionRequest;
        return any;
    }
    PopupList *list = m_actions->isVisible() ? m_actions : m_completion->isVisible() ? m_completion : nullptr;
    if (!list || (event->modifiers() & ~Qt::KeypadModifier))
        return false;
    switch (key) {
    case Qt::Key_Down: list->move(1); return true;
    case Qt::Key_Up: list->move(-1); return true;
    case Qt::Key_PageDown: list->move(8); return true;
    case Qt::Key_PageUp: list->move(-8); return true;
    case Qt::Key_Return:
    case Qt::Key_Enter:
    case Qt::Key_Tab: emit list->activated(list->currentId()); return true;
    default: return false;
    }
}

bool Intellisense::eventFilter(QObject *watched, QEvent *event)
{
    if (watched == m_editor) {
        if (event->type() == QEvent::KeyPress) {
            ++m_hoverRequest;
            QToolTip::hideText();
            return handleKey(static_cast<QKeyEvent *>(event));
        }
        if (event->type() == QEvent::FocusOut || event->type() == QEvent::Hide)
            hidePopups();
    } else if (event->type() == QEvent::ToolTip) {
        if (m_editor->showValue)
            return false; // the editor shows the value instead
        showHover(static_cast<QHelpEvent *>(event));
        return true;
    } else if (event->type() == QEvent::MouseMove || event->type() == QEvent::Leave) {
        ++m_hoverRequest;
    } else if (event->type() == QEvent::MouseButtonPress) {
        hidePopups();
        const auto *mouse = static_cast<QMouseEvent *>(event);
        if (mouse->button() == Qt::LeftButton && mouse->modifiers() == Qt::ControlModifier) {
            const int position = wordPositionAt(mouse->position().toPoint());
            if (position >= 0) {
                goToDefinition(position);
                return true;
            }
        }
    }
    return QObject::eventFilter(watched, event);
}
