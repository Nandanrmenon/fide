#pragma once

#include "terminalscreen.h"

#include <QAbstractScrollArea>
#include <QProcessEnvironment>
#include <QStringDecoder>
#include <QTimer>

class Pty;

// A terminal with one program in it.
class TerminalView : public QAbstractScrollArea
{
    Q_OBJECT

public:
    explicit TerminalView(QWidget *parent = nullptr);
    ~TerminalView() override;

    void start(const QString &program, const QStringList &arguments, const QString &folder,
               const QProcessEnvironment &environment);
    // As if the user had typed or pasted it.
    void send(const QByteArray &data);
    void paste(const QString &text);
    QString text() const { return m_screen.text(); }
    QString selectedText() const;
    QString title() const { return m_screen.title(); }
    void setTerminalFont(const QFont &font);

    // Whether a key is for the window rather than for the program in the terminal.
    static bool isWindowShortcut(const QKeyEvent *event);
    // What a key sends to the program.
    static QByteArray encode(const QKeyEvent *event, bool applicationCursor);

signals:
    void titleChanged();
    // The program printed something and is now quiet, so files may have changed.
    void settled();
    // failed: there is something to read, such as why it did not start.
    void finished(bool failed);

protected:
    bool event(QEvent *event) override;
    void changeEvent(QEvent *event) override;
    void paintEvent(QPaintEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;
    void scrollContentsBy(int dx, int dy) override;
    void keyPressEvent(QKeyEvent *event) override;
    void inputMethodEvent(QInputMethodEvent *event) override;
    QVariant inputMethodQuery(Qt::InputMethodQuery query) const override;
    void focusInEvent(QFocusEvent *event) override;
    void focusOutEvent(QFocusEvent *event) override;
    bool focusNextPrevChild(bool next) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    void mouseDoubleClickEvent(QMouseEvent *event) override;
    void wheelEvent(QWheelEvent *event) override;
    void contextMenuEvent(QContextMenuEvent *event) override;

private:
    void received(const QByteArray &data);
    void updateSize();
    void updateScrollBar(bool follow);
    void updateColors();
    void copy() const;
    void select(QPoint from, QPoint to);
    void selectWord(QPoint at);
    // The place between two characters that is nearest, or the character itself.
    QPoint positionAt(QPointF point, bool nearest) const;
    QRectF cursorRect() const;
    bool reportMouse(int button, QPointF point, Qt::KeyboardModifiers modifiers, bool release);
    QColor color(quint32 value, bool foreground) const;

    TerminalScreen m_screen;
    Pty *m_pty;
    QStringDecoder m_decoder;
    QTimer m_settled;
    QTimer m_scroll; // while selecting beyond the edge
    QFont m_font;
    qreal m_cellWidth = 8;
    int m_cellHeight = 16;
    int m_ascent = 12;
    QColor m_colors[16];
    QString m_preedit; // text an input method is still working on
    QPoint m_anchor; // where the selection started; lines count from the first ever printed
    QPoint m_selectionStart, m_selectionEnd;
    QPointF m_mouse;
    QPoint m_reported = {-1, -1};
    int m_button = -1; // that the program knows is pressed
    int m_wheel = 0;
    bool m_selecting = false;
    bool m_ended = false;
    qint64 m_started = 0;
};
