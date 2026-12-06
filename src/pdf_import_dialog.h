#pragma once

#include "board_document.h"

#include <QImage>
#include <QString>

#include <optional>

class QWidget;

namespace canvasfabric {

struct PdfSelection {
    QImage image;
    QList<BoardPage> pages;
};

PdfSelection choosePdfPages(QWidget *parent, const QString &path, std::optional<BoardDocument> project);

} // namespace canvasfabric
