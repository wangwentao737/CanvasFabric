#pragma once

#include <QAbstractNativeEventFilter>
#include <QHash>
#include <QPointF>
#include <QPointer>
#include <QString>
#include <QWidget>

#include <functional>
#include <memory>
#include <optional>
#include <utility>

namespace canvasfabric {

enum class PenPhase { Hover, Down, Move, Up, Cancel };

enum PenSignal : quint32 {
    Barrel = 1u << 0,
    Eraser = 1u << 1,
    Button4 = 1u << 2,
    Button5 = 1u << 3
};

struct PenSample {
    PenPhase phase = PenPhase::Hover;
    quintptr device = 0;
    QString deviceKey;
    QString deviceName;
    quint32 pointer = 0;
    QPointF screenPixels;
    QPointF local;
    quint32 timeMs = 0;
    std::optional<qreal> pressure;
    std::optional<qreal> rawPressure;
    quint32 signalsHeld = 0;
    quint32 nativePenFlags = 0;
    quint32 nativeButtonChange = 0;
    bool historical = false;
};

QString penSignalName(quint32 signal);
QString penSignalList(quint32 mask);
QPointF localPenPosition(const QWidget &widget, QPointF screenPixels);
int comparePenFrames(quint64 performance, quint32 frame, quint64 previousPerformance, quint32 previousFrame);

class PenInput final : public QAbstractNativeEventFilter {
public:
    using Handler = std::function<void(const PenSample &)>;
    using DiagnosticHandler = std::function<void(const QString &)>;

    PenInput();
    ~PenInput() override;

    void attach(QWidget &surface, Handler handler, DiagnosticHandler diagnostic = {}, bool drawOwnCursor = false,
                std::function<void()> dismissPopupOnExternalPenPress = {});
    void detach(QWidget &surface);
    void setDiagnosticHandler(DiagnosticHandler handler);
    bool diagnosticsEnabled() const { return bool(diagnostic_); }
    void recordCanvasDiagnostic(const QString &line) const;
    bool nativeEventFilter(const QByteArray &eventType, void *message, qintptr *result) override;

private:
    friend class PenFilterTest;

    struct Target {
        QPointer<QWidget> surface;
        Handler handler;
        DiagnosticHandler diagnostic;
        std::function<void()> dismissPopupOnExternalPenPress;
        bool suppressRightRelease = false;
    };

    struct PointerState {
        quintptr window = 0;
        PenSample sample;
        std::optional<quint32> frameId;
        quint64 performanceCount = 0;
        quint32 receivedAt = 0;
        bool contact = false;
    };

    void cancelWindow(quintptr window);

    struct NativePointerData;
    std::unique_ptr<NativePointerData> nativeData_;
    DiagnosticHandler diagnostic_;
    QHash<quintptr, Target> targets_;
    QHash<quint32, PointerState> pointers_;
    QHash<quintptr, std::pair<QString, QString>> devices_;
};

} // namespace canvasfabric
