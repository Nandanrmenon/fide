#include "listrows.h"

#include "flatstyle.h"
#include "icons.h"

#include <QFrame>
#include <QLabel>
#include <QListWidget>
#include <QDateTime>
#include <QPainter>
#include <QStyleOptionToolButton>
#include <QStylePainter>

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

    const bool selected = ListRows::isStrong(item);
    const QColor color = ListRows::textColor(item);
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

SideButton::SideButton(const QIcon &icon, const QString &text)
{
    setIcon(icon);
    setIconSize({16, 16});
    setText(text);
    setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    setAutoRaise(true);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
}

QSize SideButton::sizeHint() const
{
    return {fontMetrics().horizontalAdvance(text()) + 44, qMax(34, fontMetrics().height() + 14)};
}

void SideButton::paintEvent(QPaintEvent *)
{
    QStylePainter painter(this);
    QStyleOptionToolButton option;
    initStyleOption(&option);
    option.text.clear();
    option.icon = {};
    option.features &= ~QStyleOptionToolButton::HasMenu;
    painter.drawComplexControl(QStyle::CC_ToolButton, option);
    const QRect area = rect().adjusted(4, 0, -4, 0);
    icon().paint(&painter, QStyle::alignedRect(layoutDirection(), Qt::AlignLeft | Qt::AlignVCenter, iconSize(), area), Qt::AlignCenter,
                 isEnabled() ? QIcon::Normal : QIcon::Disabled);
    const QRect label = QStyle::visualRect(layoutDirection(), area, area.adjusted(iconSize().width() + 8, 0, 0, 0));
    painter.drawItemText(label, int(QStyle::visualAlignment(layoutDirection(), Qt::AlignLeft | Qt::AlignVCenter)), palette(), isEnabled(),
                         fontMetrics().elidedText(text(), Qt::ElideMiddle, label.width()), QPalette::WindowText);
}

namespace ListRows {

bool isStrong(const QStyleOptionViewItem &item)
{
    // Fide's own style only tints what is selected, so the text stays as it is.
    return item.state & QStyle::State_Selected && !qobject_cast<const FlatStyle *>(item.widget->style());
}

QColor textColor(const QStyleOptionViewItem &item)
{
    return item.palette.color(item.state & QStyle::State_Active ? QPalette::Active : QPalette::Inactive,
                              isStrong(item) ? QPalette::HighlightedText : QPalette::Text);
}

QString ago(const QDateTime &time)
{
    if (!time.isValid())
        return {};
    const qint64 minutes = time.secsTo(QDateTime::currentDateTimeUtc()) / 60;
    const auto count = [](qint64 n, const QString &one, const QString &many) { return n == 1 ? one : many.arg(n); };
    if (minutes < 1)
        return RowDelegate::tr("just now");
    if (minutes < 60)
        return count(minutes, RowDelegate::tr("1 minute ago"), RowDelegate::tr("%1 minutes ago"));
    if (minutes < 24 * 60)
        return count(minutes / 60, RowDelegate::tr("1 hour ago"), RowDelegate::tr("%1 hours ago"));
    if (minutes < 30 * 24 * 60)
        return count(minutes / (24 * 60), RowDelegate::tr("1 day ago"), RowDelegate::tr("%1 days ago"));
    return QLocale().toString(time.toLocalTime().date(), QLocale::ShortFormat);
}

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
                          : category == u"Services" ? Icons::Globe
                                                  : Icons::Plugins);
}

} // namespace ListRows
