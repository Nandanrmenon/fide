#pragma once

#include <QHash>
#include <QSet>
#include <QTimer>
#include <QWidget>

class QLineEdit;
class QTreeWidget;
class QTreeWidgetItem;

// The project's files. Folders are read when they are first expanded.
class FileTree : public QWidget
{
    Q_OBJECT

public:
    explicit FileTree(QWidget *parent = nullptr);

    void setRoot(const QString &path, const QStringList &expandedFolders = {});
    void refresh();
    // Expanded folders relative to the root.
    QStringList expandedFolders() const;
    QString selectedPath() const;
    void expandFolder(const QString &path);
    // A letter for each changed file, by path.
    void setGitStatus(const QHash<QString, QChar> &status);

signals:
    void fileActivated(const QString &path);
    void imageRequested(const QString &path);
    void createRequested(const QString &folder, bool isFolder);
    void renameRequested(const QString &path);
    void deleteRequested(const QString &path);

protected:
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    void activate(QTreeWidgetItem *item);
    void showMenu(const QPoint &position);
    void addChildren(QTreeWidgetItem *parent, const QString &folder);
    bool addMatches(QTreeWidgetItem *parent, const QString &folder, const QString &query);
    QTreeWidgetItem *makeItem(const QString &path, bool isFolder) const;

    void applyGitStatus(QTreeWidgetItem *item) const;

    QString m_root;
    QHash<QString, QChar> m_gitStatus;
    QSet<QString> m_changedFolders;
    QSet<QString> m_expanded; // absolute paths
    QLineEdit *m_filter;
    QTreeWidget *m_tree;
    QTimer m_filterTimer;
    bool m_rebuilding = false;
};
