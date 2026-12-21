#include "modadvanced.h"
#include "modmotion.h"
#include "modrecovery.h"
#include "nativeparteditor.h"
#include "nativepack.h"
#include "nativeconnections.h"
#include "nativepartproject.h"
#include "nativepartrenderer.h"
#include <QtWidgets>
#include <cmath>

namespace {
using Obj = QJsonObject;
using Arr = QJsonArray;
using Value = QJsonValue;
using Path = QStringList;
Path operator+(Path path, const QString &key)
{
    path.append(key);
    return path;
}
using Callback = std::function<void()>;
QString uuid() { return QUuid::createUuid().toString(QUuid::WithoutBraces); }
QPointF xy(const Obj &o) { return {o["x"].toDouble(), o["y"].toDouble()}; }
Obj point(QPointF p) { return {{"x", p.x()}, {"y", p.y()}}; }
Value valueAt(Value o, const Path &p)
{
    for (const auto &key : p)
        o = o.isArray() ? o.toArray().at(key.toInt()) : o.toObject().value(key);
    return o;
}
Value modified(Value root, Path path, const Value &v)
{
    if (path.isEmpty())
        return v;
    auto name = path.takeFirst();
    if (root.isArray()) {
        auto a = root.toArray();
        int i = name.toInt();
        if (i < 0 || i >= a.size())
            return root;
        const auto entry = modified(a.at(i), path, v);
        if (entry.isUndefined())
            a.removeAt(i);
        else
            a.replace(i, entry);
        return a;
    }
    auto o = root.toObject();
    o.insert(name, modified(o.value(name), path, v));
    return o;
}
const QList<QPair<QString, QString>> modules = {
    {"engine", "发动机"},     {"fuel", "燃料"},        {"rcs", "姿控喷口"},      {"control", "控制"},
    {"heatShield", "隔热盾"}, {"fairing", "整流罩"},   {"docking", "对接口"},    {"parachute", "降落伞"},
    {"solar", "太阳翼"},      {"separator", "分离器"}, {"escapeTower", "逃逸塔"}};
struct Field {
    QString label, key;
    double fallback, low, high;
    bool integer = false;
};
const QHash<QString, QList<Field>> fields = {
    {"heatShield", {{"耐热等级", "tolerance", 2, 0, 2, true}}},
    {"control", {{"扭矩", "torque", 2, .001, 10000}}},
    {"parachute", {{"伞面数量", "canopyCount", 1, 1, 3, true}, {"伞面缩放", "canopyScale", 1, .25, 3}}},
    {"engine", {{"推力 / t", "thrust", 105, .001, 100000}, {"比冲 / s", "isp", 280, .001, 100000}}},
    {"rcs",
     {{"推力 / t", "thrust", .18, .001, 100000},
      {"比冲 / s", "isp", 120, .001, 100000},
      {"推进剂", "propellant", .14, .001, 100000}}},
    {"separator", {{"分离力", "force", 40, .001, 10000}}},
    {"fuel", {{"燃料容量", "capacity", 12, .001, 100000}, {"初始燃料", "amount", 12, 0, 100000}}},
    {"escapeTower",
     {{"推力 / t", "thrust", 35, .001, 100000},
      {"比冲 / s", "isp", 200, .001, 100000},
      {"推进剂", "propellant", .55, .001, 100000}}}};
QString validate(Obj &project)
{
    for (const auto &v : project.value("components").toArray()) {
        const auto c = v.toObject(), m = c["gameModules"].toObject(), at = c["attachments"].toObject();
        auto validEdge = [](const Obj &e) {
            if (!e.contains("start") && !e.contains("end"))
                return true;
            const QPointF d = xy(e["end"].toObject()) - xy(e["start"].toObject());
            if (std::hypot(d.x(), d.y()) < .05 - 1e-8)
                return false;
            if (!e.contains("normal"))
                return true;
            auto n = xy(e["normal"].toObject());
            return std::abs(d.x() * n.y() - d.y() * n.x()) >=
                       .999 * std::hypot(d.x(), d.y()) * std::hypot(n.x(), n.y()) &&
                   !n.isNull();
        };
        for (const auto &edge : at["edges"].toArray())
            if (!validEdge(edge.toObject()))
                return "连接边至少需要 0.05 m，法线必须垂直于边。";
        if (!validEdge(m["docking"].toObject()["edge"].toObject()))
            return "对接边尺寸或方向无效。";
        for (const auto &nozzle : m["rcs"].toObject()["nozzles"].toArray()) {
            const auto n = nozzle.toObject();
            if (std::hypot(n["dx"].toDouble(), n["dy"].toDouble()) <= 1e-8)
                return "姿控喷口需要有效的推力方向。";
        }
        auto validArea = [](Arr area) {
            if (area.size() != 4)
                return false;
            double sign = 0;
            for (int i = 0; i < 4; ++i) {
                auto a = xy(area[i].toObject()), b = xy(area[(i + 1) % 4].toObject()),
                     c = xy(area[(i + 2) % 4].toObject());
                double cross = (b.x() - a.x()) * (c.y() - b.y()) - (b.y() - a.y()) * (c.x() - b.x());
                if (std::abs(cross) <= 1e-8 || sign * cross < 0)
                    return false;
                sign = cross;
            }
            return true;
        };
        for (auto it = m.constBegin(); it != m.constEnd(); ++it) {
            const Obj entry = it.value().toObject();
            for (const auto k : {"activation", "activationOpen"})
                if (entry.contains(k) && !validArea(entry[k].toArray()))
                    return "激活区角点必须围成凸四边形。";
            for (const auto &a : entry["activationAreas"].toArray())
                if (!validArea(a.toArray()))
                    return "姿控激活区无效。";
        }
        QSet<int> assigned;
        auto engine = m["engine"].toObject();
        for (const auto &raw : engine["activationGroups"].toArray()) {
            const auto group = raw.toObject();
            if (group["name"].toString().trimmed().isEmpty())
                return "请填写发动机分组名称。";
            for (const auto &i : group["pointIndices"].toArray()) {
                if (i.toInt(-1) < 0 || i.toInt() >= engine["gimbalPoints"].toArray().size() ||
                    assigned.contains(i.toInt()))
                    return "一个喷口只能分配给一个有效发动机组。";
                assigned.insert(i.toInt());
            }
            for (const auto &a : group["zones"].toArray())
                if (!validArea(a.toArray()))
                    return "发动机组激活区无效。";
        }
    }
    QString error;
    auto normalized = NativePartProject::load(QJsonDocument(project).toJson(QJsonDocument::Compact), &error);
    if (normalized.isEmpty())
        return error.isEmpty() ? QStringLiteral("项目格式无效。") : error;
    if (normalized.contains("animation")) {
        ModMotion::resolve(ModMotion::effective(normalized), &error);
        if (!error.isEmpty())
            return error;
    }
    // Normalize the fields owned by this editor, without rewriting other parts.
    const auto normalizedComponents = normalized["components"].toArray();
    auto components = project.value("components").toArray();
    for (int i = 0; i < components.size() && i < normalizedComponents.size(); ++i) {
        auto c = components.at(i).toObject();
        const auto clean = normalizedComponents.at(i).toObject();
        for (const auto k : {"gameModules", "attachments"})
            c.insert(k, clean.value(k));
        components.replace(i, c);
    }
    if (!components.isEmpty())
        project["components"] = components;
    if (normalized.contains("animation"))
        project["animation"] = normalized["animation"];
    return {};
}

// Cache authored artwork between timeline ticks. Group mirrored instances by
// their own axis so their matrices and extrusion colors follow the source.
class MotionPreview {
    struct Layer {
        QString owner;
        Arr parts;
        QTransform mirror;
        QRectF bounds;
        QImage image;
        Arr edges;
    };
    QList<Layer> layers;
    Obj last, animation;
    QString selectedTrack, selectedStep;
    QHash<QString, ModMotion::Frame> frozen;
    QHash<QString, ModMotion::Frame> framesAt(double time) const
    {
        auto poses = ModMotion::frames(animation, time);
        for (auto i = frozen.constBegin(); i != frozen.constEnd(); ++i)
            if (i.key() != selectedTrack)
                poses[i.key()] = i.value();
        return poses;
    }

  public:
    QRectF bounds;
    double duration() const
    {
        return animation.value("tracks").toArray().isEmpty() ? 0 : animation.value("duration").toDouble(2);
    }
    void prepare(const Obj &project, const QString &isolate, const QString &stepId)
    {
        if (project == last && isolate == selectedTrack && stepId == selectedStep)
            return;
        selectedTrack = isolate;
        selectedStep = stepId;
        last = project;
        layers.clear();
        frozen.clear();
        bounds = {};
        auto authored = ModMotion::effective(project);
        animation = ModMotion::resolve(authored);
        if (!isolate.isEmpty()) {
            Arr chosen;
            for (const auto &v : ModMotion::steps(authored)) {
                auto step = v.toObject();
                if (step["componentId"] != isolate || (!stepId.isEmpty() && step["id"] != stepId))
                    continue;
                step.remove("withPrevious");
                chosen.append(step);
            }
            if (!chosen.isEmpty()) {
                const auto rest = animation;
                frozen = ModMotion::frames(rest, 1);
                authored["sequence"] = Obj{{"steps", chosen}};
                animation = ModMotion::resolve(authored);
                auto tracks = animation.value("tracks").toArray();
                for (int i = 0; i < tracks.size(); ++i) {
                    auto track = tracks.at(i).toObject();
                    if (track["componentId"] == isolate)
                        continue;
                    auto end = ModMotion::sample(rest["tracks"].toArray().at(i).toObject(), 1);
                    auto start = end;
                    start["t"] = 0;
                    track["keys"] = Arr{start, end};
                    tracks.replace(i, track);
                }
                animation["tracks"] = tracks;
            }
        }
        QHash<QString, Obj> tracks;
        for (const auto &v : animation["tracks"].toArray())
            tracks.insert(v.toObject()["componentId"].toString(), v.toObject());
        if (tracks.isEmpty())
            return;
        QHash<QString, QString> owner, parents;
        for (const auto &v : project.value("components").toArray()) {
            const auto c = v.toObject();
            const auto id = c["id"].toString();
            parents[id] = c["parentId"].toString();
            for (const auto &n : c["memberIds"].toArray())
                owner[n.toString()] = id;
        }
        QHash<QString, int> index;
        for (const auto &v : NativePartRenderer::instances(project)) {
            const auto part = v.toObject();
            auto id = owner.value(part["id"].toString());
            QSet<QString> seen;
            while (!id.isEmpty() && !tracks.contains(id) && !seen.contains(id)) {
                seen.insert(id);
                id = parents.value(id);
            }
            const auto mirror = id.isEmpty() ? QTransform{} : ModMotion::mirror(part);
            const auto key = id + (mirror.isIdentity() ? QString{}
                                                       : QStringLiteral("/%1/%2")
                                                             .arg(part["mirrorAngle"].toDouble(), 0, 'g', 14)
                                                             .arg(part["mirrorDistance"].toDouble(), 0, 'g', 14));
            if (!index.contains(key)) {
                index[key] = layers.size();
                Layer layer;
                layer.owner = id;
                layer.mirror = mirror;
                layers.append(layer);
            }
            layers[index.value(key)].parts.append(part);
        }
        // Limit the preview's total raster budget even for many overlapping layers.
        const double maxSide = std::min(2000., std::sqrt(16000000. / std::max<qsizetype>(1, layers.size())));
        for (auto &l : layers) {
            auto partProject = project;
            partProject["resolvedInstances"] = true;
            partProject["parts"] = l.parts;
            const auto b = NativePartRenderer::artworkBounds(partProject);
            if (b.isEmpty())
                continue;
            const double density = std::min(128., maxSide / std::max(b.width(), b.height()));
            l.image = QImage(qCeil(density * b.width()) + 2, qCeil(density * b.height()) + 2,
                             QImage::Format_ARGB32_Premultiplied);
            if (l.image.isNull())
                continue;
            l.image.fill(Qt::transparent);
            const double width = l.image.width() / density, height = l.image.height() / density;
            l.bounds = QRectF(b.center().x() - width / 2, b.center().y() - height / 2, width, height);
            QPainter painter(&l.image);
            painter.setRenderHint(QPainter::Antialiasing);
            painter.scale(density, -density);
            painter.translate(-l.bounds.left(), -l.bounds.bottom());
            NativePartRenderer::paintArtwork(painter, partProject, density);
            painter.end();
            const auto tr = tracks.value(l.owner);
            if (tr["extrusion"].toDouble() > 0) {
                const bool reflected = !l.mirror.isIdentity();
                int side = tr["extrusionSide"].toInt(-1) * (reflected ? -1 : 1);
                // Raster is in the raw world basis. Rotate the silhouette into the hinge basis.
                double angle = tr["axisAngle"].toDouble(tr["hingeType"] == "fold" ? 90. : 0.) -
                               (tr["hingeType"] == "fold" ? 90. : 0.);
                if (reflected)
                    angle = 2 * l.parts.first().toObject()["mirrorAngle"].toDouble() - angle;
                l.edges = NativePack::extrusionEdges(l.image, l.bounds, {}, side, angle);
            }
        }
        for (int n = 0; n <= 24; ++n) {
            const auto frames = framesAt(n / 24.);
            for (const auto &l : std::as_const(layers)) {
                const auto f = frames.value(l.owner);
                if (!f.visible || l.bounds.isEmpty())
                    continue;
                const auto posed = (l.mirror * f.transform() * l.mirror).mapRect(l.bounds);
                const auto lift = l.mirror.map(f.lift) - l.mirror.map(QPointF{});
                bounds |= posed.united(posed.translated(lift));
            }
        }
    }
    void paint(QPainter &p, double time, double density) const
    {
        const auto frames = framesAt(time);
        p.setRenderHint(QPainter::SmoothPixmapTransform);
        for (const auto &l : layers) {
            const auto f = frames.value(l.owner);
            if (!f.visible)
                continue;
            const auto pose = l.mirror * f.transform() * l.mirror;
            const auto lift = l.mirror.map(f.lift) - l.mirror.map(QPointF{});
            if (!lift.isNull()) {
                p.setPen(Qt::NoPen);
                for (const auto &v : l.edges) {
                    const auto e = v.toObject();
                    const auto a = pose.map(QPointF(e["x0"].toDouble(), e["y0"].toDouble()));
                    const auto b = pose.map(QPointF(e["x1"].toDouble(), e["y1"].toDouble()));
                    const QString rgb = e["color"].toString();
                    const auto color = rgb.mid(4, rgb.size() - 5).split(',');
                    if (color.size() != 3)
                        continue;
                    p.setBrush(QColor(color.at(0).toInt(), color.at(1).toInt(), color.at(2).toInt()));
                    p.drawPolygon(QPolygonF{a, b, b + lift, a + lift});
                }
            }
            if (pose.isInvertible()) {
                p.save();
                p.setTransform(pose, true);
                p.translate(l.bounds.left(), l.bounds.bottom());
                p.scale(1, -1);
                p.drawImage(QRectF(QPointF(), l.bounds.size()), l.image);
                p.restore();
            }
        }
        p.setBrush(QColor("#edbe5a"));
        p.setPen(Qt::NoPen);
        for (const auto &l : layers)
            if (!l.owner.isEmpty())
                p.drawEllipse(l.mirror.map(frames.value(l.owner).position), 4 / density, 4 / density);
    }
};

class Preview : public QWidget {
    MotionPreview cache;

  public:
    Obj project, component;
    QString isolate, stepId;
    double duration()
    {
        cache.prepare(project, isolate, stepId);
        return cache.duration();
    }
    bool flames = false;
    int deflection = 0;
    QString engineGroup;
    struct Plume {
        QPointF exit;
        double width, height, angle;
    };
    struct EngineScene {
        Obj scene;
        QPixmap sprite;
        QList<Plume> jets;
        QRectF bounds;
    };
    EngineScene prepareEngine() const
    {
        EngineScene result;
        const auto engine = component["gameModules"].toObject()["engine"].toObject();
        const auto options = engine["flame"].toObject();
        const auto style = options["style"].toString("frontier");
        result.sprite = QPixmap(":/sfs-editor/assets/engine-flames/" + style + ".png");
        auto jets = engine["gimbalPoints"].toArray();
        const double angle = engine["gimbalAngle"].toDouble(5) * deflection / 100.;
        auto active = [&](int index) {
            if (engineGroup.isEmpty())
                return true;
            for (const auto &g : engine["activationGroups"].toArray())
                if (g.toObject()["id"] == engineGroup)
                    return g.toObject()["pointIndices"].toArray().contains(index);
            return true;
        };
        QTransform local;
        local.translate(xy(component).x(), xy(component).y());
        local.rotate(component["rotation"].toDouble());
        QHash<int, double> bottoms;
        QRectF geometry;
        Arr posed;
        for (const auto &v : NativePartRenderer::instances(project)) {
            auto part = v.toObject();
            if (component["memberIds"].toArray().contains(part["id"])) {
                const auto bounds = NativePartRenderer::worldContour(part).boundingRect();
                geometry |= bounds;
                const auto key = part["reflected"].toBool() ? "mirroredPartIds" : "partIds";
                for (int i = 0; i < jets.size(); ++i) {
                    const auto nozzle = jets.at(i).toObject();
                    if (!active(i) || !nozzle[key].toArray().contains(part["id"]))
                        continue;
                    bottoms[i] = std::min(bottoms.value(i, bounds.top()), bounds.top());
                    auto pivot = local.map(xy(nozzle));
                    auto pos = pivot + QTransform().rotate(angle).map(xy(part) - pivot);
                    part["x"] = pos.x();
                    part["y"] = pos.y();
                    part["rotation"] = part.value("rotation").toDouble() + angle;
                    break;
                }
            }
            posed.append(part);
        }
        result.scene = project;
        result.scene["parts"] = posed;
        result.scene["resolvedInstances"] = true;
        result.bounds = NativePartRenderer::sceneBounds(result.scene);
        if (geometry.isEmpty() || result.sprite.isNull())
            return result;
        for (int i = 0; i < std::max<int>(1, jets.size()); ++i) {
            if (!jets.isEmpty() && !active(i))
                continue;
            const auto jet = jets.at(i).toObject();
            const auto pivot =
                jets.isEmpty() ? QPointF(geometry.center().x(), geometry.top()) : local.map(xy(jet));
            auto exit = jet["exit"].isObject() ? local.map(xy(jet["exit"].toObject()))
                                               : QPointF(pivot.x(), bottoms.value(i, geometry.top()));
            double a = jets.isEmpty() ? 0 : angle;
            exit = pivot + QTransform().rotate(a).map(exit - pivot);
            double unit =
                jet["width"].toDouble(jets.isEmpty() ? .75 : std::clamp(geometry.width() / jets.size(), .08, .75));
            if (style == "vacuum")
                unit *= 3.5;
            const double w = unit * options["widthScale"].toDouble(1);
            const double h =
                unit * options["lengthScale"].toDouble(1) * result.sprite.height() / result.sprite.width();
            result.jets.append(Plume{exit, w, h, a});
            QTransform pose;
            pose.translate(exit.x(), exit.y());
            pose.rotate(a);
            result.bounds |= pose.mapRect(QRectF(-w * .5, -h, w, h));
        }
        return result;
    }
    void paintEngine(QPainter &p, const EngineScene &scene, double density)
    {
        NativePartRenderer::paint(p, scene.scene, density);
        for (const auto &jet : scene.jets) {
            p.save();
            p.setRenderHint(QPainter::SmoothPixmapTransform);
            p.translate(jet.exit);
            p.rotate(jet.angle);
            p.scale(1, -1);
            p.drawPixmap(QRectF(-jet.width / 2, 0, jet.width, jet.height), scene.sprite,
                         QRectF(scene.sprite.rect()));
            p.restore();
        }
    }
    bool motion = false;
    double t = 0;
    QTransform world;
    std::function<void(QPointF)> placement;
    struct Handle {
        Path path;
        bool absolute;
    };
    QList<Handle> handles;
    std::function<void(const Path &, QPointF)> drag;
    int active = -1;
    QPointF initial, pan, origin;
    std::function<void(QPointF, QPointF)> capture;
    QString captureMode;
    bool drawing = false;
    QPointF first, last;
    void cancelCapture()
    {
        capture = {};
        drawing = false;
        unsetCursor();
        update();
    }
    QPointF captured(const QMouseEvent *e, bool start) const
    {
        auto p = world.inverted().map(e->position());
        if (captureMode == "select")
            return p;
        if (!e->modifiers().testFlag(Qt::AltModifier)) {
            auto snap = p;
            double distance = 9;
            for (const auto &v : NativePartRenderer::instances(project))
                for (const auto &point : NativePartRenderer::worldContour(v.toObject())) {
                    const double px = QLineF(world.map(point), e->position()).length();
                    if (px < distance) {
                        snap = point;
                        distance = px;
                    }
                }
            p = snap;
        }
        if (!start && (captureMode == "move" || captureMode == "fold") &&
            e->modifiers().testFlag(Qt::ShiftModifier)) {
            if (std::abs(first.x() - p.x()) >= std::abs(first.y() - p.y()))
                p.setY(first.y());
            else
                p.setX(first.x());
        }
        return p;
    }
    bool panning = false;
    double zoom = 1.;
    QTransform inverseAtPress;
    QPointF worldAt(const Handle &h) const
    {
        auto v = xy(valueAt(project, h.path).toObject());
        return h.absolute ? v : xy(component) + QTransform().rotate(component["rotation"].toDouble()).map(v);
    }
    int nearest(QPointF cursor) const
    {
        double distance = 10;
        int index = -1;
        for (int i = 0; i < handles.size(); ++i) {
            const auto &h = handles.at(i);
            if (h.path.last() == "normal" || !valueAt(project, h.path).isObject())
                continue;
            const double next = QLineF(world.map(worldAt(h)), cursor).length();
            if (next < distance) {
                index = i;
                distance = next;
            }
        }
        return index;
    }
    explicit Preview(QWidget *p) : QWidget(p)
    {
        setMinimumSize(310, 280);
        setObjectName("modAdvancedPreview");
        setToolTip("拖动标记修改坐标，滚轮缩放，中键拖动画布，双击复位视图。");
        setMouseTracking(true);
    }
    void wheelEvent(QWheelEvent *e) override
    {
        const double next = std::clamp(zoom * std::pow(1.2, e->angleDelta().y() / 120.), .1, 40.);
        const QPointF cursor = e->position() - QPointF(width() / 2., height() / 2.);
        pan = cursor - (cursor - pan) * (next / zoom);
        zoom = next;
        update();
    }
    void mouseDoubleClickEvent(QMouseEvent *e) override
    {
        if (e->button() == Qt::LeftButton && !placement && active < 0) {
            zoom = 1;
            pan = {};
            update();
        }
    }
    void mouseMoveEvent(QMouseEvent *e) override
    {
        if (panning) {
            pan = e->position() - origin;
            update();
            return;
        }
        if (capture) {
            if (drawing) {
                last = captured(e, false);
                update();
            }
            return;
        }
        if (active < 0) {
            if (!placement)
                setCursor(nearest(e->position()) >= 0 ? Qt::OpenHandCursor : Qt::ArrowCursor);
            return;
        }
        const auto &h = handles.at(active);
        auto delta = inverseAtPress.map(e->position()) - inverseAtPress.map(origin);
        if (!h.absolute)
            delta = QTransform().rotate(-component["rotation"].toDouble()).map(delta);
        QPointF pos = initial + delta;
        double limit = h.absolute ? 200 : 600;
        auto rounded = [limit](double x) { return std::clamp(std::floor(x * 1e4 + .5) / 1e4, -limit, limit); };
        drag(h.path, {rounded(pos.x()), rounded(pos.y())});
    }
    void mouseReleaseEvent(QMouseEvent *e) override
    {
        if (e->button() == Qt::LeftButton && capture && drawing) {
            last = captured(e, false);
            auto callback = std::move(capture);
            cancelCapture();
            callback(first, last);
            return;
        }
        if (e->button() == Qt::MiddleButton)
            panning = false;
        if (e->button() == Qt::LeftButton)
            active = -1;
        if (!placement)
            unsetCursor();
    }
    void mousePressEvent(QMouseEvent *e) override
    {
        if (e->button() == Qt::MiddleButton) {
            panning = true;
            origin = e->position() - pan;
            setCursor(Qt::ClosedHandCursor);
            return;
        }
        if (e->button() == Qt::RightButton) {
            cancelCapture();
            if (active >= 0)
                drag(handles.at(active).path, initial);
            active = -1;
            placement = {};
            unsetCursor();
            return;
        }
        if (e->button() != Qt::LeftButton)
            return;
        if (capture) {
            first = last = captured(e, true);
            drawing = true;
            update();
            return;
        }
        if (!placement) {
            active = nearest(e->position());
            if (active >= 0) {
                inverseAtPress = world.inverted();
                origin = e->position();
                initial = xy(valueAt(project, handles.at(active).path).toObject());
                setCursor(Qt::ClosedHandCursor);
            }
            return;
        }
        auto callback = std::move(placement);
        placement = {};
        unsetCursor();
        auto pos = world.inverted().map(e->position());
        callback(pos);
    }
    void paintHandles(QPainter &p, double z)
    {
        p.save();
        p.setTransform(world);
        p.setPen(QPen(QColor("#fbe6c2"), 1 / z));
        p.setBrush(QColor("#9b5c22"));
        for (const auto &h : std::as_const(handles))
            if (h.path.last() != "normal" && valueAt(project, h.path).isObject())
                p.drawEllipse(worldAt(h), 4.5 / z, 4.5 / z);
        p.restore();
    }
    void paintEvent(QPaintEvent *) override
    {
        QPainter p(this);
        p.fillRect(rect(), QColor("#101d2a"));
        p.setRenderHint(QPainter::Antialiasing);
        if (motion)
            cache.prepare(project, isolate, stepId);
        EngineScene engine;
        if (flames)
            engine = prepareEngine();
        auto bounds = flames                              ? engine.bounds
                      : motion && !cache.bounds.isEmpty() ? cache.bounds
                                                          : NativePartRenderer::sceneBounds(project);
        if (bounds.isEmpty())
            bounds = {-2, -2, 4, 4};
        double z = std::clamp(std::min((width() - 48) / bounds.width(), (height() - 48) / bounds.height()) *
                                  (motion ? .72 : 1.),
                              .1, 150.);
        world = QTransform();
        z *= zoom;
        world.translate(width() * .5 + pan.x(), height() * .5 + pan.y());
        world.scale(z, -z);
        world.translate(-bounds.center().x(), -bounds.center().y());
        p.setTransform(world);
        QPen grid(QColor("#203346"));
        grid.setCosmetic(true);
        p.setPen(grid);
        auto viewport = world.inverted().mapRect(QRectF(rect()));
        double step = std::pow(2, std::ceil(std::log2(22 / z)));
        for (double x = std::floor(viewport.left() / step) * step; x < viewport.right(); x += step)
            p.drawLine(QPointF(x, viewport.top()), QPointF(x, viewport.bottom()));
        for (double y = std::floor(viewport.top() / step) * step; y < viewport.bottom(); y += step)
            p.drawLine(QPointF(viewport.left(), y), QPointF(viewport.right(), y));
        if (capture) {
            NativePartRenderer::paint(p, project, z);
            if (drawing) {
                p.setPen(QPen(QColor("#59cfeb"), 2 / z, Qt::DashLine));
                p.setBrush(QColor(130, 195, 255, 50));
                if (captureMode == "select" || captureMode == "parallelogram")
                    p.drawRect(QRectF(first, last).normalized());
                else
                    p.drawLine(first, last);
                p.drawEllipse(first, 4 / z, 4 / z);
                p.drawEllipse(last, 4 / z, 4 / z);
            }
            return;
        }
        if (motion && !cache.bounds.isEmpty()) {
            cache.paint(p, t, z);
            paintHandles(p, z);
            return;
        }
        if (flames)
            paintEngine(p, engine, z);
        else
            NativePartRenderer::paint(p, project, z);
        paintHandles(p, z);
        auto dot = [&](const QPointF &v, const QColor &color) {
            p.setPen(Qt::NoPen);
            p.setBrush(color);
            p.drawEllipse(v, 4 / z, 4 / z);
        };
        auto line = [&](const QPointF &a, const QPointF &b, const QColor &color) {
            p.setPen(QPen(color, 2 / z));
            p.drawLine(a, b);
        };
        if (motion)
            return;
        auto outline = [&](const Obj &ref, const QColor &color) {
            if (ref.isEmpty())
                return;
            const auto s = NativeConnections::segment(project, component, ref);
            if (s.isEmpty())
                return;
            const auto a = xy(s["start"].toObject()), b = xy(s["end"].toObject());
            line(a, b, color);
            if (s.contains("normal"))
                line((a + b) / 2, (a + b) / 2 + xy(s["normal"].toObject()) * 13. / z, color);
        };
        for (const auto &v : component.value("attachments").toObject()["edges"].toArray())
            if (v.toObject().contains("edge"))
                outline(v.toObject(), QColor("#6cc6ff"));
        const auto docking = component.value("gameModules").toObject()["docking"].toObject();
        outline(docking["face"].toObject(), QColor("#ffbd64"));
        outline(docking["edge"].toObject(), QColor("#ffbd64"));
        for (const auto &v : docking["faces"].toArray())
            outline(v.toObject(), QColor("#ffbd64"));
        p.translate(xy(component));
        p.rotate(component["rotation"].toDouble());
        dot({}, Qt::white);
        const auto a = component["attachments"].toObject();
        for (const auto &v : a["snaps"].toArray())
            dot(xy(v.toObject()), QColor("#69deb7"));
        for (const auto &v : a["edges"].toArray()) {
            const auto e = v.toObject();
            if (e.contains("start"))
                line(xy(e["start"].toObject()), xy(e["end"].toObject()), QColor("#6cc6ff"));
        }
        const auto games = component["gameModules"].toObject();
        for (auto it = games.begin(); it != games.end(); ++it) {
            const auto m = it.value().toObject();
            for (const auto k : {"position", "mount"})
                if (m.contains(k))
                    dot(xy(m[k].toObject()), QColor("#ffb869"));
            for (const auto k : {"gimbalPoints", "exhausts", "nozzles"})
                for (const auto &v : m[k].toArray()) {
                    auto n = v.toObject();
                    auto pt = xy(n);
                    dot(pt, QColor("#ff966c"));
                    if (n.contains("exit"))
                        line(pt, xy(n["exit"].toObject()), QColor("#ff966c"));
                    if (n.contains("dx"))
                        line(pt, pt + QPointF(n["dx"].toDouble(), n["dy"].toDouble()), QColor("#f4d371"));
                }
            auto area = [&](const Arr &a) {
                if (a.size() != 4)
                    return;
                QPolygonF poly;
                for (const auto &v : a)
                    poly << xy(v.toObject());
                p.setPen(QPen(QColor("#86cdee"), 1 / z));
                p.setBrush(QColor(80, 180, 220, 55));
                p.drawPolygon(poly);
            };
            area(m["activation"].toArray());
            area(m["activationOpen"].toArray());
            for (const auto &v : m["activationAreas"].toArray())
                area(v.toArray());
            for (const auto &g : m["activationGroups"].toArray())
                for (const auto &v : g.toObject()["zones"].toArray())
                    area(v.toArray());
        }
    }
};

using MotionExporter = std::function<void(QWidget *, const QJsonObject &, bool)>;

// Match the animation editor's top-level assembly scope. Preserve the authored
// duration of auto-generated steps even when sibling assemblies are filtered.
Obj animationSubject(const Obj &project, const QString &componentId)
{
    QHash<QString, Obj> byId;
    QHash<QString, QStringList> children;
    for (const auto &v : project["components"].toArray()) {
        const auto c = v.toObject();
        const auto id = c["id"].toString();
        byId.insert(id, c);
        children[c["parentId"].toString()].append(id);
    }
    if (!byId.contains(componentId))
        return {};
    auto root = componentId;
    QSet<QString> seen;
    while (byId.contains(byId.value(root)["parentId"].toString())) {
        if (seen.contains(root))
            return {};
        seen.insert(root);
        root = byId.value(root)["parentId"].toString();
    }
    Obj subject{{"name", byId.value(root)["name"]}, {"version", project["version"]}};
    if (project["symmetry"].isObject())
        subject["symmetry"] = project["symmetry"];
    if (project["customLayerOrder"].toBool())
        subject["customLayerOrder"] = true;
    if (!project["decalsOnTop"].toBool(true))
        subject["decalsOnTop"] = false;
    QStringList family{root};
    QSet<QString> ids{root}, parts, tracks;
    Arr scopedComponents, scopedParts, scopedGroups, scopedTracks, scopedSteps;
    for (int i = 0; i < family.size(); ++i) {
        const auto id = family.at(i);
        auto c = byId.value(id);
        c.remove("folderId");
        if (id == root)
            c.remove("parentId");
        scopedComponents.append(c);
        for (const auto &pid : c["memberIds"].toArray())
            parts.insert(pid.toString());
        for (const auto &child : children.value(id))
            if (!ids.contains(child)) {
                ids.insert(child);
                family.append(child);
            }
    }
    for (const auto &v : project["parts"].toArray())
        if (parts.contains(v.toObject()["id"].toString()))
            scopedParts.append(v);
    for (const auto &v : project["groups"].toArray())
        if (parts.contains(v.toObject()["memberIds"].toArray().at(0).toString()))
            scopedGroups.append(v);
    subject["components"] = scopedComponents;
    subject["parts"] = scopedParts;
    if (!scopedGroups.isEmpty())
        subject["groups"] = scopedGroups;
    auto anim = project["animation"].toObject();
    const auto all = anim["tracks"].toArray();
    for (const auto &v : all) {
        const auto id = v.toObject()["componentId"].toString();
        if (ids.contains(id))
            tracks.insert(id);
    }
    if (tracks.isEmpty())
        return subject;
    for (const auto &v : all) {
        auto t = v.toObject();
        if (!tracks.contains(t["componentId"].toString()))
            continue;
        if (!tracks.contains(t["parentId"].toString()))
            t["parentId"] = Value::Null;
        scopedTracks.append(t);
    }
    bool hasPrevious = false;
    for (const auto &v : ModMotion::steps(anim)) {
        auto s = v.toObject();
        if (!s.value("withPrevious").toBool())
            hasPrevious = false;
        if (!tracks.contains(s["componentId"].toString()))
            continue;
        if (!hasPrevious)
            s.remove("withPrevious");
        scopedSteps.append(s);
        hasPrevious = true;
    }
    anim["tracks"] = scopedTracks;
    anim["sequence"] = Obj{{"steps", scopedSteps}};
    subject["animation"] = anim;
    return subject;
}

class Advanced : public QDialog {
    QCheckBox *includeBody = nullptr;
    QPushButton *packExport = nullptr;
    NativePartEditor *editor;
    const Obj input;
    Obj draft;
    int ci = -1;
    QString kind = "engine";
    bool showFlames = false;
    QComboBox *owners = nullptr;
    QListWidget *sections = nullptr;
    QScrollArea *scroll = nullptr;
    QVBoxLayout *body = nullptr;
    Preview *preview = nullptr;
    QLabel *message = nullptr;
    QPushButton *play = nullptr, *retract = nullptr, *pause = nullptr;
    QCheckBox *isolate = nullptr;
    int playbackDirection = 1;
    double playbackDuration = 2;
    QSlider *timeline = nullptr;
    QTimer timer;
    QElapsedTimer elapsed;
    double startTime = 0;
    Path current() const { return {"components", QString::number(ci)}; }
    void playMotion(int direction, const QString &step = {})
    {
        const bool single = !step.isEmpty();
        auto subject = animationSubject(draft, read(current() + "id").toString());
        const auto error = validate(subject);
        if (!error.isEmpty()) {
            message->setText(error);
            return;
        }
        preview->project = subject;
        preview->motion = true;
        preview->stepId = step;
        preview->isolate =
            sections->currentRow() == 2 && isolate->isChecked() ? read(current() + "id").toString() : QString{};
        if (single) {
            for (const auto &v : ModMotion::steps(subject["animation"].toObject()))
                if (v.toObject()["id"] == step)
                    preview->isolate = v.toObject()["componentId"].toString();
        }
        playbackDuration = preview->duration();
        if (playbackDuration <= 0) {
            message->setText("请先设置动画轨道。");
            return;
        }
        message->clear();
        playbackDirection = direction;
        if (single || (direction > 0 && timeline->value() == 10000) || (direction < 0 && timeline->value() == 0))
            timeline->setValue(direction > 0 ? 0 : 10000);
        startTime = timeline->value() / 10000.;
        elapsed.restart();
        timer.start(16);
        pause->setText("暂停");
        pause->setEnabled(true);
        preview->update();
    }
    void stopMotion()
    {
        timer.stop();
        pause->setText("暂停");
        pause->setEnabled(false);
    }
    Arr currentSteps() const
    {
        return animationSubject(draft, read(current() + "id").toString())
            .value("animation")
            .toObject()
            .value("sequence")
            .toObject()
            .value("steps")
            .toArray();
    }
    Value read(const Path &p) const
    {
        if (p.value(0) == "motionSteps")
            return valueAt(currentSteps(), p.mid(1));
        return valueAt(draft, p);
    }
    void replaceSteps(const Arr &replacement)
    {
        auto animation = draft.value("animation").toObject();
        QSet<QString> ids;
        const auto scope = animationSubject(draft, read(current() + "id").toString());
        for (const auto &v : scope["components"].toArray())
            ids.insert(v.toObject()["id"].toString());
        const auto all = ModMotion::steps(animation);
        int boundary = 0;
        while (boundary < all.size() && !ids.contains(all.at(boundary).toObject()["componentId"].toString()))
            ++boundary;
        while (boundary > 0 && boundary < all.size() && all.at(boundary).toObject()["withPrevious"].toBool())
            --boundary;
        Arr merged;
        // Preserve the order and synchronization of phases owned by other assemblies.
        bool inPhase = false;
        for (int i = 0; i <= all.size(); ++i) {
            if (i == boundary) {
                for (const auto &v : replacement)
                    merged.append(v);
                inPhase = false;
            }
            if (i == all.size())
                break;
            auto step = all.at(i).toObject();
            if (!step.value("withPrevious").toBool())
                inPhase = false;
            if (ids.contains(step.value("componentId").toString()))
                continue;
            if (!inPhase)
                step.remove("withPrevious");
            merged.append(step);
            inPhase = true;
        }
        auto sequence = animation["sequence"].toObject();
        sequence["steps"] = merged;
        animation["sequence"] = sequence;
        draft["animation"] = animation;
    }
    void set(const Path &p, const Value &v)
    {
        if (p.value(0) == "motionSteps")
            replaceSteps(modified(currentSteps(), p.mid(1), v).toArray());
        else
            draft = modified(draft, p, v).toObject();
        updatePreview();
    }
    void updatePreview()
    {
        if (timer.isActive())
            stopMotion();
        preview->component = read(current()).toObject();
        preview->stepId.clear();
        preview->isolate = sections->currentRow() == 2 && isolate->isChecked()
                               ? preview->component.value("id").toString()
                               : QString{};
        preview->motion = sections->currentRow() == 2 || sections->currentRow() == 3;
        preview->flames = showFlames && sections->currentRow() == 0 && kind == "engine" &&
                          preview->component.value("gameModules").toObject().contains("engine");
        preview->project =
            preview->motion ? animationSubject(draft, preview->component.value("id").toString()) : draft;
        if (packExport) {
            packExport->setVisible(preview->motion);
            includeBody->setVisible(preview->motion);
            packExport->setEnabled(!ModMotion::steps(preview->project.value("animation").toObject()).isEmpty());
        }
        preview->update();
    }
    QPushButton *button(QLayout *layout, QString label, QString name, Callback click)
    {
        auto *b = new QPushButton(label);
        b->setAutoDefault(false);
        b->setObjectName(name);
        layout->addWidget(b);
        connect(b, &QPushButton::clicked, b, std::move(click));
        return b;
    }
    QHBoxLayout *row()
    {
        auto *r = new QHBoxLayout;
        body->addLayout(r);
        return r;
    }
    void title(const QString &s)
    {
        auto *label = new QLabel(s);
        label->setStyleSheet("font-weight:600; color:#66bce8; padding-top:4px");
        body->addWidget(label);
    }
    void note(const QString &s)
    {
        auto *label = new QLabel(s);
        label->setWordWrap(true);
        body->addWidget(label);
    }
    QDoubleSpinBox *spin(QLayout *r, const Path &path, QString label, double fallback = 0, double lo = -600,
                         double hi = 600, int decimals = 4)
    {
        r->addWidget(new QLabel(label));
        auto *box = new QDoubleSpinBox;
        box->setRange(lo, hi);
        box->setDecimals(decimals);
        box->setSingleStep(decimals ? .1 : 1);
        box->setKeyboardTracking(false);
        box->setObjectName(path.join("."));
        box->setValue(read(path).toDouble(fallback));
        box->setAccessibleName(label);
        box->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        connect(box, &QDoubleSpinBox::valueChanged, box, [this, path, box](double v) {
            if (path.size() >= 3 && path.last() == "t" && path.at(path.size() - 3) == "keys") {
                const auto k = path.mid(0, path.size() - 2);
                const int index = path.at(path.size() - 2).toInt();
                const auto keys = read(k).toArray();
                for (int j = 0; j < keys.size(); ++j)
                    if (j != index &&
                        qRound64(keys.at(j).toObject()["t"].toDouble() * 10000) == qRound64(v * 10000)) {
                        QSignalBlocker guard(box);
                        box->setValue(read(path).toDouble());
                        message->setText("该时间已有关键帧。请使用其他时间。");
                        return;
                    }
                message->clear();
                auto key = keys.at(index).toObject();
                key["t"] = v;
                Arr sorted = keys;
                sorted.removeAt(index);
                int at = 0;
                while (at < sorted.size() && sorted.at(at).toObject()["t"].toDouble() < v)
                    ++at;
                sorted.insert(at, key);
                set(k, sorted);
                timeline->setValue(qRound(v * 10000));
                if (at != index)
                    rebuild();
                return;
            }
            set(path, v);
        });
        r->addWidget(box);
        return box;
    }
    QCheckBox *flag(QLayout *r, const Path &p, const QString &label, bool fallback = false)
    {
        auto *b = new QCheckBox(label);
        b->setObjectName(p.join("."));
        b->setChecked(read(p).toBool(fallback));
        r->addWidget(b);
        connect(b, &QCheckBox::toggled, b, [this, p](bool v) { set(p, v); });
        return b;
    }
    QComboBox *combo(QLayout *r, const QList<QPair<QString, QString>> &options, const QString &chosen,
                     std::function<void(QString)> cb)
    {
        auto *box = new QComboBox;
        for (auto &o : options)
            box->addItem(o.second, o.first);
        box->setCurrentIndex(box->findData(chosen));
        r->addWidget(box);
        connect(box, &QComboBox::activated, box, [box, cb](int) { cb(box->currentData().toString()); });
        return box;
    }
    void rebuild()
    {
        const auto y = scroll->verticalScrollBar()->value();
        auto *old = scroll->takeWidget();
        if (old) {
            old->hide();
            // takeWidget() detaches the pane. Keep it under the dialog until the sender unwinds.
            old->setParent(this);
            old->deleteLater();
        }
        preview->placement = {};
        preview->cancelCapture();
        preview->active = -1;
        preview->handles.clear();
        preview->unsetCursor();
        auto *pane = new QWidget;
        body = new QVBoxLayout(pane);
        body->setSpacing(8);
        int index = sections->currentRow();
        if (index == 4)
            ModRecovery::populate(body, draft, [this] { updatePreview(); }, [this] { rebuild(); });
        else if (ci < 0)
            note("选择一个零件，再打开装配设置。");
        else if (index == 0)
            game();
        else if (index == 1)
            connections();
        else if (index == 2)
            hinges();
        else
            actions();
        body->addStretch();
        scroll->setWidget(pane);
        QTimer::singleShot(0, this, [this, pane = QPointer<QWidget>(pane), y] {
            if (pane && scroll->widget() == pane)
                scroll->verticalScrollBar()->setValue(y);
        });
        updatePreview();
    }
    void add(const Path &p, Value v)
    {
        auto a = read(p).toArray();
        a.append(v);
        set(p, a);
        rebuild();
    }
    void remove(const Path &p)
    {
        set(p, QJsonValue::Undefined);
        rebuild();
    }
    void coordinates(const Path &p, const QString &label, bool absolute = false)
    {
        auto *r = row();
        preview->handles.append(Preview::Handle{p, absolute});
        spin(r, p + "x", label + " X", 0, absolute ? -200 : -600, absolute ? 200 : 600);
        spin(r, p + "y", "Y", 0, absolute ? -200 : -600, absolute ? 200 : 600);
        button(r, "拾取", "advancedPick", [this, p, absolute] {
            preview->setCursor(Qt::CrossCursor);
            message->setText("在预览区点击设置坐标，右键取消。");
            preview->placement = [this, p, absolute](QPointF pos) {
                if (!absolute) {
                    const auto c = read(current()).toObject();
                    pos = QTransform().rotate(-c["rotation"].toDouble()).map(pos - xy(c));
                }
                const double limit = absolute ? 200 : 600;
                if (std::abs(pos.x()) > limit || std::abs(pos.y()) > limit) {
                    message->setText("位置超出范围。");
                    return;
                }
                set(p + "x", std::round(pos.x() * 10000) / 10000);
                set(p + "y", std::round(pos.y() * 10000) / 10000);
                message->clear();
                rebuild();
            };
        });
    }
    void chooseMovingParts(QPointF a, QPointF b)
    {
        const auto scope = preview->project;
        const auto parts = scope.value("parts").toArray();
        QList<int> indices;
        if (QLineF(preview->world.map(a), preview->world.map(b)).length() <= 4)
            indices.append(NativePartRenderer::hitPart(scope, a));
        else
            indices = NativePartRenderer::partsInBox(scope, QRectF(a, b).normalized(), true);
        QSet<QString> ids;
        for (int n : indices)
            if (n >= 0 && n < parts.size())
                ids.insert(parts.at(n).toObject()["id"].toString());
        if (ids.isEmpty()) {
            message->setText("未选中零件，请重新点选或框选。");
            return;
        }
        auto setOf = [](const Arr &a) {
            QSet<QString> out;
            for (const auto &v : a)
                out.insert(v.toString());
            return out;
        };
        for (const auto &v : scope["groups"].toArray()) {
            const auto group = setOf(v.toObject()["memberIds"].toArray());
            if (ids.intersects(group))
                ids.unite(group);
        }
        auto components = draft.value("components").toArray();
        for (int n = 0; n < components.size(); ++n) {
            const auto c = components.at(n).toObject();
            if (setOf(c["memberIds"].toArray()) == ids) {
                ci = n;
                owners->setCurrentIndex(ci);
                rebuild();
                message->setText("已选中活动装配。");
                return;
            }
        }
        QSet<QString> animated;
        for (const auto &v : draft.value("animation").toObject()["tracks"].toArray())
            animated.insert(v.toObject()["componentId"].toString());
        for (int n = 0; n < components.size(); ++n) {
            auto c = components.at(n).toObject();
            const auto members = c.value("memberIds").toArray();
            if (!ids.intersects(setOf(members)))
                continue;
            Arr kept;
            for (const auto &v : members)
                if (!ids.contains(v.toString()))
                    kept.append(v);
            if (kept.isEmpty() && animated.contains(c.value("id").toString())) {
                message->setText("选区包含已有动画的完整装配，请单独选择该装配或缩小选区。");
                return;
            }
            c["memberIds"] = kept;
            components.replace(n, c);
        }
        auto allParts = draft.value("parts").toArray();
        const auto instances = NativePartRenderer::instances(draft);
        Arr picked;
        QRectF bounds;
        QHash<QString, Obj> axes;
        for (const auto &v : instances) {
            const auto part = v.toObject();
            const auto id = part["id"].toString();
            if (!ids.contains(id))
                continue;
            bounds |= NativePartRenderer::worldContour(part).boundingRect();
            if (part["reflected"].toBool())
                axes.insert(id, part);
        }
        const auto center = bounds.center();
        for (int n = 0; n < allParts.size(); ++n) {
            auto part = allParts.at(n).toObject();
            const auto id = part.value("id").toString();
            if (!ids.contains(id))
                continue;
            picked.append(id);
            if (!axes.contains(id))
                continue;
            const auto mirror = axes.value(id);
            const double angle = mirror["mirrorAngle"].toDouble();
            const auto normal = QTransform().rotate(angle).map(QPointF(1, 0));
            part["mirrorAxis"] =
                Obj{{"axisX", mirror["mirrorDistance"].toDouble() - QPointF::dotProduct(center, normal)},
                    {"rotation", std::remainder(angle, 360.)}};
            allParts.replace(n, part);
        }
        Obj child = point(center);
        child["id"] = uuid();
        child["name"] = QString("活动件 %1").arg(components.size() + 1);
        child["parentId"] = scope["components"].toArray().first().toObject()["id"];
        child["rotation"] = 0;
        child["memberIds"] = picked;
        components.append(child);
        draft["parts"] = allParts;
        draft["components"] = components;
        ci = components.size() - 1;
        owners->addItem(child["name"].toString());
        owners->setCurrentIndex(ci);
        rebuild();
        message->setText(QString("选中的 %1 个零件已移入活动子装配，可继续设置铰链。").arg(picked.size()));
    }
    void beginDrawing(QString type, Path path = {})
    {
        stopMotion();
        preview->placement = {};
        preview->captureMode = type;
        preview->setCursor(Qt::CrossCursor);
        message->setText(type == "select"   ? "点选或框选活动零件。若只选中装配的一部分，会将其移入新子装配。"
                         : type == "rotate" ? "在预览上点击放置旋转锚点，按住 Alt 可关闭吸附。"
                         : type == "parallelogram"
                             ? "拖出参考矩形，底边中心为锚点。按住 Alt 关闭吸附。"
                             : "拖出方向与长度。按住 Shift 限制水平或垂直，Alt 关闭吸附，Esc 取消。");
        preview->capture = [this, type, path](QPointF a, QPointF b) {
            if (type == "select") {
                chooseMovingParts(a, b);
                return;
            }
            const auto rounded = [](double x) { return std::floor(x * 1e4 + .5) / 1e4; };
            auto obj = read(path).toObject();
            auto delta = b - a;
            const double length = QLineF(a, b).length();
            if (type == "move") {
                if (length < .0001) {
                    message->setText("移动距离需要大于零。");
                    return;
                }
                if (path.first() == "motionSteps") {
                    const auto end = QPointF(obj.value("toX").toDouble(), obj.value("toY").toDouble());
                    obj.remove("dx");
                    obj.remove("dy");
                    obj["fromX"] = rounded(end.x() - delta.x());
                    obj["fromY"] = rounded(end.y() - delta.y());
                    obj["toX"] = end.x();
                    obj["toY"] = end.y();
                } else {
                    auto keys = obj.value("keys").toArray();
                    if (keys.isEmpty())
                        return;
                    auto start = keys.first().toObject();
                    const auto end = xy(keys.last().toObject());
                    if (keys.size() == 1) {
                        auto stop = start;
                        stop["t"] = 1;
                        start["t"] = 0;
                        keys.append(stop);
                    }
                    start["x"] = rounded(end.x() - delta.x());
                    start["y"] = rounded(end.y() - delta.y());
                    keys.replace(0, start);
                    obj["keys"] = keys;
                }
            } else {
                QPointF pivot = a;
                if (type == "fold") {
                    if (length < .005) {
                        message->setText("翻折线至少需要 0.005 米。");
                        return;
                    }
                    obj["axisAngle"] = rounded(qRadiansToDegrees(std::atan2(delta.y(), delta.x())));
                    obj["axisLength"] = rounded(length);
                    pivot = (a + b) / 2;
                } else if (type == "parallelogram") {
                    if (std::min(std::abs(delta.x()), std::abs(delta.y())) < .005) {
                        message->setText("参考矩形的宽和高至少需要 0.005 米。");
                        return;
                    }
                    obj["rectWidth"] = rounded(std::abs(delta.x()));
                    obj["rectHeight"] = rounded(std::abs(delta.y()));
                    obj["axisAngle"] = 0;
                    pivot = QPointF((a.x() + b.x()) / 2, std::min(a.y(), b.y()));
                }
                if (std::max(std::abs(pivot.x()), std::abs(pivot.y())) > 200) {
                    message->setText("铰点超出画布范围。");
                    return;
                }
                obj["x"] = rounded(pivot.x());
                obj["y"] = rounded(pivot.y());
            }
            set(path, obj);
            message->clear();
            rebuild();
        };
        preview->update();
    }
    void reject() override
    {
        if (preview->capture) {
            preview->cancelCapture();
            message->clear();
            return;
        }
        if (preview->placement) {
            preview->placement = {};
            preview->unsetCursor();
            message->clear();
            return;
        }
        QDialog::reject();
    }
    void startPlacement(bool snap, bool docking)
    {
        preview->setCursor(Qt::CrossCursor);
        message->setText(snap ? "在预览中连续放置吸附点，靠近轮廓时自动吸附。按住 Alt 自由放置，Esc 结束。"
                              : "点选预览上的轮廓边，按 Esc 结束。");
        preview->placement = [this, snap, docking](QPointF position) {
            auto *choice = scroll->widget()->findChild<QComboBox *>("advancedContourChoices");
            if (!choice)
                return;
            int nearest = -1;
            double distance = 12;
            QPointF onEdge;
            for (int i = 0; i < choice->count(); ++i) {
                const auto line = choice->itemData(i, Qt::UserRole + 1).toLineF();
                const auto delta = line.p2() - line.p1();
                if (line.length() < 1e-9)
                    continue;
                const auto t = std::clamp(
                    QPointF::dotProduct(position - line.p1(), delta) / QPointF::dotProduct(delta, delta), 0., 1.);
                const auto candidate = line.pointAt(t);
                const auto px = QLineF(preview->world.map(position), preview->world.map(candidate)).length();
                if (px < distance) {
                    distance = px;
                    nearest = i;
                    onEdge = candidate;
                }
            }
            if (snap) {
                const auto path = current() + "attachments" + "snaps";
                if (read(path).toArray().size() >= 128) {
                    message->setText("吸附点已达 128 个。");
                    return;
                }
                if (nearest >= 0 && !QApplication::keyboardModifiers().testFlag(Qt::AltModifier))
                    position = onEdge;
                const auto owner = read(current()).toObject();
                auto local = QTransform().rotate(-owner["rotation"].toDouble()).map(position - xy(owner));
                local = QPointF(std::floor(local.x() * 1e4 + .5) / 1e4, std::floor(local.y() * 1e4 + .5) / 1e4);
                bool occupied = false;
                for (const auto &p : read(path).toArray())
                    if (QLineF(xy(p.toObject()), local).length() < .05 - 1e-8)
                        occupied = true;
                if (!occupied && std::max(std::abs(local.x()), std::abs(local.y())) <= 600)
                    add(path, point(local));
            } else if (nearest >= 0) {
                choice->setCurrentIndex(nearest);
                scroll->widget()->findChild<QPushButton *>("advancedAddContour")->click();
            }
            startPlacement(snap, docking);
            if (!snap && nearest < 0)
                message->setText("请靠近有效轮廓边点击，按 Esc 结束。");
        };
    }
    void game();
    void areas(const Path &p, const QString &label, bool list = false);
    void connections();
    void contour(const Path &p, bool docking);
    void hinges();
    void actions();
    void reorder(const Path &p, int i, int delta);

  public:
    Advanced(NativePartEditor *owner, int page, MotionExporter exportMotion);
    void selectModule(const QString &module);
    void pickConnection(bool snap) { if (ci >= 0) startPlacement(snap, false); }
    void previewGroup() { if (ci >= 0) playMotion(1); }
    void showAddStep();
};

Advanced::Advanced(NativePartEditor *owner, int page, MotionExporter exportMotion)
    : QDialog(owner), editor(owner), input(owner->project()), draft(input)
{
    setWindowTitle("装配功能与动画");
    setObjectName("modAdvancedDialog");
    resize(1120, 720);
    auto *main = new QVBoxLayout(this);
    auto *header = new QHBoxLayout;
    main->addLayout(header);
    header->addWidget(new QLabel("当前装配"));
    owners = new QComboBox;
    owners->setObjectName("advancedComponent");
    header->addWidget(owners, 1);
    auto selected = input["parts"].toArray().at(editor->selectedPartIndex()).toObject();
    auto components = input["components"].toArray();
    const auto selectedId = editor->selectedComponentIds().value(0);
    for (int i = 0; i < components.size(); ++i)
        if (components.at(i).toObject()["id"] == selectedId) {
            ci = i;
            break;
        }
    if (ci < 0 && !selected.isEmpty()) {
        ci = components.size();
        components.append(Obj{{"id", uuid()},
                              {"name", selected["name"]},
                              {"x", selected["x"]},
                              {"y", selected["y"]},
                              {"rotation", selected["rotation"]},
                              {"memberIds", Arr{selected["id"]}}});
        draft["components"] = components;
    }
    for (const auto &c : std::as_const(components))
        owners->addItem(c.toObject()["name"].toString());
    if (ci < 0 && !components.isEmpty())
        ci = 0;
    owners->setCurrentIndex(ci);
    auto *split = new QSplitter;
    main->addWidget(split, 1);
    sections = new QListWidget;
    sections->setObjectName("advancedPages");
    sections->addItems({"游戏功能", "吸附与连接", "铰链与关键帧", "动作组", "回收装置"});
    sections->setMaximumWidth(150);
    split->addWidget(sections);
    scroll = new QScrollArea;
    scroll->setWidgetResizable(true);
    scroll->setMinimumWidth(415);
    split->addWidget(scroll);
    auto *right = new QWidget;
    auto *col = new QVBoxLayout(right);
    preview = new Preview(right);
    preview->drag = [this](const Path &path, QPointF pos) {
        const auto keys = QStringList{"x", "y"};
        for (const auto &key : keys) {
            auto axis = path + key;
            double value = key == "x" ? pos.x() : pos.y();
            if (auto box = scroll->widget()->findChild<QDoubleSpinBox *>(axis.join("."))) {
                QSignalBlocker guard(box);
                box->setValue(value);
            }
            set(axis, value);
        }
    };
    col->addWidget(preview, 1);
    auto *controls = new QHBoxLayout;
    col->addLayout(controls);
    play = button(controls, "展开", "advancedPlay", [this] { playMotion(1); });
    retract = button(controls, "收回", "advancedRetract", [this] { playMotion(-1); });
    pause = button(controls, "暂停", "advancedPause", [this] {
        if (timer.isActive()) {
            timer.stop();
            pause->setText("继续");
        } else {
            startTime = timeline->value() / 10000.;
            elapsed.restart();
            timer.start(16);
            pause->setText("暂停");
        }
    });
    pause->setEnabled(false);
    isolate = new QCheckBox("仅当前轨道");
    isolate->setObjectName("advancedIsolate");
    isolate->setChecked(true);
    controls->addWidget(isolate);
    connect(isolate, &QCheckBox::toggled, this, [this] {
        stopMotion();
        updatePreview();
    });
    timeline = new QSlider(Qt::Horizontal);
    timeline->setRange(0, 10000);
    timeline->setObjectName("advancedTimeline");
    controls->addWidget(timeline, 1);
    if (exportMotion) {
        auto *exportControls = new QHBoxLayout;
        col->addLayout(exportControls);
        exportControls->addStretch();
        includeBody = new QCheckBox("包含主体");
        includeBody->setObjectName("advancedIncludeBody");
        exportControls->addWidget(includeBody);
        packExport = button(exportControls, "导出动画 .pack", "advancedExportMotion", [this, exportMotion] {
            auto scoped = animationSubject(draft, read(current() + "id").toString());
            if (ModMotion::steps(scoped.value("animation").toObject()).isEmpty()) {
                message->setText("请先设置至少一个执行步骤。");
                return;
            }
            const QString error = validate(scoped);
            if (!error.isEmpty()) {
                message->setText(error);
                return;
            }
            message->clear();
            exportMotion(this, scoped, includeBody->isChecked());
        });
    }
    connect(timeline, &QSlider::valueChanged, this, [this](int tick) {
        preview->t = tick / 10000.;
        preview->update();
    });
    connect(&timer, &QTimer::timeout, this, [this] {
        double t = startTime + playbackDirection * elapsed.elapsed() / 1000. / std::max(.1, playbackDuration);
        timeline->setValue(qRound(10000 * std::clamp(t, 0., 1.)));
        if (t >= 1 || t <= 0)
            stopMotion();
    });
    split->addWidget(right);
    split->setSizes({140, 480, 460});
    message = new QLabel;
    message->setObjectName("advancedMessage");
    message->setWordWrap(true);
    message->setStyleSheet("color:#d9824f");
    main->addWidget(message);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    buttons->button(QDialogButtonBox::Ok)->setText("应用修改");
    buttons->button(QDialogButtonBox::Cancel)->setText("取消");
    main->addWidget(buttons);
    auto initial = draft;
    connect(buttons, &QDialogButtonBox::accepted, this, [this, initial] {
        if (initial == draft) {
            accept();
            return;
        }
        auto candidate = draft;
        // A provisional assembly belongs only to the selected loose part. Do not retain
        // it when edits were made to another assembly or solely to recovery settings.
        const auto previous = input["components"].toArray().size();
        const auto created = initial["components"].toArray();
        if (created.size() > previous) {
            auto rows = candidate["components"].toArray();
            const auto temporary = created.at(previous);
            bool used = false;
            for (const auto &v : candidate.value("animation").toObject()["tracks"].toArray())
                if (v.toObject()["componentId"] == temporary.toObject()["id"])
                    used = true;
            if (!used && rows.at(previous) == temporary) {
                rows.removeAt(previous);
                if (!rows.isEmpty() || input.contains("components"))
                    candidate["components"] = rows;
                else
                    candidate.remove("components");
            }
        }
        QString error = validate(candidate);
        if (editor->project() != input)
            error = "工程已更改，请重新打开设置。";
        if (error.isEmpty() && editor->applyExternalProject(candidate, "编辑装配功能和动画", &error)) {
            accept();
            return;
        }
        message->setText(error);
    });
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(owners, &QComboBox::activated, this, [this](int i) {
        ci = i;
        rebuild();
    });
    connect(sections, &QListWidget::currentRowChanged, this, [this, right](int index) {
        stopMotion();
        play->setVisible(index == 2 || index == 3);
        retract->setVisible(index == 2 || index == 3);
        pause->setVisible(index == 2 || index == 3);
        isolate->setVisible(index == 2);
        timeline->setVisible(index == 2 || index == 3);
        right->setVisible(index != 4);
        owners->setEnabled(index != 4);
        scroll->verticalScrollBar()->setValue(0);
        rebuild();
    });
    sections->setCurrentRow(page);
}

void Advanced::areas(const Path &p, const QString &label, bool list)
{
    const Arr rectangle{point({-1, -1}), point({1, -1}), point({1, 1}), point({-1, 1})};
    const auto data = read(p).toArray();
    if ((list && data.size() < 16) || (!list && data.isEmpty()))
        button(body, "添加" + label, "addActivation", [this, p, list, rectangle] {
            if (list)
                add(p, rectangle);
            else {
                set(p, rectangle);
                rebuild();
            }
        });
    for (int i = 0; i < (list ? data.size() : data.isEmpty() ? 0 : 1); ++i) {
        Path q = list ? p + QString::number(i) : p;
        title(label + (list ? QString::number(i + 1) : ""));
        for (int j = 0; j < 4; ++j)
            coordinates(q + QString::number(j), QString("角点 %1").arg(j + 1));
        if (p.last() == "activationAreas") {
            auto mirrorPath = p;
            mirrorPath.last() = "activationAreaMirrors";
            auto *mirrored = new QCheckBox("镜像此激活区");
            body->addWidget(mirrored);
            mirrored->setChecked(read(mirrorPath).toArray().contains(i));
            connect(mirrored, &QCheckBox::toggled, mirrored, [this, mirrorPath, i](bool checked) {
                auto a = read(mirrorPath).toArray();
                if (checked)
                    a.append(i);
                else
                    a.removeAt(a.toVariantList().indexOf(i));
                set(mirrorPath, a);
            });
        }
        button(body, "移除" + label, "removeActivation", [this, q, p, i] {
            if (p.last() == "activationAreas") {
                auto m = p;
                m.last() = "activationAreaMirrors";
                Arr mirrors;
                for (const auto &v : read(m).toArray())
                    if (v.toInt() != i)
                        mirrors.append(v.toInt() - (v.toInt() > i));
                set(m, mirrors);
            }
            remove(q);
        });
    }
}

void Advanced::selectModule(const QString &module)
{
    if (ci < 0)
        return;
    kind = module;
    const auto p = current() + "gameModules" + kind;
    if (!read(p).isObject()) {
        Obj defaults;
        for (const auto &f : fields.value(kind))
            defaults[f.key] = f.fallback;
        set(p, defaults);
    }
    rebuild();
}

void Advanced::game()
{
    const auto all = current() + "gameModules", p = all + kind;
    auto options = modules;
    for (auto &entry : options)
        if (read(all + entry.first).isObject())
            entry.second = "✓ " + entry.second;
    auto *r = row();
    auto *choice = combo(r, options, kind, [this](QString k) {
        kind = k;
        rebuild();
    });
    choice->setObjectName("advancedModule");
    if (!read(p).isObject()) {
        button(r, "添加功能", "advancedEnableModule", [this] { selectModule(kind); });
        note("选择功能后点击添加。带 ✓ 的功能已启用。设置保存在当前装配，取消不会更改工程。");
        return;
    }
    button(r, "移除功能", "advancedRemoveModule", [this, p] { remove(p); });
    for (auto f : fields.value(kind))
        spin(row(), p + f.key, f.label, f.fallback, f.low, f.high, f.integer ? 0 : 6);
    if (kind == "fairing")
        flag(body, p + "jettison", "允许点击抛罩");
    if (kind == "separator")
        flag(body, p + "activatedByLES", "逃逸联动");
    if (kind == "escapeTower") {
        flag(body, p + "orangeFlame", "橙色尾焰");
        flag(body, p + "poweredJettison", "正常抛塔时点火");
    }
    if (kind == "parachute" || kind == "separator" || kind == "escapeTower" || kind == "engine") {
        auto pos = p + (kind == "engine" ? "mount" : "position");
        if (read(pos).isObject()) {
            coordinates(pos, kind == "engine" ? "安装点" : "位置");
            button(body, "恢复自动位置", "resetPosition", [this, pos] { remove(pos); });
        } else
            button(body, "设置自定义位置", "setPosition", [this, pos] {
                set(pos, point({}));
                rebuild();
            });
    }
    if (kind == "separator")
        spin(row(), p + "width", "分离宽度 / m", 2, .001, 1200);
    if (kind == "docking")
        contour(p, true);
    if (kind == "solar")
        button(body, "编辑太阳翼铰链和关键帧", "advancedSolar", [this] { sections->setCurrentRow(2); });
    if (kind == "engine") {
        spin(row(), p + "mountWidth", "安装宽度 / m", 1, .001, 1200);
        spin(row(), p + "gimbalAngle", "最大偏转 / °", 5, 0, 30);
        const auto flame = p + "flame";
        const auto style = read(flame + "style").toString("frontier");
        auto *styles = combo(
            row(), {{"frontier", "Frontier 真空尾焰"}, {"valiant", "Valiant 尾焰"}, {"vacuum", "真空扩散尾焰"}},
            style, [this, flame](QString key) {
                set(flame + "style", key);
                rebuild();
            });
        styles->setObjectName("advancedFlameStyle");
        auto *image = new QLabel;
        image->setAlignment(Qt::AlignCenter);
        image->setPixmap(QPixmap(":/sfs-editor/assets/engine-flames/" + style + ".png")
                             .scaled(165, 110, Qt::KeepAspectRatio, Qt::SmoothTransformation));
        body->addWidget(image);
        spin(row(), flame + "widthScale", "尾焰宽度倍率", 1, .1, 5);
        spin(row(), flame + "lengthScale", "尾焰长度倍率", 1, .1, 5);
        auto *previewRow = row();
        auto *flamePreview = new QCheckBox("整件尾焰预览");
        flamePreview->setObjectName("advancedFlamePreview");
        flamePreview->setChecked(showFlames);
        previewRow->addWidget(flamePreview);
        auto *control = new QSlider(Qt::Horizontal);
        control->setRange(-100, 100);
        control->setObjectName("advancedDeflection");
        control->setValue(preview->deflection);
        auto *caption = new QLabel;
        auto label = [caption](int v) { caption->setText(QString("偏转 %1%").arg(v)); };
        label(control->value());
        previewRow->addWidget(caption);
        previewRow->addWidget(control, 1);
        control->setEnabled(showFlames);
        connect(flamePreview, &QCheckBox::toggled, flamePreview, [this, control](bool checked) {
            showFlames = checked;
            control->setEnabled(checked);
            updatePreview();
        });
        connect(control, &QSlider::valueChanged, control, [this, label](int v) {
            preview->deflection = v;
            label(v);
            preview->update();
        });
        QList<QPair<QString, QString>> previewGroups{{"", "全部喷口"}};
        for (const auto &g : read(p + "activationGroups").toArray())
            previewGroups.append({g.toObject()["id"].toString(), g.toObject()["name"].toString()});
        if (previewGroups.size() > 1)
            combo(row(), previewGroups, preview->engineGroup, [this](const QString &id) {
                preview->engineGroup = id;
                preview->update();
            });
    }
    if (kind == "rcs")
        spin(row(), p + "torqueAngleThreshold", "转向阈值 / °", 35, 0, 90);
    if (kind == "rcs" || kind == "engine" || kind == "escapeTower") {
        auto jets = p + (kind == "rcs" ? "nozzles" : kind == "engine" ? "gimbalPoints" : "exhausts");
        int count = read(jets).toArray().size();
        title("喷口 · " + QString::number(count) + " / 16");
        for (int i = 0; i < count; ++i) {
            auto entry = jets + QString::number(i);
            coordinates(entry, "喷口 " + QString::number(i + 1));
            spin(row(), entry + "width", "喷口宽度 / m", 1, .001, 1200);
            if (kind == "rcs") {
                auto *d = row();
                spin(d, entry + "dx", "方向 X");
                spin(d, entry + "dy", "Y", 1);
                spin(row(), entry + "length", "尾焰长度 / m", 1, .001, 1200);
                spin(row(), entry + "thrust", "单喷口推力", .18, .001, 100000, 6);
            } else if (kind == "escapeTower")
                spin(row(), entry + "angle", "角度 / °", 0, -360, 360);
            else {
                if (read(entry + "exit").isObject()) {
                    coordinates(entry + "exit", "喷口出口");
                    button(body, "恢复自动出口", "advancedAutoExit", [this, entry] { remove(entry + "exit"); });
                } else {
                    button(body, "设置自定义喷口出口", "advancedCustomExit", [this, entry] {
                        auto pos = xy(read(entry).toObject());
                        pos.setY(std::max(-600., pos.y() - 1));
                        set(entry + "exit", point(pos));
                        rebuild();
                    });
                }
                auto *art = row();
                for (const auto &f : QStringList{"partIds", "mirroredPartIds"}) {
                    button(art, f == "partIds" ? "绑定喷口零件" : "绑定镜像零件", "advancedBind",
                           [this, f, entry, jets, count] {
                               QDialog dialog(this);
                               dialog.setWindowTitle("选择随喷口偏转的零件");
                               auto *layout = new QVBoxLayout(&dialog);
                               auto *list = new QListWidget;
                               layout->addWidget(list);
                               for (const auto &v : NativePartRenderer::instances(draft)) {
                                   const auto part = v.toObject();
                                   if (!read(current() + "memberIds").toArray().contains(part["id"]) ||
                                       (f == "mirroredPartIds") != part["reflected"].toBool())
                                       continue;
                                   auto *item = new QListWidgetItem(part["name"].toString(), list);
                                   item->setData(Qt::UserRole, part["id"].toString());
                                   item->setCheckState(read(entry + f).toArray().contains(part["id"])
                                                           ? Qt::Checked
                                                           : Qt::Unchecked);
                               }
                               button(layout, "确定", "acceptBind", [&dialog] { dialog.accept(); });
                               if (!dialog.exec())
                                   return;
                               Arr ids;
                               for (int j = 0; j < list->count(); ++j)
                                   if (list->item(j)->checkState() == Qt::Checked)
                                       ids.append(list->item(j)->data(Qt::UserRole).toString());
                               for (int j = 0; j < count; ++j) {
                                   auto path = jets + QString::number(j) + f;
                                   auto previous = read(path).toArray();
                                   Arr kept;
                                   for (const auto &v : previous)
                                       if (!ids.contains(v))
                                           kept.append(v);
                                   if (previous != kept)
                                       set(path, kept);
                               }
                               set(entry + f, ids);
                           });
                }
            }
            button(body, "移除喷口", "deleteJet", [this, entry, p, i] {
                if (kind == "engine") {
                    auto groups = read(p + "activationGroups").toArray();
                    for (int j = 0; j < groups.size(); ++j) {
                        auto group = groups.at(j).toObject();
                        Arr next;
                        for (auto n : group["pointIndices"].toArray())
                            if (n.toInt() != i)
                                next.append(n.toInt() - (n.toInt() > i));
                        group["pointIndices"] = next;
                        groups.replace(j, group);
                    }
                    if (!groups.isEmpty())
                        set(p + "activationGroups", groups);
                }
                remove(entry);
            });
        }
        if (count < 16)
            button(body, "添加喷口", "advancedNewJet", [this, jets] {
                Obj n = point({});
                if (kind == "rcs") {
                    n["dx"] = 0;
                    n["dy"] = 1;
                }
                // A missing outlet follows the bottom of the assigned nozzle artwork.
                add(jets, n);
            });
        if (kind == "engine") {
            auto groups = p + "activationGroups";
            int n = read(groups).toArray().size();
            for (int j = 0; j < n; ++j) {
                auto g = groups + QString::number(j);
                title("发动机分组 " + QString::number(j + 1));
                auto *name = new QLineEdit(read(g + "name").toString());
                name->setMaxLength(60);
                body->addWidget(name);
                connect(name, &QLineEdit::textEdited, name,
                        [this, g](QString name) { set(g + "name", name.trimmed()); });
                for (int i = 0; i < count; ++i) {
                    auto *b = new QCheckBox("喷口 " + QString::number(i + 1));
                    body->addWidget(b);
                    b->setChecked(read(g + "pointIndices").toArray().contains(i));
                    connect(b, &QCheckBox::toggled, b, [this, i, g, groups, n](bool state) {
                        for (int k = 0; k < n; ++k) {
                            auto p = groups + QString::number(k) + "pointIndices";
                            Arr out;
                            for (const auto &v : read(p).toArray())
                                if (v.toInt() != i)
                                    out.append(v);
                            if (p == g + "pointIndices" && state)
                                out.append(i);
                            set(p, out);
                        }
                        rebuild();
                    });
                }
                areas(g + "zones", "分组激活区", true);
                button(body, "移除分组", "removeGroup", [this, g] { remove(g); });
            }
            if (n < 16)
                button(body, "新建发动机分组", "advancedNewGroup", [this, groups, n] {
                    add(groups, Obj{{"id", uuid()},
                                    {"name", "分组 " + QString::number(n + 1)},
                                    {"pointIndices", Arr{}},
                                    {"zones", Arr{}}});
                });
        }
    }
    if (kind != "control" && kind != "heatShield" && kind != "fuel") {
        title("点击范围");
        QList<QPair<QString, QString>> modes = {{"whole", "整个零件"}, {"custom", "自定义激活区"}};
        if (kind == "docking")
            modes.append(QPair<QString, QString>{"edge", "对接边"});
        auto mode = read(p + "activationMode")
                        .toString(read(p + "activation").isArray() || read(p + "activationOpen").isArray() ||
                                          !read(p + "activationAreas").toArray().isEmpty()
                                      ? "custom"
                                      : "whole");
        combo(row(), modes, mode, [this, p](QString s) {
            set(p + "activationMode", s);
            rebuild();
        });
        if (mode == "custom") {
            if (kind == "rcs") {
                if (read(p + "activation").isArray() && !read(p + "activationAreas").isArray())
                    areas(p + "activation", "原激活区");
                areas(p + "activationAreas", "姿控激活区", true);
            } else
                areas(p + "activation", "激活区");
            if (kind == "solar")
                areas(p + "activationOpen", "展开激活区");
        }
    }
}

void Advanced::contour(const Path &p, bool docking)
{
    title(docking ? "对接边" : "轮廓连接边");
    auto *r = row();
    auto *choice = new QComboBox;
    choice->setMinimumContentsLength(12);
    choice->setObjectName("advancedContourChoices");
    choice->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    r->addWidget(choice);
    const auto owner = read(current()).toObject();
    for (const auto &v : NativePartRenderer::instances(draft)) {
        const auto part = v.toObject();
        if (!owner["memberIds"].toArray().contains(part["id"]))
            continue;
        const bool panel = part["kind"] == "panel";
        const auto pts = part[panel ? "vertices" : "profile"].toArray();
        {
            const bool mirror = part["reflected"].toBool();
            const Obj single{{"resolvedInstances", true}, {"parts", Arr{part}}};
            auto item = [&](const QString &text, Obj edge) {
                const Obj ref{{"partId", part["id"]}, {"reflected", bool(mirror)}, {"edge", edge}};
                const auto segment = NativeConnections::segment(single, owner, ref);
                if (segment.isEmpty())
                    return;
                choice->addItem(part["name"].toString() + (mirror ? " · 镜像 · " : " · ") + text,
                                QVariant::fromValue(ref));
                choice->setItemData(choice->count() - 1,
                                    QLineF(xy(segment["start"].toObject()), xy(segment["end"].toObject())),
                                    Qt::UserRole + 1);
            };
            if (!panel) {
                item("上边", {{"kind", "profile"}, {"side", "top"}});
                item("下边", {{"kind", "profile"}, {"side", "bottom"}});
            }
            for (int i = 0; i < pts.size() - (panel ? 0 : 1); ++i) {
                Obj edge{{"kind", panel ? "panel" : "profile"},
                         {"from", pts.at(i).toObject()["id"]},
                         {"to", pts.at((i + 1) % pts.size()).toObject()["id"]}};
                if (panel)
                    item("边 " + QString::number(i + 1), edge);
                else {
                    edge["side"] = "left";
                    item("左边 " + QString::number(i + 1), edge);
                    edge["side"] = "right";
                    item("右边 " + QString::number(i + 1), edge);
                }
            }
        }
    }
    button(body, "从预览拾取轮廓边", "advancedPickEdge", [this, docking] { startPlacement(false, docking); });
    auto list = p + (docking ? "faces" : "edges");
    button(r, "添加轮廓边", "advancedAddContour", [this, choice, p, list, docking] {
        auto ref = choice->currentData().toJsonObject();
        if (ref.isEmpty())
            return;
        auto all = read(list).toArray();
        if (all.contains(ref) || (docking && read(p + "face") == ref))
            return;
        if (docking && !read(p + "face").isObject()) {
            set(p + "face", ref);
            rebuild();
        } else if (all.size() < (docking ? 127 : 128))
            add(list, ref);
    });
    auto display = [&](const Path &path) {
        auto ref = read(path).toObject();
        if (!ref.contains("edge"))
            return;
        int index = choice->findData(QVariant::fromValue(ref));
        auto *labels = row();
        labels->addWidget(new QLabel(index >= 0 ? choice->itemText(index) : "已存轮廓边"));
        button(labels, "移除", "advancedRemoveContour", [this, path] { remove(path); });
    };
    if (docking)
        display(p + "face");
    for (int i = 0; i < read(list).toArray().size(); ++i)
        display(list + QString::number(i));
    if (docking && read(p + "edge").isObject()) {
        auto e = p + "edge";
        coordinates(e + "start", "起点");
        coordinates(e + "end", "终点");
        coordinates(e + "normal", "朝向");
        button(body, "移除自定义对接边", "removeDock", [this, e] { remove(e); });
    } else if (docking)
        button(body, "添加自定义对接边", "addDock", [this, p] {
            set(p + "edge", Obj{{"start", point({-1, 0})}, {"end", point({1, 0})}, {"normal", point({0, 1})}});
            rebuild();
        });
}
void Advanced::connections()
{
    auto p = current() + "attachments", snaps = p + "snaps", edges = p + "edges";
    title("吸附点 · 装配局部坐标 / m");
    button(body, "在预览连续放置吸附点", "advancedPlaceSnap", [this] { startPlacement(true, false); });
    note("可用“拾取”直接点击预览。间距小于 0.05 米的吸附点将合并。");
    for (int i = 0; i < read(snaps).toArray().size(); ++i) {
        auto q = snaps + QString::number(i);
        coordinates(q, "点 " + QString::number(i + 1));
        button(body, "移除吸附点", "removeSnap", [this, q] { remove(q); });
    }
    if (read(snaps).toArray().size() < 128)
        button(body, "添加吸附点", "advancedSnap", [this, snaps] { add(snaps, point({})); });
    contour(p, false);
    title("自定义连接边");
    for (int i = 0; i < read(edges).toArray().size(); ++i) {
        auto q = edges + QString::number(i);
        if (!read(q + "start").isObject())
            continue;
        coordinates(q + "start", "起点");
        coordinates(q + "end", "终点");
        if (read(q + "normal").isObject())
            coordinates(q + "normal", "法线");
        auto *r = row();
        button(r, "反向", "reverseEdge", [this, q] {
            auto a = read(q + "start");
            set(q + "start", read(q + "end"));
            set(q + "end", a);
            if (read(q + "normal").isObject())
                set(q + "normal", point(-xy(read(q + "normal").toObject())));
            rebuild();
        });
        button(r, "移除连接边", "removeEdge", [this, q] { remove(q); });
    }
    if (read(edges).toArray().size() < 128)
        button(body, "添加自定义连接边", "advancedEdge",
               [this, edges] { add(edges, Obj{{"start", point({-1, 0})}, {"end", point({1, 0})}}); });
}

void Advanced::hinges()
{
    button(body, "点选或框选活动零件", "advancedPickMoving", [this] { beginDrawing("select"); });
    const Path anim{"animation"}, tracks = anim + "tracks";
    auto list = read(tracks).toArray();
    const auto c = read(current()).toObject();
    int idx = -1;
    QList<QPair<QString, QString>> parents = {{"", "跟随装配层级"}, {"_fixed", "固定到本体"}};
    for (int i = 0; i < list.size(); ++i) {
        auto id = list.at(i).toObject()["componentId"].toString();
        if (id == c["id"].toString()) {
            idx = i;
            continue;
        }
        for (const auto &v : draft["components"].toArray())
            if (v.toObject()["id"] == id)
                parents.append({id, v.toObject()["name"].toString()});
    }
    const QList<QPair<QString, QString>> types = {
        {"rotate", "旋转铰链"}, {"move", "平移轨道"}, {"fold", "折线铰链"}, {"parallelogram", "平行四边形"}};
    if (idx < 0) {
        title("为当前装配创建动画轨道");
        for (const auto &type : types)
            button(body, "新建" + type.second, "advancedTrack_" + type.first, [this, c, anim, type] {
                auto a = read(anim).toObject();
                auto tracks = a["tracks"].toArray();
                if (tracks.size() >= 64) {
                    message->setText("轨道数量已达 64 条。");
                    return;
                }
                tracks.append(ModMotion::newTrack(c, type.first));
                a["tracks"] = tracks;
                if (!a.contains("duration"))
                    a["duration"] = 2;
                set(anim, a);
                rebuild();
            });
        return;
    }
    const auto p = tracks + QString::number(idx), keys = p + "keys";
    const auto t = read(p).toObject();
    QString type = t["hingeType"].toString("rotate");
    spin(row(), anim + "duration", "动画时长 / s", 2, .1, 60);
    auto *head = row();
    combo(head, types, type, [this, p, c](QString type) {
        auto old = read(p).toObject();
        auto tr = ModMotion::newTrack(c, type);
        for (const auto k : {"x", "y", "parentId", "fixedToBody"})
            if (old.contains(k))
                tr[k] = old[k];
        auto frames = old["keys"].toArray();
        for (int i = 0; i < frames.size(); ++i) {
            auto key = frames.at(i).toObject();
            if (type == "fold" && !key.contains("foldAngle"))
                key["foldAngle"] = qRadiansToDegrees(std::acos(std::clamp(key["scaleX"].toDouble(1), -1., 1.)));
            if (type == "parallelogram")
                key["rotation"] = std::clamp(key["rotation"].toDouble(), 0., 90.);
            frames.replace(i, key);
        }
        tr["keys"] = frames;
        set(p, tr);
        rebuild();
    });
    combo(head, parents, t["fixedToBody"].toBool() ? QString("_fixed") : t["parentId"].toString(),
          [this, p](QString id) {
              set(p + "fixedToBody", id == "_fixed");
              set(p + "parentId", id.isEmpty() || id == "_fixed" ? Value(Value::Null) : Value(id));
          });
    button(body,
           type == "move"            ? "拖出移动轨迹"
           : type == "fold"          ? "绘制翻折线"
           : type == "parallelogram" ? "绘制参考矩形"
                                     : "点选旋转锚点",
           "advancedDrawHinge", [this, p, type] { beginDrawing(type, p); });
    coordinates(p, "铰点", true);
    if (type == "fold" || type == "parallelogram") {
        spin(row(), p + "axisAngle", "轴向 / °", type == "fold" ? 90 : 0, -360, 360);
        if (type == "fold")
            spin(row(), p + "axisLength", "铰链长度 / m", 1, .005, 565.6854);
        else {
            spin(row(), p + "rectWidth", "矩形宽 / m", 1, .005, 565.6854);
            spin(row(), p + "rectHeight", "矩形高 / m", 1, .005, 565.6854);
            combo(row(), {{"1", "正向变形"}, {"-1", "反向变形"}}, QString::number(t["direction"].toInt(1)),
                  [this, p](QString s) { set(p + "direction", s.toInt()); });
        }
        spin(row(), p + "stretch", "最小投影比例", type == "fold" ? 0 : .2, type == "fold" ? 0 : .05, 1);
        spin(row(), p + "extrusion", "侧面拉伸 / m", 0, 0, 5);
        combo(row(), {{"-1", "左侧拉伸"}, {"1", "右侧拉伸"}}, QString::number(t["extrusionSide"].toInt(-1)),
              [this, p](QString s) { set(p + "extrusionSide", s.toInt()); });
    }
    const int count = read(keys).toArray().size();
    title("关键帧 · 归一化时间 0 至 1");
    for (int i = 0; i < count; ++i) {
        auto k = keys + QString::number(i);
        auto *r = row();
        spin(r, k + "t", "时间", 0, 0, 1);
        flag(r, k + "visible", "可见", true);
        button(r, "定位", "seekKey", [this, k] { timeline->setValue(qRound(read(k + "t").toDouble() * 10000)); });
        if (count > 1)
            button(r, "移除", "removeKey", [this, k] { remove(k); });
        auto *pos = row();
        spin(pos, k + "x", "X 偏移", 0, -200, 200);
        spin(pos, k + "y", "Y 偏移", 0, -200, 200);
        auto *a = row();
        spin(a, k + "rotation", "旋转 / °", 0, type == "parallelogram" ? 0 : -360,
             type == "parallelogram" ? 90 : 360);
        if (type == "fold")
            spin(a, k + "foldAngle", "折叠 / °", 0, 0, 180);
        else
            spin(a, k + "scaleX", "投影", 1, -1, 1);
    }
    if (count < 64)
        button(body, "在当前时间插入关键帧", "advancedKey", [this, p, keys] {
            auto t = read(p).toObject();
            auto rows = read(keys).toArray();
            double time = timeline->value() / 10000.;
            for (auto v : rows)
                if (v.toObject()["t"].toDouble() == time) {
                    message->setText("该时间已有关键帧。");
                    return;
                }
            int at = 0;
            while (at < rows.size() && rows.at(at).toObject()["t"].toDouble() < time)
                ++at;
            rows.insert(at, ModMotion::sample(t, time));
            set(keys, rows);
            rebuild();
        });
    button(body, "移除轨道及其动作", "advancedRemoveTrack", [this, c, anim] {
        auto a = read(anim).toObject();
        Arr tracks, steps;
        for (const auto &v : a["tracks"].toArray()) {
            auto t = v.toObject();
            if (t["componentId"] == c["id"])
                continue;
            if (t["parentId"] == c["id"])
                t["parentId"] = Value::Null;
            tracks.append(t);
        }
        if (tracks.isEmpty()) {
            remove(anim);
            return;
        }
        a["tracks"] = tracks;
        if (a.contains("sequence")) {
            bool inPhase = false;
            for (auto v : a["sequence"].toObject()["steps"].toArray()) {
                auto s = v.toObject();
                if (!s["withPrevious"].toBool())
                    inPhase = false;
                if (s["componentId"] == c["id"])
                    continue;
                if (!inPhase)
                    s.remove("withPrevious");
                steps.append(s);
                inPhase = true;
            }
            a["sequence"] = Obj{{"steps", steps}};
        }
        set(anim, a);
        rebuild();
    });
}
void Advanced::reorder(const Path &p, int i, int delta)
{
    auto a = read(p).toArray();
    if (i < 0 || i >= a.size())
        return;
    QList<Arr> phases;
    int index = 0;
    for (int n = 0; n < a.size(); ++n) {
        auto s = a.at(n).toObject();
        if (phases.isEmpty() || !s["withPrevious"].toBool())
            phases.append(Arr{});
        if (n == i)
            index = phases.size() - 1;
        if (delta || n != i)
            phases.last().append(a.at(n));
    }
    if (index + delta < 0 || index + delta >= phases.size())
        return;
    phases.swapItemsAt(index, index + delta);
    Arr result;
    for (const auto &phase : std::as_const(phases)) {
        for (int j = 0; j < phase.size(); ++j) {
            auto step = phase.at(j).toObject();
            if (j == 0)
                step.remove("withPrevious");
            result.append(step);
        }
    }
    set(p, result);
    rebuild();
}
void Advanced::showAddStep()
{
    if (ci < 0)
        return;
    const auto id = read(current() + "id");
    const auto tracks = read({"animation", "tracks"}).toArray();
    if (std::none_of(tracks.cbegin(), tracks.cend(), [id](const Value &v) {
            return v.toObject()["componentId"] == id;
        })) {
        sections->setCurrentRow(2);
        return;
    }
    // Keep automatic sequences intact until the user opts in to editing them.
    if (auto *add = scroll->widget()->findChild<QPushButton *>("advancedStep_angle"))
        QTimer::singleShot(0, add, [this, add] {
            add->setFocus();
            scroll->ensureWidgetVisible(add);
        });
}

void Advanced::actions()
{
    Path anim{"animation"}, seq = anim + "sequence", sp{"motionSteps"};
    const auto a = read(anim).toObject();
    const auto scoped = animationSubject(draft, read(current() + "id").toString());
    const auto tr = scoped["animation"].toObject()["tracks"].toArray();
    if (tr.isEmpty()) {
        note("请先在“铰链与关键帧”中创建轨道。");
        return;
    }
    if (!a.contains("sequence")) {
        note("当前按轨道顺序自动分配时长。可将默认顺序转为可编辑动作组。");
        button(body, "编辑动作顺序", "advancedSequence", [this, seq, a] {
            set(seq, Obj{{"steps", ModMotion::steps(a)}});
            rebuild();
        });
        return;
    }
    auto steps = read(sp).toArray();
    QHash<QString, QString> names;
    for (const auto &v : draft["components"].toArray())
        names.insert(v.toObject()["id"].toString(), v.toObject()["name"].toString());
    const auto id = read(current() + "id").toString();
    Obj focus;
    for (const auto &v : tr)
        if (v.toObject()["componentId"] == id)
            focus = v.toObject();
    int phase = 0;
    for (int i = 0; i < steps.size(); ++i) {
        const auto s = steps.at(i).toObject();
        const bool synced = i && s["withPrevious"].toBool();
        if (!synced)
            ++phase;
        int next = i + 1;
        while (next < steps.size() && steps.at(next).toObject()["withPrevious"].toBool())
            ++next;
        auto p = sp + QString::number(i);
        const auto mode = s["mode"].toString("angle");
        title((synced ? QStringLiteral("↳ 同步") : QString::number(phase)) + " · " +
              names.value(s["componentId"].toString()) + " · " +
              (mode == "move"    ? "移动"
               : mode == "track" ? "原关键帧"
                                 : "角度"));
        auto *r = row();
        spin(r, p + "duration", "时长 / s", 1, .1, 60);
        if (i > 0)
            connect(flag(r, p + "withPrevious", "与上一步同步"), &QCheckBox::toggled, this, [this] { rebuild(); });
        if (mode == "move") {
            button(body, "在预览中拖出移动方向和距离", "drawMotionStep", [this, p] { beginDrawing("move", p); });
            if (s.contains("fromX")) {
                auto *a = row();
                spin(a, p + "fromX", "起点 X", 0, -200, 200);
                spin(a, p + "fromY", "Y", 0, -200, 200);
                auto *b = row();
                spin(b, p + "toX", "终点 X", 0, -200, 200);
                spin(b, p + "toY", "Y", 0, -200, 200);
            } else {
                auto *a = row();
                spin(a, p + "dx", "平移 X", 0, -200, 200);
                spin(a, p + "dy", "Y", 0, -200, 200);
            }
        } else if (mode == "angle") {
            auto *a = row();
            spin(a, p + "fromAngle", "起始角", 0, -360, 360);
            spin(a, p + "toAngle", "结束角", 0, -360, 360);
        }
        auto *buttons = row();
        button(buttons, "整组上移", "earlier", [this, sp, i] { reorder(sp, i, -1); })->setEnabled(phase > 1);
        button(buttons, "整组下移", "later", [this, sp, i] {
            reorder(sp, i, 1);
        })->setEnabled(next < steps.size());
        button(buttons, "预览此步", "previewStep", [this, s] { playMotion(1, s["id"].toString()); });
        button(buttons, "删除动作", "deleteStep", [this, sp, i] { reorder(sp, i, 0); });
    }
    if (!focus.isEmpty() && steps.size() < 64) {
        title("为当前装配新增动作");
        auto *r = row();
        for (const QString &mode : QStringList{"angle", "move", "track"})
            button(r,
                   mode == "angle"  ? "角度"
                   : mode == "move" ? "平移"
                                    : "关键帧",
                   "advancedStep_" + mode, [this, sp, id, mode, focus] {
                       Obj s{{"id", uuid()}, {"componentId", id}, {"duration", 1}, {"mode", mode}};
                       if (mode == "move") {
                           s["fromX"] = -1;
                           s["fromY"] = 0;
                           s["toX"] = 0;
                           s["toY"] = 0;
                       } else {
                           QString angle = focus["hingeType"] == "fold" ? "foldAngle" : "rotation";
                           s["fromAngle"] = ModMotion::sample(focus, 0).value(angle);
                           s["toAngle"] = ModMotion::sample(focus, 1).value(angle);
                       }
                       add(sp, s);
                   });
    }
    button(body, "恢复本装配自动顺序", "resetSequence", [this, seq, a, tr] {
        if (tr.size() == a["tracks"].toArray().size()) {
            remove(seq);
            return;
        }
        auto fresh = a;
        fresh.remove("sequence");
        auto automatic = draft;
        automatic["animation"] = fresh;
        auto scope = animationSubject(automatic, read(current() + "id").toString());
        replaceSteps(scope["animation"].toObject()["sequence"].toObject()["steps"].toArray());
        rebuild();
    });
}
} // namespace

const QList<QPair<QString, QString>> &ModAdvanced::moduleChoices()
{
    return modules;
}

QJsonObject ModAdvanced::motionOverview(const QJsonObject &project, const QString &componentId)
{
    // Use the same family and synchronized steps as the preview, without scanning artwork on each selection.
    return animationSubject({{"components", project["components"]}, {"animation", project["animation"]}}, componentId);
}

void installModAdvanced(NativePartEditor *editor, QToolBar *toolbar, MotionExporter exportMotion)
{
    const QStringList names{"功能模块", "连接边", "铰链动画", "动作组", "回收装置"};
    for (int i = 0; i < names.size(); ++i) {
        auto *a = toolbar->addAction(names.at(i));
        a->setObjectName("modAdvanced" + QString::number(i));
        QObject::connect(a, &QAction::triggered, editor, [editor, i, exportMotion] {
            Advanced dialog(editor, i, exportMotion);
            dialog.exec();
        });
    }
    // Inspector shortcuts share the modal draft, validation, undo and export path of the toolbar.
    auto shortcut = [&](const QString &name, int page, std::function<void(Advanced &)> enter) {
        auto *action = new QAction(toolbar);
        action->setObjectName(name);
        QObject::connect(action, &QAction::triggered, editor, [editor, page, exportMotion, enter] {
            Advanced dialog(editor, page, exportMotion);
            enter(dialog);
            dialog.exec();
        });
    };
    for (const auto &entry : modules)
        shortcut("modModule_" + entry.first, 0, [key = entry.first](Advanced &d) { d.selectModule(key); });
    shortcut("modPickSnap", 1, [](Advanced &d) { d.pickConnection(true); });
    shortcut("modPickEdge", 1, [](Advanced &d) { d.pickConnection(false); });
    shortcut("modAddStep", 3, [](Advanced &d) { d.showAddStep(); });
    shortcut("modPreviewGroup", 3, [](Advanced &d) { d.previewGroup(); });
}
