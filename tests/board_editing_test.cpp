#include "../src/board_canvas.h"
#include "../src/board_export.h"

#include <QApplication>
#include <QDebug>
#include <QTemporaryDir>
#include <QTest>

#include <algorithm>
#include <initializer_list>

namespace canvasfabric {

class BoardEditingTest {
public:
    static bool desktopSideEraserClearsLaserWithoutErasingInk(PenInput &pen)
    {
        BoardCanvas canvas(pen, nullptr, true);
        canvas.resize(640, 360);
        BoardDocument document;
        auto &page = document.pages.first();
        page.size = canvas.size();
        page.background = Qt::transparent;
        BoardObject original;
        original.points = {{QPointF(100, 80), {}}, {QPointF(400, 80), {}}};
        page.objects = {original};
        canvas.setDocument(document);
        canvas.setMode(InputMode::Pen);
        canvas.setTool(Tool::Laser);

        PenSample sample;
        sample.device = 1;
        sample.deviceKey = QUuid::createUuid().toString();
        sample.pointer = 35;
        const auto send = [&](PenPhase phase, QPointF point, quint32 switches = 0) {
            sample.phase = phase;
            sample.local = point;
            sample.signalsHeld = switches;
            sample.pressure = phase == PenPhase::Hover ? 0.0 : 0.25;
            sample.rawPressure = sample.pressure;
            canvas.onPen(sample);
        };
        send(PenPhase::Down, {160, 80});
        send(PenPhase::Move, {250, 80});
        send(PenPhase::Up, {250, 80});
        if (canvas.laserStrokes_.size() != 1 || canvas.modified() || canvas.canUndo())
            return false;
        send(PenPhase::Hover, {250, 80}, Eraser);
        return canvas.laserStrokes_.isEmpty() && canvas.page().objects.size() == 1
            && canvas.page().objects.first().id == original.id && !canvas.modified();
    }

    static bool sideLassoShowsPreviewInsideExistingSelection(PenInput &pen)
    {
        BoardCanvas canvas(pen, nullptr, true);
        canvas.resize(640, 360);
        BoardDocument document;
        auto &page = document.pages.first();
        page.size = canvas.size();
        page.background = Qt::transparent;
        BoardObject line;
        line.brush = {4, 4, 1};
        line.points = {{QPointF(220, 170), {}}, {QPointF(360, 170), {}}};
        page.objects = {line};
        canvas.setDocument(document);
        canvas.setDesktopCapture(true);
        canvas.show();
        QCoreApplication::processEvents();

        PenSample sample;
        sample.device = 1;
        sample.deviceKey = QUuid::createUuid().toString();
        sample.pointer = 35;
        const auto send = [&](PenPhase phase, QPointF local, quint32 held = Barrel) {
            sample.phase = phase;
            sample.local = local;
            sample.signalsHeld = held;
            canvas.onPen(sample);
        };
        send(PenPhase::Down, {170, 120});
        send(PenPhase::Move, {410, 120});
        send(PenPhase::Move, {410, 270});
        send(PenPhase::Move, {170, 270});
        send(PenPhase::Up, {170, 120}, 0);
        if (!canvas.hasSelection())
            return false;

        const QPointF previewPoint(280, 220);
        const auto before = canvas.grab();
        const auto pixel = (previewPoint * before.devicePixelRatio()).toPoint();
        if (before.toImage().pixelColor(pixel).alpha() > 10)
            return false;

        send(PenPhase::Down, {280, 170});
        send(PenPhase::Move, {280, 260});
        send(PenPhase::Move, {410, 260});
        if (canvas.gesture_.action != BoardCanvas::Action::Select || canvas.canUndo())
            return false;
        const auto preview = canvas.grab().toImage();
        if (preview.pixelColor(pixel).alpha() < 245)
            return false;
        send(PenPhase::Up, {410, 145}, 0);
        return !canvas.hasSelection() && !canvas.canUndo() && canvas.page().objects.first().id == line.id;
    }

    static bool briefFansjoySignalLossKeepsOneErase(PenInput &pen)
    {
        for (const bool desktop : {false, true}) {
            BoardCanvas canvas(pen, nullptr, desktop);
            canvas.resize(700, 390);
            BoardDocument document;
            auto &page = document.pages.first();
            page.size = canvas.size();
            BoardObject line;
            line.brush = {4, 4, 1};
            line.points = {{QPointF(90, 180), {}}, {QPointF(620, 180), {}}};
            page.objects = {line};
            canvas.setDocument(document);

            PenSample sample;
            sample.device = 1;
            sample.deviceName = QStringLiteral("FJ-85");
            sample.deviceKey = QUuid::createUuid().toString();
            sample.pointer = 10;
            const auto send = [&](quint32 ms, PenPhase phase, QPointF location, quint32 held, int force) {
                sample.timeMs = ms;
                sample.phase = phase;
                sample.local = location;
                sample.signalsHeld = held;
                sample.rawPressure = force / 8191.0;
                canvas.onPen(sample);
            };
            send(100, PenPhase::Down, {220, 180}, Eraser, 35);
            send(110, PenPhase::Move, {270, 180}, 0, 969);
            send(114, PenPhase::Move, {330, 180}, 0, 1235);
            if (canvas.visibleTool() != Tool::PointEraser || canvas.canUndo())
                return false;
            send(123, PenPhase::Move, {375, 180}, Eraser, 3230);
            if (canvas.visibleTool() != Tool::PointEraser || canvas.canUndo())
                return false;
            send(130, PenPhase::Move, {390, 180}, 0, 1400);
            QTest::qWait(40);
            send(180, PenPhase::Move, {580, 180}, 0, 500);
            send(190, PenPhase::Up, {620, 180}, 0, 0);
            const auto &objects = canvas.page().objects;
            if (canvas.visibleTool() != Tool::Pen || objects.size() != 2
                || objects.last().points.first().position.x() < 395 || objects.last().points.first().position.x() > 415)
                return false;
            canvas.undo();
            if (canvas.canUndo() || canvas.page().objects.size() != 1 || canvas.page().objects.first().id != line.id)
                return false;
        }
        return true;
    }

    static bool sideSignalChangesPreserveRecordedErase(PenInput &pen)
    {
        BoardCanvas canvas(pen);
        canvas.resize(700, 390);
        BoardDocument initial;
        auto &page = initial.pages.first();
        page.size = canvas.size();
        BoardObject line;
        line.brush = {4, 4, 1};
        line.points = {{QPointF(80, 180), {}}, {QPointF(610, 180), {}}};
        page.objects = {line};
        canvas.setDocument(initial);

        PenSample sample;
        sample.device = 1;
        sample.deviceKey = QUuid::createUuid().toString();
        sample.pointer = 142;
        const auto send = [&](PenPhase phase, QPointF local, quint32 switches, int force) {
            sample.phase = phase;
            sample.local = local;
            sample.signalsHeld = switches;
            sample.pressure = (force / 8) / 1024.0;
            sample.rawPressure = force / 8191.0;
            canvas.onPen(sample);
        };
        send(PenPhase::Hover, {270, 150}, Eraser, 0);
        send(PenPhase::Hover, {270, 155}, Barrel, 0);
        if (canvas.visibleTool() != Tool::PointEraser || canvas.penPointer_ || canvas.canUndo())
            return false;
        send(PenPhase::Down, {270, 169}, Barrel, 91);
        if (canvas.gesture_.action != BoardCanvas::Action::Erase)
            return false;
        send(PenPhase::Move, {270, 192}, Eraser, 91);
        send(PenPhase::Up, {270, 198}, Eraser, 0);
        send(PenPhase::Hover, {270, 200}, 0, 0);
        if (canvas.visibleTool() != Tool::Pen || canvas.page().objects.size() != 2)
            return false;
        canvas.undo();
        return canvas.page().objects.size() == 1 && canvas.page().objects.first().id == line.id && !canvas.canUndo();
    }

    static bool sideEraserTakesOverDuringContact(PenInput &pen)
    {
        for (const bool desktop : {false, true}) {
            BoardCanvas canvas(pen, nullptr, desktop);
            canvas.resize(700, 390);
            BoardDocument initial;
            auto &page = initial.pages.first();
            page.size = canvas.size();
            BoardObject line;
            line.brush = {4, 4, 1};
            line.points = {{QPointF(80, 180), {}}, {QPointF(610, 180), {}}};
            page.objects = {line};

            PenSample sample;
            sample.device = 1;
            sample.deviceKey = QUuid::createUuid().toString();
            sample.pointer = 25;
            const auto send = [&](PenPhase phase, QPointF local, quint32 switches, qreal force) {
                sample.phase = phase;
                sample.local = local;
                sample.signalsHeld = switches;
                sample.pressure = force;
                sample.rawPressure = force;
                canvas.onPen(sample);
            };

            for (const auto switchPhase : {PenPhase::Move, PenPhase::Hover, PenPhase::Up}) {
                canvas.setDocument(initial);
                send(PenPhase::Down, {270, 100}, 0, .1);
                send(PenPhase::Move, {270, 120}, 0, .1);
                send(switchPhase, {270, 140}, Eraser, .02);
                send(switchPhase == PenPhase::Up ? PenPhase::Down : PenPhase::Move, {270, 220}, Eraser, .08);
                send(PenPhase::Move, {280, 220}, 0, .08);
                if (canvas.visibleTool() != Tool::Pen || canvas.page().objects.size() != 3)
                    return false;

                send(switchPhase, {450, 220}, Eraser, .02);
                send(switchPhase == PenPhase::Up ? PenPhase::Down : PenPhase::Move, {450, 154}, Eraser, .1);
                send(PenPhase::Up, {650, 280}, 0, 0);
                if (canvas.page().objects.size() != 4 || canvas.visibleTool() != Tool::Pen)
                    return false;
                canvas.undo();
                if (canvas.page().objects.size() != 3)
                    return false;
                canvas.undo();
                if (canvas.page().objects.size() != 2 || canvas.page().objects.first().id != line.id)
                    return false;
                canvas.undo();
                if (canvas.page().objects.size() != 1 || canvas.canUndo())
                    return false;
            }
        }
        return true;
    }

    static bool queuedHoverDoesNotEndLightErase(PenInput &pen)
    {
        BoardCanvas canvas(pen);
        canvas.resize(700, 390);
        BoardDocument initial;
        auto &page = initial.pages.first();
        page.size = canvas.size();
        BoardObject line;
        line.brush = {4, 4, 1};
        line.points = {{QPointF(90, 173), {}}, {QPointF(580, 173), {}}};
        page.objects = {line};
        canvas.setDocument(initial);
        canvas.show();
        QCoreApplication::processEvents();

        PenSample sample;
        sample.device = 1;
        sample.deviceKey = QUuid::createUuid().toString();
        sample.pointer = 25;
        sample.signalsHeld = Eraser;
        sample.pressure = 0;
        sample.local = {225, 173};
        sample.rawPressure = 0;
        canvas.onPen(sample);
        if (canvas.visibleTool() != Tool::PointEraser || canvas.page().objects.size() != 1 || canvas.canUndo())
            return false;

        sample.rawPressure = 1.0 / 8191;
        canvas.onPen(sample);
        if (canvas.penPointer_ != 0)
            return false;
        sample.rawPressure = 3.0 / 8191;
        canvas.onPen(sample);
        sample.historical = true;
        sample.rawPressure = std::nullopt;
        sample.local = {540, 173};
        canvas.onPen(sample);
        if (canvas.page().objects.size() != 1 || canvas.canUndo())
            return false;

        sample.historical = false;
        sample.rawPressure = 3.0 / 8191;
        sample.local = {300, 173};
        canvas.onPen(sample);
        sample.rawPressure = 0;
        canvas.onPen(sample);
        const auto &objects = canvas.page().objects;
        if (objects.size() != 2 || objects.last().points.last().position != line.points.last().position)
            return false;
        canvas.undo();
        if (canvas.page().objects.size() != 1 || canvas.page().objects.first().id != line.id || canvas.canUndo())
            return false;

        sample.signalsHeld = 0;
        canvas.onPen(sample);
        canvas.setTool(Tool::PointEraser);
        sample.rawPressure = 3.0 / 8191;
        canvas.onPen(sample);
        if (canvas.penPointer_ != 0 || canvas.canUndo())
            return false;
        sample.phase = PenPhase::Down;
        canvas.onPen(sample);
        sample.phase = PenPhase::Up;
        sample.rawPressure = 0;
        canvas.onPen(sample);
        return canvas.page().objects.size() == 2 && canvas.canUndo();
    }

    static bool finishesLightEraseAtKeyRelease(PenInput &pen)
    {
        BoardCanvas canvas(pen);
        canvas.resize(800, 450);
        BoardDocument initial;
        auto &page = initial.pages.first();
        page.size = canvas.size();
        BoardObject line;
        line.brush = {4, 4, 1};
        line.points = {{QPointF(80, 220), {}}, {QPointF(560, 220), {}}};
        page.objects = {line};
        canvas.show();
        QCoreApplication::processEvents();

        PenSample sample;
        sample.device = 1;
        sample.deviceKey = QUuid::createUuid().toString();
        sample.pointer = 25;
        sample.pressure = 0;
        const auto send = [&](PenPhase phase, QPointF point, quint32 held, qreal rawPressure) {
            sample.phase = phase;
            sample.local = point;
            sample.signalsHeld = held;
            sample.rawPressure = rawPressure;
            canvas.onPen(sample);
        };

        for (const bool crossesNativeThreshold : {false, true}) {
            canvas.setDocument(initial);
            send(PenPhase::Hover, {350, 197}, Eraser, 3.0 / 8191);
            send(PenPhase::Hover, {350, 225}, 0, 4.0 / 8191);
            if (canvas.visibleTool() != Tool::Pen || canvas.page().objects.size() != 2)
                return false;

            if (crossesNativeThreshold) {
                send(PenPhase::Down, {420, 280}, 0, .08);
                send(PenPhase::Move, {460, 280}, 0, .1);
                send(PenPhase::Up, {460, 280}, 0, 0);
            } else {
                send(PenPhase::Hover, {420, 280}, 0, 4.0 / 8191);
                send(PenPhase::Hover, {460, 280}, 0, 0);
            }
            if (canvas.page().objects.size() != 2)
                return false;
            canvas.undo();
            if (canvas.page().objects.size() != 1 || canvas.page().objects.first().id != line.id)
                return false;

            send(PenPhase::Down, {420, 280}, 0, .08);
            send(PenPhase::Up, {420, 280}, 0, 0);
            if (canvas.page().objects.size() != 2)
                return false;
        }
        return true;
    }
};

} // namespace canvasfabric

namespace {

using namespace canvasfabric;

void drag(BoardCanvas &canvas, QPoint start, std::initializer_list<QPoint> middle, QPoint end)
{
    QTest::mousePress(&canvas, Qt::LeftButton, {}, start);
    for (const auto point : middle)
        QTest::mouseMove(&canvas, point);
    QTest::mouseRelease(&canvas, Qt::LeftButton, {}, end);
}

bool laserTrailsFadeAndStayOutOfProjects(PenInput &pen)
{
    BoardCanvas canvas(pen);
    canvas.resize(640, 360);
    BoardDocument original;
    original.pages[0].size = canvas.size();
    BoardObject ink;
    ink.points = {{QPointF(90, 65), {}}, {QPointF(370, 65), {}}};
    original.pages[0].objects = {ink};
    canvas.setDocument(original);
    canvas.show();
    QCoreApplication::processEvents();
    const auto before = canvas.grab().toImage();

    canvas.setTool(Tool::Laser);
    drag(canvas, {160, 155}, {{230, 155}}, {315, 155});
    const auto marked = canvas.grab();
    const auto point = (QPointF(240, 155) * marked.devicePixelRatio()).toPoint();
    if (marked.toImage().pixelColor(point) != DefaultLaserColor || canvas.modified()
        || canvas.canUndo() || canvas.page().objects.size() != 1)
        return false;

    QTemporaryDir files;
    QString error;
    if (!files.isValid())
        return false;
    const auto project = files.filePath(QStringLiteral("lecture.canvasfabric"));
    const auto image = files.filePath(QStringLiteral("lecture.png"));
    if (!saveBoard(project, canvas.document(), error) || !savePng(image, {canvas.page()}, error))
        return false;
    const auto reopened = openBoard(project, error);
    if (!reopened || reopened->pages[0].objects.size() != 1 || reopened->pages[0].objects.first().id != ink.id
        || QImage(image).pixelColor(240, 155) != canvas.page().background)
        return false;
    if (!QTest::qWaitFor([&] { return canvas.grab().toImage() == before; }, 2600))
        return false;

    QTest::mouseClick(&canvas, Qt::LeftButton, {}, QPoint(165, 190));
    canvas.setLaserColor(Qt::black);
    drag(canvas, {185, 215}, {{235, 215}}, {300, 215});
    if (canvas.grab().toImage() == before)
        return false;
    canvas.setTool(Tool::PointEraser);
    return canvas.grab().toImage() == before && canvas.page().objects.size() == 1 && !canvas.canUndo();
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
    drag(canvas, QPoint(410, 120), {{410, 165}}, QPoint(410, 215));
    const auto before = canvas.page().objects;
    if (before.size() != 3)
        return false;

    canvas.setTool(Tool::WholeEraser);
    const auto originalImage = canvas.grab().toImage();
    QTest::mousePress(&canvas, Qt::LeftButton, {}, QPoint(255, 115));
    QTest::mouseMove(&canvas, QPoint(255, 170));
    const auto erasedPreview = canvas.grab().toImage();
    if (erasedPreview == originalImage || canvas.page().objects.size() != 3)
        return false;
    QTest::keyClick(&canvas, Qt::Key_Escape);
    QTest::mouseRelease(&canvas, Qt::LeftButton, {}, QPoint(255, 170));
    if (canvas.grab().toImage() != originalImage)
        return false;

    drag(canvas, QPoint(255, 115), {{255, 148}, {255, 170}}, QPoint(255, 190));
    const auto &remaining = canvas.page().objects;
    if (remaining.size() != 2 || remaining.first().id != before.at(1).id
        || remaining.first().outline() != before.at(1).outline() || remaining.last().id != before.last().id
        || canvas.grab().toImage() != erasedPreview)
        return false;

    BoardCanvas rebuilt(pen);
    rebuilt.resize(canvas.size());
    rebuilt.setDocument(canvas.document());
    rebuilt.show();
    QCoreApplication::processEvents();
    if (rebuilt.grab().toImage() != erasedPreview)
        return false;
    canvas.undo();
    const auto &restored = canvas.page().objects;
    return restored.size() == 3 && restored.first().id == before.first().id
        && restored.first().outline() == before.first().outline()
        && restored.last().id == before.last().id && canvas.grab().toImage() == originalImage;
}

bool localEraserCutsBriefGrazingContact()
{
    BoardObject line;
    line.brush = {4, 4, 1};
    line.points = {{QPointF(0, 0), {}}, {QPointF(100, 0), {}}};
    for (const auto &sweep : {QLineF(51.4, 15.9, 51.4, 15.9), QLineF(51.4, 18.0, 51.4, 15.9)}) {
        QList<BoardObject> objects{line};
        if (!eraseObjects(objects, sweep.p1(), sweep.p2(), 14, false) || objects.size() != 2
            || objects.first().points.first().position != line.points.first().position
            || objects.last().points.last().position != line.points.last().position
            || objects.first().points.last().position.x() >= 51.4
            || objects.last().points.first().position.x() <= 51.4)
            return false;
    }
    QList<BoardObject> objects{line};
    return !eraseObjects(objects, QPointF(51.4, 16.1), QPointF(51.4, 16.1), 14, false);
}

bool longStrokePreviewMatchesCommittedInk(PenInput &pen)
{
    BoardCanvas canvas(pen);
    canvas.resize(640, 360);
    BoardDocument initial;
    auto &page = initial.pages.first();
    page.size = canvas.size();
    BoardObject backgroundInk;
    backgroundInk.color = QColor(30, 120, 160, 175);
    backgroundInk.brush = {14, 14, 1};
    backgroundInk.points = {{QPointF(310, 45), {}}, {QPointF(310, 320), {}}};
    page.objects = {backgroundInk};
    canvas.setDocument(initial);
    canvas.setSwatch(QColor(165, 40, 125, 168));
    canvas.show();
    QCoreApplication::processEvents();
    const auto before = canvas.grab().toImage();

    const auto draw = [&] {
        QPoint end(80, 130);
        QTest::mousePress(&canvas, Qt::LeftButton, {}, end);
        for (int row = 0; row < 5; ++row) {
            for (int column = 0; column < 145; ++column) {
                const int x = 80 + (row % 2 == 0 ? column : 144 - column) * 3;
                end = QPoint(x, 130 + row * 3 + column % 7);
                QTest::mouseMove(&canvas, end);
                if (column % 11 == 0)
                    QCoreApplication::processEvents();
            }
        }
        return end;
    };

    const auto end = draw();
    const auto preview = canvas.grab().toImage();
    if (preview == before || canvas.page().objects.size() != 1)
        return false;
    QTest::mouseRelease(&canvas, Qt::LeftButton, {}, end);
    if (canvas.page().objects.size() != 2 || canvas.page().objects.last().points.size() < 700
        || canvas.grab().toImage() != preview)
        return false;

    BoardCanvas rebuilt(pen);
    rebuilt.resize(canvas.size());
    rebuilt.setDocument(canvas.document());
    rebuilt.show();
    QCoreApplication::processEvents();
    if (rebuilt.grab().toImage() != preview)
        return false;
    rebuilt.hide();
    canvas.undo();
    if (canvas.grab().toImage() != before)
        return false;

    const auto cancelled = draw();
    QTest::keyClick(&canvas, Qt::Key_Escape);
    QTest::mouseRelease(&canvas, Qt::LeftButton, {}, cancelled);
    return canvas.page().objects.size() == 1 && canvas.grab().toImage() == before;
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
    for (int x = 70; x <= 570; x += 5)
        red.points.append({QPointF(x, 160), (x % 65) / 65.0});
    QList<BoardObject> testCut{red};
    QList<QRectF> cutBounds;
    if (!eraseAlongPath(testCut, {{315, 110}, {315, 185}}, 14, &cutBounds) || cutBounds.isEmpty()
        || std::any_of(cutBounds.cbegin(), cutBounds.cend(), [](const auto &area) { return area.width() > 110; }))
        return false;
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

bool desktopResizeRetainsInkHistory(PenInput &pen)
{
    BoardCanvas canvas(pen, nullptr, true);
    canvas.resize(640, 360);
    canvas.resizeDesktopPage(canvas.size());
    canvas.show();
    QCoreApplication::processEvents();

    const auto pageId = canvas.page().id;
    QTest::mouseClick(&canvas, Qt::LeftButton, {}, QPoint(260, 130));
    QTest::mouseClick(&canvas, Qt::LeftButton, {}, QPoint(510, 220));
    const auto strokes = canvas.page().objects;
    if (strokes.size() != 2)
        return false;

    canvas.undo();
    const QSize smaller(450, 300);
    canvas.resize(smaller);
    canvas.resizeDesktopPage(smaller);
    if (canvas.page().id != pageId || canvas.page().size != smaller || !canvas.modified()
        || !canvas.canUndo() || !canvas.canRedo() || canvas.page().objects.size() != 1)
        return false;

    canvas.redo();
    if (canvas.page().size != smaller || canvas.page().objects.size() != 2
        || canvas.page().objects.last().id != strokes.last().id
        || canvas.page().objects.last().outline() != strokes.last().outline())
        return false;

    const QSize larger(800, 500);
    canvas.resize(larger);
    canvas.resizeDesktopPage(larger);
    canvas.undo();
    canvas.undo();
    if (canvas.page().size != larger || !canvas.page().objects.isEmpty() || canvas.modified())
        return false;

    canvas.redo();
    canvas.redo();
    return canvas.page().size == larger && canvas.page().objects.size() == 2
        && canvas.page().objects.first().id == strokes.first().id
        && canvas.page().objects.first().outline() == strokes.first().outline();
}

} // namespace

int main(int argc, char **argv)
{
    QApplication app(argc, argv);
    PenInput pen;
    const bool lassoPassed = lassoExcludesInkOutsideItsOutline(pen);
    const bool eraserPassed = localEraserKeepsBothEndsAndUndoesInOneStep(pen);
    const bool intermittentSidePassed = BoardEditingTest::briefFansjoySignalLossKeepsOneErase(pen);
    const bool recordedEraserPassed = BoardEditingTest::sideSignalChangesPreserveRecordedErase(pen);
    const bool wholeEraserPassed = wholeEraserRemovesOnlyHitObjects(pen);
    const bool grazingPassed = localEraserCutsBriefGrazingContact();
    const bool keyReleasePassed = BoardEditingTest::finishesLightEraseAtKeyRelease(pen);
    const bool queuedHoverPassed = BoardEditingTest::queuedHoverDoesNotEndLightErase(pen);
    const bool sideTakeoverPassed = BoardEditingTest::sideEraserTakesOverDuringContact(pen);
    const bool longStrokePassed = longStrokePreviewMatchesCommittedInk(pen);
    const bool committedErasePassed = eraseCacheMatchesReopenedProjectAndPng(pen);
    const bool desktopResizePassed = desktopResizeRetainsInkHistory(pen);
    const bool sideLassoPreviewPassed = BoardEditingTest::sideLassoShowsPreviewInsideExistingSelection(pen);
    const bool laserFadePassed = laserTrailsFadeAndStayOutOfProjects(pen);
    const bool laserSideErasePassed = BoardEditingTest::desktopSideEraserClearsLaserWithoutErasingInk(pen);
    if (!lassoPassed)
        qCritical("Lasso selection included the surrounding rectangle or failed to select the enclosed ink.");
    if (!eraserPassed)
        qCritical("Local eraser removed untouched ink or could not restore the stroke in one undo.");
    if (!intermittentSidePassed)
        qCritical("A recorded brief FJ-85 side release split the erase or a real release erased beyond the release point.");
    if (!recordedEraserPassed)
        qCritical("The recorded FJ-85 side signal changes interrupted the eraser or turned zero pressure into ink contact.");
    if (!wholeEraserPassed)
        qCritical("Whole eraser cut a stroke or altered an object outside the swept area.");
    if (!grazingPassed)
        qCritical("Local eraser missed a grazing contact between evenly spaced samples.");
    if (!keyReleasePassed)
        qCritical("Releasing the eraser key during light contact did not preserve the rest of the gesture.");
    if (!queuedHoverPassed)
        qCritical("A historical hover without raw pressure ended the active light erase.");
    if (!sideTakeoverPassed)
        qCritical("The side eraser failed to take over or reengage during the same pen contact.");
    if (!longStrokePassed)
        qCritical("The translucent long-stroke preview differed from committed, rebuilt or cancelled ink.");
    if (!committedErasePassed)
        qCritical("Cached local erasing differed from reopened or exported ink.");
    if (!desktopResizePassed)
        qCritical("Changing the desktop viewport discarded undo history or changed committed ink.");
    if (!sideLassoPreviewPassed)
        qCritical("The desktop side lasso did not show a high-contrast preview or moved a previous selection.");
    if (!laserFadePassed)
        qCritical("Laser ink did not render, fade, clear on eraser selection, or stay out of saved content.");
    if (!laserSideErasePassed)
        qCritical("The desktop eraser side key failed to clear laser ink independently of board ink.");
    return lassoPassed && eraserPassed && intermittentSidePassed && recordedEraserPassed && wholeEraserPassed && grazingPassed && keyReleasePassed && queuedHoverPassed
        && sideTakeoverPassed && longStrokePassed && committedErasePassed && desktopResizePassed && sideLassoPreviewPassed
        && laserFadePassed && laserSideErasePassed ? 0 : 1;
}
