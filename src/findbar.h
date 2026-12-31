#pragma once

#include "textsearch.h"

#include <QPointer>
#include <QTimer>
#include <QWidget>

class CodeEditor;
class QLabel;
class QLineEdit;
class QToolButton;

// Find and replace in the current file.
class FindBar : public QWidget
{
    Q_OBJECT

public:
    explicit FindBar(QWidget *parent = nullptr);

    void setEditor(CodeEditor *editor);
    void open(bool replace);
    void step(int direction);

protected:
    bool eventFilter(QObject *watched, QEvent *event) override;
    void hideEvent(QHideEvent *event) override;

private:
    void search();
    void select(const TextSearch::Match &match);
    void replaceOne();
    void replaceAll();
    qsizetype selectedMatch() const;
    void updateCount();

    QPointer<CodeEditor> m_editor;
    QLineEdit *m_query;
    QLineEdit *m_replacement;
    QWidget *m_replaceRow;
    QLabel *m_count;
    QToolButton *m_case;
    QToolButton *m_word;
    QToolButton *m_regex;
    QTimer m_timer;
    QList<TextSearch::Match> m_matches;
};

// A small checkable button for a search option.
QToolButton *makeSearchOption(const QString &text, const QString &toolTip);
