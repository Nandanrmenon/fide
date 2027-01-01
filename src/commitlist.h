#pragma once

#include <QSet>
#include <QTimer>
#include <QWidget>

#include <functional>

class QLabel;
class QLineEdit;
class QListWidget;
class QListWidgetItem;
class QToolButton;

// The commits of the branch, as a page of the Git panel.
class CommitList : public QWidget
{
    Q_OBJECT

public:
    using Answer = std::function<void(bool ok, const QByteArray &output)>;

    explicit CommitList(QWidget *parent = nullptr);

    // Runs git in the project.
    std::function<void(const QStringList &arguments, Answer answer)> git;
    // Reads them again, at the latest when the page is shown.
    void refresh();
    void clear();
    // Whether commits of other branches are in the list too.
    bool showsAll() const;

signals:
    void commitChosen(const QString &commit, const QString &subject);
    void menuRequested(const QString &commit, QPoint position);

protected:
    void showEvent(QShowEvent *event) override;

private:
    void load();
    void choose(const QListWidgetItem *item);

    QLineEdit *m_search;
    QToolButton *m_all;
    QListWidget *m_list;
    QLabel *m_none;
    QTimer m_typing;
    QSet<QString> m_local; // not pushed yet
    int m_count;
    int m_request = 0;
    bool m_stale = true;
};
