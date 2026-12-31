#include "terminalview.h"

#include "pseudoterminal.h"
#include "shortcuts.h"

#include <QApplication>
#include <QClipboard>
#include <QContextMenuEvent>
#include <QDateTime>
#include <QFontMetricsF>
#include <QInputMethodEvent>
#include <QMenu>
#include <QPainter>
#include <QScrollBar>
#include <QStyleHints>

#include <cmath>

namespace {

constexpr int kMargin = 4;

// Readable on a light and on a dark background.
constexpr QRgb kLight[16] = {0xff2e3436, 0xffc01c28, 0xff1f7a45, 0xff8f6200, 0xff1a5fb4, 0xff8b3a94, 0xff12748a, 0xff77767b,
                             0xff5e5c64, 0xffd12a35, 0xff26864f, 0xff9c6e03, 0xff2a72cc, 0xffa347ba, 0xff1a8299, 0xff9a9996};
constexpr QRgb kDark[16] = {0xff3d3846, 0xfff66151, 0xff57c785, 0xffe5a50a, 0xff62a0ea, 0xffc678dd, 0xff4fc1d5, 0xffc0bfbc,
                            0xff8a8890, 0xffff8a7d, 0xff8ff0a4, 0xfff8e45c, 0xff99c1f1, 0xffdc8add, 0xff93ddeb, 0xfff6f5f4};

#ifdef Q_OS_MACOS
constexpr Qt::KeyboardModifier kControl = Qt::MetaModifier; // Qt calls the Command key Ctrl there
#else
constexpr Qt::KeyboardModifier kControl = Qt::ControlModifier;
#endif

bool isCopy(const QKeyEvent *event)
{
    return Shortcuts::matches(event, QStringLiteral("terminal.copy"));
}

bool isPaste(const QKeyEvent *event)
{
#ifdef Q_OS_WIN
    if (event->key() == Qt::Key_V && event->modifiers() == Qt::ControlModifier)
        return true;
#endif
#ifndef Q_OS_MACOS
    if (event->key() == Qt::Key_Insert && event->modifiers() == Qt::ShiftModifier)
        return true;
#endif
    return Shortcuts::matches(event, QStringLiteral("terminal.paste"));
}

bool before(QPoint a, QPoint b)
{
    return a.y() != b.y() ? a.y() < b.y() : a.x() < b.x();
}

} // namespace

TerminalView::TerminalView(QWidget *parent)
    : QAbstractScrollArea(parent), m_pty(new Pty(this)), m_decoder(QStringDecoder::Utf8)
{
    setFrameShape(QFrame::NoFrame);
    setFocusPolicy(Qt::StrongFocus);
    setAttribute(Qt::WA_InputMethodEnabled);
    setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOn); // or the program would be told a new size when it appears
    setAccessibleName(tr("Terminal"));
    viewport()->setCursor(Qt::IBeamCursor);
    viewport()->setBackgroundRole(QPalette::Base);
    m_settled.setSingleShot(true);
    m_settled.setInterval(700);
    connect(&m_settled, &QTimer::timeout, this, [this] {
        if (!m_screen.alternate()) // an editor or the like, which redraws all the time
            emit settled();
    });
    m_scroll.setInterval(50);
    connect(&m_scroll, &QTimer::timeout, this, [this] {
        const int step = m_mouse.y() < 0 ? -1 : m_mouse.y() > viewport()->height() ? 1 : 0;
        if (step) {
            verticalScrollBar()->setValue(verticalScrollBar()->value() + step);
            select(m_anchor, positionAt(m_mouse, true));
        }
    });
    connect(m_pty, &Pty::received, this, &TerminalView::received);
    connect(m_pty, &Pty::finished, this, [this](int code) {
        // Shells return the result of their last command, so a code alone means little.
        const bool failed = code == -1 || (code && QDateTime::currentMSecsSinceEpoch() - m_started < 2000);
        m_ended = true;
        if (failed)
            m_screen.write(QStringLiteral("\r\n")
                           + (code == -1 ? tr("The program could not be started.") : tr("The program ended with exit code %1.").arg(code)));
        updateScrollBar(true);
        viewport()->update();
        emit finished(failed);
    });
    setTerminalFont(font());
    updateColors();
}

TerminalView::~TerminalView()
{
    m_pty->disconnect(this);
}

void TerminalView::start(const QString &program, const QStringList &arguments, const QString &folder,
                         const QProcessEnvironment &environment)
{
    m_started = QDateTime::currentMSecsSinceEpoch();
    const QString error = m_pty->start(program, arguments, folder, environment, m_screen.size());
    if (error.isEmpty())
        return;
    m_ended = true;
    m_screen.write(error);
    viewport()->update();
    emit finished(true);
}

void TerminalView::send(const QByteArray &data)
{
    if (!data.isEmpty() && !m_ended)
        m_pty->write(data);
}

void TerminalView::received(const QByteArray &data)
{
    QScrollBar *bar = verticalScrollBar();
    const bool follow = bar->value() == bar->maximum();
    const bool alternate = m_screen.alternate();
    const qint64 lost = m_screen.lostLines();
    const QString title = m_screen.title();
    m_screen.write(m_decoder(data));
    send(m_screen.takeReplies());
    if (!follow) // stay at the same lines
        bar->setValue(bar->value() - int(m_screen.lostLines() - lost));
    updateScrollBar(follow);
    viewport()->update();
    if (m_screen.title() != title)
        emit titleChanged();
    if (data.contains('\n') || (alternate && !m_screen.alternate()))
        m_settled.start();
}

// ---- Layout ----

void TerminalView::setTerminalFont(const QFont &font)
{
    m_font = font;
    m_font.setStyleStrategy(QFont::PreferNoShaping); // letters that join would leave their columns
    m_font.setKerning(false);
    const QFontMetricsF metrics(m_font);
    m_cellWidth = qMax(1.0, metrics.horizontalAdvance(QString(20, u'M')) / 20);
    m_cellHeight = qMax(1, int(std::ceil(metrics.height())));
    m_ascent = int(std::ceil(metrics.ascent()));
    updateSize();
    viewport()->update();
}

void TerminalView::updateSize()
{
    const QSize size(qMax(2, int((viewport()->width() - 2 * kMargin) / m_cellWidth)),
                     qMax(1, (viewport()->height() - 2 * kMargin) / m_cellHeight));
    if (size == m_screen.size())
        return;
    const bool follow = verticalScrollBar()->value() == verticalScrollBar()->maximum();
#ifdef Q_OS_WIN
    m_screen.resize(size, true); // the console repaints its lines and does not know of ours
#else
    m_screen.resize(size);
#endif
    m_pty->resize(m_screen.size());
    select({}, {}); // the lines may have moved
    updateScrollBar(follow);
}

void TerminalView::updateScrollBar(bool follow)
{
    QScrollBar *bar = verticalScrollBar();
    bar->setPageStep(m_screen.size().height());
    bar->setRange(0, m_screen.historySize());
    if (follow)
        bar->setValue(bar->maximum());
}

void TerminalView::resizeEvent(QResizeEvent *)
{
    updateSize();
}

void TerminalView::scrollContentsBy(int, int)
{
    viewport()->update();
}

void TerminalView::changeEvent(QEvent *event)
{
    QAbstractScrollArea::changeEvent(event);
    if (event->type() == QEvent::PaletteChange)
        updateColors();
}

// ---- Painting ----

void TerminalView::updateColors()
{
    const QColor background = palette().color(QPalette::Base);
    const QRgb *colors = background.lightnessF() < 0.5 ? kDark : kLight;
    for (int i = 0; i < 16; ++i)
        m_colors[i] = QColor::fromRgb(colors[i]);
    m_screen.setColors(palette().color(QPalette::Text), background);
    viewport()->update();
}

QColor TerminalView::color(quint32 value, bool foreground) const
{
    if (!value)
        return palette().color(foreground ? QPalette::Text : QPalette::Base);
    if (value >= TerminalScreen::kRgb)
        return QColor::fromRgb(value - TerminalScreen::kRgb);
    const int index = int(value - TerminalScreen::kPalette);
    if (index < 16)
        return m_colors[index];
    if (index >= 232) {
        const int gray = 8 + (index - 232) * 10;
        return QColor(gray, gray, gray);
    }
    const auto part = [](int level) { return level ? 55 + level * 40 : 0; };
    return QColor(part((index - 16) / 36), part((index - 16) / 6 % 6), part((index - 16) % 6));
}

QRectF TerminalView::cursorRect() const
{
    const QPoint cursor = m_screen.cursor();
    return {kMargin + cursor.x() * m_cellWidth, qreal(kMargin + (cursor.y() - verticalScrollBar()->value()) * m_cellHeight),
            m_cellWidth, qreal(m_cellHeight)};
}

void TerminalView::paintEvent(QPaintEvent *)
{
    QPainter painter(viewport());
    const int top = verticalScrollBar()->value(), columns = m_screen.size().width();
    const QPoint cursor = m_screen.cursor();
    const bool showCursor = m_screen.cursorVisible() && !m_ended && m_preedit.isEmpty();
    const auto left = [this](int x) { return kMargin + x * m_cellWidth; };

    struct Look
    {
        QColor foreground, background;
        quint16 flags = 0;
        bool operator==(const Look &) const = default;
    };
    const auto lookOf = [&](const TerminalScreen::Cell &cell, QPoint at) {
        Look look{color(cell.style.foreground, true), color(cell.style.background, false), cell.style.flags};
        if (look.flags & TerminalScreen::Inverse)
            std::swap(look.foreground, look.background);
        if (look.flags & TerminalScreen::Faint)
            look.foreground = QColor::fromRgbF(float(look.foreground.redF() * 0.6 + look.background.redF() * 0.4),
                                               float(look.foreground.greenF() * 0.6 + look.background.greenF() * 0.4),
                                               float(look.foreground.blueF() * 0.6 + look.background.blueF() * 0.4));
        const QPoint absolute(at.x(), at.y() + int(m_screen.lostLines()));
        if (!before(absolute, m_selectionStart) && before(absolute, m_selectionEnd)) {
            look.foreground = palette().color(QPalette::HighlightedText);
            look.background = palette().color(QPalette::Highlight);
        }
        if (showCursor && hasFocus() && at == cursor)
            std::swap(look.foreground, look.background);
        return look;
    };

    const QColor plain = palette().color(QPalette::Base);
    painter.setFont(m_font);
    quint16 fontFlags = 0;
    for (int row = 0; row < m_screen.size().height() && top + row < m_screen.lineCount(); ++row) {
        const TerminalScreen::Line &line = m_screen.line(top + row);
        const int y = kMargin + row * m_cellHeight;
        const auto cellAt = [&](int x) { return x < int(line.cells.size()) ? line.cells[size_t(x)] : TerminalScreen::Cell(); };
        for (int x = 0; x < columns;) {
            // Plain letters with the same look are drawn together, everything else on its own
            // because other fonts may have to help out, with other widths.
            const TerminalScreen::Cell first = cellAt(x);
            const Look look = lookOf(first, {x, top + row});
            const auto simple = [](const TerminalScreen::Cell &cell) { return cell.ch < 0x250 && !cell.mark; };
            QString text = first.ch ? QString::fromUcs4(&first.ch, 1) : QStringLiteral(" ");
            if (first.mark)
                text += QString::fromUcs4(&first.mark, 1);
            bool blank = !first.ch || first.ch == U' ';
            int end = x + 1;
            if (simple(first)) {
                for (; end < columns; ++end) {
                    const TerminalScreen::Cell next = cellAt(end);
                    if (!simple(next) || lookOf(next, {end, top + row}) != look)
                        break;
                    blank = blank && (!next.ch || next.ch == U' ');
                    text += next.ch ? QChar(char16_t(next.ch)) : QChar(u' ');
                }
            } else if (end < columns && cellAt(end).ch == TerminalScreen::kRest) {
                ++end;
            }
            const int from = qRound(left(x)), to = qRound(left(end));
            if (look.background != plain)
                painter.fillRect(from, y, to - from, m_cellHeight, look.background);
            if (first.ch != TerminalScreen::kRest && !(look.flags & TerminalScreen::Invisible)) {
                const quint16 lines = look.flags & (TerminalScreen::Underline | TerminalScreen::StrikeOut);
                if (!blank || lines) {
                    if (look.flags != fontFlags) {
                        QFont font = m_font;
                        font.setBold(look.flags & TerminalScreen::Bold);
                        font.setItalic(look.flags & TerminalScreen::Italic);
                        font.setUnderline(look.flags & TerminalScreen::Underline);
                        font.setStrikeOut(look.flags & TerminalScreen::StrikeOut);
                        painter.setFont(font);
                        fontFlags = look.flags;
                    }
                    painter.setPen(look.foreground);
                    painter.drawText(QPointF(left(x), y + m_ascent), text);
                }
            }
            x = end;
        }
    }
    if (showCursor && !hasFocus()) {
        painter.setPen(palette().color(QPalette::Text));
        painter.drawRect(cursorRect().adjusted(0, 0, -1, -1));
    }
    if (!m_preedit.isEmpty()) {
        QFont font = m_font;
        font.setUnderline(true);
        painter.setFont(font);
        QRectF rect = cursorRect();
        rect.setWidth(QFontMetricsF(font).horizontalAdvance(m_preedit));
        painter.fillRect(rect, plain);
        painter.setPen(palette().color(QPalette::Text));
        painter.drawText(QPointF(rect.x(), rect.y() + m_ascent), m_preedit);
    }
}

// ---- Keyboard ----

bool TerminalView::isWindowShortcut(const QKeyEvent *event)
{
    if (isCopy(event) || isPaste(event))
        return false;
    const Qt::KeyboardModifiers modifiers = event->modifiers() & ~Qt::KeypadModifier;
#ifdef Q_OS_MACOS
    if (modifiers & Qt::ControlModifier)
        return true;
#endif
    // Everything with Ctrl alone is for the program, except for the keys to get out of here.
    const bool control = modifiers.testFlag(kControl);
    return (control && modifiers.testFlag(Qt::ShiftModifier)) || Shortcuts::matches(event, QStringLiteral("view.terminal"))
        || Shortcuts::matches(event, QStringLiteral("view.panel"));
}

QByteArray TerminalView::encode(const QKeyEvent *event, bool applicationCursor)
{
    const Qt::KeyboardModifiers modifiers = event->modifiers();
    const bool shift = modifiers & Qt::ShiftModifier, control = modifiers & kControl;
    const bool alt = modifiers & Qt::AltModifier;
    const QByteArray mods = QByteArray::number(1 + shift + 2 * alt + 4 * control);
    const auto letter = [&](char c, bool application) {
        if (mods != "1")
            return "\x1b[1;" + mods + c;
        return (application ? QByteArray("\x1bO") : QByteArray("\x1b[")) + c;
    };
    const auto number = [&](int n) { return "\x1b[" + QByteArray::number(n) + (mods == "1" ? QByteArray() : ';' + mods) + '~'; };
    const QByteArray escape = alt ? "\x1b" : "";
    const int key = event->key();
    switch (key) {
    case Qt::Key_Up:
        return letter('A', applicationCursor);
    case Qt::Key_Down:
        return letter('B', applicationCursor);
    case Qt::Key_Right:
        return letter('C', applicationCursor);
    case Qt::Key_Left:
        return letter('D', applicationCursor);
    case Qt::Key_Home:
        return letter('H', applicationCursor);
    case Qt::Key_End:
        return letter('F', applicationCursor);
    case Qt::Key_Insert:
        return number(2);
    case Qt::Key_Delete:
        return number(3);
    case Qt::Key_PageUp:
        return number(5);
    case Qt::Key_PageDown:
        return number(6);
    case Qt::Key_Backspace:
        return escape + (control ? '\x08' : '\x7f');
    case Qt::Key_Tab:
        return escape + '\t';
    case Qt::Key_Backtab:
        return "\x1b[Z";
    case Qt::Key_Return:
    case Qt::Key_Enter:
        return escape + '\r';
    case Qt::Key_Escape:
        return escape + '\x1b';
    default:
        break;
    }
    if (key >= Qt::Key_F1 && key <= Qt::Key_F4)
        return letter(char('P' + key - Qt::Key_F1), true);
    if (key >= Qt::Key_F5 && key <= Qt::Key_F12) {
        constexpr int codes[] = {15, 17, 18, 19, 20, 21, 23, 24};
        return number(codes[key - Qt::Key_F5]);
    }
    const QString text = event->text();
    // AltGr counts as Ctrl and Alt on Windows, and Option types characters on macOS.
    const bool prints = !text.isEmpty() && text.at(0).isPrint();
    if (control && !(alt && prints)) {
        if (key >= Qt::Key_A && key <= Qt::Key_Z)
            return escape + char(key - Qt::Key_A + 1);
        switch (key) {
        case Qt::Key_Space:
        case Qt::Key_At:
        case Qt::Key_2:
            return escape + '\0';
        case Qt::Key_BracketLeft:
            return escape + '\x1b';
        case Qt::Key_Backslash:
            return escape + '\x1c';
        case Qt::Key_BracketRight:
            return escape + '\x1d';
        case Qt::Key_AsciiCircum:
        case Qt::Key_6:
            return escape + '\x1e';
        case Qt::Key_Underscore:
        case Qt::Key_Minus:
        case Qt::Key_Slash:
            return escape + '\x1f';
        default:
            break;
        }
    }
#ifdef Q_OS_MACOS
    return text.toUtf8();
#else
    return !text.isEmpty() && alt && !control ? "\x1b" + text.toUtf8() : text.toUtf8();
#endif
}

bool TerminalView::event(QEvent *event)
{
    // Keys that are also shortcuts of the window arrive here first.
    if (event->type() == QEvent::ShortcutOverride && !isWindowShortcut(static_cast<QKeyEvent *>(event))) {
        event->accept();
        return true;
    }
    return QAbstractScrollArea::event(event);
}

void TerminalView::keyPressEvent(QKeyEvent *event)
{
    QScrollBar *bar = verticalScrollBar();
    if (isCopy(event)) {
        copy();
        return;
    }
    if (isPaste(event)) {
        paste(QApplication::clipboard()->text());
        return;
    }
#ifdef Q_OS_WIN
    if (event->key() == Qt::Key_C && event->modifiers() == Qt::ControlModifier && !selectedText().isEmpty()) {
        copy();
        select({}, {});
        return;
    }
#endif
    if (event->modifiers() == Qt::ShiftModifier && !m_screen.alternate()
        && (event->key() == Qt::Key_PageUp || event->key() == Qt::Key_PageDown)) {
        bar->triggerAction(event->key() == Qt::Key_PageUp ? QScrollBar::SliderPageStepSub : QScrollBar::SliderPageStepAdd);
        return;
    }
    if (isWindowShortcut(event)) {
        event->ignore();
        return;
    }
    const QByteArray data = encode(event, m_screen.applicationCursor());
    if (data.isEmpty())
        return;
    bar->setValue(bar->maximum());
    select({}, {});
    send(data);
}

bool TerminalView::focusNextPrevChild(bool)
{
    return false; // Tab completes in a shell
}

void TerminalView::inputMethodEvent(QInputMethodEvent *event)
{
    m_preedit = event->preeditString();
    if (!event->commitString().isEmpty())
        send(event->commitString().toUtf8());
    viewport()->update();
    event->accept();
}

QVariant TerminalView::inputMethodQuery(Qt::InputMethodQuery query) const
{
    if (query == Qt::ImEnabled)
        return !m_ended;
    if (query == Qt::ImCursorRectangle)
        return cursorRect().toRect().translated(viewport()->pos());
    if (query == Qt::ImFont)
        return m_font;
    return QAbstractScrollArea::inputMethodQuery(query);
}

void TerminalView::focusInEvent(QFocusEvent *event)
{
    QAbstractScrollArea::focusInEvent(event);
    if (m_screen.reportsFocus())
        send("\x1b[I");
    viewport()->update();
}

void TerminalView::focusOutEvent(QFocusEvent *event)
{
    QAbstractScrollArea::focusOutEvent(event);
    if (m_screen.reportsFocus())
        send("\x1b[O");
    viewport()->update();
}

// ---- Clipboard and selection ----

void TerminalView::paste(const QString &text)
{
    // Copied text may contain control characters, which could run commands or end the paste early.
    QString lines = text; // not a temporary in the loop, which would be gone before the first round
    lines.replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
    QString clean;
    for (const QChar c : std::as_const(lines))
        if (c == u'\n')
            clean += u'\r';
        else if (c == u'\t' || (c.unicode() >= 0x20 && !(c.unicode() >= 0x7F && c.unicode() < 0xA0)))
            clean += c;
    if (clean.isEmpty())
        return;
    verticalScrollBar()->setValue(verticalScrollBar()->maximum());
    send(m_screen.bracketedPaste() ? "\x1b[200~" + clean.toUtf8() + "\x1b[201~" : clean.toUtf8());
}

QString TerminalView::selectedText() const
{
    if (!before(m_selectionStart, m_selectionEnd))
        return {};
    const QPoint lost(0, int(m_screen.lostLines()));
    const QPoint from = m_selectionStart - lost, to = m_selectionEnd - lost;
    return to.y() < 0 ? QString() : m_screen.text(from, to);
}

void TerminalView::copy() const
{
    if (const QString text = selectedText(); !text.isEmpty())
        QApplication::clipboard()->setText(text);
}

void TerminalView::select(QPoint from, QPoint to)
{
    if (before(to, from))
        std::swap(from, to);
    m_selectionStart = from;
    m_selectionEnd = to;
    viewport()->update();
}

QPoint TerminalView::positionAt(QPointF point, bool nearest) const
{
    const QSize size = m_screen.size();
    const int row = qBound(0, int(std::floor((point.y() - kMargin) / m_cellHeight)), size.height() - 1);
    const int x = int(std::floor((point.x() - kMargin) / m_cellWidth + (nearest ? 0.5 : 0)));
    return {qBound(0, x, nearest ? size.width() : size.width() - 1),
            row + verticalScrollBar()->value() + int(m_screen.lostLines())};
}

void TerminalView::selectWord(QPoint at)
{
    const TerminalScreen::Line &line = m_screen.line(at.y() - int(m_screen.lostLines()));
    // Including what paths and addresses consist of.
    const auto inWord = [&line](int x) {
        if (x < 0 || x >= int(line.cells.size()))
            return false;
        const char32_t c = line.cells[size_t(x)].ch;
        return c == TerminalScreen::kRest || QChar::isLetterOrNumber(c)
            || (c && c < 0x80 && QStringView(u"_-./\\~:@%+#=&?").contains(QChar(char16_t(c))));
    };
    int from = at.x(), to = at.x() + 1;
    if (inWord(at.x())) {
        while (inWord(from - 1))
            --from;
        while (inWord(to))
            ++to;
    }
    select({from, at.y()}, {to, at.y()});
}

// ---- Mouse ----

bool TerminalView::reportMouse(int button, QPointF point, Qt::KeyboardModifiers modifiers, bool release)
{
    // Shift selects text even if the program uses the mouse.
    if (m_screen.mouse() == TerminalScreen::Mouse::None || modifiers & Qt::ShiftModifier || m_ended)
        return false;
    const QPoint at = positionAt(point, false) - QPoint(0, verticalScrollBar()->value() + int(m_screen.lostLines()));
    m_reported = at;
    const int code = button + (modifiers & Qt::AltModifier ? 8 : 0) + (modifiers & kControl ? 16 : 0);
    if (m_screen.sgrMouse()) {
        send("\x1b[<" + QByteArray::number(code) + ';' + QByteArray::number(at.x() + 1) + ';'
             + QByteArray::number(at.y() + 1) + (release ? 'm' : 'M'));
    } else if (at.x() < 223 && at.y() < 223) {
        const int old = release ? (code & ~3) + 3 : code;
        send(QByteArray("\x1b[M") + char(32 + old) + char(33 + at.x()) + char(33 + at.y()));
    }
    return true;
}

void TerminalView::mousePressEvent(QMouseEvent *event)
{
    const int button = event->button() == Qt::LeftButton ? 0 : event->button() == Qt::MiddleButton ? 1 : 2;
    if (button != 2 && reportMouse(button, event->position(), event->modifiers(), false)) {
        m_button = button;
        return;
    }
    if (event->button() == Qt::MiddleButton && QApplication::clipboard()->supportsSelection()) {
        paste(QApplication::clipboard()->text(QClipboard::Selection));
    } else if (event->button() == Qt::LeftButton) {
        m_anchor = positionAt(event->position(), true);
        m_mouse = event->position();
        m_selecting = true;
        m_scroll.start();
        select(m_anchor, m_anchor);
    }
}

void TerminalView::mouseMoveEvent(QMouseEvent *event)
{
    m_mouse = event->position();
    if (m_selecting) {
        select(m_anchor, positionAt(m_mouse, true));
    } else if (m_button >= 0 && m_screen.mouse() >= TerminalScreen::Mouse::Drags) {
        const QPoint at = positionAt(m_mouse, false) - QPoint(0, verticalScrollBar()->value() + int(m_screen.lostLines()));
        if (at != m_reported)
            reportMouse(m_button + 32, m_mouse, event->modifiers(), false);
    }
}

void TerminalView::mouseReleaseEvent(QMouseEvent *event)
{
    if (m_button >= 0) {
        reportMouse(m_button, event->position(), event->modifiers() & ~Qt::ShiftModifier, true);
        m_button = -1;
    } else if (m_selecting && event->button() == Qt::LeftButton) {
        m_selecting = false;
        m_scroll.stop();
        if (const QString text = selectedText(); !text.isEmpty() && QApplication::clipboard()->supportsSelection())
            QApplication::clipboard()->setText(text, QClipboard::Selection);
    }
}

void TerminalView::mouseDoubleClickEvent(QMouseEvent *event)
{
    if (event->button() == Qt::LeftButton
        && (m_screen.mouse() == TerminalScreen::Mouse::None || event->modifiers() & Qt::ShiftModifier))
        selectWord(positionAt(event->position(), false));
    else
        mousePressEvent(event);
}

void TerminalView::wheelEvent(QWheelEvent *event)
{
    m_wheel += event->angleDelta().y();
    const int steps = m_wheel / 40; // three lines for a usual step of 120
    m_wheel -= steps * 40;
    if (!steps)
        return;
    if (m_screen.mouse() != TerminalScreen::Mouse::None && !(event->modifiers() & Qt::ShiftModifier)) {
        for (int i = 0; i < (qAbs(steps) + 2) / 3; ++i)
            reportMouse(steps > 0 ? 64 : 65, event->position(), event->modifiers(), false);
    } else if (m_screen.alternate()) {
        // There is no history to scroll, but programs such as less understand arrow keys.
        QKeyEvent key(QEvent::KeyPress, steps > 0 ? Qt::Key_Up : Qt::Key_Down, Qt::NoModifier);
        send(encode(&key, m_screen.applicationCursor()).repeated(qAbs(steps)));
    } else {
        verticalScrollBar()->setValue(verticalScrollBar()->value() - steps);
    }
    event->accept();
}

void TerminalView::contextMenuEvent(QContextMenuEvent *event)
{
    QMenu menu(this);
    QAction *copyAction = menu.addAction(tr("Copy"), this, [this] { copy(); });
    copyAction->setEnabled(!selectedText().isEmpty());
    QAction *pasteAction = menu.addAction(tr("Paste"), this, [this] { paste(QApplication::clipboard()->text()); });
    pasteAction->setEnabled(!m_ended && !QApplication::clipboard()->text().isEmpty());
    copyAction->setShortcut(Shortcuts::keys(QStringLiteral("terminal.copy")));
    pasteAction->setShortcut(Shortcuts::keys(QStringLiteral("terminal.paste")));
    menu.addAction(tr("Select All"), this, [this] {
        const int lost = int(m_screen.lostLines());
        select({0, lost}, {m_screen.size().width(), lost + m_screen.lineCount() - 1});
    });
    menu.exec(event->globalPos());
}
