#include "imageview.h"

#include <QBuffer>
#include <QFile>
#include <QFileInfo>
#include <QImageReader>
#include <QKeyEvent>
#include <QLocale>
#include <QMovie>
#include <QPainter>
#include <QScrollBar>
#include <QSvgRenderer>

#include <cmath>
#include <memory>

namespace {

constexpr qreal kStep = 1.25;
constexpr qreal kSmallest = 0.02;
constexpr qreal kLargest = 32;

} // namespace

ImageView::ImageView(const QString &path, QWidget *parent) : QAbstractScrollArea(parent), m_path(path)
{
    setFrameShape(QFrame::NoFrame);
    setFocusPolicy(Qt::StrongFocus);
    viewport()->setBackgroundRole(QPalette::Base);
    viewport()->setAutoFillBackground(true);
}

bool ImageView::isImage(const QString &path)
{
    QImageReader reader(path);
    reader.setDecideFormatFromContent(true);
    return reader.canRead();
}

bool ImageView::load(QString *error)
{
    // From memory, because Windows can't rename or delete a file that is open.
    QFile file(m_path);
    if (!file.open(QIODevice::ReadOnly)) {
        *error = file.errorString();
        return false;
    }
    const QFileInfo info(m_path);
    m_modified = info.lastModified();
    auto *buffer = new QBuffer;
    const std::unique_ptr<QBuffer> owner(buffer);
    buffer->setData(file.readAll());
    buffer->open(QIODevice::ReadOnly);

    QImageReader reader(buffer);
    reader.setDecideFormatFromContent(true);
    reader.setAutoTransform(true);
    const QByteArray format = reader.format();
    std::unique_ptr<QSvgRenderer> svg;
    std::unique_ptr<QMovie> movie;
    QImage image;
    QSize size;
    if (format == "svg" || format == "svgz") {
        svg = std::make_unique<QSvgRenderer>(buffer->data());
        svg->setAspectRatioMode(Qt::KeepAspectRatio);
        size = svg->defaultSize();
        if (!svg->isValid() || size.isEmpty()) {
            *error = tr("This image is damaged.");
            return false;
        }
    } else {
        const bool animated = reader.supportsAnimation() && reader.imageCount() != 1;
        image = reader.read();
        if (image.isNull()) {
            *error = reader.errorString();
            return false;
        }
        size = image.size();
        if (animated) {
            movie = std::make_unique<QMovie>();
            auto *frames = new QBuffer(movie.get());
            frames->setData(buffer->data());
            frames->open(QIODevice::ReadOnly);
            movie->setDevice(frames);
            movie->setFormat(format);
        }
    }

    m_bytes = buffer->size();
    m_size = size;
    m_pixmap = QPixmap::fromImage(image);
    delete m_svg;
    delete m_movie;
    m_svg = svg.release();
    m_movie = movie.release();
    if (m_svg)
        m_svg->setParent(this);
    if (m_movie) {
        m_movie->setParent(this);
        connect(m_movie, &QMovie::frameChanged, viewport(), qOverload<>(&QWidget::update));
        m_movie->start();
    }
    updateScrollBars();
    return true;
}

void ImageView::checkDisk()
{
    const QFileInfo info(m_path);
    if (!info.exists() || (info.lastModified() == m_modified && info.size() == m_bytes))
        return;
    QString error; // it may be only half written, then the next change loads it
    load(&error);
}

QString ImageView::description() const
{
    return tr("%1 × %2 pixels, %3, %4%").arg(m_size.width()).arg(m_size.height())
        .arg(QLocale().formattedDataSize(m_bytes, 1, QLocale::DataSizeTraditionalFormat))
        .arg(qRound(scale() * 100));
}

// ---- Zoom ----

qreal ImageView::scale() const
{
    if (m_scale > 0 || m_size.isEmpty())
        return m_scale;
    const QSizeF space = maximumViewportSize(); // without scroll bars
    return qBound(kSmallest, qMin(space.width() / m_size.width(), space.height() / m_size.height()), 1.0);
}

QPointF ImageView::origin() const
{
    const QSizeF size = scaledSize();
    const auto start = [](qreal space, qreal length, int scrolled) {
        return length < space ? std::floor((space - length) / 2) : -scrolled;
    };
    return {start(viewport()->width(), size.width(), horizontalScrollBar()->value()),
            start(viewport()->height(), size.height(), verticalScrollBar()->value())};
}

void ImageView::setScale(qreal scale, QPointF anchor)
{
    // Keeps the point of the image that is under the anchor.
    const QPointF point = (anchor - origin()) / this->scale();
    m_scale = qBound(kSmallest, scale, kLargest);
    updateScrollBars();
    horizontalScrollBar()->setValue(qRound(point.x() * m_scale - anchor.x()));
    verticalScrollBar()->setValue(qRound(point.y() * m_scale - anchor.y()));
}

void ImageView::fit()
{
    m_scale = 0;
    updateScrollBars();
}

void ImageView::updateScrollBars()
{
    const QSizeF size = m_scale > 0 ? scaledSize() : QSizeF();
    // Twice, because showing one bar takes space from the other direction.
    for (int i = 0; i < 2; ++i) {
        horizontalScrollBar()->setRange(0, qMax(0, int(std::ceil(size.width())) - viewport()->width()));
        verticalScrollBar()->setRange(0, qMax(0, int(std::ceil(size.height())) - viewport()->height()));
    }
    horizontalScrollBar()->setPageStep(viewport()->width());
    verticalScrollBar()->setPageStep(viewport()->height());
    horizontalScrollBar()->setSingleStep(40);
    verticalScrollBar()->setSingleStep(40);
    viewport()->update();
    emit changed();
}

// ---- Events ----

void ImageView::paintEvent(QPaintEvent *)
{
    QPainter painter(viewport());
    const QRectF area(origin(), scaledSize());
    const QPixmap frame = m_movie && !m_movie->currentPixmap().isNull() ? m_movie->currentPixmap() : m_pixmap;
    if (m_svg || frame.hasAlphaChannel()) {
        // Squares show where it is transparent.
        const bool dark = palette().color(QPalette::Base).lightnessF() < 0.5;
        QPixmap squares(16, 16);
        squares.fill(QColor(dark ? 0xff2c2c30 : 0xffffffff));
        QPainter pattern(&squares);
        const QColor other(dark ? 0xff3a3a3f : 0xffe4e4e6);
        pattern.fillRect(0, 0, 8, 8, other);
        pattern.fillRect(8, 8, 8, 8, other);
        pattern.end();
        painter.setBrushOrigin(area.topLeft());
        painter.fillRect(area, squares);
    }
    if (m_svg) {
        painter.setRenderHint(QPainter::Antialiasing);
        m_svg->render(&painter, area);
    } else {
        // Pixels stay sharp when they are enlarged.
        painter.setRenderHint(QPainter::SmoothPixmapTransform, scale() < 2);
        painter.drawPixmap(area, frame, frame.rect());
    }
}

void ImageView::resizeEvent(QResizeEvent *)
{
    updateScrollBars();
}

void ImageView::wheelEvent(QWheelEvent *event)
{
    if (!(event->modifiers() & Qt::ControlModifier))
        return QAbstractScrollArea::wheelEvent(event);
    setScale(scale() * std::pow(kStep, event->angleDelta().y() / 120.0), event->position());
    event->accept();
}

void ImageView::keyPressEvent(QKeyEvent *event)
{
    const QPointF middle = QRectF(viewport()->rect()).center();
    switch (event->key()) {
    case Qt::Key_Plus:
    case Qt::Key_Equal: setScale(scale() * kStep, middle); break;
    case Qt::Key_Minus: setScale(scale() / kStep, middle); break;
    case Qt::Key_0: fit(); break;
    case Qt::Key_1: setScale(1, middle); break;
    default: QAbstractScrollArea::keyPressEvent(event);
    }
}

void ImageView::mousePressEvent(QMouseEvent *event)
{
    if (event->button() != Qt::LeftButton)
        return;
    m_dragged = event->position().toPoint();
    if (horizontalScrollBar()->maximum() || verticalScrollBar()->maximum())
        viewport()->setCursor(Qt::ClosedHandCursor);
}

void ImageView::mouseMoveEvent(QMouseEvent *event)
{
    if (!(event->buttons() & Qt::LeftButton))
        return;
    const QPoint position = event->position().toPoint();
    const QPoint moved = position - m_dragged;
    m_dragged = position;
    horizontalScrollBar()->setValue(horizontalScrollBar()->value() - moved.x());
    verticalScrollBar()->setValue(verticalScrollBar()->value() - moved.y());
}

void ImageView::mouseReleaseEvent(QMouseEvent *)
{
    viewport()->unsetCursor();
}

void ImageView::mouseDoubleClickEvent(QMouseEvent *event)
{
    if (m_scale > 0)
        fit();
    else
        setScale(1, event->position());
}
