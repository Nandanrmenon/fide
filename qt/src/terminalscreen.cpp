#include "terminalscreen.h"

#include <QChar>

#include <algorithm>
#include <iterator>

namespace {

constexpr size_t kMaxHistory = 10000;
constexpr int kMaxString = 4096;
constexpr int kMaxNumber = 65535;
constexpr size_t kMaxParameters = 32;

struct Range
{
    char32_t first, last;
};

// East Asian wide characters and emoji, from Unicode's EastAsianWidth.txt.
constexpr Range kWide[] = {
    {0x1100, 0x115F},   {0x231A, 0x231B},   {0x2329, 0x232A},   {0x23E9, 0x23EC},   {0x23F0, 0x23F0},
    {0x23F3, 0x23F3},   {0x25FD, 0x25FE},   {0x2614, 0x2615},   {0x2648, 0x2653},   {0x267F, 0x267F},
    {0x2693, 0x2693},   {0x26A1, 0x26A1},   {0x26AA, 0x26AB},   {0x26BD, 0x26BE},   {0x26C4, 0x26C5},
    {0x26CE, 0x26CE},   {0x26D4, 0x26D4},   {0x26EA, 0x26EA},   {0x26F2, 0x26F3},   {0x26F5, 0x26F5},
    {0x26FA, 0x26FA},   {0x26FD, 0x26FD},   {0x2705, 0x2705},   {0x270A, 0x270B},   {0x2728, 0x2728},
    {0x274C, 0x274C},   {0x274E, 0x274E},   {0x2753, 0x2755},   {0x2757, 0x2757},   {0x2795, 0x2797},
    {0x27B0, 0x27B0},   {0x27BF, 0x27BF},   {0x2B1B, 0x2B1C},   {0x2B50, 0x2B50},   {0x2B55, 0x2B55},
    {0x2E80, 0x303E},   {0x3041, 0x3247},   {0x3250, 0x4DBF},   {0x4E00, 0xA4C6},   {0xA960, 0xA97C},
    {0xAC00, 0xD7A3},   {0xF900, 0xFAFF},   {0xFE10, 0xFE19},   {0xFE30, 0xFE6B},   {0xFF01, 0xFF60},
    {0xFFE0, 0xFFE6},   {0x16FE0, 0x18CFF}, {0x18D00, 0x18D08}, {0x1AFF0, 0x1B2FB}, {0x1F004, 0x1F004},
    {0x1F0CF, 0x1F0CF}, {0x1F18E, 0x1F18E}, {0x1F191, 0x1F19A}, {0x1F200, 0x1F320}, {0x1F32D, 0x1F335},
    {0x1F337, 0x1F37C}, {0x1F37E, 0x1F393}, {0x1F3A0, 0x1F3CA}, {0x1F3CF, 0x1F3D3}, {0x1F3E0, 0x1F3F0},
    {0x1F3F4, 0x1F3F4}, {0x1F3F8, 0x1F43E}, {0x1F440, 0x1F440}, {0x1F442, 0x1F4FC}, {0x1F4FF, 0x1F53D},
    {0x1F54B, 0x1F54E}, {0x1F550, 0x1F567}, {0x1F57A, 0x1F57A}, {0x1F595, 0x1F596}, {0x1F5A4, 0x1F5A4},
    {0x1F5FB, 0x1F64F}, {0x1F680, 0x1F6C5}, {0x1F6CC, 0x1F6CC}, {0x1F6D0, 0x1F6D2}, {0x1F6D5, 0x1F6D7},
    {0x1F6DC, 0x1F6DF}, {0x1F6EB, 0x1F6EC}, {0x1F6F4, 0x1F6FC}, {0x1F7E0, 0x1F7EB}, {0x1F7F0, 0x1F7F0},
    {0x1F90C, 0x1F93A}, {0x1F93C, 0x1F945}, {0x1F947, 0x1F9FF}, {0x1FA70, 0x1FAFF}, {0x20000, 0x2FFFD},
    {0x30000, 0x3FFFD},
};

// What ` to ~ stand for in the character set for lines and boxes.
constexpr char16_t kDrawing[] = u"\u25C6\u2592\u2409\u240C\u240D\u240A\u00B0\u00B1\u2424\u240B\u2518\u2510\u250C\u2514\u253C"
                                u"\u23BA\u23BB\u2500\u23BC\u23BD\u251C\u2524\u2534\u252C\u2502\u2264\u2265\u03C0\u2260\u00A3\u00B7";

} // namespace

int TerminalScreen::width(char32_t c)
{
    if (c < 0x300)
        return 1;
    const auto *range = std::lower_bound(std::begin(kWide), std::end(kWide), c, [](const Range &r, char32_t v) { return r.last < v; });
    if (range != std::end(kWide) && c >= range->first)
        return 2;
    switch (QChar::category(c)) {
    case QChar::Mark_NonSpacing:
    case QChar::Mark_Enclosing:
    case QChar::Other_Format:
        return 0;
    default:
        return c >= 0x1160 && c <= 0x11FF ? 0 : 1; // the later parts of Korean syllables
    }
}

TerminalScreen::TerminalScreen()
{
    m_screen.lines.resize(size_t(m_rows));
    m_other.lines.resize(size_t(m_rows));
    resetTabs();
}

void TerminalScreen::setColors(const QColor &foreground, const QColor &background)
{
    m_foreground = foreground;
    m_background = background;
}

const TerminalScreen::Line &TerminalScreen::line(int index) const
{
    const int history = historySize();
    return index < history ? m_history[size_t(index)] : m_screen.lines[size_t(index - history)];
}

QString TerminalScreen::text(QPoint from, QPoint to) const
{
    QString out;
    for (int y = qMax(0, from.y()); y <= qMin(to.y(), lineCount() - 1); ++y) {
        const Line &row = line(y);
        const int first = y == from.y() ? from.x() : 0;
        const int last = qMin(y == to.y() ? to.x() : kMaxNumber, int(row.cells.size()));
        QString part;
        for (int x = first; x < last; ++x) {
            const Cell &c = row.cells[size_t(x)];
            if (c.ch == kRest)
                continue;
            part += c.ch ? QString::fromUcs4(&c.ch, 1) : QStringLiteral(" ");
            if (c.mark)
                part += QString::fromUcs4(&c.mark, 1);
        }
        if (!row.wrapped)
            while (part.endsWith(u' '))
                part.chop(1);
        out += part;
        if (!row.wrapped && y < to.y())
            out += u'\n';
    }
    return out;
}

// ---- Size ----

void TerminalScreen::resetTabs()
{
    m_tabs.assign(size_t(m_columns), false);
    for (size_t x = 0; x < m_tabs.size(); x += 8)
        m_tabs[x] = true;
}

void TerminalScreen::toHistory(Line line)
{
    // Most lines are much shorter than the screen.
    while (!line.wrapped && !line.cells.empty() && !line.cells.back().ch && line.cells.back().style == Style())
        line.cells.pop_back();
    line.cells.shrink_to_fit();
    m_history.push_back(std::move(line));
    if (m_history.size() > kMaxHistory) {
        m_history.pop_front();
        ++m_lost;
    }
}

void TerminalScreen::resize(Screen &screen, int rows, bool main, bool keepHistory)
{
    auto &lines = screen.lines;
    while (int(lines.size()) > rows) {
        // Empty lines below the cursor go first.
        if (screen.y < int(lines.size()) - 1) {
            lines.pop_back();
        } else {
            if (main)
                toHistory(std::move(lines.front()));
            lines.erase(lines.begin());
            --screen.y;
            screen.saved.y = qMax(0, screen.saved.y - 1);
        }
    }
    while (int(lines.size()) < rows) {
        if (main && !keepHistory && !m_history.empty()) {
            lines.insert(lines.begin(), std::move(m_history.back()));
            m_history.pop_back();
            ++screen.y;
            ++screen.saved.y;
        } else {
            lines.emplace_back();
        }
    }
    screen.x = qMin(screen.x, m_columns - 1);
    screen.saved.x = qMin(screen.saved.x, m_columns - 1);
    screen.saved.y = qMin(screen.saved.y, rows - 1);
}

void TerminalScreen::resize(QSize size, bool keepHistory)
{
    const int columns = qBound(2, size.width(), 1000), rows = qBound(1, size.height(), 1000);
    if (columns == m_columns && rows == m_rows)
        return;
    m_columns = columns;
    resize(m_screen, rows, !m_alternate, keepHistory);
    resize(m_other, rows, m_alternate, keepHistory);
    m_rows = rows;
    m_top = 0;
    m_bottom = rows - 1;
    m_pendingWrap = false;
    resetTabs();
}

// ---- Editing ----

TerminalScreen::Cell &TerminalScreen::cell(int x, int y)
{
    auto &cells = m_screen.lines[size_t(y)].cells;
    if (int(cells.size()) <= x)
        cells.resize(size_t(x) + 1);
    return cells[size_t(x)];
}

void TerminalScreen::moveTo(int x, int y)
{
    m_screen.x = qBound(0, x, m_columns - 1);
    m_screen.y = m_origin ? qBound(m_top, y + m_top, m_bottom) : qBound(0, y, m_rows - 1);
    m_pendingWrap = false;
}

void TerminalScreen::erase(int y, int from, int to)
{
    Line &row = m_screen.lines[size_t(y)];
    // Half a wide character can't stay.
    if (from > 0 && from < int(row.cells.size()) && row.cells[size_t(from)].ch == kRest)
        row.cells[size_t(from) - 1].ch = 0;
    if (to < int(row.cells.size()) && row.cells[size_t(to)].ch == kRest)
        row.cells[size_t(to)].ch = 0;
    Cell blank;
    blank.style.background = m_style.background;
    if (to >= m_columns) {
        row.wrapped = false;
        if (int(row.cells.size()) > from)
            row.cells.resize(size_t(from));
        if (!blank.style.background)
            return;
    }
    if (int(row.cells.size()) < to)
        row.cells.resize(size_t(to));
    std::fill(row.cells.begin() + from, row.cells.begin() + to, blank);
}

void TerminalScreen::eraseLines(int from, int to)
{
    for (int y = from; y < to; ++y)
        erase(y, 0, m_columns);
}

void TerminalScreen::scrollUp(int top, int bottom, int count)
{
    auto &lines = m_screen.lines;
    for (count = qMin(count, bottom - top + 1); count > 0; --count) {
        if (top == 0 && !m_alternate)
            toHistory(std::move(lines.front()));
        lines.erase(lines.begin() + top);
        lines.emplace(lines.begin() + bottom);
        erase(bottom, 0, m_columns);
    }
}

void TerminalScreen::scrollDown(int top, int bottom, int count)
{
    auto &lines = m_screen.lines;
    for (count = qMin(count, bottom - top + 1); count > 0; --count) {
        lines.erase(lines.begin() + bottom);
        lines.emplace(lines.begin() + top);
        erase(top, 0, m_columns);
    }
}

void TerminalScreen::lineFeed()
{
    m_pendingWrap = false;
    if (m_screen.y == m_bottom)
        scrollUp(m_top, m_bottom, 1);
    else if (m_screen.y < m_rows - 1)
        ++m_screen.y;
}

void TerminalScreen::insertCells(int count)
{
    auto &cells = m_screen.lines[size_t(m_screen.y)].cells;
    if (int(cells.size()) <= m_screen.x)
        return;
    if (m_screen.x > 0 && cells[size_t(m_screen.x)].ch == kRest) {
        cells[size_t(m_screen.x)].ch = 0;
        cells[size_t(m_screen.x) - 1].ch = 0;
    }
    count = qMin(count, m_columns - m_screen.x);
    Cell blank;
    blank.style.background = m_style.background;
    cells.insert(cells.begin() + m_screen.x, size_t(count), blank);
    if (int(cells.size()) > m_columns) {
        if (cells[size_t(m_columns)].ch == kRest)
            cells[size_t(m_columns) - 1].ch = 0;
        cells.resize(size_t(m_columns));
    }
    m_pendingWrap = false;
}

void TerminalScreen::deleteCells(int count)
{
    auto &cells = m_screen.lines[size_t(m_screen.y)].cells;
    if (int(cells.size()) > m_columns) // from when the screen was wider
        cells.resize(size_t(m_columns));
    const int end = qMin(m_screen.x + count, int(cells.size()));
    if (end > m_screen.x) {
        erase(m_screen.y, m_screen.x, qMin(end, m_columns - 1));
        if (int(cells.size()) >= end)
            cells.erase(cells.begin() + m_screen.x, cells.begin() + end);
    }
    m_pendingWrap = false;
}

void TerminalScreen::put(char32_t c)
{
    if (m_drawing[m_charset] && c >= 0x60 && c <= 0x7E)
        c = kDrawing[c - 0x60];
    const int columns = width(c);
    if (!columns) {
        int x = m_pendingWrap ? m_screen.x : m_screen.x - 1;
        if (x >= 0 && cell(x, m_screen.y).ch == kRest)
            --x;
        if (x >= 0 && cell(x, m_screen.y).ch && !cell(x, m_screen.y).mark)
            cell(x, m_screen.y).mark = c;
        return;
    }
    if (m_autoWrap && (m_pendingWrap || m_screen.x + columns > m_columns)) {
        m_screen.lines[size_t(m_screen.y)].wrapped = true;
        m_screen.x = 0;
        lineFeed();
    }
    m_screen.x = qMin(m_screen.x, m_columns - columns);
    if (m_insert)
        insertCells(columns);
    const int x = m_screen.x, y = m_screen.y;
    cell(x + columns - 1, y); // may move the cells
    if (x > 0 && cell(x, y).ch == kRest)
        cell(x - 1, y).ch = 0;
    auto &cells = m_screen.lines[size_t(y)].cells;
    if (int(cells.size()) > x + columns && cells[size_t(x + columns)].ch == kRest)
        cells[size_t(x + columns)].ch = 0;
    cell(x, y) = {c, 0, m_style};
    if (columns == 2)
        cell(x + 1, y) = {kRest, 0, m_style};
    m_last = c;
    m_screen.x += columns;
    if (m_screen.x >= m_columns) {
        m_screen.x = m_columns - 1;
        m_pendingWrap = true;
    }
}

// ---- State ----

void TerminalScreen::saveCursor()
{
    m_screen.saved = {m_screen.x, m_screen.y, m_style, m_origin, {m_drawing[0], m_drawing[1]}, m_charset};
}

void TerminalScreen::restoreCursor()
{
    const Cursor &saved = m_screen.saved;
    m_screen.x = saved.x;
    m_screen.y = saved.y;
    m_style = saved.style;
    m_origin = saved.origin;
    std::copy(std::begin(saved.drawing), std::end(saved.drawing), m_drawing);
    m_charset = saved.charset;
    m_pendingWrap = false;
}

void TerminalScreen::showAlternate(bool on)
{
    if (on == m_alternate)
        return;
    m_alternate = on;
    const int x = m_screen.x, y = m_screen.y;
    std::swap(m_screen, m_other);
    m_screen.x = x;
    m_screen.y = y;
    m_pendingWrap = false;
}

void TerminalScreen::reset(bool full)
{
    m_style = {};
    m_top = 0;
    m_bottom = m_rows - 1;
    m_origin = m_insert = m_newLine = m_applicationCursor = m_pendingWrap = false;
    m_autoWrap = m_cursorVisible = true;
    m_drawing[0] = m_drawing[1] = false;
    m_charset = 0;
    m_screen.saved = {};
    if (!full)
        return;
    showAlternate(false);
    m_bracketedPaste = m_reportsFocus = m_sgrMouse = false;
    m_mouse = Mouse::None;
    resetTabs();
    eraseLines(0, m_rows);
    m_screen.x = m_screen.y = 0;
}

void TerminalScreen::setMode(int mode, bool on, bool isPrivate)
{
    if (!isPrivate) {
        if (mode == 4)
            m_insert = on;
        else if (mode == 20)
            m_newLine = on;
        return;
    }
    switch (mode) {
    case 1:
        m_applicationCursor = on;
        break;
    case 6:
        m_origin = on;
        moveTo(0, 0);
        break;
    case 7:
        m_autoWrap = on;
        break;
    case 25:
        m_cursorVisible = on;
        break;
    case 47:
    case 1047:
        showAlternate(on);
        break;
    case 1048:
        on ? saveCursor() : restoreCursor();
        break;
    case 1049:
        if (on == m_alternate)
            break;
        if (on) {
            saveCursor();
            showAlternate(true);
            eraseLines(0, m_rows);
        } else {
            showAlternate(false);
            restoreCursor();
        }
        break;
    case 1000:
        m_mouse = on ? Mouse::Clicks : Mouse::None;
        break;
    case 1002:
        m_mouse = on ? Mouse::Drags : Mouse::None;
        break;
    case 1003:
        m_mouse = on ? Mouse::Moves : Mouse::None;
        break;
    case 1004:
        m_reportsFocus = on;
        break;
    case 1006:
        m_sgrMouse = on;
        break;
    case 2004:
        m_bracketedPaste = on;
        break;
    default:
        break;
    }
}

int TerminalScreen::parameter(int index, int fallback) const
{
    if (index >= int(m_parameters.size()) || m_parameters[size_t(index)].empty())
        return fallback;
    const int value = m_parameters[size_t(index)][0];
    return value ? value : fallback;
}

void TerminalScreen::setStyle()
{
    // Takes the rest of 38 and 48: 5;index or 2;r;g;b, or the same with colons and a color space.
    const auto color = [this](size_t &i) -> quint32 {
        std::vector<int> v(m_parameters[i].begin() + 1, m_parameters[i].end());
        if (v.empty()) {
            for (size_t k = i + 1; k < m_parameters.size() && v.size() < 4; ++k)
                v.push_back(m_parameters[k].empty() ? 0 : m_parameters[k][0]);
            v.resize(!v.empty() && v[0] == 5 ? qMin<size_t>(v.size(), 2) : v.size());
            i += v.size();
        } else if (v[0] == 2 && v.size() >= 5) {
            v.erase(v.begin() + 1);
        }
        if (v.size() >= 2 && v[0] == 5)
            return kPalette + quint32(v[1] & 255);
        if (v.size() >= 4 && v[0] == 2)
            return kRgb + quint32(v[1] & 255) * 0x10000 + quint32(v[2] & 255) * 0x100 + quint32(v[3] & 255);
        return 0;
    };
    const auto flag = [this](int flags, bool on) { m_style.flags = quint16(on ? m_style.flags | flags : m_style.flags & ~flags); };
    if (m_parameters.empty())
        m_style = {};
    for (size_t i = 0; i < m_parameters.size(); ++i) {
        const std::vector<int> &group = m_parameters[i];
        const int code = group.empty() ? 0 : group[0];
        if (code == 0)
            m_style = {};
        else if (code == 1)
            flag(Bold, true);
        else if (code == 2)
            flag(Faint, true);
        else if (code == 3)
            flag(Italic, true);
        else if (code == 4)
            flag(Underline, group.size() < 2 || group[1] != 0);
        else if (code == 7)
            flag(Inverse, true);
        else if (code == 8)
            flag(Invisible, true);
        else if (code == 9)
            flag(StrikeOut, true);
        else if (code == 21)
            flag(Underline, true);
        else if (code == 22)
            flag(Bold | Faint, false);
        else if (code == 23)
            flag(Italic, false);
        else if (code == 24)
            flag(Underline, false);
        else if (code == 27)
            flag(Inverse, false);
        else if (code == 28)
            flag(Invisible, false);
        else if (code == 29)
            flag(StrikeOut, false);
        else if (code >= 30 && code <= 37)
            m_style.foreground = kPalette + quint32(code - 30);
        else if (code == 38)
            m_style.foreground = color(i);
        else if (code == 39)
            m_style.foreground = 0;
        else if (code >= 40 && code <= 47)
            m_style.background = kPalette + quint32(code - 40);
        else if (code == 48)
            m_style.background = color(i);
        else if (code == 49)
            m_style.background = 0;
        else if (code == 58)
            color(i); // the color of the underline
        else if (code >= 90 && code <= 97)
            m_style.foreground = kPalette + quint32(code - 90 + 8);
        else if (code >= 100 && code <= 107)
            m_style.background = kPalette + quint32(code - 100 + 8);
    }
}

// ---- Control sequences ----

void TerminalScreen::write(const QString &text)
{
    for (const char32_t c : text.toUcs4())
        process(c);
}

void TerminalScreen::process(char32_t c)
{
    // Inside a string only its end counts.
    if (m_state == State::Osc || m_state == State::String) {
        const bool isOsc = m_state == State::Osc;
        if (c == 0x1B) {
            m_state = isOsc ? State::OscEscape : State::StringEscape;
        } else if (c == 0x07 || c == 0x18 || c == 0x1A) {
            m_state = State::Text;
            if (isOsc && c == 0x07)
                osc();
        } else if (isOsc && m_string.size() < kMaxString) {
            m_string += QString::fromUcs4(&c, 1);
        }
        return;
    }
    if (m_state == State::OscEscape || m_state == State::StringEscape) {
        const bool isOsc = m_state == State::OscEscape;
        m_state = State::Text;
        if (c == U'\\') {
            if (isOsc)
                osc();
            return;
        }
        m_state = State::Escape; // the string was cut off by the next sequence
        m_intermediate = 0;
    }
    if (c < 0x20) {
        control(c);
        return;
    }
    if (c == 0x7F)
        return;
    switch (m_state) {
    case State::Text:
        if (c < 0x80 || c >= 0xA0)
            put(c);
        break;
    case State::Escape:
        escape(c);
        break;
    case State::Intermediate:
        if (c >= 0x30) {
            m_state = State::Text;
            if (m_intermediate == U'(' || m_intermediate == U')') {
                m_drawing[m_intermediate == U')'] = c == U'0';
            } else if (m_intermediate == U'#' && c == U'8') { // a test picture
                for (int y = 0; y < m_rows; ++y)
                    for (int x = 0; x < m_columns; ++x)
                        cell(x, y) = {U'E', 0, {}};
            }
        }
        break;
    case State::Csi:
        if (c >= U'0' && c <= U'9') {
            if (m_parameters.empty())
                m_parameters.emplace_back();
            if (m_parameters.back().empty())
                m_parameters.back().push_back(0);
            int &value = m_parameters.back().back();
            value = qMin(value * 10 + int(c - U'0'), kMaxNumber);
        } else if (c == U':' || c == U';') {
            if (m_parameters.empty())
                m_parameters.emplace_back();
            if (c == U';' && m_parameters.size() < kMaxParameters) {
                m_parameters.emplace_back();
            } else if (c == U':' && m_parameters.back().size() < kMaxParameters) {
                if (m_parameters.back().empty())
                    m_parameters.back().push_back(0);
                m_parameters.back().push_back(0);
            }
        } else if (c >= 0x3C && c <= 0x3F) {
            m_prefix = c;
        } else if (c < 0x30) {
            m_intermediate = c;
        } else {
            m_state = State::Text;
            if (c < 0x7F)
                csi(c);
        }
        break;
    default:
        break;
    }
}

void TerminalScreen::control(char32_t c)
{
    switch (c) {
    case 0x08:
        m_screen.x = qMax(0, m_screen.x - 1);
        m_pendingWrap = false;
        break;
    case 0x09:
        do
            ++m_screen.x;
        while (m_screen.x < m_columns - 1 && !m_tabs[size_t(m_screen.x)]);
        m_screen.x = qMin(m_screen.x, m_columns - 1);
        break;
    case 0x0A:
    case 0x0B:
    case 0x0C:
        lineFeed();
        if (m_newLine)
            m_screen.x = 0;
        break;
    case 0x0D:
        m_screen.x = 0;
        m_pendingWrap = false;
        break;
    case 0x0E:
        m_charset = 1;
        break;
    case 0x0F:
        m_charset = 0;
        break;
    case 0x18:
    case 0x1A:
        m_state = State::Text;
        break;
    case 0x1B:
        m_state = State::Escape;
        m_intermediate = 0;
        break;
    default:
        break;
    }
}

void TerminalScreen::escape(char32_t c)
{
    m_state = State::Text;
    switch (c) {
    case U'[':
        m_state = State::Csi;
        m_parameters.clear();
        m_prefix = 0;
        break;
    case U']':
        m_state = State::Osc;
        m_string.clear();
        break;
    case U'P':
    case U'X':
    case U'^':
    case U'_':
        m_state = State::String;
        break;
    case U'7':
        saveCursor();
        break;
    case U'8':
        restoreCursor();
        break;
    case U'D':
        lineFeed();
        break;
    case U'E':
        m_screen.x = 0;
        lineFeed();
        break;
    case U'H':
        m_tabs[size_t(m_screen.x)] = true;
        break;
    case U'M':
        m_pendingWrap = false;
        if (m_screen.y == m_top)
            scrollDown(m_top, m_bottom, 1);
        else
            m_screen.y = qMax(0, m_screen.y - 1);
        break;
    case U'c':
        reset(true);
        break;
    default:
        if (c < 0x30) {
            m_intermediate = c;
            m_state = State::Intermediate;
        }
        break;
    }
}

void TerminalScreen::csi(char32_t c)
{
    if (m_prefix == U'?') {
        if (c == U'h' || c == U'l')
            for (int i = 0; i < int(m_parameters.size()); ++i)
                setMode(parameter(i, 0), c == U'h', true);
        return;
    }
    if (m_prefix) {
        if (m_prefix == U'>' && c == U'c')
            m_replies += "\x1b[>1;10;0c";
        return;
    }
    if (m_intermediate) {
        if (m_intermediate == U'!' && c == U'p')
            reset(false);
        return;
    }
    const int n = parameter(0, 1);
    int &x = m_screen.x, &y = m_screen.y;
    // Moving up and down stops at the lines that scroll, if the cursor is between them.
    const auto up = [&](int count) { y = qMax(y >= m_top ? m_top : 0, y - count); };
    const auto down = [&](int count) { y = qMin(y <= m_bottom ? m_bottom : m_rows - 1, y + count); };
    const int line = m_origin ? y - m_top : y;
    switch (c) {
    case U'A':
        up(n);
        m_pendingWrap = false;
        break;
    case U'B':
    case U'e':
        down(n);
        m_pendingWrap = false;
        break;
    case U'C':
    case U'a':
        moveTo(x + n, line);
        break;
    case U'D':
        moveTo(x - n, line);
        break;
    case U'E':
        down(n);
        x = 0;
        m_pendingWrap = false;
        break;
    case U'F':
        up(n);
        x = 0;
        m_pendingWrap = false;
        break;
    case U'G':
    case U'`':
        moveTo(n - 1, line);
        break;
    case U'd':
        moveTo(x, n - 1);
        break;
    case U'H':
    case U'f':
        moveTo(parameter(1, 1) - 1, n - 1);
        break;
    case U'I':
        for (int i = 0; i < qMin(n, m_columns); ++i)
            control(0x09);
        break;
    case U'Z':
        for (int i = 0; i < qMin(n, m_columns); ++i)
            while (x > 0 && !m_tabs[size_t(--x)]) { }
        m_pendingWrap = false;
        break;
    case U'J':
        switch (parameter(0, 0)) {
        case 0:
            erase(y, x, m_columns);
            eraseLines(y + 1, m_rows);
            break;
        case 1:
            eraseLines(0, y);
            erase(y, 0, x + 1);
            break;
        case 2:
            eraseLines(0, m_rows);
            break;
        case 3:
            m_lost += historySize();
            m_history.clear();
            break;
        default:
            break;
        }
        m_pendingWrap = false;
        break;
    case U'K':
        switch (parameter(0, 0)) {
        case 0:
            erase(y, x, m_columns);
            break;
        case 1:
            erase(y, 0, x + 1);
            break;
        case 2:
            erase(y, 0, m_columns);
            break;
        default:
            break;
        }
        m_pendingWrap = false;
        break;
    case U'L':
        if (y >= m_top && y <= m_bottom)
            scrollDown(y, m_bottom, n);
        break;
    case U'M':
        if (y >= m_top && y <= m_bottom) {
            // Deleted lines are not history, even from the top.
            const bool alternate = std::exchange(m_alternate, true);
            scrollUp(y, m_bottom, n);
            m_alternate = alternate;
        }
        break;
    case U'S':
        scrollUp(m_top, m_bottom, n);
        break;
    case U'T':
        scrollDown(m_top, m_bottom, n);
        break;
    case U'@':
        insertCells(n);
        break;
    case U'P':
        deleteCells(n);
        break;
    case U'X':
        erase(y, x, qMin(x + n, m_columns));
        m_pendingWrap = false;
        break;
    case U'b':
        if (m_last)
            for (int i = 0; i < qMin(n, m_columns * m_rows); ++i)
                put(m_last);
        break;
    case U'c':
        if (!parameter(0, 0))
            m_replies += "\x1b[?62;22c"; // a VT220 with colors
        break;
    case U'g':
        if (parameter(0, 0) == 3)
            m_tabs.assign(m_tabs.size(), false);
        else
            m_tabs[size_t(x)] = false;
        break;
    case U'h':
    case U'l':
        for (int i = 0; i < int(m_parameters.size()); ++i)
            setMode(parameter(i, 0), c == U'h', false);
        break;
    case U'm':
        setStyle();
        break;
    case U'n':
        if (n == 5)
            m_replies += "\x1b[0n";
        else if (n == 6)
            m_replies += "\x1b[" + QByteArray::number(line + 1) + ';' + QByteArray::number(x + 1) + 'R';
        break;
    case U'r': {
        const int top = n - 1, bottom = qMin(parameter(1, m_rows), m_rows) - 1;
        if (top < bottom) {
            m_top = top;
            m_bottom = bottom;
            moveTo(0, 0);
        }
        break;
    }
    case U's':
        saveCursor();
        break;
    case U'u':
        restoreCursor();
        break;
    default:
        break;
    }
}

void TerminalScreen::osc()
{
    // Not supported on purpose: changing the clipboard, as anything that is printed could do that.
    const qsizetype split = m_string.indexOf(u';');
    const QString command = m_string.left(split), value = split < 0 ? QString() : m_string.mid(split + 1);
    if (command == u"0" || command == u"2") {
        m_title.clear();
        for (const QChar c : value.left(200))
            if (c.isPrint())
                m_title += c;
    } else if ((command == u"10" || command == u"11") && value == u"?") {
        const QByteArray name = (command == u"10" ? m_foreground : m_background).name().toLatin1();
        const auto part = [&](int i) { return name.mid(i, 2) + name.mid(i, 2); };
        m_replies += "\x1b]" + command.toLatin1() + ";rgb:" + part(1) + '/' + part(3) + '/' + part(5) + "\x1b\\";
    }
}
