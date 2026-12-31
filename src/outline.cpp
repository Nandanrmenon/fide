#include "outline.h"

#include "lspclient.h"

#include <QHash>
#include <QPainter>
#include <QRegularExpression>

namespace {

struct Look { const char16_t *badge; QRgb color; };

Look lookOf(int kind)
{
    static constexpr QRgb blue = 0xff3584e4, green = 0xff2ec27e, orange = 0xffe66100, gray = 0xff808080, purple = 0xff9141ac;
    switch (kind) {
    case 2: case 3: case 4: return {u"M", purple}; // modules and packages
    case 5: case 23: return {u"C", orange};
    case 6: return {u"m", blue};
    case 7: case 8: return {u"p", green};
    case 9: return {u"c", blue};
    case 10: case 22: return {u"E", orange};
    case 11: return {u"I", orange};
    case 12: return {u"ƒ", blue};
    case 13: return {u"v", green};
    case 14: return {u"K", green};
    case 15: return {u"#", purple}; // text, which headings are
    case 26: return {u"T", orange};
    default: return {u"·", gray};
    }
}

QIcon icon(const Symbol &symbol)
{
    static QHash<QString, QIcon> icons;
    QIcon &icon = icons[symbol.badge() + symbol.color().name()];
    if (icon.isNull()) {
        QPixmap pixmap(64, 64);
        pixmap.fill(Qt::transparent);
        QPainter painter(&pixmap);
        QFont font;
        font.setPixelSize(50);
        font.setBold(true);
        painter.setFont(font);
        painter.setPen(symbol.color());
        painter.drawText(pixmap.rect(), Qt::AlignCenter, symbol.badge());
        painter.end();
        icon = QIcon(pixmap);
    }
    return icon;
}

void addNested(const QJsonArray &items, int depth, QList<Symbol> *out)
{
    for (const QJsonValue &item : items) {
        *out << Symbol{item[u"name"].toString(), item[u"detail"].toString(), {}, item[u"kind"].toInt(), depth,
                       Lsp::toPoint(item[u"selectionRange"][u"start"]), Lsp::toPoint(item[u"range"][u"end"]).y()};
        addNested(item[u"children"].toArray(), depth + 1, out);
    }
}

} // namespace

QString Symbol::badge() const
{
    return QString::fromUtf16(lookOf(kind).badge);
}

QColor Symbol::color() const
{
    return lookOf(kind).color;
}

QList<Symbol> symbolsFromJson(const QJsonValue &answer)
{
    QList<Symbol> out;
    const QJsonArray items = answer.toArray();
    if (!items.isEmpty() && items[0][u"selectionRange"].isObject()) {
        addNested(items, 0, &out);
        return out;
    }
    for (const QJsonValue &item : items) {
        const QJsonValue location = item[u"location"];
        out << Symbol{item[u"name"].toString(), item[u"containerName"].toString(), Lsp::pathFromUri(location[u"uri"].toString()),
                      item[u"kind"].toInt(), 0, Lsp::toPoint(location[u"range"][u"start"]), Lsp::toPoint(location[u"range"][u"end"]).y()};
    }
    return out;
}

QList<Symbol> markdownSymbols(const QString &text)
{
    static const QRegularExpression heading(QStringLiteral(R"(^ {0,3}(#{1,6})\s+(.*?)\s*#*\s*$)"));
    QList<Symbol> out;
    const QStringList lines = text.split(u'\n');
    bool fenced = false;
    for (int i = 0; i < lines.size(); ++i) {
        const QString start = lines[i].trimmed().left(3);
        if (start == u"```" || start == u"~~~")
            fenced = !fenced;
        const auto match = fenced ? QRegularExpressionMatch() : heading.match(lines[i]);
        if (!match.hasMatch())
            continue;
        const int depth = int(match.capturedLength(1)) - 1;
        // It ends where the next one of its level starts.
        for (Symbol &symbol : out)
            if (symbol.lastLine < 0 && symbol.depth >= depth)
                symbol.lastLine = i - 1;
        out << Symbol{match.captured(2), {}, {}, 15, depth, {0, i}, -1};
    }
    for (Symbol &symbol : out)
        if (symbol.lastLine < 0)
            symbol.lastLine = int(lines.size()) - 1;
    return out;
}

Outline::Outline(QWidget *parent) : QTreeWidget(parent)
{
    setObjectName(QStringLiteral("outline"));
    setHeaderHidden(true);
    setUniformRowHeights(true);
    setFrameShape(QFrame::NoFrame);
    setIndentation(14);
    const auto choose = [this](const QTreeWidgetItem *item) { emit chosen(item->data(0, Qt::UserRole).toPoint()); };
    connect(this, &QTreeWidget::itemClicked, this, choose);
    connect(this, &QTreeWidget::itemActivated, this, choose);
}

void Outline::setSymbols(const QList<Symbol> &symbols)
{
    const auto same = [](const Symbol &a, const Symbol &b) { return a.name == b.name && a.kind == b.kind && a.depth == b.depth; };
    if (symbols.size() == m_symbols.size() && std::equal(symbols.begin(), symbols.end(), m_symbols.begin(), same)) {
        // Only the lines moved, so what the user folded here stays folded.
        for (qsizetype i = 0; i < symbols.size(); ++i)
            m_items[i]->setData(0, Qt::UserRole, symbols[i].position);
        m_symbols = symbols;
        return;
    }
    m_symbols = symbols;
    m_items.clear();
    clear();
    QList<QTreeWidgetItem *> parents, roots;
    for (const Symbol &symbol : symbols) {
        while (parents.size() > symbol.depth)
            parents.removeLast();
        auto *item = new QTreeWidgetItem({symbol.name});
        item->setIcon(0, icon(symbol));
        item->setToolTip(0, symbol.container.isEmpty() ? symbol.name : symbol.name + u' ' + symbol.container);
        item->setData(0, Qt::UserRole, symbol.position);
        if (parents.isEmpty())
            roots << item;
        else
            parents.last()->addChild(item);
        m_items << item;
        // A heading may skip levels.
        while (parents.size() <= symbol.depth)
            parents << item;
    }
    addTopLevelItems(roots);
    expandAll();
}

void Outline::follow(int line)
{
    QTreeWidgetItem *found = nullptr;
    for (qsizetype i = 0; i < m_symbols.size(); ++i)
        if (m_symbols[i].position.y() <= line && m_symbols[i].lastLine >= line)
            found = m_items[i];
    setCurrentItem(found);
    if (found)
        scrollToItem(found);
}
