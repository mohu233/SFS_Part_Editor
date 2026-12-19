#include "nativepartrenderer.h"

#include <QBuffer>
#include <QCache>
#include <QColorSpace>
#include <QFile>
#include <QHash>
#include <QImageReader>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLineF>
#include <QPainter>
#include <QPainterPath>
#include <QSet>
#include <QUrl>
#include <QtMath>
#include <algorithm>
#include <array>
#include <cmath>

namespace {
constexpr double epsilon = 1e-8;
constexpr int exportPixels = 8000000;
constexpr int exportDimension = 8192;
constexpr int pngPadding = 2;
constexpr auto assetRoot = ":/sfs-editor/";

double number(const QJsonValue &value, double fallback = 0)
{
    if (value.isDouble() && std::isfinite(value.toDouble()))
        return value.toDouble();
    if (value.isString() && !value.toString().isEmpty()) {
        bool ok = false;
        const double converted = value.toString().toDouble(&ok);
        if (ok && std::isfinite(converted))
            return converted;
    }
    return fallback;
}

double mix(double a, double b, double t)
{
    return a + (b - a) * t;
}

int byte(double value)
{
    return static_cast<int>(std::nearbyint(std::clamp(value, 0.0, 255.0)));
}

struct Station {
    double y, width;
    QJsonObject material;
};
using Profile = QList<Station>;

Profile profileFor(const QJsonObject &part)
{
    Profile profile;
    for (const QJsonValue &value : part.value("profile").toArray()) {
        const QJsonObject station = value.toObject();
        profile.append({number(station.value("y")), number(station.value("width")),
                        station.value("material").toObject()});
    }
    std::stable_sort(profile.begin(), profile.end(), [](const Station &a, const Station &b) { return a.y < b.y; });
    return profile;
}

double widthAt(const Profile &stations, double y)
{
    for (qsizetype i = 1; i < stations.size(); ++i) {
        const Station &a = stations[i - 1], &b = stations[i];
        if (y <= b.y)
            return mix(a.width, b.width, std::clamp((y - a.y) / (b.y - a.y), 0.0, 1.0));
    }
    return stations.last().width;
}

QRectF profileBounds(const Profile &stations)
{
    if (stations.size() < 2)
        return {};
    const auto widest = std::max_element(stations.cbegin(), stations.cend(),
        [](const Station &a, const Station &b) { return a.width < b.width; });
    return {-widest->width / 2, stations.front().y, widest->width, stations.back().y - stations.front().y};
}

QPolygonF pointsFor(const QJsonArray &vertices)
{
    QPolygonF points;
    for (const QJsonValue &vertex : vertices) {
        const auto p = vertex.toObject();
        points.append({number(p.value("x")), number(p.value("y"))});
    }
    return points;
}

struct Bend {
    double root = 0, curvature = 0;

    QPointF forward(const QPointF &p) const
    {
        if (!curvature)
            return p;
        const double angle = curvature * (p.y() - root);
        const double sinAngle = std::sin(angle), halfSin = std::sin(angle / 2);
        return {2 * halfSin * halfSin / curvature + p.x() * std::cos(angle),
                root + sinAngle / curvature - p.x() * sinAngle};
    }

    QPointF inverse(const QPointF &p) const
    {
        const double y = p.y() - root;
        const double radialX = 1 - curvature * p.x(), radialY = curvature * y;
        return {(2 * p.x() - curvature * (p.x() * p.x() + y * y)) / (1 + std::hypot(radialX, radialY)),
                root + std::atan2(radialY, radialX) / curvature};
    }
};

Bend bendFor(const QJsonObject &part, const QRectF &straight)
{
    if (part.value("kind") != "pipe" || !straight.isValid())
        return {};
    const double limit = std::min(150.0, qRadiansToDegrees(.9 * straight.height() / (straight.width() / 2)));
    const double angle = std::clamp(number(part.value("bend"), 45), -limit, limit);
    return {straight.y(), qDegreesToRadians(angle) / straight.height()};
}

QPolygonF profileHull(const Profile &stations, const Bend &bend = {})
{
    QPolygonF left, right;
    double previousY = stations.isEmpty() ? 0 : stations.front().y;
    double previousWidth = stations.isEmpty() ? 0 : stations.front().width;
    for (const Station &station : stations) {
        const int steps = std::max(1, qCeil(std::abs(qRadiansToDegrees(bend.curvature * (station.y - previousY)))));
        for (int step = 1; step <= steps; ++step) {
            const double t = double(step) / steps;
            const double y = mix(previousY, station.y, t), half = mix(previousWidth, station.width, t) / 2;
            left.append(bend.forward({-half, y}));
            right.append(bend.forward({half, y}));
        }
        previousY = station.y;
        previousWidth = station.width;
    }
    std::reverse(right.begin(), right.end());
    left.append(right);
    return left;
}

QPainterPath pathFor(const QPolygonF &polygon)
{
    QPainterPath path;
    path.addPolygon(polygon);
    path.closeSubpath();
    return path;
}

struct Fitting {
    double y = 0, radius = 0;
    bool round = false;
};

Fitting fittingFor(const QJsonObject &part, const Profile &stations)
{
    if (stations.isEmpty() || part.value("kind") != "pipe")
        return {};
    const QJsonValue end = part.value("endCap");
    const Station &root = stations.front();
    if (end == "round")
        return {root.y, std::clamp(number(part.value("endDiameter"), 1.5 * root.width), root.width, 200.0) / 2, true};
    if (end == "nose")
        return {root.y, root.width / 2, false};
    return {};
}

QTransform transformFor(const QJsonObject &part)
{
    const double angle = qDegreesToRadians(number(part.value("rotation")));
    const double rawCos = std::cos(angle), rawSin = std::sin(angle);
    const double c = std::abs(rawCos) < epsilon ? 0 : rawCos;
    const double s = std::abs(rawSin) < epsilon ? 0 : rawSin;
    const double reflect = part.value("reflected").toBool() ? -1 : 1;
    return {c * reflect, s * reflect, -s, c, number(part.value("x")), number(part.value("y"))};
}

QRectF worldBounds(const QJsonObject &part)
{
    const Profile stations = profileFor(part);
    const QRectF straight = profileBounds(stations);
    const QPolygonF outline = part.value("kind") == "panel"
        ? pointsFor(part.value("vertices").toArray()) : profileHull(stations, bendFor(part, straight));
    if (outline.isEmpty())
        return {};
    const QTransform transform = transformFor(part);
    QRectF bounds = transform.map(outline).boundingRect();
    const Fitting fitting = fittingFor(part, stations);
    if (fitting.radius) {
        const auto center = transform.map(QPointF(0, fitting.y));
        const double radius = fitting.radius;
        const double s = -transform.m21(), c = transform.m22();
        const double dx = qAbs(c) * radius, dy = qAbs(s) * radius;
        const QRectF arc = fitting.round ? QRectF(center.x() - radius, center.y() - radius, 2 * radius, 2 * radius)
            : QRectF(QPointF(center.x() - (s < 0 ? radius : dx), center.y() - (c > 0 ? radius : dy)),
                     QPointF(center.x() + (s > 0 ? radius : dx), center.y() + (c < 0 ? radius : dy)));
        bounds = bounds.united(arc);
    }
    return bounds;
}

struct Instance {
    QJsonObject part;
    int source;
};

QSet<QString> hiddenPartIds(const QJsonObject &project, QSet<QString> *owners = nullptr)
{
    QSet<QString> hiddenFolders, hiddenComponents, hiddenParts;
    QList<QString> pending;
    QHash<QString, QJsonObject> components;
    QMultiHash<QString, QString> children;
    for (const auto &value : project.value("assemblyFolders").toArray()) {
        const auto folder = value.toObject();
        if (folder.value("hidden").toBool())
            hiddenFolders.insert(folder.value("id").toString());
    }
    for (const auto &value : project.value("components").toArray()) {
        const auto component = value.toObject();
        const QString id = component.value("id").toString();
        const QString parent = component.value("parentId").toString();
        components.insert(id, component);
        children.insert(parent, id);
        if (component.value("hidden").toBool() ||
                (parent.isEmpty() && hiddenFolders.contains(component.value("folderId").toString())))
            pending.append(id);
    }
    while (!pending.isEmpty()) {
        const QString id = pending.takeLast();
        if (hiddenComponents.contains(id))
            continue;
        hiddenComponents.insert(id);
        for (const auto &part : components.value(id).value("memberIds").toArray())
            hiddenParts.insert(part.toString());
        pending.append(children.values(id));
    }
    if (owners)
        *owners = hiddenComponents;
    return hiddenParts;
}

QList<Instance> instancesFor(const QJsonObject &project, bool visibleOnly = false,
                             const QSet<int> *sourceIndices = nullptr)
{
    QList<Instance> parts, result;
    QHash<QString, QJsonObject> owners;
    QSet<QString> mirrored;
    for (const auto &value : project.value("components").toArray()) {
        const auto owner = value.toObject();
        for (const auto &id : owner.value("memberIds").toArray())
            owners.insert(id.toString(), owner);
    }
    for (const auto &value : project.value("groups").toArray()) {
        const auto group = value.toObject();
        if (group.value("mirror").toBool()) {
            for (const auto &id : group.value("memberIds").toArray())
                mirrored.insert(id.toString());
        }
    }
    const QSet<QString> hidden = visibleOnly ? hiddenPartIds(project) : QSet<QString>{};
    int index = 0;
    for (const auto &value : project.value("parts").toArray()) {
        const auto part = value.toObject();
        if ((!sourceIndices || sourceIndices->contains(index)) && !hidden.contains(part.value("id").toString()))
            parts.append({part, index});
        ++index;
    }
    if (project.value("resolvedInstances").toBool())
        return parts;
    if (!project.value("customLayerOrder").toBool()) {
        std::stable_partition(parts.begin(), parts.end(),
            [](const Instance &part) { return part.part.value("kind") != "pipe"; });
    }
    std::stable_partition(parts.begin(), parts.end(),
        [](const Instance &part) { return !part.part.value("front").toBool(); });

    for (const Instance &entry : parts) {
        const QJsonObject &source = entry.part;
        result.append(entry);
        const QString id = source.value("id").toString();
        if (!source.value("mirror").toBool() && !mirrored.contains(id))
            continue;
        const QJsonObject owner = owners.value(id), override = source.value("mirrorAxis").toObject();
        const QJsonObject symmetry = override.isEmpty()
            ? (owner.isEmpty() ? project.value("symmetry").toObject() : owner.value("symmetry").toObject()) : override;
        const double angle = number(owner.value("rotation"))
            + (owner.isEmpty() && override.isEmpty() ? 0 : number(symmetry.value("rotation")));
        const double c = std::cos(qDegreesToRadians(angle)), s = std::sin(qDegreesToRadians(angle));
        const double x = number(source.value("x")), y = number(source.value("y"));
        const double axis = number(symmetry.value("axisX")) + number(owner.value("x")) * c + number(owner.value("y")) * s;
        const double offset = 2 * (x * c + y * s - axis);
        QJsonObject reflected = source;
        reflected.insert("x", std::floor((x - offset * c) * 10000 + .5) / 10000);
        reflected.insert("y", std::floor((y - offset * s) * 10000 + .5) / 10000);
        reflected.insert("rotation", 2 * angle - number(source.value("rotation")));
        reflected.insert("mirrorAngle", angle);
        reflected.insert("mirrorDistance", axis);
        reflected.insert("reflected", true);
        result.append({reflected, entry.source});
    }
    return result;
}

struct Assets {
    QJsonObject defaults;
    std::array<QHash<QString, QJsonObject>, 3> entries;
    QHash<QString, QImage> textures;
    QCache<QByteArray, QImage> bodies{7500000};
    QCache<QString, QImage> decals{16000000};

    Assets()
    {
        QFile catalog(QString::fromLatin1(assetRoot) + "catalog.json");
        if (!catalog.open(QIODevice::ReadOnly))
            return;
        const QJsonObject data = QJsonDocument::fromJson(catalog.readAll()).object();
        defaults = data.value("default").toObject();
        const std::array<QString, 3> collections = {"colors", "shapes", "shadows"};
        for (size_t index = 0; index < entries.size(); ++index) {
            for (const auto &value : data.value(collections[index]).toArray()) {
                const auto entry = value.toObject();
                entries[index].insert(entry.value("id").toString(), entry);
            }
        }
    }

    QImage texture(const QString &url)
    {
        if (url.isEmpty())
            return {};
        const auto existing = textures.constFind(url);
        if (existing != textures.cend())
            return *existing;
        const QString path = QString::fromLatin1(assetRoot) + QUrl::fromPercentEncoding(url.toUtf8());
        auto image = QImage(path).convertToFormat(QImage::Format_RGBA8888);
        if (image.colorSpace().isValid())
            image.convertToColorSpace(QColorSpace::SRgb);
        textures.insert(url, image);
        return image;
    }

    QImage decal(const QString &source)
    {
        if (source.size() > 1100000 || !source.startsWith("data:image/"))
            return {};
        if (const auto *cached = decals.object(source))
            return *cached;
        const qsizetype divider = source.indexOf(',');
        if (divider < 0 || !source.left(divider).endsWith(";base64"))
            return {};
        QBuffer buffer;
        buffer.setData(QByteArray::fromBase64(source.mid(divider + 1).toLatin1()));
        buffer.open(QIODevice::ReadOnly);
        QImageReader reader(&buffer);
        reader.setAutoTransform(true);
        QImage image = reader.read();
        if (!image.isNull()) {
            if (image.colorSpace().isValid())
                image.convertToColorSpace(QColorSpace::SRgb);
            const auto cost = qsizetype(image.width()) * image.height() + source.size() / 2;
            decals.insert(source, new QImage(image), cost);
        }
        return image;
    }
};

Assets &assets()
{
    // QImage caches remain independent for the GUI and potential export workers.
    thread_local Assets local;
    return local;
}

QJsonValue firstValue(std::initializer_list<QJsonValue> candidates)
{
    for (const QJsonValue &value : candidates) {
        if (!value.isNull() && !value.isUndefined())
            return value;
    }
    return {};
}

std::array<double, 4> tintFor(const QJsonValue &value)
{
    const QJsonObject rgba = value.toObject();
    const auto list = value.isArray() ? value.toArray() : QJsonArray{rgba.value("r"), rgba.value("g"), rgba.value("b"), rgba.value("a")};
    if (value.isObject() || value.isArray()) {
        const double divisor = number(list[0]) > 1 || number(list[1]) > 1 || number(list[2]) > 1 ? 255 : 1;
        const double alpha = number(list[3], 1);
        return {std::clamp(number(list[0], divisor) / divisor, 0.0, 1.0),
                std::clamp(number(list[1], divisor) / divisor, 0.0, 1.0),
                std::clamp(number(list[2], divisor) / divisor, 0.0, 1.0),
                std::clamp(alpha > 1 ? alpha / 255 : alpha, 0.0, 1.0)};
    }
    const QString text = value.toString();
    if (text.size() == 9 && text.startsWith('#')) {
        const QColor rgb(text.left(7));
        return {rgb.redF(), rgb.greenF(), rgb.blueF(), text.right(2).toInt(nullptr, 16) / 255.0};
    }
    const QColor color(text);
    return color.isValid() ? std::array<double, 4>{color.redF(), color.greenF(), color.blueF(), color.alphaF()}
        : std::array<double, 4>{1, 1, 1, 1};
}

struct Material {
    std::array<QString, 3> ids;
    std::array<double, 4> tint;
    double intensity;
    bool flip;
    bool operator==(const Material &other) const
    {
        return ids == other.ids && tint == other.tint && intensity == other.intensity && flip == other.flip;
    }
};

struct Span {
    double bottom, top;
    Material material;
};

QList<Span> materialSpans(const QJsonObject &part, const Profile &stations)
{
    const auto defaults = assets().defaults;
    const auto settings = part.value("material").toObject();
    const auto mirroredStyle = part.value("mirrorMaterial").toObject();
    const QJsonObject mirror = part.value("reflected").toBool() && !mirroredStyle.value("follow").toBool()
        ? mirroredStyle : QJsonObject{};
    QList<Span> spans;
    for (qsizetype i = 0; i < stations.size() - 1; ++i) {
        const auto &station = stations[i];
        const auto section = station.material;
        const QString shape = firstValue({mirror.value("shape"), section.value("shape"), settings.value("shape"),
                                         defaults.value("shape")}).toString("Edges Faces");
        const auto linked = assets().entries[1].value(shape).value("shadow");
        const auto originalShadow = firstValue({section.value("shadow"),
            section.contains("shape") ? linked : settings.value("shadow"), linked, defaults.value("shadow")});
        QString shadow = firstValue({mirror.value("shadow"),
            mirror.contains("shape") ? QJsonValue("auto") : originalShadow}).toString("Smooth");
        if (shadow == "auto")
            shadow = linked.toString("Smooth");
        const Material material{{firstValue({mirror.value("color"), section.value("color"),
            settings.value("color"), defaults.value("color")}).toString("Color_White"), shape, shadow},
            tintFor(firstValue({mirror.value("tint"), section.value("tint"), settings.value("tint"),
                                defaults.value("tint"), defaults.value("colorBasic")})),
            number(firstValue({mirror.value("intensity"), section.value("intensity"), settings.value("intensity"),
                              defaults.value("intensity")}), 1.54),
            firstValue({mirror.value("flipX"), section.value("flipX"), settings.value("flipX")}).toBool()};
        if (!spans.isEmpty() && spans.last().material == material)
            spans.last().top = stations[i + 1].y;
        else
            spans.append({station.y, stations[i + 1].y, material});
    }
    return spans;
}

struct Band {
    double low, high, from, to, fixed;
};

QList<Band> bandsFor(const QJsonObject &asset, const QImage &image, const Span &span, const Profile &stations)
{
    if (image.isNull())
        return {{span.bottom, span.top, 0, 1, 0}};
    const double height = span.top - span.bottom, aspect = double(image.height()) / image.width();
    const double fixed = number(asset.value("fixedWidth")) ? std::max(epsilon,
        number(firstValue({asset.value("width"), asset.value("fixedWidthValue")}), 1)) : 0;
    const auto bottom = asset.value("border_Bottom").toObject(), top = asset.value("border_Top").toObject();
    const double v0 = std::clamp(number(bottom.value("uvSize")), 0.0, .5);
    const double v1 = 1 - std::clamp(number(top.value("uvSize")), 0.0, .5);
    const auto border = [&](const QJsonObject &spec, double fraction, double y) {
        if (fraction <= 0)
            return 0.0;
        const double size = number(spec.value("sizeMode")) == 1 ? number(spec.value("size"))
            : fraction * aspect * widthAt(stations, y);
        return std::clamp(size, 0.0, height / 2);
    };
    const double begin = span.bottom + border(bottom, v0, span.bottom);
    const double end = span.top - border(top, 1 - v1, span.top);
    QList<Band> bands;
    const auto add = [&](double lo, double hi, double from, double to, double bandWidth) {
        if (hi - lo > epsilon)
            bands.append({lo, hi, from, to, bandWidth});
    };
    const auto clipped = [&](double lo, double hi, double from, double to, double bandWidth) {
        if (hi <= lo || end <= begin)
            return;
        const double start = std::clamp(lo, begin, end), stop = std::clamp(hi, begin, end);
        add(start, stop, mix(from, to, (start - lo) / (hi - lo)), mix(from, to, (stop - lo) / (hi - lo)), bandWidth);
    };
    const QJsonObject center = asset.value("center").toObject();
    const auto sizeAt = [&](double y) {
        return number(center.value("sizeMode")) == 1 ? number(center.value("size"))
            : (v1 - v0) * aspect * (fixed ? fixed : widthAt(stations, y));
    };
    add(span.bottom, begin, 0, v0, fixed);
    const double mode = number(center.value("mode")), repeat = sizeAt(begin);
    if (mode == 1 && end > begin) {
        const double placement = std::clamp(number(center.value("logoHeightPercent"), .5), 0.0, 1.0);
        double size = sizeAt(mix(begin, end, placement)), logoWidth = fixed;
        if (number(center.value("scaleLogoToFit")) && size > (end - begin) * .85) {
            const double fitted = std::max(size * .75, (end - begin) * .85);
            logoWidth *= fitted / size;
            size = fitted;
        }
        const double start = mix(begin, end - size, placement);
        add(begin, std::min(start, end), v0, v0, logoWidth);
        clipped(start, start + size, v0, v1, logoWidth);
        add(std::max(start + size, begin), end, v1, v1, logoWidth);
    } else if (mode == 2 && repeat > epsilon && (end - begin) / repeat <= 4096) {
        const int count = qCeil((end - begin) / repeat);
        for (int i = 0; i < count; ++i) {
            const double start = begin + i * repeat;
            clipped(start, start + repeat, v0, v1, fixed);
        }
    } else {
        add(begin, end, v0, v1, fixed);
    }
    add(end, span.top, v1, 1, fixed);
    return bands.isEmpty() ? QList<Band>{{span.bottom, span.top, 0, 1, fixed}} : bands;
}
struct LayerBand {
    QImage image;
    double from, to, fixed;
    int wrapX, wrapY;
    bool point, flip;
};

struct Quad {
    double lower, upper, lowerWidth, upperWidth, slope;
    std::array<LayerBand, 3> layers;
    Material material;
};

QList<Quad> compileQuads(const QJsonObject &part, const Profile &stations)
{
    const double first = stations.front().width, last = stations.back().width;
    const double nominal = number(part.value("nominalWidth"), (first + last) * .25 + std::max(first, last) * .5);
    const double depth = number(part.value("depthMultiplier"), 1);
    QList<Quad> quads;
    for (const Span &span : materialSpans(part, stations)) {
        std::array<LayerBand, 3> layers;
        std::array<QList<Band>, 3> bands;
        QList<double> split = {span.bottom, span.top};
        for (const Station &station : stations) {
            if (station.y > span.bottom && station.y < span.top)
                split.append(station.y);
        }
        for (size_t index = 0; index < layers.size(); ++index) {
            const auto asset = assets().entries[index].value(span.material.ids[index]);
            QJsonObject closest;
            for (const auto &value : asset.value("images").toArray()) {
                const auto variant = value.toObject();
                if (closest.isEmpty() || qAbs(number(variant.value("ideal")) - nominal) <=
                                         qAbs(number(closest.value("ideal")) - nominal))
                    closest = variant;
            }
            const QImage image = assets().texture(closest.value("url").toString());
            const bool lightMapped = number(asset.value("flipToLight_X")) != 0;
            const bool metalHighlight = index == 0 && lightMapped && number(asset.value("metalTexture")) != 0;
            const bool flip = (lightMapped && depth < 0) != (span.material.flip && (index == 2 || metalHighlight));
            layers[index] = {image, 0, 1, 0, closest.value("wrapU").toInt(1), closest.value("wrapV").toInt(1),
                             closest.value("filterMode").toInt() == 0, flip};
            bands[index] = bandsFor(asset, image, span, stations);
            for (const Band &band : bands[index]) {
                split.append(band.low);
                split.append(band.high);
            }
        }
        std::sort(split.begin(), split.end());
        split.erase(std::unique(split.begin(), split.end(),
                               [](double a, double b) { return b - a <= epsilon; }), split.end());
        std::array<qsizetype, 3> positions{};
        for (qsizetype index = 1; index < split.size(); ++index) {
            const double lo = split[index - 1], hi = split[index], mid = (lo + hi) / 2;
            const double lowWidth = widthAt(stations, lo), highWidth = widthAt(stations, hi);
            Quad quad{lo, hi, lowWidth, highWidth,
                      -std::clamp((highWidth - lowWidth) / (hi - lo), -.8, .8) * .2 * depth, layers, span.material};
            for (size_t layerIndex = 0; layerIndex < layers.size(); ++layerIndex) {
                auto &position = positions[layerIndex];
                const auto &choices = bands[layerIndex];
                while (position < choices.size() - 1 && choices[position].high <= mid)
                    ++position;
                const Band &band = choices[position];
                auto &layer = quad.layers[layerIndex];
                layer.from = mix(band.from, band.to, std::clamp((lo - band.low) / (band.high - band.low), 0.0, 1.0));
                layer.to = mix(band.from, band.to, std::clamp((hi - band.low) / (band.high - band.low), 0.0, 1.0));
                layer.fixed = band.fixed;
            }
            quads.append(std::move(quad));
        }
    }
    return quads;
}

int texel(int value, int size, int wrap)
{
    if (wrap == 0)
        return (value % size + size) % size;
    if (wrap == 2) {
        const int period = size * 2;
        const int mirrored = (value % period + period) % period;
        return mirrored < size ? mirrored : period - 1 - mirrored;
    }
    if (wrap == 3 && value < 0)
        return std::min(-1 - value, size - 1);
    return std::clamp(value, 0, size - 1);
}

struct Row {
    const LayerBand *layer;
    const uchar *top = nullptr, *bottom = nullptr;
    double blend = 0;

    Row(const LayerBand &band, double t, double projective) : layer(&band)
    {
        if (band.image.isNull())
            return;
        const double v = mix(band.from, band.to, band.fixed ? t : projective);
        const double imageY = (1 - v) * band.image.height() - (band.point ? 0 : .5);
        const int y = qFloor(imageY);
        top = band.image.constScanLine(texel(y, band.image.height(), band.wrapY));
        bottom = band.image.constScanLine(texel(y + 1, band.image.height(), band.wrapY));
        blend = imageY - y;
    }

    void sample(double u, double worldX, double *output, int channels) const
    {
        if (!top) {
            std::fill_n(output, channels, 255);
            return;
        }
        const int width = layer->image.width();
        const double normalized = layer->fixed ? worldX / layer->fixed + .5 : u;
        const double x = (layer->flip ? 1 - normalized : normalized) * width - (layer->point ? 0 : .5);
        const int ix = qFloor(x), left = 4 * texel(ix, width, layer->wrapX);
        if (layer->point) {
            std::copy_n(top + left, channels, output);
            return;
        }
        const int right = 4 * texel(ix + 1, width, layer->wrapX);
        for (int channel = 0; channel < channels; ++channel)
            output[channel] = mix(mix(top[left + channel], top[right + channel], x - ix),
                                  mix(bottom[left + channel], bottom[right + channel], x - ix), blend);
    }
};

QSize rasterSize(const QRectF &bounds, double density, bool full)
{
    const double maxDimension = full ? exportDimension : 4096;
    const double maxPixels = full ? exportPixels : 2000000;
    const double scale = std::min({density, maxDimension / bounds.width(), maxDimension / bounds.height(),
                                   std::sqrt(maxPixels / (bounds.width() * bounds.height()))});
    return {std::max(1, qCeil(bounds.width() * scale)), std::max(1, qCeil(bounds.height() * scale))};
}

QImage rasterBody(const QJsonObject &part, const Profile &stations, const QRectF &bounds, const QSize &size)
{
    QJsonArray profileKey;
    for (const Station &station : stations)
        profileKey.append(QJsonArray{station.y, station.width, station.material});
    const QJsonArray description = {profileKey, part.value("material"), part.value("mirrorMaterial"),
                                    part.value("reflected"), part.value("nominalWidth"), part.value("depthMultiplier"),
                                    size.width(), size.height()};
    const QByteArray key = QJsonDocument(description).toJson(QJsonDocument::Compact);
    if (auto *cached = assets().bodies.object(key))
        return *cached;

    QImage image(size, QImage::Format_RGBA8888);
    if (image.isNull())
        return {};
    image.fill(Qt::transparent);
    const auto quads = compileQuads(part, stations);
    if (quads.isEmpty())
        return image;
    const double scaleX = size.width() / bounds.width(), scaleY = size.height() / bounds.height();
    qsizetype quadIndex = quads.size() - 1;
    for (int y = 0; y < size.height(); ++y) {
        const double worldY = bounds.bottom() - (y + .5) / scaleY;
        while (quadIndex > 0 && worldY < quads[quadIndex].lower)
            --quadIndex;
        const Quad &quad = quads[quadIndex];
        const double t = std::clamp((worldY - quad.lower) / (quad.upper - quad.lower), 0.0, 1.0);
        const double width = mix(quad.lowerWidth, quad.upperWidth, t);
        if (width <= epsilon)
            continue;
        const double projective = quad.lowerWidth > epsilon && quad.upperWidth > epsilon ? t * quad.upperWidth / width : t;
        const std::array<Row, 3> rows = {Row(quad.layers[0], t, projective), Row(quad.layers[1], t, projective),
                                         Row(quad.layers[2], t, projective)};
        const double left = (-width / 2 - bounds.left()) * scaleX;
        const double right = (width / 2 - bounds.left()) * scaleX;
        const int start = std::max(0, qFloor(left)), end = std::min(size.width(), qCeil(right));
        uchar *line = image.scanLine(y);
        for (int x = start; x < end; ++x) {
            const double u = std::clamp((x + .5 - left) / (right - left), 0.0, 1.0);
            const double worldX = (u - .5) * width;
            double color[4], shape, shadow;
            rows[0].sample(u, worldX, color, 4);
            rows[1].sample(u, worldX, &shape, 1);
            rows[2].sample(u, worldX, &shadow, 1);
            const double shade = rows[1].top ? shape / 255 : 1 / 1.9;
            const double albedo = shade * 1.9 * (1 - (1 - shadow / 255) * quad.material.intensity) *
                                  (1 + quad.slope * std::abs(2 * u - 1));
            uchar *pixel = line + x * 4;
            for (int channel = 0; channel < 3; ++channel)
                pixel[channel] = byte(color[channel] * quad.material.tint[channel] * albedo);
            const double coverage = std::max(0.0, std::min(x + 1.0, right) - std::max(double(x), left));
            pixel[3] = byte(color[3] * quad.material.tint[3] * coverage);
        }
    }
    QImage result = image.convertToFormat(QImage::Format_ARGB32_Premultiplied);
    assets().bodies.insert(key, new QImage(result), size.width() * size.height());
    return result;
}

void fillStroke(QPainter &painter, QPolygonF points, double width, double height, const QPen &pen)
{
    if (points.isEmpty())
        return;
    const QRectF natural = points.boundingRect();
    const auto resize = [](double desired, double natural) {
        return (natural <= epsilon || desired == std::max(.005, natural) || desired <= 0) ? 1 : desired / natural;
    };
    const double scaleX = resize(width, natural.width()), scaleY = resize(height, natural.height());
    if (natural.width() <= epsilon && natural.height() <= epsilon) {
        painter.setPen(Qt::NoPen);
        painter.setBrush(pen.color());
        painter.drawEllipse(points.front(), pen.widthF() / 2, pen.widthF() / 2);
    } else {
        painter.setPen(pen);
        painter.setBrush(Qt::NoBrush);
        painter.scale(scaleX, scaleY);
        for (auto &point : points)
            point = {point.x() * scaleX, point.y() * scaleY};
        // Only the path's point coordinates are scaled, not the pen.
        painter.scale(1 / scaleX, 1 / scaleY);
        painter.drawPolyline(points);
    }
}

void paintDecals(QPainter &painter, const QJsonArray &decals)
{
    for (const auto &value : decals) {
        const auto decal = value.toObject();
        const QString type = decal.value("type").toString();
        const double w = number(decal.value("width")), h = number(decal.value("height"));
        const double lineWidth = number(decal.value("lineWidth"), .035);
        const QColor color(decal.value("color").toString("#47647c"));
        const QPen pen(color, lineWidth, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
        painter.save();
        painter.translate(number(decal.value("x")), number(decal.value("y")));
        painter.setOpacity(painter.opacity() * std::clamp(number(decal.value("opacity"), 1), 0.0, 1.0));
        if (type != "line")
            painter.rotate(number(decal.value("rotation")));
        painter.setPen(Qt::NoPen);
        painter.setBrush(color);
        const QRectF rect(-std::abs(w) / 2, -std::abs(h) / 2, std::abs(w), std::abs(h));
        if (type == "line" && lineWidth > 0) {
            painter.setPen(pen);
            painter.drawLine(QPointF(-w / 2, -h / 2), QPointF(w / 2, h / 2));
        } else if (type == "ellipse") {
            painter.drawEllipse(rect);
        } else if (type == "rect" || type == "rectangle") {
            painter.drawRect(rect);
        } else if (type == "stroke" && lineWidth > 0) {
            fillStroke(painter, pointsFor(decal.value("points").toArray()), w, h, pen);
        } else if (type == "image" && rect.isValid()) {
            const QImage image = assets().decal(decal.value("src").toString());
            if (!image.isNull()) {
                painter.scale(1, -1);
                painter.drawImage(rect, image);
            }
        }
        painter.restore();
    }
}

void compositeDecals(QImage &image, const QRectF &bounds, const QPainterPath &clip, const QJsonArray &decals)
{
    if (decals.isEmpty())
        return;
    QPainter painter(&image);
    painter.setRenderHints(QPainter::Antialiasing | QPainter::SmoothPixmapTransform);
    const double sx = image.width() / bounds.width(), sy = image.height() / bounds.height();
    painter.setTransform(QTransform(sx, 0, 0, -sy, -bounds.left() * sx, bounds.bottom() * sy));
    if (!clip.isEmpty())
        painter.setClipPath(clip);
    paintDecals(painter, decals);
}

void drawRaster(QPainter &painter, const QRectF &bounds, const QImage &image)
{
    if (image.isNull())
        return;
    painter.save();
    painter.scale(1, -1);
    painter.drawImage(QRectF(bounds.left(), -bounds.bottom(), bounds.width(), bounds.height()), image);
    painter.restore();
}

QRgb premultipliedSample(const QImage &source, double x, double y)
{
    const int ix = qFloor(x), iy = qFloor(y);
    if (ix < -1 || iy < -1 || ix >= source.width() || iy >= source.height())
        return 0;
    const auto pixelAt = [&](int column, int row) {
        return column < 0 || row < 0 || column >= source.width() || row >= source.height() ? QRgb(0)
            : reinterpret_cast<const QRgb *>(source.constScanLine(row))[column];
    };
    const QRgb a = pixelAt(ix, iy), b = pixelAt(ix + 1, iy), c = pixelAt(ix, iy + 1), d = pixelAt(ix + 1, iy + 1);
    const auto channel = [&](int (*component)(QRgb)) {
        return byte(mix(mix(component(a), component(b), x - ix), mix(component(c), component(d), x - ix), y - iy));
    };
    return qRgba(channel(qRed), channel(qGreen), channel(qBlue), channel(qAlpha));
}

QImage warpBody(const QImage &source, const QRectF &straight, const QRectF &curved, QSize size, const Bend &bend)
{
    QImage image(size, QImage::Format_ARGB32_Premultiplied);
    if (image.isNull() || source.isNull())
        return {};
    const double sx = curved.width() / size.width(), sy = curved.height() / size.height();
    const double ax = source.width() / straight.width(), ay = source.height() / straight.height();
    for (int row = 0; row < size.height(); ++row) {
        auto *line = reinterpret_cast<QRgb *>(image.scanLine(row));
        const double y = curved.bottom() - (row + .5) * sy;
        for (int column = 0; column < size.width(); ++column) {
            const QPointF p = bend.inverse({curved.left() + (column + .5) * sx, y});
            line[column] = premultipliedSample(source, (p.x() - straight.left()) * ax - .5,
                                              (straight.bottom() - p.y()) * ay - .5);
        }
    }
    return image;
}
QPainterPath panelClip(const QJsonObject &part)
{
    auto path = pathFor(pointsFor(part.value("vertices").toArray()));
    const auto masks = part.value("panelMasks").toArray();
    if (!masks.isEmpty()) {
        QPainterPath allowed;
        allowed.setFillRule(Qt::WindingFill);
        for (const auto &value : masks) {
            const auto mask = value.toObject();
            allowed.addRect({number(mask.value("x")), number(mask.value("y")),
                             number(mask.value("width")), number(mask.value("height"))});
        }
        path = path.intersected(allowed);
    }
    return path;
}

bool segmentCrossesBox(const QPointF &a, const QPointF &b, const QRectF &box)
{
    const std::array<std::array<double, 4>, 2> axes{{
        {a.x(), b.x(), box.left(), box.right()},
        {a.y(), b.y(), box.top(), box.bottom()},
    }};
    double from = 0;
    double to = 1;
    for (const auto &[start, end, min, max] : axes) {
        const double delta = end - start;
        if (!delta) {
            if (start < min || start > max)
                return false;
            continue;
        }
        const double u = (min - start) / delta;
        const double v = (max - start) / delta;
        from = std::max(from, std::min(u, v));
        to = std::min(to, std::max(u, v));
        if (from > to)
            return false;
    }
    return true;
}

bool outlineCrossesBox(const QPolygonF &outline, const QRectF &box)
{
    if (outline.isEmpty())
        return false;
    if (outline.containsPoint(box.center(), Qt::OddEvenFill))
        return true;
    QPointF previous = outline.last();
    for (const QPointF &point : outline) {
        if (segmentCrossesBox(previous, point, box))
            return true;
        previous = point;
    }
    return false;
}

bool fittingCrossesBox(const Fitting &fitting, const QTransform &transform, const QRectF &box)
{
    if (!fitting.radius)
        return false;
    const QPointF root(0, fitting.y);
    const QPointF center = transform.map(root);
    if (box.contains(center))
        return true;
    if (fitting.round) {
        const QPointF nearest(std::clamp(center.x(), box.left(), box.right()),
                              std::clamp(center.y(), box.top(), box.bottom()));
        return QLineF(center, nearest).length() <= fitting.radius;
    }

    // A nose occupies only the side of its root circle towards local -Y.
    const QPolygonF corners{box.topLeft(), box.topRight(), box.bottomRight(), box.bottomLeft()};
    const QPolygonF local = transform.inverted().map(corners);
    QPointF previous = local.last();
    for (const QPointF &point : local) {
        QPointF a = previous;
        QPointF b = point;
        previous = point;
        if (a.y() > fitting.y && b.y() > fitting.y)
            continue;
        if (a.y() > fitting.y || b.y() > fitting.y) {
            const double t = (fitting.y - a.y()) / (b.y() - a.y());
            const QPointF cut(mix(a.x(), b.x(), t), fitting.y);
            if (a.y() > fitting.y)
                a = cut;
            else
                b = cut;
        }
        const QPointF segment = b - a;
        const double lengthSquared = QPointF::dotProduct(segment, segment);
        const double t = lengthSquared
            ? std::clamp(QPointF::dotProduct(root - a, segment) / lengthSquared, 0.0, 1.0) : 0;
        if (QLineF(root, a + t * segment).length() <= fitting.radius)
            return true;
    }
    return false;
}

bool matchesBox(const QJsonObject &part, const QRectF &box, bool crossing)
{
    const bool panel = part.value("kind") == "panel";
    const QTransform transform = transformFor(part);
    if (panel && !part.value("panelMasks").toArray().isEmpty()) {
        const QPainterPath visible = transform.map(panelClip(part));
        const QRectF visibleBounds = visible.boundingRect();
        if (!visibleBounds.isValid())
            return false;
        if (!crossing)
            return box.contains(visibleBounds);

        // Touching only the edge of a mask does not select a masked panel.
        QPainterPath marquee;
        marquee.addRect(box);
        return visible.intersected(marquee).boundingRect().isValid();
    }
    if (!crossing)
        return box.contains(worldBounds(part));
    if (panel)
        return outlineCrossesBox(transform.map(pointsFor(part.value("vertices").toArray())), box);

    const auto stations = profileFor(part);
    const auto bend = bendFor(part, profileBounds(stations));
    return outlineCrossesBox(transform.map(profileHull(stations, bend)), box)
        || fittingCrossesBox(fittingFor(part, stations), transform, box);
}

void featherPanel(QImage &image, const QRectF &bounds, const QJsonArray &vertices)
{
    struct Edge {
        QPointF a, b;
        double feather;
    };
    QList<Edge> edges;
    const QPolygonF points = pointsFor(vertices);
    const double area = bounds.width() * bounds.height();
    double coverageArea = 0;
    for (qsizetype i = 0; i < points.size(); ++i) {
        const double feather = number(vertices[i].toObject().value("feather"));
        const QPointF a = points[i], b = points[(i + 1) % points.size()], edge = b - a;
        if (feather <= 0 || QPointF::dotProduct(edge, edge) < epsilon)
            continue;
        edges.append({a, b, feather});
        coverageArea += std::min(1.0,
            (2 * feather * (std::abs(edge.x()) + std::abs(edge.y())) + 4 * feather * feather) / area);
    }
    const double cost = double(image.width()) * image.height() * std::max(1.0, coverageArea)
        + 2.0 * image.height() * double(edges.size());
    const double quality = std::min(1.0, std::sqrt(18000000 / cost));
    QImage mask(std::max(1, qFloor(image.width() * quality)),
                std::max(1, qFloor(image.height() * quality)), QImage::Format_Grayscale8);
    if (mask.isNull())
        return;
    mask.fill(255);
    const double sx = bounds.width() / mask.width(), sy = bounds.height() / mask.height();
    for (const auto &[a, b, feather] : edges) {
        const QPointF edge = b - a;
        const double lengthSquared = QPointF::dotProduct(edge, edge);
        const int from = std::max(0, qFloor((bounds.bottom() - std::max(a.y(), b.y()) - feather) / sy));
        const int to = std::min(mask.height(), qCeil((bounds.bottom() - std::min(a.y(), b.y()) + feather) / sy));
        for (int row = from; row < to; ++row) {
            const double y = bounds.bottom() - (row + .5) * sy - a.y();
            const double xa = a.x() + (edge.y() ? edge.x() * std::clamp((y - feather) / edge.y(), 0.0, 1.0)
                                                : std::min(0.0, edge.x()));
            const double xb = a.x() + (edge.y() ? edge.x() * std::clamp((y + feather) / edge.y(), 0.0, 1.0)
                                                : std::max(0.0, edge.x()));
            const int start = std::max(0, qFloor((std::min(xa, xb) - feather - bounds.left()) / sx));
            const int end = std::min(mask.width(), qCeil((std::max(xa, xb) + feather - bounds.left()) / sx));
            uchar *coverage = mask.scanLine(row);
            for (int col = start; col < end; ++col) {
                const QPointF offset(bounds.left() + (col + .5) * sx - a.x(), y);
                const double projection = std::clamp(QPointF::dotProduct(offset, edge) / lengthSquared, 0.0, 1.0);
                const QPointF delta = offset - projection * edge;
                const double distance = std::hypot(delta.x(), delta.y());
                coverage[col] = std::min(int(coverage[col]), byte(255 * distance / feather));
            }
        }
    }
    if (mask.size() != image.size()) {
        mask = mask.scaled(image.size(), Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
        if (mask.isNull())
            return;
    }
    for (int row = 0; row < image.height(); ++row) {
        auto *pixels = reinterpret_cast<QRgb *>(image.scanLine(row));
        const uchar *coverage = mask.constScanLine(row);
        for (int col = 0; col < image.width(); ++col) {
            const double opacity = coverage[col] / 255.0;
            const QRgb p = pixels[col];
            pixels[col] = qRgba(byte(qRed(p) * opacity), byte(qGreen(p) * opacity),
                               byte(qBlue(p) * opacity), byte(qAlpha(p) * opacity));
        }
    }
}

void drawFitting(QPainter &painter, const Fitting &fitting, const QImage &body,
                 const QRectF &straight, const Profile &stations, bool flip, double density)
{
    painter.save();
    painter.translate(0, fitting.y);
    const double r = fitting.radius;
    const double horizontal = flip ? -r : r;
    if (fitting.round) {
        QLinearGradient rim(-horizontal * .72, r * .72, horizontal * .72, -r * .72);
        rim.setStops({{0, QColor("#e3e7ec")}, {.4, QColor("#b0b9c3")}, {.7, QColor("#788491")}, {1, QColor("#444e59")}});
        painter.setPen(Qt::NoPen);
        painter.setBrush(rim);
        painter.drawEllipse(QPointF(), r, r);
        QLinearGradient recess(-horizontal * .56, r * .56, horizontal * .56, -r * .56);
        recess.setStops({{0, QColor("#3f4954")}, {.25, QColor("#687583")}, {.72, QColor("#8994a0")}, {1, QColor("#b3bcc6")}});
        painter.setBrush(recess);
        painter.drawEllipse(QPointF(), r * .86, r * .86);
        QPainterPath inset;
        inset.addEllipse(QPointF(), r * .86, r * .86);
        painter.setClipPath(inset, Qt::IntersectClip);
    }
    if (!body.isNull()) {
        const double radius = stations.front().width / 2, overlap = std::min(radius * .25, 1.25 / density);
        QPainterPath tip;
        tip.moveTo(radius, overlap);
        tip.lineTo(radius, 0);
        tip.arcTo(QRectF(-radius, -radius, 2 * radius, 2 * radius), 0, 180);
        tip.lineTo(-radius, overlap);
        tip.closeSubpath();
        painter.setClipPath(tip, Qt::IntersectClip);
        const double sampleY = straight.top() + straight.height() / (2 * body.height());
        const double band = body.width() * widthAt(stations, sampleY) / straight.width();
        painter.drawImage(QRectF(-radius, -radius, 2 * radius, radius + overlap), body,
                          QRectF((body.width() - band) / 2, body.height() - 1, band, 1));
        QLinearGradient shade(0, 0, 0, -radius);
        shade.setStops({{0, QColor(0, 0, 0, 0)}, {.5, QColor(0, 0, 0, 15)}, {1, QColor(0, 0, 0, 71)}});
        painter.fillRect(QRectF(-radius, -radius, 2 * radius, radius), shade);
    }
    painter.restore();
}

enum class Layers { All, Body, Decals };

void drawPart(QPainter &painter, const QJsonObject &part, double density, bool full, Layers layers)
{
    const auto decals = layers != Layers::Body ? part.value("decals").toArray() : QJsonArray{};
    const bool drawBody = layers != Layers::Decals;
    if (!drawBody && decals.isEmpty())
        return;
    const bool panel = part.value("kind") == "panel";
    const QJsonArray vertices = part.value("vertices").toArray();
    const QRectF panelBounds = panel ? pointsFor(vertices).boundingRect() : QRectF{};
    const Profile stations = panel
        ? Profile{{panelBounds.top(), panelBounds.width(), {}}, {panelBounds.bottom(), panelBounds.width(), {}}}
        : profileFor(part);
    const QRectF straight = profileBounds(stations);
    if (!straight.isValid())
        return;

    painter.save();
    painter.setWorldTransform(transformFor(part), true);
    const Bend bend = bendFor(part, straight);
    const QSize size = rasterSize(straight, density, full);
    QImage body = drawBody ? rasterBody(part, stations, straight, size) : QImage{};
    if (panel) {
        painter.setClipPath(panelClip(part), Qt::IntersectClip);
        const bool feathers = std::any_of(vertices.cbegin(), vertices.cend(),
            [](const QJsonValue &vertex) { return number(vertex.toObject().value("feather")) > 0; });
        if (!decals.isEmpty() || feathers) {
            if (!drawBody) {
                body = QImage(size, QImage::Format_ARGB32_Premultiplied);
                if (!body.isNull())
                    body.fill(Qt::transparent);
            }
            if (!body.isNull()) {
                compositeDecals(body, panelBounds, {}, decals);
                if (feathers)
                    featherPanel(body, panelBounds, vertices);
            }
        }
        drawRaster(painter, panelBounds, body);
    } else {
        if (drawBody) {
            const Fitting fitting = fittingFor(part, stations);
            if (fitting.radius) {
                const auto mirror = part.value("mirrorMaterial").toObject();
                const bool hasMirror = part.value("reflected").toBool() && !mirror.value("follow").toBool();
                const bool flip = firstValue({hasMirror ? mirror.value("flipX") : QJsonValue(),
                    stations.front().material.value("flipX"), part.value("material").toObject().value("flipX")}).toBool();
                drawFitting(painter, fitting, body, straight, stations, flip, density);
            }
        }
        if (bend.curvature) {
            if (!drawBody) {
                body = QImage(size, QImage::Format_ARGB32_Premultiplied);
                if (!body.isNull())
                    body.fill(Qt::transparent);
            }
            if (!body.isNull()) {
                compositeDecals(body, straight, pathFor(profileHull(stations)), decals);
                const QRectF curved = profileHull(stations, bend).boundingRect();
                drawRaster(painter, curved, warpBody(body, straight, curved, rasterSize(curved, density, full), bend));
            }
        } else {
            drawRaster(painter, straight, body);
            if (!decals.isEmpty()) {
                painter.setClipPath(pathFor(profileHull(stations)), Qt::IntersectClip);
                paintDecals(painter, decals);
            }
        }
    }
    painter.restore();
}

QRectF boundsFor(const QList<Instance> &parts)
{
    QRectF bounds;
    for (const auto &part : parts) {
        const QRectF next = worldBounds(part.part);
        if (next.isValid())
            bounds = bounds.united(next);
    }
    return bounds;
}

bool hasOverlappingDecals(const QList<Instance> &parts, qsizetype start, qsizetype end)
{
    QList<QRectF> bounds;
    qsizetype firstBound = start;
    for (qsizetype i = start; i < end; ++i) {
        const auto &first = parts[i];
        if (first.part.value("decals").toArray().isEmpty() || i + 1 == end)
            continue;
        if (bounds.isEmpty()) {
            firstBound = i;
            for (qsizetype part = i; part < end; ++part)
                bounds.append(worldBounds(parts[part].part));
        }
        for (qsizetype j = i + 1; j < end; ++j) {
            if (first.source != parts[j].source && bounds[i - firstBound].intersects(bounds[j - firstBound]))
                return true;
        }
    }
    return false;
}

void paintParts(QPainter &painter, const QJsonObject &project, const QList<Instance> &parts,
                double density, bool full)
{
    painter.save();
    painter.setRenderHints(QPainter::Antialiasing | QPainter::SmoothPixmapTransform);
    QSet<QString> fairings;
    for (const Instance &part : parts) {
        if (part.part.value("kind") == "fairing")
            fairings.insert(part.part.value("id").toString());
    }
    for (const auto &value : project.value("components").toArray()) {
        const auto component = value.toObject();
        if (!component.value("gameModules").toObject().value("fairing").isObject())
            continue;
        const auto ids = component.value("memberIds").toArray();
        if (std::none_of(ids.cbegin(), ids.cend(), [&](const QJsonValue &id) { return fairings.contains(id.toString()); })) {
            for (const auto &id : ids)
                fairings.insert(id.toString());
        }
    }
    const auto fairing = [&](const Instance &part) { return fairings.contains(part.part.value("id").toString()); };
    const bool decalsOnTop = project.value("decalsOnTop").toBool(true);
    qsizetype start = 0;
    while (start < parts.size()) {
        const bool cover = fairing(parts[start]);
        qsizetype end = start + 1;
        while (end < parts.size() && fairing(parts[end]) == cover)
            ++end;
        const bool separate = decalsOnTop && !cover && hasOverlappingDecals(parts, start, end);
        for (qsizetype i = start; i < end; ++i)
            drawPart(painter, parts[i].part, density, full, separate ? Layers::Body : Layers::All);
        if (separate) {
            for (qsizetype i = start; i < end; ++i)
                drawPart(painter, parts[i].part, density, full, Layers::Decals);
        }
        start = end;
    }
    painter.restore();
}
double pngDimension(double extent, double density)
{
    return std::ceil(extent * density) + 2 * pngPadding;
}

double fittedPngDensity(const QRectF &bounds, double requested, QString *error)
{
    const auto fail = [error](const QString &message) {
        if (error)
            *error = message;
        return 0;
    };
    if (error)
        error->clear();
    if (!std::isfinite(requested) || requested <= 0)
        return fail(QStringLiteral("请选择有效的导出分辨率"));
    if (!bounds.isValid())
        return fail(QStringLiteral("没有可导出的贴图"));

    const auto fits = [&bounds](double density) {
        const double w = pngDimension(bounds.width(), density), h = pngDimension(bounds.height(), density);
        return w <= exportDimension && h <= exportDimension && w * h <= exportPixels;
    };
    if (fits(requested))
        return requested;

    double lower = 0;
    double upper = std::min(std::ceil(requested), double(exportDimension)
                            / std::min(bounds.width(), bounds.height()) + 1);
    while (upper - lower > 1) {
        const double middle = std::floor((upper + lower) / 2);
        if (fits(middle))
            lower = middle;
        else
            upper = middle;
    }
    return lower > 0 ? lower : fail(QStringLiteral("贴图超出可导出范围，请按装配分别导出"));
}

}

namespace NativePartRenderer {

QSet<QString> hiddenComponentIds(const QJsonObject &project)
{
    QSet<QString> owners;
    hiddenPartIds(project, &owners);
    return owners;
}

QJsonArray instances(const QJsonObject &project)
{
    QJsonArray result;
    for (const auto &entry : instancesFor(project))
        result.append(entry.part);
    return result;
}

QPointF worldPoint(const QJsonObject &instance, const QPointF &local)
{
    return transformFor(instance).map(bendFor(instance, profileBounds(profileFor(instance))).forward(local));
}

QPolygonF worldContour(const QJsonObject &instance)
{
    const auto profile = profileFor(instance);
    QPolygonF hull = instance.value("kind") == "panel"
        ? pointsFor(instance.value("vertices").toArray()) : profileHull(profile, bendFor(instance, profileBounds(profile)));
    const auto cap = fittingFor(instance, profile);
    if (cap.radius > 0) {
        const int steps = cap.round ? 24 : 360;
        for (int i = 0; i < (cap.round ? steps : steps / 2 + 1); ++i) {
            const double a = qDegreesToRadians(360.0 * i / steps);
            hull.append(QPointF(cap.radius * std::cos(a), cap.y - cap.radius * std::sin(a)));
        }
    }
    return transformFor(instance).map(hull);
}

QRectF artworkBounds(const QJsonObject &project)
{
    return boundsFor(instancesFor(project));
}

void paintArtwork(QPainter &painter, const QJsonObject &project, double density)
{
    paintParts(painter, project, instancesFor(project), density, true);
}

QList<QRectF> selectionBounds(const QJsonObject &project, const QSet<int> &indices)
{
    if (indices.isEmpty())
        return {};
    QList<QRectF> bounds;
    for (const Instance &instance : instancesFor(project, true, &indices))
        bounds.append(worldBounds(instance.part));
    return bounds;
}

QList<int> partsInBox(const QJsonObject &project, const QRectF &box, bool crossing)
{
    QList<int> selected;
    QSet<int> included;
    for (const Instance &instance : instancesFor(project, true)) {
        if (!included.contains(instance.source) && matchesBox(instance.part, box, crossing)) {
            selected.append(instance.source);
            included.insert(instance.source);
        }
    }
    return selected;
}

QRectF sceneBounds(const QJsonObject &project)
{
    return boundsFor(instancesFor(project, true));
}

QJsonObject hitPartInstance(const QJsonObject &project, const QPointF &world, int *partIndex)
{
    if (partIndex)
        *partIndex = -1;
    const auto parts = instancesFor(project, true);
    for (auto it = parts.crbegin(); it != parts.crend(); ++it) {
        const auto &part = it->part;
        const QPointF rigid = transformFor(part).inverted().map(world);
        bool hit = false;
        if (part.value("kind") == "panel") {
            hit = panelClip(part).contains(rigid);
        } else {
            const auto stations = profileFor(part);
            const auto straight = profileBounds(stations);
            if (!straight.isValid())
                continue;
            const Fitting fitting = fittingFor(part, stations);
            if (fitting.radius && (fitting.round || rigid.y() <= fitting.y))
                hit = std::hypot(rigid.x(), rigid.y() - fitting.y) <= fitting.radius;
            const Bend bend = bendFor(part, straight);
            const auto local = bend.curvature ? bend.inverse(rigid) : rigid;
            hit = hit || (local.y() >= straight.top() && local.y() <= straight.bottom() &&
                          std::abs(local.x()) <= widthAt(stations, local.y()) / 2);
        }
        if (hit) {
            if (partIndex)
                *partIndex = it->source;
            return part;
        }
    }
    return {};
}

int hitPart(const QJsonObject &project, const QPointF &world)
{
    int index;
    hitPartInstance(project, world, &index);
    return index;
}

QPointF localPoint(const QJsonObject &instance, const QPointF &world)
{
    const QPointF rigid = transformFor(instance).inverted().map(world);
    const auto straight = profileBounds(profileFor(instance));
    const Bend bend = bendFor(instance, straight);
    return bend.curvature ? bend.inverse(rigid) : rigid;
}

void paint(QPainter &painter, const QJsonObject &project, double pixelsPerMeter)
{
    paintParts(painter, project, instancesFor(project, true), std::clamp(pixelsPerMeter, 1.0, 160.0), false);
}

double pngExportDensity(const QJsonObject &project, double requestedPixelsPerMeter, QString *error)
{
    return fittedPngDensity(boundsFor(instancesFor(project)), requestedPixelsPerMeter, error);
}

QImage exportPng(const QJsonObject &project, double requestedPixelsPerMeter, QString *error, double *actualPixelsPerMeter)
{
    if (actualPixelsPerMeter)
        *actualPixelsPerMeter = 0;
    const auto fail = [&](const QString &message) {
        if (error)
            *error = message;
        return QImage{};
    };
    const auto parts = instancesFor(project);
    const QRectF bounds = boundsFor(parts);
    const double density = fittedPngDensity(bounds, requestedPixelsPerMeter, error);
    if (density <= 0)
        return {};
    const int width = static_cast<int>(pngDimension(bounds.width(), density));
    const int height = static_cast<int>(pngDimension(bounds.height(), density));
    QImage image(width, height, QImage::Format_ARGB32_Premultiplied);
    if (image.isNull())
        return fail(QStringLiteral("无法创建 PNG 画布"));
    image.fill(Qt::transparent);
    double originX = pngPadding - bounds.left() * density, originY = pngPadding + bounds.bottom() * density;
    const auto align = [&](bool x, double origin) {
        double axis = 0;
        bool hasAxis = false;
        const auto field = x ? "x" : "y";
        const auto sources = project.value("parts").toArray();
        for (const Instance &instance : parts) {
            const QJsonObject &reflected = instance.part;
            if (!reflected.value("reflected").toBool())
                continue;
            const double angle = std::fmod(std::fmod(number(reflected.value("mirrorAngle")), 180.0) + 180, 180.0);
            const double midpoint = (number(reflected.value(field)) +
                number(sources[instance.source].toObject().value(field))) / 2;
            if (std::abs(angle - (x ? 0 : 90)) >= epsilon || (hasAxis && std::abs(midpoint - axis) >= epsilon))
                return origin;
            hasAxis = true;
            axis = midpoint;
        }
        if (!hasAxis)
            return origin;
        const double pixel = origin + (x ? 1 : -1) * axis * density;
        const double center = x ? bounds.center().x() : bounds.center().y();
        return origin + (std::abs(axis - center) < epsilon / 2 ? (x ? width : height) / 2.0
                                                                : std::floor(2 * pixel + .5) / 2) - pixel;
    };
    originX = align(true, originX);
    originY = align(false, originY);
    QPainter painter(&image);
    painter.setTransform(QTransform(density, 0, 0, -density, originX, originY));
    paintParts(painter, project, parts, density, true);
    painter.end();
    if (error)
        error->clear();
    if (actualPixelsPerMeter)
        *actualPixelsPerMeter = density;
    return image;
}

}
