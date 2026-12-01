#include "../src/pen_input.h"

#include <QApplication>

#include <windows.h>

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
    SetMessageExtraInfo(previous);

    return realMousePassed && queuedPenMouseConsumed && dispatchedPenMouseConsumed && result == 0 ? 0 : 1;
}
