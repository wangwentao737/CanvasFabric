#include "ink_geometry.h"

#include <algorithm>
#include <cmath>

namespace canvasfabric {

qreal inkWidth(const Brush &brush, std::optional<qreal> pressure)
{
    qreal weight = 0.5;
    if (pressure) {
        weight = std::clamp(*pressure, 0.0, 1.0);
        if (brush.pressureExponent != 1)
            weight = std::pow(weight, brush.pressureExponent);
    }
    return brush.minimumWidth + (brush.maximumWidth - brush.minimumWidth) * weight;
}

void appendInkPoint(QPainterPath &path, const InkPoint &point, const Brush &brush, const InkPoint *previous)
{
    const qreal radius = inkWidth(brush, point.pressure) / 2;
    if (previous) {
        const qreal previousRadius = inkWidth(brush, previous->pressure) / 2;
        const QPointF delta = point.position - previous->position;
        const qreal distance = std::hypot(delta.x(), delta.y());
        if (previousRadius > 0 && distance > 0) {
            const QPointF normal(-delta.y() / distance, delta.x() / distance);
            path.moveTo(previous->position + normal * previousRadius);
            path.lineTo(previous->position - normal * previousRadius);
            path.lineTo(point.position - normal * radius);
            path.lineTo(point.position + normal * radius);
            path.closeSubpath();
        }
    }
    path.addEllipse(point.position, radius, radius);
}

QPainterPath inkOutline(const QList<InkPoint> &points, const Brush &brush)
{
    QPainterPath path;
    path.setFillRule(Qt::WindingFill);
    const InkPoint *previous = nullptr;
    for (const auto &point : points) {
        appendInkPoint(path, point, brush, previous);
        previous = &point;
    }
    return path;
}

} // namespace canvasfabric
