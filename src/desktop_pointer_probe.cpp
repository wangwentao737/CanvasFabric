#include "desktop_pointer_probe.h"

#include <utility>

namespace canvasfabric {
namespace {

const char *mouseAction(WPARAM type)
{
    switch (type) {
    case WM_MOUSEMOVE: return "移动";
    case WM_LBUTTONDOWN: return "左键按下";
    case WM_LBUTTONUP: return "左键释放";
    case WM_RBUTTONDOWN: return "右键按下";
    case WM_RBUTTONUP: return "右键释放";
    case WM_MBUTTONDOWN: return "中键按下";
    case WM_MBUTTONUP: return "中键释放";
    case WM_XBUTTONDOWN: return "扩展键按下";
    case WM_XBUTTONUP: return "扩展键释放";
    case WM_MOUSEWHEEL: return "纵向滚动";
    case WM_MOUSEHWHEEL: return "横向滚动";
    default: return nullptr;
    }
}

} // namespace

thread_local DesktopPointerProbe *DesktopPointerProbe::current_ = nullptr;

DesktopPointerProbe::DesktopPointerProbe(std::function<void(const QString &)> report)
    : report_(std::move(report))
{
}

DesktopPointerProbe::~DesktopPointerProbe()
{
    stop();
}

bool DesktopPointerProbe::start(HWND receiver, QRect monitorPixels, QRect panelPixels)
{
    stop();
    updateArea(monitorPixels, panelPixels);
    lastMove_ = 0;
    lastSource_.clear();
    lastRawReport_.clear();
    current_ = this;
    hook_ = SetWindowsHookExW(WH_MOUSE_LL, &DesktopPointerProbe::observeMouse, GetModuleHandleW(nullptr), 0);
    const auto hookError = hook_ ? ERROR_SUCCESS : GetLastError();
    RAWINPUTDEVICE digitizers[] = {
        {0x0d, 0x01, RIDEV_INPUTSINK, receiver},
        {0x0d, 0x02, RIDEV_INPUTSINK, receiver}
    };
    rawRegistered_ = RegisterRawInputDevices(digitizers, 2, sizeof(RAWINPUTDEVICE)) != FALSE;
    const auto rawError = rawRegistered_ ? ERROR_SUCCESS : GetLastError();
    if (!hook_)
        report_(QStringLiteral("兼容鼠标消息观察启动失败，Win32 错误 %1。").arg(hookError));
    if (!rawRegistered_)
        report_(QStringLiteral("后台 Raw Input 注册失败，Win32 错误 %1。").arg(rawError));
    return active();
}

void DesktopPointerProbe::updateArea(QRect monitorPixels, QRect panelPixels)
{
    monitorPixels_ = monitorPixels;
    panelPixels_ = panelPixels;
}

void DesktopPointerProbe::stop()
{
    ++session_;
    if (hook_) {
        UnhookWindowsHookEx(hook_);
        hook_ = nullptr;
    }
    if (current_ == this)
        current_ = nullptr;
    if (rawRegistered_) {
        RAWINPUTDEVICE digitizers[] = {
            {0x0d, 0x01, RIDEV_REMOVE, nullptr},
            {0x0d, 0x02, RIDEV_REMOVE, nullptr}
        };
        RegisterRawInputDevices(digitizers, 2, sizeof(RAWINPUTDEVICE));
        rawRegistered_ = false;
    }
}

bool DesktopPointerProbe::active() const
{
    return hook_ || rawRegistered_;
}

LRESULT CALLBACK DesktopPointerProbe::observeMouse(int code, WPARAM type, LPARAM data)
{
    if (code == HC_ACTION && current_ && data)
        current_->observe(type, *reinterpret_cast<const MSLLHOOKSTRUCT *>(data));
    return CallNextHookEx(nullptr, code, type, data);
}

void DesktopPointerProbe::observe(WPARAM type, const MSLLHOOKSTRUCT &event)
{
    const QPoint position(event.pt.x, event.pt.y);
    const auto *action = mouseAction(type);
    if (!action || !monitorPixels_.contains(position) || panelPixels_.contains(position))
        return;

    constexpr ULONG_PTR signature = 0xFF515700;
    constexpr ULONG_PTR signatureMask = 0xFFFFFF00;
    constexpr ULONG_PTR touchBit = 0x80;
    const auto source = (event.dwExtraInfo & signatureMask) == signature
        ? (event.dwExtraInfo & touchBit ? QStringLiteral("触摸标记") : QStringLiteral("数位笔标记"))
        : QStringLiteral("无数位笔标记");
    if (type == WM_MOUSEMOVE && source == lastSource_ && event.time - lastMove_ < 250)
        return;
    if (type == WM_MOUSEMOVE)
        lastMove_ = event.time;
    lastSource_ = source;
    post(QStringLiteral("兼容鼠标消息 · %1 · %2%3")
             .arg(source, QString::fromUtf8(action),
                  event.flags & LLMHF_INJECTED ? QStringLiteral(" · 系统标记为注入") : QString{}));
}

void DesktopPointerProbe::observeRawInput(HRAWINPUT input)
{
    if (!rawRegistered_)
        return;
    RAWINPUTHEADER header{};
    UINT size = sizeof(header);
    if (GetRawInputData(input, RID_HEADER, &header, &size, sizeof(header)) == UINT(-1)
        || header.dwType != RIM_TYPEHID)
        return;
    const auto device = reinterpret_cast<quintptr>(header.hDevice);
    const DWORD now = GetTickCount();
    if (lastRawReport_.contains(device) && now - lastRawReport_.value(device) < 250)
        return;
    lastRawReport_.insert(device, now);
    post(QStringLiteral("后台数位器 Raw Input · 设备 0x%1").arg(device, 0, 16));
}

void DesktopPointerProbe::post(QString text)
{
    const auto session = session_;
    QMetaObject::invokeMethod(this, [this, session, text = std::move(text)] {
        if (active() && session == session_)
            report_(text);
    }, Qt::QueuedConnection);
}

} // namespace canvasfabric
