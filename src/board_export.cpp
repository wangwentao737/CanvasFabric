#include "board_export.h"
#include "dialog_style.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QLinearGradient>
#include <QMessageBox>
#include <QPageLayout>
#include <QPainter>
#include <QPdfWriter>
#include <QPushButton>
#include <QSaveFile>
#include <QVBoxLayout>
#include <QtMath>

#include <algorithm>
#include <limits>

namespace canvasfabric {
namespace {

constexpr qreal MarginMm = 10;
constexpr qreal GapMm = 4;

struct Sheet {
    QPageLayout::Orientation orientation = QPageLayout::Portrait;
    QSizeF sizeMm{210, 297};
    QSizeF usable() const { return sizeMm - QSizeF(2 * MarginMm, 2 * MarginMm); }
    QList<QRectF> cells;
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
    for (const auto &tile : tiles)
        largest = largest.expandedTo(cropFor(tile).size());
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

void drawTile(QPainter &painter, const ExportTile &tile, const QRectF &target)
{
    const auto crop = cropFor(tile);
    const qreal scale = std::min(target.width() / crop.width(), target.height() / crop.height());
    const QSizeF content = crop.size() * scale;
    const QRectF placement(target.center() - QPointF(content.width() / 2, content.height() / 2), content);
    painter.save();
    painter.setClipRect(placement, Qt::IntersectClip);
    painter.translate(placement.topLeft());
    painter.scale(scale, scale);
    painter.translate(-crop.topLeft());
    if (!tile.screen.isNull())
        painter.drawImage(QRectF(QPointF(), tile.page.size), tile.screen);
    else
        painter.fillRect(crop, tile.desktop ? tile.inkBackground : tile.page.background);
    paintObjects(painter, tile.page.objects);
    painter.restore();
}

void drawContent(QPainter &painter, const QRectF &target, const Sheet &sheet, const QList<ExportTile> &tiles)
{
    painter.save();
    painter.setRenderHints(QPainter::Antialiasing | QPainter::SmoothPixmapTransform);
    painter.translate(target.topLeft());
    const auto usable = sheet.usable();
    painter.scale(target.width() / usable.width(), target.height() / usable.height());
    for (qsizetype i = 0; i < tiles.size(); ++i)
        drawTile(painter, tiles.at(i), sheet.cells.at(i));
    painter.restore();
}

bool writePdf(const QString &fileName, const Sheet &sheet, const QList<ExportTile> &tiles, QString &error)
{
    QSaveFile file(fileName);
    if (!file.open(QIODevice::WriteOnly)) {
        error = file.errorString();
        return false;
    }
    bool painted = false;
    {
        QPdfWriter writer(&file);
        writer.setTitle(QStringLiteral("CanvasFabric 板书"));
        writer.setCreator(QStringLiteral("CanvasFabric"));
        writer.setResolution(300);
        if (writer.setPageLayout(QPageLayout(QPageSize(QPageSize::A4), sheet.orientation,
                                 QMarginsF(MarginMm, MarginMm, MarginMm, MarginMm), QPageLayout::Millimeter))) {
            QPainter painter(&writer);
            if (painter.isActive()) {
                drawContent(painter, QRectF(0, 0, writer.width(), writer.height()), sheet, tiles);
                painted = painter.end();
            }
        }
    }
    if (!painted || file.error() != QFileDevice::NoError) {
        error = file.error() != QFileDevice::NoError ? file.errorString() : QStringLiteral("无法绘制 PDF。");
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
        QLinearGradient surface(0, 0, width(), height());
        surface.setColorAt(0, QColor(224, 234, 245));
        surface.setColorAt(1, QColor(210, 222, 236));
        painter.setPen(QColor(197, 213, 231));
        painter.setBrush(surface);
        painter.drawRoundedRect(QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), 17, 17);
        if (tiles_.isEmpty())
            return;
        const qreal scale = std::min((width() - 36) / sheet_.sizeMm.width(),
                                     (height() - 30) / sheet_.sizeMm.height());
        if (scale <= 0)
            return;
        const auto size = sheet_.sizeMm * scale;
        const QRectF paper(QPointF((width() - size.width()) / 2, (height() - size.height()) / 2), size);
        painter.fillRect(paper.translated(3, 4), QColor(154, 173, 195, 106));
        painter.fillRect(paper, Qt::white);
        const qreal margin = MarginMm * scale;
        drawContent(painter, paper.adjusted(margin, margin, -margin, -margin), sheet_, tiles_);
    }

private:
    Sheet sheet_;
    QList<ExportTile> tiles_;
};

} // namespace

void exportPdfDialog(QWidget *parent, QList<ExportTile> tiles, int currentPage,
                     std::function<QImage()> captureBackground)
{
    if (tiles.isEmpty())
        return;
    currentPage = std::clamp(currentPage, 0, static_cast<int>(tiles.size() - 1));
    const bool desktop = tiles.at(currentPage).desktop;
    QDialog dialog(parent);
    dialog.setWindowTitle(QStringLiteral("导出单页 PDF"));
    styleCanvasDialog(dialog, QSize(875, 620));
    auto *layout = canvasDialogLayout(dialog, dialog.windowTitle(),
        desktop ? QStringLiteral("可只保存墨迹，也可把桌面背景一并导出。")
                : QStringLiteral("当前板页或全部板页均排入一张 A4 纸。"));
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
    buttons->button(QDialogButtonBox::Save)->setText(QStringLiteral("保存 PDF…"));
    buttons->button(QDialogButtonBox::Cancel)->setText(QStringLiteral("取消"));
    layout->addWidget(buttons);

    auto *range = new CanvasComboBox(optionsCard);
    range->addItem(QStringLiteral("当前板页"));
    range->addItem(QStringLiteral("全部板页合为一页"));
    auto *background = new QCheckBox(QStringLiteral("包含当前屏幕背景"), optionsCard);
    auto *retry = new QPushButton(QStringLiteral("重新捕获"), optionsCard);
    auto *color = new CanvasComboBox(optionsCard);
    color->addItem(QStringLiteral("浅色底"), QColor(Qt::white));
    color->addItem(QStringLiteral("深色底"), QColor(24, 29, 35));
    auto *optionTitle = new QLabel(desktop ? QStringLiteral("背景选项") : QStringLiteral("导出范围"), optionsCard);
    optionTitle->setObjectName(QStringLiteral("dialogSection"));
    options->addWidget(optionTitle);
    if (desktop) {
        options->addWidget(background);
        options->addWidget(retry);
        auto *colorLabel = new QLabel(QStringLiteral("纯墨迹底色"), optionsCard);
        colorLabel->setObjectName(QStringLiteral("dialogHint"));
        options->addWidget(colorLabel);
        options->addWidget(color);
        background->setEnabled(static_cast<bool>(captureBackground));
    } else {
        options->addWidget(range);
    }
    range->setVisible(!desktop);
    background->setVisible(desktop);
    retry->setVisible(desktop);
    color->setVisible(desktop);
    auto *summaryTitle = new QLabel(QStringLiteral("输出规格"), optionsCard);
    summaryTitle->setObjectName(QStringLiteral("dialogSection"));
    options->addWidget(summaryTitle);
    auto *summary = new QLabel(optionsCard);
    summary->setObjectName(QStringLiteral("dialogHint"));
    summary->setWordWrap(true);
    options->addWidget(summary);
    options->addStretch();

    QImage backdrop;
    QList<ExportTile> output;
    Sheet sheet;
    const auto refresh = [&] {
        if (desktop) {
            auto tile = tiles.at(currentPage);
            tile.screen = background->isChecked() ? backdrop : QImage{};
            tile.inkBackground = color->currentData().value<QColor>();
            output = {std::move(tile)};
        } else {
            output = range->currentIndex() == 1 ? tiles : QList<ExportTile>{tiles.at(currentPage)};
        }
        sheet = compose(output);
        retry->setEnabled(background->isChecked());
        color->setEnabled(!background->isChecked());
        buttons->button(QDialogButtonBox::Save)->setEnabled(!background->isChecked() || !backdrop.isNull());
        const auto scope = desktop ? QStringLiteral("屏幕批注")
            : range->currentIndex() == 1 ? QStringLiteral("第 1～%1 板页").arg(tiles.size())
                                         : QStringLiteral("第 %1 板页").arg(currentPage + 1);
        summary->setText(QStringLiteral("A4 %1 · 1 页\n%2\n四边留白 10 mm\n最小缩放 %3%")
            .arg(sheet.orientation == QPageLayout::Portrait ? QStringLiteral("纵向") : QStringLiteral("横向"), scope)
            .arg(sheet.smallestScale * 96.0 / 25.4 * 100, 0, 'f', 1));
        preview->updatePreview(sheet, output);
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
            QMessageBox::warning(&dialog, QStringLiteral("屏幕捕获失败"),
                                 QStringLiteral("请重新捕获，或取消勾选屏幕背景以仅导出墨迹。"));
    };
    QObject::connect(background, &QCheckBox::toggled, &dialog, [&](bool checked) {
        if (checked && backdrop.isNull())
            capture();
        else
            refresh();
    });
    QObject::connect(retry, &QPushButton::clicked, &dialog, capture);
    QObject::connect(range, &QComboBox::currentIndexChanged, &dialog, refresh);
    QObject::connect(color, &QComboBox::currentIndexChanged, &dialog, refresh);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, [&] {
        auto path = chooseCanvasFile(&dialog, QStringLiteral("保存单页 PDF"), QStringLiteral("CanvasFabric.pdf"),
                                     QStringLiteral("PDF (*.pdf)"), QFileDialog::AcceptSave, QStringLiteral("pdf"));
        if (path.isEmpty())
            return;
        if (!path.endsWith(QStringLiteral(".pdf"), Qt::CaseInsensitive))
            path += QStringLiteral(".pdf");
        QString error;
        if (saveSinglePdf(path, output, error))
            dialog.accept();
        else
            QMessageBox::warning(&dialog, QStringLiteral("PDF 写入失败"), error);
    });
    refresh();
    dialog.exec();
}

bool saveSinglePdf(const QString &fileName, const QList<ExportTile> &tiles, QString &error)
{
    if (tiles.isEmpty()) {
        error = QStringLiteral("没有要导出的板页。");
        return false;
    }
    return writePdf(fileName, compose(tiles), tiles, error);
}

bool savePng(const QString &fileName, const ExportTile &tile, QString &error)
{
    const auto crop = cropFor(tile);
    const qreal scale = tile.screen.isNull() ? std::min(1.0, 8192.0 / std::max(crop.width(), crop.height()))
                                             : std::min(2.0, tile.screen.width() / crop.width());
    const QSize size(std::max(1, qCeil(crop.width() * scale)), std::max(1, qCeil(crop.height() * scale)));
    QImage image(size, QImage::Format_ARGB32_Premultiplied);
    if (image.isNull()) {
        error = QStringLiteral("无法分配截图画布。");
        return false;
    }
    image.fill(Qt::transparent);
    QPainter painter(&image);
    painter.setRenderHints(QPainter::Antialiasing | QPainter::SmoothPixmapTransform);
    drawTile(painter, tile, QRectF(QPointF(), size));
    painter.end();
    QSaveFile file(fileName);
    if (!file.open(QIODevice::WriteOnly) || !image.save(&file, "PNG") || !file.commit()) {
        error = file.error() == QFileDevice::NoError ? QStringLiteral("无法编码 PNG。") : file.errorString();
        return false;
    }
    return true;
}

} // namespace canvasfabric
