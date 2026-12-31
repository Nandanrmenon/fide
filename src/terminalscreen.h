#pragma once

#include <QByteArray>
#include <QColor>
#include <QList>
#include <QPoint>
#include <QSize>
#include <QString>

#include <deque>
#include <utility>
#include <vector>

// What a terminal shows: takes the text and control sequences programs print, in the way of xterm.
// Lines are counted from the oldest one in the history.
class TerminalScreen
{
public:
    enum Flag : quint16 { Bold = 1, Faint = 2, Italic = 4, Underline = 8, Inverse = 16, Invisible = 32, StrikeOut = 64 };
    // Colors are 0 for the default, kPalette + index or kRgb + 0xrrggbb.
    static constexpr quint32 kPalette = 0x01000000, kRgb = 0x02000000;
    // The right half of a wide character.
    static constexpr char32_t kRest = 0xFFFFFFFF;

    struct Style
    {
        quint32 foreground = 0;
        quint32 background = 0;
        quint16 flags = 0;
        bool operator==(const Style &) const = default;
    };
    struct Cell
    {
        char32_t ch = 0; // 0 where nothing was written
        char32_t mark = 0; // an accent or the like on top of it
        Style style;
    };
    struct Line
    {
        std::vector<Cell> cells; // may be shorter or longer than the screen is wide
        bool wrapped = false; // goes on in the next line
    };
    enum class Mouse { None, Clicks, Drags, Moves };

    TerminalScreen();

    void write(const QString &text);
    // keepHistory: do not take lines back from the history when the screen gets higher.
    void resize(QSize size, bool keepHistory = false);
    QSize size() const { return {m_columns, m_rows}; }

    int lineCount() const { return int(m_history.size()) + m_rows; }
    int historySize() const { return int(m_history.size()); }
    // How many lines the history has lost so far, to notice that line numbers changed.
    qint64 lostLines() const { return m_lost; }
    const Line &line(int index) const;
    // Column and line; the column of the last cell of a wide character is part of it.
    QString text(QPoint from, QPoint to) const;
    QString text() const { return text({0, 0}, {m_columns, lineCount() - 1}); }

    QPoint cursor() const { return {m_screen.x, historySize() + m_screen.y}; }
    bool cursorVisible() const { return m_cursorVisible; }
    bool alternate() const { return m_alternate; }
    bool applicationCursor() const { return m_applicationCursor; }
    bool bracketedPaste() const { return m_bracketedPaste; }
    bool reportsFocus() const { return m_reportsFocus; }
    Mouse mouse() const { return m_mouse; }
    bool sgrMouse() const { return m_sgrMouse; }
    QString title() const { return m_title; }

    // Answers to questions of the program, to be sent to it.
    QByteArray takeReplies() { return std::exchange(m_replies, {}); }
    // For programs that ask, such as editors that choose a light or dark theme.
    void setColors(const QColor &foreground, const QColor &background);

    // How many columns a character takes: 0, 1 or 2.
    static int width(char32_t c);

private:
    struct Cursor
    {
        int x = 0, y = 0;
        Style style;
        bool origin = false;
        bool drawing[2] = {false, false};
        int charset = 0;
    };
    struct Screen
    {
        std::vector<Line> lines;
        int x = 0, y = 0;
        Cursor saved;
    };
    enum class State { Text, Escape, Intermediate, Csi, Osc, OscEscape, String, StringEscape };

    void process(char32_t c);
    void control(char32_t c);
    void put(char32_t c);
    void escape(char32_t c);
    void csi(char32_t c);
    void osc();
    void setMode(int mode, bool on, bool isPrivate);
    void setStyle();
    int parameter(int index, int fallback) const;
    void reset(bool full);

    Cell &cell(int x, int y);
    void moveTo(int x, int y);
    void erase(int y, int from, int to);
    void eraseLines(int from, int to);
    void lineFeed();
    void scrollUp(int top, int bottom, int count);
    void scrollDown(int top, int bottom, int count);
    void insertCells(int count);
    void deleteCells(int count);
    void showAlternate(bool on);
    void saveCursor();
    void restoreCursor();
    void toHistory(Line line);
    void resize(Screen &screen, int rows, bool main, bool keepHistory);
    void resetTabs();

    int m_columns = 80;
    int m_rows = 24;
    Screen m_screen;
    Screen m_other; // the one of the normal and the alternate screen that is not shown
    std::deque<Line> m_history;
    qint64 m_lost = 0;
    Style m_style;
    int m_top = 0, m_bottom = 23; // the lines that scroll
    bool m_pendingWrap = false; // the last column was written; the next character starts a line
    bool m_origin = false;
    bool m_autoWrap = true;
    bool m_insert = false;
    bool m_newLine = false;
    bool m_drawing[2] = {false, false};
    int m_charset = 0;
    char32_t m_last = 0;
    std::vector<bool> m_tabs;

    bool m_alternate = false;
    bool m_cursorVisible = true;
    bool m_applicationCursor = false;
    bool m_bracketedPaste = false;
    bool m_reportsFocus = false;
    bool m_sgrMouse = false;
    Mouse m_mouse = Mouse::None;
    QString m_title;
    QByteArray m_replies;
    QColor m_foreground = Qt::black;
    QColor m_background = Qt::white;

    State m_state = State::Text;
    std::vector<std::vector<int>> m_parameters; // each with its parts that are separated by colons
    char32_t m_prefix = 0; // such as ? in CSI ? 25 h
    char32_t m_intermediate = 0;
    QString m_string;
};
