#pragma once
#include <QWidget>
#include <QPainter>
#include <QMouseEvent>
#include <algorithm>
#include <functional>
#include <utility>
#include <klocalizedstring.h>

class TfmCenterPad final : public QWidget
{
public:
    TfmCenterPad(QSize imageSize, QWidget *parent, std::function<void(QPointF)> moveCenter)
        : QWidget(parent), m_imageSize(imageSize.isEmpty() ? QSize(4, 3) : imageSize),
          m_moveCenter(std::move(moveCenter))
    {
        setMinimumSize(100, 90);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        setCursor(Qt::CrossCursor);
        setToolTip(i18n("Click or drag to position the center."));
    }

    void setOffset(QPointF offset) { m_offset = offset; update(); }

protected:
    void paintEvent(QPaintEvent *) override
    {
        const QRectF frame = imageRect();
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        p.setPen(palette().mid().color());
        p.setBrush(palette().base());
        p.drawRect(frame);
        p.setPen(QPen(palette().mid().color(), 1, Qt::DotLine));
        p.drawLine(QPointF(frame.left(), frame.center().y()), QPointF(frame.right(), frame.center().y()));
        p.drawLine(QPointF(frame.center().x(), frame.top()), QPointF(frame.center().x(), frame.bottom()));
        const QPointF target = frame.center() + QPointF(frame.width() * m_offset.x(), frame.height() * m_offset.y());
        const QPointF marker(std::clamp(target.x(), frame.left(), frame.right()),
                             std::clamp(target.y(), frame.top(), frame.bottom()));
        p.setPen(QPen(palette().text().color(), 1.5));
        p.setBrush(frame.contains(target) ? palette().highlight() : QBrush(Qt::NoBrush));
        p.drawEllipse(marker, 4.5, 4.5);
    }

    void mousePressEvent(QMouseEvent *e) override
    {
        if (e->button() == Qt::LeftButton && imageRect().contains(e->localPos())) {
            m_dragging = true;
            positionAt(e->localPos());
        }
    }
    void mouseMoveEvent(QMouseEvent *e) override
    {
        if (m_dragging && (e->buttons() & Qt::LeftButton)) positionAt(e->localPos());
    }
    void mouseReleaseEvent(QMouseEvent *e) override
    {
        if (e->button() == Qt::LeftButton) m_dragging = false;
    }

private:
    QRectF imageRect() const
    {
        QRectF frame(QPointF(), QSizeF(m_imageSize).scaled(size() - QSize(12, 12), Qt::KeepAspectRatio));
        frame.moveCenter(QRectF(rect()).center());
        return frame;
    }
    void positionAt(QPointF pos)
    {
        const QRectF frame = imageRect();
        if (frame.isEmpty()) return;
        m_moveCenter({(pos.x() - frame.center().x()) / frame.width(),
                      (pos.y() - frame.center().y()) / frame.height()});
    }
    QSize m_imageSize;
    std::function<void(QPointF)> m_moveCenter;
    QPointF m_offset;
    bool m_dragging = false;
};
