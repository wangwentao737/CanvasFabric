#include "board_export.h"
#include "ui_language.h"

#include "dialog_style.h"
#include "ui_theme.h"

#include <QBitArray>
#include <QCache>
#include <QCheckBox>
#include <QMutex>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFutureWatcher>
#include <QHBoxLayout>
#include <QIntValidator>
#include <QLabel>
#include <QLineEdit>
#include <QLocale>
#include <QMessageBox>
#include <QPageLayout>
#include <QPainter>
#include <QPdfWriter>
#include <QProgressBar>
#include <QPromise>
#include <QPushButton>
#include <QRegularExpression>
#include <QSaveFile>
#include <QScreen>
#include <QScrollArea>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QTimer>
#include <QThreadPool>
#include <QVBoxLayout>
#include <QtConcurrentRun>
#include <QtMath>

#include <algorithm>
#include <limits>
#include <memory>

namespace canvasfabric {
namespace {

constexpr qreal MarginMm = 10;
constexpr qreal GapMm = 4;
constexpr int PdfResolution = 300;
constexpr int MinimumPdfInkDpi = 300;
constexpr int MaximumPdfInkDpi = 2400;
constexpr int MaxInkBandPixels = 8 * 1024 * 1024;
constexpr qsizetype PdfVectorBudget = 30'000;
constexpr qsizetype PdfStrokeRunBudget = 2'500;
enum class ExportMode { Current, Paged, Collage, Range };

QList<int> selectedPages(const QString &input, int count)
{
    static const QRegularExpression item(QStringLiteral("^([0-9]+)(?:\\s*[-–—~]\\s*([0-9]+))?$"));
    const auto text = input.normalized(QString::NormalizationForm_KC).replace(u'、', u',');
    QBitArray selected(count);
    for (const auto &part : text.split(u',')) {
        const auto match = item.match(part.trimmed());
        if (!match.hasMatch())
            return {};
        const int first = match.captured(1).toInt();
        const int last = match.hasCaptured(2) ? match.captured(2).toInt() : first;
        if (first < 1 || last < first || last > count)
            return {};
        selected.fill(true, first - 1, last);
    }
    QList<int> pages;
    for (int index = 0; index < count; ++index)
        if (selected.testBit(index))
            pages.append(index);
    return pages;
}

struct Sheet {
    QPageLayout::Orientation orientation = QPageLayout::Portrait;
    QSizeF sizeMm{210, 297};
    QSizeF usable() const { return sizeMm - QSizeF(2 * MarginMm, 2 * MarginMm); }
    QList<QRectF> cells;
    QList<QRectF> crops;
    qreal smallestScale = 0;
};

QRectF cropFor(const ExportTile &tile)
{
    return tile.desktop && !tile.screen.isNull() ? QRectF(QPointF(), tile.page.size) : pageBounds(tile.page);
}

Sheet compose(const QList<ExportTile> &tiles, QList<QRectF> crops = {})
{
    Sheet best;
    QSizeF largest(1, 1);
    if (crops.isEmpty()) {
        crops.reserve(tiles.size());
        for (const auto &tile : tiles)
            crops.append(cropFor(tile));
    }
    for (const auto &crop : std::as_const(crops))
        largest = largest.expandedTo(crop.size());
    int columns = 1;
    int rows = 1;
    const int total = static_cast<int>(tiles.size());
    for (const auto orientation : {QPageLayout::Portrait, QPageLayout::Landscape}) {
        Sheet candidate;
        candidate.orientation = orientation;
        if (orientation == QPageLayout::Landscape)
            candidate.sizeMm.transpose();
        const auto space = candidate.usable();
        for (int cols = 1; cols <= total; ++cols) {
            const int candidateRows = (total + cols - 1) / cols;
            const qreal gap = std::min({GapMm, space.width() / (2 * cols), space.height() / (2 * candidateRows)});
            const qreal width = (space.width() - (cols - 1) * gap) / cols;
            const qreal height = (space.height() - (candidateRows - 1) * gap) / candidateRows;
            const qreal scale = std::min(width / largest.width(), height / largest.height());
            if (scale > best.smallestScale || best.smallestScale == 0) {
                best = candidate;
                best.smallestScale = scale;
                columns = cols;
                rows = candidateRows;
            }
        }
    }
    if (total == 0)
        return best;
    best.crops = std::move(crops);
    const auto space = best.usable();
    const qreal gap = std::min({GapMm, space.width() / (2 * columns), space.height() / (2 * rows)});
    const qreal width = (space.width() - (columns - 1) * gap) / columns;
    const qreal height = (space.height() - (rows - 1) * gap) / rows;
    best.smallestScale = std::min(width / largest.width(), height / largest.height());
    for (int index = 0; index < total; ++index) {
        best.cells.append(QRectF(QPointF((index % columns) * (width + gap),
                                        (index / columns) * (height + gap)), QSizeF(width, height)));
    }
    return best;
}

// A cache belongs to one immutable export snapshot. Each page ID identifies
// its geometry for that lifetime. Capturing the desktop changes the crop.
class SheetCache {
public:
    Sheet get(const QList<ExportTile> &tiles)
    {
        QList<QUuid> ids;
        for (const auto &tile : tiles)
            ids.append(tile.page.id);
        const Key key{ids, tiles.first().desktop && !tiles.first().screen.isNull()};
        {
            QMutexLocker lock(&mutex_);
            const auto found = sheets_.constFind(key);
            if (found != sheets_.cend())
                return found.value();
        }
        // Do not hold the lock while computing outlines in the estimate worker.
        QList<QRectF> crops;
        if (tiles.size() > 1)
            for (const auto &tile : tiles)
                crops.append(get({tile}).crops.first());
        auto sheet = compose(tiles, std::move(crops));
        QMutexLocker lock(&mutex_);
        sheets_.insert(key, sheet);
        return sheet;
    }

private:
    using Key = QPair<QList<QUuid>, bool>;
    QMutex mutex_;
    QHash<Key, Sheet> sheets_;
};

struct PdfProgress {
    QPromise<QString> *task = nullptr;
    qreal total = 0;
    qreal done = 0;
    int last = 0;

    void advance(qreal units)
    {
        if (!task)
            return;
        done += units;
        const auto percent = std::min(97, int(97 * done / total));
        if (percent > last) {
            last = percent;
            task->setProgressValue(percent);
        }
    }
};

qsizetype endOfStrokeRun(const QList<BoardObject> &objects, qsizetype first, qsizetype &cost)
{
    auto end = first;
    cost = 0;
    do {
        cost += std::max<qsizetype>(8, objects.at(end++).points.size());
    } while (end < objects.size() && objects.at(end).kind == ObjectKind::Stroke);
    return end;
}

struct InkRaster {
    QRectF bounds;
    QSize pixels;
    QList<QRectF> objectBounds;

    QRectF area(const QRect &pixelsRect) const
    {
        const auto sx = bounds.width() / pixels.width();
        const auto sy = bounds.height() / pixels.height();
        return {bounds.x() + pixelsRect.x() * sx, bounds.y() + pixelsRect.y() * sy,
                pixelsRect.width() * sx, pixelsRect.height() * sy};
    }

    QRectF band(int top, int bottom) const
    {
        const auto unitsPerPixel = bounds.height() / pixels.height();
        return {bounds.left(), bounds.top() + top * unitsPerPixel, bounds.width(), (bottom - top) * unitsPerPixel};
    }
};

InkRaster planInkRaster(const QList<BoardObject> &objects, qsizetype first, qsizetype end,
                        const QRectF &crop, QSizeF pixelsPerUnit)
{
    InkRaster plan;
    plan.objectBounds.reserve(end - first);
    for (auto i = first; i < end; ++i) {
        const auto box = objects.at(i).approximateBounds();
        plan.bounds = plan.bounds.united(box);
        plan.objectBounds.append(box);
    }
    const qreal dx = 2 / pixelsPerUnit.width();
    const qreal dy = 2 / pixelsPerUnit.height();
    plan.bounds = plan.bounds.adjusted(-dx, -dy, dx, dy).intersected(crop);
    if (!plan.bounds.isEmpty()) {
        plan.pixels = QSize(std::max(1, qCeil(plan.bounds.width() * pixelsPerUnit.width())),
                            std::max(1, qCeil(plan.bounds.height() * pixelsPerUnit.height())));
    }
    return plan;
}

void renderInkBand(QImage &image, const InkRaster &plan, const QRectF &padded,
                   const QList<BoardObject> &objects, qsizetype first, BoardGeometryCache *geometry)
{
    image.fill(Qt::transparent);
    QPainter raster(&image);
    raster.setRenderHint(QPainter::Antialiasing);
    raster.scale(plan.pixels.width() / plan.bounds.width(), plan.pixels.height() / plan.bounds.height());
    raster.translate(-padded.topLeft());
    for (qsizetype i = 0; i < plan.objectBounds.size(); ++i) {
        if (plan.objectBounds.at(i).intersects(padded))
            paintObject(raster, objects.at(first + i), geometry);
    }
}

struct InkBand {
    QRect pixels;
    QRectF clip;
};

QList<InkBand> inkBands(const InkRaster &plan)
{
    constexpr int edge = 2;
    const int width = plan.pixels.width(), height = plan.pixels.height();
    const int rows = std::max(1, MaxInkBandPixels / width - 2 * edge);
    const qreal sx = width / plan.bounds.width(), sy = height / plan.bounds.height();
    QList<QRect> boxes;
    boxes.reserve(plan.objectBounds.size());
    for (const auto &bounds : plan.objectBounds) {
        const auto b = bounds.intersected(plan.bounds).translated(-plan.bounds.topLeft());
        if (!b.isEmpty())
            boxes.append(QRectF(b.x() * sx, b.y() * sy, b.width() * sx, b.height() * sy)
                         .toAlignedRect().adjusted(-edge, -edge, edge, edge));
    }
    // Keep the same pixel grid throughout. Only split a strip if it avoids
    // substantial empty space, since each PDF image has a stream and mask.
    const auto occupied = [&](int top, int bottom) {
        const QRect strip(0, top, width, bottom - top);
        QRect used;
        for (const auto &box : std::as_const(boxes))
            used |= box & strip;
        return used;
    };
    const auto area = [](QRect box) { return qint64(box.width()) * box.height(); };
    QList<InkBand> bands;
    const auto add = [&](QRect used) {
        if (!used.isEmpty()) {
            const auto padded = used.adjusted(0, -edge, 0, edge).intersected(QRect({}, plan.pixels));
            bands.append({padded, plan.band(used.y(), used.y() + used.height())});
        }
    };
    for (int top = 0; top < height; top += rows) {
        const int bottom = std::min(height, top + rows);
        const auto full = occupied(top, bottom);
        if (area(full) > 512 * 1024) {
            const int mid = (top + bottom) / 2;
            const auto a = occupied(top, mid), b = occupied(mid, bottom);
            if ((area(a) + area(b)) * 4 < area(full) * 3) {
                add(a);
                add(b);
                continue;
            }
        }
        add(full);
    }
    return bands;
}

struct InkJob {
    InkRaster plan;
    InkBand band;
    qsizetype first, end;
    qreal work;
    QFuture<QImage> result;
};

void drawTileContent(QPainter &painter, const ExportTile &tile, const QRectF &crop, int inkDpi,
                     PdfProgress *progress)
{
    if (!tile.screen.isNull())
        painter.drawImage(QRectF(QPointF(), tile.page.size), tile.screen);
    else
        painter.fillRect(crop, tile.desktop ? tile.inkBackground : tile.page.background);
    const auto &objects = tile.page.objects;
    if (!inkDpi) {
        if (progress) {
            for (const auto &object : objects) {
                if (object.kind == ObjectKind::Stroke)
                    painter.fillPath(pdfInkOutline(object.points, object.brush), object.color);
                else
                    paintObject(painter, object);
                progress->advance(1);
            }
        } else {
            paintObjects(painter, objects);
        }
        return;
    }

    // Raster workers own only their images. The caller alone writes to the PDF,
    // painting intervening vector objects just before the following image.
    QThreadPool pool;
    pool.setMaxThreadCount(2);
    bool parallel = QThread::idealThreadCount() > 2;
    QList<InkJob> pending;
    const auto render = [&objects](const InkRaster &plan, const InkBand &band, qsizetype first) {
        QImage image(band.pixels.size(), QImage::Format_ARGB32_Premultiplied);
        if (!image.isNull())
            renderInkBand(image, plan, plan.area(band.pixels), objects, first, nullptr);
        return image;
    };
    qsizetype painted = 0;
    const auto paintUntil = [&](qsizetype end) {
        while (painted < end) {
            paintObject(painter, objects.at(painted++));
            progress->advance(1);
        }
    };
    const auto submit = [&] {
        const auto job = pending.takeFirst();
        paintUntil(job.first);
        painted = job.end;
        auto image = job.result.isValid() ? job.result.result() : render(job.plan, job.band, job.first);
        painter.save();
        painter.setClipRect(job.band.clip, Qt::IntersectClip);
        if (image.isNull()) {
            parallel = false;
            // Avoid drawing previous bands twice if an allocation failed mid-run.
            for (qsizetype i = 0; i < job.plan.objectBounds.size(); ++i)
                if (job.plan.objectBounds.at(i).intersects(job.band.clip))
                    paintObject(painter, objects.at(job.first + i));
        } else {
            painter.drawImage(job.plan.area(job.band.pixels), image);
        }
        painter.restore();
        progress->advance(job.work);
    };
    const auto flush = [&] {
        while (!pending.isEmpty())
            submit();
    };
    const auto transform = painter.deviceTransform();
    const auto scale = QSizeF(transform.m11(), transform.m22()) * (qreal(inkDpi) / PdfResolution);
    for (qsizetype first = 0; first < objects.size();) {
        qsizetype cost = 0;
        const auto end = objects.at(first).kind == ObjectKind::Stroke
            ? endOfStrokeRun(objects, first, cost) : first + 1;
        if (cost >= PdfStrokeRunBudget) {
            const auto plan = planInkRaster(objects, first, end, crop, scale);
            if (!plan.bounds.isEmpty()) {
                const auto bands = inkBands(plan);
                for (const auto &band : bands) {
                    // At most two 8 Mi-pixel buffers (64 MiB total) in flight.
                    if (pending.size() == 2)
                        submit();
                    InkJob job{plan, band, first, end, qreal(end - first) / bands.size(), {}};
                    if (parallel && qint64(plan.pixels.width()) * plan.pixels.height() <= 32LL * MaxInkBandPixels)
                        job.result = QtConcurrent::run(&pool, render, plan, band, first);
                    pending.append(std::move(job));
                    if (!parallel)
                        flush();
                }
            }
        }
        first = end;
    }
    flush();
    paintUntil(objects.size());
}

bool densePdfSheet(const QList<ExportTile> &tiles)
{
    qsizetype remaining = PdfVectorBudget;
    for (const auto &tile : tiles) {
        for (const auto &object : tile.page.objects) {
            const auto count = object.kind == ObjectKind::Text ? object.text.size() : object.points.size();
            remaining -= std::max<qsizetype>(8, count);
            if (remaining < 0)
                return true;
        }
    }
    return false;
}

qreal estimatedImageBytes(const QImage &image)
{
    if (image.isNull())
        return 0;
    // Sample consecutive scanlines from across the image to account for lossless compression.
    const int blocks = std::min(4, image.height());
    const int rows = std::min(16, image.height() / blocks);
    QByteArray sample;
    sample.reserve(image.width() * rows * blocks * 3);
    for (int block = 0; block < blocks; ++block) {
        const int top = (image.height() - rows) * block / std::max(1, blocks - 1);
        const auto strip = image.copy(0, top, image.width(), rows).convertToFormat(QImage::Format_RGB888);
        for (int y = 0; y < strip.height(); ++y)
            sample.append(reinterpret_cast<const char *>(strip.constScanLine(y)), strip.width() * 3);
    }
    const qreal compressed = qCompress(sample, 5).size() * qreal(image.height()) / (rows * blocks);
    return compressed * (image.hasAlphaChannel() ? 1.15 : 1.0) + 400;
}

qreal estimatedInkBytes(const QList<BoardObject> &objects, qsizetype first, const InkRaster &plan,
                        const QPromise<qint64> &task)
{
    if (plan.bounds.isEmpty())
        return 0;
    const int width = plan.pixels.width();
    const int height = plan.pixels.height();
    const int blocks = std::min(6, height);
    const int rows = std::min(24, height / blocks);
    QImage band(QSize(width, rows), QImage::Format_ARGB32_Premultiplied);
    if (band.isNull())
        return qreal(width) * height * 0.1;
    QByteArray rgb;
    QByteArray alpha;
    rgb.reserve(width * rows * blocks * 3);
    alpha.reserve(width * rows * blocks);
    BoardGeometryCache geometry;
    for (int block = 0; block < blocks; ++block) {
        if (task.isCanceled())
            return 0;
        const int top = ((2 * block + 1) * height / blocks - rows) / 2;
        renderInkBand(band, plan, plan.band(top, top + rows), objects, first, &geometry);
        const auto colors = band.convertToFormat(QImage::Format_RGB888);
        for (int y = 0; y < rows; ++y) {
            rgb.append(reinterpret_cast<const char *>(colors.constScanLine(y)), width * 3);
            const auto *pixels = reinterpret_cast<const QRgb *>(band.constScanLine(y));
            for (int x = 0; x < width; ++x)
                alpha.append(char(qAlpha(pixels[x])));
        }
    }
    const auto sampled = qCompress(rgb, 5).size() + qCompress(alpha, 5).size();
    return 800 + sampled * qreal(height) / (rows * blocks);
}

qint64 estimatedPdfBytes(const QList<ExportTile> &tiles, bool paged, bool vectorInk, int dpi,
                         const QPromise<qint64> &task, SheetCache &cache)
{
    qreal bytes = 1800;
    QSet<qint64> images;
    const auto addImage = [&](const QImage &image) {
        if (!image.isNull() && !images.contains(image.cacheKey())) {
            images.insert(image.cacheKey());
            bytes += estimatedImageBytes(image);
        }
    };
    const auto addSheet = [&](const QList<ExportTile> &sheetTiles) {
        if (task.isCanceled())
            return;
        bytes += 600;
        const auto sheet = cache.get(sheetTiles);
        const bool compact = !vectorInk && densePdfSheet(sheetTiles);
        for (qsizetype index = 0; index < sheetTiles.size(); ++index) {
            const auto &tile = sheetTiles.at(index);
            const auto &objects = tile.page.objects;
            const auto &crop = sheet.crops.at(index);
            const auto &cell = sheet.cells.at(index);
            const qreal pixelsPerUnit = std::min(cell.width() / crop.width(), cell.height() / crop.height()) * dpi / 25.4;
            addImage(tile.screen);
            for (qsizetype first = 0; first < objects.size();) {
                if (task.isCanceled())
                    return;
                const auto &object = objects.at(first);
                if (object.kind == ObjectKind::Image) {
                    addImage(object.image);
                } else if (object.kind == ObjectKind::Text) {
                    bytes += 70 * object.text.size();
                } else if (object.kind != ObjectKind::Stroke) {
                    bytes += 100;
                } else {
                    qsizetype cost = 0;
                    const auto end = endOfStrokeRun(objects, first, cost);
                    if (compact && cost >= PdfStrokeRunBudget) {
                        const auto plan = planInkRaster(objects, first, end, crop, {pixelsPerUnit, pixelsPerUnit});
                        bytes += estimatedInkBytes(objects, first, plan, task);
                    } else {
                        qsizetype samples = 0;
                        for (auto i = first; i < end; ++i)
                            samples += objects.at(i).points.size();
                        bytes += 85 * samples + 22 * (end - first);
                    }
                    first = end;
                    continue;
                }
                ++first;
            }
        }
    };
    if (paged) {
        for (const auto &tile : tiles)
            addSheet({tile});
    } else {
        addSheet(tiles);
    }
    return qRound64(bytes);
}

void drawTile(QPainter &painter, const ExportTile &tile, const QRectF &crop, const QRectF &target, int inkDpi,
              PdfProgress *progress = nullptr)
{
    const qreal scale = std::min(target.width() / crop.width(), target.height() / crop.height());
    const QSizeF content = crop.size() * scale;
    const QRectF placement(target.center() - QPointF(content.width() / 2, content.height() / 2), content);
    painter.save();
    painter.setClipRect(placement, Qt::IntersectClip);
    painter.translate(placement.topLeft());
    painter.scale(scale, scale);
    painter.translate(-crop.topLeft());
    drawTileContent(painter, tile, crop, inkDpi, progress);
    if (progress)
        progress->advance(1);
    painter.restore();
}

void drawContent(QPainter &painter, const QRectF &target, const Sheet &sheet, const QList<ExportTile> &tiles,
                 int inkDpi = 0, PdfProgress *progress = nullptr)
{
    painter.save();
    painter.setRenderHints(QPainter::Antialiasing | QPainter::SmoothPixmapTransform);
    painter.translate(target.topLeft());
    const auto usable = sheet.usable();
    painter.scale(target.width() / usable.width(), target.height() / usable.height());
    for (qsizetype i = 0; i < tiles.size(); ++i)
        drawTile(painter, tiles.at(i), sheet.crops.at(i), sheet.cells.at(i), inkDpi, progress);
    painter.restore();
}

bool writePdf(const QString &fileName, const QList<ExportTile> &tiles, bool paged, QString &error,
              bool vectorInk, int dpi, SheetCache *cache = nullptr, QPromise<QString> *task = nullptr)
{
    PdfProgress progress{task};
    if (task) {
        // Qt coalesces intermediate updates. Mark the end of drawing as the
        // range maximum so even a fast export reports the file-writing stage.
        // Only the finished handler may advance the UI to 100 after commit.
        task->setProgressRange(0, 98);
        for (const auto &tile : tiles)
            progress.total += 1 + tile.page.objects.size();
    }
    if (tiles.isEmpty()) {
        error = uiText("没有要导出的板页。");
        return false;
    }
    if (!vectorInk && (dpi < MinimumPdfInkDpi || dpi > MaximumPdfInkDpi)) {
        error = uiText("请输入 %1 至 %2 的 DPI。").arg(MinimumPdfInkDpi).arg(MaximumPdfInkDpi);
        return false;
    }
    QSaveFile file(fileName);
    if (!file.open(QIODevice::WriteOnly)) {
        error = file.errorString();
        return false;
    }
    bool painted = false;
    {
        QPdfWriter writer(&file);
        writer.setTitle(uiText("CanvasFabric 板书"));
        writer.setCreator(QStringLiteral("CanvasFabric"));
        writer.setResolution(PdfResolution);
        const auto layout = [&writer](const Sheet &sheet) {
            return writer.setPageLayout(QPageLayout(QPageSize(QPageSize::A4), sheet.orientation,
                QMarginsF(MarginMm, MarginMm, MarginMm, MarginMm), QPageLayout::Millimeter));
        };
        auto sheetTiles = paged ? QList<ExportTile>{tiles.first()} : tiles;
        auto sheet = cache ? cache->get(sheetTiles) : compose(sheetTiles);
        if (layout(sheet)) {
            QPainter painter(&writer);
            if (painter.isActive()) {
                painter.setRenderHint(QPainter::LosslessImageRendering);
                drawContent(painter, QRectF(0, 0, writer.width(), writer.height()), sheet, sheetTiles,
                            !vectorInk && densePdfSheet(sheetTiles) ? dpi : 0, &progress);
                bool complete = true;
                for (qsizetype index = 1; paged && index < tiles.size(); ++index) {
                    sheetTiles = {tiles.at(index)};
                    sheet = cache ? cache->get(sheetTiles) : compose(sheetTiles);
                    if (!layout(sheet) || !writer.newPage()) {
                        complete = false;
                        break;
                    }
                    drawContent(painter, QRectF(0, 0, writer.width(), writer.height()), sheet, sheetTiles,
                                !vectorInk && densePdfSheet(sheetTiles) ? dpi : 0, &progress);
                }
                if (task && complete)
                    task->setProgressValue(98);
                painted = painter.end() && complete;
            }
        }
    }
    if (!painted || file.error() != QFileDevice::NoError) {
        error = file.error() != QFileDevice::NoError ? file.errorString() : uiText("无法绘制 PDF。");
        return false;
    }
    if (!file.commit()) {
        error = file.errorString();
        return false;
    }
    return true;
}

class PaperPreview final : public QWidget {
public:
    using QWidget::QWidget;

    void updatePreview(Sheet sheet, QList<ExportTile> tiles)
    {
        sheet_ = std::move(sheet);
        tiles_ = std::move(tiles);
        update();
    }

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        theme::drawPreviewSurface(painter, rect());
        if (tiles_.isEmpty())
            return;
        const qreal scale = std::min((width() - 36) / sheet_.sizeMm.width(),
                                     (height() - 30) / sheet_.sizeMm.height());
        if (scale <= 0)
            return;
        const auto size = sheet_.sizeMm * scale;
        const QRectF paper(QPointF((width() - size.width()) / 2, (height() - size.height()) / 2), size);
        theme::drawPreviewPaper(painter, paper);
        const qreal margin = MarginMm * scale;
        const auto target = paper.adjusted(margin, margin, -margin, -margin);
        const qreal dpr = devicePixelRatioF();
        const auto pixels = (target.size() * dpr).toSize();
        const auto &first = tiles_.first();
        // Preview uses vector ink, so changing the output DPI never invalidates it.
        // The only multi-page preview is the full snapshot collage.
        const auto key = QStringLiteral("%1/%2/%3/%4/%5/%6")
            .arg(first.page.id.toString()).arg(tiles_.size()).arg(first.screen.cacheKey())
            .arg(first.inkBackground.rgba()).arg(pixels.width()).arg(pixels.height());
        if (const auto *cached = thumbnails_.object(key)) {
            painter.drawImage(target, *cached);
            return;
        }
        QImage image(pixels, QImage::Format_ARGB32_Premultiplied);
        if (image.isNull()) {
            drawContent(painter, target, sheet_, tiles_);
            return;
        }
        image.fill(Qt::transparent);
        QPainter thumbnail(&image);
        drawContent(thumbnail, image.rect(), sheet_, tiles_);
        thumbnail.end();
        painter.drawImage(target, image);
        thumbnails_.insert(key, new QImage(image), image.sizeInBytes());
    }

private:
    QCache<QString, QImage> thumbnails_{24 * 1024 * 1024};
    Sheet sheet_;
    QList<ExportTile> tiles_;
};

class PdfExportDialog final : public QDialog {
public:
    using QDialog::QDialog;
    bool saving = false;

    void reject() override
    {
        if (!saving)
            QDialog::reject();
    }
};

} // namespace

QString chooseExportPath(QWidget *parent, const QString &title, const QString &extension)
{
    return chooseCanvasFile(parent, title, QStringLiteral("CanvasFabric.%1").arg(extension),
                            QStringLiteral("%1 (*.%2)").arg(extension.toUpper(), extension),
                            QFileDialog::AcceptSave, extension);
}

void exportPdfDialog(QWidget *parent, QList<ExportTile> tiles, int currentPage,
                     std::function<QImage()> captureBackground)
{
    if (tiles.isEmpty())
        return;
    currentPage = std::clamp(currentPage, 0, static_cast<int>(tiles.size() - 1));
    const bool desktop = tiles.at(currentPage).desktop;
    PdfExportDialog dialog(parent);
    dialog.setWindowTitle(uiText("导出 PDF"));
    QSize initial(875, 710);
    if (auto *display = dialog.screen())
        initial = initial.boundedTo(display->availableGeometry().size() - QSize(70, 85));
    styleCanvasDialog(dialog, initial);
    auto *layout = canvasDialogLayout(dialog, dialog.windowTitle(),
        desktop ? uiText("可只保存墨迹，也可把桌面背景一并导出。")
                : QString{});
    auto *body = new QHBoxLayout;
    body->setSpacing(12);
    layout->addLayout(body, 1);
    auto *preview = new PaperPreview;
    preview->setMinimumSize(280, 220);
    body->addWidget(preview, 1);
    auto *optionsArea = new QScrollArea(&dialog);
    optionsArea->setFrameShape(QFrame::NoFrame);
    optionsArea->setWidgetResizable(true);
    optionsArea->setMinimumWidth(255);
    optionsArea->setMaximumWidth(298);
    optionsArea->viewport()->setAutoFillBackground(false);
    auto *optionsCard = new QFrame;
    optionsCard->setObjectName(QStringLiteral("dialogCard"));
    auto *options = new QVBoxLayout(optionsCard);
    options->setContentsMargins(15, 14, 15, 14);
    options->setSpacing(8);
    optionsArea->setWidget(optionsCard);
    optionsCard->setAutoFillBackground(false);
    body->addWidget(optionsArea);
    auto *progressRow = new QWidget(&dialog);
    auto *progressLayout = new QHBoxLayout(progressRow);
    progressLayout->setContentsMargins(0, 0, 0, 0);
    auto *progress = new QProgressBar(progressRow);
    progress->setObjectName(QStringLiteral("pdfExportProgress"));
    progress->setRange(0, 100);
    progress->setTextVisible(false);
    progress->setFixedHeight(14);
    auto *progressLabel = new QLabel(uiText("正在导出 PDF…"), progressRow);
    progressLabel->setObjectName(QStringLiteral("dialogHint"));
    progress->setAccessibleName(progressLabel->text());
    progressLayout->addWidget(progress, 1);
    progressLayout->addWidget(progressLabel);
    layout->addWidget(progressRow);
    progressRow->hide();
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Save | QDialogButtonBox::Cancel);
    auto *save = buttons->button(QDialogButtonBox::Save);
    save->setText(uiText("保存 PDF…"));
    save->setDefault(true);
    buttons->button(QDialogButtonBox::Cancel)->setText(uiText("取消"));
    buttons->button(QDialogButtonBox::Cancel)->setAutoDefault(false);
    layout->addWidget(buttons);

    auto *range = new CanvasComboBox(optionsCard);
    range->setObjectName(QStringLiteral("pdfExportMode"));
    range->addItem(uiText("当前板页"), static_cast<int>(ExportMode::Current));
    range->addItem(uiText("全部板页逐页导出"), static_cast<int>(ExportMode::Paged));
    range->addItem(uiText("全部板页合为一页"), static_cast<int>(ExportMode::Collage));
    range->addItem(uiText("指定页码范围"), static_cast<int>(ExportMode::Range));
    auto *pageRanges = new QLineEdit(QString::number(currentPage + 1), optionsCard);
    pageRanges->setObjectName(QStringLiteral("pdfExportRanges"));
    pageRanges->setAccessibleName(uiText("指定页码范围"));
    pageRanges->setPlaceholderText(QStringLiteral("2-5, 8"));
    pageRanges->setMaxLength(2048);
    auto *pageHint = new QLabel(uiText("例如 2-5, 8。按板页顺序导出。"), optionsCard);
    pageHint->setObjectName(QStringLiteral("dialogHint"));
    pageHint->setWordWrap(true);
    auto *background = new QCheckBox(uiText("包含当前屏幕背景"), optionsCard);
    auto *retry = new QPushButton(uiText("重新捕获"), optionsCard);
    auto *color = new CanvasComboBox(optionsCard);
    color->addItem(uiText("浅色底"), QColor(Qt::white));
    color->addItem(uiText("深色底"), QColor(24, 29, 35));
    auto *optionTitle = new QLabel(desktop ? uiText("背景选项") : uiText("导出范围"), optionsCard);
    optionTitle->setObjectName(QStringLiteral("dialogSection"));
    options->addWidget(optionTitle);
    if (desktop) {
        options->addWidget(background);
        options->addWidget(retry);
        auto *colorLabel = new QLabel(uiText("纯墨迹底色"), optionsCard);
        colorLabel->setObjectName(QStringLiteral("dialogHint"));
        options->addWidget(colorLabel);
        options->addWidget(color);
        background->setEnabled(static_cast<bool>(captureBackground));
    } else {
        options->addWidget(range);
        options->addWidget(pageRanges);
        options->addWidget(pageHint);
    }
    auto *navigation = new QWidget(optionsCard);
    auto *nav = new QVBoxLayout(navigation);
    nav->setContentsMargins(0, 3, 0, 5);
    nav->setSpacing(6);
    auto *previewTitle = new QLabel(uiText("PDF 预览页"));
    previewTitle->setObjectName(QStringLiteral("dialogSection"));
    nav->addWidget(previewTitle);
    auto *step = new QHBoxLayout;
    nav->addLayout(step);
    auto *previous = new QPushButton(QStringLiteral("‹"));
    auto *next = new QPushButton(QStringLiteral("›"));
    previous->setAccessibleName(uiText("上一页"));
    next->setAccessibleName(uiText("下一页"));
    for (auto *button : {previous, next}) {
        button->setFixedWidth(36);
        button->setStyleSheet(QStringLiteral("QPushButton { padding: 3px; font-size: 14pt; }"));
        button->setAutoDefault(false);
    }
    auto *previewPage = new QSpinBox;
    previewPage->setObjectName(QStringLiteral("pdfExportPreviewPage"));
    previewPage->setAccessibleName(previewTitle->text());
    previewPage->setAlignment(Qt::AlignCenter);
    previewPage->setButtonSymbols(QAbstractSpinBox::NoButtons);
    previewPage->setKeyboardTracking(false);
    previewPage->setRange(1, static_cast<int>(tiles.size()));
    previewPage->setValue(currentPage + 1);
    previewPage->setSuffix(QStringLiteral(" / %1").arg(tiles.size()));
    step->addWidget(previous);
    step->addWidget(previewPage, 1);
    step->addWidget(next);
    options->addWidget(navigation);
    auto *vectorInk = new QCheckBox(uiText("保留矢量笔迹"), optionsCard);
    vectorInk->setObjectName(QStringLiteral("pdfExportVectorInk"));
    vectorInk->setToolTip(uiText("适合大幅放大查看。笔迹较多时，文件可能更大，打开可能更慢。"));
    options->addWidget(vectorInk);
    auto *dpiLabel = new QLabel(uiText("笔迹 DPI"), optionsCard);
    dpiLabel->setObjectName(QStringLiteral("dialogSection"));
    auto *dpi = new CanvasComboBox(optionsCard);
    dpi->setObjectName(QStringLiteral("pdfExportDpi"));
    dpi->setAccessibleName(dpiLabel->text());
    dpi->setEditable(true);
    dpi->setInsertPolicy(QComboBox::NoInsert);
    auto *dpiValidator = new QIntValidator(MinimumPdfInkDpi, MaximumPdfInkDpi, dpi);
    dpi->setValidator(dpiValidator);
    dpi->setToolTip(uiText("密集笔迹的输出分辨率，可选择预设或输入 %1 至 %2。")
        .arg(MinimumPdfInkDpi).arg(MaximumPdfInkDpi));
    for (const int preset : {300, DefaultPdfInkDpi, 900, 1200})
        dpi->addItem(QString::number(preset));
    dpi->setCurrentIndex(dpi->findText(QString::number(DefaultPdfInkDpi)));
    options->addWidget(dpiLabel);
    options->addWidget(dpi);
    range->setVisible(!desktop);
    background->setVisible(desktop);
    retry->setVisible(desktop);
    color->setVisible(desktop);
    auto *summaryTitle = new QLabel(uiText("输出规格"), optionsCard);
    summaryTitle->setObjectName(QStringLiteral("dialogSection"));
    options->addWidget(summaryTitle);
    auto *summary = new QLabel(optionsCard);
    summary->setObjectName(QStringLiteral("dialogHint"));
    summary->setWordWrap(true);
    options->addWidget(summary);
    auto *estimated = new QLabel(optionsCard);
    estimated->setObjectName(QStringLiteral("pdfExportEstimatedSize"));
    estimated->setWordWrap(true);
    estimated->setToolTip(uiText("实际文件大小取决于笔迹、图片和压缩效果。"));
    options->addWidget(estimated);
    options->addStretch();

    auto cache = std::make_shared<SheetCache>();
    QImage backdrop;
    QList<ExportTile> output;
    const auto mode = [desktop, range] {
        return desktop ? ExportMode::Current : static_cast<ExportMode>(range->currentData().toInt());
    };
    const auto usingPages = [&] { return mode() == ExportMode::Paged || mode() == ExportMode::Range; };
    const auto selectedDpi = [&] {
        if (vectorInk->isChecked())
            return DefaultPdfInkDpi;
        bool ok = false;
        const int value = dpiValidator->locale().toInt(dpi->currentText(), &ok);
        return ok && value >= MinimumPdfInkDpi && value <= MaximumPdfInkDpi ? value : 0;
    };
    QTimer estimateDelay;
    estimateDelay.setSingleShot(true);
    estimateDelay.setInterval(180);
    QFutureWatcher<qint64> estimateJob;
    QFutureWatcher<QString> exportJob;
    quint64 estimateRevision = 0;
    quint64 activeEstimateRevision = 0;
    bool estimating = false;
    const auto refreshEstimate = [&] {
        const int inkDpi = selectedDpi();
        const bool canSave = !output.isEmpty() && (!background->isChecked() || !backdrop.isNull()) && inkDpi != 0;
        save->setEnabled(canSave && !dialog.saving);
        if (canSave && !dialog.saving)
            save->setDefault(true);
        ++estimateRevision;
        estimateDelay.stop();
        if (estimating)
            estimateJob.cancel();
        if (canSave) {
            estimated->setText(uiText("正在估算大小…"));
            estimateDelay.start();
        } else {
            estimated->setText(inkDpi ? QString{} : uiText("请输入 %1 至 %2 的 DPI。")
                .arg(MinimumPdfInkDpi).arg(MaximumPdfInkDpi));
        }
    };
    QObject::connect(&estimateDelay, &QTimer::timeout, &dialog, [&] {
        if (estimating || dialog.saving)
            return;
        estimating = true;
        activeEstimateRevision = estimateRevision;
        estimateJob.setFuture(QtConcurrent::run([cache, tiles = output, paged = usingPages(), vector = vectorInk->isChecked(),
                                                 inkDpi = selectedDpi()](QPromise<qint64> &task) {
            const auto bytes = estimatedPdfBytes(tiles, paged, vector, inkDpi, task, *cache);
            if (!task.isCanceled())
                task.addResult(bytes);
        }));
    });
    QObject::connect(&estimateJob, &QFutureWatcher<qint64>::finished, &dialog, [&] {
        estimating = false;
        if (dialog.saving || !save->isEnabled())
            return;
        if (activeEstimateRevision != estimateRevision || estimateJob.isCanceled()) {
            if (!estimateDelay.isActive())
                estimateDelay.start();
            return;
        }
        const auto bytes = estimateJob.result();
        const QLocale locale;
        const auto lower = locale.formattedDataSize(qRound64(bytes * 0.65), 1, QLocale::DataSizeSIFormat);
        const auto upper = locale.formattedDataSize(qRound64(bytes * 1.65), 1, QLocale::DataSizeSIFormat);
        estimated->setText(uiText("预估大小 %1–%2").arg(lower, upper));
    });
    const auto refreshPreview = [&](bool updateEstimate) {
        const auto selectedMode = mode();
        const bool limited = selectedMode == ExportMode::Range;
        const bool paged = selectedMode == ExportMode::Paged || limited;
        const auto pageCount = static_cast<int>(tiles.size());
        QList<int> picked;
        pageRanges->setVisible(limited);
        pageHint->setVisible(limited);
        if (desktop) {
            auto tile = tiles.at(currentPage);
            tile.screen = background->isChecked() ? backdrop : QImage{};
            tile.inkBackground = color->currentData().value<QColor>();
            output = {std::move(tile)};
        } else if (limited) {
            picked = selectedPages(pageRanges->text(), pageCount);
            output.clear();
            for (const int page : picked)
                output.append(tiles.at(page));
        } else {
            output = selectedMode == ExportMode::Current ? QList<ExportTile>{tiles.at(currentPage)} : tiles;
        }
        const QSignalBlocker blockPage(previewPage);
        if (paged) {
            previewPage->setMaximum(std::max(1, static_cast<int>(output.size())));
            previewPage->setSuffix(QStringLiteral(" / %1").arg(output.size()));
        }
        navigation->setVisible(paged && !output.isEmpty());
        if (updateEstimate)
            refreshEstimate();
        if (output.isEmpty()) {
            summary->setText(uiText("请输入 1 至 %1 的页码，页段的起始页须小于或等于结束页。").arg(pageCount));
            preview->updatePreview({}, {});
            return;
        }
        const auto shown = paged ? QList<ExportTile>{output.at(previewPage->value() - 1)} : output;
        const auto sheet = cache->get(shown);
        previous->setEnabled(previewPage->value() > previewPage->minimum());
        next->setEnabled(previewPage->value() < previewPage->maximum());
        retry->setEnabled(background->isChecked());
        color->setEnabled(!background->isChecked());
        const auto scope = desktop ? uiText("屏幕批注")
            : selectedMode == ExportMode::Collage ? uiText("第 1～%1 板页").arg(tiles.size())
                                         : uiText("第 %1 板页").arg(currentPage + 1);
        const auto orientation = sheet.orientation == QPageLayout::Portrait ? uiText("纵向") : uiText("横向");
        summary->setText(paged ? uiText("A4 · 共 %1 页\n当前预览 %2\n四边留白 10 mm").arg(output.size()).arg(orientation)
                               : uiText("A4 %1 · 1 页\n%2\n四边留白 10 mm").arg(orientation, scope));
        if (limited)
            summary->setText(summary->text() + u'\n' + uiText("原板页 %1").arg(picked.at(previewPage->value() - 1) + 1));
        preview->updatePreview(sheet, shown);
    };
    const auto refresh = [&] { refreshPreview(true); };
    const auto capture = [&] {
        if (!captureBackground)
            return;
        dialog.setWindowOpacity(0);
        backdrop = captureBackground();
        dialog.setWindowOpacity(1);
        dialog.raise();
        refresh();
        if (backdrop.isNull())
            QMessageBox::warning(&dialog, uiText("屏幕捕获失败"),
                                 uiText("请重新捕获，或取消勾选屏幕背景以仅导出墨迹。"));
    };
    QObject::connect(background, &QCheckBox::toggled, &dialog, [&](bool checked) {
        if (checked && backdrop.isNull())
            capture();
        else
            refresh();
    });
    QObject::connect(retry, &QPushButton::clicked, &dialog, capture);
    QObject::connect(range, &QComboBox::currentIndexChanged, &dialog, refresh);
    QObject::connect(range, &QComboBox::currentIndexChanged, &dialog, [&] {
        if (mode() == ExportMode::Range) {
            previewPage->setValue(1);
            pageRanges->setFocus();
            pageRanges->selectAll();
        } else if (mode() == ExportMode::Paged) {
            previewPage->setValue(currentPage + 1);
        }
    });
    QObject::connect(pageRanges, &QLineEdit::textChanged, &dialog, [&] {
        const QSignalBlocker blocker(previewPage);
        previewPage->setValue(1);
        refresh();
    });
    QObject::connect(previewPage, &QSpinBox::valueChanged, &dialog, [&] { refreshPreview(false); });
    QObject::connect(previous, &QPushButton::clicked, previewPage, &QSpinBox::stepDown);
    QObject::connect(next, &QPushButton::clicked, previewPage, &QSpinBox::stepUp);
    QObject::connect(color, &QComboBox::currentIndexChanged, &dialog, refresh);
    QObject::connect(dpi, &QComboBox::currentTextChanged, &dialog, refreshEstimate);
    QObject::connect(vectorInk, &QCheckBox::toggled, &dialog, [&](bool checked) {
        dpi->setVisible(!checked);
        dpiLabel->setVisible(!checked);
        refreshEstimate();
    });
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, [&] {
        const int inkDpi = selectedDpi();
        if (dialog.saving || !save->isEnabled() || !inkDpi)
            return;
        const auto path = chooseExportPath(&dialog, uiText("保存 PDF"), QStringLiteral("pdf"));
        if (path.isEmpty())
            return;
        dialog.saving = true;
        if (estimating || estimateDelay.isActive())
            estimated->clear();
        estimateDelay.stop();
        if (estimating)
            estimateJob.cancel();
        optionsCard->setEnabled(false);
        buttons->setEnabled(false);
        progress->setValue(0);
        progressLabel->setText(uiText("正在导出 PDF…"));
        progressRow->show();
        exportJob.setFuture(QtConcurrent::run([path, cache, tiles = output, paged = usingPages(),
                                           vector = vectorInk->isChecked(), inkDpi](QPromise<QString> &task) {
            QString error;
            if (!writePdf(path, tiles, paged, error, vector, inkDpi, cache.get(), &task) && error.isEmpty())
                error = uiText("无法绘制 PDF。");
            task.addResult(error);
        }));
    });
    QObject::connect(&exportJob, &QFutureWatcher<QString>::progressValueChanged, &dialog, [&](int percent) {
        if (!dialog.saving || percent < progress->value())
            return;
        progress->setValue(percent);
        const auto stage = percent >= 98 ? uiText("正在写入文件…") : uiText("正在导出 PDF…");
        progressLabel->setText(stage + QStringLiteral("  %1%").arg(percent));
    });
    QObject::connect(&exportJob, &QFutureWatcher<QString>::finished, &dialog, [&] {
        dialog.saving = false;
        const auto error = exportJob.result();
        if (error.isEmpty()) {
            progress->setValue(100);
            progressLabel->setText(uiText("导出完成") + QStringLiteral("  100%"));
            QTimer::singleShot(160, &dialog, &QDialog::accept);
        } else {
            buttons->setEnabled(true);
            optionsCard->setEnabled(true);
            progressRow->hide();
            refreshEstimate();
            QMessageBox::warning(&dialog, uiText("PDF 写入失败"), error);
        }
    });
    refresh();
    dialog.exec();
    if (estimating)
        estimateJob.cancel();
}

bool saveSinglePdf(const QString &fileName, const QList<ExportTile> &tiles, QString &error, bool vectorInk, int dpi)
{
    return writePdf(fileName, tiles, false, error, vectorInk, dpi);
}

bool savePagedPdf(const QString &fileName, const QList<ExportTile> &tiles, QString &error, bool vectorInk, int dpi)
{
    return writePdf(fileName, tiles, true, error, vectorInk, dpi);
}

bool savePng(const QString &fileName, const ExportTile &tile, QString &error)
{
    const auto crop = cropFor(tile);
    const qreal scale = tile.screen.isNull() ? std::min(1.0, 8192.0 / std::max(crop.width(), crop.height()))
                                             : std::min(2.0, tile.screen.width() / crop.width());
    const QSize size(std::max(1, qCeil(crop.width() * scale)), std::max(1, qCeil(crop.height() * scale)));
    QImage image(size, QImage::Format_ARGB32_Premultiplied);
    if (image.isNull()) {
        error = uiText("无法分配截图画布。");
        return false;
    }
    image.fill(Qt::transparent);
    QPainter painter(&image);
    painter.setRenderHints(QPainter::Antialiasing | QPainter::SmoothPixmapTransform);
    drawTile(painter, tile, crop, QRectF(QPointF(), size), 0);
    painter.end();
    QSaveFile file(fileName);
    if (!file.open(QIODevice::WriteOnly) || !image.save(&file, "PNG") || !file.commit()) {
        error = file.error() == QFileDevice::NoError ? uiText("无法编码 PNG。") : file.errorString();
        return false;
    }
    return true;
}

} // namespace canvasfabric
