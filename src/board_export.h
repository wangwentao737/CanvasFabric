#pragma once

#include "board_document.h"

#include <QImage>

#include <functional>

class QWidget;

namespace canvasfabric {

struct ExportTile {
    BoardPage page;
    QImage screen;
    QColor inkBackground = Qt::white;
    bool desktop = false;
};

QString chooseExportPath(QWidget *parent, const QString &title, const QString &extension);
void exportPdfDialog(QWidget *parent, QList<ExportTile> tiles, int currentPage,
                     std::function<QImage()> captureBackground = {});
bool saveSinglePdf(const QString &fileName, const QList<ExportTile> &tiles, QString &error, bool vectorInk = false);
bool savePagedPdf(const QString &fileName, const QList<ExportTile> &tiles, QString &error, bool vectorInk = false);
bool savePng(const QString &fileName, const ExportTile &tile, QString &error);

} // namespace canvasfabric
