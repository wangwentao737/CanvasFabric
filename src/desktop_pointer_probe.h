#pragma once

#include <QHash>
#include <QObject>
#include <QRect>
#include <QString>

#include <functional>
#include <windows.h>

namespace canvasfabric {

class DesktopPointerProbe final : public QObject {
public:
    explicit DesktopPointerProbe(std::function<void(const QString &)> report);
    ~DesktopPointerProbe() override;

    bool start(HWND receiver, QRect monitorPixels, QRect panelPixels);
    void updateArea(QRect monitorPixels, QRect panelPixels);
    void stop();
    bool active() const;
    void observeRawInput(HRAWINPUT input);

private:
    static LRESULT CALLBACK observeMouse(int code, WPARAM type, LPARAM data);
    void observe(WPARAM type, const MSLLHOOKSTRUCT &event);
    void post(QString text);

    static thread_local DesktopPointerProbe *current_;
    std::function<void(const QString &)> report_;
    HHOOK hook_ = nullptr;
    bool rawRegistered_ = false;
    QRect monitorPixels_;
    QRect panelPixels_;
    QHash<quintptr, DWORD> lastRawReport_;
    DWORD lastMove_ = 0;
    QString lastSource_;
    quint64 session_ = 0;
};

} // namespace canvasfabric
