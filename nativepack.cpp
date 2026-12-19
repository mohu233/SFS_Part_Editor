#include "adbblueprint.h"
#include "modmotion.h"
#include "nativeconnections.h"
#include "nativepack_p.h"
#include "nativepartrenderer.h"
#include <QCoreApplication>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QPainter>
#include <QProcess>
#include <QRegularExpression>
#include <QTemporaryDir>
#include <QTimer>
#include <cmath>
#include <memory>

namespace NativePack {
namespace {
using NativeConnections::segment;
using NativeConnections::worldPoint;
Arr polygon(const Obj &c, const Arr &points)
{
    Arr out;
    for (QJsonValue v : points)
        out.append(worldPoint(c, v.toObject()));
    return out;
}
Arr polygons(const Obj &c, const Arr &list)
{
    Arr out;
    for (QJsonValue v : list)
        out.append(polygon(c, v.toArray()));
    return out;
}
bool containsOutline(const Arr &list, const Arr &points)
{
    for (QJsonValue v : list) {
        const Arr other = v.toArray();
        if (points.size() != other.size())
            continue;
        if (std::all_of(points.begin(), points.end(), [&](QJsonValue p) {
                return std::any_of(other.begin(), other.end(), [&](QJsonValue q) {
                    return QLineF(xy(q.toObject()), xy(p.toObject())).length() < 1e-7;
                });
            }))
            return true;
    }
    return false;
}
Arr outlines(const Obj &owner, const Arr &points, const QList<Axis> &axes)
{
    const Arr source = polygon(owner, points);
    Arr out{source};
    QPolygonF poly;
    for (QJsonValue p : source)
        poly.append(xy(p.toObject()));
    for (const auto &axis : axes) {
        if (axes.size() > 1) {
            bool touches = false;
            for (QJsonValue p : axis.instances) {
                const auto b =
                    NativePartRenderer::artworkBounds({{"parts", Arr{p}}, {"resolvedInstances", true}});
                if (b.intersects(poly.boundingRect())) {
                    touches = true;
                    break;
                }
            }
            if (!touches)
                continue;
        }
        Arr copy;
        for (QJsonValue p : source)
            copy.prepend(point(axis.reflect(xy(p.toObject()))));
        if (!containsOutline(out, copy))
            out.append(copy);
    }
    return out;
}
QString mode(const Obj &module)
{
    return module["activationMode"].toString(module.contains("activation") ||
                                                     module.contains("activationOpen") ||
                                                     !module["activationAreas"].toArray().isEmpty()
                                                 ? "custom"
                                                 : "whole");
}
QJsonValue activationFor(const Obj &c, const QString &kind, const Obj &module, const QList<Axis> &axes)
{
    const Obj whole{{"wholePart", true}};
    const QJsonValue none(QJsonValue::Undefined);
    if (kind == "docking" &&
        (mode(module) == "edge" || (module["activationMode"] != "whole" && !module.contains("activation"))))
        return none;
    if (kind == "heatShield" || kind == "control" || kind == "fuel" ||
        (kind == "fairing" && !module["jettison"].toBool()))
        return none;
    if (kind == "engine" && !module["activationGroups"].toArray().isEmpty())
        return none;
    if (mode(module) == "whole")
        return kind == "solar" || kind == "fairing" || module["activationMode"] == "whole" ? QJsonValue(whole)
                                                                                           : none;
    if (kind == "rcs") {
        Arr result, areas = module["activationAreas"].toArray(),
                    mirrors = module["activationAreaMirrors"].toArray();
        if (!module.contains("activationAreas") && module.contains("activation")) {
            areas.append(module["activation"]);
            if (!module.contains("activationAreaMirrors"))
                mirrors.append(0);
        }
        for (int i = 0; i < areas.size(); ++i)
            for (const auto &p :
                 outlines(c, areas.at(i).toArray(), mirrors.contains(i) ? axes : QList<Axis>{}))
                if (!containsOutline(result, p.toArray()))
                    result.append(p);
        return result.isEmpty() ? QJsonValue(whole) : QJsonValue(result);
    }
    if (kind != "solar")
        return module.contains("activation") ? QJsonValue(outlines(c, module["activation"].toArray(), axes))
                                             : QJsonValue(whole);
    const Arr closed = module["activation"].toArray(module["activationOpen"].toArray());
    if (closed.isEmpty())
        return whole;
    return Obj{{"closed", outlines(c, closed, axes)},
               {"open", outlines(c, module["activationOpen"].toArray(closed), axes)}};
}
Obj engineParameters(const Obj &c, Obj params)
{
    const Arr points = params.take("gimbalPoints").toArray(),
              groups = params.take("activationGroups").toArray();
    const double angle = params.take("gimbalAngle").toDouble(5);
    if (params.contains("mount"))
        params["mount"] = worldPoint(c, params["mount"].toObject());
    if (!points.isEmpty()) {
        Arr pivots;
        for (QJsonValue p : points) {
            Obj pivot = worldPoint(c, p.toObject());
            if (p["exit"].isObject()) {
                const auto e = worldPoint(c, p["exit"].toObject());
                pivot["exitX"] = e["x"];
                pivot["exitY"] = e["y"];
            }
            pivot["width"] = p["width"];
            pivots.append(pivot);
        }
        params["gimbal"] = Obj{{"maxAngle", angle}, {"points", pivots}};
    }
    if (!groups.isEmpty()) {
        Arr out;
        QSet<int> assigned;
        for (QJsonValue group : groups) {
            const Arr indices = group["pointIndices"].toArray(), zones = group["zones"].toArray();
            require(!indices.isEmpty() && !zones.isEmpty(),
                    QString("请为「%1」分配喷口并框选激活区").arg(group["name"].toString()));
            for (QJsonValue v : indices) {
                const int i = v.toInt(-1);
                require(i >= 0 && i < points.size() && !assigned.contains(i), "喷口分组无效或重复");
                assigned.insert(i);
            }
            out.append(Obj{{"id", group["id"]},
                           {"name", group["name"]},
                           {"pointIndices", indices},
                           {"thrust", params["thrust"].toDouble() * indices.size() / points.size()},
                           {"activation", polygons(c, zones)}});
        }
        require(assigned.size() == points.size(), "请先为每个喷口分配发动机组");
        params["groups"] = out;
    }
    return params;
}
double width(const Obj &edge)
{
    return QLineF(xy(edge["start"].toObject()), xy(edge["end"].toObject())).length();
}
Obj systemsFor(const Obj &project, const Obj &c, Obj &activation, Arr &docks)
{
    const Obj modules = c["gameModules"].toObject();
    const auto axes = axesFor(NativePartRenderer::instances(project));
    if (modules.contains("escapeTower"))
        for (auto k : {"escapeTower", "separator"})
            require(mode(modules[k].toObject()) == "custom" && !modules[k]["activation"].toArray().isEmpty(),
                    "请分别框选逃逸点火区和塔底分离区");
    Obj systems;
    for (auto i = modules.begin(); i != modules.end(); ++i) {
        const QString kind = i.key();
        const auto module = i->toObject();
        auto params = module;
        for (auto field :
             {"activation", "activationOpen", "activationAreas", "activationAreaMirrors", "activationMode"})
            params.remove(field);
        activation[kind] = activationFor(c, kind, module, axes);
        if (kind == "solar")
            continue;
        if (kind == "fairing") {
            if (module["jettison"].toBool())
                systems[kind] = Obj{};
            continue;
        }
        if (kind == "heatShield")
            params = Obj{{"heatTolerance", module["tolerance"]}};
        else if (kind == "docking") {
            auto ref = module[module.contains("edge") ? "edge" : "face"].toObject();
            auto face = segment(project, c, ref);
            if (!face.isEmpty())
                docks.append(face);
            for (QJsonValue v : module["faces"].toArray()) {
                auto f = segment(project, c, v.toObject());
                if (f.isEmpty())
                    continue;
                f["ref"] = v;
                docks.append(f);
            }
            require(!docks.isEmpty(), "请先为对接模块选择一条对接边");
            face = docks.first().toObject();
            face.remove("ref");
            require(width(face) >= .05 - 1e-8, "对接边至少需要 0.05 m");
            if (!face.contains("normal")) {
                const auto dir = xy(face["end"].toObject()) - xy(face["start"].toObject());
                face["normal"] = point(QPointF(-dir.y(), dir.x()) / width(face));
            }
            params = Obj{{"edge", face}};
        } else if (kind == "engine")
            params = engineParameters(c, params);
        else if (kind == "rcs" || kind == "escapeTower") {
            auto field = kind == "rcs" ? "nozzles" : "exhausts";
            if (module.contains(field)) {
                Arr out;
                for (QJsonValue v : module[field].toArray()) {
                    Obj p = v.toObject();
                    merge(p, worldPoint(c, p));
                    if (kind == "rcs") {
                        const auto delta = xy(worldPoint(c, {{"x", v["dx"]}, {"y", v["dy"]}})) - xy(c);
                        p["dx"] = delta.x();
                        p["dy"] = delta.y();
                    } else
                        p["angle"] = v["angle"].toDouble() + c["rotation"].toDouble();
                    out.append(p);
                }
                params[field] = out;
            }
        }
        if ((kind == "parachute" || kind == "separator" || kind == "escapeTower") &&
            module.contains("position"))
            params["position"] = worldPoint(c, module["position"].toObject());
        systems[kind] = params;
    }
    return systems;
}
Obj scoped(const Obj &source, const IdSet &members)
{
    Obj animation = source;
    Arr tracks, steps;
    IdSet included;
    for (QJsonValue v : source["tracks"].toArray())
        if (members.contains(v["componentId"].toString()))
            included.insert(v["componentId"].toString());
    if (included.isEmpty())
        return {};
    for (QJsonValue v : source["tracks"].toArray()) {
        if (!included.contains(v["componentId"].toString()))
            continue;
        auto t = v.toObject();
        if (t.contains("parentId") && !included.contains(t["parentId"].toString()))
            t["parentId"] = QJsonValue::Null;
        tracks.append(t);
    }
    animation["tracks"] = tracks;
    if (source.contains("sequence")) {
        bool previous = false;
        for (QJsonValue v : source["sequence"]["steps"].toArray()) {
            if (!v["withPrevious"].toBool())
                previous = false;
            if (!included.contains(v["componentId"].toString()))
                continue;
            auto step = v.toObject();
            if (!previous)
                step.remove("withPrevious");
            steps.append(step);
            previous = true;
        }
        animation["sequence"] = Obj{{"steps", steps}};
    }
    return animation;
}
Obj resolved(const Obj &motion)
{
    require(!ModMotion::steps(motion).isEmpty(), "请先设置太阳翼铰链和执行步骤");
    QString error;
    const auto animation = ModMotion::resolve(motion, &error);
    require(!animation.isEmpty(), error.isEmpty() ? QString("执行步骤无效") : error);
    return animation;
}

QString edgeKey(const Obj &ref)
{
    auto json = [](const QJsonValue &v) {
        QByteArray b = QJsonDocument(Arr{v}).toJson(QJsonDocument::Compact);
        return QString::fromUtf8(b.mid(1, b.size() - 2));
    };
    const Obj edge = ref["edge"].toObject();
    QString data = "{\"partId\":" + json(ref["partId"]) + ",\"reflected\":" + json(ref["reflected"]) +
                   ",\"edge\":{\"kind\":" + json(edge["kind"]);
    for (auto k : {"side", "from", "to"})
        if (edge.contains(k))
            data += ",\"" + QString(k) + "\":" + json(edge[k]);
    return data + "}}";
}
Obj auxiliary(const Obj &c, const Obj &face, int n, int density)
{
    double half = width(face) / 2;
    constexpr double depth = .1;
    const Obj a = point({-half, 0}), b = point({half, 0}), d = point({-half, depth}),
              e = point({half, depth});
    const Arr collision{a, b, e, d};
    const Obj rear{{"start", a}, {"end", b}}, front{{"start", d}, {"end", e}, {"normal", point({0, 1})}};
    require(half > 0 && std::ceil(half * 2 * density) <= 8192, "附加对接口贴图超出可导出范围");
    QImage image(qCeil(half * 2 * density), qCeil(depth * density), QImage::Format_ARGB32_Premultiplied);
    require(!image.isNull(), "无法创建附加对接口");
    QLinearGradient finish(0, 0, image.width(), 0);
    finish.setColorAt(0, QColor("#5d6872"));
    finish.setColorAt(.45, QColor("#d9e2e8"));
    finish.setColorAt(1, QColor("#5d6872"));
    QPainter painter(&image);
    painter.fillRect(image.rect(), finish);
    painter.end();
    const Obj bounds{{"minX", -half}, {"minY", 0}, {"maxX", half}, {"maxY", depth}};
    return {{"id", id(c) + ":dock:" + edgeKey(face["ref"].toObject())},
            {"name", c["name"].toString() + QString(" · 对接口 %1").arg(n)},
            {"pixelsPerMeter", density},
            {"mass", .01},
            {"body", Obj{{"image", png(image)}, {"bounds", bounds}}},
            {"systems", Obj{{"docking", Obj{{"edge", front}}}}},
            {"activation", Obj{{"docking", Arr{collision}}}},
            {"attachments", Obj{{"snaps", Arr{point({0, 0})}}, {"edges", Arr{rear}}}},
            {"collision", collision}};
}
Obj contactFor(const Obj &c, const Obj &contact, Obj animation, const Arr &controls)
{
    Arr boxes;
    for (QJsonValue v : contact["boxes"].toArray()) {
        auto box = worldPoint(c, v.toObject());
        box["width"] = v["width"];
        box["height"] = v["height"];
        box["rotation"] = c["rotation"];
        boxes.append(box);
    }
    Obj out{{"role", contact["role"]}, {"boxes", boxes}};
    if (contact["mountOnly"].toBool())
        out["mountOnly"] = true;
    if (contact["role"] != "hook")
        return out;
    const auto key = contact["trackId"];
    auto keysOf = [&](const Obj &a) {
        for (QJsonValue tr : a["tracks"].toArray())
            if (tr["componentId"] == key)
                return tr["keys"].toArray();
        return Arr{};
    };
    auto keys = keysOf(animation);
    for (QJsonValue value : controls) {
        auto local = keysOf(value["animation"].toObject());
        if (!local.isEmpty()) {
            keys = local;
            out["motionControlId"] = value["id"];
            break;
        }
    }
    if (!keys.isEmpty() && keys.at(keys.size() - 1)["visible"].toBool()) {
        const auto end = keys.at(keys.size() - 1);
        for (int i = keys.size() - 2; i >= 0; --i)
            for (const auto field : {"x", "y", "rotation", "scaleX", "visible"})
                if (end[field] != keys.at(i)[field]) {
                    out["deployAt"] = keys.at(i + 1)["t"];
                    return out;
                }
    }
    throw QString("挂索碰撞需要一段抓钩展开动画");
}
Arr assemble(const Obj &source, const Obj &c, const Arr &family, const Owners &owners, int density)
{
    const Obj modules = c["gameModules"].toObject();
    IdSet componentIds, memberIds;
    bool gantry = false;
    QJsonValue gantryParts = QJsonValue::Undefined;
    for (QJsonValue item : family) {
        componentIds.insert(item["id"].toString());
        memberIds.unite(ids(item["memberIds"].toArray()));
        require(
            item["id"] == c["id"] || item["gameModules"].toObject().isEmpty(),
            QString("活动子零件「%1」带有独立游戏功能，请将它设为独立装配。").arg(item["name"].toString()));
        if (c["id"] == source["recoveryCable"]["shipComponentId"] &&
            item["id"] == source["recoveryCable"]["cableComponentId"]) {
            gantry = true;
            gantryParts = item["memberIds"];
        }
    }
    Arr parts, groups;
    bool allFront = true;
    for (QJsonValue p : source["parts"].toArray())
        if (memberIds.contains(p["id"].toString())) {
            parts.append(p);
            allFront &= p["front"].toBool();
        }
    require(!parts.isEmpty(), "请先为这个装配零件添加油箱");
    for (QJsonValue g : source["groups"].toArray())
        if (memberIds.contains(g["memberIds"][0].toString()))
            groups.append(g);
    Obj project = source;
    project["name"] = c["name"];
    project["parts"] = parts;
    project["components"] = family;
    project["groups"] = groups;
    project["animation"] = scoped(source["animation"].toObject(), componentIds);
    Obj activation;
    Arr docks;
    const auto systems = systemsFor(project, c, activation, docks);
    Obj geometry = c["packGeometry"].toObject();
    const QJsonValue sort = geometry.take("foregroundSort"), front = geometry.take("foregroundPartIds");
    const auto actions = geometry.take("motionControls").toArray();
    const Obj contact = geometry.take("recoveryContact").toObject();
    const auto authored = ModMotion::effective(project);
    Obj animation;
    Arr controls;
    if (modules.contains("solar") || !authored["tracks"].toArray().isEmpty()) {
        animation = resolved(authored);
        for (QJsonValue action : actions) {
            const Arr tracks = action["trackIds"].toArray();
            const auto a = scoped(authored, ids(tracks));
            require(a["tracks"].toArray().size() == tracks.size() && !ModMotion::steps(a).isEmpty(),
                    QString("「%1」缺少已配置执行步骤的动画轨道").arg(action["name"].toString()));
            controls.append(Obj{{"id", action["id"]},
                                {"name", action["name"]},
                                {"animation", resolved(a)},
                                {"zones", polygons(c, action["zones"].toArray())}});
        }
        if (!controls.isEmpty())
            activation.remove("solar");
    }
    Obj result{{"id", c["id"]}, {"name", c["name"]}, {"systems", systems}, {"activation", activation}};
    if (!animation.isEmpty())
        result["duration"] = animation.value("duration");
    if (c.contains("attachments") || docks.size() > 1) {
        Arr snaps = polygon(c, c["attachments"]["snaps"].toArray()), edges;
        for (QJsonValue v : c["attachments"]["edges"].toArray()) {
            const auto edge = segment(project, c, v.toObject());
            if (!edge.isEmpty())
                edges.append(edge);
        }
        for (int i = 1; i < docks.size(); ++i) {
            const auto f = docks.at(i);
            const auto mid = (xy(f["start"].toObject()) + xy(f["end"].toObject())) * .5;
            if (std::any_of(snaps.begin(), snaps.end(),
                            [mid](QJsonValue v) { return QLineF(mid, xy(v.toObject())).length() <= .001; }))
                continue;
            require(snaps.size() < 128, "安装附加对接口需要可用的吸附点");
            snaps.append(point(mid));
        }
        result["attachments"] = Obj{{"edges", edges}, {"snaps", snaps}};
    }
    QJsonValue foreground = sort.isUndefined() ? gantryParts : front;
    if (!sort.isUndefined() && !front.isArray()) {
        Arr list;
        for (QJsonValue part : parts)
            list.append(part["id"]);
        foreground = list;
    }
    const auto art = artwork(project, density, owners, animation, controls,
                             modules["engine"]["gimbalPoints"].toArray(), foreground);
    require(!systems.contains("fairing") || (art.contains("fairingArtwork") && art["body"].isNull() &&
                                             !art.contains("foregroundArtwork") &&
                                             art["tracks"].toArray().isEmpty() && modules.size() == 1),
            "点击抛离需要独立的整流罩装配，请把罩内零件和其他游戏功能放在各自的装配中");
    merge(result, art);
    if (art.contains("foregroundArtwork") && (!sort.isUndefined() || gantry))
        result["foregroundSort"] = sort.isUndefined() ? QJsonValue(80) : sort;
    if (allFront && modules.contains("separator"))
        result["bodySort"] = 2;
    if (geometry.contains("origin"))
        geometry["origin"] = worldPoint(c, geometry["origin"].toObject());
    if (geometry.contains("collision"))
        geometry["collision"] = polygon(c, geometry["collision"].toArray());
    if (geometry.contains("collisionPieces"))
        geometry["collisionPieces"] = polygons(c, geometry["collisionPieces"].toArray());
    if (!contact.isEmpty())
        geometry["recoveryContact"] = contactFor(c, contact, animation, controls);
    merge(result, geometry);
    Arr output{result};
    for (int i = 1; i < docks.size(); ++i)
        output.append(auxiliary(c, docks.at(i).toObject(), i + 1, density));
    return output;
}
} // namespace

Obj componentProject(const Obj &source, const QString &componentId, bool includeSolarFamily)
{
    const Arr components = source["components"].toArray();
    IdSet members, chosen, animated, assigned;
    Obj root;
    for (QJsonValue item : components) {
        assigned.unite(ids(item["memberIds"].toArray()));
        if (item["id"] == componentId)
            root = item.toObject();
    }
    if (!componentId.isEmpty() && root.isEmpty())
        return {};
    Arr family;
    if (!root.isEmpty()) {
        chosen.insert(componentId);
        family.append(root);
        if (includeSolarFamily && root.value("gameModules")["solar"].isObject()) {
            IdSet tracks;
            for (QJsonValue v : source["animation"]["tracks"].toArray())
                tracks.insert(v["componentId"].toString());
            QMultiHash<QString, int> children;
            for (int i = 0; i < components.size(); ++i)
                children.insert(components.at(i)["parentId"].toString(), i);
            QStringList pending{componentId};
            IdSet visited{componentId};
            if (tracks.contains(componentId))
                animated.insert(componentId);
            for (int i = 0; i < pending.size(); ++i) {
                const QString parent = pending[i];
                auto list = children.values(parent);
                std::sort(list.begin(), list.end());
                for (int index : list) {
                    const auto item = components.at(index);
                    const QString key = item["id"].toString();
                    if (visited.contains(key))
                        continue;
                    visited.insert(key);
                    pending.append(key);
                    if (!tracks.contains(key) && !animated.contains(parent))
                        continue;
                    animated.insert(key);
                    chosen.insert(key);
                    family.append(item);
                }
            }
        }
    }
    Arr parts, groups, included;
    for (QJsonValue v : family) {
        auto item = v.toObject();
        item.remove("folderId");
        if (!chosen.contains(item["parentId"].toString()))
            item.remove("parentId");
        members.unite(ids(item["memberIds"].toArray()));
        included.append(item);
    }
    for (QJsonValue p : source["parts"].toArray()) {
        const QString key = p["id"].toString();
        if (componentId.isEmpty() && !assigned.contains(key))
            members.insert(key);
        if (members.contains(key))
            parts.append(p);
    }
    if (parts.isEmpty())
        return {};
    for (QJsonValue g : source["groups"].toArray())
        if (members.contains(g["memberIds"][0].toString()))
            groups.append(g);
    Obj out{{"version", source["version"]},
            {"name", root.value("name").toString(source["name"].toString())},
            {"parts", parts}};
    if (!included.isEmpty())
        out["components"] = included;
    if (!groups.isEmpty())
        out["groups"] = groups;
    if (source["customLayerOrder"].toBool())
        out["customLayerOrder"] = true;
    if (!source["decalsOnTop"].toBool(true))
        out["decalsOnTop"] = false;
    if (source.contains("symmetry"))
        out["symmetry"] = source["symmetry"];
    if (includeSolarFamily) {
        const auto animation = scoped(source["animation"].toObject(), chosen);
        if (!animation.isEmpty())
            out["animation"] = animation;
    }
    return out;
}

Obj partArtwork(const Obj &source, int index)
{
    const auto parts = source["parts"].toArray();
    if (index < 0 || index >= parts.size())
        return {};
    auto item = parts.at(index).toObject();
    item["x"] = 0;
    item["y"] = 0;
    item["rotation"] = 0;
    item.remove("mirror");
    item.remove("reflected");
    return {{"name", item.value("name")}, {"parts", Arr{item}}, {"resolvedInstances", true}};
}

Obj animationPack(const Obj &project, int density, bool includeBody, QString *error)
{
    if (error)
        error->clear();
    try {
        require(density > 0, "请选择有效的导出分辨率");
        const auto animation = resolved(ModMotion::effective(project));
        IdSet tracks;
        for (QJsonValue t : animation["tracks"].toArray())
            tracks.insert(t["componentId"].toString());
        Obj root;
        Owners parents, owners;
        for (QJsonValue c : project["components"].toArray()) {
            if (root.isEmpty() && c["parentId"].toString().isEmpty() && c["gameModules"]["solar"].isObject())
                root = c.toObject();
            parents[c["id"].toString()] = c["parentId"].toString();
        }
        for (auto i = parents.cbegin(); i != parents.cend(); ++i) {
            auto key = i.key();
            IdSet seen;
            while (!key.isEmpty() && !tracks.contains(key)) {
                require(!seen.contains(key), "装配层级出现循环");
                seen.insert(key);
                key = parents.value(key);
            }
            if (!key.isEmpty())
                owners[i.key()] = key;
        }
        Obj art = artwork(project, density, owners, animation, {}, {}, QJsonValue::Undefined, includeBody,
                          !root.isEmpty());
        require(!art.value("tracks").toArray().isEmpty(), "动画轨道缺少可导出的图形");
        art["name"] = project["name"];
        art["duration"] = animation["duration"];
        if (root.isEmpty()) {
            art["format"] = "sfs-solar-animation-v1";
            return art;
        }
        art["id"] = root["id"];
        const auto solar = root.value("gameModules")["solar"].toObject();
        art["activation"] = Obj{
            {"solar", activationFor(root, "solar", solar, axesFor(NativePartRenderer::instances(project)))}};
        return {{"format", "sfs-assembly-parts-v1"},
                {"name", project["name"]},
                {"pixelsPerMeter", art.value("pixelsPerMeter")},
                {"parts", Arr{art}}};
    } catch (const QString &message) {
        if (error)
            *error = message;
        return {};
    }
}

Obj build(const Obj &project, int density, const QString &selectedComponent, QString *error)
{
    if (error)
        error->clear();
    QString current;
    try {
        require(density > 0, "请选择有效的导出分辨率");
        QHash<QString, Obj> byId;
        QHash<QString, Arr> families;
        Owners roots, owners, membership;
        IdSet assigned, rootIds;
        QStringList order;
        Arr components = project["components"].toArray();
        for (QJsonValue v : components) {
            byId[v["id"].toString()] = v.toObject();
            assigned.unite(ids(v["memberIds"].toArray()));
        }
        for (QJsonValue t : project["animation"]["tracks"].toArray()) {
            QString key = t["componentId"].toString();
            Obj root = byId.value(key);
            IdSet seen;
            while (!root.isEmpty() && byId.contains(root.value("parentId").toString()) &&
                   !root.value("gameModules")["solar"].isObject()) {
                require(!seen.contains(id(root)), "装配层级出现循环");
                seen.insert(id(root));
                root = byId.value(root["parentId"].toString());
            }
            if (!root.isEmpty()) {
                roots[key] = id(root);
                rootIds.insert(id(root));
            }
        }
        auto add = [&](const QString &key, const Obj &item) {
            if (!families.contains(key))
                order.append(key);
            families[key].append(item);
            membership[id(item)] = key;
        };
        const auto recovery = project["recoveryCable"].toObject();
        for (QJsonValue v : components) {
            const auto item = v.toObject();
            QString key = id(item), at = key;
            IdSet seen;
            while (!at.isEmpty() && byId.contains(at) && !roots.contains(at)) {
                require(!seen.contains(at), "装配层级出现循环");
                seen.insert(at);
                at = byId.value(at)["parentId"].toString();
            }
            if (roots.contains(at))
                owners[key] = at;
            const bool cable = key == recovery["cableComponentId"].toString() &&
                               item["parentId"] == recovery["shipComponentId"] &&
                               byId.contains(item["parentId"].toString());
            const QString target = cable                   ? item["parentId"].toString()
                                   : rootIds.contains(key) ? key
                                                           : roots.value(at, key);
            add(target, item);
        }
        Arr loose;
        for (QJsonValue v : project["parts"].toArray())
            if (!assigned.contains(v["id"].toString()))
                loose.append(v["id"]);
        if (!loose.isEmpty()) {
            QString key = "editor-loose-artwork";
            while (byId.contains(key))
                key += "-";
            Obj c{{"id", key},
                  {"name", order.isEmpty() ? project["name"].toString() : QString("未编组零件")},
                  {"x", 0},
                  {"y", 0},
                  {"rotation", 0},
                  {"memberIds", loose}};
            c["symmetry"] = project["symmetry"];
            byId[key] = c;
            add(key, c);
        }
        const auto authored = ModMotion::effective(project);
        QString title = project["name"].toString();
        Arr parts;
        for (const auto &key : std::as_const(order)) {
            if (!selectedComponent.isEmpty() && key != membership.value(selectedComponent))
                continue;
            const auto family = families.value(key);
            if (std::none_of(family.begin(), family.end(),
                             [](QJsonValue v) { return !v["memberIds"].toArray().isEmpty(); }))
                continue;
            const auto c = byId.value(key);
            current = c["name"].toString();
            if (!selectedComponent.isEmpty())
                title = current;
            for (QJsonValue track : authored["tracks"].toArray()) {
                if (track["parentId"].isString() && membership.value(track["componentId"].toString()) == key)
                    require(membership.value(track["parentId"].toString()) == key,
                            "存在跨装配的父铰链，请把相关铰链移到同一个动画装配。");
            }
            for (QJsonValue part : assemble(project, c, family, owners, density))
                parts.append(part);
        }
        require(!parts.isEmpty(), "当前范围没有可打包的零件。");
        return {{"format", "sfs-assembly-parts-v1"},
                {"name", title},
                {"pixelsPerMeter", density},
                {"parts", parts}};
    } catch (const QString &message) {
        if (error)
            *error = current.isEmpty() ? message : QString("「%1」 %2").arg(current, message);
        return {};
    }
}

void write(QObject *context, const Obj &payload, const QString &destination, const QString &serial,
           std::function<void(const Obj &)> done)
{
    const auto fail = [&](const QString &message) { done({{"ok", false}, {"message", message}}); };
    if (payload.isEmpty() || (serial.isEmpty() && destination.isEmpty()) || serial.size() > 128)
        return fail("请先选择设备或导出路径。");
    const QString program = QCoreApplication::applicationDirPath() + "/SFS-Solar-Pack-Exporter.exe";
    if (!QFileInfo::exists(program))
        return fail("找不到随 Qt 编辑器部署的 SFS 零件包导出器。");
    const auto data = QJsonDocument(payload).toJson(QJsonDocument::Compact);
    if (data.size() > 48 * 1024 * 1024)
        return fail("动画和贴图文件过大，请降低导出分辨率。");
    auto work = std::make_shared<QTemporaryDir>();
    if (!work->isValid())
        return fail("无法创建零件包临时目录。");
    QFile input(work->filePath("input.json"));
    if (!input.open(QIODevice::WriteOnly) || input.write(data) != data.size() || !input.flush())
        return fail("无法写入零件包临时文件。");
    input.close();
    QString name = payload["name"].toString().trimmed().left(80);
    name.replace(QRegularExpression(QStringLiteral("[\\\\/:*?\"<>|]")), "_");
    name = (name.isEmpty() ? QString("SFS-MOD") : name) + "-Android.pack";
    const QString path =
        serial.isEmpty() ? QFileInfo(destination).absoluteFilePath() : work->filePath("output.pack");
    auto *process = new QProcess(context);
    auto finish = [work, done](const Obj &reply) { done(reply); };
    QObject::connect(process, &QProcess::finished, context,
                     [context, process, path, serial, name, finish](int code, QProcess::ExitStatus status) {
                         const bool ok =
                             code == 0 && status == QProcess::NormalExit && QFileInfo(path).size() > 0;
                         const auto message = QString::fromUtf8(process->readAllStandardError()).trimmed();
                         const bool timeout = process->property("exportTimedOut").toBool();
                         process->deleteLater();
                         if (ok && !serial.isEmpty())
                             return installAdbPack(context, serial, path, name, finish);
                         finish({{"ok", ok},
                                 {"message", ok        ? QString("已导出 %1").arg(QFileInfo(path).fileName())
                                             : timeout ? QString("打包超时，请降低导出分辨率或分装配导出。")
                                             : message.isEmpty() ? QString("SFS 零件包导出失败。")
                                                                 : message}});
                     });
    QObject::connect(
        process, &QProcess::errorOccurred, context, [process, finish](QProcess::ProcessError error) {
            if (error != QProcess::FailedToStart)
                return;
            process->deleteLater();
            finish({{"ok", false}, {"message", "无法启动 SFS 导出器。\n" + process->errorString()}});
        });
    QTimer::singleShot(300000, process, [process] {
        if (process->state() != QProcess::NotRunning) {
            process->setProperty("exportTimedOut", true);
            process->kill();
        }
    });
#ifdef Q_OS_WIN
    process->setCreateProcessArgumentsModifier(
        [](QProcess::CreateProcessArguments *args) { args->flags |= 0x08000000; });
#endif
    process->setWorkingDirectory(work->path());
    process->start(program, {input.fileName(), path});
}
} // namespace NativePack
