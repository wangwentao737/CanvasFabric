#include "../src/board_canvas.h"
#include "../src/board_export.h"
#include "../src/pdf_import.h"
#include "../src/project_recovery.h"

#include <QApplication>
#include <QBuffer>
#include <QClipboard>
#include <QDebug>
#include <QDir>
#include <QFile>
#include <QInputMethodEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMimeData>
#include <QMouseEvent>
#include <QPaintEvent>
#include <QPlainTextEdit>
#include <QPainter>
#include <QPdfWriter>
#include <QPushButton>
#include <QRegularExpression>
#include <QScreen>
#include <QSignalSpy>
#include <QToolButton>
#include <QTemporaryDir>
#include <QTest>

#include <algorithm>
#include <future>
#include <initializer_list>
#include <utility>

namespace canvasfabric {

class BoardEditingTest {
public:
    static bool middleMousePansOnlyWhiteboard(PenInput &pen)
    {
        for (bool desktop : {false, true}) {
            for (auto mode : {InputMode::Hand, InputMode::Pen}) {
                BoardCanvas canvas(pen, nullptr, desktop);
                canvas.resize(640, 360);
                canvas.setMode(mode);
                canvas.setTool(Tool::Pen);
                canvas.show();
                QCoreApplication::processEvents();
                const auto view = canvas.transform();
                const auto move = [&](QPointF point) {
                    QMouseEvent event(QEvent::MouseMove, point, canvas.mapToGlobal(point), Qt::NoButton,
                                      Qt::MiddleButton, Qt::NoModifier);
                    QCoreApplication::sendEvent(&canvas, &event);
                };
                QTest::mousePress(&canvas, Qt::MiddleButton, {}, QPoint(130, 90));
                move({250, 148});
                QTest::mouseRelease(&canvas, Qt::MiddleButton, {}, QPoint(260, 150));
                move({280, 190});
                const QPointF difference = canvas.transform().map(QPointF()) - view.map(QPointF());
                if (difference != (desktop ? QPointF() : QPointF(130, 60)) || canvas.mousePan_
                    || canvas.transform().m11() != view.m11() || canvas.canUndo() || canvas.modified())
                    return false;
                canvas.resetView();
                if (canvas.transform() != view)
                    return false;
            }
        }
        return true;
    }

    static bool lassoMoveRepaintsLocallyAndPreservesStacking(PenInput &pen)
    {
        BoardCanvas board(pen);
        board.resize(640, 360);
        BoardDocument document;
        auto &page = document.pages.first();
        page.size = board.size();
        const auto picture = [](QRectF bounds, QColor color) {
            BoardObject object;
            object.kind = ObjectKind::Image;
            object.points = {{bounds.topLeft(), {}}, {bounds.bottomRight(), {}}};
            object.image = QImage(20, 20, QImage::Format_ARGB32_Premultiplied);
            object.image.fill(color);
            return object;
        };
        page.objects = {picture({70, 65, 80, 80}, Qt::red), picture({278, 128, 102, 96}, Qt::blue),
                        picture({100, 113, 60, 57}, Qt::green)};
        board.setDocument(std::move(document));
        board.setTool(Tool::Lasso);
        board.show();

        class PaintWatch final : public QObject {
        public:
            QRegion visited;
        private:
            bool eventFilter(QObject *, QEvent *event) override
            {
                if (event->type() == QEvent::Paint)
                    visited += static_cast<QPaintEvent *>(event)->region();
                return false;
            }
        } watch;
        board.installEventFilter(&watch);
        const auto repaint = [&] {
            QCoreApplication::processEvents();
            return std::exchange(watch.visited, {});
        };
        const auto pixel = [&](QPoint point) {
            const auto frame = board.screen()->grabWindow(board.winId());
            return frame.toImage().pixelColor((QPointF(point) * frame.devicePixelRatio()).toPoint());
        };

        board.start(BoardCanvas::Source::Mouse, {52, 50}, {}, Tool::Lasso);
        repaint();
        board.move({180, 52}, {});
        const auto marqueePaint = repaint();
        if (!marqueePaint.contains(QPoint(120, 51)) || marqueePaint.contains(QPoint(500, 300)))
            return false;
        board.move({180, 182}, {});
        board.move({52, 182}, {});
        board.finish({52, 50});
        if (board.selection_.size() != 2 || !board.movePreviewPending_)
            return false;

        board.start(BoardCanvas::Source::Mouse, {110, 107}, {}, Tool::Lasso);
        board.move({330, 177}, {});
        const auto firstFrame = board.grab();
        const auto handle = (board.visibleSelection().bottomRight() * firstFrame.devicePixelRatio()).toPoint();
        const auto firstHandle = firstFrame.toImage().pixelColor(handle);
        if (firstHandle.green() <= firstHandle.red() || firstHandle.green() <= firstHandle.blue()
            || !QTest::qWaitFor([&] { return board.movePreview_ && !board.movePreview_->layers.isEmpty(); }, 1500))
            return false;
        repaint();
        if (pixel({312, 151}) != Qt::blue || pixel({343, 201}) != Qt::green || pixel({85, 88}) != Qt::white)
            return false;
        board.move({335, 179}, {});
        const auto movePaint = repaint();
        if (!movePaint.contains(QPoint(335, 179)) || movePaint.contains(QPoint(620, 330))
            || pixel({312, 151}) != Qt::blue || pixel({343, 201}) != Qt::green)
            return false;

        board.finish({335, 179});
        repaint();
        if (pixel({312, 151}) != Qt::blue || pixel({343, 201}) != Qt::green || !board.canUndo())
            return false;
        board.undo();
        repaint();
        if (!QTest::qWaitFor([&] { return !board.movePreviewPending_; }, 1500) || board.movePreview_)
            return false;
        return pixel({85, 88}) == Qt::red && pixel({343, 201}) == Qt::blue && !board.canUndo();
    }

    static bool pannedAndZoomedInkMatchesAFullRedraw(PenInput &pen)
    {
        BoardCanvas canvas(pen);
        canvas.resize(640, 360);
        BoardDocument initial;
        initial.pages[0].size = canvas.size();
        BoardObject line;
        line.color.setAlpha(150);
        line.points = {{QPointF(-50, 200), 0.3}, {QPointF(150, 110), 0.7},
                       {QPointF(450, 290), 0.2}, {QPointF(730, 75), 0.9}};
        initial.pages[0].objects = {line};
        canvas.setDocument(initial);
        canvas.show();
        const auto before = canvas.grab().toImage();
        canvas.panBy({57, 23});
        canvas.grab();
        canvas.panBy({-19, -51});
        canvas.grab();
        canvas.panBy({-38, 28});
        if (canvas.grab().toImage() != before)
            return false;
        QTest::mousePress(&canvas, Qt::MiddleButton, {}, QPoint(300, 160));
        QTest::mouseRelease(&canvas, Qt::MiddleButton, {}, QPoint(361, 201));
        const auto panned = canvas.grab().toImage();
        canvas.inkLayer_ = {};
        if (panned == before || panned != canvas.grab().toImage())
            return false;

        const auto pannedView = canvas.inkLayerView_;
        canvas.zoomAt({290, 140}, 1.25);
        const auto preview = canvas.grab().toImage();
        if (preview == panned || canvas.inkLayerView_ != pannedView)
            return false;
        if (!QTest::qWaitFor([&] { return canvas.inkLayerView_ == canvas.transform(); }, 600))
            return false;
        const auto zoomed = canvas.grab().toImage();
        canvas.inkLayer_ = {};
        return zoomed == canvas.grab().toImage() && !canvas.canUndo();
    }

    static bool textCanBeEnteredEditedAndExported(PenInput &pen)
    {
        const auto settle = [] {
            QCoreApplication::processEvents();
            QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        };
        for (bool desktop : {false, true}) {
            BoardCanvas canvas(pen, nullptr, desktop);
            canvas.resize(640, 360);
            BoardDocument initial;
            initial.pages[0].size = canvas.size();
            canvas.setDocument(initial);
            canvas.setTool(Tool::Text);
            canvas.show();
            settle();
            const QPoint anchor(75, 55);
            const auto tap = [&](QPoint point) {
                if (desktop) {
                    PenSample event;
                    event.pointer = 41;
                    event.local = point;
                    event.phase = PenPhase::Down;
                    canvas.onPen(event);
                    event.phase = PenPhase::Up;
                    canvas.onPen(event);
                } else {
                    QTest::mouseClick(&canvas, Qt::LeftButton, {}, point);
                }
                settle();
            };
            const auto editor = [&] { return canvas.findChild<QPlainTextEdit *>(QStringLiteral("canvasTextInput")); };
            tap(anchor);
            auto *edit = editor();
            auto *fontSize = canvas.findChild<QLineEdit *>(QStringLiteral("canvasTextSize"));
            if (!edit || !fontSize || fontSize->text() != QStringLiteral("24")
                || !edit->isVisible() || edit->window() != canvas.window() || canvas.canUndo()
                || QApplication::activeModalWidget() || !edit->hasFocus()
                || !edit->parentWidget()->geometry().contains(anchor))
                return false;
            const auto content = QStringLiteral("中文批注\nCanvasFabric");
            QInputMethodEvent typed;
            typed.setCommitString(content);
            QCoreApplication::sendEvent(edit, &typed);
            fontSize->setText(QStringLiteral("44"));
            tap({500, 260});
            if (editor() || canvas.page().objects.size() != 1 || !canvas.canUndo())
                return false;
            const auto original = canvas.page().objects.constFirst();
            if (original.kind != ObjectKind::Text || original.text != content || original.textSize != 44
                || original.points.constFirst().position != QPointF(anchor) || original.outline().isEmpty())
                return false;
            const auto editAt = original.approximateBounds().center().toPoint();
            tap(editAt);
            if (!editor() || editor()->toPlainText() != content
                || canvas.textEdit_->size->text() != QStringLiteral("44"))
                return false;
            editor()->setPlainText(QStringLiteral("将取消"));
            QTest::keyClick(editor(), Qt::Key_Escape);
            settle();
            if (editor() || canvas.page().objects.first().text != content)
                return false;
            tap(editAt);
            if (!editor())
                return false;
            const auto edited = QStringLiteral("已编辑\nSecond line");
            editor()->setPlainText(edited);
            QTest::keyClick(editor(), Qt::Key_Return, Qt::ControlModifier);
            settle();
            if (editor() || canvas.page().objects.size() != 1 || canvas.page().objects.first().id != original.id
                || canvas.page().objects.first().text != edited)
                return false;
            canvas.undo();
            if (canvas.page().objects.first().text != content)
                return false;
            canvas.redo();
            if (canvas.page().objects.first().text != edited)
                return false;
            if (!desktop) {
                canvas.setTool(Tool::Cursor);
                tap(editAt);
                if (!canvas.hasSelection() || !canvas.selectionEditText_->isVisible())
                    return false;
                canvas.selectionEditText_->click();
                settle();
                if (!editor() || editor()->toPlainText() != edited)
                    return false;
                QTest::keyClick(editor(), Qt::Key_Escape);
                settle();
            }

            QTemporaryDir dir;
            QString error;
            const auto project = dir.filePath(QStringLiteral("text.canvasfabric"));
            const auto png = dir.filePath(QStringLiteral("text.png"));
            const auto pdf = dir.filePath(QStringLiteral("text.pdf"));
            if (!dir.isValid() || !saveBoard(project, canvas.document(), error)
                || !savePng(png, {canvas.page()}, error) || !saveSinglePdf(pdf, {{canvas.page()}}, error))
                return false;
            const auto reopened = openBoard(project, error);
            const auto clipboard = decodeClipboard(encodeClipboard(canvas.page().objects));
            if (!reopened || reopened->pages.first().objects.first().text != edited || !clipboard
                || clipboard->first().outline() != canvas.page().objects.first().outline())
                return false;
            const QImage image(png);
            QPoint glyph;
            const auto shape = clipboard->first().outline();
            for (const auto &polygon : shape.toSubpathPolygons()) {
                const auto bounds = polygon.boundingRect().toAlignedRect();
                for (int y = bounds.top(); y <= bounds.bottom() && glyph.isNull(); ++y) {
                    for (int x = bounds.left(); x <= bounds.right(); ++x) {
                        if (shape.contains(QPointF(x + .5, y + .5)) && image.pixelColor(x, y) != canvas.page().background) {
                            glyph = {x, y};
                            break;
                        }
                    }
                }
                if (!glyph.isNull())
                    break;
            }
            auto objects = *clipboard;
            if (glyph.isNull() || !eraseAlongPath(objects, {glyph}, 3) || !objects.isEmpty())
                return false;
        }
        return true;
    }

    static bool textBoxDragAndFormatting(PenInput &pen)
    {
        BoardCanvas canvas(pen);
        canvas.resize(640, 360);
        BoardDocument document;
        document.pages[0].size = canvas.size();
        canvas.setDocument(document);
        canvas.setTool(Tool::Text);
        canvas.show();
        QCoreApplication::processEvents();

        const QPoint from(325, 235);
        const QPoint to(115, 110);
        const QRect drawn(to, QSize(210, 125));
        const auto before = canvas.grab().toImage();
        QTest::mousePress(&canvas, Qt::LeftButton, {}, from);
        QMouseEvent move(QEvent::MouseMove, QPointF(to), canvas.mapToGlobal(QPointF(to)), Qt::NoButton,
                         Qt::LeftButton, Qt::NoModifier);
        QCoreApplication::sendEvent(&canvas, &move);
        if (!canvas.gesture_.textDragging || canvas.textDragRect(canvas.gesture_) != drawn
            || canvas.grab().toImage() == before || !canvas.page().objects.isEmpty())
            return false;
        QTest::mouseRelease(&canvas, Qt::LeftButton, {}, to);
        QCoreApplication::processEvents();
        if (!canvas.textEdit_ || canvas.textEdit_->editor->parentWidget()->geometry() != drawn)
            return false;

        const auto content = QStringLiteral("A wrapped line of text with bold and italic styles.");
        canvas.textEdit_->editor->setPlainText(content);
        canvas.textEdit_->size->setText(QStringLiteral("40"));
        canvas.textEdit_->bold->click();
        canvas.textEdit_->italic->click();
        canvas.textEdit_->underline->click();
        const auto font = canvas.textEdit_->editor->font();
        if (font.pixelSize() != 40 || !font.bold() || !font.italic() || !font.underline())
            return false;
        QTest::mouseClick(&canvas, Qt::LeftButton, {}, QPoint(600, 310));
        QCoreApplication::processEvents();
        if (canvas.textEdit_ || canvas.page().objects.size() != 1)
            return false;
        const auto styled = canvas.page().objects.first();
        auto plain = styled;
        plain.textBold = plain.textItalic = plain.textUnderline = false;
        if (styled.text != content || styled.textSize != 40 || !styled.textBold || !styled.textItalic || !styled.textUnderline
            || styled.textBox != QSizeF(198, 113) || styled.outline() == plain.outline()
            || styled.outline().boundingRect().height() <= 40)
            return false;
        const auto recovered = decodeClipboard(encodeClipboard({styled}));
        if (!recovered || recovered->first().outline() != styled.outline() || recovered->first().textBox != styled.textBox)
            return false;

        QTest::mouseClick(&canvas, Qt::LeftButton, {}, drawn.center());
        QCoreApplication::processEvents();
        if (!canvas.textEdit_ || !canvas.textEdit_->bold->isChecked() || !canvas.textEdit_->italic->isChecked()
            || !canvas.textEdit_->underline->isChecked() || canvas.textEdit_->size->text() != QStringLiteral("40"))
            return false;
        canvas.textEdit_->bold->click();
        QTest::keyClick(canvas.textEdit_->editor, Qt::Key_Return, Qt::ControlModifier);
        if (canvas.textEdit_ || canvas.page().objects.first().textBold)
            return false;
        canvas.undo();
        return canvas.page().objects.first().textBold;
    }

    static bool selectionStyleOnlyEditsApplicableObjects(PenInput &pen)
    {
        for (bool desktop : {false, true}) {
            BoardCanvas board(pen, nullptr, desktop);
            BoardObject ink, marker, text, image, outside;
            ink.points = {{{100, 100}, 0.2}, {{160, 110}, 0.9}};
            ink.brush = {2, 8, 1.5};
            marker.points = {{{100, 120}, {}}, {{160, 120}, {}}};
            marker.color = QColor(250, 200, 20, 90);
            marker.brush = {20, 20, 1};
            text.kind = ObjectKind::Text;
            text.text = QStringLiteral("Example");
            text.points = {{{120, 160}, {}}};
            image.kind = ObjectKind::Image;
            image.image = QImage(8, 8, QImage::Format_RGB32);
            image.image.fill(Qt::blue);
            image.points = {{{120, 200}, {}}, {{140, 220}, {}}};
            outside.points = {{{280, 280}, {}}, {{320, 310}, {}}};
            BoardDocument document;
            document.pages[0].objects = {ink, marker, text, image, outside};
            board.setDocument(document);
            board.setTool(Tool::Lasso);
            const auto penColor = board.swatch();
            board.selection_ = {text.id, image.id};
            if (board.selectionStyle().maximumWidth)
                return qCritical("Non-ink width failed (desktop=%d)", int(desktop)), false;
            board.selection_ = {ink.id, marker.id, text.id, image.id};
            if (board.selectionStyle().color.isValid() || board.selectionStyle().maximumWidth != 8)
                return qCritical("Mixed color or initial width failed (desktop=%d)", int(desktop)), false;
            const QColor picked(0, 142, 100);
            board.setSelectionColor(picked);
            board.setSelectionWidth(12);
            const auto &objects = board.page().objects;
            if (board.selectionStyle().color != picked || board.swatch() != penColor || board.selectedTool() != Tool::Lasso
                || objects.at(0).brush.minimumWidth != 3 || objects.at(0).brush.pressureExponent != 1.5
                || objects.at(1).brush.minimumWidth != 12 || objects.at(1).color.alpha() != 90
                || objects.at(2).color != picked || objects.at(2).brush.maximumWidth != text.brush.maximumWidth
                || objects.at(3).color != image.color || objects.at(3).brush.maximumWidth != image.brush.maximumWidth
                || objects.at(4).color != outside.color || objects.at(4).brush.maximumWidth != outside.brush.maximumWidth)
                return qCritical("Object style isolation failed (desktop=%d)", int(desktop)), false;
            const auto revision = board.revision();
            board.setSelectionColor(picked);
            board.setSelectionWidth(12);
            if (board.revision() != revision)
                return qCritical("Redundant revision failed (desktop=%d)", int(desktop)), false;
            board.undo();
            if (board.page().objects.at(0).brush.maximumWidth != 8 || board.page().objects.at(0).color != picked)
                return qCritical("Width undo failed (desktop=%d)", int(desktop)), false;
            board.undo();
            if (board.page().objects.at(1).color != marker.color || board.canUndo())
                return qCritical("Color undo failed (desktop=%d)", int(desktop)), false;
        }
        return true;
    }

    static bool selectionCommandsKeepPenVisible(PenInput &pen)
    {
        for (const bool desktop : {false, true}) {
            BoardCanvas canvas(pen, nullptr, desktop);
            canvas.resize(640, 360);
            BoardDocument document;
            auto &page = document.pages.first();
            page.size = canvas.size();
            page.background = desktop ? QColor(Qt::transparent) : QColor(252, 253, 252);
            BoardObject original;
            original.points = {{QPointF(165, 125), {}}, {QPointF(255, 125), {}}};
            page.objects = {original};
            canvas.setDocument(document);
            canvas.setMode(InputMode::Pen);
            canvas.setTool(Tool::RectangleSelection);
            if (desktop)
                canvas.setDesktopCapture(true);
            canvas.show();
            QCoreApplication::processEvents();

            PenSample sample;
            sample.device = 7;
            sample.deviceKey = QUuid::createUuid().toString();
            sample.pointer = 51;
            const auto send = [&](PenPhase phase, QPointF point) {
                sample.phase = phase;
                sample.local = point;
                canvas.onPen(sample);
            };
            send(PenPhase::Down, {125, 90});
            send(PenPhase::Move, {300, 168});
            send(PenPhase::Up, {300, 168});
            if (!canvas.hasSelection() || !canvas.selectionBar_->isVisible())
                return false;

            auto buttons = canvas.selectionBar_->findChildren<QPushButton *>();
            buttons.removeIf([](QPushButton *button) { return !button->isVisible(); });
            if (buttons.size() != 4 || !canvas.selectionPenPoint_->testAttribute(Qt::WA_TransparentForMouseEvents))
                return false;
            QPushButton *copy = nullptr;
            for (auto *button : buttons) {
                const auto position = button->mapTo(&canvas, button->rect().center());
                send(PenPhase::Hover, position);
                const auto image = canvas.grab();
                if (button->icon().isNull() || canvas.hoveredSelectionButton_ != button
                    || canvas.selectionButtonAt(position) != button || !canvas.selectionPenPoint_->isVisible()
                    || canvas.selectionPenPoint_->pos() + QPoint(5, 5) != position
                    || image.toImage().pixelColor((QPointF(position) * image.devicePixelRatio()).toPoint()) != QColor(25, 47, 72))
                    return false;
                if (button->text() == QStringLiteral("复制"))
                    copy = button;
            }
            if (!copy)
                return false;
            const auto copyPosition = copy->mapTo(&canvas, copy->rect().center());
            const QSignalSpy clicked(copy, &QPushButton::clicked);
            send(PenPhase::Down, copyPosition);
            if (!copy->isDown() || !canvas.selectionPenPoint_->isVisible())
                return false;
            send(PenPhase::Up, copyPosition);
            QCoreApplication::processEvents();
            if (clicked.count() != 1 || canvas.page().objects.size() != 1 || canvas.modified())
                return false;

            const QPointF outside(20, 300);
            send(PenPhase::Hover, outside);
            if (canvas.hoveredSelectionButton_ || !canvas.selectionPenPoint_->isHidden() || canvas.penCursor_ != outside)
                return false;
            send(PenPhase::Hover, copyPosition);
            send(PenPhase::Cancel, copyPosition);
            if (canvas.hoveredSelectionButton_ || !canvas.selectionPenPoint_->isHidden() || canvas.penCursor_)
                return false;
        }
        return true;
    }

    static bool penCursorUsesDrawingColor(PenInput &pen)
    {
        const QColor red(219, 43, 57);
        const QColor green(0, 143, 96);
        for (const bool desktop : {false, true}) {
            BoardCanvas canvas(pen, nullptr, desktop);
            canvas.resize(640, 360);
            canvas.setMode(InputMode::Pen);
            canvas.setTool(Tool::Pen);
            if (desktop)
                canvas.setDesktopCapture(true);
            canvas.show();
            QCoreApplication::processEvents();
            PenSample hover;
            hover.phase = PenPhase::Hover;
            hover.device = 5;
            hover.pointer = 71;
            hover.local = {200, 135};
            const auto colorAtTip = [&] {
                const auto frame = canvas.grab();
                return frame.toImage().pixelColor((hover.local * frame.devicePixelRatio()).toPoint());
            };
            canvas.setSwatch(red);
            if (canvas.cursor().shape() != Qt::ArrowCursor)
                return false;
            canvas.onPen(hover);
            if (colorAtTip() != red)
                return false;
            canvas.setBrushColor(green);
            if (colorAtTip() != green)
                return false;
            canvas.setTool(Tool::Rectangle);
            canvas.onPen(hover);
            if (colorAtTip() != green)
                return false;
            canvas.setTool(Tool::Laser);
            canvas.setLaserColor(red);
            canvas.onPen(hover);
            if (colorAtTip() != red)
                return false;
            canvas.setLaserColor(green);
            if (colorAtTip() != green)
                return false;

            if (!desktop) {
                canvas.setTool(Tool::Pen);
                const auto keepsContrast = [&](const QColor &ink, const QColor &background) {
                    canvas.setBackground(background);
                    canvas.setSwatch(ink);
                    canvas.onPen(hover);
                    const auto frame = canvas.grab();
                    const auto center = (hover.local * frame.devicePixelRatio()).toPoint();
                    const auto pixels = frame.toImage();
                    const int radius = qRound(5 * frame.devicePixelRatio());
                    for (int y = center.y() - radius; y <= center.y() + radius; ++y) {
                        for (int x = center.x() - radius; x <= center.x() + radius; ++x) {
                            if (std::abs(pixels.pixelColor(x, y).lightness() - background.lightness()) > 90)
                                return pixels.pixelColor(center) == ink;
                        }
                    }
                    return false;
                };
                if (!keepsContrast(Qt::white, Qt::white) || !keepsContrast(Qt::black, Qt::black))
                    return false;
            }
            hover.phase = PenPhase::Cancel;
            canvas.onPen(hover);
            if (canvas.penCursor_ || canvas.cursor().shape() != Qt::ArrowCursor)
                return false;
        }
        return true;
    }

    static bool handModeUsesToolCursor(PenInput &pen)
    {
        for (const bool desktop : {false, true}) {
            BoardCanvas canvas(pen, nullptr, desktop);
            canvas.resize(640, 360);
            if (desktop) {
                if (canvas.cursor().shape() != Qt::ArrowCursor)
                    return false;
                canvas.setDesktopCapture(true);
            }
            canvas.show();
            const auto cursorPixel = [&](QPoint offset = {}) {
                const auto cursor = canvas.cursor();
                const auto image = cursor.pixmap().toImage();
                const auto point = cursor.hotSpot() + offset;
                return image.rect().contains(point) ? image.pixelColor(point) : QColor{};
            };
            const QColor brushColor(0, 143, 96);
            canvas.setBrushColor(brushColor);
            if (cursorPixel() != brushColor)
                return false;

            PenSample hover;
            hover.phase = PenPhase::Hover;
            hover.pointer = 71;
            hover.device = 5;
            hover.local = {200, 135};
            canvas.onPen(hover);
            if (canvas.cursor().shape() != Qt::BlankCursor || !canvas.penCursor_)
                return false;
            const QPointF mouse(240, 170);
            QMouseEvent move(QEvent::MouseMove, mouse, canvas.mapToGlobal(mouse),
                             Qt::NoButton, Qt::NoButton, Qt::NoModifier);
            QCoreApplication::sendEvent(&canvas, &move);
            if (canvas.penCursor_ || cursorPixel() != brushColor)
                return false;

            canvas.setTool(Tool::PointEraser);
            canvas.setEraserRadius(19);
            if (cursorPixel().alpha() != 0 || !cursorPixel({19, 0}).isValid() || cursorPixel({19, 0}).alpha() == 0)
                return false;
            canvas.setEraserRadius(33);
            if (cursorPixel({19, 0}).alpha() != 0 || !cursorPixel({33, 0}).isValid() || cursorPixel({33, 0}).alpha() == 0)
                return false;
            canvas.setTool(Tool::WholeEraser);
            if (cursorPixel().alpha() != 0 || !cursorPixel({6, 0}).isValid() || cursorPixel({6, 0}).alpha() == 0)
                return false;
            canvas.setMode(InputMode::Pen);
            if (canvas.cursor().shape() != Qt::ArrowCursor)
                return false;
            canvas.setMode(InputMode::Hand);
            canvas.setTool(Tool::Cursor);
            if (canvas.cursor().shape() != Qt::ArrowCursor)
                return false;
        }
        return true;
    }

    static bool highlighterStaysTranslucentInProjectAndPdf(PenInput &pen)
    {
        QTemporaryDir files;
        if (!files.isValid())
            return false;
        BoardCanvas canvas(pen);
        canvas.resize(640, 360);
        canvas.setBackground(Qt::white);
        canvas.setTool(Tool::Highlighter);
        canvas.setHighlighterColor(QColor(255, 220, 0));
        canvas.setHighlighterWidth(28);
        canvas.show();
        QCoreApplication::processEvents();
        QTest::mousePress(&canvas, Qt::LeftButton, {}, QPoint(200, 180));
        QTest::mouseRelease(&canvas, Qt::LeftButton, {}, QPoint(440, 180));
        if (canvas.page().objects.size() != 1)
            return false;
        const auto &stroke = canvas.page().objects.first();
        if (stroke.kind != ObjectKind::Stroke || stroke.color.alpha() <= 0 || stroke.color.alpha() >= 255
            || stroke.brush.minimumWidth != 28 || stroke.brush.maximumWidth != 28)
            return false;

        const auto project = files.filePath(QStringLiteral("highlight.canvasfabric"));
        const auto pdf = files.filePath(QStringLiteral("highlight.pdf"));
        QString error;
        if (!saveBoard(project, canvas.document(), error))
            return false;
        const auto restored = openBoard(project, error);
        if (!restored || restored->pages.first().objects.size() != 1
            || restored->pages.first().objects.first().color != stroke.color
            || !savePagedPdf(pdf, {{restored->pages.first()}}, error))
            return false;
        const auto exported = std::async(std::launch::async, [pdf] { return readPdfPage(pdf, 0); }).get();
        if (exported.pageCount != 1 || exported.image.isNull())
            return false;
        const auto center = exported.image.pixelColor(exported.image.rect().center());
        return center.red() > 240 && center.green() > 225 && center.blue() > 135 && center.blue() < 185;
    }

    static bool insertedImagesRemainEditableAndExportable(PenInput &pen)
    {
        QTemporaryDir files;
        if (!files.isValid())
            return false;
        const QColor red(193, 43, 59);
        const QColor blue(28, 75, 193);
        QImage source(160, 100, QImage::Format_ARGB32);
        source.fill(red);
        const auto inputPath = files.filePath(QStringLiteral("picture.png"));
        QString error;
        if (!source.save(inputPath))
            return false;

        BoardCanvas canvas(pen);
        canvas.resize(640, 360);
        BoardDocument initial;
        initial.pages.first().size = canvas.size();
        BoardObject line;
        line.color = blue;
        line.brush = {8, 8, 1};
        line.points = {{QPointF(120, 180), {}}, {QPointF(510, 180), {}}};
        initial.pages.first().objects = {line};
        canvas.setDocument(initial);
        canvas.setTool(Tool::Cursor);
        canvas.show();
        QCoreApplication::processEvents();
        if (!canvas.insertImage(readBoardImage(inputPath, error)) || !canvas.hasSelection())
            return false;
        const auto picture = canvas.page().objects.back().id;
        const QPoint center(320, 180);
        const auto atCenter = [&] {
            const auto frame = canvas.grab();
            return frame.toImage().pixelColor((QPointF(center) * frame.devicePixelRatio()).toPoint());
        };
        if (atCenter() != red)
            return false;
        canvas.selectionLower_->click();
        if (canvas.page().objects.front().id != picture || atCenter() != blue)
            return false;
        canvas.selectionRaise_->click();
        if (canvas.page().objects.back().id != picture || atCenter() != red)
            return false;

        canvas.setTool(Tool::PointEraser);
        QTest::mousePress(&canvas, Qt::LeftButton, {}, center);
        if (atCenter() != red)
            return false;
        QTest::mouseRelease(&canvas, Qt::LeftButton, {}, center);
        if (canvas.page().objects.back().id != picture || canvas.page().objects.size() != 3)
            return false;
        canvas.undo();

        canvas.setTool(Tool::Cursor);
        const auto drag = [&](QPoint from, QPoint to) {
            QTest::mousePress(&canvas, Qt::LeftButton, {}, from);
            QTest::mouseMove(&canvas, to);
            QTest::mouseRelease(&canvas, Qt::LeftButton, {}, to);
        };
        drag(center, center + QPoint(42, -15));
        auto moved = canvas.page().objects.back();
        if (!canvas.hasSelection() || moved.imageRect().center() != QPointF(center + QPoint(42, -15)))
            return false;

        const auto scaleBox = canvas.visibleSelection();
        drag(scaleBox.bottomRight().toPoint(), (scaleBox.bottomRight() + QPointF(46, 31)).toPoint());
        const auto scaled = canvas.page().objects.back();
        if (scaled.imageRect().width() <= moved.imageRect().width()
            || !qFuzzyCompare(scaled.imageRect().width() / scaled.imageRect().height(), 1.6))
            return false;

        const auto box = canvas.visibleSelection();
        const QPoint handle(qRound(box.center().x()), qRound(box.top() - 22));
        const auto pivot = scaled.imageRect().center().toPoint();
        drag(handle, pivot + QPoint(pivot.y() - handle.y(), handle.x() - pivot.x()));
        const auto rotated = canvas.page().objects.back();
        if (std::abs(rotated.imageRotation - 90) > 2 || rotated.approximateBounds().height() <= rotated.approximateBounds().width())
            return false;

        const auto project = files.filePath(QStringLiteral("picture.canvasfabric"));
        const auto png = files.filePath(QStringLiteral("picture-export.png"));
        QFile pdf(files.filePath(QStringLiteral("picture-export.pdf")));
        if (!saveBoard(project, canvas.document(), error) || !savePng(png, {canvas.page()}, error)
            || !saveSinglePdf(pdf.fileName(), {{canvas.page()}}, error))
            return false;
        const auto saved = openBoard(project, error);
        if (!saved || !pdf.open(QIODevice::ReadOnly) || !pdf.readAll().contains("/Subtype /Image"))
            return false;
        const auto &reopened = saved->pages.first().objects.back();
        if (reopened.id != picture || reopened.image.pixelColor(1, 1) != red
            || reopened.imageRect() != rotated.imageRect() || reopened.imageRotation != rotated.imageRotation
            || QImage(png).pixelColor(rotated.imageRect().center().toPoint()) != red)
            return false;

        canvas.saveSelection();
        canvas.pasteSelection();
        const auto &copy = canvas.page().objects.back();
        return copy.id != picture && copy.kind == ObjectKind::Image && copy.imageRotation == rotated.imageRotation;
    }

    static bool projectSaveKeepsLargeImagesInOrder()
    {
        QTemporaryDir folder;
        if (!folder.isValid())
            return false;
        BoardDocument document;
        document.pages.append(BoardPage{});
        const QList<QColor> colors{{129, 41, 66, 182}, {12, 180, 95, 210}, {76, 46, 213, 142}, {115, 95, 22, 235}};
        for (int i = 0; i < colors.size(); ++i) {
            BoardObject object;
            object.kind = ObjectKind::Image;
            object.image = QImage(800, 700, QImage::Format_ARGB32);
            object.image.fill(colors.at(i));
            object.points = {{{70, 60}, {}}, {{430, 375}, {}}};
            document.pages[i / 2].objects.append(std::move(object));
        }
        QString error;
        const auto path = folder.filePath(QStringLiteral("parallel-images.canvasfabric"));
        if (!saveBoard(path, document, error))
            return false;
        auto reopened = openBoard(path, error);
        if (!reopened || reopened->pages.size() != 2)
            return false;
        for (int page = 0; page < 2; ++page) {
            const auto &objects = reopened->pages.at(page).objects;
            if (objects.size() != 2)
                return false;
            for (int i = 0; i < objects.size(); ++i) {
                if (objects.at(i).id != document.pages.at(page).objects.at(i).id
                    || objects.at(i).image.pixelColor(0, 0) != colors.at(page * 2 + i))
                    return false;
            }
        }
        reopened->pages.last().objects.first().image.setPixelColor(7, 5, Qt::magenta);
        if (!saveBoard(path, *reopened, error))
            return false;
        const auto edited = openBoard(path, error);
        return edited && edited->pages.last().objects.first().image.pixelColor(7, 5) == Qt::magenta;
    }

    static bool compressedProjectPreservesContentAndRejectsDamage()
    {
        QTemporaryDir folder;
        if (!folder.isValid())
            return false;
        auto write = [&](const QString &path, const QByteArray &bytes) {
            QFile file(path);
            return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size();
        };
        const auto legacyPath = folder.filePath(QStringLiteral("legacy.canvasfabric"));
        const QByteArray legacy = R"({"format":"CanvasFabric","version":1,"pages":[{"id":"86783ae7-5e94-4cc7-944e-712c80e489b9","size":[1600,900],"background":"#ffffffff","objects":[]}]})";
        QString error;
        if (!write(legacyPath, legacy) || !openBoard(legacyPath, error))
            return false;

        BoardDocument doc;
        auto &page = doc.pages.first();
        page.name = QStringLiteral("压缩工程");
        BoardObject picture;
        picture.kind = ObjectKind::Image;
        picture.points = {{{50.5, 27.25}, {}}, {{220, 280}, {}}};
        picture.image = QImage(320, 200, QImage::Format_ARGB32);
        picture.image.fill(QColor(51, 124, 180, 144));
        picture.imageRotation = 31;
        page.objects.append(picture);
        for (int stroke = 0; stroke < 48; ++stroke) {
            BoardObject ink;
            for (int sample = 0; sample < 96; ++sample)
                ink.points.append({{stroke + sample / 9.0, 100 + sample / 7.0}, (sample + 1) / 96.0});
            page.objects.append(std::move(ink));
        }
        const auto path = folder.filePath(QStringLiteral("compressed.canvasfabric"));
        if (!saveBoard(path, doc, error))
            return false;
        QFile file(path);
        if (!file.open(QIODevice::ReadOnly))
            return false;
        const auto packed = file.readAll();
        file.close();
        const QByteArray magic("CanvasFabric\x1a");
        if (!packed.startsWith(magic) || packed.size() >= encodeClipboard(page.objects).size())
            return false;

        const auto loaded = openBoard(path, error);
        if (!loaded || loaded->pages.size() != 1)
            return false;
        const auto &restored = loaded->pages.first();
        if (restored.id != page.id || restored.name != page.name || restored.objects.size() != page.objects.size()
            || restored.objects.first().image != picture.image || restored.objects.first().imageRotation != picture.imageRotation
            || restored.objects.last().points.size() != page.objects.last().points.size())
            return false;
        for (qsizetype i = 0; i < restored.objects.last().points.size(); ++i) {
            const auto &expected = page.objects.last().points.at(i);
            const auto &actual = restored.objects.last().points.at(i);
            if (actual.position != expected.position || actual.pressure != expected.pressure)
                return false;
        }

        auto damaged = packed;
        const auto checksumStart = magic.size() + 1 + 4;
        damaged[checksumStart] = char(damaged.at(checksumStart) ^ 1);
        auto oversized = packed;
        oversized.replace(magic.size() + 1, 4, QByteArray(4, char(0xff)));
        const auto invalid = folder.filePath(QStringLiteral("invalid.canvasfabric"));
        return write(invalid, damaged) && !openBoard(invalid, error)
            && write(invalid, packed.chopped(11)) && !openBoard(invalid, error)
            && write(invalid, oversized) && !openBoard(invalid, error);
    }

    static bool clipboardContentPastesAsEditableObjects(PenInput &pen)
    {
        BoardCanvas canvas(pen);
        canvas.resize(640, 360);
        BoardDocument document;
        document.pages.first().size = canvas.size();
        canvas.setDocument(document);
        canvas.setTool(Tool::Cursor);
        canvas.show();
        canvas.setFocus();
        QCoreApplication::processEvents();

        auto *clipboard = QApplication::clipboard();
        const auto paste = [](QWidget *widget) { QTest::keyClick(widget, Qt::Key_V, Qt::ControlModifier); };
        clipboard->setText(QStringLiteral("从剪贴板粘贴\r\nSecond line"));
        paste(&canvas);
        const auto &objects = canvas.page().objects;
        if (!canvas.hasSelection() || objects.size() != 1 || objects.first().kind != ObjectKind::Text
            || objects.first().text != QStringLiteral("从剪贴板粘贴\nSecond line") || objects.first().textSize != 24)
            return false;
        canvas.saveSelection();
        if (clipboard->text() != objects.first().text)
            return false;
        canvas.selectionEditText_->click();
        auto *editor = canvas.findChild<QPlainTextEdit *>(QStringLiteral("canvasTextInput"));
        if (!editor || !editor->isVisible())
            return false;
        editor->selectAll();
        clipboard->setText(QStringLiteral("保留在文本框内"));
        paste(editor);
        if (editor->toPlainText() != QStringLiteral("保留在文本框内") || canvas.page().objects.size() != 1)
            return false;
        QTest::keyClick(editor, Qt::Key_Return, Qt::ControlModifier);
        if (canvas.page().objects.first().text != QStringLiteral("保留在文本框内"))
            return false;

        const QColor color(27, 95, 167, 139);
        QImage image(80, 45, QImage::Format_ARGB32);
        image.fill(color);
        clipboard->setImage(image);
        paste(&canvas);
        if (canvas.page().objects.size() != 2 || canvas.page().objects.last().kind != ObjectKind::Image
            || canvas.page().objects.last().image.pixelColor(0, 0) != color || !canvas.hasSelection())
            return false;
        if (QLineF(canvas.page().objects.last().imageRect().center(), canvas.rect().center()).length() > 1)
            return false;
        canvas.undo();
        if (canvas.page().objects.size() != 1)
            return false;

        QByteArray png;
        QBuffer buffer(&png);
        if (!buffer.open(QIODevice::WriteOnly) || !image.save(&buffer, "PNG"))
            return false;
        auto *mime = new QMimeData;
        mime->setText(QStringLiteral("图片的备选文字"));
        mime->setData(QStringLiteral("image/png"), png);
        clipboard->setMimeData(mime);
        const QPointF target(180, 120);
        if (!canvas.canPaste() || !canvas.pasteSelection(target) || canvas.page().objects.size() != 2
            || canvas.page().objects.last().image.pixelColor(0, 0) != color
            || canvas.page().objects.last().imageRect().center() != target)
            return false;

        clipboard->clear();
        return !canvas.canPaste() && !canvas.pasteSelection() && canvas.page().objects.size() == 2;
    }

    static bool annotationTransferPreservesEditablePages(PenInput &pen)
    {
        BoardCanvas board(pen);
        BoardCanvas first(pen, nullptr, true);
        BoardCanvas second(pen, nullptr, true);
        BoardCanvas empty(pen, nullptr, true);
        const QColor background(225, 240, 233);
        board.setBackground(background);
        const auto originalPage = board.page().id;
        BoardDocument annotations;
        auto &page = annotations.pages.first();
        page.size = QSizeF(1320, 760);
        page.background = Qt::transparent;
        BoardObject ink;
        ink.points = {{{90, 60}, 0.25}, {{160, 87}, 0.75}};
        BoardObject text;
        text.kind = ObjectKind::Text;
        text.points = {{{103, 115}, {}}};
        text.text = QStringLiteral("Editable annotation");
        text.textBold = true;
        BoardObject image;
        image.kind = ObjectKind::Image;
        image.points = {{{50, 50}, {}}, {{100, 100}, {}}};
        image.image = QImage(32, 32, QImage::Format_ARGB32);
        image.image.fill(QColor(150, 20, 85, 163));
        image.imageRotation = 45;
        page.objects = {ink, text, image};
        first.setDocument(annotations);
        second.setDocument(annotations);

        QString error;
        if (!board.moveAnnotationsToBoard({&first, &empty, &second}, error) || board.pageIndex() != 1
            || board.document().pages.size() != 3 || board.document().pages.first().id != originalPage
            || !first.page().objects.isEmpty() || !second.page().objects.isEmpty() || empty.modified())
            return false;
        const auto &moved = board.page();
        if (moved.id == page.id || moved.background != background || moved.size != page.size
            || moved.objects.size() != 3 || moved.objects.at(0).id == ink.id
            || moved.objects.at(0).id == board.document().pages.last().objects.at(0).id
            || moved.objects.at(0).points.last().pressure != ink.points.last().pressure
            || moved.objects.at(1).text != text.text || !moved.objects.at(1).textBold
            || moved.objects.at(2).image != image.image || moved.objects.at(2).imageRotation != image.imageRotation)
            return false;

        first.undo();
        second.undo();
        board.undo();
        return first.page().objects.size() == 3 && second.page().objects.size() == 3
            && board.document().pages.size() == 1 && board.page().id == originalPage
            && !board.moveAnnotationsToBoard({&empty}, error) && error.isEmpty();
    }

    static bool desktopLassoSelectsRotatedImages(PenInput &pen)
    {
        BoardCanvas canvas(pen, nullptr, true);
        canvas.resize(640, 360);
        BoardDocument document;
        auto &page = document.pages.first();
        page.size = canvas.size();
        page.background = Qt::transparent;
        BoardObject line;
        line.points = {{QPointF(210, 140), {}}, {QPointF(370, 140), {}}};
        BoardObject image;
        image.kind = ObjectKind::Image;
        image.image = QImage(200, 60, QImage::Format_ARGB32);
        image.image.fill(Qt::blue);
        image.points = {{QPointF(200, 150), {}}, {QPointF(400, 210), {}}};
        image.imageRotation = 45;
        page.objects = {line, image};
        canvas.setDocument(document);
        canvas.setTool(Tool::Lasso);

        PenSample sample;
        sample.pointer = 47;
        sample.deviceKey = QStringLiteral("lasso image test");
        const auto send = [&](PenPhase phase, QPointF point) {
            sample.phase = phase;
            sample.local = point;
            canvas.onPen(sample);
        };
        const auto lasso = [&](QRectF region) {
            send(PenPhase::Down, region.topLeft());
            send(PenPhase::Move, region.topRight());
            send(PenPhase::Move, region.bottomRight());
            send(PenPhase::Move, region.bottomLeft());
            send(PenPhase::Up, region.topLeft());
        };
        lasso({220, 230, 20, 20});
        if (canvas.hasSelection())
            return false;
        lasso({246, 123, 34, 31});
        if (canvas.selection_ != QSet<QUuid>{image.id})
            return false;
        const auto center = image.imageRect().center();
        const auto moved = center + QPointF(48, 13);
        send(PenPhase::Down, center);
        send(PenPhase::Move, moved);
        send(PenPhase::Up, moved);
        if (canvas.page().objects.back().imageRect().center() != moved)
            return false;
        canvas.clearSelection();
        canvas.setTool(Tool::RectangleSelection);
        send(PenPhase::Down, moved - QPointF(9, 9));
        send(PenPhase::Move, moved + QPointF(9, 9));
        send(PenPhase::Up, moved + QPointF(9, 9));
        return canvas.selection_ == QSet<QUuid>{image.id};
    }

    static bool projectRecoveryKeepsLatestTen(PenInput &pen)
    {
        QTemporaryDir files;
        if (!files.isValid())
            return false;
        const auto originalPath = files.filePath(QStringLiteral("original.canvasfabric"));
        QString error;
        BoardCanvas whiteboard(pen);
        BoardCanvas annotations(pen, nullptr, true);
        if (!saveBoard(originalPath, whiteboard.document(), error))
            return false;
        ProjectRecovery board;
        ProjectRecovery overlay;
        board.setFolder(files.filePath(QStringLiteral("Whiteboard")));
        overlay.setFolder(files.filePath(QStringLiteral("Annotation")));
        QImage picture(24, 20, QImage::Format_ARGB32);
        picture.fill(Qt::red);
        if (!annotations.insertImage(picture) || !overlay.synchronize(annotations, true))
            return false;
        for (int i = 0; i < 12; ++i) {
            whiteboard.setBackground(QColor(80 + i, 100, 110));
            if (!board.synchronize(whiteboard, true))
                return false;
        }
        const QStringList filter{QStringLiteral("backup-*.canvasfabric")};
        if (QDir(board.folder()).entryList(filter, QDir::Files).size() != 10
            || QDir(overlay.folder()).entryList(filter, QDir::Files).size() != 1)
            return false;
        const auto original = openBoard(originalPath, error);
        if (!original || original->pages.first().background != Qt::white)
            return false;
        BoardCanvas reopened(pen);
        BoardCanvas reopenedOverlay(pen, nullptr, true);
        if (!board.restore(reopened, false) || !overlay.restore(reopenedOverlay, true)
            || !reopened.modified() || !reopenedOverlay.modified() || reopened.page().background != QColor(91, 100, 110)
            || reopenedOverlay.page().background.alpha() != 0 || reopenedOverlay.page().objects.size() != 1
            || !board.synchronize(reopened, true) || !board.remove() || board.restore(reopened, false))
            return false;
        return QDir(board.folder()).entryList(filter, QDir::Files).size() == 10;
    }

    static bool opensAnnotationBackupForWhiteboardEditing(PenInput &pen)
    {
        QTemporaryDir files;
        if (!files.isValid())
            return false;

        BoardCanvas annotation(pen, nullptr, true);
        auto document = annotation.document();
        auto &page = document.pages.first();
        page.size = QSizeF(640, 360);
        BoardObject red;
        red.color = Qt::red;
        red.points = {{QPointF(80, 80), 0.4}, {QPointF(220, 80), 0.4}};
        page.objects = {red};
        annotation.setDocument(std::move(document), false);
        ProjectRecovery recovery;
        recovery.setFolder(files.path());
        if (!recovery.synchronize(annotation, true))
            return false;

        const auto backups = QDir(files.path()).entryList({QStringLiteral("backup-*.canvasfabric")}, QDir::Files);
        if (backups.size() != 1)
            return false;
        QString error;
        auto reopened = openBoard(files.filePath(backups.first()), error);
        if (!reopened)
            return false;

        BoardCanvas board(pen);
        board.resize(640, 360);
        board.show();
        board.setDocument(std::move(*reopened), false);
        const auto frame = [&] {
            QCoreApplication::processEvents();
            return board.screen()->grabWindow(board.winId()).toImage();
        };
        const auto original = frame();
        if (original.isNull() || board.page().background.alpha() != 0
            || board.page().objects.size() != 1 || board.page().objects.first().id != red.id)
            return false;

        PenSample sample;
        sample.pointer = 41;
        sample.device = 3;
        const auto send = [&](PenPhase phase, QPointF position, quint32 switches = 0) {
            sample.phase = phase;
            sample.local = position;
            sample.signalsHeld = switches;
            sample.pressure = phase == PenPhase::Down || phase == PenPhase::Move ? 0.5 : 0.0;
            board.onPen(sample);
        };

        send(PenPhase::Hover, {180, 255}, Eraser);
        const bool ringWasVisible = frame() != original;
        send(PenPhase::Hover, {420, 250}, Eraser);
        frame();
        send(PenPhase::Cancel, {420, 250});
        const bool noCursorTrail = frame() == original;

        send(PenPhase::Down, {160, 190});
        send(PenPhase::Move, {330, 190});
        send(PenPhase::Up, {330, 190});
        send(PenPhase::Cancel, {330, 190});
        const auto written = frame();
        const bool inkIsVisible = board.page().objects.size() == 2
            && board.page().objects.last().color.lightness() < 100 && written != original;
        if (!inkIsVisible || !ringWasVisible || !noCursorTrail)
            qWarning() << "Annotation backup: visible ink" << inkIsVisible
                       << "visible eraser" << ringWasVisible << "clear after hover" << noCursorTrail;

        const auto savedPath = files.filePath(QStringLiteral("round-trip.canvasfabric"));
        if (!saveBoard(savedPath, board.document(), error))
            return false;
        const auto roundTrip = openBoard(savedPath, error);
        return inkIsVisible && ringWasVisible && noCursorTrail && roundTrip
            && roundTrip->pages.first().background.alpha() == 0 && roundTrip->pages.first().objects.size() == 2;
    }

    static bool densePdfKeepsSourceImagesAndSupportsVectorInk()
    {
        QTemporaryDir files;
        if (!files.isValid())
            return false;
        BoardPage sparse;
        sparse.size = QSizeF(600, 400);
        sparse.background = QColor(223, 245, 235);
        BoardPage dense;
        dense.size = QSizeF(400, 600);
        dense.background = QColor(251, 235, 211);
        // Many small vector dots need little screen space but exceed the vector operation budget.
        for (int i = 0; i < 3800; ++i) {
            BoardObject dot;
            dot.points.append({QPointF(15 + 3 * (i % 100), 15 + 4 * (i / 100)), 0.4});
            dense.objects.append(std::move(dot));
        }
        const auto sparsePath = files.filePath(QStringLiteral("vector.pdf"));
        const auto vectorPath = files.filePath(QStringLiteral("dense-vector.pdf"));
        const auto densePath = files.filePath(QStringLiteral("dense.pdf"));
        const auto highDpiPath = files.filePath(QStringLiteral("dense-1200.pdf"));
        QString error;
        if (!saveSinglePdf(sparsePath, {{sparse}}, error)
            || !saveSinglePdf(vectorPath, {{dense}}, error, true, 0)
            || saveSinglePdf(sparsePath, {{dense}}, error, false, 299)
            || saveSinglePdf(sparsePath, {{dense}}, error, false, 2401))
            return false;
        BoardObject picture;
        picture.kind = ObjectKind::Image;
        picture.points = {{QPointF(290, 300), {}}, {QPointF(350, 360), {}}};
        picture.image = QImage(23, 17, QImage::Format_RGB32);
        picture.image.fill(Qt::blue);
        dense.objects.append(std::move(picture));
        if (!savePagedPdf(densePath, {{sparse}, {dense}}, error)
            || !savePagedPdf(highDpiPath, {{sparse}, {dense}}, error, false, 1200))
            return false;
        QFile sparseFile(sparsePath);
        QFile vectorFile(vectorPath);
        QFile denseFile(densePath);
        QFile highDpiFile(highDpiPath);
        if (!sparseFile.open(QIODevice::ReadOnly) || !vectorFile.open(QIODevice::ReadOnly)
            || !denseFile.open(QIODevice::ReadOnly) || !highDpiFile.open(QIODevice::ReadOnly)
            || sparseFile.readAll().contains("/Subtype /Image") || vectorFile.readAll().contains("/Subtype /Image"))
            return false;
        const auto data = denseFile.readAll();
        if (!data.contains("/Subtype /Image") || data.contains("/DCTDecode") || !data.contains("/Width 23"))
            return false;
        const auto maxImageWidth = [](const QByteArray &pdf) {
            const QRegularExpression width(QStringLiteral("/Width (\\d+)"));
            const auto source = QString::fromLatin1(pdf);
            auto matches = width.globalMatch(source);
            int largest = 0;
            while (matches.hasNext())
                largest = std::max(largest, matches.next().captured(1).toInt());
            return largest;
        };
        const auto highData = highDpiFile.readAll();
        const auto defaultWidth = maxImageWidth(data);
        const auto highWidth = maxImageWidth(highData);
        if (defaultWidth == 0 || std::abs(highWidth - 2 * defaultWidth) > std::max(2, defaultWidth / 300)
            || highData.count("/Subtype /Image") <= data.count("/Subtype /Image")) {
            qWarning() << "Dense image width and count" << defaultWidth << highWidth
                       << data.count("/Subtype /Image") << highData.count("/Subtype /Image");
            return false;
        }
        return std::async(std::launch::async, [&] {
            const auto first = readPdfPage(densePath, 0, PdfRenderQuality::Preview);
            const auto second = readPdfPage(densePath, 1, PdfRenderQuality::Preview);
            if (first.pageCount != 2 || second.pageCount != 2 || first.image.isNull() || second.image.isNull()
                || first.image.width() <= first.image.height() || second.image.width() >= second.image.height())
                return false;
            const auto rendered = second.image.pixelColor(second.image.rect().center());
            return std::abs(rendered.red() - dense.background.red()) <= 5
                && std::abs(rendered.green() - dense.background.green()) <= 5
                && std::abs(rendered.blue() - dense.background.blue()) <= 5;
        }).get();
    }

    static bool insertsSelectedPdfPage(PenInput &pen)
    {
        QTemporaryDir files;
        if (!files.isValid())
            return false;
        const auto path = files.filePath(QStringLiteral("两页.pdf"));
        {
            QPdfWriter writer(path);
            QPainter painter(&writer);
            if (!painter.isActive())
                return false;
            painter.fillRect(painter.viewport(), Qt::red);
            if (!writer.newPage())
                return false;
            painter.fillRect(painter.viewport(), Qt::green);
        }
        const auto [preview, result] = std::async(std::launch::async, [&path] {
            return std::pair{readPdfPage(path, 1, PdfRenderQuality::Preview), readPdfPage(path, 1)};
        }).get();
        if (preview.pageCount != 2 || preview.image.isNull() || std::max(preview.image.width(), preview.image.height()) > 900
            || result.pageCount != 2 || result.image.isNull() || result.image.height() <= preview.image.height()
            || preview.image.pixelColor(preview.image.rect().center()) != Qt::green
            || result.image.pixelColor(result.image.rect().center()) != Qt::green) {
            qWarning() << "PDF preview and full page" << preview.pageCount << preview.image.size()
                       << result.pageCount << result.image.size();
            return false;
        }
        BoardCanvas canvas(pen);
        if (!canvas.insertImage(result.image) || !canvas.hasSelection())
            return false;
        const auto project = files.filePath(QStringLiteral("pdf-page.canvasfabric"));
        QString error;
        if (!saveBoard(project, canvas.document(), error))
            return false;
        const auto restored = openBoard(project, error);
        return restored && restored->pages.first().objects.first().kind == ObjectKind::Image;
    }

    static bool boardPagesAndPdfBatchesRoundTrip(PenInput &pen)
    {
        QTemporaryDir files;
        if (!files.isValid())
            return false;
        const auto input = files.filePath(QStringLiteral("讲义.pdf"));
        {
            QPdfWriter writer(input);
            writer.setPageSize(QPageSize(QPageSize::A5));
            QPainter painter(&writer);
            if (!painter.isActive())
                return false;
            for (auto color : {Qt::red, Qt::green, Qt::blue}) {
                if (color != Qt::red && !writer.newPage())
                    return false;
                painter.fillRect(painter.viewport(), color);
            }
        }

        BoardCanvas board(pen);
        const auto original = board.page().id;
        const auto result = std::async(std::launch::async, [&] {
            const BoardDocument project;
            const auto canceled = readPdfPages(input, 0, 2, project, [](int done) { return done < 1; });
            if (!canceled.pages.isEmpty() || !canceled.error.isEmpty())
                return PdfBatchResult{};
            auto full = project;
            BoardObject image;
            image.kind = ObjectKind::Image;
            image.image = QImage(1024, 1024, QImage::Format_RGB32);
            for (int index = 0; index < 64; ++index)
                full.pages.first().objects.append(image);
            const auto overBudget = readPdfPages(input, 0, 2, full, [](int) { return true; });
            if (!overBudget.pages.isEmpty() || overBudget.error.isEmpty())
                return PdfBatchResult{};
            return readPdfPages(input, 1, 2, project, [](int) { return true; });
        }).get();
        if (result.pages.size() != 2 || !result.error.isEmpty()) {
            qWarning() << "Batch import" << result.pages.size() << result.error;
            return false;
        }
        const auto pixel = [](const BoardPage &page) {
            const auto &image = page.objects.first().image;
            return image.pixelColor(image.rect().center());
        };
        if (pixel(result.pages.at(0)) != Qt::green || pixel(result.pages.at(1)) != Qt::blue
            || result.pages.at(0).size.width() >= result.pages.at(0).size.height()) {
            qWarning() << "Batch range content" << result.pages.at(0).size << pixel(result.pages.at(0)) << pixel(result.pages.at(1));
            return false;
        }
        board.insertPages(result.pages);
        if (board.document().pages.size() != 3 || board.pageIndex() != 1)
            return false;
        board.undo();
        if (board.document().pages.size() != 1 || board.page().id != original)
            return false;
        board.redo();
        board.setPageIndex(1);
        const auto greenId = board.page().id;
        const auto greenObjectId = board.page().objects.first().id;
        QString error;
        if (!board.duplicatePage(error) || board.page().id == greenId || board.page().objects.first().id == greenObjectId) {
            qWarning() << "Duplicate page" << error;
            return false;
        }
        const auto duplicate = board.page().id;
        board.renamePage(duplicate, QStringLiteral("批注讲义"));
        board.movePage(2, 3);
        if (board.pageIndex() != 3 || board.page().id != duplicate || board.page().name != QStringLiteral("批注讲义"))
            return false;
        board.undo();
        if (board.pageIndex() != 2 || board.page().id != duplicate)
            return false;
        board.redo();
        const auto projectPath = files.filePath(QStringLiteral("讲义.canvasfabric"));
        if (!saveBoard(projectPath, board.document(), error))
            return false;
        const auto restored = openBoard(projectPath, error);
        if (!restored || restored->pages.size() != 4 || restored->pages.at(3).name != QStringLiteral("批注讲义")
            || restored->pages.at(2).id != result.pages.at(1).id) {
            qWarning() << "Page names and order after save" << error;
            return false;
        }

        BoardPage wide;
        wide.background = Qt::red;
        const QList<ExportTile> tiles{{wide}, {restored->pages.at(3)}, {restored->pages.at(2)}};
        const auto output = files.filePath(QStringLiteral("逐页导出.pdf"));
        const auto collage = files.filePath(QStringLiteral("合排.pdf"));
        if (!savePagedPdf(output, tiles, error) || !saveSinglePdf(collage, tiles, error))
            return false;
        return std::async(std::launch::async, [&] {
            const auto landscape = readPdfPage(output, 0, PdfRenderQuality::Preview);
            const auto portrait = readPdfPage(output, 1, PdfRenderQuality::Preview);
            const auto last = readPdfPage(output, 2, PdfRenderQuality::Preview);
            const auto matches = [](const QImage &image, QColor expected) {
                if (image.isNull())
                    return false;
                const auto color = image.pixelColor(image.rect().center());
                return std::abs(color.red() - expected.red()) <= 3 && std::abs(color.green() - expected.green()) <= 3
                    && std::abs(color.blue() - expected.blue()) <= 3;
            };
            const auto checked = landscape.pageCount == 3 && landscape.image.width() > landscape.image.height()
                && portrait.image.width() < portrait.image.height() && matches(portrait.image, Qt::green)
                && matches(last.image, Qt::blue)
                && readPdfPage(collage).pageCount == 1;
            if (!checked)
                qWarning() << "Exported PDF" << landscape.pageCount << landscape.image.size() << portrait.image.size()
                           << portrait.image.pixelColor(portrait.image.rect().center()) << last.image.pixelColor(last.image.rect().center());
            return checked;
        }).get();
    }

    static bool whiteboardSwitchesToCursorOnMouseInPenMode(PenInput &pen)
    {
        BoardCanvas canvas(pen);
        canvas.resize(640, 360);
        canvas.show();
        const auto moveMouse = [&canvas](const QPoint &position) {
            QMouseEvent move(QEvent::MouseMove, position, canvas.mapToGlobal(position),
                             Qt::NoButton, Qt::NoButton, Qt::NoModifier);
            QApplication::sendEvent(&canvas, &move);
        };
        canvas.setTool(Tool::Rectangle);
        canvas.setMode(InputMode::Pen);
        if (canvas.selectedTool() != Tool::Cursor) {
            qWarning("Entering whiteboard pen mode should activate the cursor until the pen arrives.");
            return false;
        }
        PenSample sample;
        sample.pointer = 31;
        sample.local = {230, 140};
        canvas.onPen(sample);
        if (canvas.selectedTool() != Tool::Rectangle) {
            qWarning("Pen hover should restore the whiteboard drawing tool.");
            return false;
        }
        moveMouse(QPoint(500, 240));
        if (canvas.selectedTool() != Tool::Cursor) {
            qWarning("Mouse hover should activate the whiteboard cursor.");
            return false;
        }
        canvas.setTool(Tool::Cursor);
        canvas.onPen(sample);
        if (canvas.selectedTool() != Tool::Cursor) {
            qWarning("Manually choosing the whiteboard cursor should allow selection with the pen.");
            return false;
        }
        canvas.setAutomaticBoardInput(true);
        canvas.setAutomaticBoardInput(false);
        canvas.onPen(sample);
        if (canvas.selectedTool() != Tool::Cursor) {
            qWarning("Disabled device switching should leave the selected tool active.");
            return false;
        }
        canvas.setAutomaticBoardInput(true);
        canvas.setMode(InputMode::Hand);
        moveMouse(QPoint(90, 90));
        return canvas.selectedTool() == Tool::Rectangle;
    }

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
        sample.rawPressure = 2.0 / 8191;
        canvas.onPen(sample);
        sample.historical = true;
        sample.rawPressure = std::nullopt;
        sample.local = {540, 173};
        canvas.onPen(sample);
        if (canvas.page().objects.size() != 1 || canvas.canUndo())
            return false;

        sample.historical = false;
        sample.rawPressure = 2.0 / 8191;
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

        for (const auto raw : {std::optional<qreal>{}, std::optional<qreal>{1.0 / 8191}}) {
            sample.rawPressure = raw;
            sample.pressure = 1.0 / 1024;
            canvas.onPen(sample);
            if (canvas.penPointer_ != sample.pointer)
                return false;
            sample.rawPressure = raw ? std::optional<qreal>{0} : std::nullopt;
            sample.pressure = 0;
            canvas.onPen(sample);
            if (canvas.penPointer_ != 0 || canvas.page().objects.size() != 2 || !canvas.canUndo())
                return false;
            canvas.undo();
        }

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
    const bool selectionStylePassed = BoardEditingTest::selectionStyleOnlyEditsApplicableObjects(pen);
    const bool selectionPointerPassed = BoardEditingTest::selectionCommandsKeepPenVisible(pen);
    const bool penCursorColorPassed = BoardEditingTest::penCursorUsesDrawingColor(pen);
    const bool handCursorPassed = BoardEditingTest::handModeUsesToolCursor(pen);
    const bool highlighterPassed = BoardEditingTest::highlighterStaysTranslucentInProjectAndPdf(pen);
    const bool mousePanPassed = BoardEditingTest::middleMousePansOnlyWhiteboard(pen);
    const bool localLassoPassed = BoardEditingTest::lassoMoveRepaintsLocallyAndPreservesStacking(pen);
    const bool viewRenderPassed = BoardEditingTest::pannedAndZoomedInkMatchesAFullRedraw(pen);
    const bool textPassed = BoardEditingTest::textCanBeEnteredEditedAndExported(pen);
    const bool textBoxPassed = BoardEditingTest::textBoxDragAndFormatting(pen);
    const bool imagePassed = BoardEditingTest::insertedImagesRemainEditableAndExportable(pen);
    const bool projectImagesPassed = BoardEditingTest::projectSaveKeepsLargeImagesInOrder();
    const bool compressedProjectPassed = BoardEditingTest::compressedProjectPreservesContentAndRejectsDamage();
    const bool clipboardPassed = BoardEditingTest::clipboardContentPastesAsEditableObjects(pen);
    const bool annotationTransferPassed = BoardEditingTest::annotationTransferPreservesEditablePages(pen);
    const bool imageLassoPassed = BoardEditingTest::desktopLassoSelectsRotatedImages(pen);
    const bool recoveryPassed = BoardEditingTest::projectRecoveryKeepsLatestTen(pen);
    const bool annotationBackupPassed = BoardEditingTest::opensAnnotationBackupForWhiteboardEditing(pen);
    const bool pdfImportPassed = BoardEditingTest::insertsSelectedPdfPage(pen);
    const bool densePdfPassed = BoardEditingTest::densePdfKeepsSourceImagesAndSupportsVectorInk();
    const bool pdfBatchPassed = BoardEditingTest::boardPagesAndPdfBatchesRoundTrip(pen);
    const bool boardInputPassed = BoardEditingTest::whiteboardSwitchesToCursorOnMouseInPenMode(pen);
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
        qCritical("Light side erasing missed valid pressure, started on hover noise, or ended on a historical hover.");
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
    if (!selectionStylePassed)
        qCritical("Selection styling changed unrelated content, pressure, transparency, tools, or undo history.");
    if (!selectionPointerPassed)
        qCritical("The pen marker or button hover failed on the selection commands in whiteboard or annotation mode.");
    if (!penCursorColorPassed)
        qCritical("The pen cursor did not follow its drawing color or lost contrast against the board.");
    if (!handCursorPassed)
        qCritical("Hand mode did not restore the colored brush cursor or match the eraser cursor to its radius.");
    if (!highlighterPassed)
        qCritical("The highlighter did not keep its width, color and transparency through project and PDF export.");
    if (!mousePanPassed)
        qCritical("Middle-mouse dragging did not pan the whiteboard without editing or panned desktop annotations.");
    if (!localLassoPassed)
        qCritical("Lasso preview repainted outside its area, or moving a selection changed the layer order.");
    if (!viewRenderPassed)
        qCritical("The panned or settled zoom ink differed from a full redraw, or no zoom preview was shown.");
    if (!textPassed)
        qCritical("Text entry, editing, history, serialization, erasing or export failed.");
    if (!textBoxPassed)
        qCritical("Dragged text boxes or editable text formatting failed.");
    if (!imagePassed)
        qCritical("Inserted images did not retain their editability, layer order, eraser protection or export.");
    if (!projectImagesPassed)
        qCritical("Saving a project changed a large image's pixels or position in the object list.");
    if (!compressedProjectPassed)
        qCritical("Project compression did not preserve content, read a legacy project, or reject invalid data.");
    if (!clipboardPassed)
        qCritical("Pasting external clipboard content did not preserve editable text or transparent images.");
    if (!annotationTransferPassed)
        qCritical("Transferring annotations did not preserve the original pages, editable content or undo history.");
    if (!imageLassoPassed)
        qCritical("Annotation lasso did not select and move only the intersecting rotated image.");
    if (!recoveryPassed)
        qCritical("Project recovery did not preserve and reopen the latest ten independent copies.");
    if (!annotationBackupPassed)
        qCritical("A transparent annotation backup lost pen contrast or left the eraser cursor on the whiteboard.");
    if (!pdfImportPassed)
        qCritical("The Windows PDF renderer did not import and persist the selected page.");
    if (!densePdfPassed)
        qCritical("Dense PDF export lost vector control, source-image fidelity, or the original sheet layout.");
    if (!pdfBatchPassed)
        qCritical("Batch PDF import, board page actions, or paged PDF export failed.");
    if (!boardInputPassed)
        qCritical("Whiteboard pen and mouse did not switch between the remembered tool and cursor.");
    return lassoPassed && eraserPassed && intermittentSidePassed && recordedEraserPassed && wholeEraserPassed && grazingPassed && keyReleasePassed && queuedHoverPassed
        && sideTakeoverPassed && longStrokePassed && committedErasePassed && desktopResizePassed && sideLassoPreviewPassed
        && laserFadePassed && laserSideErasePassed && selectionStylePassed && selectionPointerPassed && penCursorColorPassed && handCursorPassed
        && highlighterPassed && mousePanPassed && localLassoPassed && viewRenderPassed
        && textPassed && textBoxPassed && imagePassed && projectImagesPassed && compressedProjectPassed
        && clipboardPassed && annotationTransferPassed
        && imageLassoPassed && boardInputPassed
        && recoveryPassed && annotationBackupPassed && pdfImportPassed && densePdfPassed && pdfBatchPassed ? 0 : 1;
}
