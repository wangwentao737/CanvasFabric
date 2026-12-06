#include "pdf_import.h"
#include "ui_language.h"

#include <QDir>
#include <QFileInfo>
#include <QScopeGuard>

#include <winrt/Windows.Data.Pdf.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Graphics.Imaging.h>
#include <winrt/Windows.Storage.h>
#include <winrt/Windows.Storage.Streams.h>
#include <winrt/Windows.UI.h>

#include <algorithm>
#include <cmath>
#include <limits>

namespace canvasfabric {
namespace {

namespace Pdf = winrt::Windows::Data::Pdf;
namespace Storage = winrt::Windows::Storage;

Pdf::PdfDocument openPdf(const QString &fileName)
{
    const auto file = Storage::StorageFile::GetFileFromPathAsync(QDir::toNativeSeparators(fileName).toStdWString()).get();
    return Pdf::PdfDocument::LoadFromFileAsync(file).get();
}

QImage boundedImage(QImage image, int side)
{
    const auto size = image.size();
    if (std::max(size.width(), size.height()) <= side)
        return image;
    const auto bounded = size.scaled(side, side, Qt::KeepAspectRatio).expandedTo(QSize(1, 1));
    return image.scaled(bounded, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
}

QImage renderPage(const Pdf::PdfPage &page, int maxSide)
{
    const auto size = page.Size();
    if (!(size.Width > 0 && size.Height > 0) || !std::isfinite(size.Width) || !std::isfinite(size.Height))
        return {};
    const auto scale = std::min(2.0, double(maxSide) / std::max(size.Width, size.Height));
    Pdf::PdfPageRenderOptions options;
    options.DestinationWidth(std::max(1, qRound(size.Width * scale)));
    options.DestinationHeight(std::max(1, qRound(size.Height * scale)));
    options.BackgroundColor({255, 255, 255, 255});
    options.BitmapEncoderId(winrt::Windows::Graphics::Imaging::BitmapEncoder::PngEncoderId());
    Storage::Streams::InMemoryRandomAccessStream stream;
    page.RenderToStreamAsync(stream, options).get();
    const auto byteCount = stream.Size();
    if (byteCount == 0 || byteCount > 100 * 1024 * 1024)
        return {};
    Storage::Streams::DataReader reader(stream.GetInputStreamAt(0));
    const auto count = static_cast<uint32_t>(byteCount);
    if (reader.LoadAsync(count).get() != count)
        return {};
    QByteArray bytes(count, Qt::Uninitialized);
    auto *data = reinterpret_cast<uint8_t *>(bytes.data());
    reader.ReadBytes({data, data + count});
    return boundedImage(QImage::fromData(bytes, "PNG"), maxSide);
}

} // namespace

PdfImportResult readPdfPage(const QString &fileName, int pageIndex, PdfRenderQuality quality)
{
    PdfImportResult result;
    try {
        winrt::init_apartment();
        const auto apartment = qScopeGuard([] { winrt::uninit_apartment(); });
        const auto pdf = openPdf(fileName);
        const auto pageCount = pdf.PageCount();
        if (pageCount > static_cast<uint32_t>(std::numeric_limits<int>::max()))
            return {};
        result.pageCount = static_cast<int>(pageCount);
        if (pageIndex < 0 || pageIndex >= result.pageCount)
            return result;

        const int maxSide = quality == PdfRenderQuality::Preview ? 900 : MaximumBoardImageSide;
        result.image = renderPage(pdf.GetPage(static_cast<uint32_t>(pageIndex)), maxSide);
        return result;
    } catch (const winrt::hresult_error &) {
        return result;
    }
}

PdfBatchResult readPdfPages(const QString &fileName, int first, int last, const BoardDocument &project,
                            const std::function<bool(int)> &progress)
{
    const auto capacityMessage = uiText("所选页面超过工程容量。请缩小导入范围。");
    constexpr int MinimumBatchSide = 480;
    if (first < 0 || last < first || last == std::numeric_limits<int>::max() || !progress(0))
        return {};
    qint64 remaining = MaximumBoardImagePixels;
    for (const auto &page : project.pages)
        remaining -= boardImagePixels(page.objects);
    const qint64 total = qint64(last) - first + 1;
    if (remaining / total < MinimumBatchSide * MinimumBatchSide)
        return {{}, capacityMessage};
    int longestSide = std::min(MaximumBoardImageSide, int(std::sqrt(double(remaining / total))));
    QList<BoardPage> pages;
    try {
        winrt::init_apartment();
        const auto apartment = qScopeGuard([] { winrt::uninit_apartment(); });
        const auto pdf = openPdf(fileName);
        if (static_cast<uint32_t>(last) >= pdf.PageCount())
            return {{}, uiText("PDF 页码超出范围，请重新选页。")};
        pages.reserve(total);
        const auto title = QFileInfo(fileName).completeBaseName().left(MaximumBoardPageName - 24);
        for (int index = first; index <= last; ++index) {
            const auto source = pdf.GetPage(static_cast<uint32_t>(index));
            auto image = renderPage(source, longestSide);
            if (image.isNull())
                return {{}, uiText("无法渲染 PDF 第 %1 页。").arg(index + 1)};
            const auto size = source.Size();
            BoardPage page;
            // Page geometry keeps the PDF's proportions even when its embedded raster is reduced.
            const auto scale = std::min(1.0, double(MaximumBoardImageSide) / std::max(size.Width, size.Height));
            page.size = QSizeF(std::max(1.0, size.Width * scale), std::max(1.0, size.Height * scale));
            page.name = title + QStringLiteral(" · ") + uiText("第 %1 页").arg(index + 1);
            BoardObject background;
            background.kind = ObjectKind::Image;
            background.image = std::move(image);
            background.points = {{QPointF{}, {}}, {QPointF(page.size.width(), page.size.height()), {}}};
            page.objects.append(std::move(background));
            pages.append(std::move(page));
            if (!progress(index - first + 1))
                return {};
        }
    } catch (const winrt::hresult_error &) {
        return {{}, uiText("无法读取 PDF。请检查文件是否有效，或先解锁受密码保护的文件。")};
    }

    while (progress(static_cast<int>(total))) {
        auto candidate = project;
        candidate.pages.append(pages);
        QString error;
        if (boardFitsStorage(candidate, error))
            return progress(static_cast<int>(total)) ? PdfBatchResult{std::move(pages), {}} : PdfBatchResult{};
        if (longestSide == MinimumBatchSide)
            return {{}, capacityMessage};
        longestSide = std::max(MinimumBatchSide, int(longestSide * 0.78));
        for (auto &page : pages) {
            auto &image = page.objects.first().image;
            image = boundedImage(std::move(image), longestSide);
        }
    }
    return {};
}

} // namespace canvasfabric
