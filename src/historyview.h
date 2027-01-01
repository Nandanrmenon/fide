#pragma once

#include <QSplitter>

#include <functional>

class DiffView;
class QLabel;
class QTreeWidget;

// The commits of the project or of one file, and what the chosen one changed.
class HistoryView : public QSplitter
{
    Q_OBJECT

public:
    using Answer = std::function<void(bool ok, const QByteArray &output)>;

    explicit HistoryView(QWidget *parent = nullptr);

    // Runs git in the project.
    std::function<void(const QStringList &arguments, Answer answer)> git;

    // An empty path is for the whole project.
    void show(const QString &root, const QString &path, const QString &commit = {});
    // Something else than a commit, such as a stash.
    void showPatch(const QStringList &arguments);
    // Only what one commit changed, or a text in the same form.
    void showOnly(const QString &root, const QString &commit);
    void showText(const QString &root, const QString &patch);
    // After a commit or a switch of branches.
    void refresh();

signals:
    void lineActivated(const QString &path, QPoint position);
    void menuRequested(const QString &commit, QPoint position);

private:
    void load();
    void showCommit(const QString &commit);

    QTreeWidget *m_commits;
    DiffView *m_diff;
    QString m_root;
    QString m_path;
    QString m_wanted; // the commit to choose once it is loaded
    int m_count;
    int m_request = 0;
    int m_diffRequest = 0;
};
