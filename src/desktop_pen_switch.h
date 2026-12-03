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
struct DigitizerSample;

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
    void penOnToolbar(HWND toolbar, const PenSample &sample);
    std::function<void()> mouseOnToolbar;
    void penPosition(const PenSample &sample);

private:
    struct State;
    static thread_local DesktopPenSwitch *installed_;
    static LRESULT CALLBACK observeMouse(int code, WPARAM type, LPARAM data);
    void mouseActivity(WPARAM type, const MSLLHOOKSTRUCT &event);
    void selectCursor(DWORD deferMs);
    void selectPen(bool penButtonActive = false);
    void syncCursor();
    bool updateRawRegistration(bool wanted);
    void trackPenPosition(const PenSample &sample);
    void handleDigitizerSample(HANDLE device, const DigitizerSample &sample, const DigitizerSample *before);

    SwitchTool switchTool_;
    std::function<void(const QString &)> rawDiagnostic_;
    std::unique_ptr<State> state_;
};

} // namespace canvasfabric
