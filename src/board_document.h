#pragma once

#include "ink_geometry.h"

#include <QByteArray>
#include <QColor>
#include <QSet>
#include <QSizeF>
#include <QString>
#include <QUuid>

class QPainter;

namespace canvasfabric {

enum class ObjectKind { Stroke, Line, Rectangle, Ellipse };

struct BoardObject {
    QUuid id = QUuid::createUuid();
    ObjectKind kind = ObjectKind::Stroke;
    QColor color = QColor(30, 41, 59);
    Brush brush;
    QList<InkPoint> points;

    QPainterPath outline() const;
    QRectF approximateBounds() const;
    void transform(qreal scale, QPointF anchor, QPointF offset);
};

struct BoardPage {
    QUuid id = QUuid::createUuid();
    QSizeF size = QSizeF(1600, 900);
    QColor background = Qt::white;
    QList<BoardObject> objects;
};

struct BoardDocument {
    QList<BoardPage> pages = {BoardPage{}};
};

class BoardHistory {
public:
    const BoardDocument &document() const;
    void reset(BoardDocument document);
    void commit(BoardDocument document);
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
    };

    QList<Revision> undo_;
    QList<Revision> redo_;
    Revision current_;
    quint64 revision_ = 0;
    quint64 saved_ = 0;
};

void paintObjects(QPainter &painter, const QList<BoardObject> &objects);
QRectF objectBounds(const QList<BoardObject> &objects);
QRectF pageBounds(const BoardPage &page);
bool eraseObjects(QList<BoardObject> &objects, QPointF from, QPointF to, qreal radius, bool wholeObject,
                  QRectF *changedBounds = nullptr);
bool eraseAlongPath(QList<BoardObject> &objects, const QList<QPointF> &path, qreal radius,
                    QList<QRectF> *changedBounds = nullptr);

bool saveBoard(const QString &fileName, const BoardDocument &document, QString &error);
std::optional<BoardDocument> openBoard(const QString &fileName, QString &error);
QByteArray encodeClipboard(const QList<BoardObject> &objects);
std::optional<QList<BoardObject>> decodeClipboard(const QByteArray &contents);

} // namespace canvasfabric
