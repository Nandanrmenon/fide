#pragma once

#include <QFrame>
#include <QStringList>

class PopupList;
class QLineEdit;

// How well a file fits what was typed; lower is better, -1 means not at all. The path is
// relative to the project and has forward slashes.
int fileScore(const QString &query, const QString &path);

// Opens a file of the project by a part of its name, and a line of it with ":12".
class QuickOpen : public QFrame
{
    Q_OBJECT

public:
    explicit QuickOpen(QWidget *window);

    // The files that are offered first, such as the open ones, are absolute paths.
    void open(const QString &root, const QStringList &first);

signals:
    // The path is empty for a line of the current file. The line is from 0, or -1.
    void chosen(const QString &path, int line);

protected:
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    void filter();
    void accept(int id);

    QLineEdit *m_query;
    PopupList *m_list;
    QStringList m_files; // relative to the project
    QString m_root;
    int m_line = -1;
};
