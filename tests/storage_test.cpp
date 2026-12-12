#include "../src/board_canvas.h"
#include "../src/board_export.h"
#include "../src/project_recovery.h"

#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QDialog>
#include <QLineEdit>
#include <QProgressBar>
#include <QPushButton>
#include <QSpinBox>
#include <QTimer>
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
    static void recoveryFailures(PenInput &input, const QString &folder)
    {
        for (bool desktop : {false, true}) {
            BoardCanvas board(input, nullptr, desktop);
            BoardDocument doc;
            if (desktop)
                doc.pages.first().background = Qt::transparent;
            board.setDocument(doc, false);
            ProjectRecovery snapshots;
            const auto root = folder + (desktop ? "/overlay" : "/board");
            snapshots.setFolder(root);
            snapshots.format = ProjectFormat::Compact;
            CHECK(snapshots.synchronize(board, true));
            CHECK(snapshots.lastSuccess().isValid() && snapshots.savedRevision() == board.revision());
            auto previous = snapshots.savedRevision();
            const auto marker = root + "/active.txt";
            const auto name = readFile(marker);
            const auto originalTime = snapshots.lastSuccess();
            const auto blocked = root + "/blocked";
            writeFile(blocked, "not a directory");
            snapshots.setFolder(blocked);
            board.setDocument(doc, false);
            CHECK(!snapshots.synchronize(board, true));
            CHECK(!snapshots.lastError().isEmpty() && snapshots.lastSuccess() == originalTime);
            CHECK(!snapshots.synchronize(board) && !snapshots.writing());
            CHECK(readFile(marker) == name && snapshots.savedRevision() == previous);
            snapshots.setFolder(root);
            CHECK(!snapshots.synchronize(board, false, true) && snapshots.writing());
            const auto inFlight = board.revision();
            doc.pages.first().name = QStringLiteral("latest");
            board.setDocument(doc, false);
            QElapsedTimer timeout;
            timeout.start();
            while (!snapshots.poll() && timeout.elapsed() < 5000)
                QThread::msleep(5);
            CHECK(!snapshots.writing() && snapshots.savedRevision() == inFlight);
            CHECK(snapshots.synchronize(board, true));
            CHECK(snapshots.lastError().isEmpty() && snapshots.savedRevision() == board.revision());
            BoardCanvas restored(input, nullptr, desktop);
            ProjectRecovery fresh;
            fresh.setFolder(root);
            CHECK(fresh.restore(restored, desktop) && restored.page().name == "latest");
            CHECK(fresh.format == ProjectFormat::Compact);
            for (int index = 0; index < 12; ++index) {
                doc.pages.first().name = QString::number(index);
                board.setDocument(doc, false);
                CHECK(snapshots.synchronize(board, true));
            }
            CHECK(QDir(root).entryList({"backup-*.canvasfabric"}, QDir::Files).size() == 10);
            CHECK(fresh.restore(restored, desktop) && restored.page().name == "11");
            CHECK(snapshots.remove() && !QFile::exists(marker));
        }
    }

    static void exportOptions()
    {
        BoardPage a, b, c;
        b.size.transpose();
        c.background = Qt::cyan;
        QTimer::singleShot(0, [] {
            auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
            CHECK(dialog);
            auto *save = dialog->findChild<QDialogButtonBox *>()->button(QDialogButtonBox::Save);
            auto *mode = dialog->findChild<QComboBox *>("pdfExportMode");
            auto *ranges = dialog->findChild<QLineEdit *>("pdfExportRanges");
            auto *page = dialog->findChild<QSpinBox *>("pdfExportPreviewPage");
            auto *dpi = dialog->findChild<QComboBox *>("pdfExportDpi");
            auto *vector = dialog->findChild<QCheckBox *>("pdfExportVectorInk");
            auto *progress = dialog->findChild<QProgressBar *>("pdfExportProgress");
            CHECK(mode && ranges && page && dpi && vector && progress && progress->maximum() == 100);
            mode->setCurrentIndex(1);
            page->setValue(2);
            const auto portrait = dialog->grab().toImage();
            page->setValue(1);
            dialog->grab();
            page->setValue(2);
            CHECK(dialog->grab().size() == portrait.size());
            mode->setCurrentIndex(2);
            mode->setCurrentIndex(3);
            ranges->setText("1,4");
            CHECK(!save->isEnabled());
            ranges->setText("3,1-1");
            CHECK(save->isEnabled() && page->maximum() == 2 && page->value() == 1);
            dpi->setEditText("2401");
            CHECK(!save->isEnabled());
            vector->setChecked(true);
            CHECK(save->isEnabled() && dpi->isHidden());
            vector->setChecked(false);
            dpi->setEditText("2400");
            CHECK(save->isEnabled() && !dpi->isHidden());
            dialog->reject();
        });
        exportPdfDialog(nullptr, {{a}, {b}, {c}}, 0);
    }

    static void legacyExport(const QString &path)
    {
        BoardDocument doc;
        BoardObject ink;
        for (int i = 0; i < 10000; ++i)
            ink.points.append({QPointF(i % 100, 42), 0.25});
        doc.pages.first().objects.append(ink);
        QString error;
        CHECK(saveBoard(path, doc, error, ProjectFormat::Compact));
        auto loaded = openBoard(path, error);
        CHECK(loaded && saveBoard(path, *loaded, error, ProjectFormat::LegacyJson));
        const auto plain = readFile(path);
        CHECK(plain.size() > 32768 && plain.startsWith('{'));
        ProjectFormat format = ProjectFormat::Standard;
        loaded = openBoard(path, error, nullptr, &format);
        CHECK(loaded && format == ProjectFormat::LegacyJson);
        CHECK(saveBoard(path, *loaded, error, format) && readFile(path) == plain);
        CHECK(saveBoard(path, *loaded, error) && readFile(path).size() < plain.size());
        CHECK(openBoard(path, error, nullptr, &format) && format == ProjectFormat::Standard);
    }

    static void precision(const QString &path)
    {
        BoardDocument doc;
        auto &page = doc.pages.first();
        page.background = Qt::transparent;
        page.name = QStringLiteral("测试 \"points\":[]");
        BoardObject text;
        text.kind = ObjectKind::Text;
        text.text = QStringLiteral("literal \"points\":[]\n\\test & 中文");
        text.points = {{{0, 0}, {}}};
        BoardObject ink;
        ink.points = {{{MaximumCoordinate, -MaximumCoordinate}, {}},
                      {{std::nextafter(1., 2.), 1.234567890123456e-20}, 0.},
                      {{-0.001234567890123456, 0.7}, std::nextafter(1., 0.)}};
        BoardObject image;
        image.kind = ObjectKind::Image;
        image.points = {{{5., 7.}, {}}, {{37., 41.}, {}}};
        image.image = QImage(32, 34, QImage::Format_ARGB32_Premultiplied);
        image.image.fill(Qt::cyan);
        image.imageRotation = 47.25;
        page.objects = {text, ink, image};
        QString error;
        CHECK(saveBoard(path, doc, error));
        auto loaded = openBoard(path, error);
        CHECK(loaded && loaded->pages.first().name == page.name);
        const auto compatible = readFile(path);
        CHECK(saveBoard(path, doc, error, ProjectFormat::Compact));
        const auto compact = readFile(path);
        ProjectFormat format = ProjectFormat::Standard;
        loaded = openBoard(path, error, nullptr, &format);
        CHECK(loaded && format == ProjectFormat::Compact && loaded->pages.first().background.alpha() == 0);
        CHECK(saveBoard(path, *loaded, error) && readFile(path) == compatible);
        for (int offset : {13, 17, 29, int(compact.size() - 1), -1}) {
            auto bad = compact;
            if (offset < 0)
                bad.chop(1);
            else
                bad[offset] ^= char(0x70);
            writeFile(path, bad);
            CHECK(!openBoard(path, error) && !error.isEmpty());
        }
        const auto &copy = loaded->pages.first().objects;
        CHECK(copy.size() == 3 && copy[2].imageRotation == image.imageRotation);
        CHECK(copy[2].image.pixelColor(10, 10) == QColor(Qt::cyan));
        CHECK(copy[0].text == text.text && copy[1].points.size() == ink.points.size());
        for (int i = 0; i < ink.points.size(); ++i) {
            CHECK(copy[1].points[i].position.x() == ink.points[i].position.x());
            CHECK(copy[1].points[i].position.y() == ink.points[i].position.y());
            CHECK(copy[1].points[i].pressure == ink.points[i].pressure);
        }
    }

    static void capacity(PenInput &input, const QString &folder, const QString &sample)
    {
        BoardDocument data;
        auto &objects = data.pages[0].objects;
        QString error;
        const auto path = folder + "/capacity.canvasfabric";
        BoardObject text;
        text.kind = ObjectKind::Text;
        text.points = {{{0, 0}, {}}};
        text.text = QString(4000, 'a');
        objects.append(text);
        CHECK(saveBoard(path, data, error));
        const auto baseSize = QFileInfo(path).size();
        text.id = QUuid::createUuid();
        objects.append(text);
        CHECK(saveBoard(path, data, error));
        const auto step = QFileInfo(path).size() - baseSize;
        qint64 actual = baseSize + step;
        while (actual < MaximumFileBytes + 10) {
            text.id = QUuid::createUuid();
            objects.append(text);
            actual += step;
        }
        for (int i = 0; actual > MaximumFileBytes - 1; ++i) {
            auto &value = objects[i].text;
            const auto reduce = std::min<qint64>(value.size() - 1, actual - MaximumFileBytes + 1);
            value.chop(reduce);
            actual -= reduce;
        }
        for (int delta : {-1, 0, 1}) {
            if (delta != -1)
                objects.last().text.append('b');
            const bool saved = saveBoard(path, data, error);
            CHECK(saved == (delta <= 0));
            const auto copy = openBoard(path, error);
            CHECK(copy && copy->pages.first().objects.last().text.size() == (delta < 0 ? 4000 : 4001));
            qInfo() << "capacity delta" << delta << "saved" << saved;
        }
        {
            BoardCanvas full(input);
            full.setDocument(data, false);
            ProjectRecovery failed;
            failed.setFolder(folder + "/oversized");
            CHECK(!failed.synchronize(full, true) && !failed.lastError().isEmpty());
            CHECK(!failed.lastSuccess().isValid() && !failed.savedRevision());
        }
        const auto parts = saveBoardParts(folder, data, error);
        CHECK(!parts.isEmpty());
        qsizetype count = 0;
        const auto files = QDir(parts).entryList(QDir::Files);
        CHECK(files.size() == 2);
        for (const auto &file : files) {
            const auto piece = openBoard(QDir(parts).filePath(file), error);
            CHECK(piece);
            for (const auto &object : piece->pages.first().objects)
                CHECK(object.id == objects.at(count++).id);
        }
        CHECK(count == objects.size());
        auto original = openBoard(sample, error);
        CHECK(original);
        BoardCanvas board(input);
        board.setDocument(*original);
        for (int i = 0; i < 4; ++i) {
            board.setPageIndex(0);
            CHECK(board.duplicatePage(error));
        }
        board.setPageIndex(0);
        auto revision = board.revision();
        CHECK(!board.duplicatePage(error) && !error.isEmpty());
        CHECK(board.revision() == revision && board.pageIndex() == 0 && board.document().pages.size() == 9);
        CHECK(saveBoard(path, board.document(), error));
        ProjectRecovery recovery;
        recovery.setFolder(folder + "/recovery");
        CHECK(recovery.synchronize(board, true));
        BoardCanvas restored(input);
        CHECK(recovery.restore(restored, false) && restored.document().pages.size() == 9);
        qInfo() << "PASS parts reopened in order, tenth page rejected without changing history, nine pages restored";
    }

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
    canvasfabric::BoardEditingTest::exportOptions();
    if (argc == 3 && QByteArray(argv[1]) == "--capacity")
        canvasfabric::BoardEditingTest::capacity(input, dir.path(), app.arguments().last());
    canvasfabric::BoardEditingTest::legacyExport(dir.filePath("legacy.canvasfabric"));
    canvasfabric::BoardEditingTest::precision(dir.filePath("numbers.canvasfabric"));
    canvasfabric::BoardEditingTest::recoveryFailures(input, dir.path());
    canvasfabric::BoardEditingTest::shrinking(input, dir.filePath("shrink.canvasfabric"));
    return 0;
}
