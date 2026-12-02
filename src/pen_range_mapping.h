#pragma once

#include <QPoint>
#include <QRect>

#include <algorithm>

namespace canvasfabric {

// Match both edges of each axis while keeping the first pen point at the mouse handoff.
class PenRangeMapping {
public:
    PenRangeMapping(QRect input, QRect canvas, QPoint penAnchor, QPoint sharedAnchor)
        : input_(input), canvas_(canvas),
          x_{std::clamp(penAnchor.x(), input.left(), input.right()),
             std::clamp(sharedAnchor.x(), canvas.left(), canvas.right())},
          y_{std::clamp(penAnchor.y(), input.top(), input.bottom()),
             std::clamp(sharedAnchor.y(), canvas.top(), canvas.bottom())}
    {
    }

    QRect canvas() const { return canvas_; }

    QPoint map(QPoint point)
    {
        return {
            x_.map(point.x(), input_.left(), input_.right(), canvas_.left(), canvas_.right()),
            y_.map(point.y(), input_.top(), input_.bottom(), canvas_.top(), canvas_.bottom())
        };
    }

private:
    struct Axis {
        int inputAnchor;
        int canvasAnchor;

        int map(int value, int inputMin, int inputMax, int canvasMin, int canvasMax)
        {
            const int input = std::clamp(value, inputMin, inputMax);
            if (input == inputAnchor)
                return canvasAnchor;

            const int inputEdge = input < inputAnchor ? inputMin : inputMax;
            const int canvasEdge = input < inputAnchor ? canvasMin : canvasMax;
            const qreal fraction = qreal(input - inputAnchor) / (inputEdge - inputAnchor);
            const int span = std::abs(canvasEdge - canvasAnchor);
            const qreal normalRate = qreal(canvasMax - canvasMin) / (inputMax - inputMin);
            const qreal normalSpan = normalRate * std::abs(inputEdge - inputAnchor);
            // Match the normal speed on both sides of the handoff, then ease toward the edge.
            const qreal adjusted = span > 0
                ? normalSpan * fraction / (span * (1 - fraction) + normalSpan * fraction) : 0;
            const int canvas = canvasAnchor + qRound(adjusted * (canvasEdge - canvasAnchor));
            if (inputAnchor == inputMin || inputAnchor == inputMax) {
                // A handoff can land on the very edge of the tablet. Re-anchor on
                // the first inward movement so returning to that edge can reach it.
                inputAnchor = input;
                canvasAnchor = canvas;
            }
            return canvas;
        }
    };

    QRect input_;
    QRect canvas_;
    Axis x_;
    Axis y_;
};

} // namespace canvasfabric
