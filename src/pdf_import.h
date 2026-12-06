#pragma once

#include "board_document.h"

#include <QImage>
#include <QString>

#include <functional>

namespace canvasfabric {

struct PdfImportResult {
    int pageCount = 0;
    QImage image;
};

enum class PdfRenderQuality { Preview, FullPage };

struct PdfBatchResult {
    QList<BoardPage> pages;
    QString error;
};

// Call on a worker thread. A negative index reads only the page count.
PdfImportResult readPdfPage(const QString &fileName, int pageIndex = -1,
                            PdfRenderQuality quality = PdfRenderQuality::FullPage);
// The page range uses zero-based, inclusive indices. Return false from progress to cancel.
PdfBatchResult readPdfPages(const QString &fileName, int first, int last, const BoardDocument &project,
                            const std::function<bool(int)> &progress);

} // namespace canvasfabric
