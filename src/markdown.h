#pragma once

#include <QHash>
#include <QImage>
#include <QPointer>
#include <QSet>
#include <QTextBrowser>
#include <QTimer>
#include <QUrl>

#include <memory>

class CodeEditor;
class QPlainTextEdit;
class QTextTable;
class QToolButton;

// Edits Markdown text. All of these work on the selection and are one undo step.
namespace Markdown {

// Puts the marker, such as **, around the selection or the word at the cursor, or takes it away.
void toggleInline(QPlainTextEdit *editor, const QString &marker);
void insertLink(QPlainTextEdit *editor);
// No heading, then #, ## and ###.
void cycleHeading(QPlainTextEdit *editor);
enum class Line { Bullet, Number, Task, Quote };
void toggleLines(QPlainTextEdit *editor, Line kind);
// Starts the next item of a list or quote, or ends it if the current one is empty.
// Returns false if the cursor is in neither.
bool newLine(QPlainTextEdit *editor);
// Of a heading, as in links to it.
QString anchor(const QString &heading);

} // namespace Markdown

// Shows the Markdown of an editor while it is written, and scrolls along.
class MarkdownPreview : public QTextBrowser
{
    Q_OBJECT

public:
    explicit MarkdownPreview(QWidget *parent = nullptr);
    // Null shows nothing.
    void setEditor(CodeEditor *editor);

signals:
    void fileRequested(const QString &path);

protected:
    void paintEvent(QPaintEvent *event) override;
    void scrollContentsBy(int dx, int dy) override;
    QVariant loadResource(int type, const QUrl &name) override;
    void changeEvent(QEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;

private:
    void render();
    void style();
    // Finds the snippets of code, which get a background and a button to copy them.
    void findSnippets();
    // Has to happen before the text changes, because that may already scroll.
    void forgetSnippets();
    void placeButtons();
    void fitImages(QTextTable *table);
    void findHeadings(const QString &text, int firstLine);
    void follow();
    void open(const QUrl &url);
    // Null if there is none, or not yet.
    QImage image(const QUrl &url);
    void download();

    struct Snippet {
        int first, last; // blocks
        QToolButton *button;
    };
    // In the viewport.
    QRectF area(const Snippet &snippet) const;

    QPointer<CodeEditor> m_editor;
    QTimer m_timer;
    QList<Snippet> m_snippets;
    int m_width = 0;
    // Images from the web for this file. They are null while they load and if that failed.
    QHash<QUrl, QImage> m_downloaded;
    QSet<QUrl> m_wanted;
    QTimer m_download;
    std::unique_ptr<QObject> m_replies; // owns them, so that they end with the file
    // The headings as lines of the editor and blocks here. Empty if they do not match.
    QList<QPair<int, int>> m_headings;
};

// The buttons above a Markdown file.
class MarkdownBar : public QWidget
{
    Q_OBJECT

public:
    explicit MarkdownBar(QWidget *parent = nullptr);
    void setEditor(CodeEditor *editor);
    void setPreviewShown(bool shown);

signals:
    void previewToggled(bool shown);

private:
    QPointer<CodeEditor> m_editor;
    QToolButton *m_preview;
    QList<QPair<QToolButton *, QString>> m_shortcuts; // buttons and their commands
};
