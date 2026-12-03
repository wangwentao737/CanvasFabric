#pragma once

#include <QObject>
#include <QPoint>
#include <QString>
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
    void setRawDiagnostic(std::function<void(const QString &)> report);
    void receiveRawInput(HRAWINPUT handle);
    void forgetDevice(HANDLE handle);
    std::optional<QPoint> penOnToolbar(HWND toolbar, const PenSample &sample);
    std::function<void()> mouseOnToolbar;
    std::optional<QPoint> penPosition(const PenSample &sample);

private:
    struct State;
    static thread_local DesktopPenSwitch *installed_;
    static LRESULT CALLBACK observeMouse(int code, WPARAM type, LPARAM data);
    void mouseActivity(WPARAM type, const MSLLHOOKSTRUCT &event);
    void selectCursor(DWORD deferMs);
    void selectPen();
    void syncCursor();
    bool updateRawRegistration(bool wanted);
    std::optional<QPoint> mappedPenPosition(const PenSample &sample, bool onToolbar);

    SwitchTool switchTool_;
    std::function<void(const QString &)> rawDiagnostic_;
    std::unique_ptr<State> state_;
};

} // namespace canvasfabric
