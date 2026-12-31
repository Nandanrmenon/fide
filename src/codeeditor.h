#pragma once

#include "languages.h"
#include "lspclient.h"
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
    Language language() const { return m_language; }
    bool isMarkdown() const { return m_language->grammar == LanguageInfo::Grammar::Markdown; }
    // After plugins were installed or removed.
    void reloadLanguage();
    bool load(QString *error);
    bool save(QString *error);

    // What another program did to the file since it was loaded or saved.
    enum class Disk { Same, Changed, Gone };
    Disk disk() const { return m_disk; }
    // Looks at the file again.
    Disk checkDisk();
    // Takes over the text on disk. The cursor stays where it is, and it can be undone.
    bool reload(QString *error);
    // Keeps the text here, so that saving replaces what is on disk now.
    void keepText();

    // The text exactly as typed. toPlainText() would turn non-breaking spaces into spaces.
    QString text() const;
    // Line and column of the cursor, both from 0.
    QPoint cursorPosition() const;
    void setCursorPosition(QPoint position);

    // Conversions between document positions and (column, line), clamped to the text.
    int positionAt(QPoint point) const;
    QPoint pointAt(int position) const;

    // Applies LSP text edits, all given in coordinates of the current text, as one undo step.
    void applyEdits(const QJsonArray &edits);
    void toggleComment();

    // Highlights text found by the find bar. Each is a start position and a length.
    void setSearchMatches(const QList<QPair<int, int>> &matches);

    void setDiagnostics(const QList<Diagnostic> &diagnostics);
    QJsonArray diagnosticsAt(int position) const;
    QString diagnosticTextAt(int position) const;

    void applySettings(const Settings::Editor &settings);

    int gutterWidth() const;
    void paintGutter(QPaintEvent *event);

signals:
    // The user changed the text with the keyboard.
    void typed();

protected:
    bool event(QEvent *event) override;
    void inputMethodEvent(QInputMethodEvent *event) override;
    void changeEvent(QEvent *event) override;
    void keyPressEvent(QKeyEvent *event) override;
    void paintEvent(QPaintEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;

private:
    bool handleEditingKey(QKeyEvent *event);
    bool handleMarkdownKey(const QKeyEvent *event, bool apply);
    void newLine();
    void indentSelection(bool indent);
    void insertIndent();
    void updateSelections();
    void updateColors();
    void layoutGutter();
    void drawIndentGuides(QPaintEvent *event);
    int leadingColumns(const QString &text) const;

    const QString m_path;
    Language m_language;
    TextFile m_file; // without its text
    Disk m_disk = Disk::Same;
    Settings::Editor m_settings;
    Highlighter *m_highlighter;
    QWidget *m_gutter;
    // Cursors, so the underlines move with the text while it is edited.
    struct Mark { QTextCursor range; Diagnostic diagnostic; };
    QList<Mark> m_marks;
    QList<QTextCursor> m_matches;
    bool containsPosition(const Mark &mark, int position) const;
};
