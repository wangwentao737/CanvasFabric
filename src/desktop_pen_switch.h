#pragma once

#include <QObject>
#include <QPoint>
#include <memory>
#include <functional>
#include <optional>
#include <windows.h>

namespace canvasfabric {

struct PenSample;

class DesktopPenSwitch final : public QObject {
public:
    using SwitchTool = std::function<void(bool pen)>;
    enum class Scene { Whiteboard, DesktopManual, DesktopAutomatic };

    explicit DesktopPenSwitch(SwitchTool switchTool);
    ~DesktopPenSwitch() override;

    bool start(HWND toolbar, Scene scene = Scene::DesktopAutomatic);
    void stop();
    bool active() const;
    void setOverlay(HWND window, bool penSelected);
    void receiveRawInput(HRAWINPUT handle);
    void forgetDevice(HANDLE handle);
    void penOnToolbar(HWND toolbar, const PenSample &sample);
    std::optional<QPoint> penPosition(const PenSample &sample);

private:
    struct State;
    static thread_local DesktopPenSwitch *installed_;
    static LRESULT CALLBACK observeMouse(int code, WPARAM type, LPARAM data);
    void mouseActivity(WPARAM type, const MSLLHOOKSTRUCT &event);
    void selectCursor(DWORD deferMs);
    void selectPen();
    void syncCursor();

    SwitchTool switchTool_;
    std::unique_ptr<State> state_;
};

} // namespace canvasfabric
