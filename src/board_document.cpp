#include "board_document.h"
#include "ui_language.h"


#include <QBuffer>
#include <QCryptographicHash>
#include <QFile>
#include <QFileInfo>
#include <QDir>
#include <QTemporaryDir>
#include <QFontMetricsF>
#include <QFuture>
#include <QImageReader>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMutex>
#include <QPainter>
#include <QPainterPathStroker>
#include <QSaveFile>
#include <QScopeGuard>
#include <QTextLayout>
#include <QThreadPool>
#include <QtConcurrentRun>
#include <QtEndian>

#include <windows.h>
#include <bcrypt.h>
#include <compressapi.h>

#include <algorithm>
#include <bit>
#include <charconv>
#include <cmath>
#include <limits>
#include <utility>

namespace canvasfabric {
namespace {

constexpr int FormatVersion = 1;
constexpr int ImageFormatVersion = 2;
constexpr qsizetype MinimumCompressionBytes = 32 * 1024;
constexpr QByteArrayView CompressedProjectMagic("CanvasFabric\x1a");
constexpr char CompressedProjectVersion = 1;
constexpr char CompactVersion = 2;
constexpr qsizetype ProjectSizeOffset = CompressedProjectMagic.size() + 1;
constexpr qsizetype ProjectDigestOffset = ProjectSizeOffset + sizeof(quint32);
constexpr qsizetype ProjectDigestSize = 32;
constexpr qsizetype ProjectHeaderSize = ProjectDigestOffset + ProjectDigestSize;
constexpr qsizetype MaximumEncodedImageCacheBytes = 48 * 1024 * 1024;
constexpr qint64 MinimumParallelImagePixels = 512 * 1024;
constexpr int ParallelImageEncoders = 2;
constexpr int MaximumHistory = 100;


struct EncodedImage {
    QString base64;
    bool loaded = false;
};

QMutex encodedImagesMutex;
QCache<qint64, EncodedImage> encodedImages(MaximumEncodedImageCacheBytes);

QByteArray projectDigest(QByteArrayView json)
{
    QByteArray digest(ProjectDigestSize, Qt::Uninitialized);
    // CNG's input argument is read-only despite its mutable pointer type.
    auto *input = const_cast<unsigned char *>(reinterpret_cast<const unsigned char *>(json.data()));
    if (BCryptHash(BCRYPT_SHA256_ALG_HANDLE, nullptr, 0, input, ULONG(json.size()),
                   reinterpret_cast<PUCHAR>(digest.data()), ULONG(digest.size())) >= 0)
        return digest;
    return QCryptographicHash::hash(json, QCryptographicHash::Sha256);
}

QByteArray compressProject(QByteArrayView json, bool compact)
{
    if (!compact && json.size() < MinimumCompressionBytes)
        return {};
    COMPRESSOR_HANDLE compressor = nullptr;
    if (!CreateCompressor(COMPRESS_ALGORITHM_XPRESS_HUFF, nullptr, &compressor))
        return {};
    const auto close = qScopeGuard([compressor] { CloseCompressor(compressor); });

    // Keep the original layout unless compression saves at least five percent.
    QByteArray packed(compact ? json.size() + json.size() / 10 + 4096
                              : json.size() - json.size() / 20, Qt::Uninitialized);
    auto *header = packed.data();
    SIZE_T compressedSize = 0;
    if (!Compress(compressor, json.data(), SIZE_T(json.size()), header + ProjectHeaderSize,
                  SIZE_T(packed.size() - ProjectHeaderSize), &compressedSize))
        return {};

    std::copy_n(CompressedProjectMagic.data(), CompressedProjectMagic.size(), header);
    header[CompressedProjectMagic.size()] = compact ? CompactVersion : CompressedProjectVersion;
    qToLittleEndian(quint32(json.size()), header + ProjectSizeOffset);
    const auto digest = projectDigest(json);
    std::copy_n(digest.constData(), ProjectDigestSize, header + ProjectDigestOffset);
    packed.resize(ProjectHeaderSize + qsizetype(compressedSize));
    // Cover even unused codec padding and detect a truncated stream before decoding.
    if (compact)
        packed.append(projectDigest(packed));
    return packed;
}

QByteArray decompressProject(QByteArrayView packed, QString &error)
{
    error = uiText("工程压缩数据已损坏。");
    if (packed.size() <= ProjectHeaderSize)
        return {};
    const char version = packed[CompressedProjectMagic.size()];
    if (version != CompressedProjectVersion && version != CompactVersion) {
        error = uiText("此版本无法打开该工程格式。");
        return {};
    }
    if (version == CompactVersion) {
        if (packed.size() <= ProjectHeaderSize + ProjectDigestSize
            || projectDigest(packed.chopped(ProjectDigestSize)) != packed.last(ProjectDigestSize))
            return {};
        packed = packed.chopped(ProjectDigestSize);
    }
    const auto size = qFromLittleEndian<quint32>(packed.data() + ProjectSizeOffset);
    if (size > MaximumFileBytes) {
        error = uiText("工程超过 64 MiB。");
        return {};
    }
    if (size == 0)
        return {};

    DECOMPRESSOR_HANDLE decompressor = nullptr;
    if (!CreateDecompressor(COMPRESS_ALGORITHM_XPRESS_HUFF, nullptr, &decompressor))
        return {};
    const auto close = qScopeGuard([decompressor] { CloseDecompressor(decompressor); });
    const auto compressed = packed.sliced(ProjectHeaderSize);
    QByteArray json(size, Qt::Uninitialized);
    SIZE_T uncompressedSize = 0;
    if (!Decompress(decompressor, compressed.data(), SIZE_T(compressed.size()), json.data(), size, &uncompressedSize)
        || uncompressedSize != size
        || projectDigest(json) != packed.sliced(ProjectDigestOffset, ProjectDigestSize))
        return {};
    return json;
}

QString kindName(ObjectKind kind)
{
    switch (kind) {
    case ObjectKind::Stroke: return QStringLiteral("stroke");
    case ObjectKind::Line: return QStringLiteral("line");
    case ObjectKind::Rectangle: return QStringLiteral("rectangle");
    case ObjectKind::Ellipse: return QStringLiteral("ellipse");
    case ObjectKind::Text: return QStringLiteral("text");
    case ObjectKind::Image: return QStringLiteral("image");
    }
    return {};
}

std::optional<ObjectKind> parseKind(const QJsonValue &value)
{
    for (const auto kind : {ObjectKind::Stroke, ObjectKind::Line, ObjectKind::Rectangle, ObjectKind::Ellipse,
                            ObjectKind::Text, ObjectKind::Image}) {
        if (value.toString() == kindName(kind))
            return kind;
    }
    return std::nullopt;
}

bool isNumberIn(const QJsonValue &value, qreal lower, qreal upper)
{
    return value.isDouble() && value.toDouble() >= lower && value.toDouble() <= upper;
}

qint64 pixelCount(QSize size)
{
    return size.isEmpty() ? 0 : qint64(size.width()) * size.height();
}

EncodedImage cachedImage(qint64 key, bool reuseLoaded)
{
    const QMutexLocker lock(&encodedImagesMutex);
    const auto *cached = encodedImages.object(key);
    return cached && (reuseLoaded || !cached->loaded) ? *cached : EncodedImage{};
}

void cacheImage(qint64 key, const EncodedImage &image)
{
    const qsizetype bytes = image.base64.size() * qsizetype(sizeof(QChar));
    if (bytes <= MaximumEncodedImageCacheBytes) {
        const QMutexLocker lock(&encodedImagesMutex);
        encodedImages.insert(key, new EncodedImage(image), bytes);
    }
}

QImage readEmbeddedImage(const QJsonValue &value, qint64 &remainingPixels)
{
    const auto encoded = value.toString();
    auto decoded = QByteArray::fromBase64Encoding(encoded.toLatin1(), QByteArray::AbortOnBase64DecodingErrors);
    if (!decoded || decoded.decoded.isEmpty())
        return {};
    QBuffer stream(&decoded.decoded);
    stream.open(QIODevice::ReadOnly);
    QImageReader reader(&stream, "png");
    const auto size = reader.size();
    const qint64 count = pixelCount(size);
    if (!count || count > remainingPixels || size.width() > MaximumBoardImageSide || size.height() > MaximumBoardImageSide)
        return {};
    auto image = reader.read();
    if (image.size() != size)
        return {};
    remainingPixels -= count;
    // Reuse a complete PNG only after the decoder has consumed it successfully.
    if (stream.atEnd())
        cacheImage(image.cacheKey(), {encoded, true});
    return image;
}

EncodedImage encodeImage(const QImage &image, bool reuseLoaded)
{
    const auto key = image.cacheKey();
    if (auto cached = cachedImage(key, reuseLoaded); !cached.base64.isEmpty())
        return cached;

    QByteArray png;
    QBuffer stream(&png);
    if (!stream.open(QIODevice::WriteOnly) || !image.save(&stream, "PNG"))
        return {};
    EncodedImage encoded{QString::fromLatin1(png.toBase64())};
    cacheImage(key, encoded);
    return encoded;
}

class ProjectImageEncoder {
public:
    ProjectImageEncoder(const BoardDocument &document, bool reuseLoaded) : reuseLoaded_(reuseLoaded)
    {
        QSet<qint64> queued;
        for (const auto &page : document.pages) {
            for (const auto &object : page.objects) {
                if (object.kind != ObjectKind::Image || pixelCount(object.image.size()) < MinimumParallelImagePixels)
                    continue;
                const auto key = object.image.cacheKey();
                if (!queued.contains(key) && cachedImage(key, reuseLoaded_).base64.isEmpty()) {
                    queued.insert(key);
                    images_.append(object.image);
                }
            }
        }
        pool_.setMaxThreadCount(ParallelImageEncoders);
        startJobs();
    }

    QString encode(const QImage &image)
    {
        auto job = jobs_.take(image.cacheKey());
        auto encoded = job.isValid() ? job.takeResult() : encodeImage(image, reuseLoaded_);
        reusedLoaded_ |= encoded.loaded;
        startJobs();
        return std::move(encoded.base64);
    }

    bool reusedLoaded() const { return reusedLoaded_; }

private:
    void startJobs()
    {
        // Limit both active encoders and completed results waiting for serialization.
        while (jobs_.size() < ParallelImageEncoders && next_ < images_.size()) {
            const auto &image = images_.at(next_++);
            jobs_.insert(image.cacheKey(), QtConcurrent::run(&pool_, encodeImage, image, reuseLoaded_));
        }
    }

    QThreadPool pool_;
    QList<QImage> images_;
    QHash<qint64, QFuture<EncodedImage>> jobs_;
    qsizetype next_ = 0;
    bool reuseLoaded_;
    bool reusedLoaded_ = false;
};

std::optional<QJsonArray> writeObjects(const QList<BoardObject> &objects, int &version,
                                      ProjectImageEncoder *images = nullptr)
{
    QJsonArray output;
    for (const auto &object : objects) {
        QJsonArray points;
        // Clipboard payloads include the points here. Files stream them after metadata.
        if (!images) {
            for (const auto &point : object.points) {
                QJsonArray values{point.position.x(), point.position.y()};
                if (point.pressure)
                    values.append(*point.pressure);
                points.append(values);
            }
        }
        QJsonObject node{
            {QStringLiteral("id"), object.id.toString(QUuid::WithoutBraces)},
            {QStringLiteral("kind"), kindName(object.kind)},
            {QStringLiteral("color"), object.color.name(QColor::HexArgb)},
            {QStringLiteral("width"), QJsonArray{object.brush.minimumWidth, object.brush.maximumWidth}},
            {QStringLiteral("pressureExponent"), object.brush.pressureExponent},
            {QStringLiteral("points"), points}
        };
        if (object.kind == ObjectKind::Text) {
            node.insert(QStringLiteral("text"), object.text);
            node.insert(QStringLiteral("textSize"), object.textSize);
            if (!object.textBox.isEmpty())
                node.insert(QStringLiteral("textBox"), QJsonArray{object.textBox.width(), object.textBox.height()});
            node.insert(QStringLiteral("bold"), object.textBold);
            node.insert(QStringLiteral("italic"), object.textItalic);
            node.insert(QStringLiteral("underline"), object.textUnderline);
        } else if (object.kind == ObjectKind::Image) {
            const auto encoded = images ? images->encode(object.image) : encodeImage(object.image, false).base64;
            if (encoded.isEmpty())
                return std::nullopt;
            node.insert(QStringLiteral("png"), encoded);
            node.insert(QStringLiteral("rotation"), object.imageRotation);
            version = ImageFormatVersion;
        }
        output.append(node);
    }
    return output;
}

// v2 payload: LE32 metadata length, LE32 object count, JSON without samples,
// one LE32 sample count per object and 24 byte planes of IEEE-754 XOR deltas.
// Each object starts from zero. The reserved NaN distinguishes no pressure from 0.
constexpr quint64 MissingPressure = 0x7ff8000000000000ULL;
constexpr qsizetype BytesPerSample = 24;

struct CompactReader {
    QByteArrayView counts;
    QByteArrayView planes;
    qsizetype offset = 0;

    QByteArray metadata(QByteArrayView raw)
    {
        if (raw.size() < 8)
            return {};
        const qsizetype size = qFromLittleEndian<quint32>(raw.data());
        const qsizetype table = qsizetype(qFromLittleEndian<quint32>(raw.data() + 4)) * 4;
        if (size > raw.size() - 8 || table > raw.size() - 8 - size)
            return {};
        counts = raw.sliced(8 + size, table);
        planes = raw.sliced(8 + size + table);
        if (planes.size() % BytesPerSample)
            return {};
        return QByteArray(raw.data() + 8, size);
    }

    bool read(QList<InkPoint> &samples)
    {
        if (counts.isEmpty())
            return false;
        const qsizetype count = qFromLittleEndian<quint32>(counts.data());
        counts = counts.sliced(4);
        const auto total = planes.size() / BytesPerSample;
        if (!count || count > total - offset)
            return false;
        samples.reserve(count);
        quint64 value[3]{};
        for (qsizetype i = 0; i < count; ++i, ++offset) {
            for (int j = 0; j < BytesPerSample; ++j)
                value[j / 8] ^= quint64(quint8(planes[j * total + offset])) << (8 * (j % 8));
            const auto x = std::bit_cast<double>(value[0]);
            const auto y = std::bit_cast<double>(value[1]);
            const auto p = std::bit_cast<double>(value[2]);
            if (!(std::abs(x) <= MaximumCoordinate && std::abs(y) <= MaximumCoordinate)
                || (value[2] != MissingPressure && !(p >= 0 && p <= 1)))
                return false;
            InkPoint sample{{x, y}, {}};
            if (value[2] != MissingPressure)
                sample.pressure = p;
            samples.append(sample);
        }
        return true;
    }
};

std::optional<QList<BoardObject>> readObjects(const QJsonValue &value, QSet<QUuid> &seen,
                                             int version, qint64 &remainingPixels, bool *repaired = nullptr,
                                             CompactReader *packed = nullptr)
{
    // Old builds let repeated selection scaling produce positive sub-minimum sizes.
    const auto dimension = [repaired](qreal value) {
        if (value >= MinimumBoardDimension)
            return value;
        if (repaired)
            *repaired = true;
        return MinimumBoardDimension;
    };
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
        QList<InkPoint> samples;
        if (packed && (!node.value(QStringLiteral("points")).isArray() || !points.isEmpty()
                       || !packed->read(samples)))
            return std::nullopt;
        const auto count = packed ? samples.size() : points.size();
        if (id.isNull() || seen.contains(id) || !kind || !color.isValid()
            || width.size() != 2 || !isNumberIn(width.at(0), std::numeric_limits<double>::min(), MaximumCoordinate)
            || !isNumberIn(width.at(1), width.at(0).toDouble(), MaximumCoordinate)
            || !isNumberIn(curve, 0.01, 20) || count == 0)
            return std::nullopt;
        const auto text = node.value(QStringLiteral("text")).toString();
        const auto textSize = node.value(QStringLiteral("textSize"));
        if (*kind == ObjectKind::Text) {
            if (count != 1 || text.size() > MaximumBoardTextLength || text.trimmed().isEmpty()
                || !isNumberIn(textSize, std::numeric_limits<double>::min(), MaximumCoordinate))
                return std::nullopt;
        } else if (*kind != ObjectKind::Stroke && count != 2) {
            return std::nullopt;
        }
        seen.insert(id);
        if (!packed)
            samples.reserve(count);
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
        BoardObject object;
        object.id = id;
        object.kind = *kind;
        object.color = color;
        object.brush = {dimension(width.at(0).toDouble()), dimension(width.at(1).toDouble()), curve.toDouble()};
        object.points = std::move(samples);
        if (*kind == ObjectKind::Text) {
            object.text = text;
            object.textSize = dimension(textSize.toDouble());
            const auto box = node.value(QStringLiteral("textBox"));
            if (!box.isUndefined()) {
                const auto dimensions = box.toArray();
                if (dimensions.size() != 2 || !isNumberIn(dimensions.at(0), std::numeric_limits<double>::min(), MaximumCoordinate)
                    || !isNumberIn(dimensions.at(1), std::numeric_limits<double>::min(), MaximumCoordinate))
                    return std::nullopt;
                object.textBox = QSizeF(dimension(dimensions.at(0).toDouble()), dimension(dimensions.at(1).toDouble()));
            }
            object.textBold = node.value(QStringLiteral("bold")).toBool();
            object.textItalic = node.value(QStringLiteral("italic")).toBool();
            object.textUnderline = node.value(QStringLiteral("underline")).toBool();
        } else if (*kind == ObjectKind::Image) {
            const QRectF area(object.points.front().position, object.points.back().position);
            const auto angle = node.value(QStringLiteral("rotation"));
            if (version < ImageFormatVersion || area.normalized().isEmpty()
                || (!angle.isUndefined() && !isNumberIn(angle, -360, 360)))
                return std::nullopt;
            object.image = readEmbeddedImage(node.value(QStringLiteral("png")), remainingPixels);
            if (object.image.isNull())
                return std::nullopt;
            object.imageRotation = angle.toDouble();
        }
        objects.append(std::move(object));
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

QStringList boardTextLines(QStringView text, const QFont &font, qreal width)
{
    QStringList lines;
    for (const auto paragraph : text.split(u'\n')) {
        auto plain = paragraph.toString().replace(u'\t', QStringLiteral("    "));
        if (width <= 0 || plain.isEmpty()) {
            lines.append(std::move(plain));
            continue;
        }
        QTextLayout layout(plain, font);
        QTextOption options;
        options.setWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);
        layout.setTextOption(options);
        layout.beginLayout();
        for (auto line = layout.createLine(); line.isValid(); line = layout.createLine()) {
            line.setLineWidth(width);
            lines.append(plain.mid(line.textStart(), line.textLength()));
        }
        layout.endLayout();
    }
    return lines;
}

QFont BoardObject::textFont(int pixelSize) const
{
    QFont font(BoardTextFamily);
    font.setPixelSize(pixelSize);
    font.setBold(textBold);
    font.setItalic(textItalic);
    font.setUnderline(textUnderline);
    return font;
}

QRectF BoardObject::imageRect() const
{
    return points.size() == 2 ? QRectF(points.front().position, points.back().position).normalized() : QRectF{};
}

QPainterPath BoardObject::outline() const
{
    if (kind == ObjectKind::Image) {
        const auto rect = imageRect();
        QPainterPath path;
        if (!rect.isEmpty()) {
            path.addRect(rect);
            const auto center = rect.center();
            return QTransform::fromTranslate(center.x(), center.y()).rotate(imageRotation)
                .translate(-center.x(), -center.y()).map(path);
        }
        return path;
    }
    if (kind == ObjectKind::Text && !points.isEmpty()) {
        constexpr int referenceSize = 64;
        auto font = textFont(referenceSize);
        font.setUnderline(false);
        const QFontMetricsF metrics(font);
        QPainterPath letters;
        letters.setFillRule(Qt::WindingFill);
        qreal baseline = metrics.ascent();
        const qreal scale = textSize / referenceSize;
        const qreal width = textBox.isEmpty() ? 0 : textBox.width() / scale;
        for (const auto &line : boardTextLines(text, font, width)) {
            letters.addText(QPointF(0, baseline), font, line);
            if (textUnderline && !line.trimmed().isEmpty())
                letters.addRect(0, baseline + metrics.underlinePos(), metrics.horizontalAdvance(line), metrics.lineWidth());
            baseline += metrics.lineSpacing();
        }
        const auto origin = points.constFirst().position;
        return QTransform::fromTranslate(origin.x(), origin.y()).scale(scale, scale).map(letters);
    }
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
    if (kind == ObjectKind::Text || kind == ObjectKind::Image)
        return outline().boundingRect();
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
    if (kind == ObjectKind::Text) {
        textSize *= scale;
        if (!textBox.isEmpty())
            textBox *= scale;
    } else if (kind != ObjectKind::Image) {
        brush.minimumWidth *= scale;
        brush.maximumWidth *= scale;
    }
}

BoardGeometryCache::Entry *BoardGeometryCache::entry(const BoardObject &object)
{
    auto *cached = entries_.object(object.id);
    if (cached) {
        const auto &original = cached->object;
        // Retaining the implicitly shared points lets edited copies detach, even when they keep the same ID.
        if (original.kind == object.kind && original.points.size() == object.points.size()
            && original.points.constData() == object.points.constData()
            && original.brush.minimumWidth == object.brush.minimumWidth
            && original.brush.maximumWidth == object.brush.maximumWidth
            && original.brush.pressureExponent == object.brush.pressureExponent
            && original.text == object.text && original.textSize == object.textSize && original.textBox == object.textBox
            && original.textBold == object.textBold && original.textItalic == object.textItalic
            && original.textUnderline == object.textUnderline)
            return cached;
    }
    const auto cost = 8 + object.points.size() + 5 * object.text.size();
    if (cost > entries_.maxCost())
        return nullptr;
    auto *updated = new Entry{object, {}, std::nullopt};
    if (object.kind == ObjectKind::Text) {
        updated->outline = object.outline();
        updated->bounds = updated->outline->boundingRect();
    } else {
        updated->bounds = object.approximateBounds();
    }
    return entries_.insert(object.id, updated, cost) ? updated : nullptr;
}

QRectF BoardGeometryCache::bounds(const BoardObject &object)
{
    if (object.kind == ObjectKind::Image)
        return object.approximateBounds();
    if (auto *cached = entry(object))
        return cached->bounds;
    return object.approximateBounds();
}

QPainterPath BoardGeometryCache::outline(const BoardObject &object)
{
    if (object.kind == ObjectKind::Image)
        return object.outline();
    if (auto *cached = entry(object)) {
        if (!cached->outline)
            cached->outline = object.outline();
        return *cached->outline;
    }
    return object.outline();
}

const BoardDocument &BoardHistory::document() const { return current_.document; }
bool BoardHistory::canUndo() const { return !undo_.isEmpty(); }
bool BoardHistory::canRedo() const { return !redo_.isEmpty(); }
bool BoardHistory::modified() const { return current_.number != saved_; }
void BoardHistory::markSaved() { saved_ = current_.number; }

// This estimate drives the early warning only. Bulk operations use the exact encoder.
static qint64 estimatedObjectBytes(const BoardObject &o)
{
    qint64 bytes = 180 + o.points.size() * (o.points.isEmpty() || !o.points.front().pressure ? 38 : 54);
    if (o.kind == ObjectKind::Image) {
        const auto encoded = cachedImage(o.image.cacheKey(), true);
        bytes += encoded.base64.isEmpty() ? o.image.sizeInBytes() : encoded.base64.size();
    } else if (o.kind == ObjectKind::Text) {
        bytes += 112 + o.text.toUtf8().size();
    }
    return bytes;
}

static qint64 estimatedDocumentBytes(const BoardDocument &doc)
{
    qint64 bytes = 48;
    for (const auto &page : doc.pages) {
        bytes += 120 + page.name.toUtf8().size();
        for (const auto &object : page.objects)
            bytes += estimatedObjectBytes(object);
    }
    return bytes;
}

void BoardHistory::reset(BoardDocument document, bool saved)
{
    undo_.clear();
    redo_.clear();
    const auto bytes = estimatedDocumentBytes(document);
    current_ = {std::move(document), ++revision_, bytes};
    saved_ = saved ? current_.number : 0;
}

void BoardHistory::commit(BoardDocument document, int appendedPage)
{
    const auto bytes = appendedPage >= 0
        ? current_.bytes + estimatedObjectBytes(document.pages.at(appendedPage).objects.constLast())
        : estimatedDocumentBytes(document);
    undo_.append(std::exchange(current_, {std::move(document), ++revision_, bytes}));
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
        paintObject(painter, object);
}

void paintObject(QPainter &painter, const BoardObject &object, BoardGeometryCache *geometry)
{
    if (object.kind != ObjectKind::Image) {
        painter.fillPath(geometry ? geometry->outline(object) : object.outline(), object.color);
        return;
    }
    const auto rect = object.imageRect();
    painter.save();
    painter.setRenderHint(QPainter::SmoothPixmapTransform);
    painter.translate(rect.center());
    painter.rotate(object.imageRotation);
    painter.translate(-rect.center());
    painter.drawImage(rect, object.image);
    painter.restore();
}

qint64 boardImagePixels(const QList<BoardObject> &objects)
{
    qint64 total = 0;
    for (const auto &object : objects) {
        if (object.kind == ObjectKind::Image)
            total += pixelCount(object.image.size());
    }
    return total;
}

QImage readBoardImage(const QString &fileName, QString &error)
{
    QImageReader reader(fileName);
    const auto format = reader.format();
    if (format != "png" && format != "jpeg" && format != "bmp" && format != "gif") {
        error = uiText("请选择 PNG、JPG、BMP 或 GIF 图片。");
        return {};
    }
    reader.setAutoTransform(true);
    const auto size = reader.size();
    if (size.width() > MaximumBoardImageSide || size.height() > MaximumBoardImageSide)
        reader.setScaledSize(size.scaled(MaximumBoardImageSide, MaximumBoardImageSide, Qt::KeepAspectRatio)
                                 .expandedTo(QSize(1, 1)));
    auto image = reader.read();
    error = image.isNull() ? reader.errorString() : QString{};
    return image;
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
                  QRectF *changedBounds, BoardGeometryCache *geometry)
{
    const EraserSweep sweep{from, to, radius};
    std::optional<QPainterPath> outlineOfSweep;
    const auto bounds = QRectF(from, to).normalized().adjusted(-radius, -radius, radius, radius);
    bool changed = false;
    for (qsizetype index = objects.size(); index > 0;) {
        --index;
        const auto &object = std::as_const(objects).at(index);
        if (object.kind == ObjectKind::Image)
            continue;
        const auto objectBounds = geometry ? geometry->bounds(object) : object.approximateBounds();
        if (!bounds.intersects(objectBounds))
            continue;
        if (wholeObject || object.kind == ObjectKind::Text) {
            if (!outlineOfSweep)
                outlineOfSweep = inkOutline({{from, {}}, {to, {}}}, {2 * radius, 2 * radius, 1});
            const auto outline = geometry ? geometry->outline(object) : object.outline();
            if (outlineOfSweep->intersects(outline)) {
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
                    QList<QRectF> *changedBounds, BoardGeometryCache *geometry)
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
        const auto bounds = geometry ? geometry->bounds(object) : object.approximateBounds();
        if (object.kind == ObjectKind::Image || !bounds.intersects(totalBounds)) {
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

struct SerializedBoard {
    QByteArray contents;
    bool reusedLoadedImages = false;
};

static SerializedBoard serializeMetadata(const BoardDocument &document, QString &error, bool reuseLoaded)
{
    qint64 remainingPixels = MaximumBoardImagePixels;
    for (const auto &page : document.pages) {
        remainingPixels -= boardImagePixels(page.objects);
        if (remainingPixels < 0) {
            error = uiText("工程中的图片已达到容量上限。");
            return {};
        }
    }

    ProjectImageEncoder images(document, reuseLoaded);
    QJsonArray pages;
    int version = FormatVersion;
    for (const auto &page : document.pages) {
        const auto objects = writeObjects(page.objects, version, &images);
        if (!objects) {
            error = uiText("无法保存工程中的图片。");
            return {};
        }
        QJsonObject node{
            {QStringLiteral("id"), page.id.toString(QUuid::WithoutBraces)},
            {QStringLiteral("size"), QJsonArray{page.size.width(), page.size.height()}},
            {QStringLiteral("background"), page.background.name(QColor::HexArgb)},
            {QStringLiteral("objects"), *objects}
        };
        if (!page.name.isEmpty())
            node.insert(QStringLiteral("name"), page.name);
        pages.append(node);
    }
    return {QJsonDocument(QJsonObject{
        {QStringLiteral("format"), QStringLiteral("CanvasFabric")},
        {QStringLiteral("version"), version},
        {QStringLiteral("pages"), pages}
    }).toJson(QJsonDocument::Compact), images.reusedLoaded()};
}

static SerializedBoard compactBoard(const BoardDocument &document, QString &error, bool reuseLoaded)
{
    auto meta = serializeMetadata(document, error, reuseLoaded);
    if (meta.contents.isEmpty())
        return {};
    qsizetype count = 0, total = 0;
    for (const auto &page : document.pages) {
        count += page.objects.size();
        for (const auto &object : page.objects)
            total += object.points.size();
    }
    const auto size = 8 + meta.contents.size() + 4 * count + BytesPerSample * total;
    if (size > MaximumFileBytes) {
        error = uiText("紧凑工程展开后超过 64 MiB，请另存为标准工程或分段保存。");
        return {{}, meta.reusedLoadedImages};
    }
    QByteArray raw(size, Qt::Uninitialized);
    qToLittleEndian(quint32(meta.contents.size()), raw.data());
    qToLittleEndian(quint32(count), raw.data() + 4);
    auto *counts = std::copy_n(meta.contents.constData(), meta.contents.size(), raw.data() + 8);
    auto *planes = counts + count * 4;
    qsizetype offset = 0;
    for (const auto &page : document.pages) {
        for (const auto &object : page.objects) {
            qToLittleEndian(quint32(object.points.size()), counts);
            counts += 4;
            quint64 previous[3]{};
            for (const auto &point : object.points) {
                const quint64 bits[] = {std::bit_cast<quint64>(point.position.x()),
                                        std::bit_cast<quint64>(point.position.y()),
                                        point.pressure ? std::bit_cast<quint64>(*point.pressure) : MissingPressure};
                for (int k = 0; k < 3; ++k) {
                    const auto delta = bits[k] ^ previous[k];
                    previous[k] = bits[k];
                    for (int b = 0; b < 8; ++b)
                        planes[(k * 8 + b) * total + offset] = char(delta >> (8 * b));
                }
                ++offset;
            }
        }
    }
    return {std::move(raw), meta.reusedLoadedImages};
}

static void appendSamples(QByteArray &output, const QList<InkPoint> &points)
{
    // Each finite double needs at most 24 ASCII characters in shortest general format.
    char chunk[16384];
    char *cursor = chunk;
    const auto number = [&](double value) {
        cursor = std::to_chars(cursor, std::end(chunk), value, std::chars_format::general).ptr;
    };
    bool first = true;
    for (const auto &point : points) {
        if (std::end(chunk) - cursor < 96) {
            output.append(chunk, cursor - chunk);
            if (output.size() > MaximumFileBytes)
                return;
            cursor = chunk;
        }
        if (!first)
            *cursor++ = ',';
        first = false;
        *cursor++ = '[';
        number(point.position.x());
        *cursor++ = ',';
        number(point.position.y());
        if (point.pressure) {
            *cursor++ = ',';
            number(*point.pressure);
        }
        *cursor++ = ']';
    }
    output.append(chunk, cursor - chunk);
}

static SerializedBoard serializeBoard(const BoardDocument &document, QString &error, bool reuseLoaded)
{
    auto meta = serializeMetadata(document, error, reuseLoaded);
    if (meta.contents.isEmpty() || meta.contents.size() > MaximumFileBytes)
        return meta;
    const auto &json = meta.contents;
    // Compact JSON escapes literal quotes inside text, so only a real key matches.
    constexpr QByteArrayView emptyPoints("\"points\":[]");
    QByteArray out;
    out.reserve(std::min<qint64>(MaximumFileBytes, estimatedDocumentBytes(document)));
    qsizetype offset = 0;
    for (const auto &page : document.pages) {
        for (const auto &object : page.objects) {
            const auto field = json.indexOf(emptyPoints, offset);
            if (field < 0) {
                error = uiText("板页或对象数据不完整。");
                return {};
            }
            const auto end = field + emptyPoints.size() - 1;
            out.append(json.constData() + offset, end - offset);
            appendSamples(out, object.points);
            if (out.size() > MaximumFileBytes)
                return {std::move(out), meta.reusedLoadedImages};
            offset = end;
        }
    }
    out.append(json.constData() + offset, json.size() - offset);
    return {std::move(out), meta.reusedLoadedImages};
}

static bool validDocument(const BoardDocument &document)
{
    const auto inRange = [](qreal n, qreal lo, qreal hi) { return n >= lo && n <= hi; };
    const auto dimension = [&](qreal n) { return inRange(n, MinimumBoardDimension, MaximumCoordinate); };
    QSet<QUuid> ids;
    const auto unique = [&](const QUuid &id) {
        if (id.isNull() || ids.contains(id))
            return false;
        ids.insert(id);
        return true;
    };
    if (document.pages.isEmpty())
        return false;
    for (const auto &page : document.pages) {
        if (!unique(page.id) || !page.background.isValid() || page.name.size() > MaximumBoardPageName
            || !inRange(page.size.width(), 1, MaximumCoordinate) || !inRange(page.size.height(), 1, MaximumCoordinate))
            return false;
        for (const auto &o : page.objects) {
            if (!unique(o.id) || !o.color.isValid() || o.points.isEmpty()
                || !dimension(o.brush.minimumWidth) || !inRange(o.brush.maximumWidth, o.brush.minimumWidth, MaximumCoordinate)
                || !inRange(o.brush.pressureExponent, 0.01, 20))
                return false;
            for (const auto &pt : o.points) {
                if (!inRange(pt.position.x(), -MaximumCoordinate, MaximumCoordinate)
                    || !inRange(pt.position.y(), -MaximumCoordinate, MaximumCoordinate)
                    || (pt.pressure && !inRange(*pt.pressure, 0, 1)))
                    return false;
            }
            if (o.kind == ObjectKind::Text) {
                if (o.points.size() != 1 || o.text.trimmed().isEmpty() || o.text.size() > MaximumBoardTextLength
                    || !dimension(o.textSize) || (o.textBox != QSizeF()
                        && (!dimension(o.textBox.width()) || !dimension(o.textBox.height()))))
                    return false;
            } else if (o.kind != ObjectKind::Stroke && o.points.size() != 2) {
                return false;
            }
            if (o.kind == ObjectKind::Image && (o.image.isNull() || o.imageRect().isEmpty()
                || o.image.width() > MaximumBoardImageSide || o.image.height() > MaximumBoardImageSide
                || !inRange(o.imageRotation, -360, 360)))
                return false;
        }
    }
    return true;
}

static QByteArray boardFileContents(const BoardDocument &document, QString &error, bool compact = false)
{
    error.clear();
    if (!validDocument(document)) {
        error = uiText("板页或对象的尺寸、坐标或内容无效，请撤销最近的修改后重试。");
        return {};
    }
    const auto encode = compact ? compactBoard : serializeBoard;
    auto serialized = encode(document, error, true);
    if ((serialized.contents.size() > MaximumFileBytes || serialized.contents.isEmpty()) && serialized.reusedLoadedImages) {
        error.clear();
        // Older PNG encoders may have produced larger payloads for the same pixels.
        serialized.contents.clear();
        serialized = encode(document, error, false);
    }
    if (serialized.contents.size() > MaximumFileBytes) {
        error = uiText("工程超过 64 MiB。");
        return {};
    }
    return std::move(serialized.contents);
}

bool boardFitsStorage(const BoardDocument &document, QString &error)
{
    return !boardFileContents(document, error).isEmpty();
}

bool saveBoard(const QString &fileName, const BoardDocument &document, QString &error, ProjectFormat format)
{
    const bool compact = format == ProjectFormat::Compact;
    auto contents = boardFileContents(document, error, compact);
    if (contents.isEmpty())
        return false;
    if (auto compressed = format == ProjectFormat::LegacyJson ? QByteArray{} : compressProject(contents, compact);
        !compressed.isEmpty() && compressed.size() <= MaximumFileBytes) {
        contents = std::move(compressed);
    } else if (compact) {
        error = uiText("紧凑工程压缩失败，请另存为标准工程或分段保存。");
        return false;
    }
    QSaveFile file(fileName);
    if (!file.open(QIODevice::WriteOnly) || file.write(contents) != contents.size() || !file.commit()) {
        error = file.errorString();
        return false;
    }
    return true;
}

QString saveBoardParts(const QString &parentFolder, const BoardDocument &document, QString &error)
{
    QTemporaryDir folder(QDir(parentFolder).filePath(QStringLiteral("CanvasFabric-XXXXXX")));
    if (!folder.isValid()) {
        error = folder.errorString();
        return {};
    }
    int part = 0;
    for (const auto &page : document.pages) {
        QList<BoardPage> pending{page};
        while (!pending.isEmpty()) {
            auto current = pending.takeLast();
            BoardDocument chunk{{current}};
            const auto name = QStringLiteral("part-%1.canvasfabric").arg(part + 1, 4, 10, QLatin1Char('0'));
            if (saveBoard(folder.filePath(name), chunk, error)) {
                ++part;
                continue;
            }
            if (error != uiText("工程超过 64 MiB。") && error != uiText("工程中的图片已达到容量上限。"))
                return {};
            // Split in drawing order. Each part retains the original page coordinates.
            auto tail = current;
            if (current.objects.size() > 1) {
                const auto mid = current.objects.size() / 2;
                tail.objects = current.objects.sliced(mid);
                current.objects = current.objects.first(mid);
            } else if (current.objects.size() == 1 && current.objects.first().kind == ObjectKind::Stroke
                       && current.objects.first().points.size() > 2) {
                const auto mid = current.objects.first().points.size() / 2;
                tail.objects.first().points = current.objects.first().points.sliced(mid);
                current.objects.first().points.resize(mid + 1);
            } else {
                return {};
            }
            pending.append(std::move(tail));
            pending.append(std::move(current));
        }
    }
    folder.setAutoRemove(false);
    return folder.path();
}

bool sameProjectPath(const QString &a, const QString &b)
{
    const auto resolved = [](const QString &path) {
        const QFileInfo info(path);
        const auto canonical = info.canonicalFilePath();
        return canonical.isEmpty() ? QDir::cleanPath(info.absoluteFilePath()) : canonical;
    };
    return !a.isEmpty() && !b.isEmpty() && resolved(a).compare(resolved(b), Qt::CaseInsensitive) == 0;
}

std::optional<BoardDocument> openBoard(const QString &fileName, QString &error, bool *repaired, ProjectFormat *format)
{
    if (repaired)
        *repaired = false;
    QFile file(fileName);
    if (!file.open(QIODevice::ReadOnly)) {
        error = file.errorString();
        return std::nullopt;
    }
    auto contents = file.read(MaximumFileBytes + 1);
    if (contents.size() > MaximumFileBytes) {
        error = uiText("工程超过 64 MiB。");
        return std::nullopt;
    }
    bool compact = false;
    const bool compressed = QByteArrayView(contents).startsWith(CompressedProjectMagic);
    if (compressed) {
        compact = contents.size() > CompressedProjectMagic.size()
            && contents.at(CompressedProjectMagic.size()) == CompactVersion;
        contents = decompressProject(contents, error);
        if (contents.isEmpty())
            return std::nullopt;
    }
    CompactReader reader;
    QJsonParseError parse;
    const auto root = QJsonDocument::fromJson(compact ? reader.metadata(contents) : contents, &parse).object();
    if (parse.error != QJsonParseError::NoError || root.value(QStringLiteral("format")) != QStringLiteral("CanvasFabric")) {
        error = uiText("无法读取 CanvasFabric 工程。");
        return std::nullopt;
    }
    const auto version = root.value(QStringLiteral("version"));
    if (version != FormatVersion && version != ImageFormatVersion) {
        error = uiText("此版本无法打开该工程格式。");
        return std::nullopt;
    }
    error = uiText("板页或对象数据不完整。");
    const auto nodes = root.value(QStringLiteral("pages")).toArray();
    if (nodes.isEmpty())
        return std::nullopt;
    BoardDocument document;
    document.pages.clear();
    QSet<QUuid> seen;
    qint64 remainingPixels = MaximumBoardImagePixels;
    for (const auto &value : nodes) {
        const auto node = value.toObject();
        const QUuid id(node.value(QStringLiteral("id")).toString());
        const auto size = node.value(QStringLiteral("size")).toArray();
        const QColor background(node.value(QStringLiteral("background")).toString());
        if (id.isNull() || seen.contains(id) || size.size() != 2 || !background.isValid()
            || !isNumberIn(size.at(0), 1, MaximumCoordinate) || !isNumberIn(size.at(1), 1, MaximumCoordinate))
            return std::nullopt;
        seen.insert(id);
        auto objects = readObjects(node.value(QStringLiteral("objects")), seen, version.toInt(), remainingPixels, repaired,
                                   compact ? &reader : nullptr);
        if (!objects)
            return std::nullopt;
        const auto name = node.value(QStringLiteral("name")).toString().left(MaximumBoardPageName);
        document.pages.append({id, QSizeF(size.at(0).toDouble(), size.at(1).toDouble()), background, std::move(*objects), name});
    }
    if (!reader.counts.isEmpty() || reader.offset * BytesPerSample != reader.planes.size())
        return std::nullopt;
    if (format)
        *format = compact ? ProjectFormat::Compact
                          : compressed ? ProjectFormat::Standard : ProjectFormat::LegacyJson;
    error.clear();
    return document;
}

QByteArray encodeClipboard(const QList<BoardObject> &objects)
{
    int version = FormatVersion;
    const auto encoded = writeObjects(objects, version);
    if (!encoded)
        return {};
    return QJsonDocument(QJsonObject{
        {QStringLiteral("version"), version},
        {QStringLiteral("objects"), *encoded}
    }).toJson(QJsonDocument::Compact);
}

std::optional<QList<BoardObject>> decodeClipboard(const QByteArray &contents)
{
    if (contents.size() > MaximumFileBytes)
        return std::nullopt;
    const auto root = QJsonDocument::fromJson(contents).object();
    const auto version = root.value(QStringLiteral("version"));
    if (version != FormatVersion && version != ImageFormatVersion)
        return std::nullopt;
    QSet<QUuid> seen;
    qint64 remainingPixels = MaximumBoardImagePixels;
    return readObjects(root.value(QStringLiteral("objects")), seen, version.toInt(), remainingPixels);
}

} // namespace canvasfabric
