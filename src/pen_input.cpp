#include "pen_input.h"

#include <QCoreApplication>
#include <QPoint>
#include <QStringList>
#include <QVarLengthArray>

#include <windows.h>
#include <windowsx.h>

#include <algorithm>
#include <cmath>
#include <iterator>
#include <string>
#include <utility>
#include <vector>

namespace canvasfabric {
namespace {

quint32 penSignals(const POINTER_PEN_INFO &info)
{
    const auto flags = info.pointerInfo.pointerFlags;
    quint32 mask = 0;
    if ((info.penFlags & PEN_FLAG_BARREL) || (flags & POINTER_FLAG_SECONDBUTTON))
        mask |= Barrel;
    if ((info.penFlags & (PEN_FLAG_ERASER | PEN_FLAG_INVERTED)) || (flags & POINTER_FLAG_THIRDBUTTON))
        mask |= Eraser;
    if (flags & POINTER_FLAG_FOURTHBUTTON)
        mask |= Button4;
    if (flags & POINTER_FLAG_FIFTHBUTTON)
        mask |= Button5;
    return mask;
}

bool isPromotedPenMouse()
{
    constexpr ULONG_PTR signature = 0xFF515700;
    constexpr ULONG_PTR signatureMask = 0xFFFFFF00;
    constexpr ULONG_PTR touchBit = 0x80;
    const auto extra = static_cast<ULONG_PTR>(GetMessageExtraInfo());
    return (extra & signatureMask) == signature && (extra & touchBit) == 0;
}

std::pair<QString, QString> describeDevice(HANDLE handle)
{
    if (!handle)
        return {};
    POINTER_DEVICE_INFO info{};
    const QString name = GetPointerDevice(handle, &info)
        ? QString::fromWCharArray(info.productString).trimmed() : QString{};
    UINT length = 0;
    if (GetRawInputDeviceInfoW(handle, RIDI_DEVICENAME, nullptr, &length) != static_cast<UINT>(-1)
        && length > 0 && length < 32768) {
        std::wstring path(length, L'\0');
        const auto copied = GetRawInputDeviceInfoW(handle, RIDI_DEVICENAME, path.data(), &length);
        if (copied != static_cast<UINT>(-1) && !path.empty() && path.front() != L'\0')
            return {QString::fromWCharArray(path.c_str()), name};
    }
    return {name, name};
}

QString pointerMessageName(UINT message)
{
    switch (message) {
    case WM_POINTERENTER: return QStringLiteral("进入");
    case WM_POINTERLEAVE: return QStringLiteral("离开");
    case WM_POINTERDOWN: return QStringLiteral("落笔");
    case WM_POINTERUPDATE: return QStringLiteral("更新");
    case WM_POINTERUP: return QStringLiteral("抬笔");
    case WM_POINTERCAPTURECHANGED: return QStringLiteral("捕获变化");
    default: return QStringLiteral("0x%1").arg(message, 0, 16);
    }
}

QString hidUsage(const POINTER_DEVICE_PROPERTY &property)
{
    return QStringLiteral("%1:%2").arg(property.usagePageId, 2, 16, QLatin1Char('0'))
                                  .arg(property.usageId, 2, 16, QLatin1Char('0'));
}

bool isButtonProperty(const POINTER_DEVICE_PROPERTY &property)
{
    if (property.usagePageId == 0x0d) {
        switch (property.usageId) {
        case 0x3c: // Invert
        case 0x42: // Tip Switch
        case 0x43: // Secondary Tip Switch
        case 0x44: // Barrel Switch
        case 0x45: // Eraser
        case 0x46: // Tablet Pick
        case 0x5a: // Secondary Barrel Switch
            return true;
        default:
            break;
        }
    }
    return (property.usagePageId == 0x09 || property.usagePageId >= 0xff00)
        && property.logicalMin == 0 && property.logicalMax == 1;
}

struct RawPointerProperties {
    std::vector<POINTER_DEVICE_PROPERTY> fields;
    QString description;
};

struct RawPenData {
    std::optional<bool> tip;
    std::optional<bool> eraser;
    std::optional<bool> invert;
    std::optional<bool> barrel;
    std::optional<bool> secondBarrel;
    std::optional<qreal> pressure;
    std::optional<LONG> reportedPressure;
    QString trace;
};

RawPointerProperties pointerProperties(HANDLE device)
{
    UINT32 count = 0;
    if (!GetPointerDeviceProperties(device, &count, nullptr))
        return {{}, QStringLiteral("读取属性失败（%1）").arg(GetLastError())};
    if (count == 0 || count > 4096)
        return {{}, QStringLiteral("属性数量 %1").arg(count)};
    std::vector<POINTER_DEVICE_PROPERTY> properties(count);
    if (!GetPointerDeviceProperties(device, &count, properties.data()))
        return {{}, QStringLiteral("读取属性失败（%1）").arg(GetLastError())};
    properties.resize(std::min<size_t>(count, properties.size()));
    QStringList usages;
    RawPointerProperties result;
    for (const auto &property : properties) {
        const bool tipPressure = property.usagePageId == 0x0d && property.usageId == 0x30
            && property.logicalMax > property.logicalMin;
        if (isButtonProperty(property) || tipPressure) {
            result.fields.push_back(property);
            usages.append(hidUsage(property));
        }
    }
    result.description = QStringLiteral("%1 项属性，使用原始字段 %2")
        .arg(count).arg(usages.isEmpty() ? QStringLiteral("无") : usages.join(QLatin1Char(' ')));
    return result;
}

} // namespace

struct PenInput::NativePointerData {
    struct TraceFrame {
        QString state;
        QPoint position;
        quint32 sampleTime = 0;
        quint32 loggedTime = 0;
        bool contact = false;
    };

    QHash<quintptr, RawPointerProperties> properties;
    QHash<quint32, TraceFrame> traceFrames;

    void clearFrames()
    {
        traceFrames.clear();
    }

    RawPenData read(const POINTER_PEN_INFO &pen, const DiagnosticHandler &report)
    {
        const auto &info = pen.pointerInfo;
        const auto device = reinterpret_cast<quintptr>(info.sourceDevice);
        auto it = properties.find(device);
        if (it == properties.end()) {
            it = properties.insert(device, pointerProperties(info.sourceDevice));
            if (report) {
                report(QStringLiteral("设备 0x%1 · Windows 指针设备属性 · %2").arg(device, 0, 16).arg(it->description));
            }
        }
        RawPenData result;
        if (it->fields.empty()) {
            result.trace = QStringLiteral("无原始笔数据");
            return result;
        }
        QVarLengthArray<LONG, 16> values(static_cast<qsizetype>(it->fields.size()));
        if (!GetRawPointerDeviceData(info.pointerId, 1, static_cast<UINT32>(it->fields.size()),
                                     it->fields.data(), values.data())) {
            result.trace = QStringLiteral("读取原始笔数据失败（%1）").arg(GetLastError());
            return result;
        }
        QStringList switches;
        for (size_t index = 0; index < it->fields.size(); ++index) {
            const auto &property = it->fields[index];
            const auto value = values[static_cast<qsizetype>(index)];
            if (report && !(property.usagePageId == 0x0d && property.usageId == 0x30))
                switches.append(QStringLiteral("%1=%2").arg(hidUsage(property)).arg(value));
            if (property.usagePageId == 0x0d) {
                switch (property.usageId) {
                case 0x30:
                    result.pressure = std::clamp((qreal(value) - property.logicalMin)
                        / (qreal(property.logicalMax) - property.logicalMin), 0.0, 1.0);
                    if (report)
                        result.reportedPressure = value;
                    break;
                case 0x3c: result.invert = value != 0; break;
                case 0x42: result.tip = value != 0; break;
                case 0x44: result.barrel = value != 0; break;
                case 0x45: result.eraser = value != 0; break;
                case 0x5a: result.secondBarrel = value != 0; break;
                default: break;
                }
            }
        }
        if (report)
            result.trace = switches.join(QLatin1Char(' '));
        return result;
    }

    void tracePen(UINT message, const POINTER_PEN_INFO &pen, const RawPenData &switches, DWORD receivedAt,
                  const DiagnosticHandler &report)
    {
        const auto &info = pen.pointerInfo;
        const bool contact = switches.tip.value_or((info.pointerFlags & POINTER_FLAG_INCONTACT) != 0);
        const auto position = QPoint(info.ptPixelLocation.x, info.ptPixelLocation.y);
        const auto state = QStringLiteral("pointer=0x%1 pen=0x%2 mask=0x%3 change=%4 · HID %5")
            .arg(info.pointerFlags, 0, 16).arg(pen.penFlags, 0, 16).arg(pen.penMask, 0, 16)
            .arg(info.ButtonChangeType).arg(switches.trace);
        auto &previous = traceFrames[info.pointerId];
        const auto deltaMs = info.dwTime - previous.sampleTime;
        const auto delta = position - previous.position;
        const auto distance = qRound(std::hypot(delta.x(), delta.y()));
        const bool displaced = contact && previous.contact && deltaMs > 0 && deltaMs <= 18 && distance >= 96;
        const auto fingerprint = state + (switches.pressure.value_or(0) > 0 ? QLatin1Char('+') : QLatin1Char('0'));
        if (message != WM_POINTERUPDATE || previous.state != fingerprint
            || info.dwTime - previous.loggedTime >= 350 || displaced) {
            previous.state = fingerprint;
            previous.loggedTime = info.dwTime;
            const auto queuedMs = std::max<LONG>(0, static_cast<LONG>(receivedAt - info.dwTime));
            const auto movement = displaced ? QStringLiteral(" · 相邻样本位移 %1 px／%2 ms").arg(distance).arg(deltaMs) : QString{};
            report(QStringLiteral("笔#%1 %2 · 帧 %3 · 压力 %4 · %5 · 原始压力 %6 · 屏幕像素 (%7, %8)"
                                  " · 合并帧 %9 · 消息延迟 %10 ms%11")
                       .arg(info.pointerId).arg(pointerMessageName(message)).arg(info.frameId)
                       .arg(pen.penMask & PEN_MASK_PRESSURE ? QString::number(pen.pressure) : QStringLiteral("无"))
                       .arg(state)
                       .arg(switches.reportedPressure ? QString::number(*switches.reportedPressure) : QStringLiteral("无"))
                       .arg(position.x()).arg(position.y()).arg(info.historyCount)
                       .arg(queuedMs).arg(movement));
        }
        previous.position = position;
        previous.sampleTime = info.dwTime;
        previous.contact = contact;
    }
};

int comparePenFrames(quint64 performance, quint32 frame, quint64 previousPerformance, quint32 previousFrame)
{
    if (performance && previousPerformance && performance != previousPerformance)
        return performance > previousPerformance ? 1 : -1;
    // Frame IDs are 32-bit sequence numbers and wrap while Windows is running.
    const quint32 difference = frame - previousFrame;
    return difference == 0 ? 0 : (difference < 0x80000000u ? 1 : -1);
}

QString penSignalName(quint32 signal)
{
    switch (signal) {
    case Barrel: return QStringLiteral("笔身按钮");
    case Eraser: return QStringLiteral("擦除／倒置标志");
    case Button4: return QStringLiteral("笔按钮 4");
    case Button5: return QStringLiteral("笔按钮 5");
    default: return QStringLiteral("无");
    }
}

QPointF localPenPosition(const QWidget &widget, QPointF screenPixels)
{
    POINT client{qRound(screenPixels.x()), qRound(screenPixels.y())};
    ScreenToClient(reinterpret_cast<HWND>(widget.winId()), &client);
    return QPointF(client.x, client.y) / widget.devicePixelRatioF();
}

QString penSignalList(quint32 mask)
{
    QStringList names;
    for (const auto signal : {Barrel, Eraser, Button4, Button5}) {
        if (mask & signal)
            names.append(penSignalName(signal));
    }
    return names.isEmpty() ? penSignalName(0) : names.join(QStringLiteral("、"));
}

PenInput::PenInput() : nativeData_(std::make_unique<NativePointerData>())
{
    QCoreApplication::instance()->installNativeEventFilter(this);
}

PenInput::~PenInput()
{
    QCoreApplication::instance()->removeNativeEventFilter(this);
}

void PenInput::setDiagnosticHandler(DiagnosticHandler handler)
{
    diagnostic_ = std::move(handler);
    nativeData_->clearFrames();
}

void PenInput::recordCanvasDiagnostic(const QString &line) const
{
    if (!diagnostic_)
        return;
    CURSORINFO cursor{};
    cursor.cbSize = sizeof(cursor);
    if (GetCursorInfo(&cursor)) {
        DWORD owner = 0;
        if (const auto window = WindowFromPoint(cursor.ptScreenPos))
            GetWindowThreadProcessId(window, &owner);
        diagnostic_(line + QStringLiteral(" · 系统光标屏幕坐标 (%1, %2) · 状态 0x%3 · 系统箭头 %4 · 光标在本程序上 %5")
                                .arg(cursor.ptScreenPos.x).arg(cursor.ptScreenPos.y).arg(cursor.flags, 0, 16)
                                .arg(cursor.hCursor == LoadCursorW(nullptr, IDC_ARROW)).arg(owner == GetCurrentProcessId()));
    } else {
        diagnostic_(line + QStringLiteral(" · 系统光标不可查询"));
    }
}

void PenInput::attach(QWidget &surface, Handler handler, DiagnosticHandler diagnostic, bool drawOwnCursor,
                      std::function<void()> dismissPopupOnExternalPenPress)
{
    detach(surface);
    const auto id = static_cast<quintptr>(surface.winId());
    if (diagnostic) {
        nativeData_->clearFrames();
        nativeData_->properties.clear();
    }
    targets_.insert(id, {&surface, std::move(handler), std::move(diagnostic), std::move(dismissPopupOnExternalPenPress)});
    const auto window = reinterpret_cast<HWND>(id);
    RegisterPointerDeviceNotifications(window, FALSE);
    if (drawOwnCursor) {
        const BOOL disabled = FALSE;
        for (const auto feedback : {FEEDBACK_PEN_BARRELVISUALIZATION, FEEDBACK_PEN_TAP,
                                   FEEDBACK_PEN_DOUBLETAP, FEEDBACK_PEN_PRESSANDHOLD, FEEDBACK_PEN_RIGHTTAP})
            SetWindowFeedbackSetting(window, feedback, 0, sizeof(disabled), &disabled);
    }
}

void PenInput::detach(QWidget &surface)
{
    for (auto it = targets_.begin(); it != targets_.end();) {
        if (it->surface.data() == &surface) {
            cancelWindow(it.key());
            it = targets_.erase(it);
        } else if (it->surface.isNull()) {
            it = targets_.erase(it);
        } else {
            ++it;
        }
    }
}

void PenInput::cancelWindow(quintptr window)
{
    const auto target = targets_.value(window);
    for (auto it = pointers_.begin(); it != pointers_.end();) {
        if (it->window != window) {
            ++it;
            continue;
        }
        auto sample = it->sample;
        sample.phase = PenPhase::Cancel;
        sample.signalsHeld = 0;
        nativeData_->traceFrames.remove(it.key());
        it = pointers_.erase(it);
        if (target.surface)
            target.handler(sample);
    }
}

bool PenInput::nativeEventFilter(const QByteArray &eventType, void *message, qintptr *result)
{
    if (eventType != "windows_generic_MSG")
        return false;

    const auto &msg = *static_cast<MSG *>(message);
    const auto window = reinterpret_cast<quintptr>(msg.hwnd);
    auto attached = targets_.find(window);
    if (attached == targets_.end() || !attached->surface)
        return false;
    const auto target = *attached;
    const auto report = target.diagnostic ? target.diagnostic : diagnostic_;

    // Qt's Win32 dispatcher also calls this filter for queued messages without a result slot.
    const auto consume = [result] {
        if (result)
            *result = 0;
        return true;
    };

    if (msg.message == WM_POINTERDEVICEOUTOFRANGE || msg.message == WM_CANCELMODE) {
        cancelWindow(window);
        return false;
    }
    if (msg.message == WM_POINTERDEVICECHANGE) {
        if (msg.wParam == PDC_REMOVAL || msg.wParam == PDC_ARRIVAL) {
            const auto device = static_cast<quintptr>(msg.lParam);
            devices_.remove(device);
            nativeData_->properties.remove(device);
        }
        if (msg.wParam == PDC_REMOVAL)
            cancelWindow(window);
        return false;
    }
    if (msg.message >= WM_MOUSEFIRST && msg.message <= WM_MOUSELAST) {
        const bool promoted = isPromotedPenMouse();
        if (promoted && msg.message == WM_LBUTTONDOWN && target.dismissPopupOnExternalPenPress) {
            RECT bounds{};
            POINT point{GET_X_LPARAM(msg.lParam), GET_Y_LPARAM(msg.lParam)};
            if (GetClientRect(msg.hwnd, &bounds) && !PtInRect(&bounds, point) && ClientToScreen(msg.hwnd, &point)) {
                const auto hit = reinterpret_cast<quintptr>(WindowFromPoint(point));
                if (hit && !targets_.contains(hit))
                    target.dismissPopupOnExternalPenPress();
            }
        }
        bool sideKeyRight = false;
        if (msg.message == WM_RBUTTONDOWN || msg.message == WM_RBUTTONDBLCLK) {
            const auto now = GetTickCount();
            sideKeyRight = promoted || std::any_of(pointers_.cbegin(), pointers_.cend(), [window, now](const auto &pen) {
                return pen.window == window && pen.sample.signalsHeld && now - pen.receivedAt < 100;
            });
            attached->suppressRightRelease = sideKeyRight;
        } else if (msg.message == WM_RBUTTONUP) {
            // Remember the press even when the pen reports its side key released before the mouse release arrives.
            sideKeyRight = std::exchange(attached->suppressRightRelease, false);
        }
        if (report && (!result || promoted || sideKeyRight)
            && (msg.message == WM_RBUTTONDOWN || msg.message == WM_RBUTTONUP
                || msg.message == WM_XBUTTONDOWN || msg.message == WM_XBUTTONUP)) {
            QString source = QStringLiteral("未标记为笔");
            if (promoted)
                source = QStringLiteral("系统标记为由笔合成");
            else if (sideKeyRight)
                source = QStringLiteral("已拦截侧键兼容右击");
            report(QStringLiteral("窗口鼠标消息 0x%1 · %2").arg(msg.message, 0, 16).arg(source));
        }
        if (promoted || sideKeyRight)
            return consume();
    }
    const bool pointerMessage = msg.message == WM_POINTERDOWN || msg.message == WM_POINTERUP
        || msg.message == WM_POINTERUPDATE || msg.message == WM_POINTERENTER
        || msg.message == WM_POINTERLEAVE || msg.message == WM_POINTERCAPTURECHANGED;
    if (!pointerMessage)
        return false;

    const auto id = GET_POINTERID_WPARAM(msg.wParam);
    auto state = pointers_.value(id);
    if (msg.message == WM_POINTERCAPTURECHANGED || msg.message == WM_POINTERLEAVE) {
        const bool capturedContact = msg.message == WM_POINTERLEAVE && state.contact;
        if (state.window != window || capturedContact)
            return false;
        if (report) {
            nativeData_->traceFrames.remove(id);
            report(QStringLiteral("笔#%1 %2").arg(id).arg(pointerMessageName(msg.message)));
        }
        pointers_.remove(id);
        state.sample.phase = PenPhase::Cancel;
        state.sample.signalsHeld = 0;
        target.handler(state.sample);
        return consume();
    }

    POINTER_INPUT_TYPE type = PT_POINTER;
    if (!GetPointerType(id, &type) || type != PT_PEN)
        return false;

    POINTER_PEN_INFO current{};
    if (!GetPointerPenInfo(id, &current)) {
        if (report)
            report(QStringLiteral("笔#%1 %2 · GetPointerPenInfo 失败（%3）")
                .arg(id).arg(pointerMessageName(msg.message)).arg(GetLastError()));
        if (state.window == window) {
            nativeData_->traceFrames.remove(id);
            pointers_.remove(id);
            state.sample.phase = PenPhase::Cancel;
            state.sample.signalsHeld = 0;
            target.handler(state.sample);
        }
        return consume();
    }

    if (state.window != window)
        state = {};
    state.window = window;
    std::vector<POINTER_PEN_INFO> history;
    const bool useHistory = msg.message == WM_POINTERUPDATE || msg.message == WM_POINTERUP;
    if (useHistory && current.pointerInfo.historyCount > 1) {
        UINT32 count = std::min<UINT32>(current.pointerInfo.historyCount, 4096);
        history.resize(count);
        if (GetPointerPenInfoHistory(id, &count, history.data()))
            history.resize(std::min<size_t>(count, history.size()));
        else
            history.clear();
    }
    if (history.empty())
        history.push_back(current);

    const auto raw = nativeData_->read(current, report);
    const auto receivedAt = GetTickCount();
    if (report)
        nativeData_->tracePen(msg.message, current, raw, receivedAt, report);

    for (auto it = history.rbegin(); it != history.rend(); ++it) {
        const auto &info = it->pointerInfo;
        const bool last = std::next(it) == history.rend();
        quint32 held = penSignals(*it);
        bool contact = (info.pointerFlags & POINTER_FLAG_INCONTACT) != 0;
        const auto setHeld = [&held](quint32 signal, std::optional<bool> enabled) {
            if (enabled)
                held = *enabled ? held | signal : held & ~signal;
        };
        if (last) {
            setHeld(Barrel, raw.barrel);
            if (raw.eraser || raw.invert) {
                const bool inverted = raw.invert.value_or((it->penFlags & PEN_FLAG_INVERTED) != 0);
                setHeld(Eraser, raw.eraser.value_or((held & Eraser) != 0) || inverted);
                if (raw.tip)
                    contact = *raw.tip || (inverted && raw.eraser.value_or(false) && contact);
            } else if (raw.tip) {
                contact = *raw.tip;
            }
            setHeld(Button4, raw.secondBarrel);
            if (!raw.tip && msg.message == WM_POINTERUP)
                contact = false;
        } else if (raw.tip || raw.eraser || raw.barrel || raw.secondBarrel) {
            // An older frame can extend a confirmed contact when Windows also marks it in contact.
            // A coalesced hover cannot supply either a contact coordinate or a confirmed release.
            held = state.sample.signalsHeld;
            if (raw.tip) {
                if (state.contact && !contact)
                    continue;
                contact = state.contact && contact;
            }
        }
        const std::optional<qreal> pressure = (it->penMask & PEN_MASK_PRESSURE)
            ? std::optional<qreal>(std::clamp(it->pressure / 1024.0, 0.0, 1.0)) : std::nullopt;
        const auto rawPressure = last ? raw.pressure : std::nullopt;
        if (useHistory && (!last || msg.message != WM_POINTERUP) && state.frameId) {
            const auto order = comparePenFrames(info.PerformanceCount, info.frameId, state.performanceCount, *state.frameId);
            const bool sameState = held == state.sample.signalsHeld && it->penFlags == state.sample.nativePenFlags
                && static_cast<quint32>(info.ButtonChangeType) == state.sample.nativeButtonChange
                && contact == state.contact
                && pressure == state.sample.pressure && (!last || rawPressure == state.sample.rawPressure)
                && QPointF(info.ptPixelLocation.x, info.ptPixelLocation.y) == state.sample.screenPixels;
            if (order < 0 || (order == 0 && sameState))
                continue;
        }

        const bool canceled = (info.pointerFlags & POINTER_FLAG_CANCELED) != 0;
        auto phase = PenPhase::Hover;
        if (canceled)
            phase = PenPhase::Cancel;
        else if (!contact && state.contact)
            phase = PenPhase::Up;
        else if (contact && !state.contact && last && msg.message != WM_POINTERENTER)
            phase = PenPhase::Down;
        else if (contact && state.contact)
            phase = PenPhase::Move;

        PenSample sample;
        sample.phase = phase;
        sample.device = reinterpret_cast<quintptr>(info.sourceDevice);
        auto device = devices_.constFind(sample.device);
        if (device == devices_.cend())
            device = devices_.insert(sample.device, describeDevice(info.sourceDevice));
        sample.deviceKey = device->first;
        sample.deviceName = device->second;
        sample.pointer = id;
        sample.screenPixels = QPointF(info.ptPixelLocation.x, info.ptPixelLocation.y);
        sample.local = localPenPosition(*target.surface, sample.screenPixels);
        sample.timeMs = info.dwTime;
        sample.pressure = pressure;
        sample.rawPressure = rawPressure;
        sample.signalsHeld = canceled ? 0 : held;
        sample.nativePenFlags = it->penFlags;
        sample.nativeButtonChange = info.ButtonChangeType;
        sample.historical = !last;

        state.sample = sample;
        state.contact = contact && !canceled && phase != PenPhase::Up
            && (phase == PenPhase::Down || state.contact);
        state.frameId = info.frameId;
        state.performanceCount = info.PerformanceCount;
        state.receivedAt = receivedAt;
        if (canceled)
            pointers_.remove(id);
        else
            pointers_.insert(id, state);
        target.handler(sample);
    }
    return consume();
}

} // namespace canvasfabric
