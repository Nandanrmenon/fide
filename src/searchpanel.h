#pragma once

#include "textsearch.h"

#include <QSet>
#include <QTimer>
#include <QWidget>

#include <functional>

class CodeEditor;
class QLabel;
class QLineEdit;
class QPushButton;
class QToolButton;
class QTreeWidget;
class QTreeWidgetItem;

// Find and replace in all files of the project.
class SearchPanel : public QWidget
{
    Q_OBJECT

public:
    explicit SearchPanel(QWidget *parent = nullptr);
    ~SearchPanel() override;

    void setRoot(const QString &path);
    void activate(const QString &query);
    // Replaces every match in the files that were found; returns the files that failed.
    QStringList replaceAll();
    // Keep the results as the files are, also while they are edited.
    void fileChanged(const QString &path);
    void refresh();

    // Finds the editor of an open file, whose unsaved text is searched instead.
    std::function<CodeEditor *(const QString &path)> editorFor;

signals:
    void matchActivated(const QString &path, QPoint position, int length);
    void filesChanged();

protected:
    void showEvent(QShowEvent *event) override;

private:
    void start();
    void startAgain();
    void update();
    QTreeWidgetItem *find(const QString &path, qsizetype limit, qsizetype *count) const;
    void showFresh();
    void searchSome();
    void showStatus(bool done);
    bool readText(const QString &path, QString *text) const;
    void confirmReplace();
    QRegularExpression regex() const;

    QString m_root;
    QLineEdit *m_query;
    QLineEdit *m_replacement;
    QToolButton *m_case;
    QToolButton *m_word;
    QToolButton *m_regex;
    QPushButton *m_replaceButton;
    QLabel *m_status;
    QTreeWidget *m_results;
    QTimer m_delay;
    QTimer m_step; // searches a few files at a time, so the window stays responsive
    QStringList m_files;
    QStringList m_found;
    qsizetype m_next = 0;
    qsizetype m_count = 0;
    // What changed since the search; brought up to date once the user can see it.
    QTimer m_update;
    QSet<QString> m_changed;
    QSet<QString> m_left; // files that are not searched, such as ignored ones
    bool m_allChanged = false;
    bool m_again = false; // searching once more, while the old results are still shown
    QList<QTreeWidgetItem *> m_fresh;
};
