#pragma once

#include <QAbstractScrollArea>
#include <QDateTime>
#include <QPixmap>

class QMovie;
class QSvgRenderer;

// Shows an image file. It fits large images into the view until the user zooms with
// Ctrl+wheel, + and -. 0 fits it again, 1 shows its real size and a double click switches.
class ImageView : public QAbstractScrollArea
{
    Q_OBJECT

public:
    explicit ImageView(const QString &path, QWidget *parent = nullptr);

    // Whether this could be an image, by its content. Says nothing about a damaged one.
    static bool isImage(const QString &path);

    QString path() const { return m_path; }
    void setPath(const QString &path) { m_path = path; } // it was renamed
    bool load(QString *error);
    // Loads it again if another program changed it. Keeps the old one if that fails.
    void checkDisk();

    QSize imageSize() const { return m_size; }
    qreal scale() const;
    void setScale(qreal scale, QPointF anchor);
    void fit();
    QString description() const;

signals:
    void changed();

protected:
    void paintEvent(QPaintEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;
    void wheelEvent(QWheelEvent *event) override;
    void keyPressEvent(QKeyEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    void mouseDoubleClickEvent(QMouseEvent *event) override;

private:
    QSizeF scaledSize() const { return QSizeF(m_size) * scale(); }
    // Where the image starts in the viewport.
    QPointF origin() const;
    void updateScrollBars();

    QString m_path;
    QSize m_size;
    QPixmap m_pixmap;
    QMovie *m_movie = nullptr; // for animations
    QSvgRenderer *m_svg = nullptr;
    QDateTime m_modified;
    qint64 m_bytes = 0;
    qreal m_scale = 0; // 0 fits it into the view
    QPoint m_dragged;
};
