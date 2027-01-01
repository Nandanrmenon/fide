#include "flatstyle.h"

#include <QMenuBar>
#include <QPainter>
#include <QPainterPath>
#include <QStyleOption>
#include <QTabBar>
#include <QToolBar>

namespace {

constexpr qreal kRadius = 5;

QColor mix(const QColor &a, const QColor &b, qreal share)
{
    return QColor::fromRgbF(float(a.redF() + (b.redF() - a.redF()) * share),
                            float(a.greenF() + (b.greenF() - a.greenF()) * share),
                            float(a.blueF() + (b.blueF() - a.blueF()) * share));
}

QColor lineColor(const QPalette &p)
{
    return mix(p.color(QPalette::Window), p.color(QPalette::WindowText), 0.14);
}

QColor borderColor(const QPalette &p)
{
    return mix(p.color(QPalette::Window), p.color(QPalette::WindowText), 0.24);
}

QColor mutedText(const QPalette &p)
{
    return mix(p.color(QPalette::Window), p.color(QPalette::WindowText), 0.68);
}

// Lies over any background.
QColor shade(const QPalette &p, float alpha)
{
    QColor color = p.color(QPalette::WindowText);
    color.setAlphaF(alpha);
    return color;
}

class Painting
{
public:
    explicit Painting(QPainter *painter) : m_painter(painter)
    {
        painter->save();
        painter->setRenderHint(QPainter::Antialiasing);
    }
    ~Painting() { m_painter->restore(); }
    Q_DISABLE_COPY_MOVE(Painting)

private:
    QPainter *m_painter;
};

void box(QPainter *painter, const QRect &rect, const QBrush &fill, const QColor &border, qreal radius = kRadius)
{
    const Painting painting(painter);
    painter->setPen(border.isValid() ? QPen(border, 1) : QPen(Qt::NoPen));
    painter->setBrush(fill);
    const qreal inset = border.isValid() ? 0.5 : 0;
    painter->drawRoundedRect(QRectF(rect).adjusted(inset, inset, -inset, -inset), radius, radius);
}

void chevron(QPainter *painter, const QRect &rect, Qt::ArrowType type, const QColor &color)
{
    const Painting painting(painter);
    const qreal size = qMin(4.0, qMin(rect.width(), rect.height()) / 2.0);
    painter->translate(QRectF(rect).center());
    painter->rotate(type == Qt::DownArrow ? 0 : type == Qt::LeftArrow ? 90 : type == Qt::UpArrow ? 180 : 270);
    painter->setPen(QPen(color, 1.5, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    painter->setBrush(Qt::NoBrush);
    painter->drawPolyline(QPolygonF({{-size, -size / 2}, {0, size / 2}, {size, -size / 2}}));
}

void cross(QPainter *painter, const QRectF &rect, const QColor &color, qreal width)
{
    painter->setPen(QPen(color, width, Qt::SolidLine, Qt::RoundCap));
    painter->drawLine(rect.topLeft(), rect.bottomRight());
    painter->drawLine(rect.topRight(), rect.bottomLeft());
}

QColor buttonFill(const QStyleOption *option)
{
    const QPalette &p = option->palette;
    const QColor button = p.color(QPalette::Button);
    if (!(option->state & QStyle::State_Enabled))
        return mix(button, p.color(QPalette::Window), 0.6);
    if (option->state & (QStyle::State_Sunken | QStyle::State_On))
        return mix(button, p.color(QPalette::WindowText), 0.16);
    if (option->state & QStyle::State_MouseOver)
        return mix(button, p.color(QPalette::WindowText), 0.07);
    return button;
}

QColor fieldBorder(const QStyleOption *option)
{
    const bool focused = option->state & QStyle::State_HasFocus && option->state & QStyle::State_Enabled;
    return focused ? option->palette.color(QPalette::Highlight) : borderColor(option->palette);
}

bool isDefault(const QStyleOption *option)
{
    const auto *button = qstyleoption_cast<const QStyleOptionButton *>(option);
    return button && button->features & QStyleOptionButton::DefaultButton && button->state & QStyle::State_Enabled;
}

bool isVertical(QTabBar::Shape shape)
{
    return shape == QTabBar::RoundedWest || shape == QTabBar::RoundedEast || shape == QTabBar::TriangularWest
        || shape == QTabBar::TriangularEast;
}

template<typename Draw>
QIcon drawnIcon(Draw draw)
{
    QIcon icon;
    for (const int size : {16, 24, 32, 48, 64}) {
        QPixmap pixmap(size, size);
        pixmap.fill(Qt::transparent);
        QPainter painter(&pixmap);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.scale(size / 16.0, size / 16.0);
        draw(painter);
        painter.end();
        icon.addPixmap(pixmap);
    }
    return icon;
}

} // namespace

FlatStyle::FlatStyle() : QProxyStyle(QStringLiteral("Fusion")) {}

QPalette FlatStyle::colors(bool dark)
{
    const QColor window(dark ? 0xff28282c : 0xfff4f4f6);
    const QColor base(dark ? 0xff1e1e22 : 0xffffffff);
    const QColor text(dark ? 0xffe6e6e8 : 0xff242428);
    const QColor muted(dark ? 0xff8a8a90 : 0xff85858b);
    QPalette p(dark ? QColor(0xff3a3a40) : base, window);
    p.setColor(QPalette::Base, base);
    p.setColor(QPalette::AlternateBase, window);
    p.setColor(QPalette::ToolTipBase, dark ? QColor(0xff3a3a40) : base);
    for (const auto role : {QPalette::WindowText, QPalette::Text, QPalette::ButtonText, QPalette::ToolTipText}) {
        p.setColor(role, text);
        p.setColor(QPalette::Disabled, role, muted);
    }
    p.setColor(QPalette::PlaceholderText, muted);
    p.setColor(QPalette::Highlight, QColor(0xff2f74d0));
    p.setColor(QPalette::Accent, QColor(0xff2f74d0));
    p.setColor(QPalette::HighlightedText, Qt::white);
    p.setColor(QPalette::Link, QColor(dark ? 0xff78aeed : 0xff1a5fb4));
    return p;
}

void FlatStyle::polish(QWidget *widget)
{
    QProxyStyle::polish(widget);
    if (qobject_cast<QTabBar *>(widget) || qobject_cast<QMenuBar *>(widget))
        widget->setAttribute(Qt::WA_Hover);
}

void FlatStyle::drawPrimitive(PrimitiveElement element, const QStyleOption *option, QPainter *painter,
                              const QWidget *widget) const
{
    const QPalette &p = option->palette;
    const QRect &r = option->rect;
    const bool enabled = option->state & State_Enabled;
    const QColor accent = p.color(QPalette::Highlight);

    switch (element) {
    case PE_PanelButtonCommand:
        if (isDefault(option)) {
            const qreal change = option->state & State_Sunken ? 0.2 : option->state & State_MouseOver ? 0.1 : 0;
            box(painter, r, mix(accent, Qt::black, change), {});
        } else {
            box(painter, r, buttonFill(option), borderColor(p));
        }
        if (option->state & State_HasFocus && option->state & State_KeyboardFocusChange)
            box(painter, r.adjusted(2, 2, -2, -2), Qt::NoBrush, isDefault(option) ? QColor(Qt::white) : accent, 3);
        return;
    case PE_PanelButtonTool:
        if (enabled && option->state & (State_Sunken | State_On))
            box(painter, r, shade(p, 0.16f), {});
        else if (enabled && option->state & State_MouseOver)
            box(painter, r, shade(p, 0.09f), {});
        return;
    case PE_PanelLineEdit:
        if (const auto *frame = qstyleoption_cast<const QStyleOptionFrame *>(option); frame && frame->lineWidth > 0) {
            box(painter, r, p.brush(QPalette::Base), fieldBorder(option));
            return;
        }
        break;
    case PE_FrameLineEdit:
        box(painter, r, Qt::NoBrush, fieldBorder(option));
        return;
    case PE_Frame:
    case PE_PanelMenu:
    case PE_FrameMenu:
        painter->save();
        painter->setPen(element == PE_Frame ? lineColor(p) : borderColor(p));
        painter->setBrush(element == PE_PanelMenu ? p.brush(QPalette::Base) : QBrush(Qt::NoBrush));
        painter->drawRect(r.adjusted(0, 0, -1, -1));
        painter->restore();
        return;
    case PE_FrameGroupBox:
    case PE_FrameTabWidget:
        box(painter, r, Qt::NoBrush, lineColor(p));
        return;
    case PE_FrameTabBarBase:
        if (const auto *base = qstyleoption_cast<const QStyleOptionTabBarBase *>(option);
            base && (base->shape == QTabBar::RoundedNorth || base->shape == QTabBar::TriangularNorth)) {
            painter->fillRect(QRect(r.left(), r.bottom(), r.width(), 1), lineColor(p));
            return;
        }
        break;
    case PE_FrameStatusBarItem:
        return;
    case PE_IndicatorTabClose: {
        const Painting painting(painter);
        const QRectF area = QRectF(QPointF(), QSizeF(16, 16)).translated(QRectF(r).center() - QPointF(8, 8));
        const bool hover = enabled && option->state & State_MouseOver;
        if (hover) {
            painter->setPen(Qt::NoPen);
            painter->setBrush(shade(p, option->state & State_Sunken ? 0.25f : 0.14f));
            painter->drawRoundedRect(area, 4, 4);
        }
        cross(painter, area.adjusted(5, 5, -5, -5), hover ? p.color(QPalette::WindowText) : mutedText(p), 1.3);
        return;
    }
    case PE_IndicatorCheckBox:
    case PE_IndicatorItemViewItemCheck:
    case PE_IndicatorRadioButton: {
        const bool radio = element == PE_IndicatorRadioButton;
        const bool on = option->state & (State_On | State_NoChange);
        const int side = qMin(r.width(), r.height());
        const QRect area(r.x() + (r.width() - side) / 2, r.y() + (r.height() - side) / 2, side, side);
        const QColor fill = on ? enabled ? accent : p.color(QPalette::Disabled, QPalette::Text)
                               : p.color(QPalette::Base);
        const bool active = enabled && option->state & (State_MouseOver | State_HasFocus);
        box(painter, area, fill, on ? fill : active ? accent : borderColor(p), radio ? side / 2.0 : 3);
        if (!on)
            return;
        const Painting painting(painter);
        painter->translate(area.topLeft());
        painter->scale(side / 14.0, side / 14.0);
        if (radio) {
            painter->setPen(Qt::NoPen);
            painter->setBrush(Qt::white);
            painter->drawEllipse(QPointF(7, 7), 2.5, 2.5);
        } else {
            painter->setPen(QPen(Qt::white, 1.7, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
            painter->drawPolyline(option->state & State_NoChange ? QPolygonF(QList<QPointF>{{4, 7}, {10, 7}})
                                                                 : QPolygonF(QList<QPointF>{{3.7, 7.3}, {6, 9.6}, {10.4, 4.8}}));
        }
        return;
    }
    case PE_IndicatorBranch:
        if (option->state & State_Children)
            chevron(painter, r, option->state & State_Open ? Qt::DownArrow
                        : option->direction == Qt::RightToLeft ? Qt::LeftArrow : Qt::RightArrow, mutedText(p));
        return;
    case PE_IndicatorArrowDown:
    case PE_IndicatorArrowUp:
    case PE_IndicatorArrowLeft:
    case PE_IndicatorArrowRight:
        chevron(painter, r, element == PE_IndicatorArrowDown ? Qt::DownArrow
                    : element == PE_IndicatorArrowUp ? Qt::UpArrow
                    : element == PE_IndicatorArrowLeft ? Qt::LeftArrow : Qt::RightArrow,
                enabled ? mutedText(p) : p.color(QPalette::Disabled, QPalette::Text));
        return;
    case PE_PanelItemViewRow:
    case PE_PanelItemViewItem: {
        // A tint, so that colored names stay readable. CE_ItemViewItem keeps their color.
        const auto *item = qstyleoption_cast<const QStyleOptionViewItem *>(option);
        if (item && item->backgroundBrush.style() != Qt::NoBrush)
            painter->fillRect(r, item->backgroundBrush);
        const QColor base = p.color(QPalette::Base);
        if (option->state & State_Selected)
            painter->fillRect(r, mix(base, accent, option->state & State_Active ? 0.3 : 0.18));
        else if (element == PE_PanelItemViewItem && enabled && option->state & State_MouseOver)
            painter->fillRect(r, shade(p, 0.05f));
        return;
    }
    default:
        break;
    }
    QProxyStyle::drawPrimitive(element, option, painter, widget);
}

void FlatStyle::drawControl(ControlElement element, const QStyleOption *option, QPainter *painter,
                            const QWidget *widget) const
{
    const QPalette &p = option->palette;
    const QRect &r = option->rect;

    switch (element) {
    case CE_PushButtonLabel:
        if (isDefault(option)) {
            QStyleOptionButton copy(*qstyleoption_cast<const QStyleOptionButton *>(option));
            copy.palette.setColor(QPalette::ButtonText, p.color(QPalette::HighlightedText));
            QProxyStyle::drawControl(element, &copy, painter, widget);
            return;
        }
        break;
    case CE_ItemViewItem:
        if (const auto *item = qstyleoption_cast<const QStyleOptionViewItem *>(option)) {
            QStyleOptionViewItem copy(*item);
            copy.palette.setColor(QPalette::HighlightedText, p.color(QPalette::Text));
            QProxyStyle::drawControl(element, &copy, painter, widget);
            return;
        }
        break;
    case CE_TabBarTabShape:
        if (const auto *tab = qstyleoption_cast<const QStyleOptionTab *>(option); tab && !isVertical(tab->shape)) {
            const bool south = tab->shape == QTabBar::RoundedSouth || tab->shape == QTabBar::TriangularSouth;
            if (option->state & State_Selected)
                painter->fillRect(QRect(r.left(), south ? r.top() : r.bottom() - 1, r.width(), 2),
                                  p.color(QPalette::Highlight));
            else if (option->state & State_Enabled && option->state & State_MouseOver)
                painter->fillRect(r.adjusted(0, 0, 0, -1), shade(p, 0.06f));
            return;
        }
        break;
    case CE_TabBarTabLabel:
        if (const auto *tab = qstyleoption_cast<const QStyleOptionTab *>(option);
            tab && !(option->state & State_Selected) && option->state & State_Enabled) {
            QStyleOptionTab copy(*tab);
            copy.palette.setColor(QPalette::WindowText, mutedText(p));
            QProxyStyle::drawControl(element, &copy, painter, widget);
            return;
        }
        break;
    case CE_MenuItem:
        if (const auto *item = qstyleoption_cast<const QStyleOptionMenuItem *>(option)) {
            if (item->menuItemType == QStyleOptionMenuItem::Separator && item->text.isEmpty()) {
                painter->fillRect(QRect(r.left() + 6, r.center().y(), r.width() - 12, 1), lineColor(p));
                return;
            }
            if (option->state & State_Selected && option->state & State_Enabled) {
                box(painter, r.adjusted(1, 0, -1, 0), shade(p, 0.1f), {}, 4);
                QStyleOptionMenuItem copy(*item);
                copy.state &= ~State_Selected;
                QProxyStyle::drawControl(element, &copy, painter, widget);
                return;
            }
        }
        break;
    case CE_MenuBarItem:
        if (const auto *item = qstyleoption_cast<const QStyleOptionMenuItem *>(option)) {
            painter->fillRect(r, p.window());
            if (option->state & State_Selected && option->state & State_Enabled)
                box(painter, r.adjusted(1, 2, -1, -2), shade(p, option->state & State_Sunken ? 0.14f : 0.09f), {}, 4);
            int flags = Qt::AlignCenter | Qt::TextShowMnemonic | Qt::TextDontClip | Qt::TextSingleLine;
            if (!proxy()->styleHint(SH_UnderlineShortcut, option, widget, nullptr))
                flags |= Qt::TextHideMnemonic;
            proxy()->drawItemText(painter, r, flags, p, option->state & State_Enabled, item->text,
                                  QPalette::WindowText);
            return;
        }
        break;
    case CE_MenuBarEmptyArea:
        painter->fillRect(r, p.window());
        return;
    case CE_ToolBar:
        painter->fillRect(r, p.window());
        painter->fillRect(QRect(r.left(), r.bottom(), r.width(), 1), lineColor(p));
        return;
    case CE_Splitter:
        painter->fillRect(r, lineColor(p));
        return;
    case CE_SizeGrip:
        return;
    case CE_HeaderSection:
    case CE_HeaderEmptyArea:
        painter->fillRect(r, p.window());
        painter->fillRect(QRect(r.left(), r.bottom(), r.width(), 1), lineColor(p));
        return;
    default:
        break;
    }
    QProxyStyle::drawControl(element, option, painter, widget);
}

void FlatStyle::drawComplexControl(ComplexControl control, const QStyleOptionComplex *option, QPainter *painter,
                                   const QWidget *widget) const
{
    const QPalette &p = option->palette;
    const QRect &r = option->rect;
    const bool enabled = option->state & State_Enabled;
    const QColor arrow = enabled ? mutedText(p) : p.color(QPalette::Disabled, QPalette::Text);

    switch (control) {
    case CC_ScrollBar: {
        painter->fillRect(r, p.base());
        const QRect slider = proxy()->subControlRect(control, option, SC_ScrollBarSlider, widget);
        if (!enabled || !(option->subControls & SC_ScrollBarSlider) || slider.isEmpty())
            return;
        const bool active = option->activeSubControls & SC_ScrollBarSlider;
        const bool pressed = active && option->state & State_Sunken;
        const QRect handle = option->state & State_Horizontal ? slider.adjusted(2, 3, -2, -3)
                                                              : slider.adjusted(3, 2, -3, -2);
        box(painter, handle, shade(p, pressed ? 0.5f : active ? 0.38f : 0.22f), {},
            qMin(handle.width(), handle.height()) / 2.0);
        return;
    }
    case CC_ComboBox:
        if (const auto *combo = qstyleoption_cast<const QStyleOptionComboBox *>(option)) {
            if (combo->frame)
                box(painter, r, combo->editable ? p.color(QPalette::Base) : buttonFill(option), fieldBorder(option));
            chevron(painter, proxy()->subControlRect(control, option, SC_ComboBoxArrow, widget), Qt::DownArrow, arrow);
            return;
        }
        break;
    case CC_SpinBox:
        if (const auto *spin = qstyleoption_cast<const QStyleOptionSpinBox *>(option)) {
            if (spin->frame)
                box(painter, r, p.brush(QPalette::Base), fieldBorder(option));
            if (spin->buttonSymbols == QAbstractSpinBox::NoButtons)
                return;
            for (const bool up : {true, false}) {
                const SubControl part = up ? SC_SpinBoxUp : SC_SpinBoxDown;
                const bool possible = enabled
                    && spin->stepEnabled & (up ? QAbstractSpinBox::StepUpEnabled : QAbstractSpinBox::StepDownEnabled);
                const QRect area = proxy()->subControlRect(control, option, part, widget);
                if (possible && option->activeSubControls == part)
                    painter->fillRect(area, shade(p, option->state & State_Sunken ? 0.16f : 0.08f));
                chevron(painter, area.adjusted(0, 2, 0, -2), up ? Qt::UpArrow : Qt::DownArrow,
                        possible ? arrow : p.color(QPalette::Disabled, QPalette::Text));
            }
            return;
        }
        break;
    default:
        break;
    }
    QProxyStyle::drawComplexControl(control, option, painter, widget);
}

QRect FlatStyle::subControlRect(ComplexControl control, const QStyleOptionComplex *option, SubControl part,
                                const QWidget *widget) const
{
    const auto *bar = qstyleoption_cast<const QStyleOptionSlider *>(option);
    if (control != CC_ScrollBar || !bar)
        return QProxyStyle::subControlRect(control, option, part, widget);

    // There are no buttons at the ends, so the groove has the whole length.
    const bool horizontal = bar->orientation == Qt::Horizontal;
    const QRect &r = bar->rect;
    const int length = horizontal ? r.width() : r.height();
    const qint64 range = qint64(bar->maximum) - bar->minimum;
    int size = length;
    if (range > 0) {
        size = int(qint64(length) * bar->pageStep / (range + bar->pageStep));
        size = qMin(length, qMax(size, proxy()->pixelMetric(PM_ScrollBarSliderMin, bar, widget)));
    }
    const int start = sliderPositionFromValue(bar->minimum, bar->maximum, bar->sliderPosition, length - size,
                                              bar->upsideDown);
    const auto piece = [&](int from, int to) {
        const QRect rect = horizontal ? QRect(r.x() + from, r.y(), to - from, r.height())
                                      : QRect(r.x(), r.y() + from, r.width(), to - from);
        return visualRect(bar->direction, r, rect);
    };
    switch (part) {
    case SC_ScrollBarGroove: return r;
    case SC_ScrollBarSlider: return piece(start, start + size);
    case SC_ScrollBarSubPage: return piece(0, start);
    case SC_ScrollBarAddPage: return piece(start + size, length);
    default: return {};
    }
}

QRect FlatStyle::subElementRect(SubElement element, const QStyleOption *option, const QWidget *widget) const
{
    const QRect rect = QProxyStyle::subElementRect(element, option, widget);
    const auto *frame = qstyleoption_cast<const QStyleOptionFrame *>(option);
    if (element == SE_LineEditContents && frame && frame->lineWidth > 0)
        return rect.adjusted(4, 0, -4, 0);
    return rect;
}

QSize FlatStyle::sizeFromContents(ContentsType type, const QStyleOption *option, const QSize &size,
                                  const QWidget *widget) const
{
    QSize out = QProxyStyle::sizeFromContents(type, option, size, widget);
    switch (type) {
    case CT_PushButton:
    case CT_ComboBox:
    case CT_LineEdit: // spin boxes contain one, so they grow too
    case CT_ItemViewItem:
        out.rheight() += 4;
        break;
    case CT_MenuBarItem:
        out.rheight() += 4;
        break;
    case CT_ToolButton: // the icons are small, the place to click should not be
        if (widget && qobject_cast<const QToolBar *>(widget->parentWidget()))
            out = out.expandedTo({28, 28});
        break;
    case CT_MenuItem:
        if (const auto *item = qstyleoption_cast<const QStyleOptionMenuItem *>(option))
            out.rheight() += item->menuItemType == QStyleOptionMenuItem::Separator ? 2 : 4;
        break;
    default:
        break;
    }
    return out;
}

int FlatStyle::pixelMetric(PixelMetric metric, const QStyleOption *option, const QWidget *widget) const
{
    switch (metric) {
    case PM_ScrollBarExtent: return 12;
    case PM_ScrollBarSliderMin: return 32;
    case PM_SplitterWidth: return 1; // Qt makes the area for the mouse larger than that
    case PM_TabBarTabShiftVertical:
    case PM_TabBarTabShiftHorizontal:
    case PM_TabBarTabOverlap: return 0;
    case PM_TabBarTabHSpace: return 26;
    case PM_TabBarTabVSpace: return 14;
    case PM_TabCloseIndicatorWidth:
    case PM_TabCloseIndicatorHeight: return 16;
    case PM_IndicatorWidth:
    case PM_IndicatorHeight:
    case PM_ExclusiveIndicatorWidth:
    case PM_ExclusiveIndicatorHeight: return 16;
    case PM_MenuHMargin:
    case PM_MenuVMargin: return 3;
    default: return QProxyStyle::pixelMetric(metric, option, widget);
    }
}

int FlatStyle::styleHint(StyleHint hint, const QStyleOption *option, const QWidget *widget,
                         QStyleHintReturn *data) const
{
    switch (hint) {
    case SH_ItemView_ShowDecorationSelected: return 1; // the whole row
    case SH_DialogButtonBox_ButtonsHaveIcons: return 0;
    default: return QProxyStyle::styleHint(hint, option, widget, data);
    }
}

QIcon FlatStyle::standardIcon(StandardPixmap icon, const QStyleOption *option, const QWidget *widget) const
{
    // The gray is readable on light and dark backgrounds.
    const QColor gray(0x88, 0x8a, 0x8e);
    switch (icon) {
    case SP_DirIcon: {
        static const QIcon folder = drawnIcon([](QPainter &painter) {
            painter.setPen(QPen(QColor(0x5b, 0x9b, 0xe0), 1.3, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
            painter.drawPolygon(QPolygonF({{1.7, 3}, {6, 3}, {7.6, 5}, {14.3, 5}, {14.3, 13.2}, {1.7, 13.2}}));
        });
        return folder;
    }
    case SP_FileIcon: {
        static const QIcon file = drawnIcon([gray](QPainter &painter) {
            painter.setPen(QPen(gray, 1.3, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
            painter.drawPolygon(QPolygonF({{3.5, 2}, {9, 2}, {12.5, 5.5}, {12.5, 14}, {3.5, 14}}));
            painter.drawPolyline(QPolygonF({{9, 2}, {9, 5.5}, {12.5, 5.5}}));
        });
        return file;
    }
    case SP_LineEditClearButton: {
        static const QIcon clear = drawnIcon([gray](QPainter &painter) {
            cross(&painter, QRectF(4.5, 4.5, 7, 7), gray, 1.5);
        });
        return clear;
    }
    default:
        return QProxyStyle::standardIcon(icon, option, widget);
    }
}
