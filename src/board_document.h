#pragma once

#include "ink_geometry.h"

#include <QByteArray>
#include <QCache>
#include <QColor>
#include <QImage>
#include <QSet>
#include <QSizeF>
#include <QString>
#include <QUuid>

class QPainter;
class QFont;

namespace canvasfabric {

enum class ObjectKind { Stroke, Line, Rectangle, Ellipse, Text, Image };
inline constexpr qreal MinimumBoardDimension = 0.001;
inline constexpr qreal MaximumCoordinate = 10'000'000;
inline constexpr qsizetype MaximumBoardTextLength = 4096;
inline constexpr qsizetype MaximumBoardPageName = 80;
inline constexpr qsizetype MaximumFileBytes = 64 * 1024 * 1024;
inline constexpr qint64 MaximumBoardImagePixels = 64 * 1024 * 1024;
inline constexpr int MaximumBoardImageSide = 4096;
inline constexpr qreal BoardTextBoxPadding = 6;
inline const QString BoardTextFamily = QStringLiteral("Microsoft YaHei UI");

struct BoardObject {
    QUuid id = QUuid::createUuid();
    ObjectKind kind = ObjectKind::Stroke;
    QColor color = QColor(30, 41, 59);
    Brush brush;
    QList<InkPoint> points;
    QString text;
    qreal textSize = 24;
    QSizeF textBox;
    bool textBold = false;
    bool textItalic = false;
    bool textUnderline = false;
    QImage image;
    qreal imageRotation = 0;

    QFont textFont(int pixelSize) const;
    QRectF imageRect() const;
    QPainterPath outline() const;
    QRectF approximateBounds() const;
    void transform(qreal scale, QPointF anchor, QPointF offset);
};

class BoardGeometryCache {
public:
    QRectF bounds(const BoardObject &object);
    QPainterPath outline(const BoardObject &object);
    void clear() { entries_.clear(); }

private:
    struct Entry {
        BoardObject object;
        QRectF bounds;
        std::optional<QPainterPath> outline;
    };

    Entry *entry(const BoardObject &object);
    QCache<QUuid, Entry> entries_{150'000};
};

QStringList boardTextLines(QStringView text, const QFont &font, qreal width);

struct BoardPage {
    QUuid id = QUuid::createUuid();
    QSizeF size = QSizeF(1600, 900);
    QColor background = Qt::white;
    QList<BoardObject> objects;
    QString name;
};

struct BoardDocument {
    QList<BoardPage> pages = {BoardPage{}};
};

class BoardHistory {
public:
    const BoardDocument &document() const;
    void reset(BoardDocument document, bool saved = true);
    quint64 revision() const { return current_.number; }
    void commit(BoardDocument document, int appendedPage = -1);
    qint64 estimatedBytes() const { return current_.bytes; }
    void resizePage(QUuid pageId, QSizeF size);
    bool undo();
    bool redo();
    bool canUndo() const;
    bool canRedo() const;
    bool modified() const;
    void markSaved();

private:
    struct Revision {
        BoardDocument document;
        quint64 number = 0;
        qint64 bytes = 0;
    };

    QList<Revision> undo_;
    QList<Revision> redo_;
    Revision current_;
    quint64 revision_ = 0;
    quint64 saved_ = 0;
};

void paintObjects(QPainter &painter, const QList<BoardObject> &objects);
void paintObject(QPainter &painter, const BoardObject &object, BoardGeometryCache *geometry = nullptr);
qint64 boardImagePixels(const QList<BoardObject> &objects);
QImage readBoardImage(const QString &fileName, QString &error);
QRectF objectBounds(const QList<BoardObject> &objects);
QRectF pageBounds(const BoardPage &page);
bool eraseObjects(QList<BoardObject> &objects, QPointF from, QPointF to, qreal radius, bool wholeObject,
                  QRectF *changedBounds = nullptr, BoardGeometryCache *geometry = nullptr);
bool eraseAlongPath(QList<BoardObject> &objects, const QList<QPointF> &path, qreal radius,
                    QList<QRectF> *changedBounds = nullptr, BoardGeometryCache *geometry = nullptr);

enum class ProjectFormat { Standard, Compact, LegacyJson };
bool saveBoard(const QString &fileName, const BoardDocument &document, QString &error,
               ProjectFormat format = ProjectFormat::Standard);
QString saveBoardParts(const QString &parentFolder, const BoardDocument &document, QString &error);
bool boardFitsStorage(const BoardDocument &document, QString &error);
std::optional<BoardDocument> openBoard(const QString &fileName, QString &error, bool *repaired = nullptr,
                                       ProjectFormat *format = nullptr);
bool sameProjectPath(const QString &a, const QString &b);
QByteArray encodeClipboard(const QList<BoardObject> &objects);
std::optional<QList<BoardObject>> decodeClipboard(const QByteArray &contents);

} // namespace canvasfabric
