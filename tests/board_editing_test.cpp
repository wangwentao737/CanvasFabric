#include "../src/board_canvas.h"

#include <QApplication>
#include <QDebug>
#include <QTest>

#include <initializer_list>

namespace {

using namespace canvasfabric;

void drag(BoardCanvas &canvas, QPoint start, std::initializer_list<QPoint> middle, QPoint end)
{
    QTest::mousePress(&canvas, Qt::LeftButton, {}, start);
    for (const auto point : middle)
        QTest::mouseMove(&canvas, point);
    QTest::mouseRelease(&canvas, Qt::LeftButton, {}, end);
}

bool lassoExcludesInkOutsideItsOutline(PenInput &pen)
{
    BoardCanvas canvas(pen);
    canvas.resize(800, 450);
    canvas.show();
    QCoreApplication::processEvents();

    QTest::mouseClick(&canvas, Qt::LeftButton, {}, QPoint(180, 170));
    QTest::mouseClick(&canvas, Qt::LeftButton, {}, QPoint(310, 250));
    if (canvas.page().objects.size() != 2)
        return false;
    const auto outside = canvas.page().objects.last().id;

    canvas.setTool(Tool::Lasso);
    drag(canvas, QPoint(125, 120), {{360, 120}, {125, 300}}, QPoint(125, 120));
    if (!canvas.hasSelection())
        return false;

    canvas.deleteSelection();
    return canvas.page().objects.size() == 1 && canvas.page().objects.first().id == outside;
}

bool localEraserKeepsBothEndsAndUndoesInOneStep(PenInput &pen)
{
    BoardCanvas canvas(pen);
    canvas.resize(800, 450);
    canvas.show();
    QCoreApplication::processEvents();

    drag(canvas, QPoint(120, 170), {{210, 170}, {310, 170}}, QPoint(410, 170));
    if (canvas.page().objects.size() != 1)
        return false;
    const auto original = canvas.page().objects.first();

    canvas.setTool(Tool::PointEraser);
    const auto inkAtCrossing = [&] {
        const auto pixmap = canvas.grab();
        const auto point = (QPointF(265, 170) * pixmap.devicePixelRatio()).toPoint();
        return pixmap.toImage().pixelColor(point) != canvas.page().background;
    };
    if (!inkAtCrossing())
        return false;
    QTest::mousePress(&canvas, Qt::LeftButton, {}, QPoint(265, 135));
    QTest::mouseMove(&canvas, QPoint(265, 185));
    if (inkAtCrossing() || canvas.page().objects.size() != 1)
        return false;
    QTest::keyClick(&canvas, Qt::Key_Escape);
    QTest::mouseRelease(&canvas, Qt::LeftButton, {}, QPoint(265, 185));
    if (!inkAtCrossing() || canvas.page().objects.first().id != original.id)
        return false;

    drag(canvas, QPoint(265, 135), {{265, 165}, {265, 180}}, QPoint(265, 205));
    const auto pieces = canvas.page().objects;
    if (pieces.size() != 2 || pieces.first().points.first().position != original.points.first().position
        || pieces.last().points.last().position != original.points.last().position
        || pieces.first().outline().boundingRect().right() >= pieces.last().outline().boundingRect().left()) {
        return false;
    }

    canvas.undo();
    const auto restored = canvas.page().objects;
    return restored.size() == 1 && restored.first().id == original.id
        && restored.first().outline() == original.outline();
}

} // namespace

int main(int argc, char **argv)
{
    QApplication app(argc, argv);
    PenInput pen;
    const bool lassoPassed = lassoExcludesInkOutsideItsOutline(pen);
    const bool eraserPassed = localEraserKeepsBothEndsAndUndoesInOneStep(pen);
    if (!lassoPassed)
        qCritical("Lasso selection included the surrounding rectangle or failed to select the enclosed ink.");
    if (!eraserPassed)
        qCritical("Local eraser removed untouched ink or could not restore the stroke in one undo.");
    return lassoPassed && eraserPassed ? 0 : 1;
}
