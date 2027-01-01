#pragma once

#include "flatstyle.h"

// The look of Fide on macOS. Qt's native style draws tool buttons, lists and bars as they were
// many versions ago, so this is Fide's own style with the colors and round shapes of macOS.
// The menu bar, the title bars and the file dialogs are native.
class MacStyle : public FlatStyle
{
    Q_OBJECT

public:
    // The accent is the color the user has chosen for the system.
    static QPalette colors(bool dark, const QColor &accent);

    void drawPrimitive(PrimitiveElement element, const QStyleOption *option, QPainter *painter,
                       const QWidget *widget) const override;
};
