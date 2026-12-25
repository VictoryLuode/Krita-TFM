#pragma once

#include "tfm_blur_point_preview.h"
#include <QLineF>

class TfmFlareSourcePicker final : public TfmBlurPointPreview
{
public:
    static constexpr int maxLights = 8;
    explicit TfmFlareSourcePicker(QWidget *parent) : TfmBlurPointPreview(parent)
    {
        setObjectName("flare_source_picker");
        setAccessibleName(i18n("Flare light sources"));
        setToolTip(i18n("Click to add up to eight lights. Drag to move a light. Right-click a light to remove it."));
    }
    const QVector<QPointF> &points() const { return m_points; }
    void setPoints(const QVector<QPointF> &points) { m_points = points; m_drag = -1; update(); }
    std::function<void()> edited;

protected:
    void drawMarkers(QPainter &p, const QRect &area) const override
    {
        p.setRenderHint(QPainter::Antialiasing);
        for (int i = 0; i < m_points.size(); ++i) {
            const QPointF at = pixel(m_points[i], area);
            p.setPen(QPen(Qt::black, 3));
            p.drawEllipse(at, 6, 6);
            p.setPen(QPen(Qt::white, 1));
            p.drawEllipse(at, 6, 6);
            p.drawText(at + QPointF(8, -4), QString::number(i + 1));
        }
    }
    void mousePressEvent(QMouseEvent *e) override
    {
        const QRect area = imageRect();
        if (!area.contains(e->pos())) return;
        int hit = -1;
        double closest = 10.0;
        for (int i = 0; i < m_points.size(); ++i) {
            const double distance = QLineF(e->localPos(), pixel(m_points[i], area)).length();
            if (distance < closest) { hit = i; closest = distance; }
        }
        if (e->button() == Qt::RightButton && hit >= 0) {
            m_points.removeAt(hit);
            m_drag = -1;
            notify();
        } else if (e->button() == Qt::LeftButton) {
            m_drag = hit;
            if (hit < 0 && m_points.size() < maxLights) {
                m_drag = m_points.size();
                m_points.append(normalized(e->localPos(), area));
                notify();
            }
        }
    }
    void mouseMoveEvent(QMouseEvent *e) override
    {
        if (m_drag >= 0 && (e->buttons() & Qt::LeftButton)) {
            m_points[m_drag] = normalized(e->localPos(), imageRect());
            notify();
        }
    }
    void mouseReleaseEvent(QMouseEvent *) override { m_drag = -1; }
    void mouseDoubleClickEvent(QMouseEvent *e) override { mousePressEvent(e); }

private:
    static QPointF pixel(QPointF p, const QRect &area)
    {
        return area.topLeft() + QPointF(p.x() * (area.width()-1), p.y() * (area.height()-1));
    }
    static QPointF normalized(QPointF p, const QRect &area)
    {
        return {std::clamp((p.x()-area.x()) / std::max(1, area.width()-1), 0.0, 1.0),
                std::clamp((p.y()-area.y()) / std::max(1, area.height()-1), 0.0, 1.0)};
    }
    void notify() { update(); if (edited) edited(); }
    QVector<QPointF> m_points;
    int m_drag = -1;
};
