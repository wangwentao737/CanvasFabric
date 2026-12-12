#pragma once

#include <QColor>
#include <QFont>
#include <QIcon>
#include <QPainter>

#include <array>

namespace canvasfabric::theme {

inline const QColor Ink(29, 42, 38);
inline const QColor Muted(83, 99, 93);
inline const QColor Jade(8, 118, 84);
inline const QColor Border(215, 225, 220);
inline const QColor WhiteBoard(252, 253, 252);
inline const QColor PreviewSurface(235, 241, 238);

// Application chrome. Popup surfaces are denser than the shelf so text remains legible over ink.
inline const QColor ShelfSurface(250, 253, 251, 232);
inline const QColor MenuSurface(250, 253, 251, 252);
inline const QColor SelectedSurface(219, 240, 230);
inline const QColor SurfaceEdge(184, 206, 194);
inline const QColor SoftShadow(27, 58, 43, 18);
inline constexpr std::array IconScales{1.0, 1.25, 1.5, 1.75, 2.0, 3.0};

inline QFont controlFont(QFont font)
{
    if (font.pointSizeF() > 0.0 && font.pointSizeF() < 10.0)
        font.setPointSizeF(10.0);
    font.setHintingPreference(QFont::PreferFullHinting);
    font.setStyleStrategy(static_cast<QFont::StyleStrategy>(font.styleStrategy() | QFont::PreferAntialias | QFont::NoSubpixelAntialias));
    return font;
}

inline void drawCheck(QPainter &painter, QPointF center, const QColor &color)
{
    const QPointF mark[] = {center + QPointF(-4.5, 0), center + QPointF(-1, 3.5), center + QPointF(5, -3.5)};
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setPen(QPen(color, 1.9, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    painter.drawPolyline(mark, 3);
}

inline QIcon checkIcon()
{
    QIcon icon;
    for (const auto ratio : IconScales) {
        QPixmap image(qRound(16 * ratio), qRound(16 * ratio));
        image.setDevicePixelRatio(ratio);
        image.fill(Qt::transparent);
        QPainter painter(&image);
        drawCheck(painter, QPointF(8, 8), Jade.darker(120));
        painter.end();
        icon.addPixmap(image);
    }
    return icon;
}

inline void drawDropChevron(QPainter &painter, QPointF center, const QColor &ink, bool expanded = false)
{
    const qreal shoulder = expanded ? 1.5 : -1.5;
    const QPointF chevron[] = {center + QPointF(-3.5, shoulder), center + QPointF(0, -shoulder),
                               center + QPointF(3.5, shoulder)};
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setPen(QPen(ink, 1.55, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    painter.drawPolyline(chevron, 3);
}

inline QIcon dropChevronIcon()
{
    QIcon icon;
    for (const qreal ratio : IconScales) {
        for (const auto state : {QIcon::Off, QIcon::On}) {
            QPixmap image(qRound(16 * ratio), qRound(16 * ratio));
            image.setDevicePixelRatio(ratio);
            image.fill(Qt::transparent);
            QPainter painter(&image);
            drawDropChevron(painter, QPointF(8, 8), Ink, state == QIcon::On);
            painter.end();
            icon.addPixmap(image, QIcon::Normal, state);
        }
    }
    return icon;
}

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
