#pragma once

#include "textsearch.h"

#include <QTimer>
#include <QWidget>

#include <functional>

class CodeEditor;
class QLabel;
class QLineEdit;
class QPushButton;
class QToolButton;
class QTreeWidget;

// Find and replace in all files of the project.
class SearchPanel : public QWidget
{
    Q_OBJECT

public:
    explicit SearchPanel(QWidget *parent = nullptr);

    void setRoot(const QString &path);
    void activate(const QString &query);
    // Replaces every match in the files that were found; returns the files that failed.
    QStringList replaceAll();

    // Finds the editor of an open file, whose unsaved text is searched instead.
    std::function<CodeEditor *(const QString &path)> editorFor;

signals:
    void matchActivated(const QString &path, QPoint position, int length);
    void filesChanged();

private:
    void start();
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
};
