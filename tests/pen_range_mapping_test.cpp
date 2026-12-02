#include "../src/pen_range_mapping.h"

#include <iostream>

int main()
{
    using canvasfabric::PenRangeMapping;

    const QRect tablet(-1280, 240, 1281, 801);
    const QRect canvas(100, -200, 1601, 1201);
    const QPoint penAnchor(-520, 840);
    const QPoint mouseAnchor(380, 60);
    PenRangeMapping mapping(tablet, canvas, penAnchor, mouseAnchor);
    if (mapping.map(penAnchor) != mouseAnchor) {
        std::cerr << "The pen did not start at the mouse handoff.\n";
        return 1;
    }
    if (mapping.map(tablet.topLeft()) != canvas.topLeft()
        || mapping.map(tablet.bottomRight()) != canvas.bottomRight()
        || mapping.map(QPoint(tablet.left(), penAnchor.y())) != QPoint(canvas.left(), mouseAnchor.y())
        || mapping.map(QPoint(penAnchor.x(), tablet.bottom())) != QPoint(mouseAnchor.x(), canvas.bottom())) {
        std::cerr << "The handoff left at least one edge unreachable.\n";
        return 2;
    }
    const QPoint smallStep(12, 12);
    const auto approach = mouseAnchor - mapping.map(penAnchor - smallStep);
    const auto departure = mapping.map(penAnchor + smallStep) - mouseAnchor;
    if (approach.x() <= 0 || approach.y() <= 0 || departure.x() <= 0 || departure.y() <= 0
        || std::abs(approach.x() - departure.x()) > 2 || std::abs(approach.y() - departure.y()) > 2) {
        std::cerr << "An even pen movement changed cursor speed abruptly across the handoff point.\n";
        return 3;
    }

    PenRangeMapping edgeHandoff(tablet, canvas, tablet.bottomRight(), mouseAnchor);
    const QPoint inward = tablet.bottomRight() - QPoint(40, 30);
    const auto towardInterior = edgeHandoff.map(tablet.bottomRight()) == mouseAnchor
        && edgeHandoff.map(inward).y() < mouseAnchor.y();
    if (!towardInterior || edgeHandoff.map(tablet.bottomRight()) != canvas.bottomRight()
        || edgeHandoff.map(inward).y() >= canvas.bottom()) {
        std::cerr << "Reversing a pen that began on the tablet edge did not restore edge access.\n";
        return 4;
    }
    return 0;
}
