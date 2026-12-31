#include "icons.h"

#include <QPainter>
#include <QPainterPath>

namespace {

void arrowArc(QPainter &painter, const QColor &color)
{
    QPainterPath arc;
    arc.arcMoveTo(QRectF(3, 3, 10, 10), 40);
    arc.arcTo(QRectF(3, 3, 10, 10), 40, 290);
    painter.strokePath(arc, QPen(color, 2));
    painter.setPen(Qt::NoPen);
    painter.setBrush(color);
    painter.drawPolygon(QPolygonF({{14.5, 1.5}, {14.5, 7.5}, {8.5, 7.5}}));
}

} // namespace

QIcon Icons::get(Shape shape)
{
    const QColor gray(0x88, 0x8a, 0x8e);
    QIcon icon;
    for (const int size : {16, 24, 32, 48, 64}) {
        QPixmap pixmap(size, size);
        pixmap.fill(Qt::transparent);
        QPainter painter(&pixmap);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.scale(size / 16.0, size / 16.0);
        painter.setPen(Qt::NoPen);
        const QPen outline(gray, 1.8, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
        switch (shape) {
        case Play:
            painter.setBrush(QColor(0x2e, 0xa0, 0x5a));
            painter.drawPolygon(QPolygonF({{4, 2}, {14, 8}, {4, 14}}));
            break;
        case Stop:
            painter.setBrush(QColor(0xd9, 0x4f, 0x4f));
            painter.drawRoundedRect(QRectF(3, 3, 10, 10), 1, 1);
            break;
        case Bolt:
            painter.setBrush(QColor(0xd1, 0x8b, 0x0f));
            painter.drawPolygon(QPolygonF({{9.5, 1}, {3, 9}, {7.5, 9}, {6.5, 15}, {13, 7}, {8.5, 7}}));
            break;
        case Restart:
            arrowArc(painter, QColor(0x3a, 0x8f, 0xdc));
            break;
        case Back:
            painter.setPen(outline);
            painter.drawPolygon(QPolygonF({{12, 3}, {4, 8}, {12, 13}}));
            break;
        case Forward:
            painter.setPen(outline);
            painter.drawPolygon(QPolygonF({{4, 3}, {12, 8}, {4, 13}}));
            break;
        case Home:
            painter.setPen(outline);
            painter.drawEllipse(QRectF(3, 3, 10, 10));
            break;
        case Overview:
            painter.setPen(outline);
            painter.drawRoundedRect(QRectF(3.5, 3.5, 9, 9), 1, 1);
            break;
        case Rotate:
            arrowArc(painter, gray);
            break;
        case Copy:
            painter.setPen(QPen(gray, 1.4, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
            painter.drawRoundedRect(QRectF(5.5, 5.5, 8, 8), 1.5, 1.5);
            painter.drawPolyline(QPolygonF({{3, 10.5}, {2.5, 10}, {2.5, 3}, {3, 2.5}, {10, 2.5}, {10.5, 3}}));
            break;
        case Check:
            painter.setPen(QPen(QColor(0x2e, 0xa0, 0x5a), 2, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
            painter.drawPolyline(QPolygonF({{3, 8.5}, {6.5, 12}, {13, 4.5}}));
            break;
        case Bug:
            painter.setPen(QPen(QColor(0x2e, 0xa0, 0x5a), 1.3, Qt::SolidLine, Qt::RoundCap));
            for (const int side : {-1, 1})
                for (const qreal y : {-2.5, 0.5, 3.5})
                    painter.drawLine(QPointF(8 + side * 3, 8.5 + y * 0.8), QPointF(8 + side * 6.2, 8.5 + y * 1.3));
            painter.setPen(Qt::NoPen);
            painter.setBrush(QColor(0x2e, 0xa0, 0x5a));
            painter.drawEllipse(QRectF(4.3, 5, 7.4, 9));
            painter.drawEllipse(QRectF(5.6, 1.8, 4.8, 4.4));
            break;
        case Pause:
            painter.setBrush(QColor(0x3a, 0x8f, 0xdc));
            painter.drawRoundedRect(QRectF(3.5, 3, 3, 10), 0.8, 0.8);
            painter.drawRoundedRect(QRectF(9.5, 3, 3, 10), 0.8, 0.8);
            break;
        case StepOver:
        case StepInto:
        case StepOut: {
            const QColor blue(0x3a, 0x8f, 0xdc);
            painter.setBrush(gray);
            painter.drawEllipse(QPointF(8, 13), 1.8, 1.8);
            painter.setPen(QPen(blue, 1.8, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
            painter.setBrush(Qt::NoBrush);
            if (shape == StepOver) {
                painter.drawArc(QRectF(2.5, 4, 11, 9), 20 * 16, 140 * 16);
                painter.drawPolyline(QPolygonF({{13.6, 3.4}, {13.2, 7.2}, {9.6, 6.6}}));
            } else {
                painter.drawLine(QPointF(8, 1.8), QPointF(8, 8.8));
                painter.drawPolyline(shape == StepInto ? QPolygonF({{5, 6}, {8, 9}, {11, 6}}) : QPolygonF({{5, 4.6}, {8, 1.6}, {11, 4.6}}));
            }
            break;
        }
        case Power:
            painter.setPen(QPen(QColor(0xd9, 0x4f, 0x4f), 1.8, Qt::SolidLine, Qt::RoundCap));
            painter.drawArc(QRectF(3, 3.5, 10, 10), 125 * 16, 290 * 16);
            painter.drawLine(QPointF(8, 1.8), QPointF(8, 7.5));
            break;
        }
        painter.end();
        icon.addPixmap(pixmap);
    }
    return icon;
}
