#pragma once

#include <QIcon>
#include <QStyledItemDelegate>
#include <QToolButton>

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

// A wide button with its icon and text at the left in every style; Breeze would center them.
// Long texts are shortened.
class SideButton : public QToolButton
{
    Q_OBJECT

public:
    SideButton(const QIcon &icon, const QString &text);
    QSize sizeHint() const override;
    QSize minimumSizeHint() const override { return {60, sizeHint().height()}; }

protected:
    void paintEvent(QPaintEvent *event) override;
};

namespace ListRows {

// Whether the style draws a selected row in a strong color, and the color for text on a row.
bool isStrong(const QStyleOptionViewItem &item);
QColor textColor(const QStyleOptionViewItem &item);

// Such as "5 minutes ago", and the date after a month.
QString ago(const QDateTime &time);

QLabel *heading(const QString &text, qreal size = 1);
// The list at the left of a dialog, which chooses what is at the right.
QListWidget *sideList();
// Between the two.
QWidget *sideLine();
// For a category of plugins.
QIcon categoryIcon(const QString &category);

} // namespace ListRows
