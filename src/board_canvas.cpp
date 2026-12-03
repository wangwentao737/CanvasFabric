#include "board_canvas.h"

#include <QApplication>
#include <QBuffer>
#include <QClipboard>
#include <QColorDialog>
#include <QContextMenuEvent>
#include <QCryptographicHash>
#include <QHBoxLayout>
#include <QImage>
#include <QKeyEvent>
#include <QMenu>
#include <QMimeData>
#include <QMouseEvent>
#include <QNativeGestureEvent>
#include <QPaintEvent>
#include <QPainter>
#include <QPushButton>
#include <QRegion>
#include <QSettings>
#include <QTimer>
#include <QTouchEvent>
#include <QWheelEvent>
#include <QtMath>
#include <qt_windows.h>

#include <algorithm>
#include <cmath>
#include <utility>

namespace canvasfabric {
namespace {

constexpr auto ClipboardFormat = "application/x-canvasfabric-objects";
constexpr qreal RawSideEraserPressPressure = 3.0 / 8191;
constexpr qreal RawSideEraserReleasePressure = 1.0 / 8191;
constexpr int SideReleaseConfirmationMs = 18;
constexpr qreal EraserPressPressure = 2.0 / 1024;
constexpr qreal EraserReleasePressure = 1.0 / 1024;
constexpr qsizetype StrokeChunkPoints = 64;
constexpr int LaserIdleMs = 1500;
constexpr int LaserFadeMs = 350;
constexpr qreal LaserMoveThreshold = 1;
const QColor DefaultInk(35, 48, 62);
const QColor LightInk(249, 250, 251);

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

QRectF scaleHandle(QRectF bounds)
{
    return QRectF(bounds.bottomRight() - QPointF(6, 6), QSizeF(12, 12));
}

qreal magnitude(QPointF point)
{
    return std::hypot(point.x(), point.y());
}

QStringView penPhaseText(PenPhase phase)
{
    switch (phase) {
    case PenPhase::Hover: return u"悬停";
    case PenPhase::Down: return u"开始";
    case PenPhase::Move: return u"移动";
    case PenPhase::Up: return u"结束";
    case PenPhase::Cancel: return u"取消";
    }
    return {};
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
    case Tool::Pen: return QStringLiteral("画笔");
    case Tool::Line: return QStringLiteral("直线");
    case Tool::Rectangle: return QStringLiteral("矩形");
    case Tool::Ellipse: return QStringLiteral("椭圆");
    case Tool::WholeEraser: return QStringLiteral("整笔擦");
    case Tool::PointEraser: return QStringLiteral("局部擦");
    case Tool::RectangleSelection: return QStringLiteral("矩形框选");
    case Tool::Lasso: return QStringLiteral("自由套索");
    case Tool::Cursor: return QStringLiteral("光标");
    case Tool::Laser: return QStringLiteral("激光笔");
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
                                   | Qt::WindowDoesNotAcceptFocus
                             : Qt::WindowFlags{}),
      input_(input),
      desktop_(desktop)
{
    setAttribute(Qt::WA_AcceptTouchEvents);
    setFocusPolicy(desktop ? Qt::NoFocus : Qt::StrongFocus);
    sideReleaseTimer_.setSingleShot(true);
    sideReleaseTimer_.setTimerType(Qt::PreciseTimer);
    connect(&sideReleaseTimer_, &QTimer::timeout, this, [this] { resolveSideRelease(false); });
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

    selectionBar_ = new QWidget(this);
    selectionBar_->setStyleSheet(QStringLiteral(
        "QWidget { background: #f3f7fa; color: #182a38; border-radius: 5px; }"
        "QPushButton { border: 1px solid #d3dee7; padding: 5px 8px; }"
        "QPushButton:hover { background: #e1edf3; }"));
    auto *row = new QHBoxLayout(selectionBar_);
    row->setContentsMargins(5, 5, 5, 5);
    row->setSpacing(4);
    const auto button = [this, row](const QString &label, std::function<void()> action) {
        auto *control = new QPushButton(label, selectionBar_);
        control->setFocusPolicy(Qt::NoFocus);
        row->addWidget(control);
        connect(control, &QPushButton::clicked, selectionBar_, std::move(action));
    };
    button(QStringLiteral("复制"), [this] { saveSelection(); });
    button(QStringLiteral("粘贴"), [this] { pasteSelection(); });
    button(QStringLiteral("删除"), [this] { deleteSelection(); });
    button(QStringLiteral("改色"), [this] {
        const auto selected = selectedObjects();
        if (selected.isEmpty())
            return;
        const auto chosen = QColorDialog::getColor(selected.first().color, this, QStringLiteral("选区颜色"));
        if (chosen.isValid())
            setSelectionColor(chosen);
    });
    selectionBar_->hide();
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
        return QStringLiteral("笔尖待测");
    return *pressureEffective_ ? QStringLiteral("压感有效") : QStringLiteral("固定线宽");
}

Tool BoardCanvas::visibleTool() const
{
    return penStates_.value(activeDevice_).temporary.value_or(tool_);
}

void BoardCanvas::setDocument(BoardDocument document)
{
    if (document.pages.isEmpty())
        return;
    cancel();
    clearLaserStrokes();
    clearSelection();
    inkLayer_ = {};
    pageIndex_ = 0;
    history_.reset(std::move(document));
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
    resetPenState();
    mode_ = mode;
    announce();
}

void BoardCanvas::setTool(Tool tool)
{
    cancel();
    if (isEraser(tool))
        clearLaserStrokes();
    if (tool_ != tool)
        clearPenCursor();
    tool_ = tool;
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
    eraserRadius_ = std::clamp(radius, 2.0, 80.0);
}

void BoardCanvas::setSwatch(const QColor &color)
{
    if (hasSelection())
        setSelectionColor(color);
    else
        color_ = color;
}

void BoardCanvas::setLaserColor(const QColor &color)
{
    if (color.isValid())
        laserColor_ = color;
}

void BoardCanvas::setBackground(const QColor &color)
{
    if (desktop_ || page().background == color)
        return;
    cancel();
    auto document = history_.document();
    document.pages[pageIndex_].background = color;
    commit(std::move(document));
}

void BoardCanvas::setPageIndex(int index)
{
    if (index < 0 || index >= document().pages.size() || index == pageIndex_)
        return;
    cancel();
    clearLaserStrokes();
    clearSelection();
    pageIndex_ = index;
    resetView();
}

void BoardCanvas::appendPage()
{
    if (desktop_)
        return;
    cancel();
    clearLaserStrokes();
    clearSelection();
    auto document = history_.document();
    BoardPage newPage;
    newPage.background = page().background;
    document.pages.insert(++pageIndex_, std::move(newPage));
    history_.commit(std::move(document));
    resetView();
}

void BoardCanvas::deletePage()
{
    if (desktop_ || document().pages.size() <= 1)
        return;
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
    const auto visible = page().id;
    cancel();
    if (history_.undo())
        afterRevision(visible, pageIndex_);
}

void BoardCanvas::redo()
{
    const auto visible = page().id;
    cancel();
    if (history_.redo())
        afterRevision(visible, pageIndex_);
}

void BoardCanvas::resetView()
{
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

void BoardCanvas::pasteSelection(std::optional<QPointF> target)
{
    const auto *mime = QApplication::clipboard()->mimeData();
    if (!mime || !mime->hasFormat(ClipboardFormat))
        return;
    auto copies = decodeClipboard(mime->data(ClipboardFormat));
    if (!copies || copies->isEmpty())
        return;
    cancel();
    const QPointF offset = target ? modelPosition(*target) - objectBounds(*copies).center() : QPointF(24, 24);
    clearSelection();
    auto document = history_.document();
    auto &objects = document.pages[pageIndex_].objects;
    for (auto &copy : *copies) {
        copy.id = QUuid::createUuid();
        copy.transform(1, {}, offset);
        selection_.insert(copy.id);
        objects.append(std::move(copy));
    }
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

void BoardCanvas::setSelectionColor(const QColor &color)
{
    if (!hasSelection() || !color.isValid())
        return;
    cancel();
    auto document = history_.document();
    bool altered = false;
    for (auto &object : document.pages[pageIndex_].objects) {
        if (selection_.contains(object.id) && object.color != color) {
            object.color = color;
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
    if (keepSystemHidden && cursor().shape() != Qt::BlankCursor)
        setCursor(Qt::BlankCursor);
    else if (!keepSystemHidden && cursor().shape() == Qt::BlankCursor)
        unsetCursor();
}

QRect BoardCanvas::penCursorBounds() const
{
    if (!penCursor_)
        return {};
    const qreal radius = penCursorTool_ == Tool::PointEraser ? eraserRadius_ + 3 : 9;
    return QRectF(*penCursor_ - QPointF(radius, radius), QSizeF(2 * radius, 2 * radius)).toAlignedRect();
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
    update(QRegion(previous).united(penCursorBounds()));
}

void BoardCanvas::previewPopupPen(QPointF local)
{
    if (QRectF(rect()).contains(local))
        setPenCursor(local, Tool::Pen);
    else
        clearPenCursor();
}

void BoardCanvas::connectNativeInput(bool enabled)
{
    if (enabled)
        input_.attach(*this, [this](const PenSample &sample) { onPen(sample); }, {}, true);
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
    if (!enabled)
        connectNativeInput(false);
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
    const auto target = desktopCapture_ ? style & ~WS_EX_TRANSPARENT : style | WS_EX_TRANSPARENT;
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
        resetPenState();
        break;
    case QEvent::UngrabMouse:
        if (gesture_.source == Source::Mouse)
            cancel();
        break;
    default:
        break;
    }
    return QWidget::event(event);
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
                          const QRegion &dirty, QHash<QUuid, QPainterPath> *outlines = nullptr)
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
    for (const auto &object : objects) {
        const auto bounds = view.mapRect(object.approximateBounds()).adjusted(-2, -2, 2, 2).toAlignedRect();
        if (!dirty.intersects(bounds))
            continue;
        if (outlines) {
            auto found = outlines->constFind(object.id);
            if (found == outlines->cend())
                found = outlines->insert(object.id, object.outline());
            painter.fillPath(found.value(), object.color);
        } else {
            painter.fillPath(object.outline(), object.color);
        }
    }
}

void BoardCanvas::rebuildInkLayer()
{
    const qreal ratio = devicePixelRatioF();
    inkLayer_ = QImage(qCeil(width() * ratio), qCeil(height() * ratio), QImage::Format_ARGB32_Premultiplied);
    if (inkLayer_.isNull())
        return;
    inkLayer_.setDevicePixelRatio(ratio);
    inkLayer_.fill(Qt::transparent);
    inkLayerView_ = transform();
    inkLayerPage_ = page().id;
    paintInkLayer(inkLayer_, inkLayerView_, page().objects, QRegion(rect()));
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
                      QRegion(rect()), &gesture_.wholeEraseOutlines);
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
        painter.fillRect(event->rect(), page().background);
    else {
        painter.setCompositionMode(QPainter::CompositionMode_Source);
        painter.fillRect(event->rect(), QColor(0, 0, 0, 1));
        painter.setCompositionMode(QPainter::CompositionMode_SourceOver);
    }
    painter.setRenderHint(QPainter::Antialiasing);
    const auto view = transform();
    const bool transforming = gesture_.action == Action::Move || gesture_.action == Action::Scale;
    const bool erasing = gesture_.eraseChanged;
    if (!transforming) {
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
    if (transforming || (erasing ? gesture_.eraseLayer.isNull() : inkLayer_.isNull())) {
        const auto dirty = view.inverted().mapRect(QRectF(event->rect()).adjusted(-2, -2, 2, 2));
        const auto &objects = erasing ? gesture_.erased->pages.at(pageIndex_).objects : page().objects;
        for (const auto &object : objects) {
            if (transforming && selection_.contains(object.id)) {
                auto adjusted = object;
                adjusted.transform(gesture_.scale, gesture_.anchor, gesture_.move);
                if (adjusted.approximateBounds().intersects(dirty))
                    painter.fillPath(adjusted.outline(), adjusted.color);
            } else if (object.approximateBounds().intersects(dirty)) {
                painter.fillPath(object.outline(), object.color);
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

    const QColor selectionColor(29, 137, 172);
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
        painter.fillPath(path, QColor(29, 137, 172, 32));
        selectionOutline(path);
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
        painter.setPen(Qt::NoPen);
        painter.setBrush(selectionColor);
        painter.drawRoundedRect(scaleHandle(bounds), 2, 2);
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
    if (penCursor_) {
        painter.resetTransform();
        if (penCursorTool_ == Tool::PointEraser || penCursorTool_ == Tool::WholeEraser) {
            const qreal radius = penCursorTool_ == Tool::PointEraser ? eraserRadius_ : 6;
            painter.setBrush(Qt::NoBrush);
            painter.setPen(QPen(Qt::white, 2.5));
            painter.drawEllipse(*penCursor_, radius, radius);
            painter.setPen(QPen(QColor(25, 32, 42), 1));
            painter.drawEllipse(*penCursor_, radius, radius);
        } else {
            painter.setPen(QPen(Qt::white, 1));
            painter.setBrush(QColor(25, 32, 42));
            painter.drawEllipse(*penCursor_, 2.5, 2.5);
        }
    }
}

void BoardCanvas::resizeEvent(QResizeEvent *event)
{
    QWidget::resizeEvent(event);
    if (fitted_ && !desktop_)
        resetView();
    else
        placeSelectionBar();
}

void BoardCanvas::mousePressEvent(QMouseEvent *event)
{
    if (event->button() == Qt::LeftButton && mode_ == InputMode::Hand && tool_ != Tool::Cursor) {
        if (!desktop_)
            setFocus(Qt::MouseFocusReason);
        start(Source::Mouse, event->position(), {}, tool_);
        event->accept();
    } else {
        QWidget::mousePressEvent(event);
    }
}

void BoardCanvas::mouseMoveEvent(QMouseEvent *event)
{
    if (gesture_.source == Source::Mouse) {
        move(event->position(), {});
        event->accept();
    } else {
        QWidget::mouseMoveEvent(event);
    }
}

void BoardCanvas::mouseReleaseEvent(QMouseEvent *event)
{
    if (event->button() == Qt::LeftButton && gesture_.source == Source::Mouse) {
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
    const auto pixels = event->pixelDelta();
    const auto steps = event->angleDelta();
    if (event->modifiers().testFlag(Qt::ControlModifier)) {
        const qreal delta = pixels.isNull() ? steps.y() / 120.0 : pixels.y() / 70.0;
        zoomAt(event->position(), std::pow(1.16, delta));
    } else {
        fitted_ = false;
        pan_ += pixels.isNull() ? QPointF(steps) / 2.5 : QPointF(pixels);
        announce();
    }
    event->accept();
}

void BoardCanvas::keyPressEvent(QKeyEvent *event)
{
    if (desktop_) {
        QWidget::keyPressEvent(event);
        return;
    }
    if (event->matches(QKeySequence::Copy))
        saveSelection();
    else if (event->matches(QKeySequence::Paste))
        pasteSelection(rect().center());
    else if (event->matches(QKeySequence::Undo))
        undo();
    else if (event->matches(QKeySequence::Redo))
        redo();
    else if (event->key() == Qt::Key_Delete)
        deleteSelection();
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
    if (tool_ == Tool::Cursor || (desktop_ && mode_ == InputMode::Pen)) {
        event->ignore();
        return;
    }
    QMenu menu;
    auto *paste = menu.addAction(QStringLiteral("粘贴"));
    const auto *mime = QApplication::clipboard()->mimeData();
    paste->setEnabled(mime && mime->hasFormat(ClipboardFormat));
    if (menu.exec(event->globalPos()) == paste)
        pasteSelection(event->pos());
}

PenPhase BoardCanvas::eraserPhase(const PenSample &sample, Tool tool, bool eraserPressed, bool sideEraser)
{
    const bool eraser = isEraser(tool);
    const auto force = sample.rawPressure.value_or(sample.pressure.value_or(0));
    const bool hasRawSidePressure = sideEraser && sample.rawPressure.has_value();
    const auto pressPressure = hasRawSidePressure ? RawSideEraserPressPressure : EraserPressPressure;
    const auto releasePressure = hasRawSidePressure ? RawSideEraserReleasePressure : EraserReleasePressure;
    const bool pressureHeld = force > releasePressure;
    if (lightEraseAwaitingRelease_ == sample.pointer && !pressureHeld)
        lightEraseAwaitingRelease_.reset();

    if (eraserPressed && penPointer_ == sample.pointer && sample.rawPressure.value_or(0) >= RawSideEraserPressPressure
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
        && lightEraseAwaitingRelease_ != sample.pointer && force >= pressPressure)
        return PenPhase::Down;
    return sample.phase;
}

void BoardCanvas::tracePenRoute(const PenSample &sample, PenPhase phase, QPointF position, Tool tool, QStringView route)
{
    if (!input_.diagnosticsEnabled() || sample.historical)
        return;
    if (lastPenTrace_ && phase != PenPhase::Cancel && lastPenTrace_->pointer == sample.pointer
        && lastPenTrace_->phase == phase && lastPenTrace_->tool == tool && lastPenTrace_->signalsHeld == sample.signalsHeld
        && sample.timeMs - lastPenTrace_->timeMs < 25)
        return;
    lastPenTrace_ = PenTraceFrame{sample.pointer, sample.timeMs, sample.signalsHeld, phase, tool};
    const auto pressure = [](std::optional<qreal> value) {
        return value ? QString::number(*value, 'f', 5) : QStringLiteral("无");
    };
    input_.recordCanvasDiagnostic(QStringLiteral("%1 · %2 · 笔#%3 · %4→%5 · %6 · 侧键 %7"
        " · 压力 %8／原始归一化 %9 · 输入屏幕像素 (%10, %11) · 映射画布坐标 (%12, %13)"
        " · 笔尖标记 %14 · 画布隐藏系统光标 %15 · 擦除手势 %16 · 框选手势 %17 · 选中 %18")
        .arg(desktop_ ? QStringLiteral("屏幕批注") : QStringLiteral("独立白板"), route)
        .arg(sample.pointer).arg(penPhaseText(sample.phase), penPhaseText(phase)).arg(toolName(tool))
        .arg(penSignalList(sample.signalsHeld)).arg(pressure(sample.pressure), pressure(sample.rawPressure))
        .arg(sample.screenPixels.x()).arg(sample.screenPixels.y()).arg(position.x()).arg(position.y())
        .arg(penCursor_.has_value()).arg(cursor().shape() == Qt::BlankCursor).arg(gesture_.action == Action::Erase)
        .arg(gesture_.action == Action::Select).arg(selection_.size()));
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

void BoardCanvas::processPen(const PenSample &sample, bool fromToolbar)
{
    if (sample.phase == PenPhase::Cancel) {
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
        tracePenRoute(sample, PenPhase::Cancel, sample.local, visibleTool(), u"画布");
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
    const auto currentTool = tool_ == Tool::Cursor ? Tool::Cursor : visibleTool();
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
        tracePenRoute(sample, phase, position, currentTool, fromToolbar ? u"原生浮条→工具栏" : u"底部工具栏");
        return;
    }
    if (eraserPressed)
        clearLaserStrokes();
    auto *button = newSideSelection ? nullptr : selectionButtonAt(position);
    const bool pressureChanged = (phase == PenPhase::Down || phase == PenPhase::Move)
        && pressureEffective_ != sample.pressure.has_value();
    if (pressureChanged)
        pressureEffective_ = sample.pressure.has_value();

    if (currentTool != Tool::Cursor)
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
        tracePenRoute(sample, phase, position, currentTool, u"选区菜单");
        return;
    }
    if (sample.phase == PenPhase::Down && penPointer_ == 0 && button) {
        penButton_ = button;
        penButtonPointer_ = sample.pointer;
        button->setDown(true);
        tracePenRoute(sample, phase, position, currentTool, u"选区菜单");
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
    tracePenRoute(sample, phase, position, currentTool, fromToolbar ? u"原生浮条→画布" : u"画布");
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
    if (gesture_.source != Source::None || tool == Tool::Cursor)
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
    const bool eraser = isEraser(tool);
    const auto selectedBounds = hadSelection ? visibleSelection() : QRectF{};
    QRectF inkDirty;
    if (!eraser && !startNewSelection && hadSelection && scaleHandle(selectedBounds).adjusted(-3, -3, 3, 3).contains(local)) {
        gesture_.action = Action::Scale;
        gesture_.anchor = modelPosition(selectedBounds.topLeft());
    } else if (!eraser && !startNewSelection && hadSelection
               && (selectionPath_.isEmpty() ? selectedBounds.contains(local) : selectionPath_.contains(point))) {
        gesture_.action = Action::Move;
    } else if (tool == Tool::RectangleSelection || tool == Tool::Lasso) {
        gesture_.action = Action::Select;
        gesture_.lasso.append(point);
    } else if (eraser) {
        clearLaserStrokes();
        clearSelection();
        gesture_.action = Action::Erase;
        gesture_.eraseRadius = eraserRadius_ / zoom_;
        if (tool == Tool::WholeEraser)
            gesture_.erased = history_.document();
        inkDirty = erase(point, point);
    } else {
        clearSelection();
        gesture_.action = Action::Draw;
        auto &object = gesture_.drawing;
        object.kind = drawingKind(tool);
        object.color = !desktop_ && color_ == DefaultInk && page().background.lightness() < 100 ? LightInk : color_;
        object.brush = brush_;
        object.points.append({point, pressure});
        if (object.kind == ObjectKind::Stroke) {
            gesture_.strokeChunks.append(object.outline());
            gesture_.strokeBounds = gesture_.strokeChunks.first().controlPointRect();
        } else {
            object.points.append({point, pressure});
        }
        inkDirty = object.approximateBounds();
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
    case Action::Select:
        if (position != gesture_.last && gesture_.tool == Tool::Lasso)
            gesture_.lasso.append(position);
        redrawAll = true;
        break;
    case Action::Move:
        gesture_.move = position - gesture_.start;
        redrawAll = true;
        break;
    case Action::Scale: {
        const auto diagonal = gesture_.start - gesture_.anchor;
        const auto length = QPointF::dotProduct(diagonal, diagonal);
        if (length > 0)
            gesture_.scale = std::clamp(QPointF::dotProduct(position - gesture_.anchor, diagonal) / length, 0.05, 20.0);
        redrawAll = true;
        break;
    }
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
        commit(std::move(document), keepDrawLayer, dirty);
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
                               keepLayer ? &changedBounds : nullptr)) {
                QRegion dirty;
                if (keepLayer) {
                    for (const auto &bounds : std::as_const(changedBounds))
                        dirty += inkLayerView_.mapRect(bounds).adjusted(-2, -2, 2, 2).toAlignedRect();
                    paintInkLayer(inkLayer_, inkLayerView_, objects, dirty.intersected(rect()));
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
               || (gesture.action == Action::Scale && !qFuzzyCompare(gesture.scale, 1))) {
        auto document = history_.document();
        for (auto &object : document.pages[pageIndex_].objects) {
            if (selection_.contains(object.id))
                object.transform(gesture.scale, gesture.anchor, gesture.move);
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
        QPainterPath point;
        point.addEllipse(gesture.last, 5 / zoom_, 5 / zoom_);
        for (auto it = page().objects.crbegin(); it != page().objects.crend(); ++it) {
            if (point.intersects(it->outline())) {
                selection_.insert(it->id);
                break;
            }
        }
    } else {
        const auto region = marquee(gesture);
        for (const auto &object : page().objects) {
            if (region.contains(object.outline()))
                selection_.insert(object.id);
        }
        if (hasSelection() && gesture.tool == Tool::Lasso)
            selectionPath_ = region;
    }
    announce();
}

void BoardCanvas::commit(BoardDocument document, bool keepInkLayer, const QRegion &dirty)
{
    if (!keepInkLayer)
        inkLayer_ = {};
    history_.commit(std::move(document));
    announce(keepInkLayer ? dirty : QRegion{});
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
    if (gesture_.tool == Tool::PointEraser) {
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
    if (eraseObjects(objects, from, to, gesture_.eraseRadius, true, &dirty)) {
        gesture_.eraseChanged = true;
        const auto region = gesture_.eraseLayerView.mapRect(dirty).adjusted(-2, -2, 2, 2).toAlignedRect();
        paintInkLayer(gesture_.eraseLayer, gesture_.eraseLayerView, objects, QRegion(region.intersected(rect())),
                      &gesture_.wholeEraseOutlines);
    }
    return dirty;
}

void BoardCanvas::announce(const QRegion &dirty)
{
    placeSelectionBar();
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
    zoom_ = std::clamp(zoom_ * factor, 0.05, 10.0);
    fitted_ = false;
    pan_ += local - transform().map(point);
    announce();
}

QTransform BoardCanvas::transform() const
{
    if (desktop_)
        return {};
    const QPointF centered(width() / 2.0 - page().size.width() * zoom_ / 2,
                           height() / 2.0 - page().size.height() * zoom_ / 2);
    return QTransform::fromTranslate(centered.x() + pan_.x(), centered.y() + pan_.y()).scale(zoom_, zoom_);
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

QRectF BoardCanvas::visibleSelection() const
{
    QRectF bounds = objectBounds(selectedObjects());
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

void BoardCanvas::placeSelectionBar()
{
    if (!selectionBar_)
        return;
    if (!hasSelection() || gesture_.source != Source::None || (desktop_ && !desktopCapture_)) {
        selectionBar_->hide();
        return;
    }
    selectionBar_->adjustSize();
    const auto bounds = visibleSelection();
    if (!bounds.intersects(rect())) {
        selectionBar_->hide();
        return;
    }
    const auto size = selectionBar_->size();
    const int right = qRound(bounds.right()) + 10;
    const int x = right + size.width() <= width() ? right : qRound(bounds.left()) - size.width() - 10;
    const int y = qRound(bounds.top()) >= size.height() + 7 ? qRound(bounds.top()) - size.height() - 7
                                                             : qRound(bounds.bottom()) + 10;
    selectionBar_->move(std::clamp(x, 0, std::max(0, width() - size.width())),
                        std::clamp(y, 0, std::max(0, height() - size.height())));
    selectionBar_->show();
    selectionBar_->raise();
}

} // namespace canvasfabric
