#include "macstyle.h"

#include <QMainWindow>
#include <QPainter>
#include <QStatusBar>
#include <QStyleOption>
#include <QTabBar>
#include <QTabWidget>
#include <QToolBar>
#include <QToolButton>

namespace {

// Dialogs keep the native tabs.
bool inMainWindow(const QWidget *widget)
{
    return widget && qobject_cast<const QMainWindow *>(widget->window());
}

bool isTabs(const QWidget *widget)
{
    if (!inMainWindow(widget))
        return false;
    // The close buttons are children of the bar.
    return qobject_cast<const QTabBar *>(widget) || qobject_cast<const QTabWidget *>(widget)
        || qobject_cast<const QTabBar *>(widget->parentWidget());
}

bool isBarButton(const QWidget *widget)
{
    return inMainWindow(widget) && qobject_cast<const QToolButton *>(widget)
        && (qobject_cast<const QToolBar *>(widget->parentWidget()) || qobject_cast<const QStatusBar *>(widget->parentWidget()));
}

void line(QPainter *painter, const QStyleOption *option, const QRect &rect)
{
    QColor color = option->palette.color(QPalette::WindowText);
    color.setAlphaF(0.12f);
    painter->fillRect(rect, color);
}

} // namespace

MacStyle::MacStyle(const QString &base) : QProxyStyle(base) {}

void MacStyle::polish(QWidget *widget)
{
    QProxyStyle::polish(widget);
    if (qobject_cast<QTabBar *>(widget))
        widget->setAttribute(Qt::WA_Hover);
}

void MacStyle::drawPrimitive(PrimitiveElement element, const QStyleOption *option, QPainter *painter,
                             const QWidget *widget) const
{
    switch (element) {
    case PE_PanelStatusBar:
        painter->fillRect(option->rect, option->palette.window());
        line(painter, option, QRect(option->rect.topLeft(), QSize(option->rect.width(), 1)));
        return;
    case PE_FrameStatusBarItem:
        return;
    case PE_PanelButtonTool:
        if (isBarButton(widget)) {
            m_flat.drawPrimitive(element, option, painter, widget);
            return;
        }
        break;
    case PE_FrameTabBarBase:
    case PE_IndicatorTabClose:
        if (isTabs(widget)) {
            m_flat.drawPrimitive(element, option, painter, widget);
            return;
        }
        break;
    case PE_FrameTabWidget:
        if (isTabs(widget)) // only the line below the tabs
            return;
        break;
    default:
        break;
    }
    QProxyStyle::drawPrimitive(element, option, painter, widget);
}

void MacStyle::drawControl(ControlElement element, const QStyleOption *option, QPainter *painter,
                           const QWidget *widget) const
{
    switch (element) {
    case CE_ToolBar:
        if (inMainWindow(widget)) {
            painter->fillRect(option->rect, option->palette.window());
            line(painter, option, QRect(option->rect.left(), option->rect.bottom(), option->rect.width(), 1));
            return;
        }
        break;
    case CE_ToolButtonLabel:
        if (isBarButton(widget)) {
            m_flat.drawControl(element, option, painter, widget);
            return;
        }
        break;
    case CE_TabBarTab:
        if (isTabs(widget)) { // its parts come back here
            drawControl(CE_TabBarTabShape, option, painter, widget);
            drawControl(CE_TabBarTabLabel, option, painter, widget);
            return;
        }
        break;
    case CE_TabBarTabShape:
    case CE_TabBarTabLabel:
        if (isTabs(widget)) {
            m_flat.drawControl(element, option, painter, widget);
            return;
        }
        break;
    default:
        break;
    }
    QProxyStyle::drawControl(element, option, painter, widget);
}

QRect MacStyle::subElementRect(SubElement element, const QStyleOption *option, const QWidget *widget) const
{
    switch (element) {
    case SE_TabBarTabLeftButton:
    case SE_TabBarTabRightButton:
    case SE_TabBarTabText:
    case SE_TabBarTearIndicator:
    case SE_TabBarScrollLeftButton:
    case SE_TabBarScrollRightButton:
    case SE_TabWidgetTabBar:
    case SE_TabWidgetTabPane:
    case SE_TabWidgetTabContents:
    case SE_TabWidgetLeftCorner:
    case SE_TabWidgetRightCorner:
        if (isTabs(widget))
            return m_flat.subElementRect(element, option, widget);
        break;
    default:
        break;
    }
    return QProxyStyle::subElementRect(element, option, widget);
}

QSize MacStyle::sizeFromContents(ContentsType type, const QStyleOption *option, const QSize &size,
                                 const QWidget *widget) const
{
    if ((type == CT_TabBarTab || type == CT_TabWidget) && isTabs(widget))
        return m_flat.sizeFromContents(type, option, size, widget);
    const QSize out = QProxyStyle::sizeFromContents(type, option, size, widget);
    return type == CT_ToolButton && isBarButton(widget) && qobject_cast<const QToolBar *>(widget->parentWidget()) ? out.expandedTo({28, 28}) : out;
}

int MacStyle::pixelMetric(PixelMetric metric, const QStyleOption *option, const QWidget *widget) const
{
    if (metric == PM_SplitterWidth)
        return 1;
    return isTabs(widget) ? m_flat.pixelMetric(metric, option, widget) : QProxyStyle::pixelMetric(metric, option, widget);
}

int MacStyle::styleHint(StyleHint hint, const QStyleOption *option, const QWidget *widget, QStyleHintReturn *data) const
{
    switch (hint) {
    case SH_TabBar_Alignment:
    case SH_TabBar_CloseButtonPosition:
    case SH_TabBar_ElideMode:
    case SH_TabBar_PreferNoArrows:
    case SH_TabBar_SelectMouseType:
        if (isTabs(widget))
            return m_flat.styleHint(hint, option, widget, data);
        break;
    default:
        break;
    }
    return QProxyStyle::styleHint(hint, option, widget, data);
}
