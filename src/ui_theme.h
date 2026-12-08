#pragma once

#include <QColor>
#include <QPainter>

namespace canvasfabric::theme {

inline const QColor Ink(29, 42, 38);
inline const QColor Muted(83, 99, 93);
inline const QColor Jade(8, 118, 84);
inline const QColor Border(215, 225, 220);
inline const QColor WhiteBoard(252, 253, 252);
inline const QColor PreviewSurface(235, 241, 238);

inline void drawPreviewSurface(QPainter &painter, const QRect &rect)
{
    painter.setPen(Border);
    painter.setBrush(PreviewSurface);
    painter.drawRoundedRect(QRectF(rect).adjusted(0.5, 0.5, -0.5, -0.5), 14, 14);
}

inline void drawPreviewPaper(QPainter &painter, const QRectF &paper)
{
    painter.fillRect(paper.translated(2, 4), QColor(29, 42, 38, 26));
    painter.fillRect(paper, Qt::white);
}

} // namespace canvasfabric::theme
