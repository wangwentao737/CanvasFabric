#include "board_canvas.h"
#include "board_export.h"
#include "desktop_pen_switch.h"
#include "pen_settings.h"

#include <QApplication>
#include <QCloseEvent>
#include <QColorDialog>
#include <QComboBox>
#include <QDateTime>
#include <QDir>
#include <QElapsedTimer>
#include <QFileDialog>
#include <QFrame>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QLabel>
#include <QMenu>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPushButton>
#include <QSaveFile>
#include <QScreen>
#include <QSettings>
#include <QShortcut>
#include <QSignalBlocker>
#include <QStyleOptionToolButton>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>
#include <QWindow>

#include <windows.h>
#include <dwmapi.h>

#include <array>
#include <map>
#include <memory>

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

class ShelfToolButton final : public QToolButton {
public:
    using QToolButton::QToolButton;

    bool opensMenuAt(QPointF point) const
    {
        if (!menu())
            return false;
        if (popupMode() == QToolButton::InstantPopup)
            return true;
        QStyleOptionToolButton option;
        initStyleOption(&option);
        return popupMode() == QToolButton::MenuButtonPopup
            && style()->subControlRect(QStyle::CC_ToolButton, &option, QStyle::SC_ToolButtonMenu, this)
                   .contains(point.toPoint());
    }
};

class ShelfMenu final : public QMenu {
public:
    ShelfMenu(PenInput &input, QWidget *owner) : QMenu(owner), input_(input)
    {
        connect(this, &QMenu::aboutToShow, this, [this] {
            input_.attach(*this, [this](const PenSample &sample) { penSample(sample); }, {}, true);
        });
        connect(this, &QMenu::aboutToHide, this, [this] {
            pressed_.clear();
            pressedPointer_ = 0;
            input_.detach(*this);
        });
    }

    ~ShelfMenu() override { input_.detach(*this); }

private:
    void penSample(const PenSample &sample)
    {
        if (sample.phase == PenPhase::Cancel) {
            if (pressedPointer_ == sample.pointer) {
                pressed_.clear();
                pressedPointer_ = 0;
            }
            return;
        }
        auto *action = actionAt(sample.local.toPoint());
        if (action && (!action->isEnabled() || action->isSeparator()))
            action = nullptr;
        setActiveAction(action);
        if (sample.phase == PenPhase::Down && !pressedPointer_ && action) {
            pressed_ = action;
            pressedPointer_ = sample.pointer;
        } else if (sample.phase == PenPhase::Up && pressedPointer_ == sample.pointer) {
            const auto pressed = std::exchange(pressed_, {});
            pressedPointer_ = 0;
            if (pressed && pressed == action) {
                QTimer::singleShot(0, this, [this, pressed] {
                    if (!isVisible() || !pressed || !pressed->isEnabled())
                        return;
                    hide();
                    if (pressed)
                        pressed->trigger();
                });
            }
        }
    }

    PenInput &input_;
    QPointer<QAction> pressed_;
    quint32 pressedPointer_ = 0;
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
        input_.attach(*this, [this](const PenSample &sample) { penSample(sample, sample.local); }, {}, true);
    }

    ~FloatingShelf() override { input_.detach(*this); }

    bool penSample(const PenSample &sample, QPointF point, std::optional<QPointF> physical = {})
    {
        if (sample.phase == PenPhase::Cancel) {
            if (pressedPointer_ == sample.pointer)
                releasePenControl();
            return false;
        }
        if (!isVisible() || QApplication::activePopupWidget() || QApplication::activeModalWidget())
            return false;

        auto *control = penControlAt(point);
        if (!control && physical) {
            point = *physical;
            control = penControlAt(point);
        }
        if (pressedPointer_ == sample.pointer) {
            if (auto *button = qobject_cast<QAbstractButton *>(pressedControl_.data()))
                button->setDown(button == control && sample.phase != PenPhase::Up);
            if (sample.phase == PenPhase::Up) {
                const auto pressed = pressedControl_;
                const bool openMenu = opensMenu_;
                releasePenControl();
                if (pressed && pressed == control) {
                    QTimer::singleShot(0, this, [pressed, openMenu] {
                        if (!pressed || !pressed->isVisible() || !pressed->isEnabled())
                            return;
                        if (openMenu)
                            qobject_cast<QToolButton *>(pressed.data())->showMenu();
                        else if (auto *button = qobject_cast<QAbstractButton *>(pressed.data()))
                            button->click();
                        else if (auto *combo = qobject_cast<QComboBox *>(pressed.data()))
                            combo->showPopup();
                    });
                }
            }
            return true;
        }
        if (control && !pressedPointer_ && sample.phase == PenPhase::Down) {
            pressedControl_ = control;
            pressedPointer_ = sample.pointer;
            if (auto *tool = dynamic_cast<ShelfToolButton *>(control))
                opensMenu_ = tool->opensMenuAt(tool->mapFrom(this, point));
            if (auto *button = qobject_cast<QAbstractButton *>(control))
                button->setDown(true);
        }
        return control != nullptr;
    }

    std::function<void()> restoreCursor;
    std::function<void()> closeShelf;
    std::function<void(QPoint)> moveShelf;
    std::function<void(HRAWINPUT)> rawInput;
    std::function<void(HANDLE)> removedInputDevice;

protected:
    void hideEvent(QHideEvent *event) override
    {
        releasePenControl();
        QFrame::hideEvent(event);
    }

    bool nativeEvent(const QByteArray &type, void *message, qintptr *result) override
    {
        if (type == "windows_generic_MSG") {
            const auto &msg = *static_cast<MSG *>(message);
            if (msg.message == WM_INPUT && rawInput)
                rawInput(reinterpret_cast<HRAWINPUT>(msg.lParam));
            else if (msg.message == WM_INPUT_DEVICE_CHANGE && msg.wParam == GIDC_REMOVAL && removedInputDevice)
                removedInputDevice(reinterpret_cast<HANDLE>(msg.lParam));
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
        if (event->button() == Qt::LeftButton && moveShelf) {
            dragOffset_ = event->globalPosition().toPoint() - pos();
            setCursor(Qt::ClosedHandCursor);
            event->accept();
        } else {
            QFrame::mousePressEvent(event);
        }
    }

    void mouseMoveEvent(QMouseEvent *event) override
    {
        if (dragOffset_ && event->buttons().testFlag(Qt::LeftButton)) {
            moveShelf(event->globalPosition().toPoint() - *dragOffset_);
            event->accept();
        } else {
            QFrame::mouseMoveEvent(event);
        }
    }

    void mouseReleaseEvent(QMouseEvent *event) override
    {
        if (dragOffset_ && event->button() == Qt::LeftButton) {
            dragOffset_.reset();
            unsetCursor();
            event->accept();
        } else {
            QFrame::mouseReleaseEvent(event);
        }
    }

private:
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
        opensMenu_ = false;
    }

    PenInput &input_;
    QPointer<QWidget> pressedControl_;
    quint32 pressedPointer_ = 0;
    bool opensMenu_ = false;
    std::optional<QPoint> dragOffset_;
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
    QToolButton *customColor = nullptr;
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
            if (onDesktop_ && desktop_ && desktopMode_ == InputMode::Pen && autoDesktopInput_)
                chooseTool(pen ? desktopLastPenTool_ : Tool::Cursor);
            else if (!pen)
                canvas().clearPenCursor();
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
        board_->sharedPenPosition = [this](const PenSample &sample) {
            return desktopPenSwitch_.penPosition(sample);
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
        floating_ = std::make_unique<FloatingShelf>(input_);
        floating_->setWindowTitle(QStringLiteral("屏幕批注工具栏"));
        floating_->restoreCursor = [this] {
            if (desktopMode_ == InputMode::Pen)
                autoDesktopInput_ = false;
            chooseTool(Tool::Cursor);
        };
        floating_->closeShelf = [this] { showBoard(); };
        floating_->rawInput = [this](HRAWINPUT value) { desktopPenSwitch_.receiveRawInput(value); };
        floating_->removedInputDevice = [this](HANDLE value) { desktopPenSwitch_.forgetDevice(value); };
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
    Shelf createShelf(QFrame *frame, bool desktop)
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
        frame->setAccessibleName(QStringLiteral("可拖动的工具栏"));
        controls->addWidget(grip);
        const auto control = [frame, controls](const QString &label) {
            auto *item = new ShelfToolButton(frame);
            item->setText(label);
            item->setSizePolicy(QSizePolicy::Minimum, QSizePolicy::Fixed);
            item->setFocusPolicy(Qt::NoFocus);
            controls->addWidget(item);
            return item;
        };
        const auto menuFor = [this](QToolButton *button, QToolButton::ToolButtonPopupMode popup) {
            auto *menu = new ShelfMenu(input_, button);
            connect(menu, &QMenu::aboutToShow, this, [this] { canvas().clearPenCursor(); });
            button->setMenu(menu);
            button->setPopupMode(popup);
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
        auto *modes = menuFor(shelf.mode, QToolButton::InstantPopup);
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
        const auto toolMenu = [&](QToolButton *button, std::initializer_list<Tool> tools,
                                  QToolButton::ToolButtonPopupMode popup = QToolButton::InstantPopup) {
            auto *menu = menuFor(button, popup);
            for (const auto tool : tools)
                menu->addAction(toolName(tool), this, [this, tool] { chooseTool(tool); });
            return menu;
        };
        if (desktop) {
            shelf.cursor = control(QStringLiteral("↖ 光标"));
            shelf.cursor->setCheckable(true);
            connect(shelf.cursor, &QToolButton::clicked, this, [this] { chooseTool(Tool::Cursor); });
        }
        shelf.draw = control(desktop ? QStringLiteral("✎ 画笔") : QStringLiteral("画笔 ▾"));
        auto *draw = toolMenu(shelf.draw, {Tool::Pen, Tool::Line, Tool::Rectangle, Tool::Ellipse},
                              desktop ? QToolButton::MenuButtonPopup : QToolButton::InstantPopup);
        if (desktop) {
            shelf.draw->setCheckable(true);
            shelf.draw->setToolTip(QStringLiteral("点击画笔开始批注。右侧小箭头打开画笔与图形设置。"));
            connect(shelf.draw, &QToolButton::clicked, this, [this] { chooseTool(Tool::Pen); });
        }
        draw->addSeparator();
        draw->addAction(QStringLiteral("画笔粗细…"), this, [this] { brushDialog(false); });
        shelf.erase = control(QStringLiteral("橡皮 ▾"));
        auto *erase = toolMenu(shelf.erase, {Tool::WholeEraser, Tool::PointEraser});
        erase->addSeparator();
        erase->addAction(QStringLiteral("擦除范围…"), this, [this] { brushDialog(true); });
        shelf.select = control(QStringLiteral("框选 ▾"));
        toolMenu(shelf.select, {Tool::RectangleSelection, Tool::Lasso});
        const std::array<QColor, 8> palette{QColor(35, 48, 62), QColor(249, 250, 251), QColor(222, 36, 59),
            QColor(19, 106, 195), QColor(0, 142, 100), QColor(242, 167, 38), QColor(147, 82, 201), QColor(233, 104, 48)};
        for (const auto &color : palette) {
            auto *dot = new QPushButton(frame);
            dot->setToolTip(color.name());
            dot->setAccessibleName(QStringLiteral("颜色 %1").arg(color.name()));
            dot->setFocusPolicy(Qt::NoFocus);
            dot->setFixedSize(20, 20);
            dot->setStyleSheet(QStringLiteral("QPushButton { background: %1; border: 1px solid #a7bab9; border-radius: 10px; padding: 0; }"
                                              "QPushButton:hover { border: 2px solid #fcffff; }").arg(color.name()));
            details->addWidget(dot);
            connect(dot, &QPushButton::clicked, this, [this, color] { canvas().setSwatch(color); });
        }
        shelf.customColor = new ShelfToolButton(frame);
        shelf.customColor->setText(QStringLiteral("自定义色"));
        shelf.customColor->setFocusPolicy(Qt::NoFocus);
        shelf.customColor->setToolTip(QStringLiteral("点击使用已保存的颜色，右侧箭头更改自定义色"));
        details->addWidget(shelf.customColor);
        auto *customColors = menuFor(shelf.customColor, QToolButton::MenuButtonPopup);
        customColors->addAction(QStringLiteral("更改自定义色…"), this, [this] { chooseCustomColor(); });
        connect(shelf.customColor, &QToolButton::clicked, this, [this] { canvas().setSwatch(customColor_); });
        shelf.undo = control(QStringLiteral("撤销"));
        shelf.redo = control(QStringLiteral("重做"));
        connect(shelf.undo, &QToolButton::clicked, this, [this] { canvas().undo(); });
        connect(shelf.redo, &QToolButton::clicked, this, [this] { canvas().redo(); });
        auto *files = menuFor(control(QStringLiteral("文件 ▾")), QToolButton::InstantPopup);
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
        if (!desktop) {
            files->addAction(QStringLiteral("删除当前板页"), this, [this] { board_->deletePage(); });
            files->addAction(QStringLiteral("退出"), this, [this] { close(); });
        }
        auto *settings = menuFor(control(QStringLiteral("设置 ▾")), QToolButton::InstantPopup);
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
        if (desktop) {
            auto *exit = control(QStringLiteral("退出"));
            connect(exit, &QToolButton::clicked, this, [this] { close(); });
        }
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
        return shelf;
    }

    BoardCanvas &canvas() const { return onDesktop_ && desktop_ ? *desktop_ : *board_; }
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
        input_.setDiagnosticHandler([this](const QString &line) {
            if (penTraceLines_.size() < PenTraceLineLimit)
                penTraceLines_.append(QStringLiteral("%1 ms  %2").arg(penTraceClock_.elapsed()).arg(line));
        });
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
        surface.penToolbar = [&surface, &shelf](const PenSample &sample, QPointF mapped) {
            return shelf.penSample(sample, shelf.mapFromGlobal(surface.mapToGlobal(mapped)),
                shelf.mapFromGlobal(surface.mapToGlobal(sample.local)));
        };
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
            shelf.draw->setChecked(desktopTool_ == Tool::Pen);
            shelf.automatic->setEnabled(desktopMode_ == InputMode::Pen);
            shelf.automatic->setChecked(autoDesktopInput_ && desktopMode_ == InputMode::Pen);
        } else {
            shelf.draw->setText(toolName(drawingTool_) + QStringLiteral(" ▾"));
        }
        shelf.erase->setText(toolName(eraserTool_) + QStringLiteral(" ▾"));
        shelf.select->setText(toolName(selectionTool_) + QStringLiteral(" ▾"));
        const auto colorStyle = QStringLiteral("QToolButton { border-left: 4px solid %1; }").arg(customColor_.name());
        if (shelf.customColor->styleSheet() != colorStyle)
            shelf.customColor->setStyleSheet(colorStyle);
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

    void chooseTool(Tool tool)
    {
        if (tool == Tool::Pen || tool == Tool::Line || tool == Tool::Rectangle || tool == Tool::Ellipse)
            drawingTool_ = tool;
        else if (tool == Tool::WholeEraser || tool == Tool::PointEraser)
            eraserTool_ = tool;
        else if (tool == Tool::RectangleSelection || tool == Tool::Lasso)
            selectionTool_ = tool;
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
        for (auto *screen : QGuiApplication::screens())
            choices->addItem(screen->name(), screen->name());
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
            surface->sharedPenPosition = [this](const PenSample &sample) {
                return desktopPenSwitch_.penPosition(sample);
            };
            routePenToShelf(*surface, *floating_);
        }
        desktop_ = surface.get();
        desktop_->winId();
        desktop_->windowHandle()->setScreen(screen);
        desktop_->setGeometry(screen->geometry());
        desktop_->resizeDesktopPage(screen->size());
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
        if (auto *screen = selectedScreen())
            desktop_->setGeometry(screen->geometry());
        if (desktopMode_ == InputMode::Hand || autoDesktopInput_) {
            const auto scene = desktopMode_ == InputMode::Pen ? DesktopPenSwitch::Scene::DesktopAutomatic
                                                             : DesktopPenSwitch::Scene::DesktopManual;
            if (desktopPenSwitch_.start(reinterpret_cast<HWND>(floating_->winId()), scene))
                desktopPenSwitch_.setOverlay(reinterpret_cast<HWND>(desktop_->winId()), capture);
        } else {
            desktopPenSwitch_.stop();
        }
        positionDesktopShelf();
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
