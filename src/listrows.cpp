#include "listrows.h"

#include "flatstyle.h"
#include "icons.h"

#include <QFrame>
#include <QLabel>
#include <QListWidget>
#include <QPainter>

namespace {

// Styles have no color for it that can be seen in every palette.
class SideLine : public QWidget
{
public:
    SideLine() { setFixedWidth(1); }

protected:
    void paintEvent(QPaintEvent *) override
    {
        QColor color = palette().color(QPalette::WindowText);
        color.setAlphaF(0.2f);
        QPainter(this).fillRect(rect(), color);
    }
};

} // namespace

QSize RowDelegate::sizeHint(const QStyleOptionViewItem &option, const QModelIndex &index) const
{
    const bool two = !index.data(DetailRole).toString().isEmpty();
    const int line = option.fontMetrics.height();
    return {option.fontMetrics.horizontalAdvance(index.data().toString()) + 56, two ? 2 * line + 16 : line + 14};
}

void RowDelegate::paint(QPainter *painter, const QStyleOptionViewItem &option, const QModelIndex &index) const
{
    QStyleOptionViewItem item(option);
    initStyleOption(&item, index);
    const QString name = index.data().toString(), detail = index.data(DetailRole).toString();
    const QIcon icon = index.data(Qt::DecorationRole).value<QIcon>();
    if (icon.isNull()) {
        if (name.isEmpty())
            return;
        item.state &= ~(QStyle::State_MouseOver | QStyle::State_Selected | QStyle::State_HasFocus);
        item.font.setBold(true);
    }
    item.text.clear();
    item.icon = {};
    item.features = QStyleOptionViewItem::None;
    item.showDecorationSelected = true; // the whole row
    if (item.state & QStyle::State_Selected)
        item.state &= ~QStyle::State_HasFocus; // no frame on top of that
    const QStyle *style = item.widget->style();
    style->drawControl(QStyle::CE_ItemViewItem, &item, painter, item.widget);

    const QPalette::ColorGroup group = item.state & QStyle::State_Active ? QPalette::Active : QPalette::Inactive;
    // Fide's own style only tints what is selected, so the text stays as it is.
    const bool selected = item.state & QStyle::State_Selected && !qobject_cast<const FlatStyle *>(style);
    const QColor color = item.palette.color(group, selected ? QPalette::HighlightedText : QPalette::Text);
    QColor muted = color;
    muted.setAlphaF(0.65f);
    const QRect area = item.rect.adjusted(12, 0, -12, 0);
    QRect text = area;
    if (!icon.isNull()) {
        QPixmap picture = icon.pixmap({16, 16}, painter->device()->devicePixelRatio());
        if (selected) { // gray is hard to see on that
            QPainter tint(&picture);
            tint.setCompositionMode(QPainter::CompositionMode_SourceIn);
            tint.fillRect(picture.rect(), color);
        }
        painter->drawPixmap(QStyle::alignedRect(item.direction, Qt::AlignLeft | Qt::AlignVCenter, {16, 16}, area), picture);
        text = QStyle::visualRect(item.direction, area, area.adjusted(28, 0, 0, 0));
    }
    painter->save();
    painter->setFont(item.font);
    const QFontMetrics metrics(item.font);
    const int line = metrics.height();
    const int flags = int(QStyle::visualAlignment(item.direction, Qt::AlignLeft | Qt::AlignVCenter)) | Qt::TextSingleLine;
    const int top = text.center().y() + 1 - (detail.isEmpty() ? line / 2 : line);
    painter->setPen(color);
    painter->drawText(QRect(text.left(), top, text.width(), line), flags, metrics.elidedText(name, Qt::ElideRight, text.width()));
    painter->setPen(muted);
    painter->drawText(QRect(text.left(), top + line, text.width(), line), flags, metrics.elidedText(detail, item.textElideMode, text.width()));
    painter->restore();
}

namespace ListRows {

QLabel *heading(const QString &text, qreal size)
{
    auto *label = new QLabel(text);
    QFont bold = label->font();
    bold.setBold(true);
    bold.setPointSizeF(bold.pointSizeF() * size);
    label->setFont(bold);
    return label;
}

QListWidget *sideList()
{
    auto *list = new QListWidget;
    list->setItemDelegate(new RowDelegate(list));
    list->setFrameShape(QFrame::NoFrame);
    list->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    list->viewport()->setBackgroundRole(QPalette::Window);
    list->setFixedWidth(190);
    return list;
}

QWidget *sideLine()
{
    return new SideLine;
}

QIcon categoryIcon(const QString &category)
{
    return Icons::get(category == u"Frameworks" ? Icons::Layers
                          : category == u"Languages" ? Icons::Code
                          : category == u"Tools" ? Icons::Wrench
                          : category == u"Panels" ? Icons::RightPanel
                                                  : Icons::Plugins);
}

} // namespace ListRows
