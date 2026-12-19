#include "modmotion.h"
#include "nativepack_p.h"
#include "nativepartrenderer.h"
#include <QBuffer>
#include <QPainter>
#include <QtMath>
#include <cmath>

namespace NativePack {
QString png(const QImage &image)
{
    QByteArray bytes;
    QBuffer buffer(&bytes);
    require(buffer.open(QIODevice::WriteOnly) && image.save(&buffer, "PNG"), "无法编码零件贴图");
    return "data:image/png;base64," + QString::fromLatin1(bytes.toBase64());
}

QPointF Axis::reflect(QPointF p, bool vector) const
{
    return p - 2 * (QPointF::dotProduct(p, normal) - (vector ? 0 : distance)) * normal;
}
int Axis::side(QPointF p) const
{
    double v = QPointF::dotProduct(p, normal) - distance;
    return qAbs(v) < 1e-6 ? 0 : (v > 0 ? 1 : -1);
}
QList<Axis> axesFor(const Arr &instances)
{
    QList<Axis> axes;
    QHash<QString, int> keys;
    QHash<QString, Obj> authored;
    for (QJsonValue value : instances) {
        const auto part = value.toObject();
        if (!part["reflected"].toBool()) {
            authored[id(part)] = part;
            continue;
        }
        const double angle = part["mirrorAngle"].toDouble();
        double a = std::fmod(std::fmod(angle, 180.) + 180., 180.);
        double d = (std::cos(qDegreesToRadians(a - angle)) < 0 ? -1 : 1) * part["mirrorDistance"].toDouble();
        QString key = QString::number(a, 'f', 8) + "/" + QString::number(qRound64(d * 1e8));
        if (!keys.contains(key)) {
            keys[key] = axes.size();
            double r = qDegreesToRadians(a);
            axes.append(Axis{a, d, {std::cos(r), std::sin(r)}, {}});
        }
        auto &axis = axes[keys[key]];
        axis.instances.append(authored.value(id(part)));
        axis.instances.append(part);
    }
    return axes;
}

namespace {
double spriteRotation(const Obj &track)
{
    if (track["hingeType"] == "fold")
        return 90 - track["axisAngle"].toDouble(90);
    return track["hingeType"] == "parallelogram" ? 0 : track["spriteRotation"].toDouble();
}
double centered(double value, double period)
{
    return value - period * std::floor(value / period + .5);
}
Obj mirrorTrack(const Obj &track, const Axis &axis)
{
    Obj out = track;
    merge(out, point(axis.reflect(xy(track))));
    const bool fold = track["hingeType"] == "fold";
    if (fold || track["hingeType"] == "parallelogram") {
        out["axisAngle"] =
            centered(2 * axis.angle + (fold ? 180 : 0) - track["axisAngle"].toDouble(fold ? 90 : 0), 360);
        out["extrusionSide"] = -track["extrusionSide"].toInt(-1);
        if (!fold)
            out["direction"] = -track["direction"].toDouble(1);
    } else
        out["spriteRotation"] = centered(-2 * axis.angle - spriteRotation(track), 180);
    return out;
}
Arr mirrorFrames(const Arr &frames, const Obj &track, const Obj &hinge, const Axis &axis)
{
    Arr out;
    const double rotation = spriteRotation(hinge);
    const double c = axis.normal.x(), s = axis.normal.y();
    const QTransform reflect(1 - 2 * c * c, -2 * c * s, -2 * c * s, 1 - 2 * s * s, 0, 0);
    for (QJsonValue value : frames) {
        Obj frame = value.toObject();
        double source = frame["spriteRotation"].toDouble(spriteRotation(track));
        merge(frame, point(axis.reflect(xy(frame))));
        frame["rotation"] = -frame["rotation"].toDouble() - source - rotation;
        frame["spriteRotation"] = rotation;
        if (frame.contains("lift"))
            frame["lift"] = point(axis.reflect(xy(frame["lift"].toObject()), true));
        if (frame.contains("matrix")) {
            const Obj m = frame["matrix"].toObject();
            const QTransform basis(m["a"].toDouble(), m["b"].toDouble(), m["c"].toDouble(), m["d"].toDouble(),
                                   0, 0);
            const auto t =
                QTransform().rotate(-rotation) * reflect * QTransform().rotate(source) * basis * reflect;
            frame["matrix"] = Obj{{"a", t.m11()}, {"b", t.m12()}, {"c", t.m21()}, {"d", t.m22()}};
        }
        out.append(frame);
    }
    return out;
}
struct Plan {
    QString kind;
    Obj project, hinge, metadata;
    QRectF bounds;
    QTransform basis;
    QRectF layout(int d) const
    {
        return QRectF(QPointF(std::floor(bounds.left() * d) - 1, std::floor(bounds.top() * d) - 1),
                      QPointF(std::ceil(bounds.right() * d) + 1, std::ceil(bounds.bottom() * d) + 1));
    }
    Obj draw(int d) const
    {
        const auto box = layout(d);
        QImage image(box.size().toSize(), QImage::Format_ARGB32_Premultiplied);
        require(!image.isNull(), "无法创建贴图画布");
        image.fill(Qt::transparent);
        QPainter painter(&image);
        painter.setWorldTransform(basis * QTransform(d, 0, 0, -d, -box.left(), box.bottom()));
        NativePartRenderer::paintArtwork(painter, project, d);
        painter.end();
        if (kind == "interior") {
            for (int y = 0; y < image.height(); ++y) {
                auto *row = reinterpret_cast<QRgb *>(image.scanLine(y));
                for (int x = 0; x < image.width(); ++x) {
                    const QRgb p = row[x];
                    const int g = qRound(.32 * (.2126 * qRed(p) + .7152 * qGreen(p) + .0722 * qBlue(p)));
                    row[x] = qRgba(g, g, g, qAlpha(p));
                }
            }
        }
        const QRectF b(box.topLeft() / d, box.bottomRight() / d);
        Obj record = metadata;
        record["image"] = png(image);
        record["bounds"] =
            Obj{{"minX", b.left()}, {"minY", b.top()}, {"maxX", b.right()}, {"maxY", b.bottom()}};
        if (hinge["extrusion"].toBool()) {
            const auto edges =
                extrusionEdges(image, b, xy(hinge), hinge["extrusionSide"].toInt(-1),
                               hinge["hingeType"] == "fold" ? 0 : hinge["axisAngle"].toDouble());
            if (!edges.isEmpty())
                record["sideFaces"] = edges;
        }
        return record;
    }
};
struct Sprite {
    Arr parts;
    Obj hinge;
    QString name;
    Arr frames;
};
QList<Sprite> sprites(const Arr &instances, const Obj &track, const QString &name, const Arr &frames)
{
    QList<Sprite> result{{{}, track, name, frames}};
    const auto axes = axesFor(instances);
    QHash<QString, int> group;
    QList<int> sides;
    QList<bool> swaps;
    for (int i = 0; i < axes.size(); ++i) {
        const auto &axis = axes[i];
        QSet<int> signs;
        for (QJsonValue v : axis.instances) {
            const Obj p = v.toObject();
            group[id(p)] = i;
            if (p["reflected"].toBool())
                signs.insert(axis.side(xy(p)));
        }
        signs.remove(0);
        int side = signs.size() == 1 ? *signs.begin() : 0;
        sides.append(side);
        swaps.append(side && axis.side(xy(track)) == side);
        const auto hinge = mirrorTrack(track, axis);
        result.append(
            Sprite{{},
                   hinge,
                   name + (axes.size() == 1 ? QString("（镜像）") : QString("（镜像 %1）").arg(i + 1)),
                   mirrorFrames(frames, track, hinge, axis)});
    }
    for (QJsonValue value : instances) {
        const Obj part = value.toObject();
        const int index = group.value(id(part), -1);
        int target = 0;
        if (index >= 0) {
            if (part["reflected"].toBool() != swaps[index])
                target = index + 1;
        } else if (axes.size() == 1 && sides[0] && axes.first().side(xy(part)) &&
                   ((axes.first().side(xy(part)) == sides[0]) != swaps[0]))
            target = 1;
        result[target].parts.append(part);
    }
    return result;
}
} // namespace

Obj artwork(const Obj &project, int density, const Owners &owners, const Obj &animation, const Arr &controls,
            const Arr &gimbal, const QJsonValue &foreground, bool includeBody, bool separateFairing)
{
    QHash<QString, Obj> components;
    QHash<QString, QString> moving;
    IdSet fairings;
    for (QJsonValue v : project["parts"].toArray())
        if (v["kind"] == "fairing")
            fairings.insert(v["id"].toString());
    for (QJsonValue v : project["components"].toArray()) {
        const Obj c = v.toObject();
        components[id(c)] = c;
        auto members = ids(c["memberIds"].toArray());
        if (owners.contains(id(c)))
            for (const auto &member : members)
                moving[member] = owners.value(id(c));
        if (c["gameModules"]["fairing"].isObject() && !fairings.intersects(members))
            fairings.unite(members);
    }
    QHash<QString, int> gimbalOwner;
    IdSet gimbalIds;
    for (int i = 0; i < gimbal.size(); ++i)
        for (QString field : {"partIds", "mirroredPartIds"})
            for (QJsonValue v : gimbal.at(i)[field].toArray()) {
                gimbalOwner[field + v.toString()] = i;
                gimbalIds.insert(v.toString());
            }
    if (!separateFairing)
        fairings.clear();
    IdSet front = ids(foreground.toArray());
    Arr body, shell, overlay;
    const Arr instances = NativePartRenderer::instances(project);
    QHash<QString, Arr> dynamic;
    int lastShell = -1;
    for (int i = 0; i < instances.size(); ++i) {
        auto key = id(instances[i].toObject());
        if (!moving.contains(key) && fairings.contains(key) && !front.contains(key))
            lastShell = i;
    }
    for (int i = 0; i < instances.size(); ++i) {
        const auto p = instances.at(i).toObject();
        const QString key = id(p);
        if (moving.contains(key))
            dynamic[moving.value(key)].append(p);
        else if (!includeBody)
            continue;
        else if (fairings.contains(key) && !front.contains(key))
            shell.append(p);
        else if (front.contains(key) || (!foreground.isArray() && lastShell >= 0 && i > lastShell &&
                                         p["front"].toBool() && !gimbalIds.contains(key)))
            overlay.append(p);
        else
            body.append(p);
    }
    QList<Plan> plans;
    auto plan = [&](QString kind, const Arr &parts, Obj metadata = {}, Obj hinge = {}) {
        if (parts.isEmpty())
            return;
        Obj source = project;
        source["parts"] = parts;
        source["resolvedInstances"] = true;
        const QPointF p = xy(hinge);
        QTransform transform;
        transform.translate(p.x(), p.y()).rotate(spriteRotation(hinge)).translate(-p.x(), -p.y());
        auto bounds = transform.mapRect(NativePartRenderer::artworkBounds(source));
        require(bounds.isValid(), "没有可导出的零件图形");
        if (!hinge.isEmpty()) {
            bounds.setCoords(qMin(bounds.left(), p.x()), qMin(bounds.top(), p.y()),
                             qMax(bounds.right(), p.x()), qMax(bounds.bottom(), p.y()));
            metadata["hinge"] = point(p);
        }
        plans.append(Plan{kind, source, hinge, metadata, bounds, transform});
    };
    if (gimbalOwner.isEmpty())
        plan("body", body);
    else {
        Arr run;
        int previous = -1;
        auto flush = [&] {
            plan("gimbal", run,
                 {{"pointIndex", previous < 0 ? QJsonValue(QJsonValue::Null) : QJsonValue(previous)}});
            run = {};
        };
        for (QJsonValue value : body) {
            const auto part = value.toObject();
            QString key = (part["reflected"].toBool() ? "mirroredPartIds" : "partIds") + id(part);
            int owner = gimbalOwner.value(key, -1);
            gimbalOwner.remove(key);
            if (previous != owner)
                flush();
            run.append(part);
            previous = owner;
        }
        flush();
        require(gimbalOwner.isEmpty(), "喷口偏转图形缺失或已绑定太阳翼铰链");
    }
    auto poses = ModMotion::bake(animation);
    for (QJsonValue c : controls)
        merge(poses, ModMotion::bake(c["animation"].toObject()));
    QStringList trackIds;
    for (QJsonValue value : animation["tracks"].toArray()) {
        const Obj track = value.toObject();
        QString key = track["componentId"].toString();
        const Arr members = dynamic.value(key);
        require(!members.isEmpty(), "每块活动翼板至少需要一个油箱");
        for (const auto &sprite :
             sprites(members, track, components.value(key)["name"].toString(), poses[key].toArray())) {
            if (sprite.parts.isEmpty())
                continue;
            plan("track", sprite.parts, {{"name", sprite.name}, {"frames", sprite.frames}}, sprite.hinge);
            trackIds.append(key);
        }
    }
    plan("exterior", shell);
    plan("interior", shell);
    plan("foregroundArtwork", overlay);
    auto fits = [&](int d) {
        double area = 0;
        for (const Plan &p : std::as_const(plans)) {
            const auto b = p.layout(d);
            const double pixels = b.width() * b.height();
            area += pixels;
            if (!(b.width() > 0 && b.height() > 0 && b.width() <= 8192 && b.height() <= 8192 &&
                  pixels <= 8000000 && area <= 16000000))
                return false;
        }
        return true;
    };
    if (!fits(density)) {
        int low = 0, high = density;
        while (high - low > 1) {
            int mid = low + (high - low) / 2;
            if (fits(mid))
                low = mid;
            else
                high = mid;
        }
        density = low;
    }
    require(density > 0, "零件贴图超出可导出范围");
    Obj result{{"body", QJsonValue::Null}, {"pixelsPerMeter", density}};
    Arr tracks, layers, actions;
    Obj fairing;
    for (const Plan &p : std::as_const(plans)) {
        Obj item = p.draw(density);
        if (p.kind == "track")
            tracks.append(item);
        else if (p.kind == "gimbal")
            layers.append(item);
        else if (p.kind == "exterior" || p.kind == "interior")
            fairing[p.kind] = item;
        else
            result[p.kind] = item;
    }
    for (QJsonValue value : controls) {
        Obj action = value.toObject();
        const Obj motion = action.take("animation").toObject();
        Arr indices;
        IdSet members;
        for (QJsonValue tr : motion["tracks"].toArray())
            members.insert(tr["componentId"].toString());
        for (int i = 0; i < trackIds.size(); ++i)
            if (members.contains(trackIds.at(i)))
                indices.append(i);
        action["trackIndices"] = indices;
        action["duration"] = motion["duration"];
        actions.append(action);
    }
    result["tracks"] = tracks;
    if (!layers.isEmpty())
        result["gimbalArtworkLayers"] = layers;
    if (!actions.isEmpty())
        result["motionControls"] = actions;
    if (!fairing.isEmpty())
        result["fairingArtwork"] = fairing;
    return result;
}
} // namespace NativePack
