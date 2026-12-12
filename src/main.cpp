#include "board_canvas.h"
#include "ui_language.h"

#include "board_export.h"
#include "desktop_pen_switch.h"
#include "dialog_style.h"
#include "pdf_import_dialog.h"
#include "page_panel.h"
#include "pen_settings.h"
#include "project_recovery.h"
#include "ui_theme.h"

#include <QApplication>
#include <QActionEvent>
#include <QActionGroup>
#include <QButtonGroup>
#include <QCloseEvent>
#include <QCryptographicHash>
#include <QDir>
#include <QDesktopServices>
#include <QFileDialog>
#include <QFileInfo>
#include <QFrame>
#include <QFutureWatcher>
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
#include <QProgressBar>
#include <QPushButton>
#include <QScreen>
#include <QScrollArea>
#include <QScrollBar>
#include <QScopedValueRollback>
#include <QScopeGuard>
#include <QSettings>
#include <QShortcut>
#include <QSignalBlocker>
#include <QSlider>
#include <QSpinBox>
#include <QStackedWidget>
#include <QStyleOptionSlider>
#include <QStylePainter>
#include <QTimer>
#include <QToolButton>
#include <QToolTip>
#include <QTouchEvent>
#include <QUrl>
#include <QVBoxLayout>
#include <QWidgetAction>
#include <QWindow>
#include <QtConcurrentRun>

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
constexpr int CopyAnnotationHotkey = 12;
constexpr int PasteAnnotationHotkey = 13;
constexpr int DeleteAnnotationHotkey = 14;
constexpr int ToolMenuRadius = 16;
constexpr int MenuGap = 8;
constexpr int ShelfBottomInset = 18;
const QColor BlackBoard(23, 30, 33);
const QString ShelfStyle = QStringLiteral(
    "QFrame#shelf > QToolButton { color: #1d332a; background: transparent; "
        "border: 1px solid transparent; border-radius: 11px; padding: 2px; }"
    "QFrame#shelf > QToolButton[penPreset=\"true\"] { background: #edf5f0; }"
    "QFrame#shelf > QToolButton:hover { background: #e1eee6; }"
    "QFrame#shelf > QToolButton:pressed { background: #c5e5d4; border-color: #83b69e; }"
    "QFrame#shelf > QToolButton:checked { color: #07563e; background: #def3e8; "
        "border-color: #a4d6bd; font-weight: 600; }"
    "QFrame#shelf > QToolButton:checked:hover { background: #d2efdf; border-color: #90c8ad; }"
    "QFrame#shelf > QToolButton:checked:pressed { background: #bde6d0; border-color: #80b99e; }"
    "QFrame#shelf > QToolButton[penPreset=\"true\"]:checked { color: #064c36; "
        "background: #dbf0e6; border-color: #8fbfa7; }"
    "QFrame#shelf > QToolButton[penPreset=\"true\"]:checked:hover, "
    "QFrame#shelf > QToolButton[penPreset=\"true\"]:checked:pressed { "
        "background: #c5e5d4; border-color: #72a88d; }"
    "QFrame#shelf > QToolButton:disabled { color: #74837b; }"
    "QFrame#shelf > QToolButton#shelfExit { color: #9a414d; }"
    "QFrame#shelf > QToolButton#shelfExit:hover { background: #faedef; border-color: #e9c7cd; }"
    "QFrame#shelfDivider { background: rgba(130,158,144,112); border: none; }"
    "QFrame#shelf > QToolButton::menu-indicator { image: none; }");
const QString PageStyle = QStringLiteral(
    "QFrame#pages, QFrame#documentBadge { background: rgba(250,253,251,244); "
        "border: 1px solid #d2e1d8; border-radius: 13px; }"
    "QLabel { color: #253b32; }"
    "QLabel#documentGlyph { background: #e6f3ec; border-radius: 8px; }"
    "QLabel#shelfStatus { color: #07573e; background: transparent; font-weight: 600; }"
    "QFrame#shelfDivider { background: #d7e6dd; border: none; }"
    "QToolButton { color: #253b32; background: transparent; border: 1px solid transparent; "
        "border-radius: 8px; padding: 2px; }"
    "QToolButton:hover { background: #ecf5ef; }"
    "QToolButton:focus { border-color: #358666; }"
    "QToolButton:pressed, QToolButton:checked { background: #dbf0e6; border-color: #afd8c3; }"
    "QToolButton#appendPage { background: #d5f0e2; }"
    "QToolButton#appendPage:hover { background: #bde7d2; border-color: #afd8c3; }");
const QString ToolOptionsStyle = QStringLiteral(
    "QMenu#toolOptions { background: transparent; color: #1d332a; "
        "border: 1px solid #b8cec2; border-radius: 16px; padding: 8px; }"
    "QMenu#toolOptions::item { background: transparent; padding: 8px 30px 8px 10px; margin: 1px 1px; "
        "min-width: 174px; border: 1px solid transparent; border-radius: 9px; }"
    "QMenu#toolOptions::item:selected { color: #07573e; background: #e5f2eb; border-color: #c9e3d5; }"
    "QMenu#toolOptions::item:disabled { color: #74837b; }"
    "QMenu#toolOptions::separator { height: 1px; background: #deebe3; margin: 5px 8px; }"
    "QFrame#inkSwatches { background: #eff6f1; border-radius: 11px; }"
    "QToolButton[colorSwatch=\"true\"] { background: transparent; border: 1px solid transparent; "
        "border-radius: 8px; padding: 2px; }"
    "QToolButton[colorSwatch=\"true\"]:hover { background: #e4f2ea; }"
    "QToolButton[colorSwatch=\"true\"]:focus { border-color: #358666; }"
    "QToolButton[colorSwatch=\"true\"]:checked { background: #ffffff; border: 2px solid #318060; }"
    "QToolButton[colorSwatch=\"true\"]:pressed { background: #c5e5d4; }"
    "QLabel#paletteLabel, QLabel#menuSection { color: #4d6559; font-weight: 600; }"
    "QLabel#menuSection { padding: 8px 10px 4px; color: #416c58; }"
    "QToolButton#optionEntry { padding: 8px 27px 8px 14px; color: #1d332a; "
        "background: transparent; border: 1px solid transparent; border-radius: 8px; }"
    "QToolButton#optionEntry:hover, QToolButton#optionEntry:checked "
        "{ color: #07573e; background: #e5f2eb; border-color: #c9e3d5; }"
    "QToolButton#optionEntry:focus { border-color: #358666; }"
    "QFrame#optionPanel { background: rgba(250,253,251,252); border: 1px solid #b8cec2; border-radius: 16px; }"
    "QFrame#optionPanel QLabel { color: #253b32; }"
    "QFrame#optionPanel QSpinBox, QFrame#optionPanel QToolButton { color: #253b32; padding: 5px 8px; "
        "background: #ffffff; border: 1px solid #ccdcd3; border-radius: 9px; }"
    "QFrame#optionPanel QToolButton:hover { background: #ecf5ef; }"
    "QFrame#optionPanel QToolButton:checked { background: #dbf0e6; border-color: #8bbca5; }"
    "QFrame#optionPanel QSpinBox:focus, QFrame#optionPanel QToolButton:focus { border-color: #358666; }"
    "QFrame#optionPanel QSlider::groove:horizontal { background: #d7e6dd; height: 6px; border-radius: 2px; }"
    "QFrame#optionPanel QSlider::sub-page:horizontal { background: #348961; border-radius: 2px; }"
    "QFrame#optionPanel QSlider::handle:horizontal { background: #087654; border: 2px solid #ffffff; "
        "border-radius: 9px; width: 14px; margin: -6px 0; }"
    "QFrame#optionPanel QSlider::handle:horizontal:focus { border-color: #b0dfca; }");

enum class ToolGroup { Draw, Insert, Erase, Select, Standalone };
enum class ShelfSymbol {
    Board, Screen, Hand, Pen, Laser, Cursor, Eraser, PointEraser, Selection, Lasso, Line, Rectangle, Ellipse, Text,
    Undo, Redo, File, Folder, Save, SaveAs, Screenshot, Export, Trash, Clear, Settings, Exit,
    Width, Palette, Switch, Pressure, Fit, Previous, Next, Add, Insert, Image, PdfPage, Paste, Highlighter
};

QIcon shelfIcon(ShelfSymbol symbol, const QColor &penColor = {})
{
    QIcon icon;
    for (const qreal scale : theme::IconScales) {
        QPixmap image(qRound(24 * scale), qRound(24 * scale));
        image.setDevicePixelRatio(scale);
        image.fill(Qt::transparent);
        QPainter painter(&image);
        painter.setRenderHint(QPainter::Antialiasing);
        const bool destructive = symbol == ShelfSymbol::Exit || symbol == ShelfSymbol::Clear || symbol == ShelfSymbol::Trash;
        const QColor ink = destructive ? QColor(154, 63, 75) : theme::Ink;
        painter.setPen(QPen(ink, 1.75, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        const auto line = [&painter](std::initializer_list<QPointF> points) {
            painter.drawPolyline(points.begin(), static_cast<int>(points.size()));
        };
        const auto penBody = [&painter, &penColor](std::initializer_list<QPointF> points) {
            if (penColor.isValid())
                painter.setBrush(penColor);
            painter.drawPolygon(points.begin(), static_cast<int>(points.size()));
            painter.setBrush(Qt::NoBrush);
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
            penBody({{4, 20}, {5.5, 14.5}, {17, 3}, {21, 7}, {9.5, 18.5}});
            line({{14.5, 5.5}, {18.5, 9.5}});
            break;
        case ShelfSymbol::Highlighter:
            penBody({{6, 13}, {15.5, 3.5}, {20.5, 8.5}, {11, 18}});
            line({{6, 14}, {4.5, 19.5}, {10, 18}});
            line({{4, 21}, {12, 21}});
            break;
        case ShelfSymbol::Laser:
            penBody({{5, 20}, {4, 18}, {13, 9}, {16, 12}, {7, 21}});
            painter.setPen(QPen(penColor.isValid() ? penColor : DefaultLaserColor, 1.4, Qt::SolidLine, Qt::RoundCap));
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
        case ShelfSymbol::Insert:
            painter.drawRoundedRect(QRectF(3.5, 3.5, 17, 17), 3.5, 3.5);
            line({{8, 12}, {16, 12}});
            line({{12, 8}, {12, 16}});
            break;
        case ShelfSymbol::Paste:
            painter.drawRoundedRect(QRectF(5, 5, 14, 16), 2, 2);
            painter.drawRoundedRect(QRectF(8, 3, 8, 4.5), 1.5, 1.5);
            line({{9, 15}, {15, 15}});
            break;
        case ShelfSymbol::PdfPage:
            line({{13, 21}, {5, 21}, {5, 3}, {14, 3}, {19, 8}, {19, 13}});
            line({{14, 3}, {14, 8}, {19, 8}});
            line({{8.5, 12}, {14, 12}});
            line({{8.5, 16}, {12, 16}});
            line({{15.5, 18.5}, {22, 18.5}});
            line({{18.75, 15.25}, {18.75, 21.75}});
            break;
        case ShelfSymbol::Image:
            painter.drawRoundedRect(QRectF(3, 4, 18, 16), 2.5, 2.5);
            painter.drawEllipse(QPointF(15.5, 8.5), 1.5, 1.5);
            line({{4.5, 16}, {9, 11}, {13, 15}, {16, 12.5}, {19.5, 16}});
            break;
        }
        painter.end();
        icon.addPixmap(image);
    }
    return icon;
}

QIcon shelfControlIcon(ShelfSymbol symbol)
{
    auto icon = shelfIcon(symbol);
    for (const qreal ratio : theme::IconScales) {
        auto selected = icon.pixmap(QSize(24, 24), ratio, QIcon::Normal, QIcon::Off);
        QPainter painter(&selected);
        painter.setCompositionMode(QPainter::CompositionMode_SourceIn);
        painter.fillRect(QRectF(QPointF(), selected.deviceIndependentSize()), theme::Jade.darker(115));
        painter.end();
        icon.addPixmap(selected, QIcon::Normal, QIcon::On);
        icon.addPixmap(selected, QIcon::Active, QIcon::On);
    }
    return icon;
}

ShelfSymbol toolSymbol(Tool tool)
{
    switch (tool) {
    case Tool::Pen: return ShelfSymbol::Pen;
    case Tool::Highlighter: return ShelfSymbol::Highlighter;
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
    case Tool::Highlighter:
    case Tool::Laser: return ToolGroup::Draw;
    case Tool::Line:
    case Tool::Rectangle:
    case Tool::Ellipse:
    case Tool::Text: return ToolGroup::Insert;
    case Tool::WholeEraser:
    case Tool::PointEraser: return ToolGroup::Erase;
    case Tool::RectangleSelection:
    case Tool::Lasso: return ToolGroup::Select;
    case Tool::Cursor: return ToolGroup::Standalone;
    }
    return ToolGroup::Standalone;
}

QIcon swatchIcon(const QColor &color, bool selectable = false)
{
    QIcon icon;
    for (const qreal ratio : theme::IconScales) {
        QPixmap swatch(qRound(24 * ratio), qRound(24 * ratio));
        swatch.setDevicePixelRatio(ratio);
        swatch.fill(Qt::transparent);
        QPainter painter(&swatch);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setPen(QColor(38, 73, 63, 105));
        painter.setBrush(color);
        painter.drawEllipse(QRectF(2.5, 2.5, 19, 19));
        painter.end();
        icon.addPixmap(swatch);
        if (selectable) {
            QPainter marker(&swatch);
            const auto contrast = color.lightness() > 150 ? theme::Ink : QColor(Qt::white);
            theme::drawCheck(marker, QPointF(12, 12), contrast);
            marker.end();
            icon.addPixmap(swatch, QIcon::Normal, QIcon::On);
            icon.addPixmap(swatch, QIcon::Active, QIcon::On);
        }
    }
    return icon;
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

QRect toolMenuArea(const QWidget &button)
{
    const auto *screen = button.screen();
    if (!screen)
        return {};
    const auto *owner = button.window()->parentWidget();
    return owner && owner->window()->isFullScreen() ? screen->geometry() : screen->availableGeometry();
}

QPoint toolMenuPosition(const QWidget &button, const QWidget &bar, QSize size)
{
    const auto origin = button.mapToGlobal(QPoint());
    const auto available = toolMenuArea(button);
    if (available.isEmpty())
        return origin - QPoint(0, size.height() + MenuGap);

    const auto toolbar = globalBounds(bar);
    const auto space = menuSpaceAround(available, toolbar);
    const QPoint anchors[] = {
        {space[0].left(), origin.y()}, {space[1].right() - size.width() + 1, origin.y()},
        {origin.x() + (button.width() - size.width()) / 2, space[2].bottom() - size.height() + 1},
        {origin.x() + (button.width() - size.width()) / 2, space[3].top()}
    };
    // For a selection, the ink is usually directly below its contextual bar.
    const auto order = bar.isWindow() ? std::array{2, 3, 0, 1} : std::array{2, 0, 1, 3};
    for (const int side : order) {
        if (const auto position = fitMenu(space[side], size, anchors[side]))
            return *position;
    }
    const auto anchor = space[2].height() >= space[3].height() ? anchors[2] : anchors[3];
    return QPoint(qBound(available.left(), anchor.x(), qMax(available.left(), available.right() - size.width() + 1)),
                  qBound(available.top(), anchor.y(), qMax(available.top(), available.bottom() - size.height() + 1)));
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

class PanelEntryButton final : public QToolButton {
protected:
    void paintEvent(QPaintEvent *) override
    {
        QStyleOptionToolButton option;
        initStyleOption(&option);
        option.text.clear();
        option.icon = {};
        QStylePainter painter(this);
        painter.setFont(font());
        painter.drawComplexControl(QStyle::CC_ToolButton, option);
        const QRect iconRect(6, (height() - 17) / 2, 17, 17);
        icon().paint(&painter, iconRect);
        painter.setPen(isChecked() ? theme::Jade.darker(130) : theme::Ink);
        painter.drawText(rect().adjusted(31, 0, -25, 0), Qt::AlignVCenter | Qt::AlignLeft, text());
        const QPointF right(width() - 15, height() / 2.0);
        const QPointF chevron[] = {right + QPointF(-2, -3.5), right + QPointF(1.5, 0), right + QPointF(-2, 3.5)};
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setPen(QPen(QColor(63, 114, 102), 1.4, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        painter.drawPolyline(chevron, std::size(chevron));
    }
};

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
    ShelfMenu(PenInput &input, QAbstractButton *owner, QWidget *bar, QWidget *shelf)
        : QMenu(owner), input_(input), opener_(owner), bar_(bar), shelf_(shelf)
    {
        setWindowFlag(Qt::FramelessWindowHint);
        setAttribute(Qt::WA_TranslucentBackground);
        setObjectName(QStringLiteral("toolOptions"));
        auto menuFont = theme::controlFont(QApplication::font());
        if (menuFont.pointSizeF() > 0.0 && menuFont.pointSizeF() < 11.0)
            menuFont.setPointSizeF(11.0);
        setFont(menuFont);
        setStyleSheet(ToolOptionsStyle);
        penPoint_ = createPenPoint(this, QStringLiteral("menuPenPointer"));
        connect(this, &QMenu::aboutToShow, this, [this] {
            qApp->installEventFilter(this);
            input_.attach(*this, [this](const PenSample &sample) { receivePen(sample); }, true,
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

    void openFor(QAbstractButton &button)
    {
        opener_ = &button;
        popup(toolMenuPosition(button, *bar_, sizeHint()));
    }

    // Keep the control preview live, but create just one undo step per pointer drag.
    void adjustSelection(std::function<void()> apply)
    {
        pendingAdjustment_ = std::move(apply);
        if (!pressedPointer_ && !QApplication::mouseButtons().testFlag(Qt::LeftButton))
            finishAdjustment();
    }

    std::optional<int> penPresetIndex() const
    {
        const auto index = opener_ ? opener_->property("penPresetIndex") : QVariant{};
        return index.isValid() ? std::optional(index.toInt()) : std::nullopt;
    }

    static ShelfMenu *rootPopup(QWidget *popup)
    {
        if (auto *child = dynamic_cast<SideOptionsMenu *>(popup))
            return child->root;
        return dynamic_cast<ShelfMenu *>(popup);
    }

    QWidgetAction *addPanelEntry(const QIcon &icon, const QString &title, QWidget *panel,
                                 std::function<void()> reset = {})
    {
        auto *entry = new PanelEntryButton;
        entry->setObjectName(QStringLiteral("optionEntry"));
        entry->setFont(font());
        entry->setText(title);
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
            const auto available = toolMenuArea(*opener_);
            const auto toolbar = globalBounds(*bar_);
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
            input_.attach(*details, [this](const PenSample &sample) { receivePen(sample); }, true,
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
        if (!isVisible() || (shelf && shelf_ != shelf))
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
        if (event->type() == QEvent::MouseButtonRelease)
            finishAdjustment();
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
        QTimer::singleShot(0, this, [this] {
            if (isVisible() && !panel_)
                move(toolMenuPosition(*opener_, *bar_, size()));
        });
    }

    void paintEvent(QPaintEvent *event) override
    {
        {
            QPainter background(this);
            background.setCompositionMode(QPainter::CompositionMode_Source);
            background.fillRect(rect(), Qt::transparent);
            background.setRenderHint(QPainter::Antialiasing);
            background.setPen(Qt::NoPen);
            background.setBrush(theme::MenuSurface);
            background.drawRoundedRect(QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), ToolMenuRadius, ToolMenuRadius);
            background.setCompositionMode(QPainter::CompositionMode_SourceOver);
            background.setBrush(theme::SelectedSurface);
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
        for (auto *action : actions()) {
            if (!action->isCheckable() || !action->isChecked() || !action->isVisible())
                continue;
            const auto row = actionGeometry(action);
            if (row.isEmpty())
                continue;
            theme::drawCheck(painter, QPointF(row.right() - 15, row.center().y()), theme::Jade);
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

    void finishAdjustment()
    {
        if (auto apply = std::exchange(pendingAdjustment_, {}))
            apply();
    }

    void clearPenPress()
    {
        finishAdjustment();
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
    QPointer<QAbstractButton> opener_;
    QWidget *bar_;
    QWidget *shelf_;
    std::function<void()> pendingAdjustment_;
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

class ShelfButton final : public QToolButton {
public:
    using QToolButton::QToolButton;

protected:
    void paintEvent(QPaintEvent *event) override
    {
        if (toolButtonStyle() == Qt::ToolButtonIconOnly) {
            QToolButton::paintEvent(event);
            if (isChecked()) {
                QPainter painter(this);
                painter.setPen(QPen(theme::Jade, 2, Qt::SolidLine, Qt::RoundCap));
                const QPointF center(width() / 2.0, height() - 6);
                painter.drawLine(center - QPointF(5, 0), center + QPointF(5, 0));
            }
            return;
        }

        QStyleOptionToolButton option;
        initStyleOption(&option);
        QString label = option.text;
        const bool dropdown = label.endsWith(QStringLiteral(" ▾"));
        if (dropdown)
            label.chop(2);
        option.icon = {};
        option.text.clear();
        QStylePainter painter(this);
        painter.drawComplexControl(QStyle::CC_ToolButton, option);

        const auto metrics = fontMetrics();
        const int iconTop = (height() - iconSize().height() - metrics.height() - 2) / 2;
        const QRect iconRect((width() - iconSize().width()) / 2, iconTop, iconSize().width(), iconSize().height());
        icon().paint(&painter, iconRect, Qt::AlignCenter, isEnabled() ? QIcon::Normal : QIcon::Disabled,
                     isChecked() ? QIcon::On : QIcon::Off);
        const auto ink = isChecked() ? theme::Jade.darker(135) : option.palette.color(QPalette::ButtonText);
        painter.setPen(ink);
        const int extra = dropdown ? 13 : 0;
        const QRect caption(0, iconRect.bottom() + 3, width() - extra, metrics.height());
        painter.drawText(caption, Qt::AlignCenter, label);
        if (dropdown) {
            const int x = (caption.width() + metrics.horizontalAdvance(label)) / 2 + 8;
            theme::drawDropChevron(painter, QPointF(x, caption.center().y() + 1), ink, isDown());
        }
    }
};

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
        }, true);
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
        update();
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

    std::function<bool(WPARAM)> handleHotkey;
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
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        const auto panel = parentWidget() ? QRectF(rect()).adjusted(3.5, 2.5, -3.5, -6.5)
                                          : QRectF(rect()).adjusted(0.5, 0.5, -0.5, -3.5);
        const qreal radius = collapsed_ ? 13 : 17;
        painter.setPen(Qt::NoPen);
        painter.setBrush(theme::SoftShadow);
        painter.drawRoundedRect(panel.translated(0, 2), radius, radius);
        painter.setPen(theme::SurfaceEdge);
        painter.setBrush(theme::ShelfSurface);
        painter.drawRoundedRect(panel, radius, radius);
        if (dragHandle_ && dragHandle_->isVisible()) {
            const auto handle = QRectF(dragHandle_->geometry()).adjusted(0.5, 7.5, -0.5, -7.5);
            painter.setPen(Qt::NoPen);
            painter.setBrush(QColor(224, 238, 230));
            painter.drawRoundedRect(handle, 9, 9);
            painter.translate(handle.center());
            if (collapsed_) {
                painter.rotate(-90);
                theme::drawDropChevron(painter, QPointF(), theme::Ink);
            } else {
                painter.setBrush(QColor(60, 104, 85));
                for (const int x : {-3, 3}) {
                    for (const int y : {-6, 0, 6})
                        painter.drawEllipse(QPointF(x, y), 1.5, 1.5);
                }
            }
        }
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
            if (msg.message == WM_HOTKEY && handleHotkey && handleHotkey(msg.wParam)) {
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

struct PenPreset {
    Tool tool;
    QColor color;
    int width;
};

struct Shelf {
    FloatingShelf *frame = nullptr;
    QBoxLayout *layout = nullptr;
    QBoxLayout *tools = nullptr;
    QHBoxLayout *inputRow = nullptr;
    QHBoxLayout *drawing = nullptr;
    QHBoxLayout *actions = nullptr;
    QToolButton *mode = nullptr;
    QToolButton *draw = nullptr;
    std::array<QToolButton *, 3> penPresets{};
    QToolButton *insert = nullptr;
    QToolButton *cursor = nullptr;
    QToolButton *erase = nullptr;
    QToolButton *select = nullptr;
    QAction *customColor = nullptr;
    QList<QAction *> inkOptions;
    QStackedWidget *colorPalettes = nullptr;
    QAction *automatic = nullptr;
    QToolButton *undo = nullptr;
    QToolButton *redo = nullptr;
    QToolButton *fileButton = nullptr;
    QAction *capacity = nullptr;
    QAction *recoveryStatus = nullptr;
    QAction *retryRecovery = nullptr;
    ShelfMenu *settings = nullptr;
    QVBoxLayout *screens = nullptr;
};

void addShelfDivider(QBoxLayout &layout, QWidget *parent, int height)
{
    auto *divider = new QFrame(parent);
    divider->setObjectName(QStringLiteral("shelfDivider"));
    divider->setFixedSize(1, height);
    divider->setAttribute(Qt::WA_TransparentForMouseEvents);
    layout.addWidget(divider, 0, Qt::AlignVCenter);
}

struct CanvasProject {
    QString path;
    ProjectRecovery recovery;
    QString repairedSource;
};

class ProjectSaveProgress final : public QDialog {
public:
    explicit ProjectSaveProgress(QWidget *parent) : QDialog(parent)
    {
        setWindowTitle(uiText("保存工程"));
        setWindowFlag(Qt::WindowContextHelpButtonHint, false);
        setWindowFlag(Qt::WindowCloseButtonHint, false);
        styleCanvasDialog(*this);
        auto *layout = new QVBoxLayout(this);
        layout->setContentsMargins(20, 16, 20, 18);
        layout->addWidget(new QLabel(uiText("正在保存工程…"), this));
        auto *progress = new QProgressBar(this);
        progress->setRange(0, 0);
        progress->setTextVisible(false);
        progress->setMinimumWidth(260);
        layout->addWidget(progress);
    }

protected:
    void reject() override {}
};

struct ProjectSaveResult {
    QString error;
    ProjectRecovery recovery;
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
        automaticRecovery_ = settings.value(QStringLiteral("project/automaticRecovery"), true).toBool();
        recoveryDirectory_ = QDir(projectRecoveryDirectory());
        brushWidth_ = std::clamp(settings.value(QStringLiteral("brush/maximumWidth"), brushWidth_).toInt(), 1, 60);
        highlighterWidth_ = std::clamp(settings.value(QStringLiteral("brush/highlighterWidth"), highlighterWidth_).toInt(), 1, 60);
        for (int index = 0; index < 3; ++index) {
            auto &preset = penPresets_[index];
            const auto key = presetSettingsKey(index);
            const auto tool = static_cast<Tool>(settings.value(key + QStringLiteral("tool"), static_cast<int>(preset.tool)).toInt());
            if (tool == Tool::Pen || tool == Tool::Highlighter || tool == Tool::Laser)
                preset.tool = tool;
            const QColor color(settings.value(key + QStringLiteral("color"), preset.color.name()).toString());
            if (color.isValid())
                preset.color = color;
            preset.width = std::clamp(settings.value(key + QStringLiteral("width"), preset.width).toInt(), 1, 60);
        }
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
            if (sample.phase == PenPhase::Down)
                dismissBoardPagesAt(board_->mapToGlobal(sample.local.toPoint()));
            desktopPenSwitch_.penPosition(sample);
        };
        BoardDocument initial;
        initial.pages[0].background = theme::WhiteBoard;
        board_->setDocument(std::move(initial));
        auto &boardProject = projects_[board_];
        boardProject.recovery.setFolder(recoveryDirectory_.filePath(QStringLiteral("Whiteboard")));
        boardProject.recovery.restore(*board_, false);
        auto *boardToolbar = new FloatingShelf(input_, this);
        boardToolbar->setWindowTitle(uiText("白板工具栏"));
        boardToolbar->moveShelf = [this, boardToolbar](QPoint point) {
            boardShelfOffset_ = mapFromGlobal(point);
            positionBoardControls();
            boardShelfOffset_ = mapFromGlobal(boardToolbar->pos());
        };
        boardShelf_ = createShelf(boardToolbar, false);
        connectCanvasTools(*board_, *boardToolbar);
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
        floating_->handleHotkey = [this](WPARAM id) { return handleDesktopHotkey(id); };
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
        documentBadge_->setFont(theme::controlFont(font()));
        documentBadge_->setStyleSheet(PageStyle);
        documentBadge_->setAttribute(Qt::WA_TransparentForMouseEvents);
        auto *documentRow = new QHBoxLayout(documentBadge_);
        documentRow->setContentsMargins(6, 5, 13, 5);
        documentRow->setSpacing(8);
        auto *documentIcon = new QLabel(documentBadge_);
        documentIcon->setObjectName(QStringLiteral("documentGlyph"));
        documentIcon->setFixedSize(29, 29);
        documentIcon->setAlignment(Qt::AlignCenter);
        documentIcon->setPixmap(shelfIcon(ShelfSymbol::File).pixmap(QSize(17, 17), devicePixelRatioF()));
        documentRow->addWidget(documentIcon);
        documentTitle_ = new QLabel(documentBadge_);
        auto titleFont = documentTitle_->font();
        titleFont.setWeight(QFont::DemiBold);
        documentTitle_->setFont(titleFont);
        documentRow->addWidget(documentTitle_);
        pages_ = new QFrame(this);
        pages_->setObjectName(QStringLiteral("pages"));
        pages_->setFont(theme::controlFont(font()));
        pages_->setStyleSheet(PageStyle);
        pages_->setAttribute(Qt::WA_NativeWindow);
        auto *row = new QHBoxLayout(pages_);
        row->setContentsMargins(6, 5, 6, 5);
        row->setSpacing(4);
        zoomStatus_ = new QLabel(pages_);
        zoomStatus_->setObjectName(QStringLiteral("shelfStatus"));
        zoomStatus_->setAlignment(Qt::AlignCenter);
        zoomStatus_->setFixedSize(std::max(51, pages_->fontMetrics().horizontalAdvance(QStringLiteral("1000%")) + 14), 29);
        row->addWidget(zoomStatus_);
        addShelfDivider(*row, pages_, 19);
        const auto addPageButton = [this, row](const QString &label, const QString &hint, ShelfSymbol symbol) {
            auto *item = new QToolButton(pages_);
            item->setText(label);
            item->setToolTip(hint);
            item->setAccessibleName(hint);
            item->setIcon(shelfIcon(symbol));
            item->setIconSize(QSize(19, 19));
            item->setToolButtonStyle(Qt::ToolButtonIconOnly);
            item->setFixedSize(30, 30);
            item->setFocusPolicy(Qt::NoFocus);
            row->addWidget(item);
            return item;
        };
        previous_ = addPageButton(QStringLiteral("‹"), uiText("上一页"), ShelfSymbol::Previous);
        pageNumber_ = new QToolButton(pages_);
        pageNumber_->setObjectName(QStringLiteral("toggleBoardPages"));
        pageNumber_->setCheckable(true);
        pageNumber_->setMinimumWidth(55);
        pageNumber_->setFixedHeight(30);
        pageNumber_->setToolTip(uiText("管理板页"));
        pageNumber_->setAccessibleName(uiText("管理板页"));
        row->addWidget(pageNumber_);
        next_ = addPageButton(QStringLiteral("›"), uiText("下一页"), ShelfSymbol::Next);
        auto *append = addPageButton(QStringLiteral("＋"), uiText("新增板页"), ShelfSymbol::Add);
        append->setObjectName(QStringLiteral("appendPage"));
        pagePanel_ = new PagePanel(*board_, this);
        pagePanel_->hide();
        pagePanel_->closePanel = [this] { pageNumber_->setChecked(false); };
        connect(pageNumber_, &QToolButton::toggled, this, [this](bool opened) {
            const auto *focus = QApplication::focusWidget();
            const bool returnFocus = focus && (focus == pageNumber_ || pagePanel_->isAncestorOf(focus));
            if (opened)
                pagePanel_->synchronize();
            pagePanel_->setVisible(opened);
            positionBoardControls();
            if (!opened && returnFocus)
                board_->setFocus();
        });
        connect(append, &QToolButton::clicked, this, [this] { board_->appendPage(); });
        connect(previous_, &QToolButton::clicked, this, [this] { board_->setPageIndex(board_->pageIndex() - 1); });
        connect(next_, &QToolButton::clicked, this, [this] { board_->setPageIndex(board_->pageIndex() + 1); });
        connect(new QShortcut(QKeySequence::Save, this), &QShortcut::activated, this, [this] { saveProject(); });
        connect(new QShortcut(QKeySequence::Open, this), &QShortcut::activated, this, [this] { openProject(); });
        connect(qApp, &QGuiApplication::screenAdded, this, [this] { refreshScreens(); });
        connect(qApp, &QGuiApplication::screenRemoved, this, [this] { refreshScreens(); });
        connect(qApp, &QCoreApplication::aboutToQuit, this, [this] { releaseDesktop(); });
        board_->changed = [this] { updateControls(); };
        recoveryTimer_.setInterval(15'000);
        connect(&recoveryTimer_, &QTimer::timeout, this, [this] {
            if (automaticRecovery_ && !savingProject_)
                for (auto &[surface, project] : projects_)
                    project.recovery.synchronize(*surface);
        });
        recoveryTimer_.start();
        recoveryStatusTimer_.setInterval(750);
        connect(&recoveryStatusTimer_, &QTimer::timeout, this, [this] {
            if (savingProject_)
                return;
            bool refresh = false;
            for (auto &[surface, project] : projects_) {
                if (project.recovery.poll()) {
                    refresh = true;
                    if (automaticRecovery_ && project.recovery.lastError().isEmpty()
                        && project.recovery.savedRevision() != surface->revision())
                        project.recovery.synchronize(*surface);
                }
            }
            if (refresh)
                updateControls();
        });
        recoveryStatusTimer_.start();
        refreshScreens();
        applyBrush();
        updateControls();
        qApp->installEventFilter(this);
    }

    ~CanvasFabricWindow() override
    {
        qApp->removeEventFilter(this);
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
        activateWindow();
        board_->setFocus();
        if (desktopPenSwitch_.start(reinterpret_cast<HWND>(boardShelf_.frame->winId()), DesktopPenSwitch::Scene::Whiteboard))
            desktopPenSwitch_.setOverlay(reinterpret_cast<HWND>(board_->winId()), true);
    }

protected:
    bool eventFilter(QObject *watched, QEvent *event) override
    {
        if (onDesktop_ || !isVisible() || QApplication::activeModalWidget())
            return false;
        const auto *widget = qobject_cast<QWidget *>(watched);
        if (!widget)
            return false;

        if (pagePanel_->isVisible()) {
            if (event->type() == QEvent::MouseButtonPress || event->type() == QEvent::MouseButtonDblClick)
                dismissBoardPagesAt(static_cast<QMouseEvent *>(event)->globalPosition().toPoint());
            else if (event->type() == QEvent::TouchBegin) {
                const auto &points = static_cast<QTouchEvent *>(event)->points();
                if (!points.isEmpty())
                    dismissBoardPagesAt(points.first().globalPosition().toPoint());
            }
        }
        if ((event->type() != QEvent::ShortcutOverride && event->type() != QEvent::KeyPress)
            || (widget->window() != this && widget->window() != boardShelf_.frame)
            || QApplication::activePopupWidget())
            return false;
        return board_->handleObjectShortcut(*static_cast<QKeyEvent *>(event));
    }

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
        if (savingProject_) {
            event->ignore();
            return;
        }
        for (auto &[surface, project] : projects_) {
            if (!discardOrSave(*surface, project)) {
                event->ignore();
                return;
            }
        }
        recoveryTimer_.stop();
        for (auto &[surface, project] : projects_) {
            if (surface->modified())
                project.recovery.remove();
            else if (automaticRecovery_)
                project.recovery.synchronize(*surface, true);
        }
        releaseDesktop();
        boardShelf_.frame->hide();
        event->accept();
        QCoreApplication::quit();
    }

private:
    void dismissBoardPagesAt(QPoint globalPosition)
    {
        if (pagePanel_ && pagePanel_->isVisible()
            && !pagePanel_->rect().contains(pagePanel_->mapFromGlobal(globalPosition))
            && !pageNumber_->rect().contains(pageNumber_->mapFromGlobal(globalPosition)))
            pageNumber_->setChecked(false);
    }

    static void markPaletteColor(QWidget &panel, const QColor &color)
    {
        for (auto *swatch : panel.findChildren<QToolButton *>(QString(), Qt::FindDirectChildrenOnly))
            swatch->setChecked(swatch->property("inkColor").value<QColor>() == color);
    }

    QWidget *createColorPalette(QMenu &menu, const QString &title, const QString &objectName,
                                std::span<const std::pair<QColor, QString>> colors,
                                std::function<QColor()> selected, std::function<void(const QColor &)> choose)
    {
        auto *panel = new QFrame;
        panel->setObjectName(QStringLiteral("inkSwatches"));
        panel->setFont(theme::controlFont(QApplication::font()));
        auto *grid = new QGridLayout(panel);
        grid->setContentsMargins(6, 5, 6, 5);
        grid->setSpacing(3);
        const int columns = colors.size() == 6 ? 6 : 4;
        if (!title.isEmpty()) {
            auto *label = new QLabel(title, panel);
            label->setObjectName(QStringLiteral("paletteLabel"));
            grid->addWidget(label, 0, 0, 1, columns);
        }
        const int firstRow = grid->count();
        const QSize swatchSize(columns == 6 ? 36 : 45, 38);
        for (int index = 0; index < static_cast<int>(colors.size()); ++index) {
            const auto &[color, name] = colors[index];
            auto *swatch = new QToolButton(panel);
            swatch->setObjectName(objectName);
            swatch->setProperty("colorSwatch", true);
            swatch->setProperty("inkColor", color);
            swatch->setAccessibleName(name);
            swatch->setToolTip(name);
            swatch->setText(name);
            swatch->setCheckable(true);
            swatch->setIcon(swatchIcon(color, true));
            swatch->setIconSize(QSize(26, 26));
            swatch->setCursor(Qt::PointingHandCursor);
            swatch->setToolButtonStyle(Qt::ToolButtonIconOnly);
            swatch->setFixedSize(swatchSize);
            grid->addWidget(swatch, firstRow + index / columns, index % columns);
            connect(swatch, &QToolButton::clicked, &menu, [choose, popup = &menu, color] {
                popup->hide();
                choose(color);
            });
        }
        if (selected) {
            connect(&menu, &QMenu::aboutToShow, panel, [panel, selected] {
                markPaletteColor(*panel, selected());
            });
        }
        return panel;
    }

    QWidget *createInkPalette(QMenu &menu, std::function<QColor()> selected,
                              std::function<void(const QColor &)> choose)
    {
        const std::array<std::pair<QColor, QString>, 8> inkColors{{
            {QColor(35, 48, 62), uiText("深灰")}, {QColor(249, 250, 251), uiText("白色")},
            {QColor(222, 36, 59), uiText("红色")}, {QColor(19, 106, 195), uiText("蓝色")},
            {QColor(0, 142, 100), uiText("绿色")}, {QColor(242, 167, 38), uiText("黄色")},
            {QColor(147, 82, 201), uiText("紫色")}, {QColor(233, 104, 48), uiText("橙色")}
        }};
        return createColorPalette(menu, {}, QStringLiteral("paletteSwatch"), inkColors,
                                  std::move(selected), std::move(choose));
    }

    ShelfMenu *createOptionsMenu(QAbstractButton *button, QWidget *bar, FloatingShelf *frame)
    {
        auto *menu = new ShelfMenu(input_, button, bar, frame);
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
    }

    Shelf createShelf(FloatingShelf *frame, bool desktop)
    {
        Shelf shelf;
        shelf.frame = frame;
        frame->setObjectName(QStringLiteral("shelf"));
        frame->setFont(theme::controlFont(frame->font()));
        frame->setStyleSheet(ShelfStyle);
        auto *layout = new QBoxLayout(QBoxLayout::LeftToRight, frame);
        layout->setContentsMargins(desktop ? QMargins(3, 4, 3, 4) : QMargins(10, 8, 10, 12));
        auto *tools = new QBoxLayout(QBoxLayout::LeftToRight);
        auto *inputRow = new QHBoxLayout;
        auto *drawing = new QHBoxLayout;
        auto *actions = new QHBoxLayout;
        for (auto *row : std::array<QBoxLayout *, 5>{layout, tools, inputRow, drawing, actions}) {
            row->setSpacing(4);
            row->setAlignment(Qt::AlignLeft | Qt::AlignTop);
        }
        layout->setSpacing(7);
        tools->addLayout(inputRow);
        tools->addLayout(drawing);
        layout->addLayout(tools);
        layout->addLayout(actions);
        shelf.layout = layout;
        shelf.tools = tools;
        shelf.inputRow = inputRow;
        shelf.drawing = drawing;
        shelf.actions = actions;
        const auto metrics = frame->fontMetrics();
        const int toolWidth = std::max({59, metrics.horizontalAdvance(toolName(Tool::RectangleSelection) + QStringLiteral(" ▾")) + 12,
                                        metrics.horizontalAdvance(toolName(Tool::Lasso) + QStringLiteral(" ▾")) + 12});
        const int tileHeight = std::max(54, metrics.height() + 35);
        auto *grip = new QLabel(frame);
        grip->setObjectName(QStringLiteral("shelfGrip"));
        grip->setAlignment(Qt::AlignCenter);
        grip->setFixedSize(25, tileHeight);
        grip->setAccessibleName(uiText("收起工具栏"));
        grip->setAttribute(Qt::WA_TransparentForMouseEvents);
        frame->setDragHandle(grip);
        frame->setAccessibleName(uiText("单击收起或展开，按住拖动工具栏"));
        inputRow->addWidget(grip, 0, Qt::AlignVCenter);
        const auto addButton = [frame, metrics, tileHeight](QHBoxLayout *row, const QString &label, ShelfSymbol symbol, int width) {
            auto *item = new ShelfButton(frame);
            item->setText(label);
            item->setIcon(label.isEmpty() ? shelfIcon(symbol) : shelfControlIcon(symbol));
            item->setIconSize(QSize(24, 24));
            item->setCursor(Qt::PointingHandCursor);
            item->setToolButtonStyle(Qt::ToolButtonTextUnderIcon);
            item->setFixedSize(std::max(width, metrics.horizontalAdvance(label) + 14), tileHeight);
            item->setFocusPolicy(Qt::NoFocus);
            row->addWidget(item);
            return item;
        };
        const auto drawingButton = [drawing, toolWidth, &addButton](const QString &label, ShelfSymbol symbol) {
            return addButton(drawing, label, symbol, toolWidth);
        };
        const auto actionButton = [actions, &addButton](const QString &label, ShelfSymbol symbol) {
            return addButton(actions, label, symbol, 51);
        };
        const auto createMenu = [this, frame](QToolButton *button) {
            return createOptionsMenu(button, frame, frame);
        };
        const auto instantMenu = [&createMenu](QToolButton *button) {
            auto *menu = createMenu(button);
            button->setMenu(menu);
            button->setPopupMode(QToolButton::InstantPopup);
            return menu;
        };
        auto *scene = addButton(inputRow, desktop ? uiText("返回白板") : uiText("屏幕批注"),
                                desktop ? ShelfSymbol::Board : ShelfSymbol::Screen, toolWidth);
        connect(scene, &QToolButton::clicked, this, [this, desktop] { desktop ? showBoard() : showDesktop(); });
        shelf.mode = addButton(inputRow, uiText("手模式 ▾"), ShelfSymbol::Hand, toolWidth);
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
        modes->addSeparator();
        shelf.automatic = modes->addAction(shelfIcon(ShelfSymbol::Switch), uiText("按设备自动切换"));
        shelf.automatic->setCheckable(true);
        connect(shelf.automatic, &QAction::triggered, this, [this, desktop](bool checked) {
            if (desktop) {
                autoDesktopInput_ = checked;
                if (desktop_)
                    updateDesktopCapture();
            } else {
                autoBoardInput_ = checked;
                board_->setAutomaticBoardInput(checked);
            }
            updateControls();
        });
        const auto addChoices = [this](ShelfMenu &menu, std::initializer_list<Tool> choices) {
            auto *variants = new QActionGroup(&menu);
            for (const auto tool : choices) {
                auto *action = menu.addAction(shelfIcon(toolSymbol(tool)), toolName(tool), this, [this, tool, &menu] {
                    if (const auto index = menu.penPresetIndex(); index && toolGroup(tool) == ToolGroup::Draw) {
                        penPresets_[*index].tool = tool;
                        writePenPreset(*index);
                        usePenPreset(*index);
                    } else {
                        chooseTool(tool);
                    }
                });
                action->setCheckable(true);
                action->setData(static_cast<int>(tool));
                variants->addAction(action);
            }
            connect(&menu, &QMenu::aboutToShow, this, [this, variants] {
                const auto selected = static_cast<int>(canvas().selectedTool());
                for (auto *action : variants->actions())
                    action->setChecked(action->data().toInt() == selected);
            });
        };
        const auto toolMenu = [&](QToolButton *button, ToolGroup group, std::initializer_list<Tool> choices) {
            auto *menu = createMenu(button);
            button->setCheckable(true);
            addChoices(*menu, choices);
            connect(button, &QToolButton::clicked, this, [this, button, menu, group] {
                if (toolGroup(canvas().selectedTool()) != group) {
                    chooseTool(rememberedTool(group));
                    return;
                }
                button->setChecked(true);
                menu->openFor(*button);
            });
            return menu;
        };
        shelf.cursor = addButton(inputRow, uiText("光标"), ShelfSymbol::Cursor, toolWidth);
        shelf.cursor->setToolTip(desktop ? uiText("操作原窗口（Ctrl+Alt+Shift+F9 恢复光标）")
                                        : uiText("选择、移动或编辑画布内容"));
        shelf.cursor->setCheckable(true);
        connect(shelf.cursor, &QToolButton::clicked, this, [this] { chooseTool(Tool::Cursor); });
        addShelfDivider(*inputRow, frame, 28);
        shelf.draw = drawingButton(uiText("画笔 ▾"), ShelfSymbol::Pen);
        auto *draw = toolMenu(shelf.draw, ToolGroup::Draw, {Tool::Pen, Tool::Highlighter, Tool::Laser});
        for (int index = 0; index < 3; ++index) {
            auto *preset = addButton(drawing, {}, ShelfSymbol::Pen, 40);
            preset->setObjectName(QStringLiteral("penPreset%1").arg(index + 1));
            preset->setToolButtonStyle(Qt::ToolButtonIconOnly);
            preset->setIconSize(QSize(24, 24));
            preset->setCheckable(true);
            preset->setProperty("penPreset", true);
            preset->setProperty("penPresetIndex", index);
            shelf.penPresets[index] = preset;
            connect(preset, &QToolButton::clicked, this, [this, preset, draw, index] {
                if (activePenPreset_ == index && matchesPenPreset(penPresets_[index])) {
                    preset->setChecked(true);
                    draw->openFor(*preset);
                } else {
                    usePenPreset(index);
                }
            });
        }
        addShelfDivider(*drawing, frame, 23);
        draw->addSeparator();
        auto *brushWidthAction = addWidthPanel(*draw, false);
        shelf.insert = drawingButton(uiText("插入 ▾"), ShelfSymbol::Insert);
        shelf.insert->setCheckable(true);
        auto *insert = instantMenu(shelf.insert);
        addChoices(*insert, {Tool::Text, Tool::Line, Tool::Rectangle, Tool::Ellipse});
        insert->addSeparator();
        insert->addAction(shelfIcon(ShelfSymbol::Image), uiText("图片…"), this, [this] {
            QTimer::singleShot(0, this, [this] { insertImage(); });
        });
        insert->addAction(shelfIcon(ShelfSymbol::PdfPage), uiText("PDF 页面…"), this, [this] {
            QTimer::singleShot(0, this, [this] { insertPdf(); });
        });
        auto *paste = insert->addAction(shelfIcon(ShelfSymbol::Paste), uiText("粘贴"), this, [this] {
            pasteIntoCanvas();
        });
        connect(insert, &QMenu::aboutToShow, this, [this, paste] { paste->setEnabled(canvas().canPaste()); });
        shelf.erase = drawingButton(uiText("橡皮 ▾"), ShelfSymbol::Eraser);
        auto *erase = toolMenu(shelf.erase, ToolGroup::Erase, {Tool::WholeEraser, Tool::PointEraser});
        erase->addSeparator();
        addWidthPanel(*erase, true);
        erase->addSeparator();
        erase->addAction(shelfIcon(ShelfSymbol::Clear), desktop ? uiText("清空屏幕批注") : uiText("清空当前板页"),
                         this, [this] {
            canvas().clearPage();
            if (onDesktop_)
                chooseTool(Tool::Pen);
        });
        shelf.select = drawingButton(uiText("框选 ▾"), ShelfSymbol::Selection);
        toolMenu(shelf.select, ToolGroup::Select, {Tool::RectangleSelection, Tool::Lasso});
        auto *paletteDivider = draw->addSeparator();
        auto *paletteAction = new QWidgetAction(draw);
        shelf.colorPalettes = new QStackedWidget;
        paletteAction->setDefaultWidget(shelf.colorPalettes);
        draw->addAction(paletteAction);
        auto *inkPalette = createInkPalette(*draw,
            [this] { return canvas().hasSelection() ? QColor{} : canvas().swatch(); },
            [this, draw](const QColor &color) { setMenuPenColor(*draw, color); });
        shelf.colorPalettes->addWidget(inkPalette);
        auto *customDivider = draw->addSeparator();
        shelf.customColor = draw->addAction(swatchIcon(customColor_), uiText("使用自定义色"),
                                            this, [this, draw] { setMenuPenColor(*draw, customColor_); });
        shelf.customColor->setData(customColor_);
        auto *editColor = addColorPanel(*draw);
        shelf.inkOptions = {brushWidthAction, paletteDivider, customDivider, shelf.customColor, editColor};
        const std::array<std::pair<QColor, QString>, 6> laserColors{{
            {DefaultLaserColor, uiText("红色")}, {QColor(22, 26, 35), uiText("黑色")},
            {QColor(42, 111, 230), uiText("蓝色")}, {QColor(0, 151, 104), uiText("绿色")},
            {QColor(139, 70, 217), uiText("紫色")}, {QColor(229, 155, 14), uiText("黄色")}
        }};
        auto *laserPalette = createColorPalette(*draw, uiText("激光颜色"), QStringLiteral("laserSwatch"), laserColors,
            [this] { return laserColor_; }, [this, draw](const QColor &color) { setMenuPenColor(*draw, color); });
        shelf.colorPalettes->addWidget(laserPalette);
        shelf.undo = actionButton(uiText("撤销"), ShelfSymbol::Undo);
        shelf.redo = actionButton(uiText("重做"), ShelfSymbol::Redo);
        connect(shelf.undo, &QToolButton::clicked, this, [this] { canvas().undo(); });
        connect(shelf.redo, &QToolButton::clicked, this, [this] { canvas().redo(); });
        addShelfDivider(*actions, frame, 28);
        shelf.fileButton = actionButton(uiText("文件 ▾"), ShelfSymbol::File);
        auto *files = instantMenu(shelf.fileButton);
        addMenuSection(*files, uiText("工程"));
        shelf.capacity = files->addAction(QString{});
        shelf.capacity->setEnabled(false);
        shelf.capacity->setVisible(false);
        shelf.recoveryStatus = files->addAction(QString{});
        shelf.recoveryStatus->setEnabled(false);
        shelf.retryRecovery = files->addAction(shelfIcon(ShelfSymbol::Save), uiText("立即重试"), this, [this] {
            if (savingProject_)
                return;
            canvas().finishTextEdit();
            projects_.at(&canvas()).recovery.synchronize(canvas(), false, true);
            updateControls();
        });
        shelf.retryRecovery->setVisible(false);
        shelf.recoveryStatus->setVisible(false);
        connect(files, &QMenu::aboutToShow, this, [this] { updateRecoveryStatus(); });
        files->addAction(shelfIcon(ShelfSymbol::Folder), uiText("打开工程…"), this, [this] { openProject(); });
        files->addAction(shelfIcon(ShelfSymbol::Save), uiText("保存工程"), this, [this] { saveProject(); });
        files->addAction(shelfIcon(ShelfSymbol::SaveAs), uiText("工程另存为…"), this, [this] { saveProject(true); });
        files->addAction(shelfIcon(ShelfSymbol::SaveAs), uiText("分段保存工程…"), this, [this] { saveParts(); });
        if (desktop) {
            auto *transfer = files->addAction(shelfIcon(ShelfSymbol::Board), uiText("将全部批注移到白板"), this, [this] {
                QTimer::singleShot(0, this, [this] { moveAnnotationsToWhiteboard(); });
            });
            connect(files, &QMenu::aboutToShow, transfer, [this, transfer] {
                transfer->setEnabled(std::any_of(desktopCanvases_.cbegin(), desktopCanvases_.cend(), [](const auto &entry) {
                    return !entry.second->page().objects.isEmpty();
                }));
            });
        }
        files->addSeparator();
        addMenuSection(*files, uiText("导出"));
        files->addAction(shelfIcon(ShelfSymbol::Screenshot), uiText("截图保存 PNG…"), this, [this] {
            QTimer::singleShot(0, this, [this] { screenshot(); });
        });
        files->addAction(shelfIcon(ShelfSymbol::Export), uiText("导出 PDF…"), this, [this] {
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
        auto *recovery = settings->addAction(shelfIcon(ShelfSymbol::Save), uiText("自动保存恢复副本"));
        recovery->setCheckable(true);
        connect(settings, &QMenu::aboutToShow, recovery, [this, recovery] { recovery->setChecked(automaticRecovery_); });
        connect(recovery, &QAction::triggered, this, [this](bool checked) {
            automaticRecovery_ = checked;
            QSettings().setValue(QStringLiteral("project/automaticRecovery"), checked);
            if (checked)
                for (auto &[surface, project] : projects_)
                    project.recovery.synchronize(*surface);
        });
        settings->addAction(shelfIcon(ShelfSymbol::Folder), uiText("打开恢复副本文件夹"), this, [this] {
            const auto &folder = projects_.at(&canvas()).recovery.folder();
            if (QDir().mkpath(folder))
                QDesktopServices::openUrl(QUrl::fromLocalFile(folder));
        });
        settings->addSeparator();
        addMenuSection(*settings, uiText("画笔与输入"));
        settings->addAction(shelfIcon(ShelfSymbol::Pressure), uiText("压感试写和侧键绑定…"), this, [this] {
            if (onDesktop_)
                chooseTool(Tool::Cursor);
            showPenSettings(input_, activeWindow(), [this] { applyBrush(); });
            canvas().resetPenState();
        });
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

    void connectCanvasTools(BoardCanvas &surface, FloatingShelf &shelf)
    {
        auto *button = surface.selectionColorButton();
        auto *menu = createOptionsMenu(button, button->parentWidget(), &shelf);
        auto *width = addWidthPanel(*menu, false, &surface);
        auto *divider = menu->addSeparator();
        auto *palette = new QWidgetAction(menu);
        auto *colors = createInkPalette(*menu, {}, [&surface](const QColor &color) { surface.setSelectionColor(color); });
        palette->setDefaultWidget(colors);
        menu->addAction(palette);
        menu->addSeparator();
        auto *custom = menu->addAction(swatchIcon(customColor_), uiText("使用自定义色"),
                                       &surface, [this, &surface] { surface.setSelectionColor(customColor_); });
        addColorPanel(*menu, [menu, &surface, custom, colors](const QColor &picked) {
            custom->setIcon(swatchIcon(picked));
            markPaletteColor(*colors, picked);
            menu->adjustSelection([&surface, picked] { surface.setSelectionColor(picked); });
        });
        connect(button, &QPushButton::clicked, menu, [this, button, menu, &surface, width, divider, custom, colors] {
            if (!surface.hasSelection() || !button->isVisible())
                return;
            const auto style = surface.selectionStyle();
            width->setVisible(style.maximumWidth.has_value());
            divider->setVisible(width->isVisible());
            markPaletteColor(*colors, style.color);
            custom->setIcon(swatchIcon(customColor_));
            menu->openFor(*button);
        });
        surface.penToolbar = [&shelf](const PenSample &sample) {
            return shelf.penSample(sample, localPenPosition(shelf, sample.screenPixels));
        };
    }

    void forwardShelfPen(FloatingShelf &shelf, BoardCanvas *surface, const PenSample &sample)
    {
        if (surface == board_ && sample.phase == PenPhase::Down)
            dismissBoardPagesAt(mapToGlobal(localPenPosition(*this, sample.screenPixels).toPoint()));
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

    void updateRecoveryStatus()
    {
        auto &shelf = onDesktop_ ? desktopShelf_ : boardShelf_;
        const auto &recovery = projects_.at(&canvas()).recovery;
        const auto &failure = recovery.lastError();
        QString state;
        if (recovery.writing())
            state = uiText("正在写入恢复副本…");
        else if (!failure.isEmpty())
            state = uiText("恢复失败：%1").arg(failure.left(42));
        if (automaticRecovery_ && recovery.lastSuccess().isValid()) {
            if (!state.isEmpty())
                state += u'\n';
            state += uiText("最近恢复副本 %1").arg(recovery.lastSuccess().toString(QStringLiteral("MM-dd HH:mm:ss")));
        }
        shelf.recoveryStatus->setVisible(!state.isEmpty());
        shelf.recoveryStatus->setText(state);
        shelf.recoveryStatus->setToolTip(failure);
        shelf.retryRecovery->setVisible(!failure.isEmpty());
        shelf.retryRecovery->setEnabled(!recovery.writing() && !savingProject_);
    }

    void updateControls()
    {
        updateAnnotationDeleteHotkey();
        auto &shelf = onDesktop_ ? desktopShelf_ : boardShelf_;
        shelf.undo->setEnabled(canvas().canUndo());
        shelf.redo->setEnabled(canvas().canRedo());
        const bool hand = (onDesktop_ ? desktopMode_ : boardMode_) == InputMode::Hand;
        const auto modeLabel = hand ? uiText("手模式 ▾") : uiText("笔模式 ▾");
        if (shelf.mode->text() != modeLabel) {
            shelf.mode->setText(modeLabel);
            shelf.mode->setIcon(shelfIcon(hand ? ShelfSymbol::Hand : ShelfSymbol::Pen));
        }
        const auto mode = onDesktop_ ? desktopMode_ : boardMode_;
        shelf.automatic->setEnabled(mode == InputMode::Pen);
        shelf.automatic->setChecked(mode == InputMode::Pen && (onDesktop_ ? autoDesktopInput_ : autoBoardInput_));
        const auto selected = canvas().selectedTool();
        shelf.cursor->setChecked(selected == Tool::Cursor);
        shelf.insert->setChecked(toolGroup(selected) == ToolGroup::Insert);
        const auto updateToolButton = [this, selected](QToolButton *button, ToolGroup group) {
            const bool active = toolGroup(selected) == group;
            button->setChecked(active);
            const auto tool = active ? selected : rememberedTool(group);
            const auto label = toolName(tool) + QStringLiteral(" ▾");
            if (button->text() != label) {
                button->setText(label);
                button->setIcon(shelfControlIcon(toolSymbol(tool)));
                button->setToolTip(tool == Tool::Laser ? uiText("停笔约 1.5 秒后淡出") : QString{});
            }
        };
        updateToolButton(shelf.draw, ToolGroup::Draw);
        for (int index = 0; index < 3; ++index) {
            auto *button = shelf.penPresets[index];
            const auto &preset = penPresets_[index];
            button->setChecked(activePenPreset_ == index && matchesPenPreset(preset));
            const auto symbol = toolSymbol(preset.tool);
            if (button->property("presetColor").value<QColor>() != preset.color
                || button->property("presetSymbol").toInt() != static_cast<int>(symbol)) {
                button->setProperty("presetColor", preset.color);
                button->setProperty("presetSymbol", static_cast<int>(symbol));
                button->setIcon(shelfIcon(symbol, preset.color));
            }
            const auto hint = preset.tool == Tool::Laser ? uiText("%1 · 再点打开菜单").arg(toolName(preset.tool))
                : uiText("%1 · %2 像素 · 再点打开菜单").arg(toolName(preset.tool)).arg(preset.width);
            if (button->toolTip() != hint) {
                button->setToolTip(hint);
                button->setAccessibleName(toolName(preset.tool));
            }
        }
        const auto available = MaximumFileBytes - canvas().estimatedBytes();
        const auto &recovery = projects_.at(&canvas()).recovery;
        const bool failed = !recovery.lastError().isEmpty();
        const bool capacityWarning = available < MaximumFileBytes / 5;
        const bool warn = capacityWarning || failed;
        shelf.capacity->setVisible(capacityWarning);
        if (shelf.fileButton->menu()->isVisible())
            updateRecoveryStatus();
        const auto warning = capacityWarning ? (available <= 0 ? uiText("可能已超限，请分段保存")
            : uiText("预计剩余 %1 MiB，可分段保存").arg(available / 1048576.0, 0, 'f', 1)) : QString{};
        if (shelf.capacity->text() != warning)
            shelf.capacity->setText(warning);
        shelf.fileButton->setToolTip(failed ? recovery.lastError() : warning);
        const auto fileSymbol = warn ? ShelfSymbol::SaveAs : ShelfSymbol::File;
        if (shelf.fileButton->property("capacityWarning").toBool() != warn) {
            shelf.fileButton->setProperty("capacityWarning", warn);
            shelf.fileButton->setIcon(shelfIcon(fileSymbol));
            shelf.fileButton->setStyleSheet(warn ? QStringLiteral("QToolButton { background:#fff0c9; color:#82460b; }") : QString{});
        }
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
            zoomStatus_->setText(QStringLiteral("%1%").arg(qRound(board_->zoomPercent())));
            zoomStatus_->setToolTip(visibleTool + u'\n' + canvas().pressureStatus() + uiText("\n按住鼠标中键拖动画布"));
            const auto count = board_->document().pages.size();
            pageNumber_->setText(QStringLiteral("%1 / %2").arg(board_->pageIndex() + 1).arg(count));
            if (pagePanel_->isVisible())
                pagePanel_->synchronize();
            previous_->setEnabled(board_->pageIndex() > 0);
            next_->setEnabled(board_->pageIndex() + 1 < count);
            const bool modified = board_->modified();
            setWindowModified(modified);
            const auto &path = projects_.at(board_).path;
            auto title = path.isEmpty() ? uiText("未命名白板") : QFileInfo(path).completeBaseName();
            if (warn)
                title = (failed ? uiText("恢复副本写入失败") : warning) + QStringLiteral("  ") + title;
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
        const QRect boardBounds(mapToGlobal(QPoint()), size());
        const auto *display = screen();
        const auto displayBounds = display ? (isFullScreen() ? display->geometry() : display->availableGeometry())
                                           : boardBounds;
        const auto visible = boardBounds.intersected(displayBounds);
        const auto area = visible.isEmpty() ? boardBounds : visible;
        if (!shelf->dragging())
            sizeShelf(boardShelf_, area.width());
        pages_->adjustSize();
        const QPoint defaultPoint(area.left() + (area.width() - shelf->width()) / 2,
                                  area.bottom() + 1 - shelf->height() - ShelfBottomInset);
        const auto wanted = boardShelfOffset_ ? mapToGlobal(*boardShelfOffset_) : defaultPoint;
        const auto topLeft = clampShelf(wanted, shelf->size(), area);
        shelf->move(topLeft);
        const int pageInset = 20;
        const int pageBaseline = ShelfBottomInset + qMax(0, (shelf->height() - pages_->height()) / 2);
        const auto visibleTop = mapFromGlobal(area.topLeft());
        const auto visibleEnd = mapFromGlobal(area.bottomRight() + QPoint(1, 1));
        QPoint pagePosition(qMax(visibleTop.x(), visibleEnd.x() - pages_->width() - pageInset),
                            qMax(visibleTop.y(), visibleEnd.y() - pages_->height() - pageBaseline));
        if (QRect(mapToGlobal(pagePosition), pages_->size()).intersects(QRect(topLeft, shelf->size()))) {
            const int toolbarTop = mapFromGlobal(topLeft).y();
            pagePosition.setY(qMax(visibleTop.y(), toolbarTop - pages_->height() - 10));
        }
        pages_->move(pagePosition);
        pages_->raise();
        if (pagePanel_ && pagePanel_->isVisible()) {
            const auto preferred = pagePanel_->sizeHint();
            const int panelWidth = std::min(std::max(316, preferred.width()), std::max(1, area.width() - 2 * pageInset));
            const int room = pagePosition.y() - visibleTop.y() - 28;
            const int panelHeight = std::min(preferred.height(), std::max(150, room));
            const int panelX = std::max(visibleTop.x(), visibleEnd.x() - pageInset - panelWidth);
            const int panelY = std::max(visibleTop.y() + 8, pagePosition.y() - panelHeight - 9);
            pagePanel_->setGeometry(panelX, panelY, panelWidth, panelHeight);
            pagePanel_->raise();
        }
        documentBadge_->move(visibleTop + QPoint(pageInset, 18));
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
        const QPoint defaultPoint(area.left() + (area.width() - floating_->width()) / 2,
                                  area.bottom() + 1 - floating_->height() - ShelfBottomInset);
        floating_->move(clampShelf(desktopShelfPositions_.value(screen->name(), defaultPoint), floating_->size(), area));
        if (!floating_->dragging())
            floating_->raise();
    }

    static void sizeShelf(const Shelf &shelf, int availableWidth)
    {
        const auto margins = shelf.layout->contentsMargins();
        const int rowWidth = availableWidth - margins.left() - margins.right();
        const int toolsWidth = shelf.inputRow->sizeHint().width() + shelf.drawing->sizeHint().width() + shelf.tools->spacing();
        const int totalWidth = toolsWidth + shelf.actions->sizeHint().width() + shelf.layout->spacing();
        shelf.tools->setDirection(toolsWidth <= rowWidth ? QBoxLayout::LeftToRight : QBoxLayout::TopToBottom);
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
        case ToolGroup::Insert: return Tool::Text;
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
        case ToolGroup::Insert: break;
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
            surface.setHighlighterWidth(highlighterWidth_);
            surface.setEraserRadius(eraserRadius_);
            surface.setPressureCurve(exponent);
            surface.setLaserColor(laserColor_);
        };
        apply(*board_);
        for (const auto &entry : desktopCanvases_)
            apply(*entry.second);
    }

    static QString presetSettingsKey(int index)
    {
        return QStringLiteral("brush/fixedPresets/%1/").arg(index + 1);
    }

    bool matchesPenPreset(const PenPreset &preset) const
    {
        if (canvas().selectedTool() != preset.tool)
            return false;
        if (preset.tool == Tool::Laser)
            return laserColor_ == preset.color;
        const auto width = preset.tool == Tool::Highlighter ? highlighterWidth_ : brushWidth_;
        return canvas().swatch() == preset.color && width == preset.width;
    }

    void writePenPreset(int index)
    {
        const auto &preset = penPresets_[index];
        const auto key = presetSettingsKey(index);
        QSettings settings;
        settings.setValue(key + QStringLiteral("tool"), static_cast<int>(preset.tool));
        settings.setValue(key + QStringLiteral("color"), preset.color.name());
        settings.setValue(key + QStringLiteral("width"), preset.width);
    }

    void setMenuPenColor(const ShelfMenu &menu, const QColor &color)
    {
        const auto index = menu.penPresetIndex();
        if (canvas().selectedTool() == Tool::Laser) {
            laserColor_ = color;
            if (!index)
                QSettings().setValue(QStringLiteral("brush/laserColor"), color.name());
            applyBrush();
        } else if (index) {
            if (canvas().selectedTool() == Tool::Highlighter)
                canvas().setHighlighterColor(color);
            else
                canvas().setBrushColor(color);
        } else {
            canvas().setSwatch(color);
        }
        if (index) {
            penPresets_[*index].color = color;
            writePenPreset(*index);
        }
        updateControls();
    }

    void usePenPreset(int index)
    {
        const auto &preset = penPresets_[index];
        activePenPreset_ = index;
        if (preset.tool == Tool::Laser) {
            laserColor_ = preset.color;
            applyBrush();
        } else {
            setDrawingWidth(preset.tool, preset.width, false);
            if (preset.tool == Tool::Highlighter)
                canvas().setHighlighterColor(preset.color);
            else
                canvas().setBrushColor(preset.color);
        }
        chooseTool(preset.tool);
    }

    void setDrawingWidth(Tool tool, int width, bool save)
    {
        const bool highlight = tool == Tool::Highlighter;
        auto &setting = highlight ? highlighterWidth_ : brushWidth_;
        setting = width;
        if (save)
            QSettings().setValue(highlight ? QStringLiteral("brush/highlighterWidth") : QStringLiteral("brush/maximumWidth"), width);
        const auto apply = highlight ? &BoardCanvas::setHighlighterWidth : &BoardCanvas::setBrushWidth;
        (board_->*apply)(width);
        for (const auto &entry : desktopCanvases_)
            ((*entry.second).*apply)(width);
    }

    static QVBoxLayout *createOptionPanel()
    {
        auto *panel = new QFrame;
        panel->setObjectName(QStringLiteral("optionPanel"));
        panel->setFont(theme::controlFont(QApplication::font()));
        auto *layout = new QVBoxLayout(panel);
        layout->setContentsMargins(12, 11, 12, 11);
        layout->setSpacing(9);
        return layout;
    }

    static QSpinBox *addOptionSlider(QVBoxLayout &layout, const QString &title, int minimum, int maximum,
                                     const QString &suffix = {})
    {
        auto *row = new QHBoxLayout;
        auto *label = new QLabel(title);
        auto *slider = new QSlider(Qt::Horizontal);
        auto *number = new QSpinBox;
        slider->setMinimumWidth(108);
        slider->setMinimumHeight(30);
        slider->setAccessibleName(title);
        slider->setRange(minimum, maximum);
        number->setRange(minimum, maximum);
        number->setButtonSymbols(QAbstractSpinBox::NoButtons);
        number->setAlignment(Qt::AlignCenter);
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

    QWidgetAction *addWidthPanel(ShelfMenu &menu, bool eraser, BoardCanvas *selection = nullptr)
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
            painter.setBrush(QColor(237, 246, 240));
            painter.setPen(theme::Border);
            painter.drawRoundedRect(QRectF(0.5, 0.5, width - 1, height - 1), 11, 11);
            if (eraser) {
                const qreal radius = 4 + (amount - 2) * 25.0 / 78;
                painter.setBrush(QColor(198, 231, 218, 182));
                painter.setPen(QPen(QColor(60, 137, 118), 1.5));
                painter.drawEllipse(QPointF(width / 2, height / 2), radius, radius);
            } else {
                QPainterPath sample(QPointF(33, 36));
                sample.cubicTo(72, 14, 101, 15, 126, 30);
                sample.cubicTo(148, 43, 174, 37, 193, 26);
                painter.strokePath(sample, QPen(QColor(27, 101, 84), 0.5 + amount * 0.5, Qt::SolidLine, Qt::RoundCap));
            }
            painter.end();
            preview->setPixmap(image);
        };
        const auto refreshing = std::make_shared<bool>(false);
        connect(number, &QSpinBox::valueChanged, preview, previewValue);
        connect(number, &QSpinBox::valueChanged, panel, [this, eraser, refreshing, &menu, selection](int value) {
            if (*refreshing)
                return;
            if (selection) {
                menu.adjustSelection([selection, value] { selection->setSelectionWidth(value); });
                return;
            }
            if (!eraser) {
                const auto index = menu.penPresetIndex();
                setDrawingWidth(canvas().selectedTool(), value, !index);
                if (index) {
                    penPresets_[*index].width = value;
                    writePenPreset(*index);
                }
                updateControls();
                return;
            }
            eraserRadius_ = value;
            board_->setEraserRadius(value);
            for (const auto &entry : desktopCanvases_)
                entry.second->setEraserRadius(value);
        });
        const auto name = eraser ? uiText("擦除范围") : uiText("画笔粗细");
        const auto symbol = eraser ? ShelfSymbol::PointEraser : ShelfSymbol::Width;
        const auto reset = [this, number, previewValue, eraser, refreshing, selection] {
            const QScopedValueRollback guard(*refreshing, true);
            if (selection) {
                number->setValue(qRound(selection->selectionStyle().maximumWidth.value_or(1)));
            } else {
                const int drawing = canvas().selectedTool() == Tool::Highlighter ? highlighterWidth_ : brushWidth_;
                number->setValue(eraser ? eraserRadius_ : drawing);
            }
            previewValue(number->value());
        };
        reset();
        return menu.addPanelEntry(shelfIcon(symbol), name, panel, reset);
    }

    void addBackgroundPanel(ShelfMenu &menu)
    {
        const std::array<std::pair<QString, QColor>, 6> backgrounds{{
            {uiText("白色"), theme::WhiteBoard}, {uiText("暖米色"), QColor(249, 243, 229)},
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
            choice->setIconSize(QSize(64, 28));
            choice->setCursor(Qt::PointingHandCursor);
            choice->setToolButtonStyle(Qt::ToolButtonTextUnderIcon);
            choice->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
            choice->setCheckable(true);
            group->addButton(choice, index);
            grid->addWidget(choice, index / 3, index % 3);
        }
        layout->addLayout(grid);
        connect(group, &QButtonGroup::idClicked, panel, [this, backgrounds](int selected) {
            board_->setBackground(backgrounds[selected].second);
        });
        menu.addPanelEntry(shelfIcon(ShelfSymbol::Board), uiText("白板背景"), panel, [this, group, backgrounds] {
            group->setExclusive(false);
            for (int i = 0; i < static_cast<int>(backgrounds.size()); ++i)
                group->button(i)->setChecked(backgrounds[i].second == board_->page().background);
            group->setExclusive(true);
        });
    }

    QWidgetAction *addColorPanel(ShelfMenu &menu, std::function<void(const QColor &)> applyToSelection = {})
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
            "stop:0.5 #42e7e7, stop:0.667 #4040ff, stop:0.833 #ff42ff, stop:1 #ff3434); }"
            "QSlider::sub-page:horizontal { background: transparent; }"));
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
        const auto editingChannels = std::make_shared<bool>(false);
        const auto applyColor = [this, &menu, applyToSelection](const QColor &picked) {
            if (customColor_ != picked) {
                customColor_ = picked;
                QSettings().setValue(QStringLiteral("brush/customColor"), customColor_.name());
            }
            if (applyToSelection) {
                applyToSelection(picked);
                return;
            }
            if (menu.penPresetIndex()) {
                setMenuPenColor(menu, picked);
                return;
            }
            if (canvas().selectedTool() == Tool::Highlighter)
                canvas().setHighlighterColor(picked);
            else
                canvas().setBrushColor(picked);
            updateControls();
        };
        for (auto *channel : {red, green, blue}) {
            connect(channel, &QSpinBox::valueChanged, preview, [editingChannels, color, updatePreview, applyColor] {
                if (*editingChannels)
                    return;
                updatePreview();
                applyColor(color());
            });
        }
        const auto setColor = [red, green, blue, hue, updatePreview, editingChannels](const QColor &picked) {
            const QScopedValueRollback changing(*editingChannels, true);
            const int angle = picked.hsvHue() < 0 ? hue->value() : picked.hsvHue();
            red->setValue(picked.red());
            green->setValue(picked.green());
            blue->setValue(picked.blue());
            const QSignalBlocker blocker(hue);
            hue->setValue(angle);
            updatePreview();
        };
        plane->picked = [setColor, applyColor](const QColor &picked) {
            setColor(picked);
            applyColor(picked);
        };
        connect(hue, &QSlider::valueChanged, plane, [color, setColor, applyColor](int value) {
            const auto current = color();
            const auto picked = QColor::fromHsv(value, current.hsvSaturation(), current.value());
            setColor(picked);
            applyColor(picked.toRgb());
        });
        const auto reset = [this, setColor] { setColor(customColor_); };
        reset();
        return menu.addPanelEntry(shelfIcon(ShelfSymbol::Palette), uiText("更改自定义色"), layout->parentWidget(), reset);
    }

    auto pauseAnnotationForDialog()
    {
        auto *surface = onDesktop_ ? desktop_ : nullptr;
        if (surface && annotationDialogDepth_++ == 0) {
            updateAnnotationDeleteHotkey();
            desktopPenSwitch_.stop();
            surface->setDesktopCapture(false);
        }
        return qScopeGuard([this, surface] {
            if (surface && --annotationDialogDepth_ == 0 && onDesktop_ && desktop_)
                updateDesktopCapture();
        });
    }

    bool discardOrSave(BoardCanvas &surface, CanvasProject &project)
    {
        surface.finishTextEdit();
        if (!surface.modified())
            return true;
        const auto pause = pauseAnnotationForDialog();
        const auto message = &surface == board_ ? uiText("当前板书有未保存的改动。") : uiText("当前批注有未保存的改动。");
        const auto result = QMessageBox::question(activeWindow(), uiText("保存工程"), message,
            QMessageBox::Save | QMessageBox::Discard | QMessageBox::Cancel, QMessageBox::Save);
        return result == QMessageBox::Discard || (result == QMessageBox::Save && saveProject(surface, project, false));
    }

    void saveParts()
    {
        if (savingProject_)
            return;
        const QScopedValueRollback saving(savingProject_, true);
        const auto pause = pauseAnnotationForDialog();
        canvas().finishTextEdit();
        const auto folder = QFileDialog::getExistingDirectory(activeWindow(), uiText("分段保存工程…"));
        if (folder.isEmpty())
            return;
        ProjectSaveProgress progress(activeWindow());
        QFutureWatcher<QString> job;
        connect(&job, &QFutureWatcher<QString>::finished, &progress, &QDialog::accept);
        job.setFuture(QtConcurrent::run([folder, document = canvas().document()] {
            QString error;
            const auto output = saveBoardParts(folder, document, error);
            return output.isEmpty() ? error : uiText("已按板页分段保存到 %1。当前工程仍保留编辑状态。").arg(QDir::toNativeSeparators(output));
        }));
        if (!job.isFinished())
            progress.exec();
        QMessageBox::information(activeWindow(), uiText("分段保存工程…"), job.result());
    }

    bool saveProject(bool rename = false)
    {
        auto &surface = canvas();
        return saveProject(surface, projects_.at(&surface), rename);
    }

    bool saveProject(BoardCanvas &surface, CanvasProject &project, bool rename)
    {
        if (savingProject_)
            return false;
        const QScopedValueRollback saving(savingProject_, true);
        const auto pause = pauseAnnotationForDialog();
        surface.finishTextEdit();
        auto path = project.path;
        auto format = project.recovery.format;
        if (rename || path.isEmpty()) {
            const auto title = rename ? uiText("工程另存为") : uiText("保存工程");
            const auto suggested = path.isEmpty() ? (&surface == board_ ? QStringLiteral("CanvasFabric.canvasfabric")
                : QStringLiteral("CanvasFabric-Annotations.canvasfabric")) : path;
            const auto standard = uiText("标准工程 (*.canvasfabric)");
            const auto compact = uiText("紧凑工程（仅新版） (*.canvasfabric)");
            const auto legacy = uiText("兼容工程（v0.3.6，未压缩） (*.canvasfabric)");
            auto filter = format == ProjectFormat::Compact ? compact
                        : format == ProjectFormat::LegacyJson ? legacy : standard;
            path = chooseCanvasFile(activeWindow(), title, suggested,
                                    QStringList{standard, compact, legacy}.join(QStringLiteral(";;")),
                                    QFileDialog::AcceptSave, QStringLiteral("canvasfabric"), &filter);
            format = filter == compact ? ProjectFormat::Compact
                   : filter == legacy ? ProjectFormat::LegacyJson : ProjectFormat::Standard;
        }
        if (path.isEmpty())
            return false;
        if ((!project.repairedSource.isEmpty() && sameProjectPath(path, project.repairedSource))
            || (format != project.recovery.format && !project.path.isEmpty() && sameProjectPath(path, project.path))) {
            QMessageBox::warning(activeWindow(), uiText("保存工程"), uiText("请换一个文件名，保留原工程。"));
            return false;
        }
        const bool reserved = std::any_of(projects_.cbegin(), projects_.cend(), [&path](const auto &entry) {
            return entry.second.recovery.isSnapshot(path);
        });
        if (reserved) {
            QMessageBox::warning(activeWindow(), uiText("保存失败"), uiText("请为正式工程选择其他文件名。"));
            return false;
        }
        ProjectSaveProgress progress(activeWindow());
        QFutureWatcher<ProjectSaveResult> job;
        connect(&job, &QFutureWatcher<ProjectSaveResult>::finished, &progress, &QDialog::accept);
        const auto writtenRevision = surface.revision();
        auto write = QtConcurrent::run([path, format, document = surface.document(), recovery = project.recovery]() mutable {
            QString error;
            if (saveBoard(path, document, error, format))
                recovery.remove();
            return ProjectSaveResult{std::move(error), std::move(recovery)};
        });
        job.setFuture(write);
        if (!write.isFinished())
            progress.exec();
        auto result = job.result();
        if (!result.error.isEmpty()) {
            QMessageBox::warning(activeWindow(), uiText("保存失败"), result.error);
            return false;
        }
        project.path = path;
        project.recovery = std::move(result.recovery);
        project.recovery.format = format;
        if (surface.revision() != writtenRevision) {
            if (automaticRecovery_)
                project.recovery.synchronize(surface, false, true);
            QMessageBox::warning(activeWindow(), uiText("保存工程"), uiText("保存期间内容已更新，请再次保存。"));
            return false;
        }
        surface.markSaved();
        return true;
    }

    void openProject()
    {
        auto &surface = canvas();
        auto &project = projects_.at(&surface);
        const bool annotation = &surface != board_;
        const auto pause = pauseAnnotationForDialog();
        const auto path = chooseCanvasFile(activeWindow(), uiText("打开工程"), {},
                                           uiText("CanvasFabric 工程 (*.canvasfabric)"), QFileDialog::AcceptOpen);
        if (path.isEmpty())
            return;
        QString error;
        bool repaired = false;
        ProjectFormat format;
        auto document = openBoard(path, error, &repaired, &format);
        if (!document) {
            QMessageBox::warning(activeWindow(), uiText("打开失败"), error);
            return;
        }
        if (annotation && (document->pages.size() != 1 || document->pages.first().background.alpha() != 0)) {
            QMessageBox::warning(activeWindow(), uiText("打开失败"), uiText("请在屏幕批注中打开单页透明的批注工程。"));
            return;
        }
        surface.finishTextEdit();
        const bool pendingChanges = surface.modified();
        if (!discardOrSave(surface, project))
            return;
        // The prompt may just have saved to the file we read, including a first Save As.
        if (pendingChanges && !surface.modified() && sameProjectPath(path, project.path))
            return;
        const bool recovery = std::any_of(projects_.cbegin(), projects_.cend(), [&path](const auto &entry) {
            return entry.second.recovery.isSnapshot(path);
        });
        project.recovery.remove();
        project.recovery.format = format;
        project.repairedSource = repaired ? path : QString{};
        project.path = recovery || repaired ? QString{} : path;
        surface.setDocument(std::move(*document), !recovery && !repaired);
        if (repaired)
            QMessageBox::information(activeWindow(), uiText("打开工程"),
                uiText("已修复过小的笔迹或文本尺寸。请另存为新工程，保留原文件。"));
        if (!annotation)
            surface.setFocus();
    }

    void insertImage()
    {
        const auto previous = canvas().selectedTool();
        if (onDesktop_)
            chooseTool(Tool::Cursor);
        auto restore = qScopeGuard([this, previous] {
            if (onDesktop_)
                chooseTool(previous);
        });
        const auto path = chooseCanvasFile(activeWindow(), uiText("插入图片"), {},
            uiText("图片 (*.png *.jpg *.jpeg *.bmp *.gif)"), QFileDialog::AcceptOpen);
        if (path.isEmpty())
            return;
        QString error;
        auto image = readBoardImage(path, error);
        if (image.isNull()) {
            QMessageBox::warning(activeWindow(), uiText("无法插入图片"), error);
            return;
        }
        if (!insertImageObject(std::move(image), uiText("无法插入图片")))
            return;
        restore.dismiss();
    }

    bool insertImageObject(QImage image, const QString &errorTitle)
    {
        QString reason;
        if (!canvas().insertImage(std::move(image), {}, &reason)) {
            QMessageBox::warning(activeWindow(), errorTitle, reason);
            return false;
        }
        chooseTool(onDesktop_ ? selectionTool_ : Tool::Cursor);
        return true;
    }

    void insertPdf()
    {
        const auto pause = pauseAnnotationForDialog();
        auto *target = &canvas();
        const auto path = chooseCanvasFile(activeWindow(), uiText("插入 PDF"), {}, uiText("PDF 文件 (*.pdf)"), QFileDialog::AcceptOpen);
        if (path.isEmpty())
            return;
        target->finishTextEdit();
        const auto revision = target->revision();
        std::optional<BoardDocument> project;
        if (target == board_)
            project = target->document();
        auto selection = choosePdfPages(activeWindow(), path, std::move(project));
        if (target != &canvas() || target->revision() != revision)
            return;
        if (!selection.pages.isEmpty()) {
            QString reason;
            if (!target->insertPages(std::move(selection.pages), &reason))
                QMessageBox::warning(activeWindow(), uiText("无法插入 PDF"), reason);
        } else if (!selection.image.isNull())
            insertImageObject(std::move(selection.image), uiText("无法插入 PDF"));
    }

    void pasteIntoCanvas(std::optional<QPointF> target = {})
    {
        if (canvas().pasteSelection(target) && onDesktop_)
            chooseTool(selectionTool_);
    }

    void moveAnnotationsToWhiteboard()
    {
        if (!onDesktop_ || !desktop_)
            return;
        QList<BoardCanvas *> sources{desktop_};
        for (const auto &entry : desktopCanvases_) {
            if (entry.second.get() != desktop_)
                sources.append(entry.second.get());
        }
        QString error;
        if (board_->moveAnnotationsToBoard(sources, error)) {
            showBoard();
        } else if (!error.isEmpty()) {
            const auto pause = pauseAnnotationForDialog();
            QMessageBox::warning(activeWindow(), uiText("无法将批注移到白板"), error);
        }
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
            button->setIcon(shelfIcon(ShelfSymbol::Screen));
            button->setIconSize(QSize(17, 17));
            button->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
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
        if (onDesktop_)
            return;
        pageNumber_->setChecked(false);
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
        if (onDesktop_) {
            floating_->show();
            setAnnotationClipboardHotkeys(true);
        }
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
            const auto screenId = QCryptographicHash::hash(screen->name().toUtf8(), QCryptographicHash::Sha256).toHex().left(12);
            auto &project = projects_[surface.get()];
            project.recovery.setFolder(recoveryDirectory_.filePath(QStringLiteral("Annotation-") + QString::fromLatin1(screenId)));
            project.recovery.restore(*surface, true);
            surface->changed = [this] { updateControls(); };
            surface->trackPenPosition = [this](const PenSample &sample) {
                desktopPenSwitch_.penPosition(sample);
            };
            connectCanvasTools(*surface, *floating_);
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
        if (annotationDialogDepth_ > 0)
            return;
        const bool capture = desktopTool_ != Tool::Cursor;
        if (!capture)
            releaseHotkey();
        else if (!escapeRegistered_) {
            escapeRegistered_ = RegisterHotKey(reinterpret_cast<HWND>(floating_->winId()), RestoreCursorHotkey,
                                               MOD_CONTROL | MOD_ALT | MOD_SHIFT | MOD_NOREPEAT, VK_F9);
        }
        desktop_->setDesktopCapture(capture);
        updateAnnotationDeleteHotkey();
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

    void updateAnnotationDeleteHotkey()
    {
        const bool needed = onDesktop_ && desktop_ && annotationDialogDepth_ == 0
            && desktop_->capturesDesktopInput() && desktop_->hasSelection();
        if (needed == annotationDeleteRegistered_)
            return;
        const auto handle = reinterpret_cast<HWND>(floating_->winId());
        if (needed) {
            annotationDeleteRegistered_ = RegisterHotKey(handle, DeleteAnnotationHotkey, MOD_NOREPEAT, VK_DELETE);
        } else {
            UnregisterHotKey(handle, DeleteAnnotationHotkey);
            annotationDeleteRegistered_ = false;
        }
    }

    bool handleDesktopHotkey(WPARAM id)
    {
        if (!onDesktop_ || !desktop_)
            return false;
        if (id == RestoreCursorHotkey) {
            if (desktopMode_ == InputMode::Pen)
                autoDesktopInput_ = false;
            chooseTool(Tool::Cursor);
            return true;
        }
        if (id != CopyAnnotationHotkey && id != PasteAnnotationHotkey && id != DeleteAnnotationHotkey)
            return false;
        if (QApplication::activeModalWidget() || QApplication::activePopupWidget())
            return true;
        if (id == CopyAnnotationHotkey)
            desktop_->saveSelection();
        else if (id == PasteAnnotationHotkey)
            pasteIntoCanvas(desktop_->rect().center());
        else if (desktop_->capturesDesktopInput())
            desktop_->deleteSelection();
        return true;
    }

    void setAnnotationClipboardHotkeys(bool enabled)
    {
        const auto handle = reinterpret_cast<HWND>(floating_->winId());
        if (!enabled) {
            UnregisterHotKey(handle, CopyAnnotationHotkey);
            UnregisterHotKey(handle, PasteAnnotationHotkey);
            return;
        }
        const UINT modifiers = MOD_CONTROL | MOD_ALT | MOD_NOREPEAT;
        QStringList unavailable;
        if (!RegisterHotKey(handle, CopyAnnotationHotkey, modifiers, 'C'))
            unavailable.append(QStringLiteral("Ctrl+Alt+C"));
        if (!RegisterHotKey(handle, PasteAnnotationHotkey, modifiers, 'V'))
            unavailable.append(QStringLiteral("Ctrl+Alt+V"));
        if (!unavailable.isEmpty()) {
            QToolTip::showText(floating_->mapToGlobal(floating_->rect().topLeft()),
                uiText("无法启用快捷键 %1，可使用菜单或选区工具栏。").arg(unavailable.join(QStringLiteral(" / "))),
                floating_.get());
        }
    }

    void releaseDesktop()
    {
        desktopPenSwitch_.stop();
        releaseHotkey();
        if (onDesktop_)
            setAnnotationClipboardHotkeys(false);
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
        const auto pause = pauseAnnotationForDialog();
        ExportTile tile{canvas().page(), {}, Qt::white, onDesktop_};
        if (onDesktop_) {
            tile.screen = captureScreen();
            if (tile.screen.isNull()) {
                QMessageBox::warning(activeWindow(), uiText("截图失败"), uiText("无法获取当前屏幕。"));
                return;
            }
        }
        const auto path = chooseExportPath(activeWindow(), uiText("保存截图"), QStringLiteral("png"));
        QString error;
        if (!path.isEmpty() && !savePng(path, tile, error))
            QMessageBox::warning(activeWindow(), uiText("截图保存失败"), error);
    }

    void exportPdf()
    {
        canvas().finishTextEdit();
        const auto pause = pauseAnnotationForDialog();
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
    BoardCanvas *board_ = nullptr;
    BoardCanvas *desktop_ = nullptr;
    std::map<QString, std::unique_ptr<BoardCanvas>> desktopCanvases_;
    std::map<BoardCanvas *, CanvasProject> projects_;
    QDir recoveryDirectory_;
    QTimer recoveryTimer_;
    QTimer recoveryStatusTimer_;
    std::unique_ptr<FloatingShelf> floating_;
    Shelf boardShelf_;
    Shelf desktopShelf_;
    QFrame *documentBadge_ = nullptr;
    QLabel *documentTitle_ = nullptr;
    QFrame *pages_ = nullptr;
    QToolButton *previous_ = nullptr;
    QToolButton *next_ = nullptr;
    QLabel *zoomStatus_ = nullptr;
    QToolButton *pageNumber_ = nullptr;
    PagePanel *pagePanel_ = nullptr;
    InputMode boardMode_ = InputMode::Hand;
    InputMode desktopMode_ = InputMode::Hand;
    Tool desktopTool_ = Tool::Cursor;
    Tool desktopLastPenTool_ = Tool::Pen;
    Tool drawingTool_ = Tool::Pen;
    Tool eraserTool_ = Tool::PointEraser;
    Tool selectionTool_ = Tool::Lasso;
    bool onDesktop_ = false;
    bool autoBoardInput_ = true;
    bool autoDesktopInput_ = true;
    bool automaticRecovery_ = true;
    bool savingProject_ = false;
    bool escapeRegistered_ = false;
    bool annotationDeleteRegistered_ = false;
    int annotationDialogDepth_ = 0;
    int brushWidth_ = 7;
    int highlighterWidth_ = 22;
    std::array<PenPreset, 3> penPresets_{{{Tool::Pen, QColor(35, 48, 62), 3},
        {Tool::Pen, QColor(206, 49, 60), 6}, {Tool::Laser, DefaultLaserColor, 22}}};
    std::optional<int> activePenPreset_;
    QColor customColor_ = QColor(92, 69, 178);
    QColor laserColor_ = DefaultLaserColor;
    int eraserRadius_ = 14;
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
    app.setWindowIcon(QIcon(QStringLiteral(":/assets/canvasfabric.ico")));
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
