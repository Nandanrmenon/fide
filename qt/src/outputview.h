#pragma once

#include <QWidget>

class QLineEdit;
class QPlainTextEdit;

// Shows a program's output, optionally with a line to type input for it.
class OutputView : public QWidget
{
    Q_OBJECT

public:
    explicit OutputView(bool withInput, QWidget *parent = nullptr);

    void append(const QString &text);
    void clear();
    void setInputEnabled(bool enabled);
    QString text() const;

signals:
    void inputEntered(const QString &line);

private:
    QPlainTextEdit *m_text;
    QLineEdit *m_input = nullptr;
};
