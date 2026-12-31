#pragma once

#include "settings.h"
#include "textfile.h"

#include <QPlainTextEdit>

class Highlighter;

class CodeEditor : public QPlainTextEdit
{
    Q_OBJECT

public:
    explicit CodeEditor(const QString &path, QWidget *parent = nullptr);

    QString path() const { return m_path; }
    bool load(QString *error);
    bool save(QString *error);

    // The text exactly as typed. toPlainText() would turn non-breaking spaces into spaces.
    QString text() const;
    // Line and column of the cursor, both from 0.
    QPoint cursorPosition() const;
    void setCursorPosition(QPoint position);

    void applySettings(const Settings::Editor &settings);

    int gutterWidth() const;
    void paintGutter(QPaintEvent *event);

protected:
    void changeEvent(QEvent *event) override;
    void keyPressEvent(QKeyEvent *event) override;
    void paintEvent(QPaintEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;

private:
    void newLine();
    void indentSelection(bool indent);
    void insertIndent();
    void updateCurrentLine();
    void updateColors();
    void layoutGutter();
    void drawIndentGuides(QPaintEvent *event);
    int leadingColumns(const QString &text) const;

    QString m_path;
    TextFile m_file;
    Settings::Editor m_settings;
    Highlighter *m_highlighter;
    QWidget *m_gutter;
};
