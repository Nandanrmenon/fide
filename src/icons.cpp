#include "icons.h"

#include <QPainter>
#include <QPainterPath>

namespace {

// All icons are lines of this width, so that they look like one set.
constexpr qreal kLine = 1.3;

QPen line(const QColor &color)
{
    return QPen(color, kLine, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
}

void arrowArc(QPainter &painter)
{
    QPainterPath arc;
    arc.arcMoveTo(QRectF(2.5, 2.5, 11, 11), 30);
    arc.arcTo(QRectF(2.5, 2.5, 11, 11), 30, 300);
    painter.drawPath(arc);
    painter.drawPolyline(QPolygonF({{13.3, 1.8}, {12.8, 5.3}, {9.3, 4.9}}));
}

} // namespace

QIcon Icons::get(Shape shape)
{
    const QColor gray(0x88, 0x8a, 0x8e), green(0x2e, 0xa0, 0x5a), red(0xd9, 0x4f, 0x4f), blue(0x3a, 0x8f, 0xdc);
    QIcon icon;
    const auto draw = [&](int size, QIcon::State state) {
        QPixmap pixmap(size, size);
        pixmap.fill(Qt::transparent);
        QPainter painter(&pixmap);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.scale(size / 16.0, size / 16.0);
        painter.setPen(line(gray));
        switch (shape) {
        case Play:
            painter.setPen(line(green));
            painter.drawPolygon(QPolygonF({{4, 2.5}, {13.2, 8}, {4, 13.5}}));
            break;
        case Stop:
            painter.setPen(line(red));
            painter.drawRoundedRect(QRectF(3, 3, 10, 10), 1.5, 1.5);
            break;
        case Bolt:
            painter.setPen(line(QColor(0xd1, 0x8b, 0x0f)));
            painter.drawPolygon(QPolygonF({{9.3, 1.7}, {3.2, 9}, {7.5, 9}, {6.7, 14.3}, {12.8, 7}, {8.5, 7}}));
            break;
        case Restart:
            painter.setPen(line(blue));
            arrowArc(painter);
            break;
        case Back:
            painter.drawPolygon(QPolygonF({{12, 3}, {4, 8}, {12, 13}}));
            break;
        case Forward:
            painter.drawPolygon(QPolygonF({{4, 3}, {12, 8}, {4, 13}}));
            break;
        case Home:
            painter.drawEllipse(QRectF(2.5, 2.5, 11, 11));
            break;
        case Overview:
            painter.drawRoundedRect(QRectF(3, 3, 10, 10), 1.5, 1.5);
            break;
        case Rotate:
            arrowArc(painter);
            break;
        case Copy:
            painter.drawRoundedRect(QRectF(5.5, 5.5, 8, 8), 1.5, 1.5);
            painter.drawPolyline(QPolygonF({{3, 10.5}, {2.5, 10}, {2.5, 3}, {3, 2.5}, {10, 2.5}, {10.5, 3}}));
            break;
        case Check:
            painter.setPen(line(green));
            painter.drawPolyline(QPolygonF({{3, 8.5}, {6.5, 12}, {13, 4.5}}));
            break;
        case Bug:
            painter.setPen(line(green));
            painter.drawRoundedRect(QRectF(4.8, 5.2, 6.4, 8.8), 3.2, 3.2);
            painter.drawArc(QRectF(5.8, 2.2, 4.4, 5.6), 10 * 16, 160 * 16); // the head
            painter.drawLine(QPointF(8, 8), QPointF(8, 14));
            for (const int side : {-1, 1}) {
                painter.drawPolyline(QPolygonF({QPointF(8 + side * 3.2, 7.6), QPointF(8 + side * 5.2, 6.6), QPointF(8 + side * 5.8, 4.8)}));
                painter.drawLine(QPointF(8 + side * 3.2, 9.8), QPointF(8 + side * 6.2, 9.8));
                painter.drawPolyline(QPolygonF({QPointF(8 + side * 3, 11.8), QPointF(8 + side * 5.2, 12.6), QPointF(8 + side * 5.8, 14.2)}));
            }
            break;
        case Pause:
            painter.setPen(line(blue));
            painter.drawRoundedRect(QRectF(3.2, 3, 3.2, 10), 1, 1);
            painter.drawRoundedRect(QRectF(9.6, 3, 3.2, 10), 1, 1);
            break;
        case StepOver:
        case StepInto:
        case StepOut:
            painter.drawEllipse(QPointF(8, 12.7), 1.6, 1.6);
            painter.setPen(line(blue));
            if (shape == StepOver) {
                painter.drawArc(QRectF(2.5, 4, 11, 9), 20 * 16, 140 * 16);
                painter.drawPolyline(QPolygonF({{13.6, 3.4}, {13.2, 7.2}, {9.6, 6.6}}));
            } else {
                painter.drawLine(QPointF(8, 1.8), QPointF(8, 8.8));
                painter.drawPolyline(shape == StepInto ? QPolygonF({{5, 6}, {8, 9}, {11, 6}}) : QPolygonF({{5, 4.6}, {8, 1.6}, {11, 4.6}}));
            }
            break;
        case Files:
            painter.drawPolygon(QPolygonF({{1.7, 3}, {6, 3}, {7.6, 5}, {14.3, 5}, {14.3, 13.2}, {1.7, 13.2}}));
            break;
        case Branch: {
            painter.drawLine(QPointF(4.5, 5.4), QPointF(4.5, 10.6));
            QPainterPath branch({11.5, 5.4});
            branch.cubicTo(11.5, 8.6, 4.5, 7.2, 4.5, 10.6);
            painter.drawPath(branch);
            for (const QPointF &commit : {QPointF(4.5, 3.5), QPointF(11.5, 3.5), QPointF(4.5, 12.5)})
                painter.drawEllipse(commit, 1.9, 1.9);
            break;
        }
        case Search:
            painter.drawEllipse(QPointF(6.8, 6.8), 4.8, 4.8);
            painter.drawLine(QPointF(10.3, 10.3), QPointF(14, 14));
            break;
        case List: // with steps, as an outline has them
            for (const QPointF &start : {QPointF(2, 3.5), QPointF(5.5, 6.5), QPointF(5.5, 9.5), QPointF(2, 12.5)})
                painter.drawLine(start, QPointF(14, start.y()));
            break;
        case Globe:
            painter.drawEllipse(QPointF(8, 8), 6.2, 6.2);
            painter.drawEllipse(QPointF(8, 8), 2.7, 6.2);
            painter.drawLine(QPointF(1.8, 8), QPointF(14.2, 8));
            break;
        case Phone:
            painter.drawRoundedRect(QRectF(4, 1.5, 8, 13), 1.6, 1.6);
            painter.drawLine(QPointF(7.2, 12), QPointF(8.8, 12));
            break;
        case NewFolder:
            painter.drawPolygon(QPolygonF({{1.7, 3}, {6, 3}, {7.6, 5}, {14.3, 5}, {14.3, 13.2}, {1.7, 13.2}}));
            painter.drawLine(QPointF(8, 7), QPointF(8, 11.2));
            painter.drawLine(QPointF(5.9, 9.1), QPointF(10.1, 9.1));
            break;
        case Plugins: // blocks, one of which is being added
            for (const QPointF &corner : {QPointF(2, 3.6), QPointF(2, 9), QPointF(7.4, 9)})
                painter.drawRect(QRectF(corner, QSizeF(5.4, 5.4)));
            painter.drawRect(QRectF(9.6, 1.6, 4.8, 4.8));
            break;
        case Sliders:
            for (const QPointF &knob : {QPointF(10.5, 3.5), QPointF(5.5, 8), QPointF(10.5, 12.5)}) {
                painter.drawLine(QPointF(2, knob.y()), QPointF(knob.x() - 1.7, knob.y()));
                painter.drawEllipse(knob, 1.7, 1.7);
                painter.drawLine(QPointF(knob.x() + 1.7, knob.y()), QPointF(14, knob.y()));
            }
            break;
        case Pencil:
            painter.drawPolygon(QPolygonF({{2.3, 13.7}, {3, 10.4}, {10.8, 2.6}, {13.4, 5.2}, {5.6, 13}}));
            painter.drawLine(QPointF(8.9, 4.5), QPointF(11.5, 7.1));
            break;
        case Contrast: {
            QPainterPath half;
            half.moveTo(8, 2);
            half.arcTo(QRectF(2, 2, 12, 12), 90, -180);
            half.closeSubpath();
            painter.fillPath(half, QColor(gray.red(), gray.green(), gray.blue(), 110));
            painter.drawEllipse(QRectF(2, 2, 12, 12));
            painter.drawLine(QPointF(8, 2), QPointF(8, 14));
            break;
        }
        case Keyboard:
            painter.drawRoundedRect(QRectF(1.5, 3.5, 13, 9), 1.6, 1.6);
            for (const qreal x : {4.4, 6.8, 9.2, 11.6})
                painter.drawPoint(QPointF(x, 6.6));
            painter.drawLine(QPointF(5, 9.8), QPointF(11, 9.8));
            break;
        case Braces:
            for (const int side : {-1, 1}) {
                const auto at = [side](qreal x, qreal y) { return QPointF(8 + side * x, y); };
                QPainterPath brace(at(2.6, 2.2));
                brace.cubicTo(at(5.6, 2.2), at(3.4, 7.6), at(6, 8));
                brace.cubicTo(at(3.4, 8.4), at(5.6, 13.8), at(2.6, 13.8));
                painter.drawPath(brace);
            }
            break;
        case Code:
            painter.drawPolyline(QPolygonF({{4.6, 4.4}, {1.4, 8}, {4.6, 11.6}}));
            painter.drawPolyline(QPolygonF({{11.4, 4.4}, {14.6, 8}, {11.4, 11.6}}));
            painter.drawLine(QPointF(9.3, 3), QPointF(6.7, 13));
            break;
        case Terminal:
            painter.drawRoundedRect(QRectF(1.7, 2.7, 12.6, 10.6), 1.6, 1.6);
            painter.drawPolyline(QPolygonF({{4.4, 5.8}, {6.6, 8}, {4.4, 10.2}}));
            painter.drawLine(QPointF(8.2, 10.4), QPointF(11.2, 10.4));
            break;
        case Layers:
            painter.drawPolygon(QPolygonF({{8, 1.8}, {14.3, 5}, {8, 8.2}, {1.7, 5}}));
            painter.drawPolyline(QPolygonF({{1.7, 8}, {8, 11.2}, {14.3, 8}}));
            painter.drawPolyline(QPolygonF({{1.7, 11}, {8, 14.2}, {14.3, 11}}));
            break;
        case Wrench: {
            QPainterPath wrench({13.6, 4.4});
            wrench.lineTo(11.2, 6.6);
            wrench.lineTo(9.3, 4.8);
            wrench.lineTo(11.5, 2.3);
            wrench.cubicTo(8.6, 1.4, 6.3, 3.8, 7.2, 6.6);
            wrench.lineTo(2.4, 11.4);
            wrench.cubicTo(1.2, 12.8, 3.2, 14.8, 4.6, 13.6);
            wrench.lineTo(9.4, 8.8);
            wrench.cubicTo(12.2, 9.7, 14.6, 7.4, 13.6, 4.4);
            painter.drawPath(wrench);
            break;
        }
        case Add:
            painter.drawLine(QPointF(8, 3), QPointF(8, 13));
            painter.drawLine(QPointF(3, 8), QPointF(13, 8));
            break;
        case Up:
        case Down: {
            const int way = shape == Up ? 1 : -1;
            painter.drawLine(QPointF(8, 8 + way * 5.5), QPointF(8, 8 - way * 5.5));
            painter.drawPolyline(QPolygonF({QPointF(3.8, 8 - way * 1.3), QPointF(8, 8 - way * 5.5), QPointF(12.2, 8 - way * 1.3)}));
            break;
        }
        case More:
            for (const qreal x : {3.0, 8.0, 13.0})
                painter.drawEllipse(QPointF(x, 8), 0.7, 0.7);
            break;
        case Commit:
            painter.drawEllipse(QPointF(8, 8), 2.9, 2.9);
            painter.drawLine(QPointF(8, 1.5), QPointF(8, 5.1));
            painter.drawLine(QPointF(8, 10.9), QPointF(8, 14.5));
            break;
        case Request:
        case DraftRequest:
            painter.setPen(line(shape == Request ? green : gray));
            painter.drawEllipse(QPointF(4, 3.6), 1.8, 1.8);
            painter.drawEllipse(QPointF(4, 12.4), 1.8, 1.8);
            painter.drawEllipse(QPointF(12, 12.4), 1.8, 1.8);
            painter.drawLine(QPointF(4, 5.4), QPointF(4, 10.6));
            painter.drawPolyline(QPolygonF({{8, 3.6}, {10.6, 3.6}, {12, 5}, {12, 10.6}}));
            painter.drawPolyline(QPolygonF({{9.8, 1.6}, {7.8, 3.6}, {9.8, 5.6}}));
            break;
        case Issue:
            painter.setPen(line(green));
            painter.drawEllipse(QPointF(8, 8), 6, 6);
            painter.drawEllipse(QPointF(8, 8), 0.8, 0.8);
            break;
        case Cross:
            painter.setPen(line(red));
            painter.drawLine(QPointF(4, 4), QPointF(12, 12));
            painter.drawLine(QPointF(12, 4), QPointF(4, 12));
            break;
        case Undo: {
            painter.drawPolyline(QPolygonF({{5.5, 2.5}, {2.5, 5.5}, {5.5, 8.5}}));
            QPainterPath back({2.5, 5.5});
            back.lineTo(9.6, 5.5);
            back.cubicTo(14.8, 5.5, 14.8, 13.3, 9.6, 13.3);
            back.lineTo(6, 13.3);
            painter.drawPath(back);
            break;
        }
        case Info:
            painter.setPen(line(gray));
            painter.drawEllipse(QPointF(8, 8), 6, 6);
            painter.drawLine(QPointF(8, 7.5), QPointF(8, 11));
            painter.drawPoint(QPointF(8, 5.2));
            break;
        case Chat: {
            QPainterPath bubble;
            bubble.moveTo(5, 11.3);
            bubble.lineTo(5, 14);
            bubble.lineTo(8, 11.3);
            bubble.lineTo(12, 11.3);
            bubble.quadTo(14, 11.3, 14, 9.3);
            bubble.lineTo(14, 4.7);
            bubble.quadTo(14, 2.7, 12, 2.7);
            bubble.lineTo(4, 2.7);
            bubble.quadTo(2, 2.7, 2, 4.7);
            bubble.lineTo(2, 9.3);
            bubble.quadTo(2, 11.3, 4, 11.3);
            bubble.closeSubpath();
            painter.drawPath(bubble);
            break;
        }
        case LeftPanel:
        case RightPanel: {
            // The side is tinted while the panel is there.
            QPainterPath window, side;
            window.addRoundedRect(QRectF(1.7, 2.7, 12.6, 10.6), 2, 2);
            side.addRect(shape == LeftPanel ? QRectF(1, 2, 5.2, 12) : QRectF(9.8, 2, 5.2, 12));
            if (state == QIcon::On)
                painter.fillPath(window & side, QColor(gray.red(), gray.green(), gray.blue(), 110));
            painter.drawPath(window);
            const qreal x = shape == LeftPanel ? 6.2 : 9.8;
            painter.drawLine(QPointF(x, 2.7), QPointF(x, 13.3));
            break;
        }
        case Power:
            painter.setPen(line(red));
            painter.drawArc(QRectF(2.8, 3.3, 10.4, 10.4), 125 * 16, 290 * 16);
            painter.drawLine(QPointF(8, 1.8), QPointF(8, 7.5));
            break;
        }
        painter.end();
        icon.addPixmap(pixmap, QIcon::Normal, state);
    };
    for (const int size : {16, 24, 32, 48, 64}) {
        draw(size, QIcon::Off);
        if (shape == LeftPanel || shape == RightPanel)
            draw(size, QIcon::On);
    }
    return icon;
}
