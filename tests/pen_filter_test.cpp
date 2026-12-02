#include "../src/pen_input.h"

#include <QApplication>

#include <windows.h>

namespace canvasfabric {

class PenFilterTest {
public:
    static bool suppressesSideKeyRightClick(PenInput &filter, QWidget &surface)
    {
        const auto window = surface.winId();
        auto &pointer = filter.pointers_[25];
        pointer.window = window;
        pointer.sample.signalsHeld = Eraser;
        pointer.receivedAt = GetTickCount();

        MSG message{};
        message.hwnd = reinterpret_cast<HWND>(window);
        message.message = WM_RBUTTONDOWN;
        qintptr result = 1;
        const bool sidePress = filter.nativeEventFilter("windows_generic_MSG", &message, &result) && result == 0;

        pointer.sample.signalsHeld = 0;
        message.message = WM_RBUTTONUP;
        result = 1;
        const bool sideRelease = filter.nativeEventFilter("windows_generic_MSG", &message, &result) && result == 0;

        message.message = WM_RBUTTONDOWN;
        SetMessageExtraInfo(0xFF515700);
        const bool markedPress = filter.nativeEventFilter("windows_generic_MSG", &message, nullptr);
        SetMessageExtraInfo(0);
        message.message = WM_RBUTTONUP;
        const bool unmarkedRelease = filter.nativeEventFilter("windows_generic_MSG", &message, nullptr);

        message.message = WM_RBUTTONDOWN;
        const bool mousePress = !filter.nativeEventFilter("windows_generic_MSG", &message, nullptr);
        message.message = WM_RBUTTONUP;
        const bool mouseRelease = !filter.nativeEventFilter("windows_generic_MSG", &message, nullptr);
        return sidePress && sideRelease && markedPress && unmarkedRelease && mousePress && mouseRelease;
    }
};

} // namespace canvasfabric

int main(int argc, char *argv[])
{
    QApplication app(argc, argv);
    QWidget surface;
    canvasfabric::PenInput filter;
    filter.attach(surface, [](const canvasfabric::PenSample &) {});

    MSG message{};
    message.hwnd = reinterpret_cast<HWND>(surface.winId());
    message.message = WM_LBUTTONDOWN;

    const auto previous = SetMessageExtraInfo(0);
    const bool realMousePassed = !filter.nativeEventFilter("windows_generic_MSG", &message, nullptr);
    SetMessageExtraInfo(0xFF515700);
    const bool queuedPenMouseConsumed = filter.nativeEventFilter("windows_generic_MSG", &message, nullptr);
    qintptr result = 1;
    const bool dispatchedPenMouseConsumed = filter.nativeEventFilter("windows_generic_MSG", &message, &result);
    SetMessageExtraInfo(0);
    const bool sideRightPassed = canvasfabric::PenFilterTest::suppressesSideKeyRightClick(filter, surface);
    SetMessageExtraInfo(previous);

    const bool frameOrderPassed = canvasfabric::comparePenFrames(100, 202, 110, 200) < 0
        && canvasfabric::comparePenFrames(0, 199, 110, 200) < 0
        && canvasfabric::comparePenFrames(0, 1, 0, 0xffffffffu) > 0
        && canvasfabric::comparePenFrames(100, 200, 100, 200) == 0;

    return realMousePassed && queuedPenMouseConsumed && dispatchedPenMouseConsumed && result == 0 && frameOrderPassed
        && sideRightPassed
        ? 0 : 1;
}
