#include "../src/board_canvas.h"
#include "../src/board_export.h"

#include <QApplication>
#include <QDebug>
#include <QTemporaryDir>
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

bool wholeEraserRemovesOnlyHitObjects(PenInput &pen)
{
    BoardCanvas canvas(pen);
    canvas.resize(800, 450);
    canvas.show();
    QCoreApplication::processEvents();

    drag(canvas, QPoint(100, 155), {{180, 155}, {300, 155}}, QPoint(440, 155));
    drag(canvas, QPoint(110, 250), {{185, 240}}, QPoint(430, 240));
    const auto before = canvas.page().objects;
    if (before.size() != 2)
        return false;

    canvas.setTool(Tool::WholeEraser);
    drag(canvas, QPoint(255, 115), {{255, 148}, {255, 170}}, QPoint(255, 190));
    const auto &remaining = canvas.page().objects;
    if (remaining.size() != 1 || remaining.first().id != before.last().id
        || remaining.first().outline() != before.last().outline())
        return false;
    canvas.undo();
    const auto &restored = canvas.page().objects;
    return restored.size() == 2 && restored.first().id == before.first().id
        && restored.first().outline() == before.first().outline()
        && restored.last().id == before.last().id;
}

bool eraseCacheMatchesReopenedProjectAndPng(PenInput &pen)
{
    BoardCanvas canvas(pen);
    canvas.resize(640, 360);
    BoardDocument initial;
    auto &page = initial.pages.first();
    page.size = canvas.size();
    page.background = QColor(32, 42, 57);

    BoardObject red;
    red.color = QColor(250, 65, 49, 152);
    red.brush = {9, 33, 1.3};
    red.points = {{QPointF(70, 160), .2}, {QPointF(315, 160), .9}, {QPointF(570, 160), .45}};
    BoardObject blue;
    blue.color = QColor(65, 152, 238, 190);
    blue.points = {{QPointF(90, 188), .5}, {QPointF(550, 139), .6}};
    BoardObject shape;
    shape.kind = ObjectKind::Rectangle;
    shape.color = QColor(98, 219, 156);
    shape.brush = {8, 8, 1};
    shape.points = {{QPointF(410, 226), {}}, {QPointF(570, 285), {}}};
    page.objects = {red, blue, shape};
    const auto background = page.background;
    canvas.setDocument(std::move(initial));
    canvas.show();
    QCoreApplication::processEvents();
    const auto before = canvas.grab().toImage();

    canvas.setTool(Tool::PointEraser);
    drag(canvas, QPoint(315, 110), {{315, 150}, {315, 185}, {451, 210}}, QPoint(451, 245));
    const auto committed = canvas.grab().toImage();
    if (committed == before || !canvas.canUndo())
        return false;

    QTemporaryDir files;
    if (!files.isValid())
        return false;
    const auto project = files.filePath(QStringLiteral("erased.canvasfabric"));
    QString error;
    if (!saveBoard(project, canvas.document(), error))
        return false;
    const auto reopened = openBoard(project, error);
    if (!reopened)
        return false;

    BoardCanvas rebuilt(pen);
    rebuilt.resize(canvas.size());
    rebuilt.setDocument(*reopened);
    rebuilt.show();
    QCoreApplication::processEvents();
    if (rebuilt.grab().toImage() != committed)
        return false;

    const auto pngFile = files.filePath(QStringLiteral("erased.png"));
    if (!savePng(pngFile, {rebuilt.page()}, error))
        return false;
    const QImage rendered(pngFile);
    return rendered.size() == QSize(640, 360)
        && rendered.pixelColor(315, 160) == background
        && rendered.pixelColor(451, 226) == background
        && rendered.pixelColor(200, 160) != background
        && rendered.pixelColor(510, 226) != background;
}

} // namespace

int main(int argc, char **argv)
{
    QApplication app(argc, argv);
    PenInput pen;
    const bool lassoPassed = lassoExcludesInkOutsideItsOutline(pen);
    const bool eraserPassed = localEraserKeepsBothEndsAndUndoesInOneStep(pen);
    const bool wholeEraserPassed = wholeEraserRemovesOnlyHitObjects(pen);
    const bool committedErasePassed = eraseCacheMatchesReopenedProjectAndPng(pen);
    if (!lassoPassed)
        qCritical("Lasso selection included the surrounding rectangle or failed to select the enclosed ink.");
    if (!eraserPassed)
        qCritical("Local eraser removed untouched ink or could not restore the stroke in one undo.");
    if (!wholeEraserPassed)
        qCritical("Whole eraser cut a stroke or altered an object outside the swept area.");
    if (!committedErasePassed)
        qCritical("Cached local erasing differed from reopened or exported ink.");
    return lassoPassed && eraserPassed && wholeEraserPassed && committedErasePassed ? 0 : 1;
}
