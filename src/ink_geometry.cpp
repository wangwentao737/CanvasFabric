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

QPainterPath inkOutline(const QList<InkPoint> &points, const Brush &brush)
{
    QPainterPath path;
    path.setFillRule(Qt::WindingFill);
    QPointF previous;
    qreal previousRadius = 0;
    for (const auto &point : points) {
        const qreal radius = inkWidth(brush, point.pressure) / 2;
        if (previousRadius > 0) {
            const QPointF delta = point.position - previous;
            const qreal distance = std::hypot(delta.x(), delta.y());
            if (distance > 0) {
                const QPointF normal(-delta.y() / distance, delta.x() / distance);
                path.moveTo(previous + normal * previousRadius);
                path.lineTo(previous - normal * previousRadius);
                path.lineTo(point.position - normal * radius);
                path.lineTo(point.position + normal * radius);
                path.closeSubpath();
            }
        }
        path.addEllipse(point.position, radius, radius);
        previous = point.position;
        previousRadius = radius;
    }
    return path;
}

} // namespace canvasfabric
