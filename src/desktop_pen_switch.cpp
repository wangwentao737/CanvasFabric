#include "desktop_pen_switch.h"
#include "pen_input.h"
#include "pen_range_mapping.h"

#include <QApplication>
#include <QByteArray>
#include <QHash>
#include <QPoint>
#include <QTimer>
#include <QVarLengthArray>
#include <hidsdi.h>
#include <hidpi.h>

#include <algorithm>
#include <cstddef>
#include <cstring>
#include <optional>
#include <utility>

namespace canvasfabric {
namespace {

constexpr USAGE Digitizer = 0x0d;
constexpr USAGE InRange = 0x32;
constexpr USAGE TipSwitch = 0x42;
constexpr USAGE TipPressure = 0x30;
constexpr USAGE BarrelSwitch = 0x44;
constexpr USAGE EraserSwitch = 0x45;
constexpr USAGE Desktop = 0x01;
constexpr USAGE PositionX = 0x30;
constexpr USAGE PositionY = 0x31;
constexpr DWORD PenReleaseDelayMs = 45;
constexpr DWORD CursorMoveEchoMs = 50;
constexpr DWORD PenMouseEchoMs = 36;
constexpr DWORD NativePenActivityMs = 100;
constexpr int CursorSyncIntervalMs = 24;

struct DigitizerSample {
    bool inRange = false;
    bool tip = false;
    std::optional<QPoint> position;
    std::optional<ULONG> pressure;
    bool eraser = false;
    bool barrel = false;
};

struct DigitizerDevice {
    QByteArray preparsedData;
    ULONG usageCapacity = 0;
    bool hasInRange = false;
    bool valid = false;
    DWORD lastDiagnostic = 0;
    std::optional<DigitizerSample> previous;

    PHIDP_PREPARSED_DATA descriptor() const
    {
        return reinterpret_cast<PHIDP_PREPARSED_DATA>(const_cast<char *>(preparsedData.constData()));
    }
};

DigitizerDevice describeDigitizer(HANDLE device)
{
    DigitizerDevice result;
    UINT extent = 0;
    if (GetRawInputDeviceInfoW(device, RIDI_PREPARSEDDATA, nullptr, &extent) == UINT(-1)
        || extent == 0 || extent > 1024 * 1024)
        return result;

    result.preparsedData.resize(extent);
    if (GetRawInputDeviceInfoW(device, RIDI_PREPARSEDDATA, result.preparsedData.data(), &extent) == UINT(-1))
        return result;

    HIDP_CAPS caps{};
    const auto descriptor = result.descriptor();
    if (HidP_GetCaps(descriptor, &caps) != HIDP_STATUS_SUCCESS || caps.UsagePage != Digitizer
        || (caps.Usage != 0x01 && caps.Usage != 0x02))
        return result;

    result.usageCapacity = HidP_MaxUsageListLength(HidP_Input, Digitizer, descriptor);
    if (!result.usageCapacity || result.usageCapacity > 4096)
        return result;

    USHORT count = caps.NumberInputButtonCaps;
    QVarLengthArray<HIDP_BUTTON_CAPS, 16> buttons(count);
    if (!count || HidP_GetButtonCaps(HidP_Input, buttons.data(), &count, descriptor) != HIDP_STATUS_SUCCESS)
        return result;

    bool hasTip = false;
    for (USHORT i = 0; i < count; ++i) {
        const auto &button = buttons[i];
        if (button.UsagePage != Digitizer)
            continue;
        const auto supports = [&button](USAGE value) {
            return button.IsRange ? button.Range.UsageMin <= value && value <= button.Range.UsageMax
                                  : button.NotRange.Usage == value;
        };
        result.hasInRange |= supports(InRange);
        hasTip |= supports(TipSwitch);
    }
    result.valid = hasTip;
    return result;
}

std::optional<DigitizerSample> decode(const DigitizerDevice &device, char *report, ULONG length, bool includePressure = false)
{
    QVarLengthArray<USAGE, 16> active(device.usageCapacity);
    auto count = device.usageCapacity;
    const auto descriptor = device.descriptor();
    if (HidP_GetUsages(HidP_Input, Digitizer, 0, active.data(), &count, descriptor, report, length)
        != HIDP_STATUS_SUCCESS)
        return std::nullopt;

    const auto includes = [&](USAGE usage) {
        return std::find(active.cbegin(), active.cbegin() + count, usage) != active.cbegin() + count;
    };
    DigitizerSample sample;
    sample.tip = includes(TipSwitch);
    sample.inRange = device.hasInRange ? includes(InRange) || sample.tip : true;
    if (includePressure) {
        ULONG pressure = 0;
        if (HidP_GetUsageValue(HidP_Input, Digitizer, 0, TipPressure, &pressure, descriptor, report, length)
            == HIDP_STATUS_SUCCESS)
            sample.pressure = pressure;
        sample.eraser = includes(EraserSwitch);
        sample.barrel = includes(BarrelSwitch);
    }
    ULONG x = 0;
    ULONG y = 0;
    if (HidP_GetUsageValue(HidP_Input, Desktop, 0, PositionX, &x, descriptor, report, length) == HIDP_STATUS_SUCCESS
        && HidP_GetUsageValue(HidP_Input, Desktop, 0, PositionY, &y, descriptor, report, length) == HIDP_STATUS_SUCCESS) {
        sample.position = QPoint(static_cast<int>(x), static_cast<int>(y));
    }
    return sample;
}

bool penActivity(const std::optional<DigitizerSample> &before, const DigitizerSample &after)
{
    return after.inRange && (!before || !before->inRange || (after.tip && !before->tip)
        || (after.position && after.position != before->position));
}

bool mouseAction(WPARAM message)
{
    return message == WM_MOUSEMOVE || message == WM_MOUSEWHEEL || message == WM_MOUSEHWHEEL
        || message == WM_LBUTTONDOWN || message == WM_RBUTTONDOWN || message == WM_MBUTTONDOWN
        || message == WM_XBUTTONDOWN;
}

unsigned int mouseButton(WPARAM message, DWORD mouseData)
{
    switch (message) {
    case WM_LBUTTONDOWN:
    case WM_LBUTTONUP: return 1;
    case WM_RBUTTONDOWN:
    case WM_RBUTTONUP: return 2;
    case WM_MBUTTONDOWN:
    case WM_MBUTTONUP: return 4;
    case WM_XBUTTONDOWN:
    case WM_XBUTTONUP: return static_cast<unsigned int>(HIWORD(mouseData)) << 3;
    default: return 0;
    }
}

bool tabletMouseMessage(ULONG_PTR extraInfo)
{
    return (extraInfo & 0xFFFFFF00) == 0xFF515700;
}

bool contains(HWND window, POINT point)
{
    RECT bounds{};
    return window && GetWindowRect(window, &bounds) && PtInRect(&bounds, point);
}

bool hitsToolbar(HWND toolbar, POINT point)
{
    if (!contains(toolbar, point))
        return false;
    // The native hit test excludes the layered toolbar's transparent gaps.
    const auto target = WindowFromPoint(point);
    return target && (target == toolbar || IsChild(toolbar, target));
}

QRect pixelRect(const RECT &bounds)
{
    return {int(bounds.left), int(bounds.top), int(bounds.right - bounds.left), int(bounds.bottom - bounds.top)};
}

QRect penInputBounds(quintptr device, const QRect &canvas)
{
    RECT deviceBounds{}, displayBounds{};
    if (device && GetPointerDeviceRects(reinterpret_cast<HANDLE>(device), &deviceBounds, &displayBounds)) {
        const auto input = pixelRect(displayBounds).intersected(canvas);
        if (!input.isEmpty())
            return input;
    }
    return canvas;
}

} // namespace

struct DesktopPenSwitch::State {
    HHOOK mouseHook = nullptr;
    HWND toolbar = nullptr;
    HWND overlay = nullptr;
    Scene scene = Scene::DesktopAutomatic;
    HANDLE penDevice = nullptr;
    bool penSelected = false;
    bool rawRegistered = false;
    bool tipDown = false;
    bool penContact = false;
    bool penOnToolbar = false;
    bool cursorPending = false;
    bool mouseSwitched = false;
    unsigned int mouseButtons = 0;
    std::optional<DWORD> lastMouseTime;
    std::optional<QPoint> mousePosition;
    std::optional<QPoint> sharedPosition;
    std::optional<PenRangeMapping> penMapping;
    quintptr mappedPenDevice = 0;
    quint64 mouseSequence = 0;
    quint64 penMouseSequence = 0;
    std::optional<QPoint> cursorMove;
    DWORD cursorMoveTime = 0;
    std::optional<QPoint> nativePenPosition;
    DWORD nativePenTime = 0;
    quint32 nativePenSwitches = 0;
    bool syncScheduled = false;
    quint64 revision = 0;
    QHash<HANDLE, DigitizerDevice> devices;
};

thread_local DesktopPenSwitch *DesktopPenSwitch::installed_ = nullptr;

DesktopPenSwitch::DesktopPenSwitch(SwitchTool switchTool)
    : switchTool_(std::move(switchTool)), state_(std::make_unique<State>())
{
}

DesktopPenSwitch::~DesktopPenSwitch()
{
    stop();
}

bool DesktopPenSwitch::start(HWND toolbar, Scene scene)
{
    if (active()) {
        if (state_->toolbar == toolbar && state_->scene == scene)
            return true;
        stop();
    }
    state_->mouseHook = SetWindowsHookExW(WH_MOUSE_LL, &DesktopPenSwitch::observeMouse, GetModuleHandleW(nullptr), 0);
    if (!state_->mouseHook)
        return false;

    state_->scene = scene;
    state_->toolbar = toolbar;
    if (scene == Scene::DesktopAutomatic || rawDiagnostic_) {
        const bool registered = updateRawRegistration(true);
        if (!registered && rawDiagnostic_)
            rawDiagnostic_(QStringLiteral("后台数位器 Raw Input · 注册失败（%1）").arg(GetLastError()));
        if (!registered && scene == Scene::DesktopAutomatic) {
            stop();
            return false;
        }
    }
    POINT mouse{};
    if (GetPhysicalCursorPos(&mouse))
        state_->mousePosition = QPoint(mouse.x, mouse.y);
    installed_ = this;
    return true;
}

void DesktopPenSwitch::stop()
{
    ++state_->revision;
    if (installed_ == this)
        installed_ = nullptr;
    if (state_->mouseHook) {
        UnhookWindowsHookEx(state_->mouseHook);
        state_->mouseHook = nullptr;
    }
    updateRawRegistration(false);
    state_->rawRegistered = false;
    state_->toolbar = nullptr;
    state_->overlay = nullptr;
    state_->penDevice = nullptr;
    state_->penSelected = false;
    state_->tipDown = false;
    state_->penContact = false;
    state_->penOnToolbar = false;
    state_->cursorPending = false;
    state_->mouseSwitched = false;
    state_->mouseButtons = 0;
    state_->lastMouseTime.reset();
    state_->mousePosition.reset();
    state_->sharedPosition.reset();
    state_->penMapping.reset();
    state_->cursorMove.reset();
    state_->nativePenPosition.reset();
    state_->nativePenSwitches = 0;
    state_->devices.clear();
}

bool DesktopPenSwitch::active() const
{
    return state_->toolbar != nullptr;
}

bool DesktopPenSwitch::updateRawRegistration(bool wanted)
{
    if (state_->rawRegistered == wanted)
        return true;
    const DWORD flags = wanted ? RIDEV_INPUTSINK | RIDEV_DEVNOTIFY : RIDEV_REMOVE;
    const auto window = wanted ? state_->toolbar : nullptr;
    const RAWINPUTDEVICE digitizers[] = {{Digitizer, 0x01, flags, window}, {Digitizer, 0x02, flags, window}};
    if (!RegisterRawInputDevices(digitizers, 2, sizeof(RAWINPUTDEVICE)))
        return false;
    state_->rawRegistered = wanted;
    return true;
}

void DesktopPenSwitch::setRawDiagnostic(std::function<void(const QString &)> report)
{
    rawDiagnostic_ = std::move(report);
    if (active()) {
        const bool registered = updateRawRegistration(state_->scene == Scene::DesktopAutomatic || bool(rawDiagnostic_));
        if (!registered && rawDiagnostic_)
            rawDiagnostic_(QStringLiteral("后台数位器 Raw Input · 注册失败（%1）").arg(GetLastError()));
    }
}

void DesktopPenSwitch::setOverlay(HWND window, bool penSelected)
{
    if (!active())
        return;
    if (state_->overlay != window || state_->penSelected != penSelected) {
        ++state_->revision;
        state_->cursorPending = false;
        state_->mouseSwitched = false;
        state_->penContact = false;
        state_->nativePenSwitches = 0;
        state_->nativePenPosition.reset();
    }
    state_->overlay = window;
    state_->penSelected = penSelected;
}

void DesktopPenSwitch::receiveRawInput(HRAWINPUT handle)
{
    if (!active() || (state_->scene != Scene::DesktopAutomatic && !rawDiagnostic_))
        return;
    UINT size = 0;
    if (GetRawInputData(handle, RID_INPUT, nullptr, &size, sizeof(RAWINPUTHEADER)) == UINT(-1)
        || size < offsetof(RAWINPUT, data.hid.bRawData) || size > 1024 * 1024)
        return;
    QByteArray storage(size, Qt::Uninitialized);
    if (GetRawInputData(handle, RID_INPUT, storage.data(), &size, sizeof(RAWINPUTHEADER)) == UINT(-1))
        return;

    RAWINPUTHEADER header{};
    std::memcpy(&header, storage.constData(), sizeof(header));
    if (header.dwType != RIM_TYPEHID)
        return;
    auto it = state_->devices.find(header.hDevice);
    if (it == state_->devices.end())
        it = state_->devices.insert(header.hDevice, describeDigitizer(header.hDevice));
    auto &device = it.value();
    if (!device.valid)
        return;

    constexpr auto reportOffset = offsetof(RAWINPUT, data.hid.bRawData);
    DWORD reportSize = 0;
    DWORD reportCount = 0;
    std::memcpy(&reportSize, storage.constData() + offsetof(RAWINPUT, data.hid.dwSizeHid), sizeof(reportSize));
    std::memcpy(&reportCount, storage.constData() + offsetof(RAWINPUT, data.hid.dwCount), sizeof(reportCount));
    if (reportSize == 0 || reportCount > (size - reportOffset) / reportSize)
        return;

    for (DWORD i = 0; i < reportCount; ++i) {
        const auto sample = decode(device, storage.data() + reportOffset + size_t(i) * reportSize, reportSize,
                                   bool(rawDiagnostic_));
        if (!sample)
            continue;
        const auto before = std::exchange(device.previous, sample);
        if (rawDiagnostic_) {
            const auto now = GetTickCount();
            const bool pressureChanged = !before || (before->pressure.value_or(0) > 0) != (sample->pressure.value_or(0) > 0);
            if (pressureChanged || before->tip != sample->tip || before->barrel != sample->barrel
                || before->eraser != sample->eraser || before->inRange != sample->inRange
                || now - device.lastDiagnostic >= 250) {
                device.lastDiagnostic = now;
                rawDiagnostic_(QStringLiteral("后台数位器 Raw Input · 设备 0x%1 · 0D:42=%2 0D:44=%3 0D:45=%4 · 原始压力 %5")
                    .arg(reinterpret_cast<quintptr>(header.hDevice), 0, 16).arg(sample->tip).arg(sample->barrel).arg(sample->eraser)
                    .arg(sample->pressure ? QString::number(*sample->pressure) : QStringLiteral("无")));
            }
        }
        if (state_->scene != Scene::DesktopAutomatic)
            continue;
        const bool mouseJustUsed = state_->lastMouseTime && GetTickCount() - *state_->lastMouseTime < 100;
        if (penActivity(before, *sample) && (!state_->tipDown || state_->penDevice == header.hDevice)
            && !state_->mouseButtons && (sample->tip || !mouseJustUsed)) {
            state_->penDevice = header.hDevice;
            state_->tipDown = sample->tip;
            selectPen();
        }
        if (state_->penDevice != header.hDevice)
            continue;
        state_->tipDown = sample->tip;
        if (before && before->inRange && !sample->inRange) {
            state_->penContact = false;
            state_->nativePenSwitches = 0;
            selectCursor(PenReleaseDelayMs);
        }
    }
}

void DesktopPenSwitch::forgetDevice(HANDLE handle)
{
    state_->devices.remove(handle);
    if (state_->penDevice == handle) {
        state_->penDevice = nullptr;
        state_->tipDown = false;
        state_->penContact = false;
        state_->nativePenSwitches = 0;
        selectCursor(0);
    }
    if (state_->mappedPenDevice == reinterpret_cast<quintptr>(handle))
        state_->penMapping.reset();
}

std::optional<QPoint> DesktopPenSwitch::penOnToolbar(HWND toolbar, const PenSample &sample)
{
    if (!active() || state_->toolbar != toolbar)
        return std::nullopt;
    if (sample.phase == PenPhase::Cancel) {
        if (state_->penOnToolbar) {
            state_->penContact = false;
            state_->nativePenSwitches = 0;
        }
        return std::nullopt;
    }
    state_->penOnToolbar = true;
    state_->penContact = sample.phase == PenPhase::Down || sample.phase == PenPhase::Move;
    state_->nativePenPosition = sample.screenPixels.toPoint();
    state_->nativePenTime = GetTickCount();
    state_->nativePenSwitches = sample.signalsHeld;
    state_->penMouseSequence = state_->mouseSequence;
    return state_->penMapping ? mappedPenPosition(sample, true) : std::nullopt;
}

std::optional<QPoint> DesktopPenSwitch::penPosition(const PenSample &sample)
{
    return mappedPenPosition(sample, false);
}

std::optional<QPoint> DesktopPenSwitch::mappedPenPosition(const PenSample &sample, bool onToolbar)
{
    if (sample.phase == PenPhase::Cancel) {
        state_->penContact = false;
        state_->nativePenSwitches = 0;
        return std::nullopt;
    }
    RECT bounds{};
    if (!active() || !state_->penSelected || state_->mouseSwitched || !state_->overlay
        || !GetWindowRect(state_->overlay, &bounds) || IsRectEmpty(&bounds)
        || QApplication::activePopupWidget() || QApplication::activeModalWidget())
        return std::nullopt;

    state_->penOnToolbar = onToolbar;
    state_->penContact = sample.phase == PenPhase::Down || sample.phase == PenPhase::Move;
    const auto physicalPosition = sample.screenPixels.toPoint();
    state_->nativePenPosition = physicalPosition;
    state_->nativePenTime = GetTickCount();
    state_->nativePenSwitches = sample.signalsHeld;
    if (!state_->sharedPosition) {
        const auto mouse = state_->mousePosition.value_or(physicalPosition);
        const POINT point{mouse.x(), mouse.y()};
        state_->sharedPosition = PtInRect(&bounds, point) && !hitsToolbar(state_->toolbar, point)
            ? mouse : physicalPosition;
    }

    const auto canvas = pixelRect(bounds);
    // Windows can assign a new pointer ID when the same pen leaves and re-enters range.
    // Only a real mouse handoff or a new device/canvas should start a new mapping.
    if (!state_->penMapping || state_->mappedPenDevice != sample.device || state_->penMapping->canvas() != canvas) {
        state_->penMapping.emplace(penInputBounds(sample.device, canvas), canvas, physicalPosition, *state_->sharedPosition);
    }
    const auto next = state_->penMapping->map(physicalPosition);
    state_->mappedPenDevice = sample.device;
    state_->sharedPosition = next;
    state_->penMouseSequence = state_->mouseSequence;

    if (!state_->syncScheduled && !onToolbar && !state_->penContact && !state_->nativePenSwitches) {
        state_->syncScheduled = true;
        QTimer::singleShot(sample.phase == PenPhase::Up ? 0 : CursorSyncIntervalMs, this, [this] {
            state_->syncScheduled = false;
            syncCursor();
        });
    }
    return next;
}

void DesktopPenSwitch::syncCursor()
{
    if (!active() || !state_->penSelected || !state_->sharedPosition || state_->mouseSwitched
        || state_->mouseButtons || state_->mouseSequence != state_->penMouseSequence
        || state_->penContact || state_->nativePenSwitches || state_->penOnToolbar
        || QApplication::activePopupWidget() || QApplication::activeModalWidget())
        return;
    if (state_->scene == Scene::Whiteboard) {
        const auto foreground = GetForegroundWindow();
        if (!foreground || GetAncestor(foreground, GA_ROOTOWNER) != GetAncestor(state_->overlay, GA_ROOTOWNER))
            return;
    }

    // Update only the cursor location. Windows still delivers every real mouse event to its target.
    const auto position = *state_->sharedPosition;
    const POINT target{position.x(), position.y()};
    if (!contains(state_->overlay, target) || hitsToolbar(state_->toolbar, target))
        return;
    POINT current{};
    if (!GetPhysicalCursorPos(&current) || hitsToolbar(state_->toolbar, current))
        return;
    if (current.x != target.x || current.y != target.y) {
        state_->cursorMove = position;
        state_->cursorMoveTime = GetTickCount();
        if (!SetPhysicalCursorPos(target.x, target.y)) {
            state_->cursorMove.reset();
            return;
        }
    }
    state_->mousePosition = position;
}

LRESULT CALLBACK DesktopPenSwitch::observeMouse(int code, WPARAM type, LPARAM data)
{
    if (code == HC_ACTION && installed_ && data)
        installed_->mouseActivity(type, *reinterpret_cast<const MSLLHOOKSTRUCT *>(data));
    return CallNextHookEx(nullptr, code, type, data);
}

void DesktopPenSwitch::mouseActivity(WPARAM type, const MSLLHOOKSTRUCT &event)
{
    if (tabletMouseMessage(event.dwExtraInfo) || (event.flags & LLMHF_INJECTED))
        return;
    const QPoint position(event.pt.x, event.pt.y);
    if (type == WM_MOUSEMOVE && state_->cursorMove == position
        && GetTickCount() - state_->cursorMoveTime < CursorMoveEchoMs)
        return;
    const auto penAge = GetTickCount() - state_->nativePenTime;
    // A driver can tag the compatibility right release differently from its press.
    if (type == WM_RBUTTONDOWN && state_->nativePenSwitches && penAge < NativePenActivityMs)
        return;
    // Some pen drivers also move the Windows mouse cursor without the usual pen signature.
    // Ignore that echo for device switching while still forwarding the native event unchanged.
    if (type == WM_MOUSEMOVE && state_->nativePenPosition && penAge < PenMouseEchoMs
        && (*state_->nativePenPosition - position).manhattanLength() <= 2)
        return;
    const auto button = mouseButton(type, event.mouseData);
    if (button) {
        if (mouseAction(type))
            state_->mouseButtons |= button;
        else
            state_->mouseButtons &= ~button;
    }
    if (!mouseAction(type))
        return;
    ++state_->mouseSequence;
    state_->mousePosition = position;
    if (QApplication::activePopupWidget() || QApplication::activeModalWidget()
        || !contains(state_->overlay, event.pt))
        return;
    const bool penActive = (state_->penContact || state_->nativePenSwitches)
        && penAge < NativePenActivityMs;
    const bool overToolbar = hitsToolbar(state_->toolbar, event.pt);
    if (overToolbar && !penActive && mouseOnToolbar) {
        const auto sequence = state_->mouseSequence;
        QTimer::singleShot(0, this, [this, sequence] {
            if (active() && state_->mouseSequence == sequence && state_->penMouseSequence != sequence && mouseOnToolbar)
                mouseOnToolbar();
        });
    }
    if (state_->scene != Scene::DesktopAutomatic) {
        if (state_->sharedPosition && !penActive) {
            state_->sharedPosition.reset();
            state_->penMapping.reset();
            const auto revision = state_->revision;
            QTimer::singleShot(0, this, [this, revision] {
                if (active() && state_->revision == revision && !state_->sharedPosition)
                    switchTool_(false);
            });
        }
        return;
    }
    if (overToolbar)
        return;
    state_->lastMouseTime = GetTickCount();
    if (state_->tipDown || penActive)
        return;
    state_->sharedPosition.reset();
    state_->penMapping.reset();
    if (!state_->penSelected)
        return;
    if (!state_->mouseSwitched) {
        state_->mouseSwitched = true;
        const auto style = GetWindowLongPtrW(state_->overlay, GWL_EXSTYLE);
        if (!(style & WS_EX_TRANSPARENT))
            SetWindowLongPtrW(state_->overlay, GWL_EXSTYLE, style | WS_EX_TRANSPARENT);
        // Complete Qt's state transition after the native hook has returned.
        selectCursor(0);
    }
}

void DesktopPenSwitch::selectCursor(DWORD deferMs)
{
    if (!state_->penSelected || (state_->cursorPending && !state_->mouseSwitched))
        return;
    state_->cursorPending = true;
    const auto revision = ++state_->revision;
    QTimer::singleShot(static_cast<int>(deferMs), this, [this, revision] {
        if (!active() || state_->revision != revision)
            return;
        state_->cursorPending = false;
        const bool fromMouse = std::exchange(state_->mouseSwitched, false);
        if (state_->penSelected && (fromMouse || !state_->tipDown)) {
            if (!fromMouse)
                syncCursor();
            switchTool_(false);
        }
    });
}

void DesktopPenSwitch::selectPen()
{
    if (state_->mouseSwitched || QApplication::activePopupWidget() || QApplication::activeModalWidget())
        return;
    if (state_->cursorPending) {
        ++state_->revision;
        state_->cursorPending = false;
    }
    if (!state_->penSelected)
        switchTool_(true);
}

} // namespace canvasfabric
