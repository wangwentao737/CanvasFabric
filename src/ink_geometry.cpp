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

static void appendGeometry(QPainterPath &path, const InkPoint &point, const Brush &brush,
                           const InkPoint *previous, bool drawDisk)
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
    if (drawDisk)
        path.addEllipse(point.position, radius, radius);
}

void appendInkPoint(QPainterPath &path, const InkPoint &point, const Brush &brush, const InkPoint *previous)
{
    appendGeometry(path, point, brush, previous, true);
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

QPainterPath pdfInkOutline(const QList<InkPoint> &points, const Brush &brush)
{
    // Keep every connecting polygon. Only omit a disk fully covered by a
    // neighbour in the same winding fill, with margin for cubic circle error.
    if (brush.minimumWidth == brush.maximumWidth)
        return inkOutline(points, brush);
    QPainterPath path;
    path.setFillRule(Qt::WindingFill);
    const InkPoint *previous = nullptr;
    for (qsizetype i = 0; i < points.size(); ++i) {
        const auto &point = points.at(i);
        const auto diameter = inkWidth(brush, point.pressure);
        const auto covered = [&](const InkPoint &other) {
            const auto delta = point.position - other.position;
            return 2 * std::hypot(delta.x(), delta.y()) + diameter * 1.001 + 0.02
                < inkWidth(brush, other.pressure);
        };
        const bool hidden = (previous && covered(*previous))
            || (i + 1 < points.size() && covered(points.at(i + 1)));
        appendGeometry(path, point, brush, previous, !hidden);
        previous = &point;
    }
    return path;
}

} // namespace canvasfabric
