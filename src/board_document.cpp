#include "board_document.h"

#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPainter>
#include <QPainterPathStroker>
#include <QSaveFile>

#include <algorithm>
#include <cmath>
#include <utility>

namespace canvasfabric {
namespace {

constexpr int FormatVersion = 1;
constexpr qsizetype MaximumFileBytes = 64 * 1024 * 1024;
constexpr int MaximumHistory = 100;
constexpr qreal MaximumCoordinate = 10'000'000;

QString kindName(ObjectKind kind)
{
    switch (kind) {
    case ObjectKind::Stroke: return QStringLiteral("stroke");
    case ObjectKind::Line: return QStringLiteral("line");
    case ObjectKind::Rectangle: return QStringLiteral("rectangle");
    case ObjectKind::Ellipse: return QStringLiteral("ellipse");
    }
    return {};
}

std::optional<ObjectKind> parseKind(const QJsonValue &value)
{
    for (const auto kind : {ObjectKind::Stroke, ObjectKind::Line, ObjectKind::Rectangle, ObjectKind::Ellipse}) {
        if (value.toString() == kindName(kind))
            return kind;
    }
    return std::nullopt;
}

bool isNumberIn(const QJsonValue &value, qreal lower, qreal upper)
{
    return value.isDouble() && value.toDouble() >= lower && value.toDouble() <= upper;
}

QJsonArray writeObjects(const QList<BoardObject> &objects)
{
    QJsonArray output;
    for (const auto &object : objects) {
        QJsonArray points;
        for (const auto &point : object.points) {
            QJsonArray values{point.position.x(), point.position.y()};
            if (point.pressure)
                values.append(*point.pressure);
            points.append(values);
        }
        output.append(QJsonObject{
            {QStringLiteral("id"), object.id.toString(QUuid::WithoutBraces)},
            {QStringLiteral("kind"), kindName(object.kind)},
            {QStringLiteral("color"), object.color.name(QColor::HexArgb)},
            {QStringLiteral("width"), QJsonArray{object.brush.minimumWidth, object.brush.maximumWidth}},
            {QStringLiteral("pressureExponent"), object.brush.pressureExponent},
            {QStringLiteral("points"), points}
        });
    }
    return output;
}

std::optional<QList<BoardObject>> readObjects(const QJsonValue &value, QSet<QUuid> &seen)
{
    if (!value.isArray())
        return std::nullopt;
    const auto entries = value.toArray();
    QList<BoardObject> objects;
    objects.reserve(entries.size());
    for (const auto &entry : entries) {
        if (!entry.isObject())
            return std::nullopt;
        const auto node = entry.toObject();
        const QUuid id(node.value(QStringLiteral("id")).toString());
        const auto kind = parseKind(node.value(QStringLiteral("kind")));
        const QColor color(node.value(QStringLiteral("color")).toString());
        const auto width = node.value(QStringLiteral("width")).toArray();
        const auto curve = node.value(QStringLiteral("pressureExponent"));
        const auto points = node.value(QStringLiteral("points")).toArray();
        if (id.isNull() || seen.contains(id) || !kind || !color.isValid()
            || width.size() != 2 || !isNumberIn(width.at(0), 0.001, MaximumCoordinate)
            || !isNumberIn(width.at(1), width.at(0).toDouble(), MaximumCoordinate)
            || !isNumberIn(curve, 0.01, 20) || points.isEmpty()
            || (*kind != ObjectKind::Stroke && points.size() != 2))
            return std::nullopt;
        seen.insert(id);
        QList<InkPoint> samples;
        samples.reserve(points.size());
        for (const auto &point : points) {
            const auto coordinates = point.toArray();
            if ((coordinates.size() != 2 && coordinates.size() != 3)
                || !isNumberIn(coordinates.at(0), -MaximumCoordinate, MaximumCoordinate)
                || !isNumberIn(coordinates.at(1), -MaximumCoordinate, MaximumCoordinate)
                || (coordinates.size() == 3 && !isNumberIn(coordinates.at(2), 0, 1)))
                return std::nullopt;
            InkPoint sample{QPointF(coordinates.at(0).toDouble(), coordinates.at(1).toDouble()), {}};
            if (coordinates.size() == 3)
                sample.pressure = coordinates.at(2).toDouble();
            samples.append(sample);
        }
        objects.append({id, *kind, color,
                         {width.at(0).toDouble(), width.at(1).toDouble(), curve.toDouble()}, std::move(samples)});
    }
    return objects;
}

qreal projectOntoSegment(QPointF point, QPointF from, QPointF to)
{
    const QPointF line = to - from;
    const qreal lengthSquared = QPointF::dotProduct(line, line);
    return lengthSquared > 0
        ? std::clamp(QPointF::dotProduct(point - from, line) / lengthSquared, 0.0, 1.0) : 0;
}

qreal squaredDistanceToSegment(QPointF point, QPointF from, QPointF to)
{
    const QPointF delta = point - (from + (to - from) * projectOntoSegment(point, from, to));
    return QPointF::dotProduct(delta, delta);
}

InkPoint interpolate(const InkPoint &from, const InkPoint &to, qreal at)
{
    if (at <= 0)
        return from;
    if (at >= 1)
        return to;
    std::optional<qreal> pressure;
    if (from.pressure || to.pressure)
        pressure = std::lerp(from.pressure.value_or(0.5), to.pressure.value_or(0.5), at);
    return {from.position + (to.position - from.position) * at, pressure};
}

std::optional<std::pair<qreal, qreal>> segmentRange(QPointF from, QPointF to, const QRectF &bounds)
{
    qreal start = 0;
    qreal end = 1;
    const auto clip = [&start, &end](qreal a, qreal b, qreal minimum, qreal maximum) {
        if (a == b)
            return a >= minimum && a <= maximum;
        const qreal t1 = (minimum - a) / (b - a);
        const qreal t2 = (maximum - a) / (b - a);
        start = std::max(start, std::min(t1, t2));
        end = std::min(end, std::max(t1, t2));
        return start <= end;
    };
    if (!clip(from.x(), to.x(), bounds.left(), bounds.right())
        || !clip(from.y(), to.y(), bounds.top(), bounds.bottom()))
        return std::nullopt;
    return std::pair{start, end};
}

QPainterPath shapeCenterLine(const BoardObject &object)
{
    const auto first = object.points.first().position;
    const auto last = object.points.last().position;
    const auto bounds = QRectF(first, last).normalized();
    QPainterPath center;
    if (object.kind == ObjectKind::Line || bounds.isEmpty()) {
        center.moveTo(first);
        center.lineTo(last);
    } else if (object.kind == ObjectKind::Rectangle) {
        center.addRect(bounds);
    } else {
        center.addEllipse(bounds);
    }
    return center;
}

BoardObject representAsStroke(const BoardObject &shape)
{
    BoardObject stroke = shape;
    stroke.kind = ObjectKind::Stroke;
    const qreal width = inkWidth(shape.brush, {});
    stroke.brush = {width, width, 1};
    stroke.points.clear();
    const auto polygons = shapeCenterLine(shape).toSubpathPolygons();
    if (!polygons.isEmpty()) {
        for (const auto &point : polygons.first())
            stroke.points.append({point, {}});
    } else {
        stroke.points.append({shape.points.first().position, {}});
    }
    return stroke;
}

struct EraserSweep {
    QPointF from;
    QPointF to;
    qreal radius;

    bool hits(const InkPoint &point, const Brush &brush) const
    {
        const qreal reach = radius + inkWidth(brush, point.pressure) / 2;
        return squaredDistanceToSegment(point.position, from, to) <= reach * reach;
    }

    qreal closestInkSample(QPointF start, QPointF end) const
    {
        const qreal first = projectOntoSegment(from, start, end);
        if (from == to)
            return first;
        QPointF intersection;
        if (QLineF(start, end).intersects(QLineF(from, to), &intersection) == QLineF::BoundedIntersection)
            return projectOntoSegment(intersection, start, end);
        const qreal last = projectOntoSegment(to, start, end);
        const auto delta = end - start;
        return squaredDistanceToSegment(start + delta * first, from, to)
                <= squaredDistanceToSegment(start + delta * last, from, to) ? first : last;
    }

    std::optional<QList<QList<InkPoint>>> cut(const BoardObject &object, QRectF *changedBounds) const
    {
        const auto &points = object.points;
        const qreal inkRadius = object.brush.maximumWidth / 2;
        const qreal reach = radius + inkRadius;
        const QRectF bounds = QRectF(from, to).normalized().adjusted(-reach, -reach, reach, reach);
        QList<QList<InkPoint>> parts;
        QList<InkPoint> part;
        bool hit = hits(points.first(), object.brush);
        bool changed = hit;
        if (!hit)
            part.append(points.first());
        else if (changedBounds) {
            const auto point = points.first().position;
            *changedBounds = QRectF(point, point).adjusted(-inkRadius, -inkRadius, inkRadius, inkRadius);
        }
        for (qsizetype index = 1; index < points.size(); ++index) {
            const auto &a = points.at(index - 1);
            const auto &b = points.at(index);
            const auto range = segmentRange(a.position, b.position, bounds);
            if (!range && !hit) {
                part.append(b);
                continue;
            }
            qreal previousT = 0;
            bool segmentChanged = hit;
            const auto push = [&](qreal t) {
                const auto sample = interpolate(a, b, t);
                const bool nextHit = hits(sample, object.brush);
                if (nextHit != hit) {
                    segmentChanged = true;
                    qreal left = previousT;
                    qreal right = t;
                    for (int step = 0; step < 16; ++step) {
                        const qreal mid = (left + right) / 2;
                        if (hits(interpolate(a, b, mid), object.brush) == hit)
                            left = mid;
                        else
                            right = mid;
                    }
                    part.append(interpolate(a, b, hit ? right : left));
                    if (nextHit) {
                        parts.append(std::exchange(part, {}));
                        changed = true;
                    }
                }
                previousT = t;
                hit = nextHit;
            };
            if (range) {
                const auto delta = b.position - a.position;
                const qreal covered = std::hypot(delta.x(), delta.y()) * (range->second - range->first);
                const auto steps = static_cast<int>(std::ceil(std::clamp(
                    covered / std::max(0.25, radius / 3), 1.0, 4096.0)));
                // A shallow intersection can fall entirely between two regular samples.
                const qreal closest = closestInkSample(a.position, b.position);
                for (int step = 0; step <= steps; ++step) {
                    const qreal t = std::lerp(range->first, range->second, static_cast<qreal>(step) / steps);
                    if (step > 0 && previousT < closest && closest < t)
                        push(closest);
                    push(t);
                }
            }
            if (previousT < 1)
                push(1);
            if (changedBounds && segmentChanged) {
                const auto span = QRectF(a.position, b.position).normalized();
                *changedBounds = changedBounds->united(span.adjusted(-inkRadius, -inkRadius, inkRadius, inkRadius));
            }
            if (!hit)
                part.append(b);
        }
        if (!part.isEmpty())
            parts.append(std::move(part));
        if (changed)
            return parts;
        return std::nullopt;
    }
};

} // namespace

QPainterPath BoardObject::outline() const
{
    if (kind == ObjectKind::Stroke || points.size() < 2)
        return inkOutline(points, brush);
    if (points.first().position == points.last().position)
        return inkOutline({points.first()}, brush);

    QPainterPathStroker stroker;
    stroker.setWidth(inkWidth(brush, {}));
    stroker.setCapStyle(Qt::RoundCap);
    stroker.setJoinStyle(Qt::RoundJoin);
    return stroker.createStroke(shapeCenterLine(*this));
}

QRectF BoardObject::approximateBounds() const
{
    if (points.isEmpty())
        return {};
    auto left = points.constFirst().position.x();
    auto right = left;
    auto top = points.constFirst().position.y();
    auto bottom = top;
    for (const auto &point : points) {
        left = std::min(left, point.position.x());
        right = std::max(right, point.position.x());
        top = std::min(top, point.position.y());
        bottom = std::max(bottom, point.position.y());
    }
    const auto radius = brush.maximumWidth / 2;
    return QRectF(QPointF(left - radius, top - radius), QPointF(right + radius, bottom + radius));
}

void BoardObject::transform(qreal scale, QPointF anchor, QPointF offset)
{
    for (auto &point : points)
        point.position = anchor + (point.position - anchor) * scale + offset;
    brush.minimumWidth *= scale;
    brush.maximumWidth *= scale;
}

const BoardDocument &BoardHistory::document() const { return current_.document; }
bool BoardHistory::canUndo() const { return !undo_.isEmpty(); }
bool BoardHistory::canRedo() const { return !redo_.isEmpty(); }
bool BoardHistory::modified() const { return current_.number != saved_; }
void BoardHistory::markSaved() { saved_ = current_.number; }

void BoardHistory::reset(BoardDocument document)
{
    undo_.clear();
    redo_.clear();
    current_ = {std::move(document), ++revision_};
    markSaved();
}

void BoardHistory::commit(BoardDocument document)
{
    undo_.append(std::exchange(current_, {std::move(document), ++revision_}));
    redo_.clear();
    if (undo_.size() > MaximumHistory)
        undo_.removeFirst();
}

void BoardHistory::resizePage(QUuid pageId, QSizeF size)
{
    const auto resize = [&](Revision &revision) {
        auto &pages = revision.document.pages;
        const auto page = std::find_if(pages.cbegin(), pages.cend(), [&](const auto &item) { return item.id == pageId; });
        if (page != pages.cend() && page->size != size)
            pages[std::distance(pages.cbegin(), page)].size = size;
    };
    resize(current_);
    for (auto &revision : undo_)
        resize(revision);
    for (auto &revision : redo_)
        resize(revision);
}

bool BoardHistory::undo()
{
    if (!canUndo())
        return false;
    redo_.append(std::exchange(current_, undo_.takeLast()));
    return true;
}

bool BoardHistory::redo()
{
    if (!canRedo())
        return false;
    undo_.append(std::exchange(current_, redo_.takeLast()));
    return true;
}

void paintObjects(QPainter &painter, const QList<BoardObject> &objects)
{
    for (const auto &object : objects)
        painter.fillPath(object.outline(), object.color);
}

QRectF objectBounds(const QList<BoardObject> &objects)
{
    QRectF bounds;
    for (const auto &object : objects)
        bounds = bounds.united(object.outline().boundingRect());
    return bounds;
}

QRectF pageBounds(const BoardPage &page)
{
    return QRectF(QPointF(), page.size).united(objectBounds(page.objects));
}

bool eraseObjects(QList<BoardObject> &objects, QPointF from, QPointF to, qreal radius, bool wholeObject,
                  QRectF *changedBounds)
{
    const EraserSweep sweep{from, to, radius};
    const auto outlineOfSweep = wholeObject ? inkOutline({{from, {}}, {to, {}}}, {2 * radius, 2 * radius, 1})
                                            : QPainterPath{};
    const auto bounds = QRectF(from, to).normalized().adjusted(-radius, -radius, radius, radius);
    bool changed = false;
    for (qsizetype index = objects.size(); index > 0;) {
        --index;
        const auto &object = std::as_const(objects).at(index);
        const auto objectBounds = object.approximateBounds();
        if (!bounds.intersects(objectBounds))
            continue;
        if (wholeObject) {
            const auto outline = object.outline();
            if (outlineOfSweep.intersects(outline)) {
                if (changedBounds)
                    *changedBounds = changedBounds->united(outline.boundingRect());
                objects.removeAt(index);
                changed = true;
            }
            continue;
        }
        const auto stroke = object.kind == ObjectKind::Stroke ? object : representAsStroke(object);
        QRectF modifiedSpans;
        auto parts = sweep.cut(stroke, changedBounds && object.kind == ObjectKind::Stroke ? &modifiedSpans : nullptr);
        if (!parts)
            continue;
        if (changedBounds)
            *changedBounds = changedBounds->united(object.kind == ObjectKind::Stroke ? modifiedSpans : objectBounds);
        if (object.kind != ObjectKind::Stroke && parts->size() > 1
            && parts->constFirst().constFirst().position == parts->constLast().constLast().position) {
            auto tail = parts->takeLast();
            tail.removeLast();
            tail.append(parts->constFirst());
            parts->first() = std::move(tail);
        }
        objects.removeAt(index);
        for (qsizetype part = 0; part < parts->size(); ++part) {
            auto replacement = stroke;
            replacement.points = std::move((*parts)[part]);
            if (part != 0)
                replacement.id = QUuid::createUuid();
            objects.insert(index + part, std::move(replacement));
        }
        changed = true;
    }
    return changed;
}

bool eraseAlongPath(QList<BoardObject> &objects, const QList<QPointF> &path, qreal radius,
                    QList<QRectF> *changedBounds)
{
    if (path.isEmpty())
        return false;
    struct Segment {
        QPointF from;
        QPointF to;
        QRectF bounds;
    };
    QList<Segment> segments;
    auto previous = path.constFirst();
    QRectF totalBounds;
    for (const auto &point : path) {
        const auto bounds = QRectF(previous, point).normalized().adjusted(-radius, -radius, radius, radius);
        totalBounds = totalBounds.united(bounds);
        segments.append({previous, point, bounds});
        previous = point;
    }

    bool changed = false;
    QList<BoardObject> result;
    result.reserve(objects.size());
    for (const auto &object : std::as_const(objects)) {
        const auto bounds = object.approximateBounds();
        if (!bounds.intersects(totalBounds)) {
            result.append(object);
            continue;
        }
        QList<BoardObject> remaining{object};
        for (const auto &segment : std::as_const(segments)) {
            if (remaining.isEmpty())
                break;
            if (!bounds.intersects(segment.bounds))
                continue;
            QRectF modifiedSpans;
            if (eraseObjects(remaining, segment.from, segment.to, radius, false,
                             changedBounds ? &modifiedSpans : nullptr)) {
                changed = true;
                if (changedBounds)
                    changedBounds->append(modifiedSpans);
            }
        }
        result.append(remaining);
    }
    if (changed)
        objects = std::move(result);
    return changed;
}

bool saveBoard(const QString &fileName, const BoardDocument &document, QString &error)
{
    QJsonArray pages;
    for (const auto &page : document.pages) {
        pages.append(QJsonObject{
            {QStringLiteral("id"), page.id.toString(QUuid::WithoutBraces)},
            {QStringLiteral("size"), QJsonArray{page.size.width(), page.size.height()}},
            {QStringLiteral("background"), page.background.name(QColor::HexArgb)},
            {QStringLiteral("objects"), writeObjects(page.objects)}
        });
    }
    const auto contents = QJsonDocument(QJsonObject{
        {QStringLiteral("format"), QStringLiteral("CanvasFabric")},
        {QStringLiteral("version"), FormatVersion},
        {QStringLiteral("pages"), pages}
    }).toJson(QJsonDocument::Compact);
    if (contents.size() > MaximumFileBytes) {
        error = QStringLiteral("工程超过 64 MiB。");
        return false;
    }
    QSaveFile file(fileName);
    if (!file.open(QIODevice::WriteOnly) || file.write(contents) != contents.size() || !file.commit()) {
        error = file.errorString();
        return false;
    }
    return true;
}

std::optional<BoardDocument> openBoard(const QString &fileName, QString &error)
{
    QFile file(fileName);
    if (!file.open(QIODevice::ReadOnly)) {
        error = file.errorString();
        return std::nullopt;
    }
    const auto contents = file.read(MaximumFileBytes + 1);
    if (contents.size() > MaximumFileBytes) {
        error = QStringLiteral("工程超过 64 MiB。");
        return std::nullopt;
    }
    QJsonParseError parse;
    const auto root = QJsonDocument::fromJson(contents, &parse).object();
    if (parse.error != QJsonParseError::NoError || root.value(QStringLiteral("format")) != QStringLiteral("CanvasFabric")) {
        error = QStringLiteral("无法读取 CanvasFabric 工程。");
        return std::nullopt;
    }
    if (root.value(QStringLiteral("version")) != FormatVersion) {
        error = QStringLiteral("此版本无法打开该工程格式。");
        return std::nullopt;
    }
    error = QStringLiteral("板页或对象数据不完整。");
    const auto nodes = root.value(QStringLiteral("pages")).toArray();
    if (nodes.isEmpty())
        return std::nullopt;
    BoardDocument document;
    document.pages.clear();
    QSet<QUuid> seen;
    for (const auto &value : nodes) {
        const auto node = value.toObject();
        const QUuid id(node.value(QStringLiteral("id")).toString());
        const auto size = node.value(QStringLiteral("size")).toArray();
        const QColor background(node.value(QStringLiteral("background")).toString());
        if (id.isNull() || seen.contains(id) || size.size() != 2 || !background.isValid()
            || !isNumberIn(size.at(0), 1, MaximumCoordinate) || !isNumberIn(size.at(1), 1, MaximumCoordinate))
            return std::nullopt;
        seen.insert(id);
        auto objects = readObjects(node.value(QStringLiteral("objects")), seen);
        if (!objects)
            return std::nullopt;
        document.pages.append({id, QSizeF(size.at(0).toDouble(), size.at(1).toDouble()), background, std::move(*objects)});
    }
    error.clear();
    return document;
}

QByteArray encodeClipboard(const QList<BoardObject> &objects)
{
    return QJsonDocument(QJsonObject{
        {QStringLiteral("version"), FormatVersion},
        {QStringLiteral("objects"), writeObjects(objects)}
    }).toJson(QJsonDocument::Compact);
}

std::optional<QList<BoardObject>> decodeClipboard(const QByteArray &contents)
{
    if (contents.size() > MaximumFileBytes)
        return std::nullopt;
    const auto root = QJsonDocument::fromJson(contents).object();
    if (root.value(QStringLiteral("version")) != FormatVersion)
        return std::nullopt;
    QSet<QUuid> seen;
    return readObjects(root.value(QStringLiteral("objects")), seen);
}

} // namespace canvasfabric
