#pragma once

#include <QIcon>
#include <QStyledItemDelegate>

class QLabel;
class QListWidget;

// What the lists of the welcome window and the dialogs have in common.

// Rows with an icon and a name, and maybe a gray line below it. Rows without an icon are
// headings.
class RowDelegate : public QStyledItemDelegate
{
    Q_OBJECT

public:
    enum Role { DetailRole = Qt::UserRole + 20 };

    using QStyledItemDelegate::QStyledItemDelegate;

    QSize sizeHint(const QStyleOptionViewItem &option, const QModelIndex &index) const override;
    void paint(QPainter *painter, const QStyleOptionViewItem &option, const QModelIndex &index) const override;
};

namespace ListRows {

QLabel *heading(const QString &text, qreal size = 1);
// The list at the left of a dialog, which chooses what is at the right.
QListWidget *sideList();
// Between the two.
QWidget *sideLine();
// For a category of plugins.
QIcon categoryIcon(const QString &category);

} // namespace ListRows
