#include "board_canvas.h"
#include "ui_theme.h"
#include "ui_language.h"


#include <QApplication>
#include <QBuffer>
#include <QClipboard>
#include <QContextMenuEvent>
#include <QCryptographicHash>
#include <QFrame>
#include <QFutureWatcher>
#include <QFontMetricsF>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QIcon>
#include <QImage>
#include <QImageReader>
#include <QInputMethod>
#include <QIntValidator>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMimeData>
#include <QMouseEvent>
#include <QNativeGestureEvent>
#include <QPaintEvent>
#include <QPainter>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QRegion>
#include <QSettings>
#include <QStyle>
#include <QTimer>
#include <QToolButton>
#include <QToolTip>
#include <QTouchEvent>
#include <QVBoxLayout>
#include <QWheelEvent>
#include <QtMath>
#include <QtConcurrentRun>
#include <qt_windows.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <utility>

namespace canvasfabric {
namespace {

constexpr auto ClipboardFormat = "application/x-canvasfabric-objects";
const QStringList ClipboardImageFormats{QStringLiteral("image/png"), QStringLiteral("image/jpeg"),
                                        QStringLiteral("image/bmp"), QStringLiteral("image/gif")};
constexpr qreal RawSideEraserPressPressure = 2.0 / 8191;
constexpr qreal RawSideEraserReleasePressure = 1.0 / 8191;
constexpr qreal SideEraserPressPressure = 1.0 / 1024;
constexpr int SideReleaseConfirmationMs = 18;
constexpr int ZoomPreviewMs = 80;
constexpr qreal EraserPressPressure = 2.0 / 1024;
constexpr qreal EraserReleasePressure = 1.0 / 1024;
constexpr qsizetype StrokeChunkPoints = 64;
constexpr int LaserIdleMs = 1500;
constexpr int LaserFadeMs = 350;
constexpr qreal LaserMoveThreshold = 1;
const QColor DefaultInk(35, 48, 62);
const QColor LightInk(249, 250, 251);

QImage clipboardImage(const QMimeData &mime)
{
    if (mime.hasImage()) {
        const auto data = mime.imageData();
        if (auto image = qvariant_cast<QImage>(data); !image.isNull())
            return image;
        if (auto pixmap = qvariant_cast<QPixmap>(data); !pixmap.isNull())
            return pixmap.toImage();
    }
    for (const auto &format : ClipboardImageFormats) {
        if (!mime.hasFormat(format))
            continue;
        auto data = mime.data(format);
        QBuffer stream(&data);
        if (!stream.open(QIODevice::ReadOnly))
            continue;
        QImageReader reader(&stream, format.mid(6).toLatin1());
        const auto size = reader.size();
        if (size.width() > MaximumBoardImageSide || size.height() > MaximumBoardImageSide)
            reader.setScaledSize(size.scaled(MaximumBoardImageSide, MaximumBoardImageSide, Qt::KeepAspectRatio)
                                     .expandedTo(QSize(1, 1)));
        if (auto image = reader.read(); !image.isNull())
            return image;
    }
    return {};
}

enum class SelectionCommand { Copy, Paste, Delete, Color, Text, Raise, Lower };

QIcon selectionCommandIcon(SelectionCommand command)
{
    QIcon result;
    for (const qreal ratio : theme::IconScales) {
        QPixmap glyph(qRound(18 * ratio), qRound(18 * ratio));
        glyph.setDevicePixelRatio(ratio);
        glyph.fill(Qt::transparent);
        QPainter painter(&glyph);
        painter.setRenderHint(QPainter::Antialiasing);
        const auto ink = command == SelectionCommand::Delete ? QColor("#b34450") : theme::Jade;
        painter.setPen(QPen(ink, 1.55, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        const auto line = [&painter](std::initializer_list<QPointF> points) {
            painter.drawPolyline(points.begin(), static_cast<int>(points.size()));
        };
        switch (command) {
        case SelectionCommand::Copy:
            painter.drawRoundedRect(QRectF(6, 6, 9.5, 9.5), 1.6, 1.6);
            line({{3, 12}, {3, 3}, {12, 3}});
            break;
        case SelectionCommand::Paste:
            line({{6, 4}, {3.5, 4}, {3.5, 16}, {14.5, 16}, {14.5, 4}, {12, 4}});
            painter.drawRoundedRect(QRectF(6, 2.5, 6, 3.5), 1, 1);
            line({{6.5, 9}, {11.5, 9}});
            line({{6.5, 12.5}, {11.5, 12.5}});
            break;
        case SelectionCommand::Delete:
            line({{3, 5}, {15, 5}});
            line({{7, 5}, {7, 2.5}, {11, 2.5}, {11, 5}});
            line({{4.5, 5}, {5.5, 15.5}, {12.5, 15.5}, {13.5, 5}});
            line({{7.5, 8}, {7.5, 12.5}});
            line({{10.5, 8}, {10.5, 12.5}});
            break;
        case SelectionCommand::Color: {
            QPainterPath drop(QPointF(9, 2));
            drop.cubicTo(7.5, 4.5, 3.8, 8, 3.8, 10.8);
            drop.cubicTo(3.8, 17.5, 14.2, 17.5, 14.2, 10.8);
            drop.cubicTo(14.2, 8, 10.5, 4.5, 9, 2);
            painter.drawPath(drop);
            painter.drawArc(QRectF(6.1, 8.5, 6, 5), 184 * 16, 75 * 16);
            break;
        }
        case SelectionCommand::Text:
            line({{3, 6}, {3, 3}, {15, 3}, {15, 6}});
            line({{9, 3}, {9, 15}});
            line({{6, 15}, {12, 15}});
            break;
        case SelectionCommand::Raise:
            line({{4, 3}, {14, 3}});
            line({{9, 15}, {9, 6}, {5, 10}});
            line({{9, 6}, {13, 10}});
            break;
        case SelectionCommand::Lower:
            line({{4, 15}, {14, 15}});
            line({{9, 3}, {9, 12}, {5, 8}});
            line({{9, 12}, {13, 8}});
            break;
        }
        painter.end();
        result.addPixmap(glyph);
    }
    return result;
}

qreal relativeLuminance(const QColor &color)
{
    const auto linear = [](qreal component) {
        return component <= 0.04045 ? component / 12.92 : std::pow((component + 0.055) / 1.055, 2.4);
    };
    return 0.2126 * linear(color.redF()) + 0.7152 * linear(color.greenF()) + 0.0722 * linear(color.blueF());
}

QColor textEditorSurface(const QColor &preferred, const QColor &ink)
{
    const auto inkLight = relativeLuminance(ink);
    const auto contrast = [inkLight](const QColor &surface) {
        const auto surfaceLight = relativeLuminance(surface);
        return (std::max(inkLight, surfaceLight) + 0.05) / (std::min(inkLight, surfaceLight) + 0.05);
    };
    if (contrast(preferred) >= 4.5)
        return preferred;

    if (contrast(theme::WhiteBoard) >= 4.5)
        return theme::WhiteBoard;
    const QColor dark("#182d25");
    return contrast(dark) >= 4.5 ? dark : QColor(Qt::black);
}

QString penSettingsKey(const QString &device)
{
    const auto hash = QCryptographicHash::hash(device.toUtf8(), QCryptographicHash::Sha256).toHex();
    return QStringLiteral("pens/%1").arg(QString::fromLatin1(hash));
}

ObjectKind drawingKind(Tool tool)
{
    switch (tool) {
    case Tool::Line: return ObjectKind::Line;
    case Tool::Rectangle: return ObjectKind::Rectangle;
    case Tool::Ellipse: return ObjectKind::Ellipse;
    default: return ObjectKind::Stroke;
    }
}

bool isEraser(Tool tool)
{
    return tool == Tool::PointEraser || tool == Tool::WholeEraser;
}

void paintToolCursor(QPainter &painter, QPointF position, QColor ink, qreal eraserRadius)
{
    const QColor outline(25, 32, 42);
    if (eraserRadius > 0) {
        painter.setBrush(Qt::NoBrush);
        painter.setPen(QPen(Qt::white, 2.5));
        painter.drawEllipse(position, eraserRadius, eraserRadius);
        painter.setPen(QPen(outline, 1));
        painter.drawEllipse(position, eraserRadius, eraserRadius);
    } else if (ink.isValid()) {
        painter.setPen(QPen(Qt::white, 1.25));
        painter.setBrush(outline);
        painter.drawEllipse(position, 3.75, 3.75);
        painter.setPen(Qt::NoPen);
        painter.setBrush(ink);
        painter.drawEllipse(position, 2.75, 2.75);
    } else {
        painter.setPen(QPen(Qt::white, 1));
        painter.setBrush(outline);
        painter.drawEllipse(position, 2.5, 2.5);
    }
}

QRectF scaleHandle(QRectF bounds)
{
    return QRectF(bounds.bottomRight() - QPointF(6, 6), QSizeF(12, 12));
}

QPointF rotationHandle(QRectF bounds)
{
    return QPointF(bounds.center().x(), bounds.top() >= 32 ? bounds.top() - 22 : bounds.bottom() + 22);
}

qreal magnitude(QPointF point)
{
    return std::hypot(point.x(), point.y());
}

QTransform selectionTransform(qreal scale, QPointF anchor, QPointF move)
{
    return QTransform::fromTranslate(anchor.x() + move.x(), anchor.y() + move.y())
        .scale(scale, scale).translate(-anchor.x(), -anchor.y());
}

void paintStroke(QPainter &painter, const QList<QPainterPath> &chunks, QRectF modelClip, const QColor &color)
{
    if (chunks.size() == 1) {
        painter.fillPath(chunks.first(), color);
        return;
    }
    QPainterPath visible;
    visible.setFillRule(Qt::WindingFill);
    for (const auto &chunk : chunks) {
        if (chunk.controlPointRect().intersects(modelClip))
            visible.addPath(chunk);
    }
    painter.fillPath(visible, color);
}

} // namespace

QString toolName(Tool tool)
{
    switch (tool) {
    case Tool::Pen: return uiText("画笔");
    case Tool::Highlighter: return uiText("荧光笔");
    case Tool::Line: return uiText("直线");
    case Tool::Rectangle: return uiText("矩形");
    case Tool::Ellipse: return uiText("椭圆");
    case Tool::WholeEraser: return uiText("整笔擦");
    case Tool::PointEraser: return uiText("区域擦除");
    case Tool::RectangleSelection: return uiText("矩形框选");
    case Tool::Lasso: return uiText("自由套索");
    case Tool::Cursor: return uiText("光标");
    case Tool::Laser: return uiText("激光笔");
    case Tool::Text: return uiText("文本");
    }
    return {};
}

SideBindings loadSideBindings(const QString &device)
{
    SideBindings result;
    if (!device.isEmpty()) {
        QSettings settings;
        settings.beginGroup(penSettingsKey(device));
        result.erase = settings.value(QStringLiteral("erase"), result.erase).toUInt();
        result.select = settings.value(QStringLiteral("select"), result.select).toUInt();
    }
    return result;
}

void saveSideBindings(const QString &device, const SideBindings &bindings)
{
    if (device.isEmpty())
        return;
    QSettings settings;
    settings.beginGroup(penSettingsKey(device));
    settings.setValue(QStringLiteral("erase"), bindings.erase);
    settings.setValue(QStringLiteral("select"), bindings.select);
}

BoardCanvas::BoardCanvas(PenInput &input, QWidget *parent, bool desktop)
    : QWidget(parent, desktop ? Qt::Tool | Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint
                             : Qt::WindowFlags{}),
      input_(input),
      desktop_(desktop)
{
    setAttribute(Qt::WA_AcceptTouchEvents);
    setFocusPolicy(desktop ? Qt::NoFocus : Qt::StrongFocus);
    sideReleaseTimer_.setSingleShot(true);
    sideReleaseTimer_.setTimerType(Qt::PreciseTimer);
    connect(&sideReleaseTimer_, &QTimer::timeout, this, [this] { resolveSideRelease(false); });
    zoomPreviewTimer_.setSingleShot(true);
    zoomPreviewTimer_.setInterval(ZoomPreviewMs);
    connect(&zoomPreviewTimer_, &QTimer::timeout, this, [this] { update(); });
    laserIdleTimer_.setSingleShot(true);
    laserIdleTimer_.setTimerType(Qt::PreciseTimer);
    laserIdleTimer_.setInterval(LaserIdleMs);
    laserFade_.setDuration(LaserFadeMs);
    laserFade_.setStartValue(1.0);
    laserFade_.setEndValue(0.0);
    connect(&laserIdleTimer_, &QTimer::timeout, &laserFade_, [this] { laserFade_.start(); });
    connect(&laserFade_, &QVariantAnimation::valueChanged, this, [this](const QVariant &value) {
        laserOpacity_ = value.toReal();
        if (!laserStrokes_.isEmpty())
            update(laserPaintBounds(laserBounds_));
    });
    connect(&laserFade_, &QVariantAnimation::finished, this, [this] { clearLaserStrokes(); });
    if (desktop) {
        setAttribute(Qt::WA_TranslucentBackground);
        setAttribute(Qt::WA_ShowWithoutActivating);
        auto document = history_.document();
        document.pages[0].background = Qt::transparent;
        history_.reset(std::move(document));
        color_ = QColor(222, 36, 59);
    } else {
        setAttribute(Qt::WA_OpaquePaintEvent);
    }
    setMouseTracking(true);

    selectionBar_ = new QWidget(this);
    selectionBar_->setObjectName(QStringLiteral("selectionBar"));
    selectionBar_->setFont(theme::controlFont(font()));
    selectionBar_->setAttribute(Qt::WA_StyledBackground);
    selectionBar_->setStyleSheet(QStringLiteral(
        "QWidget#selectionBar { background: #fefffe; border: 1px solid #abcbbc; border-radius: 14px; }"
        "QPushButton { color: #1e3f34; background: transparent; border: 1px solid transparent; "
            "border-radius: 9px; min-height: 30px; padding: 3px 10px; }"
        "QPushButton#selectionEditText { background: #e4f5eb; font-weight: 600; }"
        "QPushButton:hover, QPushButton[penHover=\"true\"], "
        "QPushButton#selectionEditText:hover, QPushButton#selectionEditText[penHover=\"true\"] { "
            "background: #e0f4ea; border-color: #99ccb4; }"
        "QPushButton:pressed, QPushButton#selectionEditText:pressed { background: #c3e7d6; }"
        "QPushButton#selectionDelete { background: #fff1f2; color: #a03444; }"
        "QPushButton#selectionDelete:hover, QPushButton#selectionDelete[penHover=\"true\"] { "
            "background: #fbe0e3; border-color: #d798a1; }"
        "QPushButton#selectionDelete:pressed { background: #f5c9cf; }"
        "QPushButton:focus, QPushButton#selectionEditText:focus { border-color: #338360; }"
        "QPushButton#selectionDelete:focus { border-color: #b34450; }"));
    auto *row = new QHBoxLayout(selectionBar_);
    row->setContentsMargins(5, 5, 5, 5);
    row->setSpacing(2);
    const auto button = [this, row](SelectionCommand command, const QString &label, std::function<void()> action) {
        auto *control = new QPushButton(label, selectionBar_);
        if (command == SelectionCommand::Delete)
            control->setObjectName(QStringLiteral("selectionDelete"));
        if (command == SelectionCommand::Text)
            control->setObjectName(QStringLiteral("selectionEditText"));
        control->setIcon(selectionCommandIcon(command));
        control->setIconSize(QSize(18, 18));
        control->setFocusPolicy(Qt::TabFocus);
        control->setCursor(Qt::PointingHandCursor);
        row->addWidget(control);
        if (action)
            connect(control, &QPushButton::clicked, selectionBar_, std::move(action));
        return control;
    };
    button(SelectionCommand::Copy, uiText("复制"), [this] { saveSelection(); });
    button(SelectionCommand::Paste, uiText("粘贴"), [this] { pasteSelection(); });
    selectionColor_ = button(SelectionCommand::Color, uiText("样式"), {});
    selectionColor_->setObjectName(QStringLiteral("selectionColor"));
    selectionEditText_ = button(SelectionCommand::Text, uiText("编辑文本"), [this] {
        if (const auto *object = singleSelectedObject(); object && object->kind == ObjectKind::Text)
            openTextEditor(object->points.front().position, {}, object->id);
    });
    selectionRaise_ = button(SelectionCommand::Raise, uiText("置顶"), [this] { reorderSelection(true); });
    selectionLower_ = button(SelectionCommand::Lower, uiText("置底"), [this] { reorderSelection(false); });
    row->addSpacing(4);
    button(SelectionCommand::Delete, uiText("删除"), [this] { deleteSelection(); });
    selectionBar_->hide();
    selectionPenPoint_ = new QLabel(this);
    selectionPenPoint_->setObjectName(QStringLiteral("selectionPenPoint"));
    selectionPenPoint_->setAttribute(Qt::WA_TransparentForMouseEvents);
    selectionPenPoint_->setFixedSize(10, 10);
    selectionPenPoint_->setStyleSheet(QStringLiteral("background: #192f48; border: 2px solid white; border-radius: 5px;"));
    selectionPenPoint_->hide();
    updateSystemCursor();
}

BoardCanvas::~BoardCanvas()
{
    changed = {};
    input_.detach(*this);
}

const BoardDocument &BoardCanvas::document() const { return history_.document(); }
const BoardPage &BoardCanvas::page() const { return document().pages.at(pageIndex_); }
int BoardCanvas::pageIndex() const { return pageIndex_; }
bool BoardCanvas::modified() const { return history_.modified(); }
bool BoardCanvas::canUndo() const { return history_.canUndo(); }
bool BoardCanvas::canRedo() const { return history_.canRedo(); }
bool BoardCanvas::hasSelection() const { return !selection_.isEmpty(); }
qreal BoardCanvas::zoomPercent() const { return zoom_ * 100; }

QString BoardCanvas::pressureStatus() const
{
    if (!pressureEffective_)
        return uiText("笔尖待测");
    return *pressureEffective_ ? uiText("压感有效") : uiText("固定线宽");
}

Tool BoardCanvas::visibleTool() const
{
    return penStates_.value(activeDevice_).temporary.value_or(tool_);
}

void BoardCanvas::setDocument(BoardDocument document, bool saved)
{
    if (document.pages.isEmpty())
        return;
    finishTextEdit(false);
    cancel();
    clearLaserStrokes();
    clearSelection();
    inkLayer_ = {};
    inkGeometry_.clear();
    zoomPreviewTimer_.stop();
    pageIndex_ = 0;
    history_.reset(std::move(document), saved);
    resetView();
}

void BoardCanvas::markSaved()
{
    history_.markSaved();
    announce();
}

void BoardCanvas::setMode(InputMode mode)
{
    if (mode_ == mode)
        return;
    finishTextEdit();
    resetPenState();
    mode_ = mode;
    if (!desktop_ && automaticBoardInput_) {
        boardCursorSelected_ = false;
        activateTool(mode_ == InputMode::Pen ? Tool::Cursor : boardPenTool_);
        return;
    }
    announce();
}

void BoardCanvas::setAutomaticBoardInput(bool enabled)
{
    automaticBoardInput_ = enabled;
    if (enabled && !desktop_ && mode_ == InputMode::Pen) {
        boardCursorSelected_ = false;
        activateTool(Tool::Cursor);
    }
}

void BoardCanvas::setTool(Tool tool)
{
    if (!desktop_)
        boardCursorSelected_ = tool == Tool::Cursor;
    activateTool(tool);
}

void BoardCanvas::activateTool(Tool tool)
{
    finishTextEdit();
    cancel();
    if (isEraser(tool))
        clearLaserStrokes();
    if (std::exchange(tool_, tool) != tool)
        clearPenCursor();
    if (!desktop_ && tool != Tool::Cursor)
        boardPenTool_ = tool;
    if (tool == Tool::Text)
        clearSelection();
    if (tool == Tool::RectangleSelection || tool == Tool::Lasso)
        sideSelectionShape_ = tool;
    announce();
}

void BoardCanvas::setBrushWidth(qreal uiWidth)
{
    brush_.maximumWidth = std::clamp(uiWidth, 1.0, 60.0);
    brush_.minimumWidth = brush_.maximumWidth * 0.18;
}

void BoardCanvas::setPressureCurve(qreal exponent)
{
    brush_.pressureExponent = std::clamp(exponent, 0.2, 4.0);
}

void BoardCanvas::setEraserRadius(qreal radius)
{
    const auto bounded = std::clamp(radius, 2.0, 80.0);
    if (eraserRadius_ == bounded)
        return;
    const auto previous = penCursorBounds();
    eraserRadius_ = bounded;
    if (penCursor_ && penCursorTool_ == Tool::PointEraser)
        update(QRegion(previous).united(penCursorBounds()));
    else if (cursor().shape() != Qt::BlankCursor)
        updateSystemCursor();
}

void BoardCanvas::setSwatch(const QColor &color)
{
    if (hasSelection())
        setSelectionColor(color);
    else if (tool_ == Tool::Highlighter)
        setHighlighterColor(color);
    else
        setBrushColor(color);
}

void BoardCanvas::setBrushColor(const QColor &color)
{
    if (!color.isValid() || color_ == color)
        return;
    color_ = color;
    if (penCursor_ && penCursorTool_ != Tool::Laser)
        update(penCursorBounds());
    else if (cursor().shape() != Qt::BlankCursor)
        updateSystemCursor();
}

void BoardCanvas::setHighlighterColor(const QColor &color)
{
    if (!color.isValid() || highlighterColor_ == color)
        return;
    highlighterColor_ = color;
    if (penCursor_ && penCursorTool_ == Tool::Highlighter)
        update(penCursorBounds());
    else if (cursor().shape() != Qt::BlankCursor)
        updateSystemCursor();
}

void BoardCanvas::setHighlighterWidth(qreal width)
{
    highlighterWidth_ = std::clamp(width, 1.0, 60.0);
}

void BoardCanvas::setLaserColor(const QColor &color)
{
    if (!color.isValid() || laserColor_ == color)
        return;
    laserColor_ = color;
    if (penCursor_ && penCursorTool_ == Tool::Laser)
        update(penCursorBounds());
}

void BoardCanvas::setBackground(const QColor &color)
{
    if (desktop_ || page().background == color)
        return;
    finishTextEdit();
    cancel();
    auto document = history_.document();
    document.pages[pageIndex_].background = color;
    commit(std::move(document));
}

void BoardCanvas::setPageIndex(int index)
{
    if (index < 0 || index >= document().pages.size() || index == pageIndex_)
        return;
    finishTextEdit();
    cancel();
    clearLaserStrokes();
    clearSelection();
    pageIndex_ = index;
    resetView();
}

void BoardCanvas::appendPage()
{
    BoardPage newPage;
    newPage.background = page().background;
    insertPages({std::move(newPage)});
}

bool BoardCanvas::insertPages(QList<BoardPage> pages, QString *error)
{
    if (desktop_ || pages.isEmpty())
        return false;
    finishTextEdit();
    auto document = history_.document();
    int index = pageIndex_ + 1;
    for (auto &newPage : pages)
        document.pages.insert(index++, std::move(newPage));
    QString reason;
    if (!boardFitsStorage(document, reason)) {
        if (error)
            *error = reason;
        else
            QToolTip::showText(mapToGlobal(rect().center()), reason, this);
        return false;
    }
    cancel();
    clearLaserStrokes();
    clearSelection();
    ++pageIndex_;
    history_.commit(std::move(document));
    resetView();
    return true;
}

bool BoardCanvas::moveAnnotationsToBoard(const QList<BoardCanvas *> &sources, QString &error)
{
    if (desktop_ || std::any_of(sources.cbegin(), sources.cend(), [](const auto *source) {
            return !source || !source->desktop_;
        }))
        return false;
    finishTextEdit();
    const auto background = whiteboardBackground();
    QList<BoardPage> pages;
    for (auto *source : sources) {
        source->finishTextEdit();
        if (source->page().objects.isEmpty())
            continue;
        auto transferred = source->page();
        transferred.id = QUuid::createUuid();
        transferred.name = uiText("屏幕批注");
        transferred.background = background;
        for (auto &object : transferred.objects)
            object.id = QUuid::createUuid();
        pages.append(std::move(transferred));
    }
    if (pages.isEmpty())
        return false;

    if (!insertPages(std::move(pages), &error))
        return false;
    for (auto *source : sources)
        source->clearPage();
    return true;
}

bool BoardCanvas::duplicatePage(QString &error)
{
    if (desktop_)
        return false;
    finishTextEdit();
    auto duplicate = page();
    duplicate.id = QUuid::createUuid();
    for (auto &object : duplicate.objects)
        object.id = QUuid::createUuid();
    return insertPages({std::move(duplicate)}, &error);
}

void BoardCanvas::movePage(int from, int to)
{
    if (desktop_ || from == to || from < 0 || to < 0 || from >= document().pages.size() || to >= document().pages.size())
        return;
    finishTextEdit();
    auto updated = document();
    const auto visible = page().id;
    updated.pages.move(from, to);
    const auto current = std::find_if(updated.pages.cbegin(), updated.pages.cend(),
                                      [&visible](const BoardPage &page) { return page.id == visible; });
    pageIndex_ = static_cast<int>(std::distance(updated.pages.cbegin(), current));
    commit(std::move(updated));
}

void BoardCanvas::renamePage(const QUuid &id, QString name)
{
    if (desktop_)
        return;
    finishTextEdit();
    name = name.simplified().left(MaximumBoardPageName);
    auto updated = document();
    const auto item = std::find_if(updated.pages.cbegin(), updated.pages.cend(),
                                   [&id](const BoardPage &page) { return page.id == id; });
    if (item == updated.pages.cend() || item->name == name)
        return;
    updated.pages[std::distance(updated.pages.cbegin(), item)].name = std::move(name);
    commit(std::move(updated), true);
}

void BoardCanvas::deletePage()
{
    if (desktop_ || document().pages.size() <= 1)
        return;
    finishTextEdit();
    cancel();
    clearLaserStrokes();
    clearSelection();
    auto document = history_.document();
    document.pages.removeAt(pageIndex_);
    pageIndex_ = std::min(pageIndex_, static_cast<int>(document.pages.size() - 1));
    history_.commit(std::move(document));
    resetView();
}

void BoardCanvas::clearPage()
{
    finishTextEdit();
    clearLaserStrokes();
    if (page().objects.isEmpty())
        return;
    cancel();
    clearSelection();
    auto document = history_.document();
    document.pages[pageIndex_].objects.clear();
    commit(std::move(document));
}

void BoardCanvas::undo()
{
    finishTextEdit();
    const auto visible = page().id;
    cancel();
    if (history_.undo())
        afterRevision(visible, pageIndex_);
}

void BoardCanvas::redo()
{
    finishTextEdit();
    const auto visible = page().id;
    cancel();
    if (history_.redo())
        afterRevision(visible, pageIndex_);
}

void BoardCanvas::resetView()
{
    zoomPreviewTimer_.stop();
    pan_ = {};
    fitted_ = true;
    zoom_ = desktop_ ? 1 : std::max(0.05, std::min(width() / page().size.width(), height() / page().size.height()));
    announce();
}

void BoardCanvas::saveSelection()
{
    const auto objects = selectedObjects();
    const auto bounds = objectBounds(objects).adjusted(-2, -2, 2, 2);
    if (objects.isEmpty() || bounds.isEmpty())
        return;
    auto *mime = new QMimeData;
    mime->setData(ClipboardFormat, encodeClipboard(objects));
    if (objects.size() == 1 && objects.first().kind == ObjectKind::Text)
        mime->setText(objects.first().text);
    const qreal scale = std::min(2.0, 3072.0 / std::max(bounds.width(), bounds.height()));
    QImage image(qCeil(bounds.width() * scale), qCeil(bounds.height() * scale), QImage::Format_ARGB32_Premultiplied);
    if (!image.isNull()) {
        image.fill(Qt::transparent);
        QPainter painter(&image);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.scale(scale, scale);
        painter.translate(-bounds.topLeft());
        paintObjects(painter, objects);
        painter.end();
        mime->setImageData(image);
        QByteArray png;
        QBuffer stream(&png);
        if (stream.open(QIODevice::WriteOnly) && image.save(&stream, "PNG"))
            mime->setData("image/png", png);
    }
    QApplication::clipboard()->setMimeData(mime);
}

bool BoardCanvas::canPaste() const
{
    const auto *mime = QApplication::clipboard()->mimeData();
    return mime && (mime->hasFormat(ClipboardFormat) || mime->hasImage() || mime->hasText()
        || std::any_of(ClipboardImageFormats.cbegin(), ClipboardImageFormats.cend(),
                       [mime](const QString &format) { return mime->hasFormat(format); }));
}

bool BoardCanvas::pasteSelection(std::optional<QPointF> target)
{
    const auto *mime = QApplication::clipboard()->mimeData();
    if (!mime)
        return false;
    const auto showMessage = [this](const QString &message) {
        QToolTip::showText(mapToGlobal(rect().center()), message, this);
    };
    auto copies = mime->hasFormat(ClipboardFormat) ? decodeClipboard(mime->data(ClipboardFormat)) : std::nullopt;
    if (!copies || copies->isEmpty()) {
        const auto center = target.value_or(rect().center());
        if (auto image = clipboardImage(*mime); !image.isNull()) {
            QString reason;
            if (insertImage(std::move(image), center, &reason))
                return true;
            showMessage(reason);
            return false;
        }
        if (!mime->hasText())
            return false;
        auto text = mime->text().replace(QStringLiteral("\r\n"), QStringLiteral("\n"))
            .replace(u'\r', u'\n').replace(u'\u2028', u'\n').replace(u'\u2029', u'\n');
        if (text.trimmed().isEmpty())
            return false;
        if (text.size() > MaximumBoardTextLength) {
            showMessage(uiText("文本最多支持 %1 个字符。").arg(MaximumBoardTextLength));
            return false;
        }
        BoardObject object;
        object.kind = ObjectKind::Text;
        object.color = inkColor();
        object.text = std::move(text);
        const auto font = object.textFont(qRound(object.textSize));
        const QFontMetricsF metrics(font);
        qreal longest = 0;
        for (const auto &line : boardTextLines(object.text, font, 0))
            longest = std::max(longest, metrics.horizontalAdvance(line));
        object.textBox = {std::min(longest + 6, std::max(1.0, width() * 0.65 / zoom_)), metrics.lineSpacing()};
        object.points.append({QPointF{}, {}});
        copies = QList{std::move(object)};
        target = center;
    }
    if (const qint64 pixels = boardImagePixels(*copies); pixels && pixels > availableImagePixels()) {
        showMessage(uiText("工程中的图片已达到容量上限。"));
        return false;
    }
    finishTextEdit();
    cancel();
    const QPointF offset = target ? modelPosition(*target) - objectBounds(*copies).center() : QPointF(24, 24);
    QSet<QUuid> pasted;
    auto document = history_.document();
    auto &objects = document.pages[pageIndex_].objects;
    for (auto &copy : *copies) {
        copy.id = QUuid::createUuid();
        copy.transform(1, {}, offset);
        pasted.insert(copy.id);
        objects.append(std::move(copy));
    }
    QString reason;
    if (!boardFitsStorage(document, reason)) {
        showMessage(reason);
        return false;
    }
    clearSelection();
    selection_ = std::move(pasted);
    commit(std::move(document));
    return true;
}

qint64 BoardCanvas::availableImagePixels() const
{
    qint64 available = MaximumBoardImagePixels;
    for (const auto &page : document().pages)
        available -= boardImagePixels(page.objects);
    return available;
}

bool BoardCanvas::insertImage(QImage image, std::optional<QPointF> target, QString *error)
{
    if (image.width() > MaximumBoardImageSide || image.height() > MaximumBoardImageSide) {
        const auto size = image.size().scaled(MaximumBoardImageSide, MaximumBoardImageSide, Qt::KeepAspectRatio);
        image = image.scaled(size.expandedTo(QSize(1, 1)), Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    }
    if (image.isNull() || qint64(image.width()) * image.height() > availableImagePixels()) {
        if (error)
            *error = uiText("工程中的图片已达到容量上限。");
        return false;
    }
    finishTextEdit();
    cancel();
    const auto viewport = transform().inverted().mapRect(QRectF(rect()));
    const auto limit = viewport.size() * 0.65;
    QSizeF size = image.size();
    if (size.width() > limit.width() || size.height() > limit.height())
        size.scale(limit, Qt::KeepAspectRatio);
    const auto center = target ? modelPosition(*target) : viewport.center();
    const auto position = center - QPointF(size.width() / 2, size.height() / 2);

    BoardObject object;
    object.kind = ObjectKind::Image;
    object.image = std::move(image);
    object.points = {{position, {}}, {position + QPointF(size.width(), size.height()), {}}};
    const auto inserted = object.id;
    auto document = history_.document();
    document.pages[pageIndex_].objects.append(std::move(object));
    QString reason;
    if (!boardFitsStorage(document, reason)) {
        if (error)
            *error = reason;
        return false;
    }
    clearSelection();
    selection_.insert(inserted);
    commit(std::move(document));
    return true;
}

void BoardCanvas::reorderSelection(bool front)
{
    if (!hasSelection())
        return;
    const auto predicate = [this, front](const BoardObject &object) { return selection_.contains(object.id) != front; };
    const auto &current = page().objects;
    if (std::is_partitioned(current.cbegin(), current.cend(), predicate))
        return;
    cancel();
    auto document = history_.document();
    auto &objects = document.pages[pageIndex_].objects;
    std::stable_partition(objects.begin(), objects.end(), predicate);
    commit(std::move(document));
}

void BoardCanvas::deleteSelection()
{
    if (!hasSelection())
        return;
    cancel();
    auto document = history_.document();
    document.pages[pageIndex_].objects.removeIf([this](const auto &object) { return selection_.contains(object.id); });
    clearSelection();
    commit(std::move(document));
}

BoardCanvas::SelectionStyle BoardCanvas::selectionStyle() const
{
    SelectionStyle result;
    bool first = true;
    for (const auto &object : page().objects) {
        if (!selection_.contains(object.id) || object.kind == ObjectKind::Image)
            continue;
        const auto rgb = QColor::fromRgb(object.color.rgb());
        if (first)
            result.color = rgb;
        else if (result.color != rgb)
            result.color = QColor{};
        first = false;
        if (!result.maximumWidth && object.kind != ObjectKind::Text)
            result.maximumWidth = object.brush.maximumWidth;
    }
    return result;
}

void BoardCanvas::setSelectionWidth(qreal maximumWidth)
{
    if (!hasSelection() || !(maximumWidth >= 1 && maximumWidth <= 60))
        return;
    cancel();
    auto document = history_.document();
    bool altered = false;
    for (auto &object : document.pages[pageIndex_].objects) {
        if (object.kind == ObjectKind::Image || object.kind == ObjectKind::Text || !selection_.contains(object.id))
            continue;
        auto &brush = object.brush;
        if (brush.maximumWidth <= 0 || qFuzzyCompare(brush.maximumWidth, maximumWidth))
            continue;
        // Preserve the original pressure response, including constant-width highlighters.
        brush.minimumWidth = std::max(MinimumBoardDimension, maximumWidth * (brush.minimumWidth / brush.maximumWidth));
        brush.maximumWidth = maximumWidth;
        altered = true;
    }
    if (altered)
        commit(std::move(document));
}

void BoardCanvas::setSelectionColor(const QColor &color)
{
    if (!hasSelection() || !color.isValid())
        return;
    cancel();
    auto document = history_.document();
    bool altered = false;
    for (auto &object : document.pages[pageIndex_].objects) {
        if (object.kind == ObjectKind::Image || !selection_.contains(object.id))
            continue;
        auto replacement = color;
        if (object.kind == ObjectKind::Stroke && object.color.alpha() < 255 && color.alpha() == 255)
            replacement.setAlpha(object.color.alpha());
        if (object.color != replacement) {
            object.color = replacement;
            altered = true;
        }
    }
    if (altered)
        commit(std::move(document));
}

void BoardCanvas::resetPenState()
{
    cancel();
    clearPenCursor();
    if (penButton_)
        penButton_->setDown(false);
    penButton_.clear();
    penButtonPointer_ = 0;
    penStates_.clear();
    bindings_.clear();
    activeDevice_ = 0;
    penPointer_ = 0;
    lightEraseContact_ = false;
    lightEraseAwaitingRelease_.reset();
    suppressPenUntilUp_ = false;
    announce();
}

void BoardCanvas::clearPenCursor(bool keepSystemHidden)
{
    if (penCursor_) {
        const auto dirty = penCursorBounds();
        penCursor_.reset();
        update(dirty);
    }
    updateSelectionPenFeedback();
    updateSystemCursor(keepSystemHidden);
}

void BoardCanvas::updateSystemCursor(bool hidden)
{
    const auto shape = hidden ? Qt::BlankCursor : mousePan_ ? Qt::ClosedHandCursor
                                       : tool_ == Tool::Text ? Qt::IBeamCursor : Qt::ArrowCursor;
    if (shape == Qt::ArrowCursor && mode_ == InputMode::Hand && (!desktop_ || desktopCapture_)
        && (tool_ == Tool::Pen || tool_ == Tool::Highlighter || isEraser(tool_))) {
        const auto ink = toolCursorInk(tool_);
        const qreal radius = tool_ == Tool::PointEraser ? eraserRadius_ : tool_ == Tool::WholeEraser ? 6 : 0;
        if (handCursorInk_ != ink || handCursorRadius_ != radius) {
            const int center = qCeil(std::max(radius, 4.0)) + 2;
            QPixmap icon(2 * center + 1, 2 * center + 1);
            icon.fill(Qt::transparent);
            QPainter painter(&icon);
            painter.setRenderHint(QPainter::Antialiasing);
            paintToolCursor(painter, QPointF(center + 0.5, center + 0.5), ink, radius);
            painter.end();
            handCursor_ = QCursor(icon, center, center);
            handCursorInk_ = ink;
            handCursorRadius_ = radius;
        }
        if (cursor() != handCursor_)
            setCursor(handCursor_);
    } else if (cursor().shape() != shape) {
        setCursor(shape);
    }
}

QRect BoardCanvas::penCursorBounds() const
{
    if (!penCursor_)
        return {};
    const qreal radius = penCursorTool_ == Tool::PointEraser ? eraserRadius_ + 3 : 9;
    return QRectF(*penCursor_ - QPointF(radius, radius), QSizeF(2 * radius, 2 * radius)).toAlignedRect();
}

QColor BoardCanvas::toolCursorInk(Tool tool) const
{
    switch (tool) {
    case Tool::Pen:
    case Tool::Line:
    case Tool::Rectangle:
    case Tool::Ellipse:
    case Tool::Text:
        return inkColor();
    case Tool::Laser:
        return laserColor_;
    case Tool::Highlighter:
        return highlighterColor_;
    default:
        return {};
    }
}

void BoardCanvas::setPenCursor(QPointF position, Tool tool)
{
    if (penCursor_ == position && penCursorTool_ == tool)
        return;
    const auto previous = penCursorBounds();
    if (!penCursor_)
        setCursor(Qt::BlankCursor);
    penCursor_ = position;
    penCursorTool_ = tool;
    updateSelectionPenFeedback();
    update(QRegion(previous).united(penCursorBounds()));
}

void BoardCanvas::updateSelectionPenFeedback()
{
    const bool onBar = penCursor_ && selectionBar_->isVisible()
        && QRectF(selectionBar_->geometry()).contains(*penCursor_);
    auto *hovered = onBar ? selectionButtonAt(*penCursor_) : nullptr;
    if (hoveredSelectionButton_ != hovered) {
        const auto restyle = [](QPushButton *button, bool active) {
            if (!button)
                return;
            button->setProperty("penHover", active);
            button->style()->unpolish(button);
            button->style()->polish(button);
            button->update();
        };
        restyle(hoveredSelectionButton_, false);
        hoveredSelectionButton_ = hovered;
        restyle(hovered, true);
    }
    if (onBar) {
        selectionPenPoint_->move(penCursor_->toPoint() - QPoint(5, 5));
        selectionPenPoint_->raise();
    }
    if (selectionPenPoint_->isHidden() == onBar) {
        selectionPenPoint_->setVisible(onBar);
        update(penCursorBounds());
    }
}

void BoardCanvas::previewPopupPen(QPointF local)
{
    if (QRectF(rect()).contains(local)) {
        const auto tool = visibleTool();
        setPenCursor(local, toolCursorInk(tool).isValid() ? tool : Tool::Pen);
    }
    else
        clearPenCursor();
}

void BoardCanvas::connectNativeInput(bool enabled)
{
    if (enabled)
        input_.attach(*this, [this](const PenSample &sample) { onPen(sample); }, true);
    else
        input_.detach(*this);
}

void BoardCanvas::resizeDesktopPage(QSize size)
{
    if (!desktop_ || page().size == size || size.isEmpty())
        return;
    history_.resizePage(page().id, size);
    resetPenState();
}

void BoardCanvas::setDesktopCapture(bool enabled)
{
    if (!desktop_ || desktopCapture_ == enabled)
        return;
    if (!enabled) {
        finishTextEdit();
        connectNativeInput(false);
    }
    resetPenState();
    desktopCapture_ = enabled;
    if (enabled)
        connectNativeInput(true);
    updateDesktopInputStyle();
    announce();
}

void BoardCanvas::updateDesktopInputStyle()
{
    const auto window = reinterpret_cast<HWND>(internalWinId());
    if (!window)
        return;
    // Keep the displayed layered window and its pixels in place while changing input ownership.
    const auto style = GetWindowLongPtrW(window, GWL_EXSTYLE);
    auto target = desktopCapture_ ? style & ~WS_EX_TRANSPARENT : style | WS_EX_TRANSPARENT;
    target = textEdit_ ? target & ~WS_EX_NOACTIVATE : target | WS_EX_NOACTIVATE;
    if (style != target)
        SetWindowLongPtrW(window, GWL_EXSTYLE, target);
}

bool BoardCanvas::event(QEvent *event)
{
    switch (event->type()) {
    case QEvent::WinIdChange:
        if (desktop_)
            updateDesktopInputStyle();
        break;
    case QEvent::TouchBegin:
    case QEvent::TouchUpdate:
    case QEvent::TouchEnd:
    case QEvent::TouchCancel:
        touch(*static_cast<QTouchEvent *>(event));
        return true;
    case QEvent::NativeGesture: {
        auto &gesture = *static_cast<QNativeGestureEvent *>(event);
        if (!desktop_ && gesture.gestureType() == Qt::ZoomNativeGesture) {
            zoomAt(gesture.position(), std::exp(gesture.value()));
            event->accept();
            return true;
        }
        break;
    }
    case QEvent::WindowDeactivate:
        finishTextEdit();
        resetPenState();
        break;
    case QEvent::Hide:
        finishTextEdit();
        break;
    case QEvent::UngrabMouse:
        if (gesture_.source == Source::Mouse || mousePan_)
            cancel();
        break;
    default:
        break;
    }
    return QWidget::event(event);
}

bool BoardCanvas::nativeEvent(const QByteArray &type, void *message, qintptr *result)
{
    if (desktop_ && !textEdit_ && type == "windows_generic_MSG"
        && static_cast<const MSG *>(message)->message == WM_MOUSEACTIVATE) {
        if (result)
            *result = MA_NOACTIVATE;
        return true;
    }
    return QWidget::nativeEvent(type, message, result);
}

bool BoardCanvas::eventFilter(QObject *watched, QEvent *event)
{
    if (textEdit_ && watched == textEdit_->editor->viewport() && event->type() == QEvent::MouseButtonPress)
        textEdit_->sizeToggle->setChecked(false);
    if (textEdit_ && (event->type() == QEvent::KeyPress || event->type() == QEvent::ShortcutOverride)) {
        const auto *key = static_cast<QKeyEvent *>(event);
        if (key->modifiers() == Qt::ControlModifier) {
            QToolButton *format = nullptr;
            switch (key->key()) {
            case Qt::Key_B: format = textEdit_->bold; break;
            case Qt::Key_I: format = textEdit_->italic; break;
            case Qt::Key_U: format = textEdit_->underline; break;
            }
            if (format) {
                if (event->type() == QEvent::KeyPress && !key->isAutoRepeat())
                    format->click();
                event->accept();
                return true;
            }
        }
        const bool cancelEdit = key->key() == Qt::Key_Escape;
        const bool applyEdit = key->modifiers().testFlag(Qt::ControlModifier)
            && (key->key() == Qt::Key_Return || key->key() == Qt::Key_Enter);
        if (cancelEdit || applyEdit) {
            if (event->type() == QEvent::KeyPress) {
                if (cancelEdit && textEdit_->sizeToggle->isChecked())
                    textEdit_->sizeToggle->setChecked(false);
                else
                    finishTextEdit(!cancelEdit);
            }
            event->accept();
            return true;
        }
    }
    return QWidget::eventFilter(watched, event);
}

bool BoardCanvas::inkLayerMatches() const
{
    const qreal ratio = devicePixelRatioF();
    return !inkLayer_.isNull() && inkLayer_.size() == QSize(qCeil(width() * ratio), qCeil(height() * ratio))
        && inkLayer_.devicePixelRatio() == ratio && inkLayerView_ == transform() && inkLayerPage_ == page().id;
}

bool BoardCanvas::eraseLayerMatches(const Gesture &gesture) const
{
    return !gesture.eraseLayer.isNull() && gesture.eraseLayerView == inkLayerView_
        && gesture.eraseLayer.size() == inkLayer_.size()
        && gesture.eraseLayer.devicePixelRatio() == inkLayer_.devicePixelRatio();
}

static void paintInkLayer(QImage &layer, const QTransform &view, const QList<BoardObject> &objects,
                          const QRegion &dirty, BoardGeometryCache &geometry, QUuid hidden = {},
                          const QList<QRectF> *bounds = nullptr)
{
    if (layer.isNull() || dirty.isEmpty())
        return;
    QPainter painter(&layer);
    painter.setClipRegion(dirty);
    painter.setCompositionMode(QPainter::CompositionMode_Source);
    painter.fillRect(dirty.boundingRect(), Qt::transparent);
    painter.setCompositionMode(QPainter::CompositionMode_SourceOver);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setTransform(view);
    for (qsizetype i = 0; i < objects.size(); ++i) {
        const auto &object = objects.at(i);
        if (object.id == hidden)
            continue;
        const auto modelBounds = bounds ? bounds->at(i) : geometry.bounds(object);
        const auto pixels = view.mapRect(modelBounds).adjusted(-2, -2, 2, 2).toAlignedRect();
        if (dirty.intersects(pixels))
            paintObject(painter, object, &geometry);
    }
}

static void shiftInkPixels(QImage &layer, QRect overlap, QPoint delta)
{
    auto *pixels = layer.bits();
    const auto stride = layer.bytesPerLine();
    const auto width = qsizetype(overlap.width()) * sizeof(QRgb);
    const auto copyRow = [&](int y) {
        auto *target = pixels + y * stride + qsizetype(overlap.left()) * sizeof(QRgb);
        const auto *source = pixels + (y - delta.y()) * stride
            + qsizetype(overlap.left() - delta.x()) * sizeof(QRgb);
        std::memmove(target, source, width);
    };
    if (delta.y() > 0) {
        for (int y = overlap.bottom(); y >= overlap.top(); --y)
            copyRow(y);
    } else {
        for (int y = overlap.top(); y <= overlap.bottom(); ++y)
            copyRow(y);
    }
}

void BoardCanvas::rebuildInkLayer()
{
    zoomPreviewTimer_.stop();
    const qreal ratio = devicePixelRatioF();
    const QSize pixels(qCeil(width() * ratio), qCeil(height() * ratio));
    const auto view = transform();
    const auto delta = QPointF(view.dx() - inkLayerView_.dx(), view.dy() - inkLayerView_.dy());
    const auto pixelDelta = (delta * ratio).toPoint();
    QRegion dirty(rect());
    bool reused = false;
    // Keep the backing buffer and repaint only strips exposed by an integer device-pixel shift.
    if (!inkLayer_.isNull() && inkLayer_.size() == pixels && inkLayer_.devicePixelRatio() == ratio
        && inkLayerPage_ == page().id && view.m11() == inkLayerView_.m11()
        && QLineF(delta * ratio, QPointF(pixelDelta)).length() < 1e-6) {
        const auto shift = QPointF(pixelDelta) / ratio;
        const auto shared = QRectF(rect()).translated(shift).intersected(rect());
        const QPoint topLeft(qCeil(shared.left()), qCeil(shared.top()));
        const QRect overlap(topLeft, QSize(qFloor(shared.right()) - topLeft.x(), qFloor(shared.bottom()) - topLeft.y()));
        if (!overlap.isEmpty()) {
            const QRect deviceRect(QPoint{}, pixels);
            shiftInkPixels(inkLayer_, deviceRect.intersected(deviceRect.translated(pixelDelta)), pixelDelta);
            dirty -= overlap;
            reused = true;
        }
    }
    if (!reused) {
        inkLayer_ = QImage(pixels, QImage::Format_ARGB32_Premultiplied);
        if (inkLayer_.isNull())
            return;
        inkLayer_.setDevicePixelRatio(ratio);
        inkLayer_.fill(Qt::transparent);
    }
    inkLayerView_ = view;
    inkLayerPage_ = page().id;
    const auto &objects = page().objects;
    if (committedInkBoundsRevision_ != revision() || committedInkBoundsPage_ != inkLayerPage_) {
        committedInkBounds_.clear();
        committedInkBounds_.reserve(objects.size());
        for (const auto &object : objects)
            committedInkBounds_.append(inkGeometry_.bounds(object));
        committedInkBoundsRevision_ = revision();
        committedInkBoundsPage_ = inkLayerPage_;
    }
    paintInkLayer(inkLayer_, inkLayerView_, objects, dirty, inkGeometry_,
                  textEdit_ ? textEdit_->object.id : QUuid{}, &committedInkBounds_);
}

BoardCanvas::MovePreviewKey BoardCanvas::movePreviewKey() const
{
    return {transform(), size(), devicePixelRatioF(), page().id, revision(), selection_};
}

void BoardCanvas::requestMovePreview()
{
    if (!hasSelection() || textEdit_)
        return;

    const auto key = movePreviewKey();
    if (movePreview_ && movePreview_->key == key)
        return;
    if (movePreviewPending_)
        return;
    if (selection_.size() == page().objects.size() && inkLayerMatches()) {
        const auto bounds = gesture_.action == Action::Move ? gesture_.moveBounds : selectionModelBounds();
        if (QRectF(rect()).contains(key.view.mapRect(bounds).adjusted(-2, -2, 2, 2))) {
            movePreview_ = MovePreview{key, {MoveLayer{{}, inkLayer_, true}}};
            return;
        }
    }

    movePreviewPending_ = true;
    auto *watcher = new QFutureWatcher<QList<MoveLayer>>(this);
    connect(watcher, &QFutureWatcher<QList<MoveLayer>>::finished, this, [this, watcher, key] {
        movePreviewPending_ = false;
        if (key == movePreviewKey() && !textEdit_) {
            movePreview_ = MovePreview{key, watcher->result()};
            if (gesture_.action == Action::Move && !gesture_.move.isNull()) {
                update(QRegion(movePreviewPaintBounds({})).united(movePreviewPaintBounds(gesture_.move)));
            }
        } else {
            requestMovePreview();
        }
        watcher->deleteLater();
    });
    watcher->setFuture(QtConcurrent::run(&BoardCanvas::renderMoveLayers, page().objects, key));
}

QList<BoardCanvas::MoveLayer> BoardCanvas::renderMoveLayers(const QList<BoardObject> &objects,
                                                          const MovePreviewKey &key)
{
    struct Run {
        qsizetype first;
        qsizetype end;
        bool selected;
        QRectF bounds;
        QRect pixels;
    };
    QList<Run> runs;
    BoardGeometryCache geometry;
    const QRectF viewport(QPointF{}, key.size);
    // Only combine consecutive objects. This keeps ink, text and images in their original paint order.
    for (qsizetype i = 0; i < objects.size(); ++i) {
        const auto &object = objects.at(i);
        const bool selected = key.selected.contains(object.id);
        if (runs.isEmpty() || runs.constLast().selected != selected)
            runs.append(Run{i, i, selected, {}, {}});
        auto &run = runs.last();
        run.end = i + 1;
        const auto bounds = key.view.mapRect(geometry.bounds(object)).adjusted(-2, -2, 2, 2);
        run.bounds = run.bounds.united(selected ? bounds : bounds.intersected(viewport));
    }

    // Very fragmented or oversized selections use the cached vector outlines instead.
    constexpr qsizetype maxLayers = 256;
    constexpr qint64 maxPixels = 24 * 1024 * 1024;
    if (runs.size() > maxLayers)
        return {};
    qint64 remaining = maxPixels;
    for (auto &run : runs) {
        if (run.bounds.isEmpty())
            continue;
        const QRectF pixels(run.bounds.topLeft() * key.ratio, run.bounds.size() * key.ratio);
        constexpr auto maxCoordinate = std::numeric_limits<int>::max() / 2;
        if (pixels.left() < -maxCoordinate || pixels.top() < -maxCoordinate
            || pixels.right() > maxCoordinate || pixels.bottom() > maxCoordinate
            || pixels.width() * pixels.height() > remaining)
            return {};
        run.pixels = pixels.toAlignedRect();
        remaining -= qint64(run.pixels.width()) * run.pixels.height();
        if (remaining < 0)
            return {};
    }
    QList<MoveLayer> layers;
    for (const auto &run : std::as_const(runs)) {
        if (run.pixels.isEmpty())
            continue;
        QImage image(run.pixels.size(), QImage::Format_ARGB32_Premultiplied);
        if (image.isNull())
            return {};
        image.setDevicePixelRatio(key.ratio);
        image.fill(Qt::transparent);
        const auto origin = QPointF(run.pixels.topLeft()) / key.ratio;
        QPainter painter(&image);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setTransform(key.view * QTransform::fromTranslate(-origin.x(), -origin.y()));
        for (auto i = run.first; i < run.end; ++i)
            paintObject(painter, objects.at(i), &geometry);
        painter.end();
        layers.append(MoveLayer{origin, std::move(image), run.selected});
    }
    return layers;
}

void BoardCanvas::updateStrokeLayer()
{
    if (inkLayer_.isNull()) {
        gesture_.strokeLayer = {};
        return;
    }
    if (gesture_.strokeLayer.size() != inkLayer_.size() || gesture_.strokeLayerView != inkLayerView_
        || gesture_.strokeLayer.devicePixelRatio() != inkLayer_.devicePixelRatio()) {
        gesture_.strokeLayer = inkLayer_;
        gesture_.strokeLayerView = inkLayerView_;
        gesture_.strokeDirty = inkLayerView_.mapRect(gesture_.strokeBounds).adjusted(-2, -2, 2, 2).toAlignedRect();
    }
    const auto dirty = std::exchange(gesture_.strokeDirty, QRegion{}).intersected(rect());
    if (dirty.isEmpty())
        return;

    QPainter painter(&gesture_.strokeLayer);
    if (!painter.isActive()) {
        gesture_.strokeLayer = {};
        return;
    }
    painter.setClipRegion(dirty);
    // Restore the committed ink before redrawing the stroke, so each translucent overlap is composed once.
    painter.setCompositionMode(QPainter::CompositionMode_Source);
    painter.drawImage(QPointF(), inkLayer_);
    painter.setCompositionMode(QPainter::CompositionMode_SourceOver);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setTransform(inkLayerView_);
    const auto modelClip = inkLayerView_.inverted().mapRect(QRectF(dirty.boundingRect()).adjusted(-2, -2, 2, 2));
    paintStroke(painter, gesture_.strokeChunks, modelClip, gesture_.drawing.color);
}

void BoardCanvas::maskErasedSegment(QPointF from, QPointF to)
{
    if (gesture_.eraseLayer.isNull())
        return;
    const auto radius = gesture_.eraseRadius;
    QPainter painter(&gesture_.eraseLayer);
    painter.setTransform(gesture_.eraseLayerView);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setCompositionMode(QPainter::CompositionMode_DestinationOut);
    if (from == to) {
        painter.setPen(Qt::NoPen);
        painter.setBrush(Qt::black);
        painter.drawEllipse(from, radius, radius);
    } else {
        painter.setPen(QPen(Qt::black, 2 * radius, Qt::SolidLine, Qt::RoundCap));
        painter.drawLine(from, to);
    }
}

void BoardCanvas::ensureEraseLayer()
{
    if (!inkLayerMatches())
        rebuildInkLayer();
    if (eraseLayerMatches(gesture_))
        return;
    gesture_.eraseLayer = inkLayer_;
    gesture_.eraseLayerView = inkLayerView_;
    if (gesture_.eraseChanged) {
        paintInkLayer(gesture_.eraseLayer, gesture_.eraseLayerView, gesture_.erased->pages.at(pageIndex_).objects,
                      QRegion(rect()), inkGeometry_);
    }
    if (gesture_.eraseTrace.isEmpty())
        return;
    auto previous = gesture_.eraseTrace.constFirst();
    for (const auto &point : std::as_const(gesture_.eraseTrace)) {
        maskErasedSegment(previous, point);
        previous = point;
    }
}

void BoardCanvas::paintEvent(QPaintEvent *event)
{
    QPainter painter(this);
    if (!desktop_)
        painter.fillRect(event->rect(), whiteboardBackground());
    else {
        painter.setCompositionMode(QPainter::CompositionMode_Source);
        painter.fillRect(event->rect(), QColor(0, 0, 0, 1));
        painter.setCompositionMode(QPainter::CompositionMode_SourceOver);
    }
    painter.setRenderHint(QPainter::Antialiasing);
    const auto view = transform();
    const bool moving = gesture_.action == Action::Move && !gesture_.move.isNull();
    bool hasMoveLayers = false;
    bool waitingForMoveLayers = false;
    if (moving) {
        requestMovePreview();
        waitingForMoveLayers = !movePreview_ || movePreview_->key != movePreviewKey();
        const auto offset = gesture_.move * view.m11();
        painter.setRenderHint(QPainter::SmoothPixmapTransform);
        if (!waitingForMoveLayers) {
            hasMoveLayers = !movePreview_->layers.isEmpty();
            for (const auto &layer : movePreview_->layers)
                painter.drawImage(layer.origin + (layer.selected ? offset : QPointF{}), layer.image);
        } else if (selection_.size() == page().objects.size() && inkLayerMatches()) {
            // The whole visible page can already move from the committed layer.
            // The worker supplies any portions that were originally outside the viewport.
            painter.drawImage(offset, inkLayer_);
            hasMoveLayers = true;
        }
        painter.setRenderHint(QPainter::SmoothPixmapTransform, false);
    }
    // Keep the committed ink visible and move the outline immediately while the worker renders the layers.
    const bool transforming = (moving && (!waitingForMoveLayers || hasMoveLayers))
        || gesture_.action == Action::Scale || gesture_.action == Action::Rotate;
    const bool erasing = gesture_.eraseChanged;
    const bool previewZoom = zoomPreviewTimer_.isActive() && gesture_.source == Source::None
        && !inkLayer_.isNull() && inkLayerPage_ == page().id && view.m11() != inkLayerView_.m11();
    if (previewZoom) {
        painter.save();
        painter.setRenderHint(QPainter::SmoothPixmapTransform);
        painter.translate(view.map(inkLayerView_.inverted().map(QPointF())));
        const qreal scale = view.m11() / inkLayerView_.m11();
        painter.scale(scale, scale);
        painter.drawImage(QPointF(), inkLayer_);
        painter.restore();
    } else if (!transforming) {
        if (erasing || !gesture_.eraseTrace.isEmpty())
            ensureEraseLayer();
        else if (!inkLayerMatches())
            rebuildInkLayer();
        if (gesture_.strokeChunks.size() > 1)
            updateStrokeLayer();
        const auto &eraseLayer = gesture_.eraseLayer.isNull() ? inkLayer_ : gesture_.eraseLayer;
        const auto &layer = gesture_.strokeLayer.isNull() ? eraseLayer : gesture_.strokeLayer;
        if (!layer.isNull())
            painter.drawImage(QPointF(), layer);
    }
    painter.setTransform(view);
    if (transforming ? !hasMoveLayers : (erasing ? gesture_.eraseLayer.isNull() : inkLayer_.isNull())) {
        const auto dirty = view.inverted().mapRect(QRectF(event->rect()).adjusted(-2, -2, 2, 2));
        const auto &objects = erasing ? gesture_.erased->pages.at(pageIndex_).objects : page().objects;
        for (const auto &object : objects) {
            if (textEdit_ && object.id == textEdit_->object.id)
                continue;
            if (moving && transforming && selection_.contains(object.id)) {
                if (inkGeometry_.bounds(object).translated(gesture_.move).intersects(dirty)) {
                    painter.save();
                    painter.translate(gesture_.move);
                    paintObject(painter, object, &inkGeometry_);
                    painter.restore();
                }
            } else if (transforming && selection_.contains(object.id)) {
                auto adjusted = object;
                adjusted.transform(gesture_.scale, gesture_.anchor, gesture_.move);
                adjusted.imageRotation += gesture_.rotation;
                if (adjusted.approximateBounds().intersects(dirty))
                    paintObject(painter, adjusted);
            } else if (inkGeometry_.bounds(object).intersects(dirty)) {
                paintObject(painter, object, &inkGeometry_);
            }
        }
    }
    if (gesture_.action == Action::Draw && gesture_.strokeLayer.isNull()) {
        if (gesture_.drawing.kind == ObjectKind::Stroke) {
            const auto dirty = view.inverted().mapRect(QRectF(event->rect()).adjusted(-2, -2, 2, 2));
            paintStroke(painter, gesture_.strokeChunks, dirty, gesture_.drawing.color);
        } else {
            painter.fillPath(gesture_.drawing.outline(), gesture_.drawing.color);
        }
    }

    const auto selectionColor = theme::Jade;
    const auto selectionOutline = [&](const QPainterPath &path) {
        painter.setBrush(Qt::NoBrush);
        if (desktop_) {
            painter.setPen(QPen(Qt::white, 4));
            painter.drawPath(path);
        }
        painter.setPen(QPen(selectionColor, desktop_ ? 2 : 1, Qt::DashLine));
        painter.drawPath(path);
    };
    if (gesture_.action == Action::Select) {
        painter.resetTransform();
        const auto path = view.map(marquee(gesture_));
        auto selectionFill = selectionColor;
        selectionFill.setAlpha(32);
        painter.fillPath(path, selectionFill);
        selectionOutline(path);
    } else if (gesture_.action == Action::Text && gesture_.textDragging) {
        painter.resetTransform();
        const auto bounds = textDragRect(gesture_);
        painter.setBrush(QColor(143, 208, 177, 67));
        painter.setPen(QPen(QColor(252, 255, 253, 232), 3));
        painter.drawRoundedRect(bounds, 5, 5);
        painter.setBrush(Qt::NoBrush);
        painter.setPen(QPen(theme::Jade, 1.25, Qt::DashLine));
        painter.drawRoundedRect(bounds, 5, 5);
    } else if (hasSelection() && (!desktop_ || desktopCapture_)) {
        painter.resetTransform();
        const auto bounds = visibleSelection();
        QPainterPath outline;
        if (selectionPath_.isEmpty()) {
            outline.addRect(bounds);
        } else {
            const auto viewPath = selectionTransform(gesture_.scale, gesture_.anchor, gesture_.move).map(selectionPath_);
            outline = view.map(viewPath);
        }
        selectionOutline(outline);
        painter.setPen(QPen(Qt::white, 1.2));
        painter.setBrush(selectionColor);
        painter.drawRoundedRect(scaleHandle(bounds), 2, 2);
        if (const auto *object = singleSelectedObject(); object && object->kind == ObjectKind::Image
            && gesture_.action != Action::Rotate) {
            const auto center = rotationHandle(bounds);
            const auto edge = center.y() < bounds.top() ? bounds.top() : bounds.bottom();
            painter.setPen(QPen(selectionColor, 1.5));
            painter.drawLine(QPointF(center.x(), edge), center);
            painter.setBrush(Qt::white);
            painter.drawEllipse(center, 9, 9);
            painter.drawArc(QRectF(center - QPointF(4, 4), QSizeF(8, 8)), -65 * 16, 280 * 16);
            const QPointF arrow[] = {center + QPointF(1, -5), center + QPointF(4, -3), center + QPointF(4.5, -6)};
            painter.drawPolyline(arrow, std::size(arrow));
        }
    }
    if (!laserStrokes_.isEmpty()) {
        painter.save();
        painter.resetTransform();
        painter.setOpacity(laserOpacity_);
        for (const auto &stroke : std::as_const(laserStrokes_)) {
            auto glow = stroke.color.lightness() < 78 ? QColor(232, 241, 252) : stroke.color;
            glow.setAlpha(95);
            const auto path = view.map(stroke.path);
            const auto point = view.map(stroke.start);
            const auto paintTrail = [&](qreal width, const QColor &color) {
                if (path.isEmpty()) {
                    painter.setPen(Qt::NoPen);
                    painter.setBrush(color);
                    painter.drawEllipse(point, width / 2, width / 2);
                } else {
                    painter.setBrush(Qt::NoBrush);
                    painter.setPen(QPen(color, width, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
                    painter.drawPath(path);
                }
            };
            paintTrail(12, glow);
            paintTrail(7, QColor(255, 250, 249, 226));
            paintTrail(4, stroke.color);
        }
        painter.restore();
    }
    if (penCursor_ && selectionPenPoint_->isHidden()) {
        painter.resetTransform();
        const qreal radius = penCursorTool_ == Tool::PointEraser ? eraserRadius_ : penCursorTool_ == Tool::WholeEraser ? 6 : 0;
        paintToolCursor(painter, *penCursor_, toolCursorInk(penCursorTool_), radius);
    }
}

void BoardCanvas::resizeEvent(QResizeEvent *event)
{
    QWidget::resizeEvent(event);
    if (fitted_ && !desktop_)
        resetView();
    else {
        placeSelectionBar();
        positionTextEditor();
    }
}

void BoardCanvas::mousePressEvent(QMouseEvent *event)
{
    if (event->source() == Qt::MouseEventNotSynthesized)
        useBoardMouse(event->position());
    if (textEditorPanelAt(event->position())) {
        event->accept();
        return;
    }
    if (textEdit_ && event->button() == Qt::LeftButton) {
        if (textEdit_->sizeToggle->isChecked()) {
            textEdit_->sizeToggle->setChecked(false);
            event->accept();
            return;
        }
        start(Source::Mouse, event->position(), {}, Tool::Text);
        gesture_.textDragOnly = true;
        event->accept();
        return;
    }
    if (!desktop_ && event->button() == Qt::MiddleButton && gesture_.source == Source::None) {
        mousePan_ = event->position();
        setFocus(Qt::MouseFocusReason);
        clearPenCursor();
        event->accept();
    } else if (!mousePan_ && event->button() == Qt::LeftButton && (tool_ != Tool::Cursor || !desktop_)
               && (mode_ == InputMode::Hand || tool_ == Tool::Text || tool_ == Tool::Cursor)) {
        if (!desktop_)
            setFocus(Qt::MouseFocusReason);
        start(Source::Mouse, event->position(), {}, tool_);
        event->accept();
    } else {
        QWidget::mousePressEvent(event);
    }
}

void BoardCanvas::mouseDoubleClickEvent(QMouseEvent *event)
{
    if (!desktop_ && tool_ == Tool::Cursor && !textEdit_ && event->button() == Qt::LeftButton) {
        if (const auto *object = objectAt(modelPosition(event->position())); object && object->kind == ObjectKind::Text) {
            cancel();
            openTextEditor(object->points.front().position, {}, object->id);
            event->accept();
            return;
        }
    }
    QWidget::mouseDoubleClickEvent(event);
}

void BoardCanvas::mouseMoveEvent(QMouseEvent *event)
{
    if (event->source() == Qt::MouseEventNotSynthesized)
        useBoardMouse(event->position());
    if (mousePan_) {
        if (event->buttons().testFlag(Qt::MiddleButton)) {
            panWithMouse(event->position());
            event->accept();
            return;
        }
        mousePan_.reset();
        clearPenCursor();
    }
    if (gesture_.source == Source::Mouse) {
        move(event->position(), {});
        event->accept();
    } else {
        QWidget::mouseMoveEvent(event);
    }
}

void BoardCanvas::mouseReleaseEvent(QMouseEvent *event)
{
    if (mousePan_ && event->button() == Qt::MiddleButton) {
        panWithMouse(event->position());
        mousePan_.reset();
        clearPenCursor();
        event->accept();
    } else if (event->button() == Qt::LeftButton && gesture_.source == Source::Mouse) {
        finish(event->position());
        event->accept();
    } else {
        QWidget::mouseReleaseEvent(event);
    }
}

void BoardCanvas::wheelEvent(QWheelEvent *event)
{
    if (desktop_) {
        QWidget::wheelEvent(event);
        return;
    }
    useBoardMouse(event->position());
    const auto pixels = event->pixelDelta();
    const auto steps = event->angleDelta();
    if (event->modifiers().testFlag(Qt::ControlModifier)) {
        const qreal delta = pixels.isNull() ? steps.y() / 120.0 : pixels.y() / 70.0;
        zoomAt(event->position(), std::pow(1.16, delta));
    } else {
        panBy(pixels.isNull() ? QPointF(steps) / 2.5 : QPointF(pixels));
    }
    event->accept();
}

bool BoardCanvas::handleObjectShortcut(QKeyEvent &event)
{
    const auto *focus = QApplication::focusWidget();
    if (desktop_ || (textEdit_ && focus && (textEdit_->frame->isAncestorOf(focus)
        || textEdit_->format->isAncestorOf(focus) || textEdit_->sizeMenu->isAncestorOf(focus))))
        return false;
    const bool copy = event.matches(QKeySequence::Copy);
    const bool paste = event.matches(QKeySequence::Paste);
    const bool remove = event.matches(QKeySequence::Delete);
    if (!copy && !paste && !remove)
        return false;
    if (event.type() == QEvent::KeyPress) {
        if (copy)
            saveSelection();
        else if (paste)
            pasteSelection(rect().center());
        else
            deleteSelection();
    }
    event.accept();
    return true;
}

void BoardCanvas::keyPressEvent(QKeyEvent *event)
{
    if (handleObjectShortcut(*event))
        return;
    if (desktop_) {
        QWidget::keyPressEvent(event);
        return;
    }
    if (event->matches(QKeySequence::Undo))
        undo();
    else if (event->matches(QKeySequence::Redo))
        redo();
    else if (event->key() == Qt::Key_Escape) {
        cancel();
        clearSelection();
        announce();
    } else {
        QWidget::keyPressEvent(event);
        return;
    }
    event->accept();
}

void BoardCanvas::contextMenuEvent(QContextMenuEvent *event)
{
    if (desktop_ && (tool_ == Tool::Cursor || mode_ == InputMode::Pen)) {
        event->ignore();
        return;
    }
    QMenu menu;
    menu.setFont(theme::controlFont(font()));
    menu.setStyleSheet(QStringLiteral(
        "QMenu { background: #fefffe; color: #1e3f34; border: 1px solid #abcbbc; padding: 5px; }"
        "QMenu::item { padding: 8px 20px 8px 10px; border-radius: 7px; }"
        "QMenu::item:selected { background: #e0f4ea; }"
        "QMenu::item:disabled { color: #788b82; }"));
    auto *paste = menu.addAction(selectionCommandIcon(SelectionCommand::Paste), uiText("粘贴"));
    paste->setEnabled(canPaste());
    if (menu.exec(event->globalPos()) == paste)
        pasteSelection(event->pos());
}

PenPhase BoardCanvas::eraserPhase(const PenSample &sample, Tool tool, bool eraserPressed, bool sideEraser)
{
    const bool eraser = isEraser(tool);
    const auto force = sample.rawPressure.value_or(sample.pressure.value_or(0));
    const bool hasRawSidePressure = sideEraser && sample.rawPressure.has_value();
    const auto pressPressure = sideEraser
        ? (hasRawSidePressure ? RawSideEraserPressPressure : SideEraserPressPressure) : EraserPressPressure;
    const auto releasePressure = sideEraser
        ? (hasRawSidePressure ? RawSideEraserReleasePressure : 0) : EraserReleasePressure;
    const bool confirmedLowPressure = hasRawSidePressure && force > 0
        && sample.pressure.value_or(0) >= SideEraserPressPressure;
    const bool pressurePressed = force >= pressPressure || confirmedLowPressure;
    const bool pressureHeld = force > releasePressure || confirmedLowPressure;
    if (lightEraseAwaitingRelease_ == sample.pointer && !pressureHeld)
        lightEraseAwaitingRelease_.reset();

    if (eraserPressed && penPointer_ == sample.pointer && pressurePressed
        && (sample.phase == PenPhase::Hover || sample.phase == PenPhase::Up)) {
        lightEraseContact_ = true;
        return PenPhase::Move;
    }

    if (lightEraseContact_ && penPointer_ == sample.pointer) {
        if (sample.phase == PenPhase::Down || sample.phase == PenPhase::Move) {
            lightEraseContact_ = false;
            return PenPhase::Move;
        }
        // Releasing the side key changes tools while the same pressure contact is still active.
        if (sample.phase == PenPhase::Hover && pressureHeld)
            return PenPhase::Move;
        lightEraseContact_ = false;
        if (pressureHeld)
            lightEraseAwaitingRelease_ = sample.pointer;
        return PenPhase::Up;
    }

    if (sample.phase == PenPhase::Up && penPointer_ == sample.pointer && gesture_.action == Action::Erase
        && pressureHeld)
        lightEraseAwaitingRelease_ = sample.pointer;
    if (eraser && sample.phase == PenPhase::Hover && penPointer_ == 0 && penButtonPointer_ == 0
        && lightEraseAwaitingRelease_ != sample.pointer && pressurePressed)
        return PenPhase::Down;
    return sample.phase;
}

void BoardCanvas::penFromToolbar(const PenSample &sample)
{
    onPen(sample, true);
}

void BoardCanvas::resolveSideRelease(bool stillHeld)
{
    sideReleaseTimer_.stop();
    const auto held = std::exchange(pendingSideMask_, 0);
    auto pending = std::exchange(pendingSideSamples_, {});
    for (auto &entry : pending) {
        if (stillHeld)
            entry.sample.signalsHeld |= held;
        processPen(entry.sample, entry.fromToolbar);
    }
}

void BoardCanvas::onPen(const PenSample &sample, bool fromToolbar)
{
    if (!desktop_ && mode_ == InputMode::Pen && automaticBoardInput_ && !fromToolbar && !sample.historical
        && sample.phase != PenPhase::Cancel && !QApplication::activePopupWidget() && !QApplication::activeModalWidget()) {
        lastBoardPenPosition_ = sample.local;
        lastBoardPenTime_ = GetTickCount();
        if (tool_ == Tool::Cursor && !boardCursorSelected_ && !textEdit_ && !mousePan_ && gesture_.source == Source::None
            && (sample.phase == PenPhase::Hover || sample.phase == PenPhase::Down))
            activateTool(boardPenTool_);
    }
    const auto state = penStates_.constFind(sample.device);
    if (sample.phase == PenPhase::Cancel) {
        if (!pendingSideSamples_.isEmpty() && pendingSideSamples_.constFirst().sample.pointer == sample.pointer) {
            sideReleaseTimer_.stop();
            pendingSideSamples_.clear();
            pendingSideMask_ = 0;
        }
        processPen(sample, fromToolbar);
        return;
    }
    const bool drag = sample.pointer == penPointer_ && sample.phase == PenPhase::Move
        && gesture_.source == Source::Pen && gesture_.action == Action::Erase;
    if (state != penStates_.cend() && state->temporary == Tool::PointEraser) {
        const auto binding = bindings_.value(sample.deviceKey);
        const bool released = !(sample.signalsHeld & (binding.erase | binding.select));
        if (!pendingSideSamples_.isEmpty()) {
            const auto &first = pendingSideSamples_.constFirst().sample;
            const bool samePen = first.pointer == sample.pointer && first.device == sample.device;
            const bool withinWindow = samePen && sample.timeMs - first.timeMs < SideReleaseConfirmationMs;
            if (withinWindow && drag && released) {
                pendingSideSamples_.append({sample, fromToolbar});
                return;
            }
            resolveSideRelease(withinWindow && !released);
            processPen(sample, fromToolbar);
            return;
        }
        if (drag && released && !sample.historical && sample.rawPressure.value_or(0) > RawSideEraserReleasePressure
            && (sample.deviceName.compare(u"FJ-85", Qt::CaseInsensitive) == 0
                || sample.deviceKey.contains(u"VID_2D80&PID_8011", Qt::CaseInsensitive))) {
            pendingSideMask_ = state->held;
            pendingSideSamples_.append({sample, fromToolbar});
            sideReleaseTimer_.start(SideReleaseConfirmationMs);
            return;
        }
    }
    if (!pendingSideSamples_.isEmpty())
        resolveSideRelease(false);
    processPen(sample, fromToolbar);
}

void BoardCanvas::useBoardMouse(QPointF position)
{
    if (mode_ == InputMode::Hand) {
        if (!penPointer_ && !penButtonPointer_ && cursor().shape() == Qt::BlankCursor)
            clearPenCursor();
        return;
    }
    if (desktop_ || mode_ != InputMode::Pen || !automaticBoardInput_ || tool_ == Tool::Cursor || tool_ == Tool::Text
        || penPointer_ || penButtonPointer_ || gesture_.source != Source::None || mousePan_)
        return;
    if (lastBoardPenPosition_ && GetTickCount() - lastBoardPenTime_ < 36
        && QLineF(position, *lastBoardPenPosition_).length() <= 2)
        return;
    activateTool(Tool::Cursor);
}

void BoardCanvas::processPen(const PenSample &sample, bool fromToolbar)
{
    if (sample.phase == PenPhase::Cancel) {
        if (textEdit_ && textEdit_->penPointer == sample.pointer)
            handleTextEditorPen(sample);
        if (trackPenPosition && !fromToolbar)
            trackPenPosition(sample);
        if (penToolbar)
            penToolbar(sample);
        clearPenCursor();
        if (penButtonPointer_ == sample.pointer) {
            if (penButton_)
                penButton_->setDown(false);
            penButton_.clear();
            penButtonPointer_ = 0;
        }
        penStates_.remove(sample.device);
        if (penPointer_ == sample.pointer) {
            cancel();
            penPointer_ = 0;
            lightEraseContact_ = false;
            suppressPenUntilUp_ = false;
        }
        if (lightEraseAwaitingRelease_ == sample.pointer)
            lightEraseAwaitingRelease_.reset();
        announce();
        return;
    }
    // Coalesced hover positions lack a raw pressure reading and cannot prove a lift.
    if (sample.phase == PenPhase::Hover && sample.historical && !sample.rawPressure)
        return;
    const bool popupActive = QApplication::activePopupWidget();
    if (popupActive || QApplication::activeModalWidget()) {
        if (!popupActive || !penToolbar || !penToolbar(sample))
            clearPenCursor();
        return;
    }
    const auto priorTool = visibleTool();
    activeDevice_ = sample.device;
    auto &state = penStates_[sample.device];
    auto defaults = bindings_.constFind(sample.deviceKey);
    if (defaults == bindings_.cend())
        defaults = bindings_.insert(sample.deviceKey, loadSideBindings(sample.deviceKey));
    const quint32 relevant = sample.signalsHeld & (defaults->erase | defaults->select);
    const auto previousTemporary = state.temporary;
    if (relevant == 0) {
        state.temporary.reset();
    } else if (state.held == 0) {
        state.temporary = (relevant & defaults->erase) ? Tool::PointEraser : sideSelectionShape_;
    }
    state.held = relevant;
    const auto currentTool = desktop_ && tool_ == Tool::Cursor ? Tool::Cursor : visibleTool();
    const bool newSideSelection = state.temporary == currentTool
        && (currentTool == Tool::Lasso || currentTool == Tool::RectangleSelection);
    const bool eraserPressed = !previousTemporary && state.temporary == Tool::PointEraser
        && currentTool == Tool::PointEraser;
    const bool sideEraser = state.temporary == Tool::PointEraser || previousTemporary == Tool::PointEraser
        || (suppressPenUntilUp_ && lightEraseContact_);
    const auto phase = eraserPhase(sample, currentTool, eraserPressed, sideEraser);
    const auto position = sample.local;
    if (trackPenPosition && !fromToolbar) {
        auto trackedSample = sample;
        trackedSample.phase = phase;
        trackPenPosition(trackedSample);
    }
    if (penPointer_ == 0 && penButtonPointer_ == 0 && penToolbar && penToolbar(sample)) {
        clearPenCursor(true);
        return;
    }
    if (handleTextEditorPen(sample))
        return;
    if (eraserPressed)
        clearLaserStrokes();
    auto *button = newSideSelection ? nullptr : selectionButtonAt(position);
    const bool pressureChanged = (phase == PenPhase::Down || phase == PenPhase::Move)
        && pressureEffective_ != sample.pressure.has_value();
    if (pressureChanged)
        pressureEffective_ = sample.pressure.has_value();

    if (currentTool != Tool::Cursor || !desktop_)
        setPenCursor(position, currentTool);
    else
        clearPenCursor();

    if (penButtonPointer_ == sample.pointer) {
        if (penButton_)
            penButton_->setDown(penButton_ == button && sample.phase != PenPhase::Up);
        if (sample.phase == PenPhase::Up) {
            const auto pressed = std::exchange(penButton_, {});
            penButtonPointer_ = 0;
            if (pressed && pressed == button) {
                QTimer::singleShot(0, this, [pressed] {
                    if (pressed && pressed->isVisible())
                        pressed->click();
                });
            }
        }
        return;
    }
    if (sample.phase == PenPhase::Down && penPointer_ == 0 && button) {
        penButton_ = button;
        penButtonPointer_ = sample.pointer;
        button->setDown(true);
        return;
    }
    if (phase == PenPhase::Down && sample.phase == PenPhase::Hover && button)
        return;
    if (phase == PenPhase::Down && penPointer_ == 0) {
        penPointer_ = sample.pointer;
        lightEraseContact_ = sample.phase == PenPhase::Hover;
        suppressPenUntilUp_ = false;
        if (!desktop_)
            setFocus(Qt::MouseFocusReason);
        start(Source::Pen, position, sample.pressure, currentTool, newSideSelection);
    } else if (penPointer_ == sample.pointer && (phase == PenPhase::Move || phase == PenPhase::Down)) {
        if (eraserPressed && (gesture_.source == Source::Pen || suppressPenUntilUp_)) {
            finish(position, sample.phase == PenPhase::Move);
            suppressPenUntilUp_ = false;
            start(Source::Pen, position, sample.pressure, currentTool);
        } else if (phase == PenPhase::Move && !suppressPenUntilUp_ && gesture_.source == Source::Pen) {
            if (previousTemporary && !state.temporary) {
                finish(position);
                suppressPenUntilUp_ = true;
            } else if (!previousTemporary && state.temporary) {
                finish(position);
                start(Source::Pen, position, sample.pressure, currentTool, newSideSelection);
            } else {
                move(position, sample.pressure);
            }
        }
    } else if (penPointer_ == sample.pointer && phase == PenPhase::Up) {
        if (!suppressPenUntilUp_ && gesture_.source == Source::Pen) {
            const bool contactPath = gesture_.action == Action::Erase || gesture_.action == Action::Laser
                || (gesture_.action == Action::Draw && gesture_.drawing.kind == ObjectKind::Stroke);
            finish(position, !contactPath);
        }
        penPointer_ = 0;
        lightEraseContact_ = false;
        suppressPenUntilUp_ = false;
    }
    if ((priorTool != visibleTool() || pressureChanged) && changed)
        changed();
}

QPushButton *BoardCanvas::selectionButtonAt(QPointF local) const
{
    if (!selectionBar_->isVisible() || !selectionBar_->geometry().contains(local.toPoint()))
        return nullptr;
    auto *button = qobject_cast<QPushButton *>(selectionBar_->childAt(local.toPoint() - selectionBar_->pos()));
    return button && button->isEnabled() ? button : nullptr;
}

void BoardCanvas::touch(QTouchEvent &event)
{
    event.accept();
    if (textEdit_ && event.type() == QEvent::TouchBegin && !event.points().isEmpty()) {
        if (!textEditorPanelAt(event.points().first().position()))
            finishTextEdit();
        return;
    }
    if (event.type() == QEvent::TouchCancel) {
        if (gesture_.source == Source::Touch)
            cancel();
        touch_ = {};
        return;
    }
    QList<QEventPoint> fingers;
    for (const auto &point : event.points()) {
        if (point.state() != QEventPoint::Released)
            fingers.append(point);
    }
    if (fingers.isEmpty()) {
        if (gesture_.source == Source::Touch) {
            const auto local = event.points().isEmpty() ? transform().map(gesture_.last) : event.points().first().position();
            finish(local);
        }
        touch_ = {};
        return;
    }
    if (fingers.size() >= 2) {
        if (gesture_.source == Source::Touch)
            cancel();
        touch_.hadTwoFingers = true;
        if (!desktop_ && mode_ == InputMode::Hand && gesture_.source == Source::None) {
            const auto first = fingers.at(0).position();
            const auto second = fingers.at(1).position();
            const auto center = (first + second) / 2;
            const auto distance = magnitude(first - second);
            if (touch_.draggingView && touch_.distance >= 1 && distance >= 1) {
                pan_ += center - touch_.center;
                zoomAt(center, distance / touch_.distance);
            }
            touch_.draggingView = true;
            touch_.center = center;
            touch_.distance = distance;
        }
        return;
    }
    touch_.draggingView = false;
    if (mode_ != InputMode::Hand || touch_.hadTwoFingers)
        return;
    if (event.type() == QEvent::TouchBegin)
        start(Source::Touch, fingers.first().position(), {}, tool_);
    else if (gesture_.source == Source::Touch)
        move(fingers.first().position(), {});
}

void BoardCanvas::start(Source source, QPointF local, std::optional<qreal> pressure, Tool tool, bool startNewSelection)
{
    if (gesture_.source != Source::None || (desktop_ && tool == Tool::Cursor) || mousePan_
        || (textEdit_ && (source != Source::Mouse || tool != Tool::Text)))
        return;
    const auto point = modelPosition(local);
    const bool hadSelection = hasSelection();
    gesture_.source = source;
    gesture_.tool = tool;
    gesture_.start = point;
    gesture_.last = point;
    if (tool == Tool::Laser) {
        gesture_.action = Action::Laser;
        addLaserPoint(point, true);
        return;
    }
    if (tool == Tool::Text) {
        gesture_.action = Action::Text;
        return;
    }
    const bool eraser = isEraser(tool);
    const auto selectedBounds = hadSelection ? visibleSelection() : QRectF{};
    const auto *selected = singleSelectedObject();
    QRectF inkDirty;
    if (!eraser && !startNewSelection && selected && selected->kind == ObjectKind::Image
        && QLineF(rotationHandle(selectedBounds), local).length() <= 12) {
        gesture_.action = Action::Rotate;
        gesture_.anchor = selected->imageRect().center();
        selectionPath_ = {};
    } else if (!eraser && !startNewSelection && hadSelection && scaleHandle(selectedBounds).adjusted(-3, -3, 3, 3).contains(local)) {
        gesture_.action = Action::Scale;
        gesture_.anchor = modelPosition(selectedBounds.topLeft());
        // Compute one interval for the whole group, once per drag.
        const auto constrain = [this](qreal size) {
            if (size > 0) {
                gesture_.minScale = std::max(gesture_.minScale, MinimumBoardDimension / size);
                gesture_.maxScale = std::min(gesture_.maxScale, MaximumCoordinate / size);
            }
        };
        for (const auto &o : page().objects) {
            if (!selection_.contains(o.id))
                continue;
            if (o.kind == ObjectKind::Text) {
                constrain(o.textSize);
                constrain(o.textBox.width());
                constrain(o.textBox.height());
            } else if (o.kind != ObjectKind::Image) {
                constrain(o.brush.minimumWidth);
                constrain(o.brush.maximumWidth);
            }
            for (const auto &pt : o.points) {
                const auto limit = [this](qreal position, qreal anchor) {
                    if (position != anchor) {
                        const auto edge = position > anchor ? MaximumCoordinate : -MaximumCoordinate;
                        gesture_.maxScale = std::min(gesture_.maxScale, (edge - anchor) / (position - anchor));
                    }
                };
                limit(pt.position.x(), gesture_.anchor.x());
                limit(pt.position.y(), gesture_.anchor.y());
            }
        }
        gesture_.minScale = std::min(1.0, std::nextafter(gesture_.minScale, 1.0));
        gesture_.maxScale = std::max(1.0, std::nextafter(gesture_.maxScale, 1.0));
    } else if (tool == Tool::Cursor) {
        const auto *object = objectAt(point);
        if (!object || !selection_.contains(object->id)) {
            clearSelection();
            if (object)
                selection_.insert(object->id);
        }
        if (object)
            gesture_.action = Action::Move;
    } else if (!eraser && !startNewSelection && hadSelection
               && (selectionPath_.isEmpty() ? selectedBounds.contains(local) : selectionPath_.contains(point))) {
        gesture_.action = Action::Move;
    } else if (tool == Tool::RectangleSelection || tool == Tool::Lasso) {
        gesture_.action = Action::Select;
        gesture_.lasso.append(point);
        gesture_.lassoBounds = QRectF(point, point);
    } else if (eraser) {
        clearLaserStrokes();
        clearSelection();
        gesture_.action = Action::Erase;
        gesture_.eraseRadius = eraserRadius_ / zoom_;
        const auto &objects = page().objects;
        if (tool == Tool::WholeEraser || std::any_of(objects.cbegin(), objects.cend(), [](const BoardObject &object) {
                return object.kind == ObjectKind::Image;
            }))
            gesture_.erased = history_.document();
        inkDirty = erase(point, point);
    } else {
        clearSelection();
        gesture_.action = Action::Draw;
        auto &object = gesture_.drawing;
        object.kind = drawingKind(tool);
        object.color = inkColor();
        object.brush = brush_;
        if (tool == Tool::Highlighter) {
            object.color = highlighterColor_;
            object.color.setAlpha(96);
            object.brush.minimumWidth = object.brush.maximumWidth = highlighterWidth_;
        }
        object.points.append({point, pressure});
        if (object.kind == ObjectKind::Stroke) {
            gesture_.strokeChunks.append(object.outline());
            gesture_.strokeBounds = gesture_.strokeChunks.first().controlPointRect();
        } else {
            object.points.append({point, pressure});
        }
        inkDirty = object.approximateBounds();
    }
    if (gesture_.action == Action::Move) {
        gesture_.moveBounds = selectionModelBounds();
        requestMovePreview();
    }
    placeSelectionBar();
    if (hadSelection || (gesture_.action != Action::Draw && gesture_.action != Action::Erase))
        update();
    else if (!inkDirty.isEmpty())
        update(transform().mapRect(inkDirty).adjusted(-2, -2, 2, 2).toAlignedRect());
}

void BoardCanvas::move(QPointF local, std::optional<qreal> pressure)
{
    const auto position = modelPosition(local);
    QRectF dirty;
    bool redrawAll = false;
    switch (gesture_.action) {
    case Action::Draw: {
        const InkPoint next{position, pressure};
        auto &object = gesture_.drawing;
        if (object.kind == ObjectKind::Stroke) {
            const auto &last = std::as_const(object.points).last();
            if (last.position != position || last.pressure != pressure) {
                QPainterPath segment;
                appendInkPoint(segment, next, object.brush, &last);
                dirty = segment.boundingRect();
                if (object.points.size() % StrokeChunkPoints == 0) {
                    QPainterPath chunk;
                    chunk.setFillRule(Qt::WindingFill);
                    gesture_.strokeChunks.append(std::move(chunk));
                }
                gesture_.strokeChunks.last().addPath(segment);
                gesture_.strokeBounds = gesture_.strokeBounds.united(dirty);
                object.points.append(next);
            }
        } else {
            dirty = object.approximateBounds();
            object.points.last() = next;
            dirty = dirty.united(object.approximateBounds());
        }
        break;
    }
    case Action::Laser:
        if (magnitude(position - gesture_.last) * zoom_ > LaserMoveThreshold) {
            addLaserPoint(position, false);
            gesture_.last = position;
        }
        return;
    case Action::Erase:
        if (position != gesture_.last)
            dirty = erase(gesture_.last, position);
        break;
    case Action::Select: {
        if (position == gesture_.last)
            return;
        const auto view = transform();
        const auto region = [&view](QRectF bounds) {
            return view.mapRect(bounds).adjusted(-4, -4, 4, 4).toAlignedRect();
        };
        if (gesture_.tool == Tool::Lasso) {
            gesture_.lasso.append(position);
            const auto bounds = gesture_.lassoBounds;
            gesture_.lassoBounds.setCoords(std::min(bounds.left(), position.x()), std::min(bounds.top(), position.y()),
                                          std::max(bounds.right(), position.x()), std::max(bounds.bottom(), position.y()));
            update(region(gesture_.lassoBounds));
        } else {
            update(QRegion(region(QRectF(gesture_.start, gesture_.last).normalized()))
                .united(region(QRectF(gesture_.start, position).normalized())));
        }
        gesture_.last = position;
        return;
    }
    case Action::Move: {
        if (position == gesture_.last)
            return;
        const auto previous = gesture_.move;
        gesture_.move = position - gesture_.start;
        gesture_.last = position;
        update(QRegion(movePreviewPaintBounds(previous)).united(movePreviewPaintBounds(gesture_.move)));
        return;
    }
    case Action::Scale: {
        const auto diagonal = gesture_.start - gesture_.anchor;
        const auto length = QPointF::dotProduct(diagonal, diagonal);
        if (length > 0)
            gesture_.scale = std::clamp(QPointF::dotProduct(position - gesture_.anchor, diagonal) / length,
                                        gesture_.minScale, gesture_.maxScale);
        redrawAll = true;
        break;
    }
    case Action::Rotate:
        if (position != gesture_.anchor) {
            const QLineF start(gesture_.anchor, gesture_.start);
            gesture_.rotation = std::remainder(-start.angleTo(QLineF(gesture_.anchor, position)), 360.0);
        }
        redrawAll = true;
        break;
    case Action::Text:
        gesture_.textDragging |= ((position - gesture_.start) * zoom_).manhattanLength() >= QApplication::startDragDistance();
        redrawAll = gesture_.textDragging;
        break;
    case Action::None:
        break;
    }
    gesture_.last = position;
    if (redrawAll)
        update();
    else if (!dirty.isEmpty()) {
        const auto repaint = transform().mapRect(dirty).adjusted(-2, -2, 2, 2).toAlignedRect();
        if (gesture_.strokeChunks.size() > 1)
            gesture_.strokeDirty += repaint;
        update(repaint);
    }
}

void BoardCanvas::finish(QPointF local, bool includeEndpoint)
{
    if (gesture_.source == Source::None)
        return;
    if (includeEndpoint && gesture_.last != modelPosition(local)
        && (gesture_.action != Action::Laser || !laserStrokes_.isEmpty())) {
        const auto pressure = gesture_.drawing.points.isEmpty() ? std::optional<qreal>{}
                                                                : gesture_.drawing.points.constLast().pressure;
        move(local, pressure);
    }
    const bool keepDrawLayer = gesture_.action == Action::Draw && inkLayerMatches();
    if (keepDrawLayer && gesture_.strokeChunks.size() > 1)
        updateStrokeLayer();
    auto gesture = std::exchange(gesture_, Gesture{});
    if (gesture.action == Action::Laser)
        return;
    if (gesture.action == Action::Text) {
        const auto region = gesture.textDragging ? transform().inverted().mapRect(textDragRect(gesture)) : QRectF{};
        if (gesture.textDragOnly)
            finishTextEdit();
        if (gesture.textDragging)
            update();
        if (gesture.textDragging || !gesture.textDragOnly) {
            QTimer::singleShot(0, this, [this, id = page().id, point = gesture.start, region] {
                if (isVisible() && page().id == id && tool_ == Tool::Text && !penPointer_)
                    openTextEditor(point, region);
            });
        }
        return;
    }
    if (gesture.action == Action::Draw) {
        if (keepDrawLayer && !gesture.strokeLayer.isNull()) {
            inkLayer_ = std::move(gesture.strokeLayer);
        } else if (keepDrawLayer) {
            QPainter painter(&inkLayer_);
            painter.setRenderHint(QPainter::Antialiasing);
            painter.setTransform(inkLayerView_);
            painter.fillPath(gesture.drawing.outline(), gesture.drawing.color);
        }
        auto document = history_.document();
        document.pages[pageIndex_].objects.append(gesture.drawing);
        const auto inkBounds = gesture.strokeChunks.isEmpty() ? gesture.drawing.approximateBounds()
                                                             : gesture.strokeBounds;
        const QRegion dirty(inkLayerView_.mapRect(inkBounds).adjusted(-2, -2, 2, 2).toAlignedRect());
        commit(std::move(document), keepDrawLayer, dirty, true);
    } else if (gesture.action == Action::Erase) {
        if (gesture.eraseChanged) {
            const bool keepLayer = inkLayerMatches() && eraseLayerMatches(gesture);
            if (keepLayer)
                inkLayer_ = std::move(gesture.eraseLayer);
            commit(std::move(*gesture.erased), keepLayer);
        } else if (!gesture.eraseTrace.isEmpty()) {
            auto document = history_.document();
            const bool keepLayer = inkLayerMatches();
            QList<QRectF> changedBounds;
            auto &objects = document.pages[pageIndex_].objects;
            if (eraseAlongPath(objects, gesture.eraseTrace, gesture.eraseRadius,
                               keepLayer ? &changedBounds : nullptr, &inkGeometry_)) {
                QRegion dirty;
                if (keepLayer) {
                    for (const auto &bounds : std::as_const(changedBounds))
                        dirty += inkLayerView_.mapRect(bounds).adjusted(-2, -2, 2, 2).toAlignedRect();
                    paintInkLayer(inkLayer_, inkLayerView_, objects, dirty.intersected(rect()), inkGeometry_);
                    // The preview may also have masked edge pixels outside the cut objects.
                    auto previous = gesture.eraseTrace.constFirst();
                    for (const auto &point : std::as_const(gesture.eraseTrace)) {
                        const auto r = gesture.eraseRadius;
                        const auto span = QRectF(previous, point).normalized().adjusted(-r, -r, r, r);
                        dirty += inkLayerView_.mapRect(span).adjusted(-2, -2, 2, 2).toAlignedRect();
                        previous = point;
                    }
                }
                commit(std::move(document), keepLayer, dirty);
            } else {
                announce();
            }
        }
    } else if (gesture.action == Action::Select) {
        select(gesture);
    } else if ((gesture.action == Action::Move && !gesture.move.isNull())
               || (gesture.action == Action::Scale && !qFuzzyCompare(gesture.scale, 1))
               || (gesture.action == Action::Rotate && !qFuzzyIsNull(gesture.rotation))) {
        auto document = history_.document();
        for (auto &object : document.pages[pageIndex_].objects) {
            if (selection_.contains(object.id)) {
                object.transform(gesture.scale, gesture.anchor, gesture.move);
                if (gesture.action == Action::Rotate)
                    object.imageRotation = std::remainder(object.imageRotation + gesture.rotation, 360.0);
            }
        }
        selectionPath_ = selectionTransform(gesture.scale, gesture.anchor, gesture.move).map(selectionPath_);
        commit(std::move(document));
    } else {
        announce();
    }
}

void BoardCanvas::cancel()
{
    sideReleaseTimer_.stop();
    pendingSideSamples_.clear();
    pendingSideMask_ = 0;
    if (mousePan_) {
        mousePan_.reset();
        clearPenCursor();
    }
    if (gesture_.source == Source::None)
        return;
    if (gesture_.action == Action::Laser && !laserStrokes_.isEmpty()) {
        laserStrokes_.removeLast();
        if (laserStrokes_.isEmpty())
            clearLaserStrokes();
    }
    gesture_ = {};
    placeSelectionBar();
    update();
}

void BoardCanvas::clearSelection()
{
    selection_.clear();
    selectionPath_ = {};
    movePreview_.reset();
}

QColor BoardCanvas::whiteboardBackground() const
{
    const auto &background = page().background;
    if (background.alpha() == 255)
        return background;

    // Annotation projects keep their transparency on disk. The opaque whiteboard
    // needs a fully painted background to clear the previous cursor and stroke preview.
    const auto &paper = theme::WhiteBoard;
    const auto alpha = background.alphaF();
    return QColor::fromRgbF(std::lerp(paper.redF(), background.redF(), alpha),
                            std::lerp(paper.greenF(), background.greenF(), alpha),
                            std::lerp(paper.blueF(), background.blueF(), alpha));
}

QColor BoardCanvas::inkColor() const
{
    return !desktop_ && color_ == DefaultInk && whiteboardBackground().lightness() < 100 ? LightInk : color_;
}

QRectF BoardCanvas::textDragRect(const Gesture &gesture) const
{
    const auto view = transform();
    const auto gestureBounds = QRectF(view.map(gesture.start), view.map(gesture.last)).normalized();
    const qreal padding = 2 * BoardTextBoxPadding * zoom_;
    const auto boxWidth = std::clamp(gestureBounds.width(), std::min<qreal>(width(), padding + 40), qreal(width()));
    const auto boxHeight = std::clamp(gestureBounds.height(), std::min<qreal>(height(), padding + 26), qreal(height()));
    const QPointF topLeft(std::clamp(gestureBounds.left(), 0.0, width() - boxWidth),
                          std::clamp(gestureBounds.top(), 0.0, height() - boxHeight));
    return QRectF(topLeft, QSizeF(boxWidth, boxHeight));
}

void BoardCanvas::openTextEditor(QPointF position, QRectF region, QUuid requested)
{
    if (textEdit_)
        return;
    const QPointF padding(BoardTextBoxPadding, BoardTextBoxPadding);
    const auto &objects = page().objects;
    const auto existing = std::find_if(objects.crbegin(), objects.crend(), [position, region, padding, requested](const BoardObject &object) {
        if (!region.isEmpty() || object.kind != ObjectKind::Text)
            return false;
        if (!requested.isNull())
            return object.id == requested;
        const auto box = QRectF(object.points.constFirst().position - padding, object.textBox + QSizeF(padding.x() * 2, padding.y() * 2));
        return object.approximateBounds().adjusted(-4, -4, 4, 4).contains(position)
            || (!object.textBox.isEmpty() && box.contains(position));
    });
    const bool editing = existing != objects.crend();
    clearSelection();
    placeSelectionBar();
    BoardObject object;
    if (editing) {
        object = *existing;
        inkLayer_ = {};
        update();
    } else {
        object.kind = ObjectKind::Text;
        object.color = inkColor();
        if (!region.isEmpty())
            position = region.topLeft() + padding;
        const auto outer = region.isEmpty() ? QSizeF(240, 88) / zoom_ : region.size();
        object.textBox = QSizeF(qMax(1.0, outer.width() - 2 * padding.x()), qMax(1.0, outer.height() - 2 * padding.y()));
        object.points.append({position, {}});
    }

    auto *frame = new QFrame(this);
    frame->setObjectName(QStringLiteral("canvasTextBox"));
    const auto preferred = desktop_ ? theme::WhiteBoard : whiteboardBackground().lighter(105);
    const auto background = textEditorSurface(preferred, object.color);
    const bool dark = background.lightness() < 128;
    const auto border = dark ? QStringLiteral("#a9efce") : QStringLiteral("#16835d");
    frame->setStyleSheet(QStringLiteral(
        "QFrame#canvasTextBox { background: %1; border: 1px solid %3; border-radius: 7px; }"
        "QPlainTextEdit { background: transparent; color: %2; border: none; "
        "selection-color: #07573e; selection-background-color: #dfefe7; }")
        .arg(background.name(), object.color.name(), border));
    auto *editor = new QPlainTextEdit(object.text, frame);
    editor->setObjectName(QStringLiteral("canvasTextInput"));
    editor->setAccessibleName(uiText("画布文本"));
    editor->setLineWrapMode(object.textBox.isEmpty() ? QPlainTextEdit::NoWrap : QPlainTextEdit::WidgetWidth);
    editor->setWordWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);
    editor->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    editor->setTabChangesFocus(true);
    editor->setCursorWidth(2);
    editor->document()->setDocumentMargin(0);
    auto editorPalette = editor->palette();
    editorPalette.setColor(QPalette::PlaceholderText, dark ? QColor(184, 216, 201) : QColor(69, 101, 88));
    editor->setPalette(editorPalette);

    auto *format = new QFrame(this);
    format->setObjectName(QStringLiteral("canvasTextFormat"));
    format->setFont(theme::controlFont(font()));
    format->setStyleSheet(QStringLiteral(
        "QFrame#canvasTextFormat { background: #fefffe; border: 1px solid #abcbbc; border-radius: 14px; }"
        "QFrame#textFormatDivider { background: #d5e6dc; border: 0; }"
        "QFrame#textSizePicker { background: #eff7f2; border: 1px solid #dbece1; border-radius: 9px; }"
        "QLineEdit { color: #14392d; background: transparent; border: 1px solid transparent; "
            "border-radius: 6px; padding: 2px; font-weight: 600; }"
        "QLineEdit:focus { border-color: #267f5d; background: #ffffff; }"
        "QToolButton { color: #234a3c; min-height: 32px; padding: 1px 3px; border-radius: 8px; "
            "background: transparent; border: 1px solid transparent; }"
        "QToolButton#textSizeToggle { border-radius: 6px; min-width: 26px; min-height: 28px; padding: 0; }"
        "QToolButton#textSizeToggle:hover, QToolButton#textSizeToggle:checked { background: #d9eee3; }"
        "QToolButton:hover { background: #edf7f1; }"
        "QToolButton:checked { background: #def3e8; color: #07563e; border-color: #a4d6bd; }"
        "QToolButton:pressed { background: #c6e9d7; }"
        "QToolButton#textDone { background: #cbefdf; border-color: #a9dec8; }"
        "QToolButton#textDone:hover { background: #bcebd4; }"
        "QToolButton#textDone:pressed { background: #9edbbf; }"
        "QToolButton:focus, QToolButton#textDone:focus, QToolButton#textSizeToggle:focus { border-color: #267f5d; }"));
    auto *controls = new QHBoxLayout(format);
    controls->setContentsMargins(6, 6, 6, 6);
    controls->setSpacing(3);
    auto *picker = new QFrame(format);
    picker->setObjectName(QStringLiteral("textSizePicker"));
    auto *pickerLayout = new QHBoxLayout(picker);
    pickerLayout->setContentsMargins(3, 2, 3, 2);
    pickerLayout->setSpacing(1);
    auto *size = new QLineEdit(picker);
    size->setObjectName(QStringLiteral("canvasTextSize"));
    size->setAccessibleName(uiText("字号"));
    size->setToolTip(uiText("字号（像素）"));
    size->setFixedWidth(std::max(39, size->fontMetrics().horizontalAdvance(QStringLiteral("9999")) + 7));
    size->setAlignment(Qt::AlignCenter);
    size->setValidator(new QIntValidator(1, 9999, size));
    const int initialSize = qRound(std::clamp(object.textSize, 1.0, 9999.0));
    size->setText(QString::number(initialSize));
    pickerLayout->addWidget(size);
    auto *sizeToggle = new QToolButton(picker);
    sizeToggle->setObjectName(QStringLiteral("textSizeToggle"));
    sizeToggle->setAccessibleName(uiText("选择字号"));
    sizeToggle->setToolTip(uiText("选择字号"));
    sizeToggle->setIcon(theme::dropChevronIcon());
    sizeToggle->setIconSize(QSize(16, 16));
    sizeToggle->setToolButtonStyle(Qt::ToolButtonIconOnly);
    sizeToggle->setCheckable(true);
    sizeToggle->setFocusPolicy(Qt::TabFocus);
    pickerLayout->addWidget(sizeToggle);
    controls->addWidget(picker);

    auto *sizeMenu = new QFrame(this);
    sizeMenu->setObjectName(QStringLiteral("canvasTextSizeMenu"));
    sizeMenu->setFont(theme::controlFont(font()));
    sizeMenu->setStyleSheet(QStringLiteral(
        "QFrame#canvasTextSizeMenu { background: #fafdfb; border: 1px solid #a6c4b4; border-radius: 12px; }"
        "QToolButton { min-height: 32px; min-width: 39px; border: 1px solid transparent; border-radius: 7px; color: #203b30; }"
        "QToolButton:hover { background: #e5f2eb; }"
        "QToolButton:checked { background: #def3e8; color: #07563e; border-color: #a4d6bd; font-weight: 600; }"
        "QToolButton:focus { border-color: #358666; }"
        "QToolButton:checked:focus { border-color: #267f5d; }"));
    auto *sizes = new QGridLayout(sizeMenu);
    sizes->setContentsMargins(6, 6, 6, 6);
    sizes->setSpacing(3);
    int number = 0;
    for (const int value : {16, 20, 24, 28, 32, 40, 48, 64}) {
        auto *preset = new QToolButton(sizeMenu);
        preset->setText(QString::number(value));
        preset->setCheckable(true);
        preset->installEventFilter(this);
        sizes->addWidget(preset, number / 4, number % 4);
        ++number;
        connect(preset, &QToolButton::clicked, sizeMenu, [size, sizeToggle, editor, value] {
            size->setText(QString::number(value));
            sizeToggle->setChecked(false);
            editor->setFocus(Qt::OtherFocusReason);
        });
    }
    sizeMenu->hide();
    connect(sizeToggle, &QToolButton::toggled, sizeMenu, [this, sizeMenu, size](bool checked) {
        sizeMenu->setVisible(checked);
        if (checked) {
            for (auto *preset : sizeMenu->findChildren<QToolButton *>())
                preset->setChecked(preset->text() == size->text());
            positionTextEditor();
            sizeMenu->raise();
        }
    });
    auto *divider = new QFrame(format);
    divider->setObjectName(QStringLiteral("textFormatDivider"));
    divider->setFixedSize(1, 18);
    controls->addWidget(divider);
    const auto toggle = [this, format, controls](const QString &id, const QString &glyph, const QString &name, bool checked) {
        auto *button = new QToolButton(format);
        button->setText(glyph);
        button->setAccessibleName(name);
        button->setToolTip(name + QStringLiteral("  Ctrl+") + glyph);
        button->setMinimumWidth(35);
        button->installEventFilter(this);
        button->setObjectName(id);
        button->setCheckable(true);
        button->setChecked(checked);
        button->setFocusPolicy(Qt::TabFocus);
        auto font = button->font();
        font.setPointSizeF(std::max(12.0, font.pointSizeF()));
        font.setBold(id == QStringLiteral("textBold"));
        if (id == QStringLiteral("textItalic")) {
            font.setFamily(QStringLiteral("Cambria"));
            font.setItalic(true);
        }
        font.setUnderline(id == QStringLiteral("textUnderline"));
        button->setFont(font);
        controls->addWidget(button);
        connect(button, &QToolButton::toggled, format, [this] { positionTextEditor(); });
        return button;
    };
    auto *bold = toggle(QStringLiteral("textBold"), QStringLiteral("B"), uiText("加粗"), object.textBold);
    auto *italic = toggle(QStringLiteral("textItalic"), QStringLiteral("I"), uiText("斜体"), object.textItalic);
    auto *underline = toggle(QStringLiteral("textUnderline"), QStringLiteral("U"), uiText("下划线"), object.textUnderline);
    controls->addSpacing(3);
    auto *done = new QToolButton(format);
    done->setObjectName(QStringLiteral("textDone"));
    done->setAccessibleName(uiText("完成编辑"));
    done->setToolTip(uiText("完成编辑") + QStringLiteral("  Ctrl+Enter"));
    done->setMinimumWidth(36);
    done->setIcon(theme::checkIcon());
    done->setIconSize(QSize(18, 18));
    done->setFocusPolicy(Qt::TabFocus);
    done->installEventFilter(this);
    controls->addWidget(done);
    connect(done, &QToolButton::clicked, this, [this] { finishTextEdit(); });
    for (auto *button : format->findChildren<QToolButton *>())
        button->setCursor(Qt::PointingHandCursor);
    textEdit_ = TextEdit{std::move(object), page().id, frame, format, sizeMenu, editor, size, sizeToggle,
                         bold, italic, underline, initialSize,
                         desktop_ ? reinterpret_cast<quintptr>(GetForegroundWindow()) : 0, 0, {}};

    editor->installEventFilter(this);
    editor->viewport()->installEventFilter(this);
    size->installEventFilter(this);
    sizeToggle->installEventFilter(this);
    connect(editor, &QPlainTextEdit::textChanged, frame, [this, editor] {
        if (editor->document()->characterCount() - 1 > MaximumBoardTextLength) {
            editor->undo();
            QToolTip::showText(editor->mapToGlobal(QPoint(0, editor->height())),
                               uiText("文本最多支持 %1 个字符。").arg(MaximumBoardTextLength), editor);
        }
        positionTextEditor();
    });
    connect(size, &QLineEdit::textChanged, frame, [this] { positionTextEditor(); });
    connect(size, &QLineEdit::returnPressed, editor, [sizeToggle, editor] {
        sizeToggle->setChecked(false);
        editor->setFocus(Qt::OtherFocusReason);
    });
    positionTextEditor();
    const auto editorOrigin = frame->pos() + editor->pos();
    if (!editing && editorOrigin != transform().map(position).toPoint())
        textEdit_->object.points.first().position = modelPosition(editorOrigin);
    frame->show();
    frame->raise();
    format->show();
    format->raise();
    if (desktop_) {
        updateDesktopInputStyle();
        activateWindow();
    }
    if (editing) {
        const auto at = editor->viewport()->mapFrom(this, transform().map(position).toPoint());
        editor->setTextCursor(editor->cursorForPosition(at));
    }
    editor->setFocus(Qt::MouseFocusReason);
}

void BoardCanvas::positionTextEditor()
{
    if (!textEdit_)
        return;
    auto &edit = *textEdit_;
    const int pixels = edit.pixelSize();
    const auto size = pixels == edit.initialSize ? edit.object.textSize : pixels;
    auto font = edit.object.textFont(qRound(std::clamp(size * zoom_, 8.0, 240.0)));
    font.setBold(edit.bold->isChecked());
    font.setItalic(edit.italic->isChecked());
    font.setUnderline(edit.underline->isChecked());
    font.setHintingPreference(QFont::PreferVerticalHinting);
    font.setStyleStrategy(static_cast<QFont::StyleStrategy>(QFont::PreferAntialias | QFont::NoSubpixelAntialias));
    if (edit.editor->font() != font)
        edit.editor->setFont(font);
    const QFontMetricsF metrics(font);
    edit.editor->setTabStopDistance(4 * metrics.horizontalAdvance(u' '));
    const int padding = qBound(1, qRound(BoardTextBoxPadding * zoom_), qMax(1, qMin(width(), height()) / 4));
    const int boxWidth = edit.object.textBox.isEmpty() ? 0 : qCeil(edit.object.textBox.width() * zoom_);
    const auto lines = boardTextLines(edit.editor->toPlainText(), font, boxWidth);
    qreal longest = 0;
    if (!boxWidth) {
        for (const auto &line : lines)
            longest = std::max(longest, metrics.horizontalAdvance(line));
    }
    const int wantedWidth = qMin(width(), boxWidth ? boxWidth + 2 * padding : qMax(210, qCeil(longest) + 2 * padding + 8));
    const int baselineHeight = qMax(qCeil(metrics.lineSpacing()), qCeil(edit.object.textBox.height() * zoom_)) + 2 * padding;
    const auto anchor = transform().map(edit.object.points.constFirst().position).toPoint() - QPoint(padding, padding);
    const QPoint topLeft(qBound(0, anchor.x(), qMax(0, width() - wantedWidth)),
                         qBound(0, anchor.y(), qMax(0, height() - baselineHeight)));
    const int wantedHeight = qMin(height() - topLeft.y(), qMax(baselineHeight, qCeil(metrics.lineSpacing() * lines.size()) + 2 * padding));
    edit.frame->setGeometry(QRect(topLeft, QSize(wantedWidth, wantedHeight)));
    edit.editor->setPlaceholderText(wantedWidth >= 145 ? uiText("在此输入文字") : QString{});
    edit.format->adjustSize();
    constexpr int gap = 7;
    const int above = topLeft.y() - edit.format->height() - gap;
    const int below = topLeft.y() + wantedHeight + gap;
    const int left = topLeft.x() - edit.format->width() - gap;
    const int right = topLeft.x() + wantedWidth + gap;
    const int barX = qBound(0, topLeft.x(), qMax(0, width() - edit.format->width()));
    const int sideY = qBound(0, topLeft.y(), qMax(0, height() - edit.format->height()));
    int inset = 0;
    if (above >= 0) {
        edit.format->move(barX, above);
    } else if (below + edit.format->height() <= height()) {
        edit.format->move(barX, below);
    } else if (right + edit.format->width() <= width()) {
        edit.format->move(right, sideY);
    } else if (left >= 0) {
        edit.format->move(left, sideY);
    } else {
        inset = edit.format->height() + gap;
        edit.format->move(qBound(0, right - edit.format->width() - 2 * gap,
                                qMax(0, width() - edit.format->width())),
                          qMax(0, topLeft.y() + wantedHeight - inset));
    }
    auto editorRect = edit.frame->rect().adjusted(padding, padding, -padding, -padding - inset);
    editorRect.setHeight(qMax(1, editorRect.height()));
    edit.editor->setGeometry(editorRect);
    if (edit.sizeMenu->isVisible()) {
        edit.sizeMenu->adjustSize();
        const auto picker = edit.size->parentWidget();
        const auto at = picker->mapTo(this, QPoint());
        const int lower = edit.format->geometry().bottom() + gap + 1;
        const int upper = edit.format->y() - edit.sizeMenu->height() - gap;
        const bool aboveFrame = edit.format->geometry().bottom() < edit.frame->y();
        const bool menuAbove = (aboveFrame && upper >= 0) || lower + edit.sizeMenu->height() > height();
        edit.sizeMenu->move(qBound(0, at.x(), qMax(0, width() - edit.sizeMenu->width())),
                            menuAbove ? qMax(0, upper) : lower);
    }
}

void BoardCanvas::finishTextEdit(bool apply)
{
    if (!textEdit_)
        return;
    if (apply && textEdit_->editor->hasFocus())
        QGuiApplication::inputMethod()->commit();
    auto edit = std::exchange(textEdit_, std::nullopt);
    const auto value = edit->editor->toPlainText();
    const int size = edit->pixelSize();
    edit->frame->hide();
    edit->frame->deleteLater();
    edit->format->hide();
    edit->format->deleteLater();
    edit->sizeMenu->hide();
    edit->sizeMenu->deleteLater();
    if (desktop_) {
        updateDesktopInputStyle();
        const auto previous = reinterpret_cast<HWND>(edit->previousWindow);
        if (previous && GetForegroundWindow() == reinterpret_cast<HWND>(internalWinId()) && IsWindow(previous))
            SetForegroundWindow(previous);
    }
    inkLayer_ = {};
    update();
    if (!apply || page().id != edit->page || value.size() > MaximumBoardTextLength)
        return;

    const bool empty = value.trimmed().isEmpty();
    const bool existing = !edit->object.text.isEmpty();
    const bool styled = edit->bold->isChecked() != edit->object.textBold || edit->italic->isChecked() != edit->object.textItalic
        || edit->underline->isChecked() != edit->object.textUnderline;
    if ((!existing && empty) || (existing && value == edit->object.text && size == edit->initialSize && !styled))
        return;
    auto document = history_.document();
    auto &objects = document.pages[pageIndex_].objects;
    auto &object = edit->object;
    object.text = value;
    object.textBold = edit->bold->isChecked();
    object.textItalic = edit->italic->isChecked();
    object.textUnderline = edit->underline->isChecked();
    if (size != edit->initialSize)
        object.textSize = size;
    if (existing) {
        const auto item = std::find_if(objects.begin(), objects.end(), [&](const BoardObject &candidate) {
            return candidate.id == object.id;
        });
        if (item == objects.end())
            return;
        if (empty)
            objects.erase(item);
        else
            *item = std::move(object);
    } else {
        objects.append(std::move(object));
    }
    commit(std::move(document));
}

int BoardCanvas::TextEdit::pixelSize() const
{
    bool valid = false;
    const int value = size->text().toInt(&valid);
    return valid && value >= 1 && value <= 9999 ? value : initialSize;
}

QWidget *BoardCanvas::textEditorPanelAt(QPointF local) const
{
    if (textEdit_) {
        for (auto *panel : {textEdit_->sizeMenu, textEdit_->format, textEdit_->frame}) {
            if (panel->isVisible() && panel->geometry().contains(local.toPoint()))
                return panel;
        }
    }
    return nullptr;
}

bool BoardCanvas::handleTextEditorPen(const PenSample &sample)
{
    if (!textEdit_)
        return false;
    auto &edit = *textEdit_;
    clearPenCursor();
    if (sample.phase == PenPhase::Down) {
        auto *panel = textEditorPanelAt(sample.local);
        if (!panel) {
            if (edit.sizeToggle->isChecked())
                edit.sizeToggle->setChecked(false);
            else
                finishTextEdit();
            return true;
        }
        edit.penTarget = panel->childAt(panel->mapFrom(this, sample.local.toPoint()));
        edit.penPointer = sample.pointer;
        if (edit.penTarget && edit.editor->isAncestorOf(edit.penTarget))
            edit.editor->setFocus(Qt::MouseFocusReason);
        else if (edit.penTarget && (edit.penTarget->focusPolicy() & Qt::ClickFocus))
            edit.penTarget->setFocus(Qt::MouseFocusReason);
    }
    if (edit.penPointer != sample.pointer || !edit.penTarget)
        return true;
    const auto target = edit.penTarget;
    const auto phase = sample.phase == PenPhase::Cancel ? PenPhase::Up : sample.phase;
    if (phase == PenPhase::Down || phase == PenPhase::Move || phase == PenPhase::Up) {
        const auto type = phase == PenPhase::Down ? QEvent::MouseButtonPress
            : phase == PenPhase::Up ? QEvent::MouseButtonRelease : QEvent::MouseMove;
        if (phase == PenPhase::Up) {
            edit.penTarget.clear();
            edit.penPointer = 0;
        }
        QMouseEvent mouse(type, target->mapFrom(this, sample.local), mapToGlobal(sample.local),
                          phase == PenPhase::Move ? Qt::NoButton : Qt::LeftButton,
                          phase == PenPhase::Up ? Qt::NoButton : Qt::LeftButton, Qt::NoModifier);
        QCoreApplication::sendEvent(target, &mouse);
    }
    return true;
}

void BoardCanvas::addLaserPoint(QPointF point, bool first)
{
    if (laserFade_.state() == QAbstractAnimation::Running)
        clearLaserStrokes();
    first = first || laserStrokes_.isEmpty();
    if (first)
        laserStrokes_.append({laserColor_, point, QPainterPath(point)});
    else
        laserStrokes_.last().path.lineTo(point);
    const auto segment = QRectF(first ? point : gesture_.last, point).normalized().adjusted(-1, -1, 1, 1);
    laserBounds_ = laserBounds_.united(segment);
    laserIdleTimer_.start();
    update(laserPaintBounds(segment));
}

void BoardCanvas::clearLaserStrokes()
{
    laserIdleTimer_.stop();
    laserFade_.stop();
    laserStrokes_.clear();
    laserOpacity_ = 1;
    if (!laserBounds_.isEmpty()) {
        update(laserPaintBounds(laserBounds_));
        laserBounds_ = {};
    }
}

QRect BoardCanvas::laserPaintBounds(QRectF modelBounds) const
{
    return transform().mapRect(modelBounds).adjusted(-8, -8, 8, 8).toAlignedRect();
}

void BoardCanvas::select(const Gesture &gesture)
{
    clearSelection();
    if (magnitude(gesture.start - gesture.last) * zoom_ <= 5 && gesture.lasso.size() < 4) {
        if (const auto *object = objectAt(gesture.last))
            selection_.insert(object->id);
    } else {
        const auto region = marquee(gesture);
        const auto bounds = region.boundingRect();
        bool selectedImage = false;
        for (const auto &object : page().objects) {
            if (!bounds.intersects(inkGeometry_.bounds(object)))
                continue;
            const auto outline = inkGeometry_.outline(object);
            const bool image = object.kind == ObjectKind::Image;
            if (image ? region.intersects(outline) : region.contains(outline)) {
                selection_.insert(object.id);
                selectedImage |= image;
            }
        }
        if (hasSelection() && gesture.tool == Tool::Lasso && !selectedImage)
            selectionPath_ = region;
    }
    announce();
    requestMovePreview();
}

const BoardObject *BoardCanvas::objectAt(QPointF position)
{
    QPainterPath tap;
    tap.addEllipse(position, 5 / zoom_, 5 / zoom_);
    const auto area = tap.boundingRect();
    for (auto it = page().objects.crbegin(); it != page().objects.crend(); ++it) {
        if (it->kind == ObjectKind::Text && !it->textBox.isEmpty()
            && QRectF(it->points.front().position, it->textBox).contains(position))
            return &*it;
        if (area.intersects(inkGeometry_.bounds(*it)) && tap.intersects(inkGeometry_.outline(*it)))
            return &*it;
    }
    return nullptr;
}

void BoardCanvas::commit(BoardDocument document, bool keepInkLayer, const QRegion &dirty, bool appended)
{
    if (!keepInkLayer)
        inkLayer_ = {};
    movePreview_.reset();
    history_.commit(std::move(document), appended ? pageIndex_ : -1);
    announce(keepInkLayer ? dirty : QRegion{});
    requestMovePreview();
}

void BoardCanvas::afterRevision(const QUuid &visiblePage, int fallback)
{
    inkLayer_ = {};
    const auto &pages = document().pages;
    const auto found = std::find_if(pages.cbegin(), pages.cend(), [&](const auto &item) { return item.id == visiblePage; });
    pageIndex_ = found == pages.cend() ? std::min(fallback, static_cast<int>(pages.size() - 1))
                                     : static_cast<int>(std::distance(pages.cbegin(), found));
    clearSelection();
    if (found == pages.cend()) {
        clearLaserStrokes();
        resetView();
    } else {
        announce();
    }
}

QRectF BoardCanvas::erase(QPointF from, QPointF to)
{
    if (!gesture_.erased) {
        ensureEraseLayer();
        auto &trace = gesture_.eraseTrace;
        if (trace.isEmpty())
            trace.append(from);
        if (trace.constLast() != to) {
            if (trace.size() < 2) {
                trace.append(to);
            } else {
                const auto a = trace.constLast() - trace.at(trace.size() - 2);
                const auto b = to - trace.constLast();
                const qreal cross = a.x() * b.y() - a.y() * b.x();
                const qreal dot = QPointF::dotProduct(a, b);
                if (dot > 0 && std::abs(cross) <= 1e-8 * dot)
                    trace.last() = to;
                else
                    trace.append(to);
            }
        }
        maskErasedSegment(from, to);
        const auto radius = gesture_.eraseRadius;
        return QRectF(from, to).normalized().adjusted(-radius, -radius, radius, radius);
    }
    ensureEraseLayer();
    auto &objects = gesture_.erased->pages[pageIndex_].objects;
    QRectF dirty;
    if (eraseObjects(objects, from, to, gesture_.eraseRadius, gesture_.tool == Tool::WholeEraser, &dirty, &inkGeometry_)) {
        gesture_.eraseChanged = true;
        const auto region = gesture_.eraseLayerView.mapRect(dirty).adjusted(-2, -2, 2, 2).toAlignedRect();
        paintInkLayer(gesture_.eraseLayer, gesture_.eraseLayerView, objects, QRegion(region.intersected(rect())),
                      inkGeometry_);
    }
    return dirty;
}

void BoardCanvas::announce(const QRegion &dirty)
{
    if (cursor().shape() != Qt::BlankCursor)
        updateSystemCursor();
    placeSelectionBar();
    positionTextEditor();
    if (dirty.isEmpty())
        update();
    else
        update(dirty);
    if (changed)
        changed();
}

void BoardCanvas::zoomAt(QPointF local, qreal factor)
{
    const auto point = modelPosition(local);
    const int previousPercent = qRound(zoomPercent());
    zoom_ = std::clamp(zoom_ * factor, 0.05, 10.0);
    fitted_ = false;
    pan_ += local - transform().map(point);
    if (gesture_.source == Source::None && !inkLayer_.isNull())
        zoomPreviewTimer_.start();
    if (qRound(zoomPercent()) != previousPercent)
        announce();
    else
        updateView();
}

void BoardCanvas::updateView()
{
    placeSelectionBar();
    positionTextEditor();
    update();
}

void BoardCanvas::panBy(QPointF delta)
{
    if (delta.isNull())
        return;
    fitted_ = false;
    pan_ += delta;
    updateView();
}

void BoardCanvas::panWithMouse(QPointF local)
{
    const auto delta = local - *mousePan_;
    mousePan_ = local;
    panBy(delta);
}

QTransform BoardCanvas::transform() const
{
    if (desktop_)
        return {};
    const QPointF centered(width() / 2.0 - page().size.width() * zoom_ / 2,
                           height() / 2.0 - page().size.height() * zoom_ / 2);
    const qreal ratio = devicePixelRatioF();
    const auto offset = QPointF(((centered + pan_) * ratio).toPoint()) / ratio;
    return QTransform::fromTranslate(offset.x(), offset.y()).scale(zoom_, zoom_);
}

QPointF BoardCanvas::modelPosition(QPointF local) const
{
    return transform().inverted().map(local);
}

QPainterPath BoardCanvas::marquee(const Gesture &gesture) const
{
    QPainterPath path;
    if (gesture.tool == Tool::Lasso) {
        if (!gesture.lasso.isEmpty()) {
            path.moveTo(gesture.lasso.first());
            for (const auto &point : gesture.lasso)
                path.lineTo(point);
            path.closeSubpath();
        }
    } else {
        path.addRect(QRectF(gesture.start, gesture.last).normalized());
    }
    return path;
}

QRect BoardCanvas::movePreviewPaintBounds(QPointF offset) const
{
    const auto bounds = selectionPath_.isEmpty() ? gesture_.moveBounds
        : gesture_.moveBounds.united(selectionPath_.controlPointRect());
    // The rotation handle can switch sides as an image approaches the top edge.
    return transform().mapRect(bounds.translated(offset)).adjusted(-12, -38, 12, 38).toAlignedRect();
}

QRectF BoardCanvas::selectionModelBounds()
{
    QRectF bounds;
    for (const auto &object : page().objects) {
        if (!selection_.contains(object.id))
            continue;
        if (gesture_.action == Action::Rotate) {
            auto rotated = object;
            rotated.imageRotation += gesture_.rotation;
            bounds = bounds.united(rotated.approximateBounds());
        } else {
            bounds = bounds.united(inkGeometry_.outline(object).boundingRect());
        }
    }
    return bounds;
}

QRectF BoardCanvas::visibleSelection()
{
    auto bounds = gesture_.action == Action::Move ? gesture_.moveBounds : selectionModelBounds();
    if (gesture_.action == Action::Move || gesture_.action == Action::Scale) {
        const auto top = gesture_.anchor + (bounds.topLeft() - gesture_.anchor) * gesture_.scale + gesture_.move;
        bounds = QRectF(top, bounds.size() * gesture_.scale);
    }
    return transform().mapRect(bounds).adjusted(-4, -4, 4, 4);
}

QList<BoardObject> BoardCanvas::selectedObjects() const
{
    QList<BoardObject> objects;
    for (const auto &object : page().objects) {
        if (selection_.contains(object.id))
            objects.append(object);
    }
    return objects;
}

const BoardObject *BoardCanvas::singleSelectedObject() const
{
    if (selection_.size() != 1)
        return nullptr;
    const auto &objects = page().objects;
    const auto found = std::find_if(objects.cbegin(), objects.cend(), [this](const BoardObject &object) {
        return selection_.contains(object.id);
    });
    return found == objects.cend() ? nullptr : &*found;
}

void BoardCanvas::placeSelectionBar()
{
    if (!selectionBar_)
        return;
    if (!hasSelection() || gesture_.source != Source::None || (desktop_ && !desktopCapture_)) {
        selectionBar_->hide();
        updateSelectionPenFeedback();
        return;
    }
    const auto bounds = visibleSelection();
    if (!bounds.intersects(rect())) {
        selectionBar_->hide();
        updateSelectionPenFeedback();
        return;
    }
    const auto *single = singleSelectedObject();
    const bool editingImage = single && single->kind == ObjectKind::Image;
    const bool editingText = single && single->kind == ObjectKind::Text;
    const auto &objects = page().objects;
    const bool includesImage = std::any_of(objects.cbegin(), objects.cend(), [this](const BoardObject &object) {
        return object.kind == ObjectKind::Image && selection_.contains(object.id);
    });
    const bool onlyImages = includesImage && std::none_of(objects.cbegin(), objects.cend(), [this](const BoardObject &object) {
        return object.kind != ObjectKind::Image && selection_.contains(object.id);
    });
    selectionColor_->setVisible(!onlyImages);
    selectionEditText_->setVisible(editingText);
    selectionRaise_->setVisible(includesImage || editingText);
    selectionLower_->setVisible(includesImage || editingText);
    auto *commands = static_cast<QHBoxLayout *>(selectionBar_->layout());
    const bool stack = commands->direction() == QBoxLayout::TopToBottom;
    int naturalWidth = commands->contentsMargins().left() + commands->contentsMargins().right() + 4;
    for (int i = 0; i < commands->count(); ++i) {
        if (auto *button = commands->itemAt(i)->widget(); button && !button->isHidden())
            naturalWidth += button->sizeHint().width() + commands->spacing();
    }
    if (stack != (naturalWidth > width()))
        commands->setDirection(stack ? QBoxLayout::LeftToRight : QBoxLayout::TopToBottom);
    selectionBar_->adjustSize();
    const auto size = selectionBar_->size();
    const qreal top = editingImage ? std::min(bounds.top(), rotationHandle(bounds).y() - 11) : bounds.top();
    const qreal bottom = editingImage ? std::max(bounds.bottom(), rotationHandle(bounds).y() + 11) : bounds.bottom();
    constexpr int gap = 9;
    int x = qRound(bounds.center().x() - size.width() / 2.0);
    const int above = qRound(top) - size.height() - gap;
    const int below = qRound(bottom) + gap;
    int y = above;
    if (above < gap) {
        y = below;
        if (below + size.height() + gap > height()) {
            const int right = qRound(bounds.right()) + gap;
            x = right + size.width() <= width() ? right : qRound(bounds.left()) - size.width() - gap;
            y = qRound(bounds.center().y() - size.height() / 2.0);
        }
    }
    selectionBar_->move(std::clamp(x, 0, std::max(0, width() - size.width())),
                        std::clamp(y, 0, std::max(0, height() - size.height())));
    selectionBar_->show();
    selectionBar_->raise();
    updateSelectionPenFeedback();
}

} // namespace canvasfabric
