#include "board_export.h"
#include "ui_language.h"

#include "dialog_style.h"
#include "ui_theme.h"

#include <QBitArray>
#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPageLayout>
#include <QPainter>
#include <QPdfWriter>
#include <QPushButton>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QVBoxLayout>
#include <QtMath>

#include <algorithm>
#include <limits>

namespace canvasfabric {
namespace {

constexpr qreal MarginMm = 10;
constexpr qreal GapMm = 4;
constexpr int PdfResolution = 300;
constexpr int DenseInkResolution = 600;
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

Sheet compose(const QList<ExportTile> &tiles)
{
    Sheet best;
    QSizeF largest(1, 1);
    QList<QRectF> crops;
    crops.reserve(tiles.size());
    for (const auto &tile : tiles) {
        const auto crop = cropFor(tile);
        largest = largest.expandedTo(crop.size());
        crops.append(crop);
    }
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

bool drawDenseInk(QPainter &painter, const QList<BoardObject> &objects, qsizetype first, qsizetype end,
                  const QRectF &crop)
{
    QRectF bounds;
    for (auto i = first; i < end; ++i)
        bounds = bounds.united(objects.at(i).approximateBounds());
    const auto transform = painter.deviceTransform();
    constexpr qreal resolutionFactor = qreal(DenseInkResolution) / PdfResolution;
    const auto bleed = 2 / (transform.m11() * resolutionFactor);
    bounds = bounds.adjusted(-bleed, -bleed, bleed, bleed).intersected(crop);
    if (bounds.isEmpty())
        return true;
    const auto size = transform.mapRect(bounds).size() * resolutionFactor;
    QImage image(QSize(std::max(1, qCeil(size.width())), std::max(1, qCeil(size.height()))),
                 QImage::Format_ARGB32_Premultiplied);
    if (image.isNull())
        return false;
    image.fill(Qt::transparent);
    QPainter raster(&image);
    raster.setRenderHint(QPainter::Antialiasing);
    raster.scale(image.width() / bounds.width(), image.height() / bounds.height());
    raster.translate(-bounds.topLeft());
    for (auto i = first; i < end; ++i)
        paintObject(raster, objects.at(i));
    raster.end();
    painter.drawImage(bounds, image);
    return true;
}

void drawTileContent(QPainter &painter, const ExportTile &tile, const QRectF &crop, bool compactInk)
{
    if (!tile.screen.isNull())
        painter.drawImage(QRectF(QPointF(), tile.page.size), tile.screen);
    else
        painter.fillRect(crop, tile.desktop ? tile.inkBackground : tile.page.background);
    const auto &objects = tile.page.objects;
    if (!compactInk) {
        paintObjects(painter, objects);
        return;
    }
    // Merge consecutive ink only, keeping original images and vector objects in their paint order.
    for (qsizetype first = 0; first < objects.size();) {
        if (objects.at(first).kind != ObjectKind::Stroke) {
            paintObject(painter, objects.at(first++));
            continue;
        }
        qsizetype end = first;
        qsizetype cost = 0;
        do {
            cost += std::max<qsizetype>(8, objects.at(end++).points.size());
        } while (end < objects.size() && objects.at(end).kind == ObjectKind::Stroke);
        if (cost < PdfStrokeRunBudget || !drawDenseInk(painter, objects, first, end, crop)) {
            for (auto i = first; i < end; ++i)
                paintObject(painter, objects.at(i));
        }
        first = end;
    }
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

void drawTile(QPainter &painter, const ExportTile &tile, const QRectF &crop, const QRectF &target, bool compactInk)
{
    const qreal scale = std::min(target.width() / crop.width(), target.height() / crop.height());
    const QSizeF content = crop.size() * scale;
    const QRectF placement(target.center() - QPointF(content.width() / 2, content.height() / 2), content);
    painter.save();
    painter.setClipRect(placement, Qt::IntersectClip);
    painter.translate(placement.topLeft());
    painter.scale(scale, scale);
    painter.translate(-crop.topLeft());
    drawTileContent(painter, tile, crop, compactInk);
    painter.restore();
}

void drawContent(QPainter &painter, const QRectF &target, const Sheet &sheet, const QList<ExportTile> &tiles,
                 bool compactInk = false)
{
    painter.save();
    painter.setRenderHints(QPainter::Antialiasing | QPainter::SmoothPixmapTransform);
    painter.translate(target.topLeft());
    const auto usable = sheet.usable();
    painter.scale(target.width() / usable.width(), target.height() / usable.height());
    for (qsizetype i = 0; i < tiles.size(); ++i)
        drawTile(painter, tiles.at(i), sheet.crops.at(i), sheet.cells.at(i), compactInk);
    painter.restore();
}

bool writePdf(const QString &fileName, const QList<ExportTile> &tiles, bool paged, QString &error, bool vectorInk)
{
    if (tiles.isEmpty()) {
        error = uiText("没有要导出的板页。");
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
        auto sheet = compose(sheetTiles);
        if (layout(sheet)) {
            QPainter painter(&writer);
            if (painter.isActive()) {
                painter.setRenderHint(QPainter::LosslessImageRendering);
                drawContent(painter, QRectF(0, 0, writer.width(), writer.height()), sheet, sheetTiles,
                            !vectorInk && densePdfSheet(sheetTiles));
                bool complete = true;
                for (qsizetype index = 1; paged && index < tiles.size(); ++index) {
                    sheetTiles = {tiles.at(index)};
                    sheet = compose(sheetTiles);
                    if (!layout(sheet) || !writer.newPage()) {
                        complete = false;
                        break;
                    }
                    drawContent(painter, QRectF(0, 0, writer.width(), writer.height()), sheet, sheetTiles,
                                !vectorInk && densePdfSheet(sheetTiles));
                }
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
        drawContent(painter, paper.adjusted(margin, margin, -margin, -margin), sheet_, tiles_);
    }

private:
    Sheet sheet_;
    QList<ExportTile> tiles_;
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
    QDialog dialog(parent);
    dialog.setWindowTitle(uiText("导出 PDF"));
    styleCanvasDialog(dialog, QSize(875, 620));
    auto *layout = canvasDialogLayout(dialog, dialog.windowTitle(),
        desktop ? uiText("可只保存墨迹，也可把桌面背景一并导出。")
                : QString{});
    auto *body = new QHBoxLayout;
    body->setSpacing(12);
    layout->addLayout(body, 1);
    auto *preview = new PaperPreview;
    preview->setMinimumSize(350, 320);
    body->addWidget(preview, 1);
    auto *optionsCard = new QFrame(&dialog);
    optionsCard->setObjectName(QStringLiteral("dialogCard"));
    optionsCard->setMinimumWidth(205);
    optionsCard->setMaximumWidth(245);
    auto *options = new QVBoxLayout(optionsCard);
    options->setContentsMargins(15, 14, 15, 14);
    options->setSpacing(10);
    body->addWidget(optionsCard);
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
        button->setFixedWidth(31);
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
    options->addStretch();

    QImage backdrop;
    QList<ExportTile> output;
    const auto mode = [desktop, range] {
        return desktop ? ExportMode::Current : static_cast<ExportMode>(range->currentData().toInt());
    };
    const auto refresh = [&] {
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
        const bool canSave = !output.isEmpty() && (!background->isChecked() || !backdrop.isNull());
        if (save->isEnabled() != canSave) {
            save->setEnabled(canSave);
            if (canSave)
                save->setDefault(true);
        }
        if (output.isEmpty()) {
            summary->setText(uiText("请输入 1 至 %1 的页码，页段的起始页须小于或等于结束页。").arg(pageCount));
            preview->updatePreview({}, {});
            return;
        }
        const auto shown = paged ? QList<ExportTile>{output.at(previewPage->value() - 1)} : output;
        const auto sheet = compose(shown);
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
    QObject::connect(previewPage, &QSpinBox::valueChanged, &dialog, refresh);
    QObject::connect(previous, &QPushButton::clicked, previewPage, &QSpinBox::stepDown);
    QObject::connect(next, &QPushButton::clicked, previewPage, &QSpinBox::stepUp);
    QObject::connect(color, &QComboBox::currentIndexChanged, &dialog, refresh);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, [&] {
        if (output.isEmpty())
            return;
        const auto path = chooseExportPath(&dialog, uiText("保存 PDF"), QStringLiteral("pdf"));
        if (path.isEmpty())
            return;
        QString error;
        const auto selectedMode = mode();
        const bool saved = selectedMode == ExportMode::Paged || selectedMode == ExportMode::Range
            ? savePagedPdf(path, output, error, vectorInk->isChecked())
            : saveSinglePdf(path, output, error, vectorInk->isChecked());
        if (saved)
            dialog.accept();
        else
            QMessageBox::warning(&dialog, uiText("PDF 写入失败"), error);
    });
    refresh();
    dialog.exec();
}

bool saveSinglePdf(const QString &fileName, const QList<ExportTile> &tiles, QString &error, bool vectorInk)
{
    return writePdf(fileName, tiles, false, error, vectorInk);
}

bool savePagedPdf(const QString &fileName, const QList<ExportTile> &tiles, QString &error, bool vectorInk)
{
    return writePdf(fileName, tiles, true, error, vectorInk);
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
    drawTile(painter, tile, crop, QRectF(QPointF(), size), false);
    painter.end();
    QSaveFile file(fileName);
    if (!file.open(QIODevice::WriteOnly) || !image.save(&file, "PNG") || !file.commit()) {
        error = file.error() == QFileDevice::NoError ? uiText("无法编码 PNG。") : file.errorString();
        return false;
    }
    return true;
}

} // namespace canvasfabric
