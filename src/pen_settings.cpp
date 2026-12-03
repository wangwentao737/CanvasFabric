#include "pen_settings.h"

#include "board_canvas.h"
#include "dialog_style.h"

#include <QDialog>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QPainter>
#include <QPushButton>
#include <QSettings>
#include <QSignalBlocker>
#include <QSlider>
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
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setBrush(QColor(246, 250, 255));
        painter.setPen(QColor(220, 231, 243));
        painter.drawRoundedRect(QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), 15, 15);
        painter.setPen(Qt::NoPen);
        for (const auto &stroke : strokes)
            painter.fillPath(stroke, QColor(37, 78, 122));
        painter.fillPath(inkOutline(active, brush), QColor(37, 78, 122));
    }
};

} // namespace

void showPenSettings(PenInput &input, QWidget *parent, std::function<void()> settingsChanged)
{
    QDialog dialog(parent);
    dialog.setWindowTitle(QStringLiteral("压感与侧键"));
    styleCanvasDialog(dialog, QSize(750, 460));
    auto *layout = canvasDialogLayout(dialog, QStringLiteral("压感试写和侧键绑定"),
        QStringLiteral("在试写区画一条由轻到重、再由重到轻的线。绑定侧键时，保持笔尖在感应范围内，再按下并松开侧键。"));
    auto *body = new QHBoxLayout;
    body->setSpacing(12);
    layout->addLayout(body, 1);

    auto *writingCard = new QFrame(&dialog);
    writingCard->setObjectName(QStringLiteral("dialogCard"));
    auto *writing = new QVBoxLayout(writingCard);
    writing->setContentsMargins(14, 12, 14, 14);
    auto *padHeader = new QHBoxLayout;
    auto *padTitle = new QLabel(QStringLiteral("试写区"));
    padTitle->setObjectName(QStringLiteral("dialogSection"));
    auto *clear = new QPushButton(QStringLiteral("清除试写"));
    padHeader->addWidget(padTitle);
    padHeader->addStretch();
    padHeader->addWidget(clear);
    writing->addLayout(padHeader);
    auto *status = new QLabel(QStringLiteral("等待数位笔进入试写区"));
    status->setObjectName(QStringLiteral("dialogHint"));
    status->setWordWrap(true);
    writing->addWidget(status);
    auto *pad = new TestPad;
    pad->setMinimumSize(300, 180);
    writing->addWidget(pad, 1);
    body->addWidget(writingCard, 1);

    auto *inputCard = new QFrame(&dialog);
    inputCard->setObjectName(QStringLiteral("dialogCard"));
    inputCard->setMinimumWidth(222);
    inputCard->setMaximumWidth(268);
    auto *parameters = new QVBoxLayout(inputCard);
    parameters->setContentsMargins(14, 14, 14, 14);
    parameters->setSpacing(9);
    auto *curveRow = new QHBoxLayout;
    curveRow->addWidget(new QLabel(QStringLiteral("压力曲线指数")));
    curveRow->addStretch();
    auto *curve = new QDoubleSpinBox;
    curve->setMinimumWidth(96);
    curve->setButtonSymbols(QAbstractSpinBox::NoButtons);
    curve->setRange(0.2, 4);
    curve->setSingleStep(0.1);
    curve->setValue(QSettings().value(QStringLiteral("brush/pressureExponent"), 1.0).toDouble());
    curveRow->addWidget(curve);
    parameters->addLayout(curveRow);
    auto *curveSlider = new QSlider(Qt::Horizontal, inputCard);
    curveSlider->setAccessibleName(QStringLiteral("压力曲线指数"));
    curveSlider->setRange(qRound(curve->minimum() * 100), qRound(curve->maximum() * 100));
    curveSlider->setSingleStep(10);
    curveSlider->setValue(qRound(curve->value() * 100));
    parameters->addWidget(curveSlider);
    pad->brush.pressureExponent = curve->value();
    auto *bindingTitle = new QLabel(QStringLiteral("侧键绑定"));
    bindingTitle->setObjectName(QStringLiteral("dialogSection"));
    parameters->addWidget(bindingTitle);
    auto *bindingStatus = new QLabel(QStringLiteral("识别设备后可学习侧键。"));
    bindingStatus->setObjectName(QStringLiteral("dialogHint"));
    bindingStatus->setWordWrap(true);
    parameters->addWidget(bindingStatus);
    auto *eraser = new QPushButton(QStringLiteral("学习橡皮键"));
    auto *select = new QPushButton(QStringLiteral("学习框选键"));
    auto *swap = new QPushButton(QStringLiteral("互换侧键"));
    for (auto *button : {eraser, select, swap})
        parameters->addWidget(button);
    parameters->addStretch();
    body->addWidget(inputCard);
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
    QObject::connect(curveSlider, &QSlider::valueChanged, curve, [curve](int value) { curve->setValue(value / 100.0); });
    QObject::connect(curve, &QDoubleSpinBox::valueChanged, &dialog, [&](qreal value) {
        const QSignalBlocker blocker(curveSlider);
        curveSlider->setValue(qRound(value * 100));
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
