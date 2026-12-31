#pragma once

#include <QFrame>

class QLabel;
class QListWidget;

// A list that never takes the keyboard focus away from the editor.
class PopupList : public QFrame
{
    Q_OBJECT

public:
    struct Row { QString badge; QColor badgeColor; QString text; QString detail; int id; };

    explicit PopupList(QWidget *parent);

    void setRows(const QList<Row> &rows);
    void setFooter(const QString &text);
    void move(int delta);
    int currentId() const;
    QStringList texts() const;
    using QFrame::move;

signals:
    void currentChanged();
    void activated(int id);

private:
    void updateSize();

    QListWidget *m_list;
    QLabel *m_footer;
};
