#include "desktop_pointer_probe.h"
#include "ink_geometry.h"
#include "pen_input.h"

#include <QApplication>
#include <QButtonGroup>
#include <QCloseEvent>
#include <QComboBox>
#include <QDateTime>
#include <QDir>
#include <QElapsedTimer>
#include <QFileDialog>
#include <QGuiApplication>
#include <QHideEvent>
#include <QHBoxLayout>
#include <QLabel>
#include <QLockFile>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPainter>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSaveFile>
#include <QScreen>
#include <QSignalBlocker>
#include <QTimer>
#include <QVBoxLayout>
#include <QWheelEvent>
#include <QWindow>

#include <windows.h>

#include <algorithm>
#include <functional>
#include <limits>

namespace canvasfabric {
namespace {

QString deviceLabel(quintptr device)
{
    return QStringLiteral("0x%1").arg(device, 0, 16);
}

QRect nativeRect(QWidget &widget)
{
    RECT rect{};
    if (!GetWindowRect(reinterpret_cast<HWND>(widget.winId()), &rect))
        return {};
    return QRect(rect.left, rect.top, rect.right - rect.left, rect.bottom - rect.top);
}

class ProbeSurface final : public QWidget {
public:
    using Reporter = std::function<void(const QString &)>;

    ProbeSurface(PenInput &pen, Reporter reporter)
        : QWidget(nullptr, Qt::Tool | Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint
                            | Qt::WindowDoesNotAcceptFocus | Qt::WindowTransparentForInput),
          pen_(pen),
          report_(std::move(reporter))
    {
        setAttribute(Qt::WA_TranslucentBackground);
        setAttribute(Qt::WA_ShowWithoutActivating);
    }

    ~ProbeSurface() override
    {
        pen_.detach(*this);
    }

    void showOn(QScreen &screen, bool capture)
    {
        pen_.detach(*this);
        setWindowFlag(Qt::WindowTransparentForInput, !capture);
        capture_ = capture;
        winId();
        windowHandle()->setScreen(&screen);
        setGeometry(screen.geometry());
        if (capture_) {
            pen_.attach(*this, [this](const PenSample &sample) { onPen(sample); },
                        [this](const QString &message) { report_(message); });
        }
        show();
        raise();
        update();
    }

    void clearInk()
    {
        strokes_.clear();
        active_.clear();
        activePointer_ = 0;
        update();
    }

    void stopReceiving()
    {
        hide();
        pen_.detach(*this);
        capture_ = false;
    }

protected:
    void closeEvent(QCloseEvent *event) override
    {
        stopReceiving();
        event->accept();
        QCoreApplication::quit();
    }

    void paintEvent(QPaintEvent *) override
    {
        QPainter painter(this);
        if (capture_) {
            // A layered window with zero-alpha pixels cannot receive hits in those pixels.
            painter.fillRect(rect(), QColor(0, 0, 0, 1));
        }
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setPen(Qt::NoPen);
        painter.setBrush(QColor(224, 44, 63));
        for (const auto &stroke : strokes_)
            painter.drawPath(stroke);
        if (!active_.isEmpty())
            painter.drawPath(inkOutline(active_, brush_));
    }

    void mousePressEvent(QMouseEvent *event) override
    {
        reportMouse(QStringLiteral("按下"), *event);
    }

    void mouseReleaseEvent(QMouseEvent *event) override
    {
        reportMouse(QStringLiteral("松开"), *event);
    }

    void mouseDoubleClickEvent(QMouseEvent *event) override
    {
        reportMouse(QStringLiteral("双击"), *event);
    }

    void mouseMoveEvent(QMouseEvent *event) override
    {
        if (event->buttons() != Qt::NoButton && !mouseDragLogged_) {
            mouseDragLogged_ = true;
            reportMouse(QStringLiteral("拖动"), *event);
        }
        event->accept();
    }

    void wheelEvent(QWheelEvent *event) override
    {
        const auto delta = event->angleDelta();
        report_(QStringLiteral("叠层收到滚动 x=%1 y=%2").arg(delta.x()).arg(delta.y()));
        event->accept();
    }

private:
    void reportMouse(const QString &action, QMouseEvent &event)
    {
        mouseDragLogged_ = action == QStringLiteral("拖动");
        report_(QStringLiteral("叠层收到鼠标%1（键 %2，坐标 %3,%4）")
                    .arg(action).arg(static_cast<int>(event.button()))
                    .arg(qRound(event.position().x())).arg(qRound(event.position().y())));
        event.accept();
    }

    void onPen(const PenSample &sample)
    {
        const quint32 previousSignals = signalsByDevice_.value(sample.device);
        if (previousSignals != sample.signalsHeld || sample.nativeButtonChange != 0) {
            signalsByDevice_.insert(sample.device, sample.signalsHeld);
            const auto pressed = sample.signalsHeld & ~previousSignals;
            const auto released = previousSignals & ~sample.signalsHeld;
            report_(QStringLiteral("笔 %1 按下 %2｜松开 %3｜标志 0x%4｜变化 %5")
                        .arg(deviceLabel(sample.device), penSignalList(pressed), penSignalList(released))
                        .arg(sample.nativePenFlags, 0, 16).arg(sample.nativeButtonChange));
        }
        if (sample.phase == PenPhase::Down && activePointer_ == 0) {
            activePointer_ = sample.pointer;
            active_.clear();
            minPressure_ = std::numeric_limits<qreal>::infinity();
            maxPressure_ = -std::numeric_limits<qreal>::infinity();
            report_(QStringLiteral("叠层收到落笔（设备 %1，指针 %2，屏幕像素 %3,%4）")
                        .arg(deviceLabel(sample.device)).arg(sample.pointer)
                        .arg(qRound(sample.screenPixels.x())).arg(qRound(sample.screenPixels.y())));
        }
        if (sample.pointer != activePointer_)
            return;
        switch (sample.phase) {
        case PenPhase::Down:
        case PenPhase::Move:
            active_.append({sample.local, sample.pressure});
            if (sample.pressure) {
                minPressure_ = std::min(minPressure_, *sample.pressure);
                maxPressure_ = std::max(maxPressure_, *sample.pressure);
            }
            update();
            break;
        case PenPhase::Up: {
            const QString pressure = minPressure_ <= maxPressure_
                ? QStringLiteral("%1～%2").arg(minPressure_, 0, 'f', 3).arg(maxPressure_, 0, 'f', 3)
                : QStringLiteral("固定线宽");
            report_(QStringLiteral("叠层收到抬笔（%1 个采样，压感 %2）").arg(active_.size()).arg(pressure));
            if (!active_.isEmpty())
                strokes_.append(inkOutline(active_, brush_));
            active_.clear();
            activePointer_ = 0;
            update();
            break;
        }
        case PenPhase::Cancel:
            report_(QStringLiteral("落笔中断，已清除临时状态"));
            active_.clear();
            activePointer_ = 0;
            update();
            break;
        case PenPhase::Hover:
            break;
        }
    }

    PenInput &pen_;
    Reporter report_;
    Brush brush_;
    bool capture_ = false;
    bool mouseDragLogged_ = false;
    quint32 activePointer_ = 0;
    qreal minPressure_ = 0;
    qreal maxPressure_ = 0;
    QHash<quintptr, quint32> signalsByDevice_;
    QList<InkPoint> active_;
    QList<QPainterPath> strokes_;
};

class ProbePanel final : public QWidget {
public:
    ProbePanel()
        : QWidget(nullptr, Qt::Tool | Qt::WindowStaysOnTopHint | Qt::WindowDoesNotAcceptFocus),
          surface_(pen_, [this](const QString &message) { log(message); }),
          deviceProbe_([this](const QString &message) { log(message); })
    {
        setAttribute(Qt::WA_ShowWithoutActivating);
        setAttribute(Qt::WA_QuitOnClose);
        setWindowTitle(QStringLiteral("CanvasFabric · 输入诊断"));
        resize(570, 300);
        auto *layout = new QVBoxLayout(this);
        auto *modeRow = new QHBoxLayout;
        screen_ = new QComboBox;
        capture_ = new QPushButton(QStringLiteral("接收输入"));
        transparent_ = new QPushButton(QStringLiteral("整层透传"));
        deviceObservation_ = new QPushButton(QStringLiteral("记录设备切换"));
        deviceObservation_->setCheckable(true);
        auto *modeGroup = new QButtonGroup(this);
        for (auto *button : {capture_, transparent_}) {
            button->setCheckable(true);
            modeGroup->addButton(button);
        }
        transparent_->setChecked(true);
        modeRow->addWidget(screen_, 1);
        modeRow->addWidget(capture_);
        modeRow->addWidget(transparent_);
        layout->addLayout(modeRow);
        auto *description = new QLabel(QStringLiteral("在面板外分别试笔、鼠标拖拽和触控板滚动，对照下方日志与原窗口。"));
        description->setWordWrap(true);
        layout->addWidget(description);
        captureStatus_ = new QLabel;
        captureStatus_->setWordWrap(true);
        layout->addWidget(captureStatus_);
        log_ = new QPlainTextEdit;
        log_->setReadOnly(true);
        log_->setMaximumBlockCount(5000);
        layout->addWidget(log_);
        auto *actions = new QHBoxLayout;
        auto *clear = new QPushButton(QStringLiteral("清除墨迹"));
        auto *save = new QPushButton(QStringLiteral("保存日志…"));
        auto *exit = new QPushButton(QStringLiteral("退出"));
        actions->addStretch();
        actions->addWidget(deviceObservation_);
        actions->addWidget(clear);
        actions->addWidget(save);
        actions->addWidget(exit);
        layout->addLayout(actions);

        connect(capture_, &QPushButton::clicked, this, [this] { applyMode(); });
        connect(transparent_, &QPushButton::clicked, this, [this] { applyMode(); });
        connect(deviceObservation_, &QPushButton::toggled, this, [this](bool enabled) {
            if (enabled)
                startDeviceObservation();
            else
                stopDeviceObservation();
        });
        connect(screen_, &QComboBox::currentIndexChanged, this, [this] {
            surface_.clearInk();
            applyMode();
        });
        connect(clear, &QPushButton::clicked, this, [this] { surface_.clearInk(); });
        connect(save, &QPushButton::clicked, this, [this] { saveLog(); });
        connect(exit, &QPushButton::clicked, this, &QWidget::close);
        connect(qApp, &QCoreApplication::aboutToQuit, this, [this] { releaseOverlay(); });
        connect(qApp, &QGuiApplication::screenAdded, this, [this] { refreshScreens(); });
        connect(qApp, &QGuiApplication::screenRemoved, this, [this] { refreshScreens(); });
        countdown_.setInterval(1000);
        deviceTimeout_.setSingleShot(true);
        connect(&deviceTimeout_, &QTimer::timeout, this, [this] {
            deviceObservation_->setChecked(false);
            log(QStringLiteral("设备切换诊断到时结束。"));
        });
        connect(&countdown_, &QTimer::timeout, this, [this] {
            const auto remaining = CaptureSeconds * 1000 - captureTime_.elapsed();
            if (remaining <= 0)
                returnToTransparent(QStringLiteral("试验时间到，已恢复整层透传"));
            else
                showCaptureStatus(static_cast<int>((remaining + 999) / 1000));
        });
        log(QStringLiteral("输入后端 WM_POINTER｜记录笔标志、Windows 指针属性和原始开关值｜设备编号仅用于本次运行"));
        refreshScreens();
    }

protected:
    bool nativeEvent(const QByteArray &type, void *message, qintptr *result) override
    {
        if (type == "windows_generic_MSG") {
            const auto &msg = *static_cast<MSG *>(message);
            if (msg.message == WM_INPUT)
                deviceProbe_.observeRawInput(reinterpret_cast<HRAWINPUT>(msg.lParam));
            if (msg.message == WM_HOTKEY && msg.wParam == EmergencyHotkey) {
                returnToTransparent(QStringLiteral("已通过键盘恢复整层透传"));
                if (result)
                    *result = 0;
                return true;
            }
        }
        return QWidget::nativeEvent(type, message, result);
    }

    void closeEvent(QCloseEvent *event) override
    {
        releaseOverlay();
        event->accept();
        QCoreApplication::quit();
    }

    void hideEvent(QHideEvent *event) override
    {
        releaseOverlay();
        transparent_->setChecked(true);
        QWidget::hideEvent(event);
    }

    void showEvent(QShowEvent *event) override
    {
        QWidget::showEvent(event);
        applyMode();
    }

    void moveEvent(QMoveEvent *event) override
    {
        QWidget::moveEvent(event);
        refreshDeviceArea();
    }

    void resizeEvent(QResizeEvent *event) override
    {
        QWidget::resizeEvent(event);
        refreshDeviceArea();
    }

private:
    static constexpr int EmergencyHotkey = 1;
    static constexpr int CaptureSeconds = 45;

    void disarmCapture()
    {
        countdown_.stop();
        if (hotkeyRegistered_) {
            UnregisterHotKey(reinterpret_cast<HWND>(winId()), EmergencyHotkey);
            hotkeyRegistered_ = false;
        }
    }

    void releaseOverlay()
    {
        disarmCapture();
        stopDeviceObservation();
        surface_.stopReceiving();
    }

    void startDeviceObservation()
    {
        transparent_->setChecked(true);
        applyMode();
        if (!surface_.isVisible()
            || !deviceProbe_.start(reinterpret_cast<HWND>(winId()), nativeRect(surface_), nativeRect(*this))) {
            stopDeviceObservation();
            log(QStringLiteral("设备切换诊断未启动。"));
            return;
        }
        deviceObservation_->setText(QStringLiteral("停止记录设备"));
        deviceTimeout_.start(CaptureSeconds * 1000);
        log(QStringLiteral("设备切换诊断开始（45 秒）。透传时依次试笔悬停、笔尖轻点、鼠标单击和触控板滚动。"));
    }

    void stopDeviceObservation()
    {
        if (deviceProbe_.active()) {
            deviceProbe_.stop();
            log(QStringLiteral("设备切换诊断已停止。"));
        }
        deviceTimeout_.stop();
        if (deviceObservation_) {
            const QSignalBlocker blocker(deviceObservation_);
            deviceObservation_->setChecked(false);
            deviceObservation_->setText(QStringLiteral("记录设备切换"));
        }
    }

    void refreshDeviceArea()
    {
        if (deviceProbe_.active())
            deviceProbe_.updateArea(nativeRect(surface_), nativeRect(*this));
    }

    void returnToTransparent(const QString &reason)
    {
        releaseOverlay();
        transparent_->setChecked(true);
        log(reason);
        applyMode();
    }

    void showCaptureStatus(int seconds)
    {
        captureStatus_->setText(hotkeyRegistered_
            ? QStringLiteral("%1 秒后自动透传。Ctrl+Alt+Shift+F9 可立即透传。").arg(seconds)
            : QStringLiteral("%1 秒后自动透传。也可点击「整层透传」立即恢复。").arg(seconds));
    }

    void refreshScreens()
    {
        const QSignalBlocker blocker(screen_);
        const auto previous = screen_->currentData().toString();
        const auto screens = QGuiApplication::screens();
        screen_->clear();
        for (auto *item : screens) {
            const auto size = item->geometry().size();
            screen_->addItem(QStringLiteral("%1 · %2×%3 · %4%")
                                 .arg(item->name()).arg(size.width()).arg(size.height())
                                 .arg(qRound(item->devicePixelRatio() * 100)), item->name());
        }
        const int previousIndex = screen_->findData(previous);
        const int primaryIndex = screens.indexOf(QGuiApplication::primaryScreen());
        screen_->setCurrentIndex(previousIndex >= 0 ? previousIndex : primaryIndex);
        applyMode();
    }

    void applyMode()
    {
        disarmCapture();
        if (!isVisible()) {
            surface_.stopReceiving();
            return;
        }
        const auto index = screen_->currentIndex();
        auto *screen = QGuiApplication::screens().value(index);
        if (!screen) {
            surface_.stopReceiving();
            return;
        }
        if (capture_->isChecked()) {
            hotkeyRegistered_ = RegisterHotKey(reinterpret_cast<HWND>(winId()), EmergencyHotkey,
                                               MOD_CONTROL | MOD_ALT | MOD_SHIFT | MOD_NOREPEAT, VK_F9);
            captureTime_.start();
            showCaptureStatus(CaptureSeconds);
            countdown_.start();
        } else {
            captureStatus_->setText(QStringLiteral("整层透传已开启。"));
        }
        surface_.showOn(*screen, capture_->isChecked());
        refreshDeviceArea();
        raise();
        log(QStringLiteral("%1 · %2").arg(screen_->currentText(),
                capture_->isChecked() ? capture_->text() : transparent_->text()));
    }

    void log(const QString &message)
    {
        log_->appendPlainText(QStringLiteral("%1  %2")
                                  .arg(QDateTime::currentDateTime().toString(QStringLiteral("HH:mm:ss.zzz")), message));
    }

    void saveLog()
    {
        const auto name = QFileDialog::getSaveFileName(this, QStringLiteral("保存输入日志"),
                                                       QStringLiteral("CanvasFabric-input.txt"),
                                                       QStringLiteral("文本文件 (*.txt)"));
        if (name.isEmpty())
            return;
        QSaveFile file(name);
        const auto contents = log_->toPlainText().toUtf8();
        if (!file.open(QIODevice::WriteOnly) || file.write(contents) != contents.size() || !file.commit())
            QMessageBox::warning(this, QStringLiteral("日志保存失败"), file.errorString());
    }

    PenInput pen_;
    ProbeSurface surface_;
    DesktopPointerProbe deviceProbe_;
    QComboBox *screen_ = nullptr;
    QPushButton *capture_ = nullptr;
    QPushButton *transparent_ = nullptr;
    QPushButton *deviceObservation_ = nullptr;
    QPlainTextEdit *log_ = nullptr;
    QLabel *captureStatus_ = nullptr;
    QTimer countdown_;
    QTimer deviceTimeout_;
    QElapsedTimer captureTime_;
    bool hotkeyRegistered_ = false;
};

} // namespace
} // namespace canvasfabric

int main(int argc, char *argv[])
{
    QApplication app(argc, argv);
    app.setApplicationName(QStringLiteral("CanvasFabricInputProbe"));
    QLockFile instance(QDir::temp().filePath(QStringLiteral("CanvasFabricInputProbe.lock")));
    instance.setStaleLockTime(0);
    if (!instance.tryLock()) {
        QMessageBox::information(nullptr, QStringLiteral("CanvasFabric · 输入诊断"),
                                 QStringLiteral("输入诊断正在运行，或暂时无法获得运行锁。"));
        return 1;
    }
    canvasfabric::ProbePanel panel;
    panel.show();
    panel.raise();
    return app.exec();
}
