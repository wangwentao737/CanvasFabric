#pragma once

#include <QList>
#include <QPainterPath>
#include <QPointF>

#include <optional>

namespace canvasfabric {

struct InkPoint {
    QPointF position;
    std::optional<qreal> pressure;
};

struct Brush {
    qreal minimumWidth = 1.25;
    qreal maximumWidth = 7;
    qreal pressureExponent = 1;
};

qreal inkWidth(const Brush &brush, std::optional<qreal> pressure);
void appendInkPoint(QPainterPath &path, const InkPoint &point, const Brush &brush, const InkPoint *previous = nullptr);
QPainterPath inkOutline(const QList<InkPoint> &points, const Brush &brush);

QPainterPath pdfInkOutline(const QList<InkPoint> &points, const Brush &brush);

} // namespace canvasfabric
