#pragma once

#include "board_document.h"
#include "pen_input.h"

#include <QCursor>
#include <QHash>
#include <QImage>
#include <QRegion>
#include <QSet>
#include <QTimer>
#include <QVariantAnimation>
#include <QWidget>

#include <functional>

class QContextMenuEvent;
class QLineEdit;
class QKeyEvent;
class QLabel;
class QFrame;
class QMouseEvent;
class QPaintEvent;
class QPlainTextEdit;
class QPushButton;
class QResizeEvent;
class QTouchEvent;
class QToolButton;
class QWheelEvent;

namespace canvasfabric {

enum class InputMode { Hand, Pen };
enum class Tool { Pen, Line, Rectangle, Ellipse, WholeEraser, PointEraser, RectangleSelection, Lasso, Cursor, Laser, Text, Highlighter };
inline const QColor DefaultHighlighterColor(245, 199, 38);
inline const QColor DefaultLaserColor(230, 44, 65);

struct SideBindings {
    quint32 erase = Eraser;
    quint32 select = Barrel;
};

QString toolName(Tool tool);
SideBindings loadSideBindings(const QString &deviceKey);
void saveSideBindings(const QString &deviceKey, const SideBindings &bindings);

class BoardCanvas final : public QWidget {
public:
    explicit BoardCanvas(PenInput &input, QWidget *parent = nullptr, bool desktop = false);
    ~BoardCanvas() override;

    std::function<void()> changed;
    std::function<void(const PenSample &)> trackPenPosition;
    std::function<bool(const PenSample &)> penToolbar;
    const BoardDocument &document() const;
    const BoardPage &page() const;
    int pageIndex() const;
    bool modified() const;
    bool canUndo() const;
    bool canRedo() const;
    bool hasSelection() const;
    qreal zoomPercent() const;
    QString pressureStatus() const;
    Tool selectedTool() const { return tool_; }
    QColor swatch() const { return tool_ == Tool::Highlighter ? highlighterColor_ : color_; }
    Tool visibleTool() const;

    void setDocument(BoardDocument document, bool saved = true);
    quint64 revision() const { return history_.revision(); }
    void markSaved();
    void setMode(InputMode mode);
    void setAutomaticBoardInput(bool enabled);
    void setTool(Tool tool);
    void setBrushWidth(qreal uiWidth);
    void setPressureCurve(qreal exponent);
    void setEraserRadius(qreal radius);
    void setSwatch(const QColor &color);
    void setBrushColor(const QColor &color);
    void setHighlighterColor(const QColor &color);
    void setHighlighterWidth(qreal width);
    void setLaserColor(const QColor &color);
    void setBackground(const QColor &color);
    void setPageIndex(int index);
    void appendPage();
    bool insertPages(QList<BoardPage> pages, QString *error = nullptr);
    qint64 estimatedBytes() const { return history_.estimatedBytes(); }
    bool moveAnnotationsToBoard(const QList<BoardCanvas *> &sources, QString &error);
    bool duplicatePage(QString &error);
    void movePage(int from, int to);
    void renamePage(const QUuid &id, QString name);
    void deletePage();
    void clearPage();
    void undo();
    void redo();
    void resetView();
    bool handleObjectShortcut(QKeyEvent &event);
    void saveSelection();
    bool canPaste() const;
    bool pasteSelection(std::optional<QPointF> target = {});
    bool insertImage(QImage image, std::optional<QPointF> target = {}, QString *error = nullptr);
    void deleteSelection();
    struct SelectionStyle {
        QColor color; // Invalid for a mixed selection.
        std::optional<qreal> maximumWidth; // No width for text and images.
    };
    QPushButton *selectionColorButton() const { return selectionColor_; }
    SelectionStyle selectionStyle() const;
    void setSelectionColor(const QColor &color);
    void setSelectionWidth(qreal maximumWidth);
    void resetPenState();
    void clearPenCursor(bool keepSystemHidden = false);
    void previewPopupPen(QPointF local);
    void penFromToolbar(const PenSample &sample);
    void connectNativeInput(bool enabled);
    void updateDesktopInputStyle();
    void resizeDesktopPage(QSize size);
    void setDesktopCapture(bool enabled);
    bool capturesDesktopInput() const { return desktopCapture_; }
    void finishTextEdit(bool apply = true);

protected:
    bool event(QEvent *event) override;
    bool eventFilter(QObject *watched, QEvent *event) override;
    bool nativeEvent(const QByteArray &type, void *message, qintptr *result) override;
    void paintEvent(QPaintEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseDoubleClickEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    void wheelEvent(QWheelEvent *event) override;
    void keyPressEvent(QKeyEvent *event) override;
    void contextMenuEvent(QContextMenuEvent *event) override;

private:
    friend class BoardEditingTest;

    enum class Source { None, Mouse, Touch, Pen };
    enum class Action { None, Draw, Erase, Select, Move, Scale, Rotate, Laser, Text };

    struct TextEdit {
        BoardObject object;
        QUuid page;
        QFrame *frame;
        QFrame *format;
        QFrame *sizeMenu;
        QPlainTextEdit *editor;
        QLineEdit *size;
        QToolButton *sizeToggle;
        QToolButton *bold;
        QToolButton *italic;
        QToolButton *underline;
        int initialSize;
        quintptr previousWindow = 0;
        quint32 penPointer = 0;
        QPointer<QWidget> penTarget;

        int pixelSize() const;
    };

    struct LaserStroke {
        QColor color;
        QPointF start;
        QPainterPath path;
    };

    struct MoveLayer {
        QPointF origin;
        QImage image;
        bool selected;
    };

    struct MovePreviewKey {
        QTransform view;
        QSize size;
        qreal ratio;
        QUuid page;
        quint64 revision;
        QSet<QUuid> selected;

        bool operator==(const MovePreviewKey &) const = default;
    };

    struct MovePreview {
        MovePreviewKey key;
        QList<MoveLayer> layers;
    };

    struct Gesture {
        Source source = Source::None;
        Action action = Action::None;
        Tool tool = Tool::Pen;
        QPointF start;
        QPointF last;
        QPointF move;
        QPointF anchor;
        qreal scale = 1;
        qreal minScale = 0.05;
        qreal maxScale = 20;
        qreal rotation = 0;
        BoardObject drawing;
        QList<QPainterPath> strokeChunks;
        QRectF strokeBounds;
        QRegion strokeDirty;
        QImage strokeLayer;
        QTransform strokeLayerView;
        QList<QPointF> lasso;
        QRectF lassoBounds;
        QRectF moveBounds;
        std::optional<BoardDocument> erased;
        QList<QPointF> eraseTrace;
        QImage eraseLayer;
        QTransform eraseLayerView;
        qreal eraseRadius = 0;
        bool eraseChanged = false;
        bool textDragging = false;
        bool textDragOnly = false;
    };

    struct PenState {
        quint32 held = 0;
        std::optional<Tool> temporary;
    };

    struct PendingPenSample {
        PenSample sample;
        bool fromToolbar;
    };

    struct TouchState {
        bool hadTwoFingers = false;
        bool draggingView = false;
        QPointF center;
        qreal distance = 0;
    };

    void onPen(const PenSample &sample, bool fromToolbar = false);
    void activateTool(Tool tool);
    void useBoardMouse(QPointF position);
    void processPen(const PenSample &sample, bool fromToolbar);
    void resolveSideRelease(bool stillHeld);
    PenPhase eraserPhase(const PenSample &sample, Tool tool, bool eraserPressed, bool sideEraser);
    QPushButton *selectionButtonAt(QPointF local) const;
    void setPenCursor(QPointF position, Tool tool);
    QRect penCursorBounds() const;
    QColor toolCursorInk(Tool tool) const;
    void updateSystemCursor(bool hidden = false);
    void updateSelectionPenFeedback();
    void touch(QTouchEvent &event);
    void start(Source source, QPointF local, std::optional<qreal> pressure, Tool tool, bool startNewSelection = false);
    void move(QPointF local, std::optional<qreal> pressure);
    void finish(QPointF local, bool includeEndpoint = true);
    void cancel();
    void clearSelection();
    QRectF textDragRect(const Gesture &gesture) const;
    void openTextEditor(QPointF position, QRectF region = {}, QUuid existing = {});
    QWidget *textEditorPanelAt(QPointF local) const;
    void positionTextEditor();
    bool handleTextEditorPen(const PenSample &sample);
    QColor whiteboardBackground() const;
    QColor inkColor() const;
    void addLaserPoint(QPointF point, bool first);
    void clearLaserStrokes();
    QRect laserPaintBounds(QRectF modelBounds) const;
    void select(const Gesture &gesture);
    const BoardObject *objectAt(QPointF position);
    const BoardObject *singleSelectedObject() const;
    void reorderSelection(bool front);
    qint64 availableImagePixels() const;
    void commit(BoardDocument document, bool keepInkLayer = false, const QRegion &dirty = {}, bool appended = false);
    void afterRevision(const QUuid &visiblePage, int fallback);
    QRectF erase(QPointF from, QPointF to);
    bool inkLayerMatches() const;
    bool eraseLayerMatches(const Gesture &gesture) const;
    void rebuildInkLayer();
    MovePreviewKey movePreviewKey() const;
    void requestMovePreview();
    static QList<MoveLayer> renderMoveLayers(const QList<BoardObject> &objects, const MovePreviewKey &key);
    void updateStrokeLayer();
    void ensureEraseLayer();
    void maskErasedSegment(QPointF from, QPointF to);
    void announce(const QRegion &dirty = {});
    void updateView();
    void panBy(QPointF delta);
    void panWithMouse(QPointF local);
    void zoomAt(QPointF local, qreal factor);
    QTransform transform() const;
    QPointF modelPosition(QPointF local) const;
    QPainterPath marquee(const Gesture &gesture) const;
    QRectF selectionModelBounds();
    QRectF visibleSelection();
    QRect movePreviewPaintBounds(QPointF offset) const;
    QList<BoardObject> selectedObjects() const;
    void placeSelectionBar();

    PenInput &input_;
    BoardHistory history_;
    int pageIndex_ = 0;
    InputMode mode_ = InputMode::Hand;
    Tool tool_ = Tool::Pen;
    Tool boardPenTool_ = Tool::Pen;
    bool automaticBoardInput_ = true;
    bool boardCursorSelected_ = false;
    std::optional<QPointF> lastBoardPenPosition_;
    quint32 lastBoardPenTime_ = 0;
    Tool sideSelectionShape_ = Tool::Lasso;
    Brush brush_;
    QColor color_ = QColor(35, 48, 62);
    QColor highlighterColor_ = DefaultHighlighterColor;
    qreal highlighterWidth_ = 22;
    QColor laserColor_ = DefaultLaserColor;
    QList<LaserStroke> laserStrokes_;
    QRectF laserBounds_;
    qreal laserOpacity_ = 1;
    QTimer laserIdleTimer_;
    QVariantAnimation laserFade_;
    qreal eraserRadius_ = 14;
    qreal zoom_ = 1;
    QPointF pan_;
    std::optional<QPointF> mousePan_;
    std::optional<TextEdit> textEdit_;
    std::optional<QPointF> penCursor_;
    Tool penCursorTool_ = Tool::Pen;
    QCursor handCursor_;
    QColor handCursorInk_;
    qreal handCursorRadius_ = 0;
    QPointer<QPushButton> penButton_;
    quint32 penButtonPointer_ = 0;
    QImage inkLayer_;
    QTransform inkLayerView_;
    QUuid inkLayerPage_;
    BoardGeometryCache inkGeometry_;
    QList<QRectF> committedInkBounds_;
    quint64 committedInkBoundsRevision_ = 0;
    QUuid committedInkBoundsPage_;
    std::optional<MovePreview> movePreview_;
    bool movePreviewPending_ = false;
    QTimer zoomPreviewTimer_;
    Gesture gesture_;
    TouchState touch_;
    quint32 penPointer_ = 0;
    bool lightEraseContact_ = false;
    std::optional<quint32> lightEraseAwaitingRelease_;
    QTimer sideReleaseTimer_;
    QList<PendingPenSample> pendingSideSamples_;
    quint32 pendingSideMask_ = 0;
    bool suppressPenUntilUp_ = false;
    bool desktop_ = false;
    bool desktopCapture_ = false;
    bool fitted_ = true;
    std::optional<bool> pressureEffective_;
    quintptr activeDevice_ = 0;
    QHash<quintptr, PenState> penStates_;
    QHash<QString, SideBindings> bindings_;
    QSet<QUuid> selection_;
    QPainterPath selectionPath_;
    QWidget *selectionBar_ = nullptr;
    QPushButton *selectionColor_ = nullptr;
    QPushButton *selectionEditText_ = nullptr;
    QPushButton *selectionRaise_ = nullptr;
    QPushButton *selectionLower_ = nullptr;
    QLabel *selectionPenPoint_ = nullptr;
    QPointer<QPushButton> hoveredSelectionButton_;
};

} // namespace canvasfabric
