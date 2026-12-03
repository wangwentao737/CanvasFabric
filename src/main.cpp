#include "board_canvas.h"
#include "board_export.h"
#include "desktop_pen_switch.h"
#include "pen_settings.h"

#include <QApplication>
#include <QActionGroup>
#include <QCloseEvent>
#include <QColorDialog>
#include <QComboBox>
#include <QDateTime>
#include <QDir>
#include <QElapsedTimer>
#include <QFileDialog>
#include <QFrame>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QIcon>
#include <QInputDialog>
#include <QLabel>
#include <QMenu>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPainter>
#include <QPixmap>
#include <QPushButton>
#include <QSaveFile>
#include <QScreen>
#include <QSettings>
#include <QShortcut>
#include <QSignalBlocker>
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
#include <utility>

namespace canvasfabric {
namespace {

constexpr int RestoreCursorHotkey = 11;
constexpr qreal ToolbarOpacity = 0.91;
constexpr int PenTraceDurationMs = 30000;
constexpr qsizetype PenTraceLineLimit = 6000;
const QString StartPenTrace = QStringLiteral("记录笔输入（30 秒）");
const QColor WhiteBoard(252, 253, 252);
const QColor BlackBoard(23, 30, 33);
const QString ShelfStyle = QStringLiteral(
    "QFrame#shelf, QFrame#pages { background: #18333b; border: 1px solid #274751; border-radius: 12px; }"
    "QLabel { color: #e5eef1; }"
    "QToolButton, QPushButton { color: #f0f5f6; background: #24444d; border: none; border-radius: 6px; padding: 6px 9px; }"
    "QToolButton:hover, QPushButton:hover { background: #345c64; }"
    "QToolButton:checked { color: #fff; background: #437d79; }"
    "QToolButton:disabled, QPushButton:disabled { color: #a5b5b7; background: #293e44; }"
    "QToolButton::menu-indicator { image: none; }");
const QString ToolOptionsStyle = QStringLiteral(
    "QMenu#toolOptions { background: #f4faf8; color: #17383b; border: 1px solid #88aaa6; padding: 6px; }"
    "QMenu#toolOptions::item { padding: 8px 18px 8px 32px; min-width: 122px; border: 1px solid transparent; }"
    "QMenu#toolOptions::item:selected { color: #123d37; background: #deefe9; border: 1px solid #9cbfb4; }"
    "QMenu#toolOptions::separator { height: 1px; background: #c6dad6; margin: 4px 8px; }"
    "QToolButton#paletteSwatch { background: #f4faf8; border: 1px solid #b4ccc7; border-radius: 7px; padding: 3px; }"
    "QToolButton#paletteSwatch:hover, QToolButton#paletteSwatch:focus { background: #deefe9; border-color: #65958a; }"
    "QToolButton#paletteSwatch:checked { background: #deefe9; border: 2px solid #236c5d; }"
    "QToolButton#paletteSwatch:pressed { background: #c6e1d8; }"
    "QLabel#paletteLabel { color: #476861; }");

enum class ToolGroup { Draw, Erase, Select, Cursor };

ToolGroup toolGroup(Tool tool)
{
    switch (tool) {
    case Tool::Pen:
    case Tool::Line:
    case Tool::Rectangle:
    case Tool::Ellipse: return ToolGroup::Draw;
    case Tool::WholeEraser:
    case Tool::PointEraser: return ToolGroup::Erase;
    case Tool::RectangleSelection:
    case Tool::Lasso: return ToolGroup::Select;
    case Tool::Cursor: return ToolGroup::Cursor;
    }
    return ToolGroup::Cursor;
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

void openToolOptions(QToolButton &button, QMenu &menu)
{
    constexpr int gap = 6;
    const auto origin = button.mapToGlobal(QPoint());
    const auto size = menu.sizeHint();
    const auto *screen = button.screen();
    if (!screen) {
        menu.popup(origin - QPoint(0, size.height() + gap));
        return;
    }

    const auto available = screen->availableGeometry();
    const int below = origin.y() + button.height() + gap;
    const int spaceAbove = origin.y() - available.top() - gap;
    const int spaceBelow = available.bottom() - below + 1;
    const bool opensAbove = size.height() <= spaceAbove || spaceAbove >= spaceBelow;
    const int x = std::clamp(origin.x(), available.left(),
                             std::max(available.left(), available.right() - size.width() + 1));
    const int y = std::clamp(opensAbove ? origin.y() - size.height() - gap : below, available.top(),
                             std::max(available.top(), available.bottom() - size.height() + 1));
    menu.popup(QPoint(x, y));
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

class ShelfMenu final : public QMenu {
public:
    ShelfMenu(PenInput &input, QToolButton *owner) : QMenu(owner), input_(input), opener_(owner)
    {
        penPoint_ = createPenPoint(this, QStringLiteral("menuPenPointer"));
        connect(this, &QMenu::aboutToShow, this, [this] {
            input_.attach(*this, [this](const PenSample &sample) { receivePen(sample); }, {}, true,
                [this] { QTimer::singleShot(0, this, [this] { hide(); }); });
        });
        connect(this, &QMenu::aboutToHide, this, [this] {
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
        const bool inside = QRectF(rect()).contains(local);
        penPointActive_ = true;
        if (cursor().shape() != Qt::BlankCursor)
            setCursor(Qt::BlankCursor);
        if (inside)
            movePenPoint(*penPoint_, local);
        else
            penPoint_->hide();
        if (outsidePen)
            outsidePen(inside ? std::nullopt : std::optional<QPointF>{sample.screenPixels});

        if (closingPointer_ && closingPointer_ == sample.pointer) {
            if (sample.phase == PenPhase::Up) {
                closingPointer_ = 0;
                if (!inside)
                    QTimer::singleShot(0, this, [this] { hide(); });
            }
        } else if (!inside && !pressedPointer_ && !closingPointer_ && sample.phase == PenPhase::Down) {
            closingPointer_ = sample.pointer;
        } else {
            handleMenuItem(sample, local.toPoint());
        }
        return true;
    }

protected:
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
        if (restoreCursors)
            restoreCursors();
    }

    void clearPenPress()
    {
        if (pressedButton_)
            pressedButton_->setDown(false);
        pressedButton_.clear();
        pressed_.clear();
        pressedPointer_ = 0;
        closingPointer_ = 0;
    }

    void handleMenuItem(const PenSample &sample, QPoint point)
    {
        auto *button = qobject_cast<QToolButton *>(childAt(point));
        if (button && !button->isEnabled())
            button = nullptr;
        auto *action = actionAt(point);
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
    quint32 pressedPointer_ = 0;
    quint32 closingPointer_ = 0;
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
        setWindowOpacity(ToolbarOpacity);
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

    void setDragHandle(QWidget *handle) { dragHandle_ = handle; }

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
            auto *menu = dynamic_cast<ShelfMenu *>(popup);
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
            if (sample.phase == PenPhase::Move)
                dragTo(sample.screenPixels / dragPixelRatio_);
            else if (sample.phase == PenPhase::Up)
                endDrag();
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
                        else if (auto *combo = qobject_cast<QComboBox *>(pressed.data()))
                            combo->showPopup();
                    });
                }
            }
            return true;
        }
        if (!pressedPointer_ && !dragOffset_ && sample.phase == PenPhase::Down) {
            if (onHandle && moveShelf) {
                dragPointer_ = sample.pointer;
                dragPixelRatio_ = devicePixelRatioF();
                beginDrag(sample.screenPixels / dragPixelRatio_);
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

protected:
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
        if (event->button() == Qt::LeftButton && moveShelf && !dragOffset_ && !pressedPointer_) {
            beginDrag(event->globalPosition());
            event->accept();
        } else {
            QFrame::mousePressEvent(event);
        }
    }

    void mouseMoveEvent(QMouseEvent *event) override
    {
        if (dragOffset_ && !dragPointer_ && event->buttons().testFlag(Qt::LeftButton)) {
            dragTo(event->globalPosition());
            event->accept();
        } else {
            QFrame::mouseMoveEvent(event);
        }
    }

    void mouseReleaseEvent(QMouseEvent *event) override
    {
        if (dragOffset_ && !dragPointer_ && event->button() == Qt::LeftButton) {
            endDrag();
            event->accept();
        } else {
            QFrame::mouseReleaseEvent(event);
        }
    }

private:
    void updatePenCursor()
    {
        const auto shape = nativePenPresent_ || !penMarker_->isHidden() ? Qt::BlankCursor
            : dragOffset_ && !dragPointer_ ? Qt::ClosedHandCursor : Qt::ArrowCursor;
        if (cursor().shape() != shape)
            setCursor(shape);
    }

    bool hitDragHandle(QPointF point) const
    {
        return dragHandle_ && dragHandle_->isVisible() && QRectF(dragHandle_->geometry()).contains(point);
    }

    void beginDrag(QPointF position)
    {
        dragOffset_ = position - QPointF(pos());
        updatePenCursor();
    }

    void dragTo(QPointF position)
    {
        if (dragOffset_ && moveShelf)
            moveShelf((position - *dragOffset_).toPoint());
    }

    void endDrag()
    {
        dragOffset_.reset();
        dragPointer_ = 0;
        updatePenCursor();
    }

    QWidget *penControlAt(QPointF point)
    {
        auto *child = childAt(point.toPoint());
        return child && child->isEnabled() && (qobject_cast<QAbstractButton *>(child) || qobject_cast<QComboBox *>(child))
            ? child : nullptr;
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
    QPointer<QWidget> dragHandle_;
    QLabel *penMarker_ = nullptr;
    bool nativePenPresent_ = false;
    std::optional<QPointF> dragOffset_;
    quint32 dragPointer_ = 0;
    qreal dragPixelRatio_ = 1;
};

QPoint clampShelf(QPoint point, QSize size, QRect bounds)
{
    return QPoint(qBound(bounds.left(), point.x(), qMax(bounds.left(), bounds.right() - size.width() + 1)),
                  qBound(bounds.top(), point.y(), qMax(bounds.top(), bounds.bottom() - size.height() + 1)));
}

struct Shelf {
    QFrame *frame = nullptr;
    QBoxLayout *layout = nullptr;
    QHBoxLayout *controls = nullptr;
    QHBoxLayout *details = nullptr;
    QToolButton *mode = nullptr;
    QToolButton *draw = nullptr;
    QToolButton *cursor = nullptr;
    QToolButton *erase = nullptr;
    QToolButton *select = nullptr;
    QAction *customColor = nullptr;
    QAction *automatic = nullptr;
    QAction *penTrace = nullptr;
    QToolButton *undo = nullptr;
    QToolButton *redo = nullptr;
    QLabel *status = nullptr;
    QComboBox *screens = nullptr;
};

class CanvasFabricWindow final : public QWidget {
public:
    explicit CanvasFabricWindow(PenInput &input)
        : input_(input), desktopPenSwitch_([this](bool pen) {
            if (!pen) {
                canvas().clearPenCursor();
                activeShelf().clearPenTracking();
            }
            if (onDesktop_ && desktop_ && desktopMode_ == InputMode::Pen && autoDesktopInput_)
                chooseTool(pen ? desktopLastPenTool_ : Tool::Cursor);
        })
    {
        const QSettings settings;
        brushWidth_ = std::clamp(settings.value(QStringLiteral("brush/maximumWidth"), brushWidth_).toInt(), 1, 60);
        const QColor savedColor(settings.value(QStringLiteral("brush/customColor")).toString());
        if (savedColor.isValid())
            customColor_ = savedColor;
        setWindowFlags(Qt::Window | Qt::FramelessWindowHint);
        setWindowTitle(QStringLiteral("织墨白板[*]"));
        board_ = new BoardCanvas(input_, this);
        board_->trackPenPosition = [this](const PenSample &sample) {
            desktopPenSwitch_.penPosition(sample);
        };
        BoardDocument initial;
        initial.pages[0].background = WhiteBoard;
        board_->setDocument(std::move(initial));
        auto *boardToolbar = new FloatingShelf(input_, this);
        boardToolbar->setWindowTitle(QStringLiteral("白板工具栏"));
        boardToolbar->moveShelf = [this](QPoint point) {
            boardShelfPosition_ = point;
            positionBoardControls();
        };
        boardShelf_ = createShelf(boardToolbar, false);
        routePenToShelf(*board_, *boardToolbar);
        boardToolbar->nativePenSample = [this, boardToolbar](const PenSample &sample) {
            forwardShelfPen(*boardToolbar, board_, sample);
        };
        floating_ = std::make_unique<FloatingShelf>(input_);
        floating_->setWindowTitle(QStringLiteral("屏幕批注工具栏"));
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
            }
        };
        desktopShelf_ = createShelf(floating_.get(), true);
        pages_ = new QFrame(this);
        pages_->setObjectName(QStringLiteral("pages"));
        pages_->setStyleSheet(ShelfStyle);
        pages_->setAttribute(Qt::WA_NativeWindow);
        auto *row = new QHBoxLayout(pages_);
        row->setContentsMargins(8, 6, 8, 6);
        const auto addPageButton = [this, row](const QString &label, const QString &hint) {
            auto *item = new QToolButton(pages_);
            item->setText(label);
            item->setToolTip(hint);
            item->setFocusPolicy(Qt::NoFocus);
            row->addWidget(item);
            return item;
        };
        auto *append = addPageButton(QStringLiteral("＋"), QStringLiteral("新增板页"));
        previous_ = addPageButton(QStringLiteral("‹"), QStringLiteral("上一页"));
        pageNumber_ = new QLabel(pages_);
        row->addWidget(pageNumber_);
        next_ = addPageButton(QStringLiteral("›"), QStringLiteral("下一页"));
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
    void addBrushPalette(QMenu &menu)
    {
        const std::array<std::pair<QColor, QString>, 8> palette{{
            {QColor(35, 48, 62), QStringLiteral("深灰")}, {QColor(249, 250, 251), QStringLiteral("白色")},
            {QColor(222, 36, 59), QStringLiteral("红色")}, {QColor(19, 106, 195), QStringLiteral("蓝色")},
            {QColor(0, 142, 100), QStringLiteral("绿色")}, {QColor(242, 167, 38), QStringLiteral("黄色")},
            {QColor(147, 82, 201), QStringLiteral("紫色")}, {QColor(233, 104, 48), QStringLiteral("橙色")}
        }};
        auto *paletteAction = new QWidgetAction(&menu);
        auto *panel = new QWidget;
        auto *grid = new QGridLayout(panel);
        grid->setContentsMargins(8, 3, 8, 5);
        grid->setSpacing(5);
        auto *label = new QLabel(QStringLiteral("常用色"), panel);
        label->setObjectName(QStringLiteral("paletteLabel"));
        grid->addWidget(label, 0, 0, 1, 4);
        for (int index = 0; index < static_cast<int>(palette.size()); ++index) {
            const auto &[color, name] = palette[index];
            auto *swatch = new QToolButton(panel);
            swatch->setObjectName(QStringLiteral("paletteSwatch"));
            swatch->setAccessibleName(name);
            swatch->setToolTip(name);
            swatch->setCheckable(true);
            swatch->setIcon(swatchIcon(color));
            swatch->setIconSize(QSize(22, 22));
            swatch->setFixedSize(36, 34);
            grid->addWidget(swatch, 1 + index / 4, index % 4);
            connect(&menu, &QMenu::aboutToShow, swatch, [this, swatch, color] {
                swatch->setChecked(!canvas().hasSelection() && canvas().swatch() == color);
            });
            connect(swatch, &QToolButton::clicked, &menu, [this, popup = &menu, color] {
                popup->hide();
                canvas().setSwatch(color);
            });
        }
        paletteAction->setDefaultWidget(panel);
        menu.addAction(paletteAction);
    }

    Shelf createShelf(FloatingShelf *frame, bool desktop)
    {
        Shelf shelf;
        shelf.frame = frame;
        frame->setObjectName(QStringLiteral("shelf"));
        frame->setStyleSheet(ShelfStyle);
        auto *layout = new QBoxLayout(QBoxLayout::LeftToRight, frame);
        layout->setContentsMargins(9, 7, 9, 7);
        layout->setSpacing(5);
        auto *controls = new QHBoxLayout;
        controls->setSpacing(5);
        auto *details = new QHBoxLayout;
        details->setContentsMargins(5, 0, 0, 0);
        details->setSpacing(8);
        layout->addLayout(controls);
        layout->addLayout(details);
        shelf.layout = layout;
        shelf.controls = controls;
        shelf.details = details;
        auto *grip = new QLabel(QStringLiteral("⠿"), frame);
        grip->setAlignment(Qt::AlignCenter);
        grip->setMinimumWidth(23);
        grip->setAttribute(Qt::WA_TransparentForMouseEvents);
        grip->setStyleSheet(QStringLiteral("QLabel { color: #c6dcdf; font-size: 18px; }"));
        frame->setDragHandle(grip);
        frame->setAccessibleName(QStringLiteral("可拖动的工具栏"));
        controls->addWidget(grip);
        const auto makeButton = [frame](const QString &label) {
            auto *item = new QToolButton(frame);
            item->setText(label);
            item->setSizePolicy(QSizePolicy::Minimum, QSizePolicy::Fixed);
            item->setFocusPolicy(Qt::NoFocus);
            return item;
        };
        const auto control = [controls, &makeButton](const QString &label) {
            auto *item = makeButton(label);
            controls->addWidget(item);
            return item;
        };
        const auto createMenu = [this](QToolButton *button) {
            auto *menu = new ShelfMenu(input_, button);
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
        auto *scene = control(desktop ? QStringLiteral("返回白板") : QStringLiteral("屏幕批注"));
        connect(scene, &QToolButton::clicked, this, [this, desktop] { desktop ? showBoard() : showDesktop(); });
        if (desktop) {
            shelf.screens = new QComboBox(frame);
            shelf.screens->setFocusPolicy(Qt::NoFocus);
            shelf.screens->setMaximumWidth(135);
            details->addWidget(shelf.screens);
            connect(shelf.screens, &QComboBox::currentIndexChanged, this, [this] {
                if (onDesktop_)
                    selectScreen();
            });
        }
        shelf.mode = control(QStringLiteral("手模式 ▾"));
        auto *modes = instantMenu(shelf.mode);
        modes->addAction(QStringLiteral("手模式"), this, [this] { chooseMode(InputMode::Hand); });
        modes->addAction(QStringLiteral("笔模式"), this, [this] { chooseMode(InputMode::Pen); });
        if (desktop) {
            modes->addSeparator();
            shelf.automatic = modes->addAction(QStringLiteral("按设备自动切换（验收）"));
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
            menu->setObjectName(QStringLiteral("toolOptions"));
            menu->setStyleSheet(ToolOptionsStyle);
            button->setCheckable(true);
            auto *variants = new QActionGroup(menu);
            for (const auto tool : tools) {
                auto *action = menu->addAction(toolName(tool), this, [this, tool] { chooseTool(tool); });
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
            shelf.cursor = control(QStringLiteral("↖ 光标"));
            shelf.cursor->setCheckable(true);
            connect(shelf.cursor, &QToolButton::clicked, this, [this] { chooseTool(Tool::Cursor); });
        }
        shelf.draw = control(QStringLiteral("画笔 ▾"));
        auto *draw = toolMenu(shelf.draw, ToolGroup::Draw, {Tool::Pen, Tool::Line, Tool::Rectangle, Tool::Ellipse});
        draw->addSeparator();
        draw->addAction(QStringLiteral("画笔粗细…"), this, [this] { brushDialog(false); });
        shelf.erase = control(QStringLiteral("橡皮 ▾"));
        auto *erase = toolMenu(shelf.erase, ToolGroup::Erase, {Tool::WholeEraser, Tool::PointEraser});
        erase->addSeparator();
        auto *range = erase->addAction(QStringLiteral("擦除范围…"), this, [this] { brushDialog(true); });
        connect(erase, &QMenu::aboutToShow, range, [this, range] {
            range->setText(QStringLiteral("擦除范围（%1 px）…").arg(eraserRadius_));
        });
        shelf.select = control(QStringLiteral("框选 ▾"));
        toolMenu(shelf.select, ToolGroup::Select, {Tool::RectangleSelection, Tool::Lasso});
        draw->addSeparator();
        addBrushPalette(*draw);
        draw->addSeparator();
        shelf.customColor = draw->addAction(QStringLiteral("使用自定义色"), this, [this] { canvas().setSwatch(customColor_); });
        draw->addAction(QStringLiteral("更改自定义色…"), this, [this] { chooseCustomColor(); });
        shelf.undo = control(QStringLiteral("撤销"));
        shelf.redo = control(QStringLiteral("重做"));
        connect(shelf.undo, &QToolButton::clicked, this, [this] { canvas().undo(); });
        connect(shelf.redo, &QToolButton::clicked, this, [this] { canvas().redo(); });
        auto *files = instantMenu(control(QStringLiteral("文件 ▾")));
        if (!desktop) {
            files->addAction(QStringLiteral("打开工程…"), this, [this] { openProject(); });
            files->addAction(QStringLiteral("保存工程"), this, [this] { saveProject(); });
            files->addAction(QStringLiteral("工程另存为…"), this, [this] { saveProject(true); });
            files->addSeparator();
        }
        files->addAction(QStringLiteral("截图保存 PNG…"), this, [this] { QTimer::singleShot(0, this, [this] { screenshot(); }); });
        files->addAction(QStringLiteral("导出单页 PDF…"), this, [this] { QTimer::singleShot(0, this, [this] { exportPdf(); }); });
        files->addSeparator();
        files->addAction(QStringLiteral("清页"), this, [this] { canvas().clearPage(); });
        if (!desktop)
            files->addAction(QStringLiteral("删除当前板页"), this, [this] { board_->deletePage(); });
        auto *settings = instantMenu(control(QStringLiteral("设置 ▾")));
        settings->addAction(QStringLiteral("画笔粗细…"), this, [this] { brushDialog(false); });
        if (!desktop) {
            settings->addAction(QStringLiteral("白板"), this, [this] { board_->setBackground(WhiteBoard); });
            settings->addAction(QStringLiteral("黑板"), this, [this] { board_->setBackground(BlackBoard); });
            settings->addAction(QStringLiteral("复位视图"), this, [this] { board_->resetView(); });
            settings->addSeparator();
        }
        settings->addAction(QStringLiteral("压感试写和侧键绑定…"), this, [this] {
            if (onDesktop_)
                chooseTool(Tool::Cursor);
            showPenSettings(input_, activeWindow(), [this] { applyBrush(); });
            canvas().resetPenState();
        });
        shelf.penTrace = settings->addAction(StartPenTrace, this, [this] { togglePenTrace(); });
        shelf.status = new QLabel(frame);
        shelf.status->setWordWrap(!desktop);
        shelf.status->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
        if (desktop) {
            // Keep the floating toolbar anchored when its status text changes during input routing.
            const auto metrics = shelf.status->fontMetrics();
            const auto width = metrics.horizontalAdvance(
                QStringLiteral("矩形框选 · Ctrl+Alt+Shift+F9 恢复光标"));
            shelf.status->setFixedSize(width + 4, metrics.height() + metrics.lineSpacing() + 2);
        } else {
            shelf.status->setMaximumWidth(250);
        }
        details->addStretch();
        details->addWidget(shelf.status);
        auto *exit = makeButton(QStringLiteral("退出"));
        details->addWidget(exit);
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
        penTraceLines_ = {QStringLiteral("CanvasFabric 笔输入记录 · %1")
                              .arg(QDateTime::currentDateTime().toString(Qt::ISODateWithMs))};
        penTraceClock_.start();
        auto append = [this](const QString &line) {
            if (penTraceLines_.size() < PenTraceLineLimit)
                penTraceLines_.append(QStringLiteral("%1 ms  %2").arg(penTraceClock_.elapsed()).arg(line));
        };
        input_.setDiagnosticHandler(append);
        desktopPenSwitch_.setRawDiagnostic(std::move(append));
        boardShelf_.penTrace->setText(QStringLiteral("结束记录并保存笔输入"));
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
        boardShelf_.penTrace->setText(StartPenTrace);
        desktopShelf_.penTrace->setText(StartPenTrace);
        if (penTraceLines_.size() == PenTraceLineLimit)
            penTraceLines_.append(QStringLiteral("已达到记录上限。"));
        const auto stamp = QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd-HHmmss-zzz"));
        const auto path = QDir(QCoreApplication::applicationDirPath())
            .filePath(QStringLiteral("CanvasFabric-笔输入-%1.txt").arg(stamp));
        QSaveFile file(path);
        const auto traceBytes = QByteArray("\xef\xbb\xbf") + penTraceLines_.join(QLatin1Char('\n')).toUtf8() + '\n';
        if (!file.open(QIODevice::WriteOnly) || file.write(traceBytes) != traceBytes.size() || !file.commit())
            QMessageBox::warning(activeWindow(), QStringLiteral("笔输入记录保存失败"), file.errorString());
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
        shelf.mode->setText((onDesktop_ ? desktopMode_ : boardMode_) == InputMode::Hand
                                ? QStringLiteral("手模式 ▾") : QStringLiteral("笔模式 ▾"));
        if (onDesktop_) {
            shelf.cursor->setChecked(desktopTool_ == Tool::Cursor);
            shelf.automatic->setEnabled(desktopMode_ == InputMode::Pen);
            shelf.automatic->setChecked(autoDesktopInput_ && desktopMode_ == InputMode::Pen);
        }
        const auto selected = canvas().selectedTool();
        const auto updateToolButton = [this, selected](QToolButton *button, ToolGroup group) {
            const bool active = toolGroup(selected) == group;
            button->setChecked(active);
            button->setText(toolName(active ? selected : rememberedTool(group)) + QStringLiteral(" ▾"));
        };
        updateToolButton(shelf.draw, ToolGroup::Draw);
        updateToolButton(shelf.erase, ToolGroup::Erase);
        updateToolButton(shelf.select, ToolGroup::Select);
        if (shelf.customColor->data().value<QColor>() != customColor_) {
            shelf.customColor->setData(customColor_);
            shelf.customColor->setIcon(swatchIcon(customColor_));
        }
        QString status = QStringLiteral("%1 · %2").arg(toolName(canvas().visibleTool()), canvas().pressureStatus());
        if (!onDesktop_) {
            status += QStringLiteral(" · 视图 %1%").arg(qRound(board_->zoomPercent()));
            const auto count = board_->document().pages.size();
            pageNumber_->setText(QStringLiteral("%1 / %2").arg(board_->pageIndex() + 1).arg(count));
            previous_->setEnabled(board_->pageIndex() > 0);
            next_->setEnabled(board_->pageIndex() + 1 < count);
            setWindowModified(board_->modified());
        } else if (desktopTool_ == Tool::Cursor) {
            status = QStringLiteral("光标 · 可操作原窗口");
        } else {
            status = QStringLiteral("%1 · %2").arg(toolName(canvas().visibleTool()),
                escapeRegistered_ ? QStringLiteral("Ctrl+Alt+Shift+F9 恢复光标")
                                  : QStringLiteral("点「光标」恢复透传"));
        }
        if (onDesktop_ && desktopMode_ == InputMode::Pen && autoDesktopInput_) {
            status += desktopPenSwitch_.active() ? QStringLiteral("\n自动切换（验收）")
                                                 : QStringLiteral("\n自动切换未启动");
        }
        shelf.status->setText(status);
        if (onDesktop_)
            positionDesktopShelf();
        else
            positionBoardControls();
    }

    void positionBoardControls()
    {
        auto *shelf = boardShelf_.frame;
        sizeShelf(boardShelf_, width());
        pages_->adjustSize();
        const QRect area(mapToGlobal(QPoint()), size());
        const QPoint defaultPoint(area.center().x() - shelf->width() / 2, area.bottom() - shelf->height() - 15);
        const auto topLeft = clampShelf(boardShelfPosition_.value_or(defaultPoint), shelf->size(), area);
        shelf->move(topLeft);
        QPoint pagePosition(qMax(0, width() - pages_->width() - 20), qMax(0, height() - pages_->height() - 18));
        if (QRect(mapToGlobal(pagePosition), pages_->size()).intersects(QRect(topLeft, shelf->size()))) {
            const int toolbarTop = mapFromGlobal(topLeft).y();
            pagePosition.setY(qMax(0, toolbarTop - pages_->height() - 10));
        }
        pages_->move(pagePosition);
        pages_->raise();
    }

    void positionDesktopShelf()
    {
        auto *screen = selectedScreen();
        if (!screen || !floating_->isVisible())
            return;
        const auto area = screen->availableGeometry();
        sizeShelf(desktopShelf_, area.width());
        const QPoint defaultPoint(area.center().x() - floating_->width() / 2, area.bottom() - floating_->height() - 15);
        floating_->move(clampShelf(desktopShelfPositions_.value(screen->name(), defaultPoint), floating_->size(), area));
        floating_->raise();
    }

    static void sizeShelf(const Shelf &shelf, int availableWidth)
    {
        const auto detailsMargins = shelf.details->contentsMargins();
        const int contentsWidth = shelf.controls->sizeHint().width() + shelf.details->sizeHint().width()
            - detailsMargins.left() + 28;
        const bool wrap = contentsWidth > availableWidth - 24;
        shelf.layout->setDirection(wrap ? QBoxLayout::TopToBottom : QBoxLayout::LeftToRight);
        shelf.details->setContentsMargins(wrap ? 25 : 5, 0, 0, 0);
        shelf.frame->adjustSize();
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
        case ToolGroup::Cursor: return Tool::Cursor;
        }
        return Tool::Cursor;
    }

    void chooseTool(Tool tool)
    {
        switch (toolGroup(tool)) {
        case ToolGroup::Draw: drawingTool_ = tool; break;
        case ToolGroup::Erase: eraserTool_ = tool; break;
        case ToolGroup::Select: selectionTool_ = tool; break;
        case ToolGroup::Cursor: break;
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
        };
        apply(*board_);
        for (const auto &entry : desktopCanvases_)
            apply(*entry.second);
    }

    void brushDialog(bool eraser)
    {
        auto &value = eraser ? eraserRadius_ : brushWidth_;
        bool accepted = false;
        const auto entered = QInputDialog::getInt(activeWindow(),
            eraser ? QStringLiteral("擦除范围") : QStringLiteral("画笔粗细"),
            eraser ? QStringLiteral("半径（px）") : QStringLiteral("最大线宽（px）"),
            value, eraser ? 2 : 1, eraser ? 80 : 60, 1, &accepted);
        if (accepted) {
            value = entered;
            if (!eraser)
                QSettings().setValue(QStringLiteral("brush/maximumWidth"), brushWidth_);
            applyBrush();
        }
    }

    void chooseCustomColor()
    {
        const auto picked = QColorDialog::getColor(customColor_, activeWindow(), QStringLiteral("自定义画笔颜色"),
                                                   QColorDialog::DontUseNativeDialog);
        if (!picked.isValid())
            return;
        customColor_ = picked;
        QSettings().setValue(QStringLiteral("brush/customColor"), customColor_.name());
        canvas().setSwatch(customColor_);
        updateControls();
    }

    bool discardOrSave()
    {
        if (!board_->modified())
            return true;
        const auto result = QMessageBox::question(activeWindow(), QStringLiteral("保存工程"), QStringLiteral("当前板书有未保存的改动。"),
            QMessageBox::Save | QMessageBox::Discard | QMessageBox::Cancel, QMessageBox::Save);
        return result == QMessageBox::Discard || (result == QMessageBox::Save && saveProject());
    }

    bool saveProject(bool rename = false)
    {
        auto path = projectPath_;
        if (rename || path.isEmpty())
            path = savePath(QStringLiteral("保存工程"), QStringLiteral("canvasfabric"), QStringLiteral("CanvasFabric 工程 (*.canvasfabric)"), path);
        if (path.isEmpty())
            return false;
        QString error;
        if (!saveBoard(path, board_->document(), error)) {
            QMessageBox::warning(activeWindow(), QStringLiteral("保存失败"), error);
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
        const auto path = QFileDialog::getOpenFileName(this, QStringLiteral("打开工程"), {},
                                                       QStringLiteral("CanvasFabric 工程 (*.canvasfabric)"));
        if (path.isEmpty())
            return;
        QString error;
        auto document = openBoard(path, error);
        if (!document) {
            QMessageBox::warning(this, QStringLiteral("打开失败"), error);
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
        path = QFileDialog::getSaveFileName(activeWindow(), title, path, filter);
        if (!path.isEmpty() && !path.endsWith(suffix, Qt::CaseInsensitive))
            path += suffix;
        return path;
    }

    QScreen *selectedScreen() const
    {
        const auto name = desktopShelf_.screens->currentData().toString();
        for (auto *screen : QGuiApplication::screens()) {
            if (screen->name() == name)
                return screen;
        }
        return QGuiApplication::primaryScreen();
    }

    void refreshScreens()
    {
        auto *choices = desktopShelf_.screens;
        const QSignalBlocker blocker(choices);
        const auto previous = choices->currentData().toString();
        choices->clear();
        for (auto *screen : QGuiApplication::screens()) {
            choices->addItem(screen->name(), screen->name());
            connect(screen, &QScreen::geometryChanged, this, &CanvasFabricWindow::updateDesktopGeometry,
                    Qt::UniqueConnection);
            connect(screen, &QScreen::availableGeometryChanged, this, &CanvasFabricWindow::updateDesktopGeometry,
                    Qt::UniqueConnection);
        }
        const int previousIndex = choices->findData(previous);
        if (previousIndex >= 0)
            choices->setCurrentIndex(previousIndex);
        if (onDesktop_)
            selectScreen();
    }

    void showDesktop()
    {
        auto *screen = windowHandle() ? windowHandle()->screen() : QGuiApplication::primaryScreen();
        if (screen) {
            const QSignalBlocker blocker(desktopShelf_.screens);
            desktopShelf_.screens->setCurrentIndex(desktopShelf_.screens->findData(screen->name()));
        }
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
            const auto scene = desktopMode_ == InputMode::Pen ? DesktopPenSwitch::Scene::DesktopAutomatic
                                                             : DesktopPenSwitch::Scene::DesktopManual;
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
        floating_->setWindowOpacity(ToolbarOpacity);
        positionDesktopShelf();
        return image;
    }

    void screenshot()
    {
        ExportTile tile{canvas().page(), {}, Qt::white, onDesktop_};
        if (onDesktop_) {
            tile.screen = captureScreen();
            if (tile.screen.isNull()) {
                QMessageBox::warning(activeWindow(), QStringLiteral("截图失败"), QStringLiteral("无法获取当前屏幕。"));
                return;
            }
        }
        const auto path = savePath(QStringLiteral("保存截图"), QStringLiteral("png"), QStringLiteral("PNG (*.png)"));
        QString error;
        if (!path.isEmpty() && !savePng(path, tile, error))
            QMessageBox::warning(activeWindow(), QStringLiteral("截图保存失败"), error);
    }

    void exportPdf()
    {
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
    int eraserRadius_ = 14;
    QString projectPath_;
    std::optional<QPoint> boardShelfPosition_;
    QHash<QString, QPoint> desktopShelfPositions_;
};

} // namespace
} // namespace canvasfabric

int main(int argc, char *argv[])
{
    QApplication app(argc, argv);
    app.setOrganizationName(QStringLiteral("CanvasFabric"));
    app.setApplicationName(QStringLiteral("CanvasFabric"));
    canvasfabric::PenInput input;
    canvasfabric::CanvasFabricWindow window(input);
    window.initialize();
    return app.exec();
}
