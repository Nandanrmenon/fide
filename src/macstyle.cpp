#include "macstyle.h"

#include <QListView>
#include <QPainter>
#include <QStyleOption>
#include <QTreeView>

QPalette MacStyle::colors(bool dark, const QColor &accent)
{
    QPalette p = FlatStyle::colors(dark);
    const QColor window(dark ? 0xff2a2a2c : 0xfff5f5f7), base(dark ? 0xff1e1e20 : 0xffffffff);
    p.setColor(QPalette::Window, window);
    p.setColor(QPalette::AlternateBase, window);
    p.setColor(QPalette::Base, base);
    p.setColor(QPalette::Button, QColor(dark ? 0xff3d3d40 : 0xffffffff));
    if (accent.isValid()) {
        p.setColor(QPalette::Highlight, accent);
        p.setColor(QPalette::Accent, accent);
        // Yellow is one of the choices.
        const qreal brightness = 0.299 * accent.redF() + 0.587 * accent.greenF() + 0.114 * accent.blueF();
        p.setColor(QPalette::HighlightedText, brightness > 0.68 ? Qt::black : Qt::white);
    }
    return p;
}

void MacStyle::drawPrimitive(PrimitiveElement element, const QStyleOption *option, QPainter *painter,
                             const QWidget *widget) const
{
    const auto *item = qstyleoption_cast<const QStyleOptionViewItem *>(option);
    const auto *list = qobject_cast<const QListView *>(widget);
    const auto *tree = qobject_cast<const QTreeView *>(widget);
    if ((element != PE_PanelItemViewRow && element != PE_PanelItemViewItem) || !item || (!list && !tree)) {
        FlatStyle::drawPrimitive(element, option, painter, widget);
        return;
    }
    if (item->backgroundBrush.style() != Qt::NoBrush)
        painter->fillRect(option->rect, item->backgroundBrush);
    const bool selected = option->state & State_Selected;
    // A tree only reports the cell under the mouse, and a part of a row looks wrong.
    const bool hover = list && element == PE_PanelItemViewItem && option->state & State_Enabled && option->state & State_MouseOver;
    if (!selected && !hover)
        return;
    // A round shape for the whole row, of which each cell draws its part.
    const QWidget *area = list ? list->viewport() : tree->viewport();
    const qreal space = list ? 5 : 1; // the arrows of a tree are close to its edge
    const QRectF row = QRectF(0, option->rect.top(), area->width(), option->rect.height()).adjusted(space, 1, -space, -1);
    const QPalette &p = option->palette;
    QColor color = p.color(selected ? QPalette::Highlight : QPalette::WindowText);
    color.setAlphaF(!selected ? 0.05f : option->state & State_Active ? 0.35f : 0.2f);
    if (selected) { // parts may lie on top of each other, so it is not transparent
        const QColor base = p.color(area->backgroundRole());
        const float share = color.alphaF();
        color = QColor::fromRgbF(base.redF() + (color.redF() - base.redF()) * share, base.greenF() + (color.greenF() - base.greenF()) * share,
                                 base.blueF() + (color.blueF() - base.blueF()) * share);
    }
    painter->save();
    painter->setClipRect(option->rect, Qt::IntersectClip);
    painter->setRenderHint(QPainter::Antialiasing);
    painter->setPen(Qt::NoPen);
    painter->setBrush(color);
    painter->drawRoundedRect(row, 6, 6);
    painter->restore();
}
