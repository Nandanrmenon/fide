#pragma once

#include "flatstyle.h"

// The look of the windows on macOS: everything is native, except for the bars and tabs of the
// main windows, for which Qt draws gray gradients and boxes that no other app has any more.
class MacStyle : public QProxyStyle
{
    Q_OBJECT

public:
    // Another base than the native style is for trying it on other systems.
    explicit MacStyle(const QString &base = {});

    void polish(QWidget *widget) override;
    using QProxyStyle::polish;
    void drawPrimitive(PrimitiveElement element, const QStyleOption *option, QPainter *painter,
                       const QWidget *widget) const override;
    void drawControl(ControlElement element, const QStyleOption *option, QPainter *painter,
                     const QWidget *widget) const override;
    QRect subElementRect(SubElement element, const QStyleOption *option, const QWidget *widget) const override;
    QSize sizeFromContents(ContentsType type, const QStyleOption *option, const QSize &size,
                           const QWidget *widget) const override;
    int pixelMetric(PixelMetric metric, const QStyleOption *option, const QWidget *widget) const override;
    int styleHint(StyleHint hint, const QStyleOption *option, const QWidget *widget,
                  QStyleHintReturn *data) const override;

private:
    FlatStyle m_flat;
};
