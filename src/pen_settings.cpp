#include "pen_settings.h"

#include "board_canvas.h"

#include <QDialog>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QPainter>
#include <QPushButton>
#include <QSettings>
#include <QVBoxLayout>

#include <bit>

namespace canvasfabric {
namespace {

class TestPad final : public QWidget {
public:
    Brush brush;
    QList<QPainterPath> strokes;
    QList<InkPoint> active;

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter painter(this);
        painter.fillRect(rect(), QColor(248, 250, 249));
        painter.setRenderHint(QPainter::Antialiasing);
        for (const auto &stroke : strokes)
            painter.fillPath(stroke, QColor(31, 87, 93));
        painter.fillPath(inkOutline(active, brush), QColor(31, 87, 93));
    }
};

} // namespace

void showPenSettings(PenInput &input, QWidget *parent, std::function<void()> settingsChanged)
{
    QDialog dialog(parent);
    dialog.setWindowTitle(QStringLiteral("压感与侧键"));
    dialog.resize(610, 430);
    auto *layout = new QVBoxLayout(&dialog);
    auto *instructions = new QLabel(QStringLiteral("在试写区画一条轻→重→轻的线。学习侧键时，让笔尖保持在可感应范围内，按住再松开。"));
    instructions->setWordWrap(true);
    layout->addWidget(instructions);
    auto *curveRow = new QHBoxLayout;
    curveRow->addWidget(new QLabel(QStringLiteral("压力曲线指数")));
    auto *curve = new QDoubleSpinBox;
    curve->setRange(0.2, 4);
    curve->setSingleStep(0.1);
    curve->setValue(QSettings().value(QStringLiteral("brush/pressureExponent"), 1.0).toDouble());
    curveRow->addWidget(curve);
    curveRow->addStretch();
    layout->addLayout(curveRow);
    auto *status = new QLabel(QStringLiteral("等待数位笔进入试写区"));
    layout->addWidget(status);
    auto *pad = new TestPad;
    pad->setMinimumSize(340, 160);
    pad->brush.pressureExponent = curve->value();
    layout->addWidget(pad, 1);
    auto *bindingStatus = new QLabel(QStringLiteral("识别设备后可学习侧键。"));
    bindingStatus->setWordWrap(true);
    layout->addWidget(bindingStatus);
    auto *actions = new QHBoxLayout;
    auto *eraser = new QPushButton(QStringLiteral("学习橡皮键"));
    auto *select = new QPushButton(QStringLiteral("学习框选键"));
    auto *swap = new QPushButton(QStringLiteral("互换侧键"));
    auto *clear = new QPushButton(QStringLiteral("清除试写"));
    for (auto *button : {eraser, select, swap, clear})
        actions->addWidget(button);
    layout->addLayout(actions);
    auto *close = new QDialogButtonBox(QDialogButtonBox::Close);
    close->button(QDialogButtonBox::Close)->setText(QStringLiteral("关闭"));
    layout->addWidget(close);

    QString device;
    std::optional<bool> learningEraser;
    quint32 held = 0;
    quint32 pending = 0;
    quint32 observed = 0;
    const auto showBindings = [&] {
        if (device.isEmpty()) {
            bindingStatus->setText(QStringLiteral("未取得可保存的笔设备标识。"));
            return;
        }
        const auto bindings = loadSideBindings(device);
        bindingStatus->setText(QStringLiteral("橡皮 %1 · 框选 %2 · 本次识别 %3")
            .arg(penSignalName(bindings.erase), penSignalName(bindings.select), penSignalList(observed)));
    };
    const auto learn = [&](bool erasing) {
        learningEraser = erasing;
        pending = 0;
        bindingStatus->setText(QStringLiteral("请在试写区按住要绑定的侧键，再松开。"));
    };
    QObject::connect(close, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    QObject::connect(curve, &QDoubleSpinBox::valueChanged, &dialog, [&](qreal value) {
        pad->brush.pressureExponent = value;
        QSettings().setValue(QStringLiteral("brush/pressureExponent"), value);
        settingsChanged();
    });
    QObject::connect(clear, &QPushButton::clicked, &dialog, [&] {
        pad->strokes.clear();
        pad->active.clear();
        pad->update();
    });
    QObject::connect(eraser, &QPushButton::clicked, &dialog, [&] { learn(true); });
    QObject::connect(select, &QPushButton::clicked, &dialog, [&] { learn(false); });
    QObject::connect(swap, &QPushButton::clicked, &dialog, [&] {
        if (device.isEmpty()) {
            bindingStatus->setText(QStringLiteral("请先用笔尖进入试写区。"));
            return;
        }
        auto bindings = loadSideBindings(device);
        std::swap(bindings.erase, bindings.select);
        saveSideBindings(device, bindings);
        showBindings();
    });
    input.attach(*pad, [&](const PenSample &sample) {
        if (sample.phase == PenPhase::Cancel) {
            held = 0;
            pending = 0;
            pad->active.clear();
            pad->update();
            return;
        }
        if (device != sample.deviceKey) {
            device = sample.deviceKey;
            held = 0;
            pending = 0;
            observed = 0;
            if (!learningEraser)
                showBindings();
        }
        const auto name = sample.deviceName.isEmpty() ? QStringLiteral("Windows 标准笔") : sample.deviceName;
        const auto pressure = sample.pressure ? QStringLiteral("压力 %1 / 1024").arg(qRound(*sample.pressure * 1024))
                                               : QStringLiteral("固定线宽");
        status->setText(QStringLiteral("%1 · %2").arg(name, pressure));
        const quint32 pressed = sample.signalsHeld & ~held;
        const quint32 released = held & ~sample.signalsHeld;
        held = sample.signalsHeld;
        observed |= released;
        if (learningEraser && !device.isEmpty()) {
            if (pending == 0 && std::has_single_bit(pressed)) {
                pending = pressed;
                bindingStatus->setText(QStringLiteral("已收到按下，请松开 %1。").arg(penSignalName(pressed)));
            } else if (pending & released) {
                auto bindings = loadSideBindings(device);
                auto &target = *learningEraser ? bindings.erase : bindings.select;
                const auto other = *learningEraser ? bindings.select : bindings.erase;
                if (other == pending) {
                    bindingStatus->setText(QStringLiteral("该信号已绑定另一工具。请使用另一按键或点击互换。"));
                } else {
                    target = pending;
                    saveSideBindings(device, bindings);
                    learningEraser.reset();
                    showBindings();
                }
                pending = 0;
            }
        } else if (released != 0) {
            showBindings();
        }
        if (sample.phase == PenPhase::Down) {
            pad->active = {{sample.local, sample.pressure}};
        } else if (sample.phase == PenPhase::Move && !pad->active.isEmpty()) {
            pad->active.append({sample.local, sample.pressure});
        } else if (sample.phase == PenPhase::Up) {
            if (!pad->active.isEmpty())
                pad->strokes.append(inkOutline(pad->active, pad->brush));
            pad->active.clear();
        }
        pad->update();
    });
    dialog.exec();
    input.detach(*pad);
}

} // namespace canvasfabric
