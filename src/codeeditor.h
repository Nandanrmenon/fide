#pragma once

#include "debugger.h"
#include "languages.h"
#include "linediff.h"
#include "lspclient.h"
#include "settings.h"
#include "snippets.h"
#include "testfinder.h"
#include "textfile.h"

#include <QPlainTextEdit>
#include <QTimer>

#include <functional>

class Highlighter;

// A text between the others that is not in the file, such as the type of a variable.
struct Hint {
    QPoint position;
    QString text;
    bool operator==(const Hint &) const = default;
};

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
    // Tidy: also removes spaces at the ends of lines and the like, if an .editorconfig wants that.
    bool save(QString *error, bool tidy = false);

    // What another program did to the file since it was loaded or saved.
    enum class Disk { Same, Changed, Gone };
    Disk disk() const { return m_disk; }
    // Looks at the file again.
    Disk checkDisk();
    // Takes over the text on disk. The cursor stays where it is, and it can be undone.
    bool reload(QString *error);
    // Puts in other text as one change that can be undone.
    void replaceText(const QString &text);
    // Of the file when it was loaded or saved.
    QByteArray checksum() const { return m_file.checksum; }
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
    void duplicateLines();
    void moveLines(bool down);
    void deleteLines();
    // Undo, cut and so on, by the name of the command. They work with several cursors too.
    void runEditCommand(const QString &command);

    // Hides the lines that belong to a line. Where the cursor goes is always shown.
    void toggleFold(const QTextBlock &block);
    void foldHere();
    void unfoldHere();
    void foldAll();
    void unfoldAll();

    // More cursors that do the same as the usual one.
    void selectNextMatch();
    void selectAllMatches();
    void addCursor(bool below);
    bool hasSeveralCursors() const { return !m_cursors.isEmpty(); }

    // Highlights text found by the find bar. Each is a start position and a length.
    void setSearchMatches(const QList<QPair<int, int>> &matches);

    // Replaces a part of the text with a snippet. Tab then goes from one of its places to the next.
    void insertSnippet(int start, int end, const Snippet &snippet);
    bool isInSnippet() const { return !m_stopsAhead.isEmpty(); }

    // Where else the name at the cursor is, each a start position and a length.
    using Places = QList<QPair<int, int>>;
    // Asks the language server, and returns false if it cannot tell. Otherwise the text is searched.
    std::function<bool(QPoint, std::function<void(const Places &)>)> askForPlaces;
    Places samePlaces() const;

    void setHints(const QList<Hint> &hints);
    QList<Hint> hints() const;

    void setDiagnostics(const QList<Diagnostic> &diagnostics);
    QJsonArray diagnosticsAt(int position) const;
    QString diagnosticTextAt(int position) const;

    // The committed text, to mark what is different. It may not be known.
    void setCommitted(bool known, const QString &text = {});
    const QList<LineChange> &changes() const { return m_changes; }
    // Goes to the next or the previous change.
    void stepChange(int direction);
    // Brings back the committed lines of the change at the cursor.
    void undoChange();
    // Of the committed text; an empty list hides them.
    void setBlame(const QList<BlameLine> &blame);
    bool showsBlame() const { return !m_blame.isEmpty(); }

    const QList<Conflict> &conflicts() const { return m_conflicts; }
    void stepConflict(int direction);
    // The one at the cursor, or else the next.
    void resolveConflict(Conflict::Keep keep);

    // Whether there is a debugger for this language: then there is a column for breakpoints.
    void setDebuggable(bool on);
    bool isDebuggable() const { return m_debuggable; }
    QList<Breakpoint> breakpoints() const;
    // The debugger found no place for the unverified ones.
    void setBreakpoints(const QList<Breakpoint> &breakpoints, const QSet<int> &unverified = {});
    void toggleBreakpoint(int line);
    // Where the program is paused, or -1. The top one is where it goes on, others are callers.
    void setPausedLine(int line, bool top = true);
    int pausedLine() const { return m_pausedLine.isNull() ? -1 : m_pausedLine.blockNumber(); }
    // While the program is paused: shows the value of an expression at a place on the screen.
    std::function<void(const QString &expression, QPoint place)> showValue;

    // The tests in this file, marked left of the line numbers.
    void setTests(const QList<TestMark> &tests);
    // The one the cursor is in, null if there is none above it.
    const TestMark *testAtCursor() const;
    void setTestResult(const QString &id, bool passed);

    // What an .editorconfig says about the file goes first.
    void applySettings(const Settings::Editor &settings);
    const Settings::Editor &settings() const { return m_settings; }

    int gutterWidth() const;
    void paintGutter(QPaintEvent *event);
    void gutterPressed(const QMouseEvent *event);
    QString gutterToolTip(QPoint position) const;

signals:
    // The changes and conflicts were found again after the text changed.
    void compared();
    void commitRequested(const QString &commit);
    // The user changed them, or they moved with the text.
    void breakpointsEdited();
    void testRequested(const TestMark &test, bool debug);
    // The user changed the text with the keyboard.
    void typed();
    void zoomRequested(int steps);

protected:
    bool event(QEvent *event) override;
    bool viewportEvent(QEvent *event) override;
    void inputMethodEvent(QInputMethodEvent *event) override;
    void changeEvent(QEvent *event) override;
    void keyPressEvent(QKeyEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void wheelEvent(QWheelEvent *event) override;
    void paintEvent(QPaintEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;

private:
    bool handleEditingKey(QKeyEvent *event);
    bool handleMarkdownKey(const QKeyEvent *event, bool apply);
    bool handleKeyForAll(const QKeyEvent *event);
    void clearCursors();
    void cursorsChanged();
    void editAll(const std::function<void(QTextCursor &)> &change);
    // Closes a bracket or quote, or goes past the closing one. Returns false if there is nothing special to do.
    bool typePair(QTextCursor &cursor, QChar c);
    bool deletePair(QTextCursor &cursor);
    void indentSelection(bool indent);
    void updateSelections();
    void updateColors();
    void setUpHighlighter();
    QFont hintFont() const;
    void layoutGutter();
    void drawIndentGuides(QPaintEvent *event);
    void drawHints();
    void findSamePlaces();
    void showSamePlaces(const Places &places);
    bool nextStop();
    bool expandSnippet();
    void leaveSnippet();
    qsizetype foldAt(const QTextBlock &block) const;
    void applyFolds();
    void showCursorLine();
    QTextBlock blockAtY(qreal y) const;
    void compare();
    qsizetype changeAt(int line) const;
    int blameWidth() const;
    // Of the column for breakpoints and tests.
    int markWidth() const;
    const TestMark *testAt(int line) const;
    void tidy();
    void showBreakpointMenu(int line, QPoint place);
    void editBreakpoint(int line, bool log);
    // Who changed a line, null if it is not committed.
    const BlameLine *blameOf(int line) const;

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
    QList<QTextCursor> m_cursors; // besides textCursor()
    QList<QTextCursor> m_samePlaces;
    QTimer m_placesTimer;
    int m_placesRequest = 0;
    struct ShownHint { QTextCursor at; QString text; qreal width; };
    QList<ShownHint> m_hints; // by position
    QList<QTextCursor> m_stopsAhead; // of the snippet the user fills in
    QTextCursor m_snippetStart, m_snippetEnd;
    bool m_isCommitted = false;
    QStringList m_committed;
    QList<LineChange> m_changes;
    QList<BlameLine> m_blame;
    QList<Conflict> m_conflicts;
    QTimer m_compareTimer;
    struct Stop { QTextCursor at; Breakpoint breakpoint; bool verified; };
    QList<Stop> m_stops;
    QTextCursor m_pausedLine;
    bool m_pausedTop = true;
    bool m_debuggable = false;
    QList<TestMark> m_tests;
    QHash<QString, bool> m_testResults; // by id
    QList<QTextCursor> m_folds; // in the lines that stay
    QList<QTextCursor> m_closers; // just before the closing brackets that were added while typing
    bool containsPosition(const Mark &mark, int position) const;
};
