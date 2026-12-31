#include "popuplist.h"

#include <QLabel>
#include <QListWidget>
#include <QPainter>
#include <QStyledItemDelegate>
#include <QVBoxLayout>

namespace {

enum Role { IdRole = Qt::UserRole, BadgeRole, ColorRole, DetailRole };
constexpr int kWidth = 480;
constexpr int kVisibleRows = 10;

class RowDelegate : public QStyledItemDelegate
{
public:
    using QStyledItemDelegate::QStyledItemDelegate;

    QSize sizeHint(const QStyleOptionViewItem &option, const QModelIndex &) const override
    {
        return {0, option.fontMetrics.height() + 8};
    }

    void paint(QPainter *painter, const QStyleOptionViewItem &option, const QModelIndex &index) const override
    {
        const bool selected = option.state & QStyle::State_Selected;
        const QPalette &palette = option.palette;
        const QFontMetrics &metrics = option.fontMetrics;
        painter->save();
        if (selected)
            painter->fillRect(option.rect, palette.highlight());
        const QColor text = palette.color(selected ? QPalette::HighlightedText : QPalette::Text);
        QRect area = option.rect.adjusted(8, 0, -8, 0);

        const QString badge = index.data(BadgeRole).toString();
        if (!badge.isEmpty()) {
            painter->setPen(selected ? text : index.data(ColorRole).value<QColor>());
            painter->drawText(area.left(), area.top(), 16, area.height(), Qt::AlignCenter, badge);
            area.setLeft(area.left() + 24);
        }
        const QString label = metrics.elidedText(index.data().toString(), Qt::ElideRight, area.width());
        painter->setPen(text);
        painter->drawText(area, Qt::AlignVCenter | Qt::AlignLeft, label);

        const int space = area.width() - metrics.horizontalAdvance(label) - 16;
        if (space > 40) {
            QColor muted = text;
            muted.setAlphaF(0.6f);
            painter->setPen(muted);
            // Keep the end of long package paths visible.
            painter->drawText(area, Qt::AlignVCenter | Qt::AlignRight,
                              metrics.elidedText(index.data(DetailRole).toString(), Qt::ElideLeft, space));
        }
        painter->restore();
    }
};

} // namespace

PopupList::PopupList(QWidget *parent) : QFrame(parent), m_list(new QListWidget), m_footer(new QLabel)
{
    setFrameShape(QFrame::StyledPanel);
    setAutoFillBackground(true);
    setFocusPolicy(Qt::NoFocus);
    m_list->setFocusPolicy(Qt::NoFocus);
    m_list->setFrameShape(QFrame::NoFrame);
    m_list->setItemDelegate(new RowDelegate(m_list));
    m_list->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_list->setUniformItemSizes(true);
    m_footer->setMargin(6);
    m_footer->setTextFormat(Qt::PlainText);

    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(1, 1, 1, 1);
    layout->setSpacing(0);
    layout->addWidget(m_list);
    layout->addWidget(m_footer);

    connect(m_list, &QListWidget::currentRowChanged, this, &PopupList::currentChanged);
    connect(m_list, &QListWidget::itemClicked, this,
            [this](const QListWidgetItem *item) { emit activated(item->data(IdRole).toInt()); });
    hide();
}

void PopupList::setRows(const QList<Row> &rows)
{
    {
        const QSignalBlocker blocker(m_list);
        m_list->clear();
        for (const Row &row : rows) {
            auto *item = new QListWidgetItem(row.text, m_list);
            item->setData(IdRole, row.id);
            item->setData(BadgeRole, row.badge);
            item->setData(ColorRole, row.badgeColor);
            item->setData(DetailRole, row.detail);
        }
        m_list->setCurrentRow(0);
    }
    updateSize();
    emit currentChanged();
}

void PopupList::setFooter(const QString &text)
{
    m_footer->setText(m_footer->fontMetrics().elidedText(text, Qt::ElideMiddle, kWidth - 16));
    m_footer->setHidden(text.isEmpty());
    updateSize();
}

void PopupList::updateSize()
{
    const int rows = qBound(1, m_list->count(), kVisibleRows);
    const int footer = m_footer->isHidden() ? 0 : m_footer->sizeHint().height();
    const int height = rows * qMax(1, m_list->sizeHintForRow(0)) + footer + 4;
    resize(kWidth, height);
}

void PopupList::move(int delta)
{
    const int count = m_list->count();
    if (count > 0)
        m_list->setCurrentRow((m_list->currentRow() + delta + count) % count);
}

int PopupList::currentId() const
{
    const QListWidgetItem *item = m_list->currentItem();
    return item ? item->data(IdRole).toInt() : -1;
}

QStringList PopupList::texts() const
{
    QStringList out;
    for (int i = 0; i < m_list->count(); ++i)
        out << m_list->item(i)->text();
    return out;
}
