#include "../src/board_canvas.h"
#include "../src/board_export.h"
#include "../src/project_recovery.h"

#include <QApplication>
#include <QFile>
#include <QTemporaryDir>
#include <QTest>

#include <limits>

#define CHECK(condition) do { if (!(condition)) qFatal("Failed %s:%d %s", __FILE__, __LINE__, #condition); } while (false)

namespace canvasfabric {

QByteArray readFile(const QString &path)
{
    QFile file(path);
    CHECK(file.open(QIODevice::ReadOnly));
    return file.readAll();
}

void writeFile(const QString &path, const QByteArray &bytes)
{
    QFile file(path);
    CHECK(file.open(QIODevice::WriteOnly));
    CHECK(file.write(bytes) == bytes.size());
}

class BoardEditingTest {
public:
    static void shrinking(PenInput &input, const QString &path)
    {
        BoardCanvas board(input);
        board.resize(1600, 900);
        BoardDocument doc;
        BoardObject s;
        s.brush = {0.18, 1, 1};
        s.points = {{{100, 120}, 0.4}, {{1440, 760}, 0.7}};
        doc.pages.first().objects = {s};
        board.setDocument(doc);
        board.setTool(Tool::RectangleSelection);
        const auto drag = [&](QPointF from, QPointF to) {
            board.start(BoardCanvas::Source::Mouse, from, {}, Tool::RectangleSelection);
            board.move(to, {});
            board.finish(to, true);
        };
        drag({50, 70}, {1500, 790});
        CHECK(board.hasSelection());
        QString error;
        const auto verify = [&] {
            CHECK(saveBoard(path, board.document(), error));
            bool repaired = false;
            const auto copy = openBoard(path, error, &repaired);
            CHECK(copy && !repaired);
            const auto &ink = copy->pages.first().objects.first();
            CHECK(ink.brush.minimumWidth >= MinimumBoardDimension);
            CHECK(ink.brush.minimumWidth == board.page().objects.first().brush.minimumWidth);
            CHECK(ink.points.last().pressure == 0.7);
        };
        verify();
        const auto original = readFile(path);
        for (int i = 0; i < 3; ++i) {
            const auto bounds = board.visibleSelection();
            drag(bounds.bottomRight(), bounds.topLeft());
            verify();
        }
        board.undo();
        verify();
        board.redo();
        verify();

        auto legacy = original;
        legacy.replace("[0.18,1]", "[0.00045,0.0025]");
        writeFile(path, legacy);
        bool repaired = false;
        auto copy = openBoard(path, error, &repaired);
        CHECK(copy && repaired && readFile(path) == legacy);
        CHECK(saveBoard(path + ".repaired", *copy, error));
        CHECK(openBoard(path + ".repaired", error, &repaired) && !repaired);
        CHECK(sameProjectPath(path, QFileInfo(path).absolutePath() + "/./" + QFileInfo(path).fileName()));
        CHECK(!sameProjectPath(path, path + ".repaired"));
        for (double value : {MaximumCoordinate + 1, std::numeric_limits<double>::infinity(),
                             std::numeric_limits<double>::quiet_NaN()}) {
            doc.pages.first().objects.first().points.first().position.setX(value);
            CHECK(!saveBoard(path, doc, error) && !error.isEmpty() && readFile(path) == legacy);
        }
    }
};
} // namespace canvasfabric

int main(int argc, char **argv)
{
    QApplication app(argc, argv);
    QTemporaryDir dir;
    CHECK(dir.isValid());
    canvasfabric::PenInput input;
    canvasfabric::BoardEditingTest::shrinking(input, dir.filePath("shrink.canvasfabric"));
    return 0;
}
