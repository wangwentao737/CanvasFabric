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

// Application chrome. Popup surfaces are denser than the shelf so text remains legible over ink.
inline const QColor ShelfSurface(250, 253, 251, 220);
inline const QColor MenuSurface(250, 253, 251, 248);
inline const QColor SelectedSurface(219, 240, 230);
inline const QColor SurfaceEdge(184, 206, 194);
inline const QColor SoftShadow(27, 58, 43, 18);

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
