#include "board_canvas.h"
#include "ui_language.h"

#include "board_export.h"
#include "desktop_pen_switch.h"
#include "dialog_style.h"
#include "pen_settings.h"

#include <QApplication>
#include <QActionEvent>
#include <QActionGroup>
#include <QButtonGroup>
#include <QCloseEvent>
#include <QDateTime>
#include <QDir>
#include <QElapsedTimer>
#include <QFileDialog>
#include <QFileInfo>
#include <QFrame>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QIcon>
#include <QKeyEvent>
#include <QLabel>
#include <QLinearGradient>
#include <QMenu>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPixmap>
#include <QSaveFile>
#include <QScreen>
#include <QScrollArea>
#include <QScrollBar>
#include <QScopeGuard>
#include <QSettings>
#include <QShortcut>
#include <QSignalBlocker>
#include <QSlider>
#include <QSpinBox>
#include <QStackedWidget>
#include <QStyleOptionSlider>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>
#include <QWidgetAction>
#include <QWindow>

#include <windows.h>
#include <dwmapi.h>

#include <array>
#include <map>
#include <memory>
#include <span>
#include <utility>

namespace canvasfabric {
namespace {

constexpr int RestoreCursorHotkey = 11;
constexpr int ToolMenuRadius = 17;
constexpr int MenuGap = 6;
constexpr int PenTraceDurationMs = 30000;
constexpr qsizetype PenTraceLineLimit = 6000;
QString startPenTraceText() { return uiText("记录笔输入（30 秒）"); }
const QColor WhiteBoard(252, 253, 252);
const QColor BlackBoard(23, 30, 33);
const QString ShelfStyle = QStringLiteral(
    "QLabel { color: #2a425b; }"
    "QToolButton, QLabel#shelfGrip, QLabel#shelfStatus { color: #263f5a; "
        "background: rgba(255,255,255,174); border: 1px solid rgba(129,151,176,100); border-radius: 12px; }"
    "QFrame#shelf[singleDock=\"true\"] QToolButton, QFrame#shelf[singleDock=\"true\"] QLabel#shelfGrip, "
        "QFrame#shelf[singleDock=\"true\"] QLabel#shelfStatus { background: transparent; border-color: transparent; }"
    "QToolButton { padding: 4px; }"
    "QToolButton:hover, QFrame#shelf[singleDock=\"true\"] QToolButton:hover "
        "{ background: rgba(235,244,255,192); border-color: #c9daf0; }"
    "QToolButton:checked, QFrame#shelf[singleDock=\"true\"] QToolButton:checked "
        "{ color: #125182; background: rgba(213,233,254,195); border-color: #9bbfe7; font-weight: 600; }"
    "QToolButton:pressed, QFrame#shelf[singleDock=\"true\"] QToolButton:pressed "
        "{ background: rgba(210,229,251,210); border-color: #8eb6df; }"
    "QToolButton:disabled, QFrame#shelf[singleDock=\"true\"] QToolButton:disabled { color: #738297; }"
    "QToolButton#shelfExit { color: #9c3543; }"
    "QToolButton#shelfExit:hover, QFrame#shelf[singleDock=\"true\"] QToolButton#shelfExit:hover "
        "{ background: rgba(255,240,241,192); border-color: #efc3c9; }"
    "QLabel#shelfGrip { color: #6983a0; font-size: 18px; }"
    "QLabel#shelfStatus { color: #4f6882; padding: 2px 7px; font-weight: 600; }"
    "QToolButton::menu-indicator { image: none; }");
const QString PageStyle = QStringLiteral(
    "QFrame#pages, QFrame#documentBadge { background: rgba(255,255,255,192); "
        "border: 1px solid #dce6f0; border-radius: 16px; }"
    "QLabel { color: #314e6b; }"
    "QToolButton { background: transparent; border: 1px solid transparent; border-radius: 9px; padding: 2px; }"
    "QToolButton:hover { background: #eef4fc; border-color: #d6e4f3; }"
    "QToolButton:pressed { background: #dbe9f9; }"
    "QToolButton#appendPage { background: #eaf2ff; border-color: #d9e8fb; }"
    "QToolButton#appendPage:hover { background: #dceaff; border-color: #b9d2f0; }");
const QString ToolOptionsStyle = QStringLiteral(
    "QMenu#toolOptions { background: transparent; color: #263f5a; "
        "border: 1px solid rgba(195,211,228,211); border-radius: 17px; padding: 9px; }"
    "QMenu#toolOptions::item { background: transparent; padding: 6px 23px 6px 13px; margin: 1px 3px; "
        "min-width: 154px; border: 1px solid transparent; border-radius: 10px; }"
    "QMenu#toolOptions::item:selected { color: #124c82; background: rgba(211,232,252,172); border-color: #b8d2ee; }"
    "QMenu#toolOptions::separator { height: 1px; background: rgba(161,184,208,112); margin: 5px 11px; }"
    "QToolButton[colorSwatch=\"true\"] { background: rgba(244,249,255,73); border: 1px solid rgba(187,207,227,160); "
        "border-radius: 11px; padding: 3px; }"
    "QToolButton[colorSwatch=\"true\"]:hover, QToolButton[colorSwatch=\"true\"]:focus "
        "{ background: rgba(225,239,255,160); border-color: #a8c5e5; }"
    "QToolButton[colorSwatch=\"true\"]:checked { background: rgba(216,234,255,174); border: 1px solid #86b1de; }"
    "QToolButton[colorSwatch=\"true\"]:pressed { background: rgba(203,223,247,198); }"
    "QLabel#paletteLabel, QLabel#menuSection { color: #3d5f80; font-weight: 600; }"
    "QLabel#menuSection { padding: 7px 13px 3px; }"
    "QToolButton#optionEntry { text-align: left; padding: 6px 12px; color: #263f5a; "
        "background: transparent; border: 1px solid transparent; border-radius: 10px; }"
    "QToolButton#optionEntry:hover, QToolButton#optionEntry:checked, QToolButton#optionEntry:focus "
        "{ color: #124c82; background: rgba(211,232,252,172); border-color: #b8d2ee; }"
    "QFrame#optionPanel { background: rgba(241,248,255,137); border: 1px solid #c2d5e9; border-radius: 12px; }"
    "QFrame#optionPanel QLabel { color: #304b69; }"
    "QFrame#optionPanel QSpinBox, QFrame#optionPanel QToolButton { color: #263f5a; padding: 4px 8px; "
        "background: rgba(255,255,255,174); border: 1px solid #c6d8e9; border-radius: 8px; }"
    "QFrame#optionPanel QToolButton:hover, QFrame#optionPanel QToolButton:checked "
        "{ background: #dfedfc; border-color: #a5c8ec; }"
    "QFrame#optionPanel QToolButton#applyOption { color: white; background: #326da5; border-color: #326da5; }"
    "QFrame#optionPanel QToolButton#applyOption:hover { background: #23588b; }"
    "QFrame#optionPanel QSlider::groove:horizontal { background: #c4d7eb; height: 4px; border-radius: 2px; }"
    "QFrame#optionPanel QSlider::handle:horizontal { background: #3c7ab6; border: 1px solid white; "
        "border-radius: 7px; width: 14px; margin: -5px 0; }");

enum class ToolGroup { Draw, Erase, Select, Standalone };
enum class ShelfSymbol {
    Board, Screen, Hand, Pen, Laser, Cursor, Eraser, PointEraser, Selection, Lasso, Line, Rectangle, Ellipse, Text,
    Undo, Redo, File, Folder, Save, SaveAs, Screenshot, Export, Trash, Clear, Settings, Exit,
    Width, Palette, Switch, Pressure, Record, Fit, Previous, Next, Add
};

QIcon shelfIcon(ShelfSymbol symbol)
{
    QIcon icon;
    for (const qreal scale : {1.0, 1.5, 2.0, 3.0}) {
        QPixmap image(qRound(24 * scale), qRound(24 * scale));
        image.setDevicePixelRatio(scale);
        image.fill(Qt::transparent);
        QPainter painter(&image);
        painter.setRenderHint(QPainter::Antialiasing);
        const bool destructive = symbol == ShelfSymbol::Exit || symbol == ShelfSymbol::Clear || symbol == ShelfSymbol::Trash;
        const QColor ink = destructive ? QColor(156, 53, 67) : QColor(36, 67, 101);
        painter.setPen(QPen(ink, 1.65, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        const auto line = [&painter](std::initializer_list<QPointF> points) {
            painter.drawPolyline(points.begin(), static_cast<int>(points.size()));
        };
        switch (symbol) {
        case ShelfSymbol::Board:
            painter.drawRoundedRect(QRectF(3, 4, 18, 12.5), 2, 2);
            line({{8, 21}, {10, 17}, {14, 17}, {16, 21}});
            line({{11, 13}, {15, 9}});
            break;
        case ShelfSymbol::Screen:
            painter.drawRoundedRect(QRectF(3, 4, 18, 13), 2, 2);
            line({{12, 17}, {12, 21}});
            line({{8, 21}, {16, 21}});
            line({{14, 13}, {17, 10}});
            break;
        case ShelfSymbol::Hand: {
            QPainterPath hand(QPointF(8, 13));
            hand.lineTo(8, 6);
            hand.cubicTo(8, 3.5, 11, 3.5, 11, 6);
            hand.lineTo(11, 11);
            hand.lineTo(16, 9.5);
            hand.cubicTo(19, 9, 20, 10, 19.5, 13);
            hand.lineTo(18, 18);
            hand.cubicTo(17.5, 20, 16, 21, 14, 21);
            hand.lineTo(11, 21);
            hand.cubicTo(8.5, 21, 7, 18.5, 4, 15);
            hand.cubicTo(3, 13.5, 4.5, 11.5, 6, 12.5);
            hand.lineTo(8, 14);
            painter.drawPath(hand);
            break;
        }
        case ShelfSymbol::Pen:
            line({{4, 20}, {5.5, 14.5}, {17, 3}, {21, 7}, {9.5, 18.5}, {4, 20}});
            line({{14.5, 5.5}, {18.5, 9.5}});
            break;
        case ShelfSymbol::Laser:
            line({{5, 20}, {4, 18}, {13, 9}, {16, 12}, {7, 21}, {5, 20}});
            painter.setPen(QPen(DefaultLaserColor, 1.4, Qt::SolidLine, Qt::RoundCap));
            painter.drawEllipse(QPointF(17, 7), 1.6, 1.6);
            line({{17, 3}, {17, 2}});
            line({{21, 7}, {22, 7}});
            line({{20, 4}, {21, 3}});
            break;
        case ShelfSymbol::Cursor:
            line({{5, 3}, {19, 14}, {13.5, 14.5}, {16, 20}, {13, 21}, {10, 15.5}, {6, 19}, {5, 3}});
            break;
        case ShelfSymbol::Eraser:
            line({{9, 20}, {3, 14}, {13, 4}, {20, 11}, {11, 20}, {9, 20}});
            line({{7, 10}, {14, 17}});
            line({{11, 20}, {21, 20}});
            break;
        case ShelfSymbol::PointEraser:
            painter.drawEllipse(QPointF(12, 12), 6.5, 6.5);
            line({{12, 8.5}, {12, 15.5}});
            line({{8.5, 12}, {15.5, 12}});
            break;
        case ShelfSymbol::Selection: {
            QPen outline = painter.pen();
            outline.setStyle(Qt::DashLine);
            painter.setPen(outline);
            painter.drawRoundedRect(QRectF(4, 4, 16, 16), 2, 2);
            break;
        }
        case ShelfSymbol::Lasso: {
            QPainterPath loop(QPointF(9, 20));
            loop.cubicTo(4, 20, 2, 17, 4.5, 15);
            loop.cubicTo(9, 12, 17, 19, 20, 13);
            loop.cubicTo(25, 3, 4, 2, 4, 11);
            loop.cubicTo(4, 16, 14, 17, 13, 20);
            painter.drawPath(loop);
            break;
        }
        case ShelfSymbol::Line:
            line({{5, 19}, {19, 5}});
            break;
        case ShelfSymbol::Rectangle:
            painter.drawRect(QRectF(4, 6, 16, 12));
            break;
        case ShelfSymbol::Ellipse:
            painter.drawEllipse(QRectF(4, 6, 16, 12));
            break;
        case ShelfSymbol::Undo:
        case ShelfSymbol::Redo: {
            if (symbol == ShelfSymbol::Redo) {
                painter.translate(24, 0);
                painter.scale(-1, 1);
            }
            line({{9, 5}, {4, 10}, {9, 15}});
            QPainterPath arrow(QPointF(4, 10));
            arrow.lineTo(15, 10);
            arrow.cubicTo(22, 10, 22, 19, 15, 19);
            painter.drawPath(arrow);
            break;
        }
        case ShelfSymbol::File:
            line({{6, 3}, {14, 3}, {19, 8}, {19, 21}, {6, 21}, {6, 3}});
            line({{14, 3}, {14, 8}, {19, 8}});
            line({{9, 12}, {16, 12}});
            line({{9, 16}, {16, 16}});
            break;
        case ShelfSymbol::Folder:
            line({{3, 19}, {3, 6}, {10, 6}, {12, 8}, {21, 8}, {20, 19}, {3, 19}});
            line({{3, 19}, {7, 12}, {20, 12}});
            break;
        case ShelfSymbol::Save:
        case ShelfSymbol::SaveAs:
            line({{4, 4}, {17, 4}, {20, 7}, {20, 20}, {4, 20}, {4, 4}});
            line({{8, 4}, {8, 9}, {15, 9}, {15, 4}});
            line({{7.5, 20}, {7.5, 14}, {16.5, 14}, {16.5, 20}});
            if (symbol == ShelfSymbol::SaveAs) {
                painter.fillRect(QRectF(13, 13, 9, 9), Qt::white);
                line({{14, 17.5}, {21, 17.5}});
                line({{17.5, 14}, {17.5, 21}});
            }
            break;
        case ShelfSymbol::Screenshot:
            line({{4, 8}, {7.5, 8}, {9, 5.5}, {15, 5.5}, {16.5, 8}, {20, 8}, {20, 19}, {4, 19}, {4, 8}});
            painter.drawEllipse(QPointF(12, 13), 3.2, 3.2);
            break;
        case ShelfSymbol::Export:
            line({{11, 4}, {5, 4}, {5, 20}, {17, 20}, {17, 15}});
            line({{11, 11}, {21, 11}, {17, 7}});
            line({{21, 11}, {17, 15}});
            break;
        case ShelfSymbol::Trash:
            line({{4, 6}, {20, 6}});
            line({{9, 6}, {9, 4}, {15, 4}, {15, 6}});
            line({{6, 6}, {7, 20}, {17, 20}, {18, 6}});
            line({{10, 10}, {10, 16}});
            line({{14, 10}, {14, 16}});
            break;
        case ShelfSymbol::Clear:
            painter.drawRoundedRect(QRectF(4, 4, 16, 16), 2, 2);
            line({{9, 9}, {15, 15}});
            line({{9, 15}, {15, 9}});
            break;
        case ShelfSymbol::Settings:
            for (const auto [y, x] : {std::pair{5., 9.}, std::pair{12., 15.}, std::pair{19., 10.}}) {
                line({{4, y}, {x - 2, y}});
                line({{x + 2, y}, {20, y}});
                painter.drawEllipse(QPointF(x, y), 2, 2);
            }
            break;
        case ShelfSymbol::Exit:
            line({{12, 4}, {5, 4}, {5, 20}, {12, 20}});
            line({{9, 12}, {21, 12}});
            line({{17, 8}, {21, 12}, {17, 16}});
            break;
        case ShelfSymbol::Width:
            for (const auto [y, width] : {std::pair{6., 1.2}, std::pair{12., 2.}, std::pair{18., 2.8}}) {
                painter.setPen(QPen(ink, width, Qt::SolidLine, Qt::RoundCap));
                line({{5, y}, {19, y}});
            }
            break;
        case ShelfSymbol::Text:
            line({{4, 7}, {4, 4}, {20, 4}, {20, 7}});
            line({{12, 4}, {12, 20}});
            line({{8, 20}, {16, 20}});
            break;
        case ShelfSymbol::Palette:
            painter.drawEllipse(QPointF(12, 12), 8, 8);
            painter.setBrush(ink);
            for (const QPointF spot : {QPointF(8, 10), QPointF(12, 7.5), QPointF(16, 10), QPointF(10, 15)})
                painter.drawEllipse(spot, 0.7, 0.7);
            break;
        case ShelfSymbol::Switch:
            line({{4, 8}, {20, 8}, {16, 4}});
            line({{20, 16}, {4, 16}, {8, 20}});
            break;
        case ShelfSymbol::Pressure:
            line({{3, 14}, {7, 14}, {10, 7}, {13, 18}, {16, 11}, {21, 11}});
            break;
        case ShelfSymbol::Record:
            painter.drawEllipse(QPointF(12, 12), 8, 8);
            painter.setBrush(ink);
            painter.drawEllipse(QPointF(12, 12), 3.2, 3.2);
            break;
        case ShelfSymbol::Fit:
            line({{4, 9}, {4, 4}, {9, 4}});
            line({{15, 4}, {20, 4}, {20, 9}});
            line({{20, 15}, {20, 20}, {15, 20}});
            line({{9, 20}, {4, 20}, {4, 15}});
            break;
        case ShelfSymbol::Previous:
            line({{14, 6}, {8, 12}, {14, 18}});
            break;
        case ShelfSymbol::Next:
            line({{10, 6}, {16, 12}, {10, 18}});
            break;
        case ShelfSymbol::Add:
            line({{5, 12}, {19, 12}});
            line({{12, 5}, {12, 19}});
            break;
        }
        painter.end();
        icon.addPixmap(image);
    }
    return icon;
}

ShelfSymbol toolSymbol(Tool tool)
{
    switch (tool) {
    case Tool::Pen: return ShelfSymbol::Pen;
    case Tool::Laser: return ShelfSymbol::Laser;
    case Tool::Line: return ShelfSymbol::Line;
    case Tool::Rectangle: return ShelfSymbol::Rectangle;
    case Tool::Ellipse: return ShelfSymbol::Ellipse;
    case Tool::WholeEraser: return ShelfSymbol::Eraser;
    case Tool::PointEraser: return ShelfSymbol::PointEraser;
    case Tool::RectangleSelection: return ShelfSymbol::Selection;
    case Tool::Lasso: return ShelfSymbol::Lasso;
    case Tool::Cursor: return ShelfSymbol::Cursor;
    case Tool::Text: return ShelfSymbol::Text;
    }
    return ShelfSymbol::Cursor;
}

ToolGroup toolGroup(Tool tool)
{
    switch (tool) {
    case Tool::Pen:
    case Tool::Laser:
    case Tool::Line:
    case Tool::Rectangle:
    case Tool::Ellipse: return ToolGroup::Draw;
    case Tool::WholeEraser:
    case Tool::PointEraser: return ToolGroup::Erase;
    case Tool::RectangleSelection:
    case Tool::Lasso: return ToolGroup::Select;
    case Tool::Cursor:
    case Tool::Text: return ToolGroup::Standalone;
    }
    return ToolGroup::Standalone;
}

QIcon swatchIcon(const QColor &color)
{
    QPixmap swatch(18, 18);
    swatch.fill(Qt::transparent);
    QPainter painter(&swatch);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setPen(QColor(90, 107, 107));
    painter.setBrush(color);
    painter.drawEllipse(QRectF(2, 2, 14, 14));
    painter.end();
    return QIcon(swatch);
}

QIcon backgroundIcon(const QColor &color, qreal ratio)
{
    const QSize size(126, 55);
    QPixmap preview(qRound(size.width() * ratio), qRound(size.height() * ratio));
    preview.setDevicePixelRatio(ratio);
    preview.fill(Qt::transparent);
    QPainter painter(&preview);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setPen(QColor(106, 130, 154, 95));
    painter.setBrush(color);
    painter.drawRoundedRect(QRectF(0.5, 0.5, 125, 54), 10, 10);
    const auto ink = color.lightness() < 100 ? QColor(236, 243, 248) : QColor(39, 65, 92);
    painter.setPen(QPen(ink, 2.1, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    QPainterPath stroke(QPointF(37, 35));
    stroke.cubicTo(55, 12, 70, 16, 62, 29);
    stroke.cubicTo(54, 44, 76, 38, 89, 23);
    painter.drawPath(stroke);
    painter.end();
    return QIcon(preview);
}

void addMenuSection(QMenu &menu, const QString &name)
{
    auto *section = new QWidgetAction(&menu);
    auto *label = new QLabel(name, &menu);
    label->setObjectName(QStringLiteral("menuSection"));
    section->setDefaultWidget(label);
    menu.addAction(section);
}

QRect globalBounds(const QWidget &widget)
{
    return QRect(widget.mapToGlobal(QPoint()), widget.size());
}

std::array<QRect, 4> menuSpaceAround(const QRect &workArea, const QRect &obstacle)
{
    const int x = workArea.left();
    const int y = workArea.top();
    const int endX = x + workArea.width();
    const int endY = y + workArea.height();
    const int right = qBound(x, obstacle.right() + MenuGap + 1, endX);
    const int left = qBound(x, obstacle.left() - MenuGap, endX);
    const int above = qBound(y, obstacle.top() - MenuGap, endY);
    const int below = qBound(y, obstacle.bottom() + MenuGap + 1, endY);
    return {
        QRect(right, y, endX - right, workArea.height()), QRect(x, y, left - x, workArea.height()),
        QRect(x, y, workArea.width(), above - y), QRect(x, below, workArea.width(), endY - below)
    };
}

std::optional<QPoint> fitMenu(const QRect &area, QSize size, QPoint anchor)
{
    if (area.width() < size.width() || area.height() < size.height())
        return std::nullopt;
    return QPoint(qBound(area.left(), anchor.x(), area.right() - size.width() + 1),
                  qBound(area.top(), anchor.y(), area.bottom() - size.height() + 1));
}

std::optional<QPoint> placeSideMenu(const QRect &workArea, const QRect &toolbar, const QRect &root,
                                   QSize size, int rowTop)
{
    const auto rootSpace = menuSpaceAround(workArea, root);
    const auto toolbarSpace = menuSpaceAround(workArea, toolbar);
    const QPoint anchors[] = {
        {rootSpace[0].left(), rowTop}, {rootSpace[1].right() - size.width() + 1, rowTop},
        {root.left(), rootSpace[2].bottom() - size.height() + 1}, {root.left(), rootSpace[3].top()}
    };
    std::optional<QPoint> best;
    int bestDistance = 0;
    for (int side = 0; side < 4; ++side) {
        if (side == 2 && best)
            break;
        for (const auto &clearArea : toolbarSpace) {
            const auto point = fitMenu(rootSpace[side].intersected(clearArea), size, anchors[side]);
            if (!point)
                continue;
            const QPoint offset = *point - anchors[side];
            const int distance = side < 2 ? 2 * qAbs(offset.x()) + qAbs(offset.y()) : offset.manhattanLength();
            if (!best || distance < bestDistance) {
                best = point;
                bestDistance = distance;
            }
        }
    }
    return best;
}

QSize fitSideMenuSize(const QRect &workArea, const QRect &toolbar, const QRect &root, QSize requested)
{
    QSize best;
    int bestArea = 0;
    for (const auto &rootSide : menuSpaceAround(workArea, root)) {
        for (const auto &toolbarSide : menuSpaceAround(workArea, toolbar)) {
            const auto area = rootSide.intersected(toolbarSide);
            if (area.width() < 96 || area.height() < 52)
                continue;
            const auto size = requested.boundedTo(area.size());
            if (const int pixels = size.width() * size.height(); pixels > bestArea) {
                best = size;
                bestArea = pixels;
            }
        }
    }
    return best;
}

void openToolOptions(QToolButton &button, QMenu &menu)
{
    const auto origin = button.mapToGlobal(QPoint());
    const auto size = menu.sizeHint();
    const auto *screen = button.screen();
    if (!screen) {
        menu.popup(origin - QPoint(0, size.height() + MenuGap));
        return;
    }

    const auto available = screen->availableGeometry();
    const auto toolbar = globalBounds(*button.window());
    const auto space = menuSpaceAround(available, toolbar);
    const QPoint anchors[] = {
        {space[0].left(), origin.y()}, {space[1].right() - size.width() + 1, origin.y()},
        {origin.x(), space[2].bottom() - size.height() + 1}, {origin.x(), space[3].top()}
    };
    for (const int side : {2, 3, 0, 1}) {
        if (const auto position = fitMenu(space[side], size, anchors[side])) {
            menu.popup(*position);
            return;
        }
    }
    const int y = space[2].height() >= space[3].height() ? anchors[2].y() : anchors[3].y();
    menu.popup(QPoint(qBound(available.left(), origin.x(), qMax(available.left(), available.right() - size.width() + 1)),
                      qBound(available.top(), y, qMax(available.top(), available.bottom() - size.height() + 1))));
}

QLabel *createPenPoint(QWidget *parent, const QString &name)
{
    auto *point = new QLabel(parent);
    point->setObjectName(name);
    point->setAttribute(Qt::WA_TransparentForMouseEvents);
    point->setFixedSize(8, 8);
    point->setStyleSheet(QStringLiteral("background: #17383b; border: 2px solid white; border-radius: 4px;"));
    point->hide();
    return point;
}

void movePenPoint(QLabel &indicator, QPointF position)
{
    indicator.move(position.toPoint() - QPoint(4, 4));
    if (indicator.isHidden()) {
        indicator.raise();
        indicator.show();
    }
}

class ColorPlane final : public QWidget {
public:
    explicit ColorPlane(QWidget *parent = nullptr) : QWidget(parent) { setFixedHeight(116); }

    std::function<void(QColor)> picked;

    void showColor(const QColor &color, int hue)
    {
        hue_ = hue;
        saturation_ = color.hsvSaturationF();
        value_ = color.valueF();
        update();
    }

    void pick(QPointF point)
    {
        saturation_ = std::clamp(point.x() / qMax(1, width() - 1), 0.0, 1.0);
        value_ = 1 - std::clamp(point.y() / qMax(1, height() - 1), 0.0, 1.0);
        update();
        if (picked)
            picked(QColor::fromHsvF(hue_ / 360.0, saturation_, value_));
    }

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        QPainterPath clip;
        clip.addRoundedRect(QRectF(rect()), 7, 7);
        painter.setClipPath(clip);
        QLinearGradient saturation(0, 0, width(), 0);
        saturation.setColorAt(0, Qt::white);
        saturation.setColorAt(1, QColor::fromHsv(hue_, 255, 255));
        painter.fillRect(rect(), saturation);
        QLinearGradient value(0, 0, 0, height());
        value.setColorAt(0, QColor(0, 0, 0, 0));
        value.setColorAt(1, Qt::black);
        painter.fillRect(rect(), value);
        const QPointF mark(std::clamp(saturation_ * width(), 5.0, width() - 5.0),
                           std::clamp((1 - value_) * height(), 5.0, height() - 5.0));
        painter.setPen(QPen(Qt::black, 3));
        painter.drawEllipse(mark, 5, 5);
        painter.setPen(QPen(Qt::white, 1.4));
        painter.drawEllipse(mark, 5, 5);
    }

    void mousePressEvent(QMouseEvent *event) override
    {
        if (event->button() == Qt::LeftButton)
            pick(event->position());
    }

    void mouseMoveEvent(QMouseEvent *event) override
    {
        if (event->buttons().testFlag(Qt::LeftButton))
            pick(event->position());
    }

private:
    int hue_ = 0;
    qreal saturation_ = 0;
    qreal value_ = 1;
};

class ShelfMenu;

class SideOptionsMenu final : public QMenu {
public:
    explicit SideOptionsMenu(ShelfMenu *root, QWidget *content);

    QSize measurePanel()
    {
        ensurePolished();
        auto *content = scroll_->widget();
        content->ensurePolished();
        if (auto *layout = content->layout())
            layout->activate();
        setPanelSize(content->sizeHint().expandedTo(content->minimumSizeHint()).expandedTo(content->minimumSize()));
        return sizeHint();
    }

    void shrinkPanel(QSize reduction)
    {
        setPanelSize(scroll_->size() - reduction);
    }

    ShelfMenu *root;
    QLabel *penPoint;

protected:
    void showEvent(QShowEvent *event) override
    {
        if (graphicsEffect())
            setGraphicsEffect(nullptr);
        QMenu::showEvent(event);
    }

private:
    void setPanelSize(QSize size)
    {
        scroll_->setFixedSize(size);
        QActionEvent change(QEvent::ActionChanged, actions().constFirst());
        QCoreApplication::sendEvent(this, &change);
    }

    QScrollArea *scroll_;
};

class ShelfMenu final : public QMenu {
public:
    ShelfMenu(PenInput &input, QToolButton *owner) : QMenu(owner), input_(input), opener_(owner)
    {
        setWindowFlag(Qt::FramelessWindowHint);
        setAttribute(Qt::WA_TranslucentBackground);
        setObjectName(QStringLiteral("toolOptions"));
        setStyleSheet(ToolOptionsStyle);
        penPoint_ = createPenPoint(this, QStringLiteral("menuPenPointer"));
        connect(this, &QMenu::aboutToShow, this, [this] {
            qApp->installEventFilter(this);
            input_.attach(*this, [this](const PenSample &sample) { receivePen(sample); }, {}, true,
                [this] { QTimer::singleShot(0, this, [this] { hide(); }); });
        });
        connect(this, &QMenu::aboutToHide, this, [this] {
            qApp->removeEventFilter(this);
            panelMousePress_ = false;
            closePanel();
            clearPenPress();
            clearPenFeedback();
            input_.detach(*this);
        });
    }

    ~ShelfMenu() override
    {
        outsidePen = {};
        restoreCursors = {};
        input_.detach(*this);
    }

    std::function<void(std::optional<QPointF>)> outsidePen;
    std::function<void()> restoreCursors;
    std::function<bool(QPointF)> penOnGrip;
    std::function<void()> gripClick;

    static ShelfMenu *rootPopup(QWidget *popup)
    {
        if (auto *child = dynamic_cast<SideOptionsMenu *>(popup))
            return child->root;
        return dynamic_cast<ShelfMenu *>(popup);
    }

    QWidgetAction *addPanelEntry(const QIcon &icon, const QString &title, QWidget *panel,
                                 std::function<void()> reset = {})
    {
        auto *entry = new QToolButton;
        entry->setObjectName(QStringLiteral("optionEntry"));
        entry->setText(title + QStringLiteral("  ›"));
        entry->setIcon(icon);
        entry->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
        entry->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        entry->setCheckable(true);
        auto *row = new QWidgetAction(this);
        row->setDefaultWidget(entry);
        addAction(row);
        connect(row, &QAction::visibleChanged, entry, [row, entry] { entry->setVisible(row->isVisible()); });

        auto *details = new SideOptionsMenu(this, panel);
        connect(details, &QMenu::aboutToHide, this, [this, details] {
            input_.detach(*details);
            details->penPoint->hide();
            details->unsetCursor();
            if (panel_ == details) {
                panel_ = nullptr;
                std::exchange(panelEntry_, nullptr)->setChecked(false);
                clearPenPress();
            }
        });
        connect(entry, &QToolButton::clicked, this, [this, entry, details, reset = std::move(reset)] {
            if (panel_) {
                closePanel();
                return;
            }
            if (reset)
                reset();
            const auto available = opener_->screen()->availableGeometry();
            const auto toolbar = globalBounds(*opener_->window());
            const auto root = geometry();
            const auto size = details->measurePanel();
            const int rowTop = entry->mapToGlobal(QPoint()).y();
            auto position = placeSideMenu(available, toolbar, root, size, rowTop);
            if (!position) {
                const auto fitted = fitSideMenuSize(available, toolbar, root, size);
                if (!fitted.isEmpty()) {
                    details->shrinkPanel(size - fitted);
                    position = placeSideMenu(available, toolbar, root, details->sizeHint(), rowTop);
                }
            }
            if (!position) {
                entry->setChecked(false);
                return;
            }
            panel_ = details;
            panelEntry_ = entry;
            setActiveAction(nullptr);
            details->popup(*position);
            input_.attach(*details, [this](const PenSample &sample) { receivePen(sample); }, {}, true,
                [this] { QTimer::singleShot(0, this, [this] { hide(); }); });
        });
        return row;
    }

    void closePanel()
    {
        if (!panel_)
            return;
        auto *details = std::exchange(panel_, nullptr);
        std::exchange(panelEntry_, nullptr)->setChecked(false);
        clearPenPress();
        details->hide();
    }

    bool receivePen(const PenSample &sample, const QWidget *shelf = nullptr)
    {
        if (!isVisible() || (shelf && (!opener_ || opener_->window() != shelf)))
            return false;
        if (sample.historical && sample.phase == PenPhase::Hover)
            return true;
        if (sample.phase == PenPhase::Cancel) {
            if (pressedPointer_ == sample.pointer || closingPointer_ == sample.pointer)
                clearPenPress();
            clearPenFeedback();
            return true;
        }
        const auto local = localPenPosition(*this, sample.screenPixels);
        const auto panelLocal = panel_ ? localPenPosition(*panel_, sample.screenPixels) : QPointF{};
        const bool insidePanel = panel_ && QRectF(panel_->rect()).contains(panelLocal);
        const bool insideRoot = QRectF(rect()).contains(local);
        const bool inside = insideRoot || insidePanel;
        penPointActive_ = true;
        if (cursor().shape() != Qt::BlankCursor)
            setCursor(Qt::BlankCursor);
        if (insideRoot)
            movePenPoint(*penPoint_, local);
        else
            penPoint_->hide();
        if (panel_) {
            panel_->setCursor(Qt::BlankCursor);
            if (insidePanel)
                movePenPoint(*panel_->penPoint, panelLocal);
            else
                panel_->penPoint->hide();
        }
        if (outsidePen)
            outsidePen(inside ? std::nullopt : std::optional<QPointF>{sample.screenPixels});

        if (closingPointer_ && closingPointer_ == sample.pointer) {
            if (sample.phase == PenPhase::Up) {
                closingPointer_ = 0;
                if (!inside) {
                    const bool clickedGrip = penGripPress_ && penOnGrip(sample.screenPixels);
                    QTimer::singleShot(0, this, [this, clickedGrip] {
                        hide();
                        if (clickedGrip && gripClick)
                            gripClick();
                    });
                } else if (penClosePanel_) {
                    QTimer::singleShot(0, this, [this] { closePanel(); });
                }
            } else if (penGripPress_ && !penOnGrip(sample.screenPixels)) {
                penGripPress_ = false;
            }
        } else if (!pressedPointer_ && !closingPointer_ && sample.phase == PenPhase::Down
                   && (!inside || (panel_ && insideRoot))) {
            closingPointer_ = sample.pointer;
            penClosePanel_ = inside;
            penGripPress_ = !inside && penOnGrip && penOnGrip(sample.screenPixels);
        } else {
            handleMenuItem(sample, insidePanel ? *static_cast<QWidget *>(panel_) : *this,
                           (insidePanel ? panelLocal : local).toPoint());
        }
        return true;
    }

protected:
    bool eventFilter(QObject *watched, QEvent *event) override
    {
        if (panel_ && event->type() == QEvent::MouseMove && rootPopup(QApplication::activePopupWidget()) == this)
            clearPenFeedback();
        if (panel_ && rootPopup(QApplication::activePopupWidget()) == this
            && (event->type() == QEvent::MouseButtonPress || event->type() == QEvent::MouseButtonRelease
                || event->type() == QEvent::MouseButtonDblClick)) {
            auto *target = qobject_cast<QWidget *>(watched);
            if (target) {
                const auto *mouse = static_cast<QMouseEvent *>(event);
                const auto point = mouse->globalPosition().toPoint();
                const bool onRoot = geometry().contains(point);
                const bool onPanel = panel_->geometry().contains(point);
                if (event->type() == QEvent::MouseButtonRelease && panelMousePress_) {
                    panelMousePress_ = false;
                    if (onRoot || onPanel)
                        closePanel();
                    else
                        hide();
                    return true;
                }
                if (event->type() != QEvent::MouseButtonRelease) {
                    clearPenFeedback();
                    if (!onPanel) {
                        if (onRoot) {
                            panelMousePress_ = true;
                        } else {
                            panel_->setAttribute(Qt::WA_NoMouseReplay);
                            setAttribute(Qt::WA_NoMouseReplay);
                            hide();
                        }
                        return true;
                    }
                }
            }
        }
        return QMenu::eventFilter(watched, event);
    }

    void keyPressEvent(QKeyEvent *event) override
    {
        if (panel_ && event->key() == Qt::Key_Escape) {
            closePanel();
            event->accept();
            return;
        }
        QMenu::keyPressEvent(event);
    }

    void showEvent(QShowEvent *event) override
    {
        // The Windows menu shadow also darkens the area under a translucent panel.
        if (graphicsEffect())
            setGraphicsEffect(nullptr);
        QMenu::showEvent(event);
    }

    void paintEvent(QPaintEvent *event) override
    {
        {
            QPainter background(this);
            background.setCompositionMode(QPainter::CompositionMode_Source);
            background.fillRect(rect(), Qt::transparent);
            background.setRenderHint(QPainter::Antialiasing);
            background.setPen(Qt::NoPen);
            QLinearGradient wash(0, 0, 0, height());
            wash.setColorAt(0, QColor(255, 255, 255, 174));
            wash.setColorAt(1, QColor(243, 249, 255, 170));
            background.setBrush(wash);
            background.drawRoundedRect(QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), ToolMenuRadius, ToolMenuRadius);
            background.setCompositionMode(QPainter::CompositionMode_SourceOver);
            background.setBrush(QColor(211, 231, 253, 137));
            for (auto *action : actions()) {
                if (!action->isVisible() || !action->isCheckable() || !action->isChecked() || action == activeAction())
                    continue;
                const auto row = actionGeometry(action);
                if (!row.isEmpty())
                    background.drawRoundedRect(QRectF(row).adjusted(4, 2, -4, -2), 9, 9);
            }
        }
        QMenu::paintEvent(event);
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setPen(QPen(QColor(35, 103, 168), 1.5, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        for (auto *action : actions()) {
            if (!action->isCheckable() || !action->isChecked() || !action->isVisible())
                continue;
            const auto row = actionGeometry(action);
            if (row.isEmpty())
                continue;
            const QPointF corner(row.right() - 12, row.center().y());
            const QPointF mark[] = {corner + QPointF(-4, 0), corner + QPointF(-1, 3), corner + QPointF(5, -3)};
            painter.drawPolyline(mark, std::size(mark));
        }
    }

    void mouseMoveEvent(QMouseEvent *event) override
    {
        clearPenFeedback();
        QMenu::mouseMoveEvent(event);
    }

    void mousePressEvent(QMouseEvent *event) override
    {
        clearPenFeedback();
        QMenu::mousePressEvent(event);
    }

private:
    void clearPenFeedback()
    {
        if (!std::exchange(penPointActive_, false))
            return;
        penPoint_->hide();
        unsetCursor();
        if (panel_) {
            panel_->penPoint->hide();
            panel_->unsetCursor();
        }
        if (restoreCursors)
            restoreCursors();
    }

    void clearPenPress()
    {
        if (pressedButton_)
            pressedButton_->setDown(false);
        pressedButton_.clear();
        pressedSlider_.clear();
        pressedColorPlane_.clear();
        pressed_.clear();
        pressedPointer_ = 0;
        closingPointer_ = 0;
        penGripPress_ = false;
    }

    void handleMenuItem(const PenSample &sample, QWidget &surface, QPoint point)
    {
        auto *child = surface.childAt(point);
        if (auto *color = dynamic_cast<ColorPlane *>(child); color && sample.phase == PenPhase::Down && !pressedPointer_) {
            pressedColorPlane_ = color;
            pressedPointer_ = sample.pointer;
        }
        if (pressedColorPlane_ && pressedPointer_ == sample.pointer) {
            pressedColorPlane_->pick(pressedColorPlane_->mapFromGlobal(surface.mapToGlobal(point)));
            if (sample.phase == PenPhase::Up)
                clearPenPress();
            return;
        }
        auto *slider = qobject_cast<QAbstractSlider *>(child);
        if (slider && slider->isEnabled() && sample.phase == PenPhase::Down && !pressedPointer_) {
            pressedSlider_ = slider;
            pressedPointer_ = sample.pointer;
        }
        if (pressedSlider_ && pressedPointer_ == sample.pointer) {
            slider = pressedSlider_;
            const auto local = slider->mapFromGlobal(surface.mapToGlobal(point));
            QStyleOptionSlider style;
            style.initFrom(slider);
            style.orientation = slider->orientation();
            const bool horizontal = slider->orientation() == Qt::Horizontal;
            const auto metric = qobject_cast<QScrollBar *>(slider) ? QStyle::PM_ScrollBarExtent : QStyle::PM_SliderLength;
            const int handle = slider->style()->pixelMetric(metric, &style, slider);
            const int span = horizontal ? slider->width() : slider->height();
            slider->setValue(QStyle::sliderValueFromPosition(slider->minimum(), slider->maximum(),
                (horizontal ? local.x() : local.y()) - handle / 2, qMax(1, span - handle)));
            if (sample.phase == PenPhase::Up)
                clearPenPress();
            return;
        }
        auto *button = qobject_cast<QToolButton *>(child);
        if (button && !button->isEnabled())
            button = nullptr;
        auto *action = &surface == this ? actionAt(point) : nullptr;
        if (action && (!action->isEnabled() || action->isSeparator() || qobject_cast<QWidgetAction *>(action)))
            action = nullptr;
        setActiveAction(action);
        if (sample.phase == PenPhase::Down && !pressedPointer_ && (action || button)) {
            pressed_ = action;
            pressedButton_ = button;
            pressedPointer_ = sample.pointer;
        }
        if (pressedPointer_ != sample.pointer)
            return;
        if (pressedButton_)
            pressedButton_->setDown(pressedButton_ == button && sample.phase != PenPhase::Up);
        if (sample.phase == PenPhase::Up) {
            const auto pressedAction = pressed_;
            const auto pressedButton = pressedButton_;
            clearPenPress();
            if (pressedButton && pressedButton == button) {
                QTimer::singleShot(0, this, [this, pressedButton] {
                    if (isVisible() && pressedButton && pressedButton->isEnabled())
                        pressedButton->click();
                });
            } else if (pressedAction && pressedAction == action) {
                QTimer::singleShot(0, this, [this, pressedAction] {
                    if (!isVisible() || !pressedAction || !pressedAction->isEnabled())
                        return;
                    hide();
                    if (pressedAction)
                        pressedAction->trigger();
                });
            }
        }
    }

    PenInput &input_;
    QPointer<QToolButton> opener_;
    QLabel *penPoint_ = nullptr;
    bool penPointActive_ = false;
    QPointer<QAction> pressed_;
    QPointer<QToolButton> pressedButton_;
    QPointer<QAbstractSlider> pressedSlider_;
    QPointer<ColorPlane> pressedColorPlane_;
    quint32 pressedPointer_ = 0;
    quint32 closingPointer_ = 0;
    SideOptionsMenu *panel_ = nullptr;
    QToolButton *panelEntry_ = nullptr;
    bool panelMousePress_ = false;
    bool penClosePanel_ = false;
    bool penGripPress_ = false;
};

SideOptionsMenu::SideOptionsMenu(ShelfMenu *parent, QWidget *content)
    : QMenu(parent), root(parent), scroll_(new QScrollArea)
{
    setWindowFlag(Qt::FramelessWindowHint);
    setAttribute(Qt::WA_TranslucentBackground);
    setObjectName(QStringLiteral("sideOptions"));
    setStyleSheet(ToolOptionsStyle + QStringLiteral("QMenu#sideOptions { background: transparent; border: none; padding: 0; }"));
    scroll_->setFrameShape(QFrame::NoFrame);
    scroll_->setWidget(content);
    scroll_->setWidgetResizable(true);
    scroll_->viewport()->setAutoFillBackground(false);
    auto *action = new QWidgetAction(this);
    action->setDefaultWidget(scroll_);
    addAction(action);
    penPoint = createPenPoint(this, QStringLiteral("sideMenuPenPointer"));
}

class FloatingShelf final : public QFrame {
public:
    explicit FloatingShelf(PenInput &input, QWidget *owner = nullptr)
        : QFrame(owner, Qt::Tool | Qt::FramelessWindowHint | Qt::WindowDoesNotAcceptFocus
                             | (owner ? Qt::WindowFlags{} : Qt::WindowStaysOnTopHint)),
          input_(input)
    {
        setAttribute(Qt::WA_TranslucentBackground);
        setAttribute(Qt::WA_ShowWithoutActivating);
        penMarker_ = createPenPoint(this, QStringLiteral("shelfPenPointer"));
        input_.attach(*this, [this](const PenSample &sample) {
            if (nativePenSample)
                nativePenSample(sample);
            else
                penSample(sample, sample.local);
        }, {}, true);
    }

    ~FloatingShelf() override
    {
        nativePenSample = {};
        input_.detach(*this);
    }

    void setDragHandle(QLabel *handle) { dragHandle_ = handle; }

    bool penHitsGrip(QPointF screenPixels) const
    {
        return hitDragHandle(localPenPosition(*this, screenPixels));
    }

    void toggleCollapsed()
    {
        const auto position = frameGeometry().topLeft();
        collapsed_ = !collapsed_;
        dragHandle_->setText(collapsed_ ? QStringLiteral("›") : QStringLiteral("⠿"));
        dragHandle_->setAccessibleName(collapsed_ ? uiText("展开工具栏") : uiText("收起工具栏"));
        for (auto *widget : findChildren<QWidget *>(Qt::FindDirectChildrenOnly)) {
            if (widget != dragHandle_ && widget != penMarker_ && !widget->isWindow())
                widget->setVisible(!collapsed_);
        }
        moveShelf(position);
    }

    void setNativePenPresence(bool present)
    {
        nativePenPresent_ = present;
        updatePenCursor();
    }

    void clearPenTracking(bool keepSystemHidden = false)
    {
        nativePenPresent_ = keepSystemHidden;
        penMarker_->hide();
        updatePenCursor();
    }

    bool previewPopupPen(QPointF local)
    {
        const bool onTool = penControlAt(local) || hitDragHandle(local);
        if (onTool)
            movePenPoint(*penMarker_, local);
        else
            penMarker_->hide();
        updatePenCursor();
        return onTool;
    }

    bool penSample(const PenSample &sample, QPointF point)
    {
        if (auto *popup = QApplication::activePopupWidget()) {
            auto *menu = ShelfMenu::rootPopup(popup);
            return menu && menu->receivePen(sample, this);
        }
        if (sample.phase == PenPhase::Cancel) {
            penMarker_->hide();
            updatePenCursor();
            if (pressedPointer_ == sample.pointer)
                releasePenControl();
            if (dragPointer_ && dragPointer_ == sample.pointer)
                endDrag();
            return false;
        }
        if (dragPointer_ && dragPointer_ == sample.pointer) {
            if (sample.phase == PenPhase::Move) {
                dragTo(sample.screenPixels);
                const auto local = localPenPosition(*this, sample.screenPixels);
                if (hitDragHandle(local))
                    movePenPoint(*penMarker_, local);
                else
                    penMarker_->hide();
                updatePenCursor();
            } else if (sample.phase == PenPhase::Up) {
                finishDrag(point);
            }
            return true;
        }
        if (!isVisible() || QApplication::activeModalWidget())
            return false;

        auto *control = penControlAt(point);
        const bool onHandle = hitDragHandle(point);
        if (control || onHandle) {
            movePenPoint(*penMarker_, point);
        } else {
            penMarker_->hide();
        }
        updatePenCursor();
        if (pressedPointer_ == sample.pointer) {
            if (auto *button = qobject_cast<QAbstractButton *>(pressedControl_.data()))
                button->setDown(button == control && sample.phase != PenPhase::Up);
            if (sample.phase == PenPhase::Up) {
                const auto pressed = pressedControl_;
                releasePenControl();
                if (pressed && pressed == control) {
                    QTimer::singleShot(0, this, [pressed] {
                        if (!pressed || !pressed->isVisible() || !pressed->isEnabled())
                            return;
                        auto *tool = qobject_cast<QToolButton *>(pressed.data());
                        if (tool && tool->menu() && tool->popupMode() == QToolButton::InstantPopup)
                            tool->showMenu();
                        else if (auto *button = qobject_cast<QAbstractButton *>(pressed.data()))
                            button->click();
                    });
                }
            }
            return true;
        }
        if (!pressedPointer_ && !drag_ && sample.phase == PenPhase::Down) {
            if (onHandle && moveShelf) {
                dragPointer_ = sample.pointer;
                beginDrag(sample.screenPixels, devicePixelRatioF());
            } else if (control) {
                pressedControl_ = control;
                pressedPointer_ = sample.pointer;
                if (auto *button = qobject_cast<QAbstractButton *>(control))
                    button->setDown(true);
            }
        }
        return control || onHandle;
    }

    std::function<void()> restoreCursor;
    std::function<void()> closeShelf;
    std::function<void(QPoint)> moveShelf;
    std::function<void(const PenSample &)> nativePenSample;
    std::function<void()> nativeMouseActivity;
    std::function<void(HRAWINPUT)> rawInput;
    std::function<void(HANDLE)> removedInputDevice;
    bool dragging() const { return drag_.has_value(); }

protected:
    void paintEvent(QPaintEvent *event) override
    {
        QFrame::paintEvent(event);
        if (!parentWidget())
            return;

        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        const auto panel = QRectF(rect()).adjusted(4.5, 3.5, -4.5, -8.5);
        painter.setPen(Qt::NoPen);
        painter.setBrush(QColor(25, 56, 90, 8));
        painter.drawRoundedRect(panel.adjusted(-3, 1, 3, 6), 21, 21);
        painter.setBrush(QColor(25, 56, 90, 13));
        painter.drawRoundedRect(panel.adjusted(-1, 1, 1, 3), 19, 19);
        painter.setPen(QColor(209, 223, 237));
        painter.setBrush(QColor(255, 255, 255, 174));
        painter.drawRoundedRect(panel, 19, 19);
    }

    void hideEvent(QHideEvent *event) override
    {
        releasePenControl();
        endDrag();
        clearPenTracking();
        QFrame::hideEvent(event);
    }

    bool event(QEvent *event) override
    {
        if (event->type() == QEvent::UngrabMouse && !dragPointer_)
            endDrag();
        return QFrame::event(event);
    }

    bool nativeEvent(const QByteArray &type, void *message, qintptr *result) override
    {
        if (type == "windows_generic_MSG") {
            const auto &msg = *static_cast<MSG *>(message);
            if (msg.message == WM_INPUT && rawInput)
                rawInput(reinterpret_cast<HRAWINPUT>(msg.lParam));
            else if (msg.message == WM_INPUT_DEVICE_CHANGE && msg.wParam == GIDC_REMOVAL && removedInputDevice)
                removedInputDevice(reinterpret_cast<HANDLE>(msg.lParam));
            else if ((msg.message == WM_MOUSEMOVE || msg.message == WM_LBUTTONDOWN || msg.message == WM_RBUTTONDOWN)
                     && nativeMouseActivity)
                nativeMouseActivity();
            if (msg.message == WM_HOTKEY && msg.wParam == RestoreCursorHotkey) {
                if (restoreCursor)
                    restoreCursor();
                if (result)
                    *result = 0;
                return true;
            }
        }
        return QFrame::nativeEvent(type, message, result);
    }

    void closeEvent(QCloseEvent *event) override
    {
        if (closeShelf)
            closeShelf();
        event->accept();
    }

    void mousePressEvent(QMouseEvent *event) override
    {
        if (event->button() == Qt::LeftButton && moveShelf && !drag_ && !pressedPointer_
            && hitDragHandle(event->position())) {
            beginDrag(event->globalPosition(), 1);
            event->accept();
        } else {
            QFrame::mousePressEvent(event);
        }
    }

    void mouseMoveEvent(QMouseEvent *event) override
    {
        if (drag_ && !dragPointer_) {
            if (event->buttons().testFlag(Qt::LeftButton)) {
                dragTo(event->globalPosition());
                event->accept();
                return;
            }
            endDrag();
        }
        QFrame::mouseMoveEvent(event);
    }

    void mouseReleaseEvent(QMouseEvent *event) override
    {
        if (drag_ && !dragPointer_ && event->button() == Qt::LeftButton) {
            finishDrag(event->position());
            event->accept();
        } else {
            QFrame::mouseReleaseEvent(event);
        }
    }

private:
    struct Drag {
        QPointF startPointer;
        QPoint startShelf;
        qreal pixelsPerPoint;
        bool moved = false;
    };

    void updatePenCursor()
    {
        const auto shape = nativePenPresent_ || !penMarker_->isHidden() ? Qt::BlankCursor
            : drag_ && drag_->moved && !dragPointer_ ? Qt::ClosedHandCursor : Qt::ArrowCursor;
        if (cursor().shape() != shape)
            setCursor(shape);
    }

    bool hitDragHandle(QPointF point) const
    {
        return dragHandle_ && dragHandle_->isVisible() && QRectF(dragHandle_->geometry()).contains(point);
    }

    void beginDrag(QPointF position, qreal pixelsPerPoint)
    {
        drag_ = Drag{position, frameGeometry().topLeft(), pixelsPerPoint};
        updatePenCursor();
    }

    void dragTo(QPointF position)
    {
        const auto distance = (position - drag_->startPointer) / drag_->pixelsPerPoint;
        if (!drag_->moved && distance.manhattanLength() < QApplication::startDragDistance())
            return;
        drag_->moved = true;
        moveShelf(drag_->startShelf + distance.toPoint());
        updatePenCursor();
    }

    void finishDrag(QPointF local)
    {
        const bool clicked = !drag_->moved && hitDragHandle(local);
        endDrag();
        if (clicked)
            toggleCollapsed();
    }

    void endDrag()
    {
        drag_.reset();
        dragPointer_ = 0;
        updatePenCursor();
    }

    QWidget *penControlAt(QPointF point)
    {
        auto *child = childAt(point.toPoint());
        return child && child->isEnabled() && qobject_cast<QAbstractButton *>(child) ? child : nullptr;
    }

    void releasePenControl()
    {
        if (auto *button = qobject_cast<QAbstractButton *>(pressedControl_.data()))
            button->setDown(false);
        pressedControl_.clear();
        pressedPointer_ = 0;
    }

    PenInput &input_;
    QPointer<QWidget> pressedControl_;
    quint32 pressedPointer_ = 0;
    QPointer<QLabel> dragHandle_;
    QLabel *penMarker_ = nullptr;
    bool nativePenPresent_ = false;
    bool collapsed_ = false;
    std::optional<Drag> drag_;
    quint32 dragPointer_ = 0;
};

QPoint clampShelf(QPoint point, QSize size, QRect bounds)
{
    return QPoint(qBound(bounds.left(), point.x(), qMax(bounds.left(), bounds.right() - size.width() + 1)),
                  qBound(bounds.top(), point.y(), qMax(bounds.top(), bounds.bottom() - size.height() + 1)));
}

struct Shelf {
    FloatingShelf *frame = nullptr;
    QBoxLayout *layout = nullptr;
    QBoxLayout *actionsAndStatus = nullptr;
    QHBoxLayout *drawing = nullptr;
    QHBoxLayout *actions = nullptr;
    QHBoxLayout *details = nullptr;
    QToolButton *mode = nullptr;
    QToolButton *draw = nullptr;
    QToolButton *text = nullptr;
    QToolButton *cursor = nullptr;
    QToolButton *erase = nullptr;
    QToolButton *select = nullptr;
    QAction *customColor = nullptr;
    QList<QAction *> inkOptions;
    QStackedWidget *colorPalettes = nullptr;
    QAction *automatic = nullptr;
    QAction *penTrace = nullptr;
    QToolButton *undo = nullptr;
    QToolButton *redo = nullptr;
    QLabel *status = nullptr;
    ShelfMenu *settings = nullptr;
    QVBoxLayout *screens = nullptr;
};

class CanvasFabricWindow final : public QWidget {
public:
    explicit CanvasFabricWindow(PenInput &input)
        : input_(input), desktopPenSwitch_([this](bool pen) {
            if (!pen) {
                canvas().clearPenCursor();
                activeShelf().clearPenTracking();
            }
            if (onDesktop_ && desktop_ && desktopMode_ == InputMode::Pen && autoDesktopInput_
                && desktopTool_ != Tool::Text)
                chooseTool(pen ? desktopLastPenTool_ : Tool::Cursor);
        })
    {
        const QSettings settings;
        brushWidth_ = std::clamp(settings.value(QStringLiteral("brush/maximumWidth"), brushWidth_).toInt(), 1, 60);
        const QColor savedColor(settings.value(QStringLiteral("brush/customColor")).toString());
        if (savedColor.isValid())
            customColor_ = savedColor;
        const QColor savedLaserColor(settings.value(QStringLiteral("brush/laserColor")).toString());
        if (savedLaserColor.isValid())
            laserColor_ = savedLaserColor;
        setWindowFlags(Qt::Window | Qt::FramelessWindowHint);
        setWindowTitle(uiText("织墨白板[*]"));
        board_ = new BoardCanvas(input_, this);
        board_->trackPenPosition = [this](const PenSample &sample) {
            desktopPenSwitch_.penPosition(sample);
        };
        BoardDocument initial;
        initial.pages[0].background = WhiteBoard;
        board_->setDocument(std::move(initial));
        auto *boardToolbar = new FloatingShelf(input_, this);
        boardToolbar->setWindowTitle(uiText("白板工具栏"));
        boardToolbar->moveShelf = [this, boardToolbar](QPoint point) {
            boardShelfOffset_ = mapFromGlobal(point);
            positionBoardControls();
            boardShelfOffset_ = mapFromGlobal(boardToolbar->pos());
        };
        boardShelf_ = createShelf(boardToolbar, false);
        routePenToShelf(*board_, *boardToolbar);
        boardToolbar->nativePenSample = [this, boardToolbar](const PenSample &sample) {
            forwardShelfPen(*boardToolbar, board_, sample);
        };
        floating_ = std::make_unique<FloatingShelf>(input_);
        floating_->setWindowTitle(uiText("屏幕批注工具栏"));
        floating_->nativePenSample = [this](const PenSample &sample) {
            forwardShelfPen(*floating_, desktop_, sample);
        };
        desktopPenSwitch_.mouseOnToolbar = [this] {
            activeShelf().clearPenTracking();
            canvas().clearPenCursor();
        };
        for (auto *shelf : {boardToolbar, floating_.get()}) {
            shelf->nativeMouseActivity = [this, shelf] {
                if (!desktopPenSwitch_.active()) {
                    shelf->clearPenTracking();
                    canvas().clearPenCursor();
                }
            };
            shelf->rawInput = [this](HRAWINPUT value) { desktopPenSwitch_.receiveRawInput(value); };
            shelf->removedInputDevice = [this](HANDLE value) { desktopPenSwitch_.forgetDevice(value); };
        }
        floating_->restoreCursor = [this] {
            if (desktopMode_ == InputMode::Pen)
                autoDesktopInput_ = false;
            chooseTool(Tool::Cursor);
        };
        floating_->closeShelf = [this] { showBoard(); };
        floating_->moveShelf = [this](QPoint point) {
            if (auto *screen = selectedScreen()) {
                desktopShelfPositions_.insert(screen->name(), point);
                positionDesktopShelf();
                desktopShelfPositions_.insert(screen->name(), floating_->pos());
            }
        };
        desktopShelf_ = createShelf(floating_.get(), true);
        documentBadge_ = new QFrame(board_);
        documentBadge_->setObjectName(QStringLiteral("documentBadge"));
        documentBadge_->setStyleSheet(PageStyle);
        documentBadge_->setAttribute(Qt::WA_TransparentForMouseEvents);
        auto *documentRow = new QHBoxLayout(documentBadge_);
        documentRow->setContentsMargins(12, 8, 13, 8);
        documentRow->setSpacing(7);
        auto *documentIcon = new QLabel(documentBadge_);
        documentIcon->setPixmap(shelfIcon(ShelfSymbol::File).pixmap(QSize(19, 19), devicePixelRatioF()));
        documentRow->addWidget(documentIcon);
        documentTitle_ = new QLabel(documentBadge_);
        auto titleFont = documentTitle_->font();
        titleFont.setWeight(QFont::DemiBold);
        documentTitle_->setFont(titleFont);
        documentRow->addWidget(documentTitle_);
        pages_ = new QFrame(this);
        pages_->setObjectName(QStringLiteral("pages"));
        pages_->setStyleSheet(PageStyle);
        pages_->setAttribute(Qt::WA_NativeWindow);
        auto *row = new QHBoxLayout(pages_);
        row->setContentsMargins(6, 5, 6, 5);
        row->setSpacing(4);
        const auto addPageButton = [this, row](const QString &label, const QString &hint, ShelfSymbol symbol) {
            auto *item = new QToolButton(pages_);
            item->setText(label);
            item->setToolTip(hint);
            item->setAccessibleName(hint);
            item->setIcon(shelfIcon(symbol));
            item->setIconSize(QSize(19, 19));
            item->setToolButtonStyle(Qt::ToolButtonIconOnly);
            item->setFixedSize(34, 33);
            item->setFocusPolicy(Qt::NoFocus);
            row->addWidget(item);
            return item;
        };
        previous_ = addPageButton(QStringLiteral("‹"), uiText("上一页"), ShelfSymbol::Previous);
        pageNumber_ = new QLabel(pages_);
        pageNumber_->setAlignment(Qt::AlignCenter);
        pageNumber_->setMinimumWidth(46);
        row->addWidget(pageNumber_);
        next_ = addPageButton(QStringLiteral("›"), uiText("下一页"), ShelfSymbol::Next);
        auto *append = addPageButton(QStringLiteral("＋"), uiText("新增板页"), ShelfSymbol::Add);
        append->setObjectName(QStringLiteral("appendPage"));
        connect(append, &QToolButton::clicked, this, [this] { board_->appendPage(); });
        connect(previous_, &QToolButton::clicked, this, [this] { board_->setPageIndex(board_->pageIndex() - 1); });
        connect(next_, &QToolButton::clicked, this, [this] { board_->setPageIndex(board_->pageIndex() + 1); });
        connect(new QShortcut(QKeySequence::Save, this), &QShortcut::activated, this, [this] { saveProject(); });
        connect(new QShortcut(QKeySequence::Open, this), &QShortcut::activated, this, [this] { openProject(); });
        connect(qApp, &QGuiApplication::screenAdded, this, [this] { refreshScreens(); });
        connect(qApp, &QGuiApplication::screenRemoved, this, [this] { refreshScreens(); });
        connect(qApp, &QCoreApplication::aboutToQuit, this, [this] {
            savePenTrace();
            releaseDesktop();
        });
        penTraceTimer_.setSingleShot(true);
        connect(&penTraceTimer_, &QTimer::timeout, this, [this] { savePenTrace(); });
        board_->changed = [this] { updateControls(); };
        refreshScreens();
        applyBrush();
        updateControls();
    }

    ~CanvasFabricWindow() override
    {
        input_.setDiagnosticHandler({});
        desktopPenSwitch_.setRawDiagnostic({});
        releaseDesktop();
        board_->changed = {};
        board_->penToolbar = {};
        desktopCanvases_.clear();
    }

    void initialize()
    {
        showFullScreen();
        positionBoardControls();
        boardShelf_.frame->show();
        board_->connectNativeInput(true);
        board_->setFocus();
        if (desktopPenSwitch_.start(reinterpret_cast<HWND>(boardShelf_.frame->winId()), DesktopPenSwitch::Scene::Whiteboard))
            desktopPenSwitch_.setOverlay(reinterpret_cast<HWND>(board_->winId()), true);
    }

protected:
    void resizeEvent(QResizeEvent *event) override
    {
        QWidget::resizeEvent(event);
        if (pages_) {
            board_->setGeometry(rect());
            positionBoardControls();
        }
    }

    void closeEvent(QCloseEvent *event) override
    {
        if (!discardOrSave()) {
            event->ignore();
            return;
        }
        savePenTrace();
        releaseDesktop();
        boardShelf_.frame->hide();
        event->accept();
        QCoreApplication::quit();
    }

private:
    QWidget *createColorPalette(QMenu &menu, const QString &title, const QString &objectName,
                                std::span<const std::pair<QColor, QString>> colors,
                                std::function<QColor()> selected, std::function<void(const QColor &)> choose)
    {
        auto *panel = new QWidget;
        auto *grid = new QGridLayout(panel);
        grid->setContentsMargins(8, 3, 8, 5);
        grid->setSpacing(5);
        const int columns = colors.size() == 6 ? 3 : 4;
        if (!title.isEmpty()) {
            auto *label = new QLabel(title, panel);
            label->setObjectName(QStringLiteral("paletteLabel"));
            grid->addWidget(label, 0, 0, 1, columns);
        }
        const int firstRow = grid->count();
        const auto metrics = panel->fontMetrics();
        const QSize swatchSize(std::max(44, metrics.horizontalAdvance(uiText("深灰")) + 12),
                               std::max(46, metrics.height() + 27));
        for (int index = 0; index < static_cast<int>(colors.size()); ++index) {
            const auto &[color, name] = colors[index];
            auto *swatch = new QToolButton(panel);
            swatch->setObjectName(objectName);
            swatch->setProperty("colorSwatch", true);
            swatch->setAccessibleName(name);
            swatch->setText(name);
            swatch->setCheckable(true);
            swatch->setIcon(swatchIcon(color));
            swatch->setIconSize(QSize(18, 18));
            swatch->setToolButtonStyle(Qt::ToolButtonTextUnderIcon);
            swatch->setFixedSize(swatchSize);
            grid->addWidget(swatch, firstRow + index / columns, index % columns);
            connect(&menu, &QMenu::aboutToShow, swatch, [selected, swatch, color] {
                swatch->setChecked(selected() == color);
            });
            connect(swatch, &QToolButton::clicked, &menu, [choose, popup = &menu, color] {
                popup->hide();
                choose(color);
            });
        }
        return panel;
    }

    Shelf createShelf(FloatingShelf *frame, bool desktop)
    {
        Shelf shelf;
        shelf.frame = frame;
        frame->setObjectName(QStringLiteral("shelf"));
        frame->setProperty("singleDock", !desktop);
        frame->setStyleSheet(ShelfStyle);
        auto *layout = new QBoxLayout(QBoxLayout::LeftToRight, frame);
        layout->setContentsMargins(desktop ? QMargins() : QMargins(12, 10, 12, 14));
        auto *actionsAndStatus = new QBoxLayout(QBoxLayout::LeftToRight);
        auto *drawing = new QHBoxLayout;
        auto *actions = new QHBoxLayout;
        for (auto *row : std::array<QBoxLayout *, 4>{layout, actionsAndStatus, drawing, actions}) {
            row->setSpacing(3);
            row->setAlignment(Qt::AlignLeft | Qt::AlignTop);
        }
        layout->setSpacing(8);
        actionsAndStatus->setSpacing(8);
        actionsAndStatus->addLayout(actions);
        layout->addLayout(drawing);
        layout->addLayout(actionsAndStatus);
        shelf.layout = layout;
        shelf.actionsAndStatus = actionsAndStatus;
        shelf.drawing = drawing;
        shelf.actions = actions;
        const auto metrics = frame->fontMetrics();
        const int tileWidth = std::max(62, metrics.horizontalAdvance(uiText("矩形框选 ▾")) + 14);
        const int tileHeight = std::max(56, metrics.height() + 33);
        auto *grip = new QLabel(QStringLiteral("⠿"), frame);
        grip->setObjectName(QStringLiteral("shelfGrip"));
        grip->setAlignment(Qt::AlignCenter);
        grip->setFixedSize(25, tileHeight);
        grip->setAccessibleName(uiText("收起工具栏"));
        grip->setAttribute(Qt::WA_TransparentForMouseEvents);
        frame->setDragHandle(grip);
        frame->setAccessibleName(uiText("单击收起或展开，按住拖动工具栏"));
        drawing->addWidget(grip);
        const auto addButton = [frame, tileWidth, tileHeight](QHBoxLayout *row, const QString &label, ShelfSymbol symbol) {
            auto *item = new QToolButton(frame);
            item->setText(label);
            item->setIcon(shelfIcon(symbol));
            item->setIconSize(QSize(24, 24));
            item->setToolButtonStyle(Qt::ToolButtonTextUnderIcon);
            item->setFixedSize(tileWidth, tileHeight);
            item->setFocusPolicy(Qt::NoFocus);
            row->addWidget(item);
            return item;
        };
        const auto drawingButton = [drawing, &addButton](const QString &label, ShelfSymbol symbol) {
            return addButton(drawing, label, symbol);
        };
        const auto actionButton = [actions, &addButton](const QString &label, ShelfSymbol symbol) {
            return addButton(actions, label, symbol);
        };
        const auto createMenu = [this, frame](QToolButton *button) {
            auto *menu = new ShelfMenu(input_, button);
            menu->penOnGrip = [frame](QPointF screen) { return frame->penHitsGrip(screen); };
            menu->gripClick = [frame] { frame->toggleCollapsed(); };
            menu->outsidePen = [this](std::optional<QPointF> screen) {
                auto &surface = canvas();
                auto &toolbar = activeShelf();
                if (!screen) {
                    toolbar.clearPenTracking(true);
                    surface.clearPenCursor(true);
                    return;
                }
                toolbar.setNativePenPresence(true);
                if (toolbar.previewPopupPen(localPenPosition(toolbar, *screen)))
                    surface.clearPenCursor(true);
                else
                    surface.previewPopupPen(localPenPosition(surface, *screen));
            };
            menu->restoreCursors = [this] {
                canvas().clearPenCursor();
                activeShelf().clearPenTracking();
            };
            connect(menu, &QMenu::aboutToShow, this, [this] {
                canvas().clearPenCursor();
                activeShelf().clearPenTracking();
            });
            return menu;
        };
        const auto instantMenu = [&createMenu](QToolButton *button) {
            auto *menu = createMenu(button);
            button->setMenu(menu);
            button->setPopupMode(QToolButton::InstantPopup);
            return menu;
        };
        auto *scene = drawingButton(desktop ? uiText("返回白板") : uiText("屏幕批注"),
                                    desktop ? ShelfSymbol::Board : ShelfSymbol::Screen);
        connect(scene, &QToolButton::clicked, this, [this, desktop] { desktop ? showBoard() : showDesktop(); });
        shelf.mode = drawingButton(uiText("手模式 ▾"), ShelfSymbol::Hand);
        auto *modes = instantMenu(shelf.mode);
        auto *handMode = modes->addAction(shelfIcon(ShelfSymbol::Hand), uiText("手模式"),
                                          this, [this] { chooseMode(InputMode::Hand); });
        auto *penMode = modes->addAction(shelfIcon(ShelfSymbol::Pen), uiText("笔模式"),
                                         this, [this] { chooseMode(InputMode::Pen); });
        auto *modeChoices = new QActionGroup(modes);
        handMode->setCheckable(true);
        penMode->setCheckable(true);
        modeChoices->addAction(handMode);
        modeChoices->addAction(penMode);
        connect(modes, &QMenu::aboutToShow, this, [this, desktop, handMode, penMode] {
            (InputMode::Hand == (desktop ? desktopMode_ : boardMode_) ? handMode : penMode)->setChecked(true);
        });
        if (desktop) {
            modes->addSeparator();
            shelf.automatic = modes->addAction(shelfIcon(ShelfSymbol::Switch), uiText("按设备自动切换"));
            shelf.automatic->setCheckable(true);
            connect(shelf.automatic, &QAction::triggered, this, [this](bool checked) {
                autoDesktopInput_ = checked;
                if (desktop_)
                    updateDesktopCapture();
                updateControls();
            });
        }
        const auto toolMenu = [&](QToolButton *button, ToolGroup group, std::initializer_list<Tool> tools) {
            auto *menu = createMenu(button);
            button->setCheckable(true);
            auto *variants = new QActionGroup(menu);
            for (const auto tool : tools) {
                auto *action = menu->addAction(shelfIcon(toolSymbol(tool)), toolName(tool),
                                               this, [this, tool] { chooseTool(tool); });
                action->setCheckable(true);
                action->setData(static_cast<int>(tool));
                variants->addAction(action);
            }
            connect(button, &QToolButton::clicked, this, [this, button, menu, group] {
                if (toolGroup(canvas().selectedTool()) != group) {
                    chooseTool(rememberedTool(group));
                    return;
                }
                button->setChecked(true);
                openToolOptions(*button, *menu);
            });
            connect(menu, &QMenu::aboutToShow, this, [this, variants] {
                const auto selected = static_cast<int>(canvas().selectedTool());
                for (auto *action : variants->actions())
                    action->setChecked(action->data().toInt() == selected);
            });
            return menu;
        };
        if (desktop) {
            shelf.cursor = drawingButton(uiText("光标"), ShelfSymbol::Cursor);
            shelf.cursor->setToolTip(uiText("操作原窗口（Ctrl+Alt+Shift+F9 恢复光标）"));
            shelf.cursor->setCheckable(true);
            connect(shelf.cursor, &QToolButton::clicked, this, [this] { chooseTool(Tool::Cursor); });
        }
        shelf.draw = drawingButton(uiText("画笔 ▾"), ShelfSymbol::Pen);
        auto *draw = toolMenu(shelf.draw, ToolGroup::Draw, {Tool::Pen, Tool::Line, Tool::Rectangle, Tool::Ellipse, Tool::Laser});
        draw->addSeparator();
        auto *brushWidthAction = addWidthPanel(*draw, false);
        shelf.text = drawingButton(toolName(Tool::Text), toolSymbol(Tool::Text));
        shelf.text->setCheckable(true);
        shelf.text->setToolTip(uiText("拖动创建文本框，单击插入或编辑文本"));
        connect(shelf.text, &QToolButton::clicked, this, [this] { chooseTool(Tool::Text); });
        shelf.erase = drawingButton(uiText("橡皮 ▾"), ShelfSymbol::Eraser);
        auto *erase = toolMenu(shelf.erase, ToolGroup::Erase, {Tool::WholeEraser, Tool::PointEraser});
        erase->addSeparator();
        addWidthPanel(*erase, true);
        erase->addSeparator();
        erase->addAction(shelfIcon(ShelfSymbol::Clear), desktop ? uiText("清空屏幕批注") : uiText("清空当前板页"),
                         this, [this] { canvas().clearPage(); });
        shelf.select = drawingButton(uiText("框选 ▾"), ShelfSymbol::Selection);
        toolMenu(shelf.select, ToolGroup::Select, {Tool::RectangleSelection, Tool::Lasso});
        auto *paletteDivider = draw->addSeparator();
        auto *paletteAction = new QWidgetAction(draw);
        shelf.colorPalettes = new QStackedWidget;
        paletteAction->setDefaultWidget(shelf.colorPalettes);
        draw->addAction(paletteAction);
        const std::array<std::pair<QColor, QString>, 8> inkColors{{
            {QColor(35, 48, 62), uiText("深灰")}, {QColor(249, 250, 251), uiText("白色")},
            {QColor(222, 36, 59), uiText("红色")}, {QColor(19, 106, 195), uiText("蓝色")},
            {QColor(0, 142, 100), uiText("绿色")}, {QColor(242, 167, 38), uiText("黄色")},
            {QColor(147, 82, 201), uiText("紫色")}, {QColor(233, 104, 48), uiText("橙色")}
        }};
        auto *inkPalette = createColorPalette(*draw, {}, QStringLiteral("paletteSwatch"), inkColors,
            [this] { return canvas().hasSelection() ? QColor{} : canvas().swatch(); },
            [this](const QColor &color) { canvas().setSwatch(color); });
        shelf.colorPalettes->addWidget(inkPalette);
        auto *customDivider = draw->addSeparator();
        shelf.customColor = draw->addAction(swatchIcon(customColor_), uiText("使用自定义色"),
                                            this, [this] { canvas().setSwatch(customColor_); });
        shelf.customColor->setData(customColor_);
        auto *editColor = addColorPanel(*draw);
        shelf.inkOptions = {brushWidthAction, paletteDivider, customDivider, shelf.customColor, editColor};
        const std::array<std::pair<QColor, QString>, 6> laserColors{{
            {DefaultLaserColor, uiText("红色")}, {QColor(22, 26, 35), uiText("黑色")},
            {QColor(42, 111, 230), uiText("蓝色")}, {QColor(0, 151, 104), uiText("绿色")},
            {QColor(139, 70, 217), uiText("紫色")}, {QColor(229, 155, 14), uiText("黄色")}
        }};
        auto *laserPalette = createColorPalette(*draw, uiText("激光颜色"), QStringLiteral("laserSwatch"), laserColors,
            [this] { return laserColor_; }, [this](const QColor &color) {
                laserColor_ = color;
                QSettings().setValue(QStringLiteral("brush/laserColor"), color.name());
                applyBrush();
            });
        shelf.colorPalettes->addWidget(laserPalette);
        shelf.undo = actionButton(uiText("撤销"), ShelfSymbol::Undo);
        shelf.redo = actionButton(uiText("重做"), ShelfSymbol::Redo);
        connect(shelf.undo, &QToolButton::clicked, this, [this] { canvas().undo(); });
        connect(shelf.redo, &QToolButton::clicked, this, [this] { canvas().redo(); });
        auto *files = instantMenu(actionButton(uiText("文件 ▾"), ShelfSymbol::File));
        if (!desktop) {
            addMenuSection(*files, uiText("工程"));
            files->addAction(shelfIcon(ShelfSymbol::Folder), uiText("打开工程…"), this, [this] { openProject(); });
            files->addAction(shelfIcon(ShelfSymbol::Save), uiText("保存工程"), this, [this] { saveProject(); });
            files->addAction(shelfIcon(ShelfSymbol::SaveAs), uiText("工程另存为…"), this, [this] { saveProject(true); });
            files->addSeparator();
            addMenuSection(*files, uiText("导出"));
        }
        files->addAction(shelfIcon(ShelfSymbol::Screenshot), uiText("截图保存 PNG…"), this, [this] {
            QTimer::singleShot(0, this, [this] { screenshot(); });
        });
        files->addAction(shelfIcon(ShelfSymbol::Export), uiText("导出单页 PDF…"), this, [this] {
            QTimer::singleShot(0, this, [this] { exportPdf(); });
        });
        if (!desktop) {
            files->addSeparator();
            auto *removePage = files->addAction(shelfIcon(ShelfSymbol::Trash), uiText("删除当前板页"),
                                                this, [this] { board_->deletePage(); });
            connect(files, &QMenu::aboutToShow, removePage, [this, removePage] {
                removePage->setEnabled(board_->document().pages.size() > 1);
            });
        }
        auto *settings = instantMenu(actionButton(uiText("设置 ▾"), ShelfSymbol::Settings));
        shelf.settings = settings;
        if (!desktop) {
            addMenuSection(*settings, uiText("白板外观"));
            addBackgroundPanel(*settings);
            settings->addAction(shelfIcon(ShelfSymbol::Fit), uiText("复位视图"), this, [this] { board_->resetView(); });
        } else {
            shelf.screens = createOptionPanel();
            settings->addPanelEntry(shelfIcon(ShelfSymbol::Screen), uiText("批注显示器"), shelf.screens->parentWidget());
        }
        settings->addSeparator();
        addMenuSection(*settings, uiText("画笔与输入"));
        addWidthPanel(*settings, false);
        settings->addAction(shelfIcon(ShelfSymbol::Pressure), uiText("压感试写和侧键绑定…"), this, [this] {
            if (onDesktop_)
                chooseTool(Tool::Cursor);
            showPenSettings(input_, activeWindow(), [this] { applyBrush(); });
            canvas().resetPenState();
        });
        shelf.penTrace = settings->addAction(shelfIcon(ShelfSymbol::Record), startPenTraceText(), this, [this] { togglePenTrace(); });
        if (!desktop) {
            shelf.details = new QHBoxLayout;
            actionsAndStatus->addLayout(shelf.details);
            shelf.status = new QLabel(frame);
            shelf.status->setObjectName(QStringLiteral("shelfStatus"));
            shelf.status->setAlignment(Qt::AlignCenter);
            shelf.status->setFixedSize(std::max(60, metrics.horizontalAdvance(QStringLiteral("1000%")) + 16), tileHeight);
            shelf.details->addWidget(shelf.status);
        }
        auto *exit = actionButton(uiText("退出"), ShelfSymbol::Exit);
        exit->setObjectName(QStringLiteral("shelfExit"));
        connect(exit, &QToolButton::clicked, this, [this] { close(); });
        return shelf;
    }

    BoardCanvas &canvas() const { return onDesktop_ && desktop_ ? *desktop_ : *board_; }
    FloatingShelf &activeShelf() const
    {
        return onDesktop_ ? *floating_ : *static_cast<FloatingShelf *>(boardShelf_.frame);
    }
    QWidget *activeWindow() { return onDesktop_ ? static_cast<QWidget *>(desktopShelf_.frame) : this; }

    void togglePenTrace()
    {
        if (input_.diagnosticsEnabled()) {
            savePenTrace();
            return;
        }
        penTraceLines_ = {uiText("CanvasFabric 笔输入记录 · %1")
                              .arg(QDateTime::currentDateTime().toString(Qt::ISODateWithMs))};
        penTraceClock_.start();
        auto append = [this](const QString &line) {
            if (penTraceLines_.size() < PenTraceLineLimit)
                penTraceLines_.append(QStringLiteral("%1 ms  %2").arg(penTraceClock_.elapsed()).arg(line));
        };
        input_.setDiagnosticHandler(append);
        desktopPenSwitch_.setRawDiagnostic(std::move(append));
        boardShelf_.penTrace->setText(uiText("结束记录并保存笔输入"));
        desktopShelf_.penTrace->setText(boardShelf_.penTrace->text());
        penTraceTimer_.start(PenTraceDurationMs);
    }

    void savePenTrace()
    {
        if (!input_.diagnosticsEnabled())
            return;
        penTraceTimer_.stop();
        input_.setDiagnosticHandler({});
        desktopPenSwitch_.setRawDiagnostic({});
        boardShelf_.penTrace->setText(startPenTraceText());
        desktopShelf_.penTrace->setText(startPenTraceText());
        if (penTraceLines_.size() == PenTraceLineLimit)
            penTraceLines_.append(uiText("已达到记录上限。"));
        const auto stamp = QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd-HHmmss-zzz"));
        const auto path = QDir(QCoreApplication::applicationDirPath())
            .filePath(uiText("CanvasFabric-笔输入-%1.txt").arg(stamp));
        QSaveFile file(path);
        const auto traceBytes = QByteArray("\xef\xbb\xbf") + penTraceLines_.join(QLatin1Char('\n')).toUtf8() + '\n';
        if (!file.open(QIODevice::WriteOnly) || file.write(traceBytes) != traceBytes.size() || !file.commit())
            QMessageBox::warning(activeWindow(), uiText("笔输入记录保存失败"), file.errorString());
        penTraceLines_.clear();
    }

    static void routePenToShelf(BoardCanvas &surface, FloatingShelf &shelf)
    {
        surface.penToolbar = [&shelf](const PenSample &sample) {
            return shelf.penSample(sample, localPenPosition(shelf, sample.screenPixels));
        };
    }

    void forwardShelfPen(FloatingShelf &shelf, BoardCanvas *surface, const PenSample &sample)
    {
        if (!sample.historical)
            shelf.setNativePenPresence(sample.phase != PenPhase::Cancel);
        desktopPenSwitch_.penOnToolbar(reinterpret_cast<HWND>(shelf.winId()), sample);
        if (!surface) {
            shelf.penSample(sample, sample.local);
            return;
        }
        auto translated = sample;
        translated.local = localPenPosition(*surface, sample.screenPixels);
        surface->penFromToolbar(translated);
    }

    void updateControls()
    {
        auto &shelf = onDesktop_ ? desktopShelf_ : boardShelf_;
        shelf.undo->setEnabled(canvas().canUndo());
        shelf.redo->setEnabled(canvas().canRedo());
        const bool hand = (onDesktop_ ? desktopMode_ : boardMode_) == InputMode::Hand;
        const auto modeLabel = hand ? uiText("手模式 ▾") : uiText("笔模式 ▾");
        if (shelf.mode->text() != modeLabel) {
            shelf.mode->setText(modeLabel);
            shelf.mode->setIcon(shelfIcon(hand ? ShelfSymbol::Hand : ShelfSymbol::Pen));
        }
        if (onDesktop_) {
            shelf.cursor->setChecked(desktopTool_ == Tool::Cursor);
            shelf.automatic->setEnabled(desktopMode_ == InputMode::Pen);
            shelf.automatic->setChecked(autoDesktopInput_ && desktopMode_ == InputMode::Pen);
        }
        const auto selected = canvas().selectedTool();
        shelf.text->setChecked(selected == Tool::Text);
        const auto updateToolButton = [this, selected](QToolButton *button, ToolGroup group) {
            const bool active = toolGroup(selected) == group;
            button->setChecked(active);
            const auto tool = active ? selected : rememberedTool(group);
            const auto label = toolName(tool) + QStringLiteral(" ▾");
            if (button->text() != label) {
                button->setText(label);
                button->setIcon(shelfIcon(toolSymbol(tool)));
                button->setToolTip(tool == Tool::Laser ? uiText("停笔约 1.5 秒后淡出") : QString{});
            }
        };
        updateToolButton(shelf.draw, ToolGroup::Draw);
        shelf.erase->setChecked(toolGroup(selected) == ToolGroup::Erase);
        updateToolButton(shelf.select, ToolGroup::Select);
        const bool laser = selected == Tool::Laser;
        const int palette = laser ? 1 : 0;
        if (shelf.colorPalettes->currentIndex() != palette) {
            shelf.colorPalettes->setCurrentIndex(palette);
            for (auto *entry : std::as_const(shelf.inkOptions))
                entry->setVisible(!laser);
        }
        if (shelf.customColor->data().value<QColor>() != customColor_) {
            shelf.customColor->setData(customColor_);
            shelf.customColor->setIcon(swatchIcon(customColor_));
        }
        if (!onDesktop_) {
            const auto visibleTool = toolName(canvas().visibleTool());
            shelf.status->setText(QStringLiteral("%1%").arg(qRound(board_->zoomPercent())));
            shelf.status->setToolTip(visibleTool + u'\n' + canvas().pressureStatus() + uiText("\n按住鼠标中键拖动画布"));
            const auto count = board_->document().pages.size();
            pageNumber_->setText(QStringLiteral("%1 / %2").arg(board_->pageIndex() + 1).arg(count));
            previous_->setEnabled(board_->pageIndex() > 0);
            next_->setEnabled(board_->pageIndex() + 1 < count);
            const bool modified = board_->modified();
            setWindowModified(modified);
            auto title = projectPath_.isEmpty() ? uiText("未命名白板") : QFileInfo(projectPath_).completeBaseName();
            if (modified)
                title += QStringLiteral(" *");
            const auto visibleTitle = documentTitle_->fontMetrics().elidedText(title, Qt::ElideMiddle, 240);
            if (documentTitle_->text() != visibleTitle) {
                documentTitle_->setText(visibleTitle);
                documentTitle_->setAccessibleName(title);
                documentBadge_->adjustSize();
            }
        }
        if (onDesktop_)
            positionDesktopShelf();
        else
            positionBoardControls();
    }

    void positionBoardControls()
    {
        auto *shelf = boardShelf_.frame;
        if (!shelf->dragging())
            sizeShelf(boardShelf_, width());
        pages_->adjustSize();
        const QRect area(mapToGlobal(QPoint()), size());
        const QPoint defaultPoint(area.center().x() - shelf->width() / 2, area.bottom() - shelf->height() - 18);
        const auto wanted = boardShelfOffset_ ? mapToGlobal(*boardShelfOffset_) : defaultPoint;
        const auto topLeft = clampShelf(wanted, shelf->size(), area);
        shelf->move(topLeft);
        const int pageInset = 20;
        const int pageBaseline = 18 + qMax(0, (shelf->height() - pages_->height()) / 2);
        QPoint pagePosition(qMax(0, width() - pages_->width() - pageInset), qMax(0, height() - pages_->height() - pageBaseline));
        if (QRect(mapToGlobal(pagePosition), pages_->size()).intersects(QRect(topLeft, shelf->size()))) {
            const int toolbarTop = mapFromGlobal(topLeft).y();
            pagePosition.setY(qMax(0, toolbarTop - pages_->height() - 10));
        }
        pages_->move(pagePosition);
        pages_->raise();
        documentBadge_->move(pageInset, 18);
        documentBadge_->raise();
    }

    void positionDesktopShelf()
    {
        auto *screen = selectedScreen();
        if (!screen || !floating_->isVisible())
            return;
        const auto area = screen->availableGeometry();
        if (!floating_->dragging())
            sizeShelf(desktopShelf_, area.width());
        const QPoint defaultPoint(area.center().x() - floating_->width() / 2, area.bottom() - floating_->height() - 18);
        floating_->move(clampShelf(desktopShelfPositions_.value(screen->name(), defaultPoint), floating_->size(), area));
        if (!floating_->dragging())
            floating_->raise();
    }

    static void sizeShelf(const Shelf &shelf, int availableWidth)
    {
        const int detailsWidth = shelf.details && !shelf.details->isEmpty()
            ? shelf.details->sizeHint().width() + shelf.actionsAndStatus->spacing() : 0;
        const int actionsWidth = shelf.actions->sizeHint().width() + detailsWidth;
        const int totalWidth = shelf.drawing->sizeHint().width() + actionsWidth + shelf.layout->spacing();
        const auto margins = shelf.layout->contentsMargins();
        const int rowWidth = availableWidth - margins.left() - margins.right();
        shelf.actionsAndStatus->setDirection(actionsWidth <= rowWidth ? QBoxLayout::LeftToRight : QBoxLayout::TopToBottom);
        shelf.layout->setDirection(totalWidth <= rowWidth ? QBoxLayout::LeftToRight : QBoxLayout::TopToBottom);
        shelf.layout->activate();
        shelf.frame->resize(shelf.layout->sizeHint());
    }

    void chooseMode(InputMode mode)
    {
        if (onDesktop_) {
            desktopMode_ = mode;
            canvas().setMode(mode);
            chooseTool(mode == InputMode::Hand
                ? (desktopTool_ == Tool::Cursor ? Tool::Pen : desktopTool_)
                : Tool::Cursor);
            return;
        } else {
            boardMode_ = mode;
        }
        canvas().setMode(mode);
        updateControls();
    }

    Tool rememberedTool(ToolGroup group) const
    {
        switch (group) {
        case ToolGroup::Draw: return drawingTool_;
        case ToolGroup::Erase: return eraserTool_;
        case ToolGroup::Select: return selectionTool_;
        case ToolGroup::Standalone: return Tool::Cursor;
        }
        return Tool::Cursor;
    }

    void chooseTool(Tool tool)
    {
        switch (toolGroup(tool)) {
        case ToolGroup::Draw: drawingTool_ = tool; break;
        case ToolGroup::Erase: eraserTool_ = tool; break;
        case ToolGroup::Select: selectionTool_ = tool; break;
        case ToolGroup::Standalone: break;
        }
        if (onDesktop_) {
            desktopTool_ = tool;
            if (tool != Tool::Cursor)
                desktopLastPenTool_ = tool;
            if (desktop_) {
                desktop_->setTool(desktopTool_);
                updateDesktopCapture();
            }
        } else {
            board_->setTool(tool);
        }
        updateControls();
    }

    void applyBrush()
    {
        const auto exponent = QSettings().value(QStringLiteral("brush/pressureExponent"), 1.0).toDouble();
        const auto apply = [&](BoardCanvas &surface) {
            surface.setBrushWidth(brushWidth_);
            surface.setEraserRadius(eraserRadius_);
            surface.setPressureCurve(exponent);
            surface.setLaserColor(laserColor_);
        };
        apply(*board_);
        for (const auto &entry : desktopCanvases_)
            apply(*entry.second);
    }

    static QVBoxLayout *createOptionPanel()
    {
        auto *panel = new QFrame;
        panel->setObjectName(QStringLiteral("optionPanel"));
        auto *layout = new QVBoxLayout(panel);
        layout->setContentsMargins(11, 9, 11, 9);
        layout->setSpacing(7);
        return layout;
    }

    static QSpinBox *addOptionSlider(QVBoxLayout &layout, const QString &title, int minimum, int maximum,
                                     const QString &suffix = {})
    {
        auto *row = new QHBoxLayout;
        auto *label = new QLabel(title);
        auto *slider = new QSlider(Qt::Horizontal);
        auto *number = new QSpinBox;
        slider->setMinimumWidth(90);
        slider->setAccessibleName(title);
        slider->setRange(minimum, maximum);
        number->setRange(minimum, maximum);
        number->setButtonSymbols(QAbstractSpinBox::NoButtons);
        number->setSuffix(suffix);
        number->setMinimumWidth(suffix.isEmpty() ? 49 : 65);
        label->setBuddy(number);
        row->addWidget(label);
        row->addWidget(slider, 1);
        row->addWidget(number);
        layout.addLayout(row);
        connect(slider, &QSlider::valueChanged, number, &QSpinBox::setValue);
        connect(number, &QSpinBox::valueChanged, slider, &QSlider::setValue);
        return number;
    }

    static void addPanelButtons(QVBoxLayout &layout, ShelfMenu &menu, std::function<void()> apply)
    {
        auto *row = new QHBoxLayout;
        row->addStretch();
        auto *cancel = new QToolButton;
        cancel->setText(uiText("取消"));
        row->addWidget(cancel);
        auto *confirm = new QToolButton;
        confirm->setObjectName(QStringLiteral("applyOption"));
        confirm->setText(uiText("应用"));
        row->addWidget(confirm);
        layout.addLayout(row);
        connect(cancel, &QToolButton::clicked, &menu, [&menu] { menu.closePanel(); });
        connect(confirm, &QToolButton::clicked, &menu, [&menu, apply = std::move(apply)] {
            apply();
            menu.closePanel();
        });
    }

    QWidgetAction *addWidthPanel(ShelfMenu &menu, bool eraser)
    {
        auto *layout = createOptionPanel();
        auto *panel = layout->parentWidget();
        auto *preview = new QLabel;
        preview->setAlignment(Qt::AlignCenter);
        layout->addWidget(preview);
        auto *number = addOptionSlider(*layout, eraser ? uiText("半径") : uiText("最大线宽"),
                                       eraser ? 2 : 1, eraser ? 80 : 60, uiText(" 像素"));
        const auto previewValue = [preview, panel, eraser](int amount) {
            constexpr int width = 226;
            constexpr int height = 60;
            const auto ratio = panel->devicePixelRatioF();
            QPixmap image(qRound(width * ratio), qRound(height * ratio));
            image.setDevicePixelRatio(ratio);
            image.fill(Qt::transparent);
            QPainter painter(&image);
            painter.setRenderHint(QPainter::Antialiasing);
            painter.setBrush(QColor(255, 255, 255, 170));
            painter.setPen(QColor(210, 225, 242));
            painter.drawRoundedRect(QRectF(0.5, 0.5, width - 1, height - 1), 9, 9);
            if (eraser) {
                const qreal radius = 4 + (amount - 2) * 25.0 / 78;
                painter.setBrush(QColor(221, 237, 255));
                painter.setPen(QPen(QColor(77, 132, 190), 1.5));
                painter.drawEllipse(QPointF(width / 2, height / 2), radius, radius);
            } else {
                painter.setPen(QPen(QColor(43, 83, 124), amount, Qt::SolidLine, Qt::RoundCap));
                painter.drawLine(QPointF(47, height / 2), QPointF(width - 47, height / 2));
            }
            painter.end();
            preview->setPixmap(image);
        };
        connect(number, &QSpinBox::valueChanged, preview, previewValue);
        addPanelButtons(*layout, menu, [this, number, eraser] {
            number->interpretText();
            if (eraser) {
                eraserRadius_ = number->value();
            } else {
                brushWidth_ = number->value();
                QSettings().setValue(QStringLiteral("brush/maximumWidth"), brushWidth_);
            }
            applyBrush();
        });
        const auto name = eraser ? uiText("擦除范围") : uiText("画笔粗细");
        const auto symbol = eraser ? ShelfSymbol::PointEraser : ShelfSymbol::Width;
        const auto reset = [this, number, previewValue, eraser] {
            number->setValue(eraser ? eraserRadius_ : brushWidth_);
            previewValue(number->value());
        };
        reset();
        return menu.addPanelEntry(shelfIcon(symbol), name, panel, reset);
    }

    void addBackgroundPanel(ShelfMenu &menu)
    {
        const std::array<std::pair<QString, QColor>, 6> backgrounds{{
            {uiText("白色"), WhiteBoard}, {uiText("暖米色"), QColor(249, 243, 229)},
            {uiText("雾灰"), QColor(230, 237, 245)}, {uiText("黑色"), BlackBoard},
            {uiText("墨绿"), QColor(23, 60, 48)}, {uiText("深蓝"), QColor(35, 55, 79)}
        }};
        auto *layout = createOptionPanel();
        auto *panel = layout->parentWidget();
        auto *grid = new QGridLayout;
        auto *group = new QButtonGroup(panel);
        for (int index = 0; index < static_cast<int>(backgrounds.size()); ++index) {
            const auto &[name, color] = backgrounds[index];
            auto *choice = new QToolButton;
            choice->setObjectName(QStringLiteral("backgroundChoice"));
            choice->setText(name);
            choice->setIcon(backgroundIcon(color, panel->devicePixelRatioF()));
            choice->setIconSize(QSize(56, 24));
            choice->setToolButtonStyle(Qt::ToolButtonTextUnderIcon);
            choice->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
            choice->setCheckable(true);
            group->addButton(choice, index);
            grid->addWidget(choice, index / 3, index % 3);
        }
        layout->addLayout(grid);
        addPanelButtons(*layout, menu, [this, group, backgrounds] {
            const int selected = group->checkedId();
            if (selected >= 0)
                board_->setBackground(backgrounds[selected].second);
        });
        menu.addPanelEntry(shelfIcon(ShelfSymbol::Board), uiText("白板背景"), panel, [this, group, backgrounds] {
            group->setExclusive(false);
            for (int i = 0; i < static_cast<int>(backgrounds.size()); ++i)
                group->button(i)->setChecked(backgrounds[i].second == board_->page().background);
            group->setExclusive(true);
        });
    }

    QWidgetAction *addColorPanel(ShelfMenu &menu)
    {
        auto *layout = createOptionPanel();
        auto *plane = new ColorPlane;
        plane->setObjectName(QStringLiteral("customColorPlane"));
        plane->setAccessibleName(uiText("自定义调色盘"));
        layout->addWidget(plane);
        auto *hue = new QSlider(Qt::Horizontal);
        hue->setObjectName(QStringLiteral("customColorHue"));
        hue->setAccessibleName(uiText("色相"));
        hue->setRange(0, 359);
        hue->setStyleSheet(QStringLiteral("QSlider::groove:horizontal { height: 7px; border-radius: 3px; background: "
            "qlineargradient(x1:0, y1:0, x2:1, y2:0, stop:0 #ff3434, stop:0.167 #ffff40, stop:0.333 #3ce744, "
            "stop:0.5 #42e7e7, stop:0.667 #4040ff, stop:0.833 #ff42ff, stop:1 #ff3434); }"));
        layout->addWidget(hue);
        auto *preview = new QLabel;
        preview->setFixedWidth(74);
        preview->setAlignment(Qt::AlignCenter);
        auto *row = new QHBoxLayout;
        auto *channels = new QVBoxLayout;
        row->addWidget(preview);
        row->addLayout(channels, 1);
        layout->addLayout(row);
        auto *red = addOptionSlider(*channels, uiText("红"), 0, 255);
        auto *green = addOptionSlider(*channels, uiText("绿"), 0, 255);
        auto *blue = addOptionSlider(*channels, uiText("蓝"), 0, 255);
        const auto color = [red, green, blue] { return QColor(red->value(), green->value(), blue->value()); };
        const auto updatePreview = [preview, color, plane, hue] {
            const auto picked = color();
            if (picked.hsvHue() >= 0) {
                const QSignalBlocker blocker(hue);
                hue->setValue(picked.hsvHue());
            }
            plane->showColor(picked, hue->value());
            const auto name = picked.name().toUpper();
            const auto text = qGray(picked.rgb()) < 138 ? QStringLiteral("white") : QStringLiteral("#182c41");
            preview->setText(name);
            preview->setStyleSheet(QStringLiteral("background: %1; color: %2; border-radius: 8px;").arg(name, text));
        };
        for (auto *channel : {red, green, blue})
            connect(channel, &QSpinBox::valueChanged, preview, updatePreview);
        const auto setColor = [red, green, blue, hue, updatePreview](const QColor &picked) {
            const int angle = picked.hsvHue() < 0 ? hue->value() : picked.hsvHue();
            red->setValue(picked.red());
            green->setValue(picked.green());
            blue->setValue(picked.blue());
            const QSignalBlocker blocker(hue);
            hue->setValue(angle);
            updatePreview();
        };
        plane->picked = setColor;
        connect(hue, &QSlider::valueChanged, plane, [color, setColor](int value) {
            const auto current = color();
            setColor(QColor::fromHsv(value, current.hsvSaturation(), current.value()));
        });
        addPanelButtons(*layout, menu, [this, color, red, green, blue] {
            for (auto *channel : {red, green, blue})
                channel->interpretText();
            customColor_ = color();
            QSettings().setValue(QStringLiteral("brush/customColor"), customColor_.name());
            canvas().setSwatch(customColor_);
            updateControls();
        });
        const auto reset = [this, setColor] { setColor(customColor_); };
        reset();
        return menu.addPanelEntry(shelfIcon(ShelfSymbol::Palette), uiText("更改自定义色"), layout->parentWidget(), reset);
    }

    bool discardOrSave()
    {
        board_->finishTextEdit();
        if (!board_->modified())
            return true;
        const auto result = QMessageBox::question(activeWindow(), uiText("保存工程"), uiText("当前板书有未保存的改动。"),
            QMessageBox::Save | QMessageBox::Discard | QMessageBox::Cancel, QMessageBox::Save);
        return result == QMessageBox::Discard || (result == QMessageBox::Save && saveProject());
    }

    bool saveProject(bool rename = false)
    {
        board_->finishTextEdit();
        auto path = projectPath_;
        if (rename || path.isEmpty()) {
            const auto title = rename ? uiText("工程另存为") : uiText("保存工程");
            path = savePath(title, QStringLiteral("canvasfabric"), uiText("CanvasFabric 工程 (*.canvasfabric)"), path);
        }
        if (path.isEmpty())
            return false;
        QString error;
        if (!saveBoard(path, board_->document(), error)) {
            QMessageBox::warning(activeWindow(), uiText("保存失败"), error);
            return false;
        }
        projectPath_ = path;
        board_->markSaved();
        return true;
    }

    void openProject()
    {
        if (!discardOrSave())
            return;
        const auto path = chooseCanvasFile(this, uiText("打开工程"), {},
                                           uiText("CanvasFabric 工程 (*.canvasfabric)"), QFileDialog::AcceptOpen);
        if (path.isEmpty())
            return;
        QString error;
        auto document = openBoard(path, error);
        if (!document) {
            QMessageBox::warning(this, uiText("打开失败"), error);
            return;
        }
        projectPath_ = path;
        board_->setDocument(std::move(*document));
        board_->setFocus();
    }

    QString savePath(const QString &title, const QString &extension, const QString &filter, QString path = {})
    {
        const auto suffix = QStringLiteral(".") + extension;
        if (path.isEmpty())
            path = QStringLiteral("CanvasFabric") + suffix;
        path = chooseCanvasFile(activeWindow(), title, path, filter, QFileDialog::AcceptSave, extension);
        if (!path.isEmpty() && !path.endsWith(suffix, Qt::CaseInsensitive))
            path += suffix;
        return path;
    }

    QScreen *selectedScreen() const
    {
        for (auto *screen : QGuiApplication::screens()) {
            if (screen->name() == desktopScreenName_)
                return screen;
        }
        return QGuiApplication::primaryScreen();
    }

    void refreshScreens()
    {
        auto *list = desktopShelf_.screens;
        while (auto *item = list->takeAt(0)) {
            delete item->widget();
            delete item;
        }
        for (auto *screen : QGuiApplication::screens()) {
            const auto name = screen->name();
            auto *button = new QToolButton;
            button->setText(name);
            button->setCheckable(true);
            button->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
            list->addWidget(button);
            connect(button, &QToolButton::clicked, this, [this, name] {
                if (onDesktop_ && name != desktopScreenName_) {
                    desktopShelf_.settings->hide();
                    desktopScreenName_ = name;
                    selectScreen();
                } else {
                    desktopShelf_.settings->closePanel();
                    updateScreenChoices();
                }
            });
            connect(screen, &QScreen::geometryChanged, this, &CanvasFabricWindow::updateDesktopGeometry,
                    Qt::UniqueConnection);
            connect(screen, &QScreen::availableGeometryChanged, this, &CanvasFabricWindow::updateDesktopGeometry,
                    Qt::UniqueConnection);
        }
        if (onDesktop_)
            selectScreen();
        else
            updateScreenChoices();
    }

    void updateScreenChoices()
    {
        const auto *screen = selectedScreen();
        const auto name = screen ? screen->name() : QString{};
        auto *list = desktopShelf_.screens;
        for (int index = 0; index < list->count(); ++index) {
            auto *button = static_cast<QToolButton *>(list->itemAt(index)->widget());
            button->setChecked(button->text() == name);
        }
    }

    void showDesktop()
    {
        auto *screen = windowHandle() ? windowHandle()->screen() : QGuiApplication::primaryScreen();
        if (screen)
            desktopScreenName_ = screen->name();
        onDesktop_ = true;
        desktopTool_ = Tool::Cursor;
        board_->connectNativeInput(false);
        board_->resetPenState();
        boardShelf_.frame->hide();
        hide();
        selectScreen();
        if (onDesktop_)
            floating_->show();
        updateControls();
    }

    void showBoard()
    {
        if (!onDesktop_)
            return;
        releaseDesktop();
        onDesktop_ = false;
        initialize();
        updateControls();
    }

    void selectScreen()
    {
        desktopPenSwitch_.stop();
        if (desktop_) {
            desktop_->setDesktopCapture(false);
            desktop_->hide();
        }
        auto *screen = selectedScreen();
        if (!screen) {
            showBoard();
            return;
        }
        desktopScreenName_ = screen->name();
        updateScreenChoices();
        auto &surface = desktopCanvases_[screen->name()];
        if (!surface) {
            surface = std::make_unique<BoardCanvas>(input_, nullptr, true);
            surface->changed = [this] { updateControls(); };
            surface->trackPenPosition = [this](const PenSample &sample) {
                desktopPenSwitch_.penPosition(sample);
            };
            routePenToShelf(*surface, *floating_);
        }
        desktop_ = surface.get();
        desktop_->winId();
        desktop_->windowHandle()->setScreen(screen);
        updateDesktopGeometry();
        desktop_->setMode(desktopMode_);
        desktop_->setTool(desktopTool_);
        desktop_->show();
        applyBrush();
        updateDesktopCapture();
    }

    void updateDesktopCapture()
    {
        const bool capture = desktopTool_ != Tool::Cursor;
        if (!capture)
            releaseHotkey();
        else if (!escapeRegistered_) {
            escapeRegistered_ = RegisterHotKey(reinterpret_cast<HWND>(floating_->winId()), RestoreCursorHotkey,
                                               MOD_CONTROL | MOD_ALT | MOD_SHIFT | MOD_NOREPEAT, VK_F9);
        }
        desktop_->setDesktopCapture(capture);
        updateDesktopGeometry();
        if (desktopMode_ == InputMode::Hand || autoDesktopInput_) {
            const auto scene = desktopMode_ == InputMode::Pen && desktopTool_ != Tool::Text
                ? DesktopPenSwitch::Scene::DesktopAutomatic : DesktopPenSwitch::Scene::DesktopManual;
            if (desktopPenSwitch_.start(reinterpret_cast<HWND>(floating_->winId()), scene))
                desktopPenSwitch_.setOverlay(reinterpret_cast<HWND>(desktop_->winId()), capture);
        } else {
            desktopPenSwitch_.stop();
        }
    }

    void updateDesktopGeometry()
    {
        if (!onDesktop_ || !desktop_)
            return;
        if (auto *screen = selectedScreen()) {
            desktop_->setGeometry(screen->geometry());
            desktop_->resizeDesktopPage(screen->size());
            positionDesktopShelf();
        }
    }

    void releaseHotkey()
    {
        if (escapeRegistered_) {
            UnregisterHotKey(reinterpret_cast<HWND>(floating_->winId()), RestoreCursorHotkey);
            escapeRegistered_ = false;
        }
    }

    void releaseDesktop()
    {
        desktopPenSwitch_.stop();
        releaseHotkey();
        if (desktop_) {
            desktop_->setDesktopCapture(false);
            desktop_->hide();
            desktop_ = nullptr;
        }
        if (floating_)
            floating_->hide();
    }

    QImage captureScreen()
    {
        auto *screen = selectedScreen();
        if (!desktop_ || !screen)
            return {};
        desktop_->setWindowOpacity(0);
        floating_->setWindowOpacity(0);
        QGuiApplication::sync();
        DwmFlush();
        const auto image = screen->grabWindow(0).toImage();
        desktop_->setWindowOpacity(1);
        floating_->setWindowOpacity(1);
        positionDesktopShelf();
        return image;
    }

    void screenshot()
    {
        canvas().finishTextEdit();
        ExportTile tile{canvas().page(), {}, Qt::white, onDesktop_};
        if (onDesktop_) {
            tile.screen = captureScreen();
            if (tile.screen.isNull()) {
                QMessageBox::warning(activeWindow(), uiText("截图失败"), uiText("无法获取当前屏幕。"));
                return;
            }
        }
        const auto path = savePath(uiText("保存截图"), QStringLiteral("png"), QStringLiteral("PNG (*.png)"));
        QString error;
        if (!path.isEmpty() && !savePng(path, tile, error))
            QMessageBox::warning(activeWindow(), uiText("截图保存失败"), error);
    }

    void exportPdf()
    {
        canvas().finishTextEdit();
        QList<ExportTile> tiles;
        for (const auto &page : canvas().document().pages)
            tiles.append({page, {}, Qt::white, onDesktop_});
        std::function<QImage()> background;
        if (onDesktop_)
            background = [this] { return captureScreen(); };
        exportPdfDialog(activeWindow(), std::move(tiles), canvas().pageIndex(), std::move(background));
    }

    PenInput &input_;
    DesktopPenSwitch desktopPenSwitch_;
    QTimer penTraceTimer_;
    QElapsedTimer penTraceClock_;
    QStringList penTraceLines_;
    BoardCanvas *board_ = nullptr;
    BoardCanvas *desktop_ = nullptr;
    std::map<QString, std::unique_ptr<BoardCanvas>> desktopCanvases_;
    std::unique_ptr<FloatingShelf> floating_;
    Shelf boardShelf_;
    Shelf desktopShelf_;
    QFrame *documentBadge_ = nullptr;
    QLabel *documentTitle_ = nullptr;
    QFrame *pages_ = nullptr;
    QToolButton *previous_ = nullptr;
    QToolButton *next_ = nullptr;
    QLabel *pageNumber_ = nullptr;
    InputMode boardMode_ = InputMode::Hand;
    InputMode desktopMode_ = InputMode::Hand;
    Tool desktopTool_ = Tool::Cursor;
    Tool desktopLastPenTool_ = Tool::Pen;
    Tool drawingTool_ = Tool::Pen;
    Tool eraserTool_ = Tool::PointEraser;
    Tool selectionTool_ = Tool::Lasso;
    bool onDesktop_ = false;
    bool autoDesktopInput_ = true;
    bool escapeRegistered_ = false;
    int brushWidth_ = 7;
    QColor customColor_ = QColor(92, 69, 178);
    QColor laserColor_ = DefaultLaserColor;
    int eraserRadius_ = 14;
    QString projectPath_;
    QString desktopScreenName_;
    std::optional<QPoint> boardShelfOffset_;
    QHash<QString, QPoint> desktopShelfPositions_;
};

} // namespace
} // namespace canvasfabric

int main(int argc, char *argv[])
{
    SetLastError(ERROR_SUCCESS);
    const auto instance = CreateMutexExW(nullptr, L"Local\\CanvasFabric.MainInstance", 0, SYNCHRONIZE);
    const auto instanceError = GetLastError();
    const auto closeInstance = qScopeGuard([instance] {
        if (instance)
            CloseHandle(instance);
    });
    if (instance && instanceError == ERROR_ALREADY_EXISTS)
        return 0;

    QApplication app(argc, argv);
    canvasfabric::initializeUiLanguage(app);
    if (!instance) {
        QMessageBox::warning(nullptr, canvasfabric::uiText("CanvasFabric 无法启动"),
                             canvasfabric::uiText("无法检查是否已有运行中的实例。Windows 错误 %1。").arg(instanceError));
        return 1;
    }
    app.setOrganizationName(QStringLiteral("CanvasFabric"));
    app.setApplicationName(QStringLiteral("CanvasFabric"));
    canvasfabric::PenInput input;
    canvasfabric::CanvasFabricWindow window(input);
    window.initialize();
    return app.exec();
}
