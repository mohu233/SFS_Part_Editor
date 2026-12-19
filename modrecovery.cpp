#include "modrecovery.h"
#include "modmotion.h"
#include "nativepartrenderer.h"
#include "nativepartproject.h"
#include <QtWidgets>
#include <array>
#include <algorithm>
#include <cmath>

namespace ModRecovery {
using Obj = QJsonObject;
using Arr = QJsonArray;
using P = QPointF;
using Pair = std::array<P, 2>;
namespace {

constexpr double dt = 1. / 120, eps = 1e-8;
double length(P a) { return std::hypot(a.x(), a.y()); }
double cross(P a, P b) { return a.x() * b.y() - a.y() * b.x(); }
double dot(P a, P b) { return QPointF::dotProduct(a, b); }
double tidy(double n) { return std::floor(n * 1e4 + .5) / 1e4; }
P xy(const Obj &o) { return {o["x"].toDouble(), o["y"].toDouble()}; }
Obj coord(P p) { return {{"x", tidy(p.x())}, {"y", tidy(p.y())}}; }
QString uid() { return QUuid::createUuid().toString(QUuid::WithoutBraces); }
struct Site {
    Pair anchors = {P(-8, 20), P(8, 20)}, hooks = {P(-3, 3), P(3, 3)};
    double keel = 6, deck = 0;
    QRectF bounds;
    QSet<QString> stageParts, shipParts, hookParts;
    QTransform toShip, deployed;
    P stageCenter;
    QString error;
};
struct Trial {
    Site site;
    Obj settings;
    P pos, velocity;
    double angle = 0, omega = 0, inertia = 1, rest = 0, tension = 0, extension = 0, elapsed = 0, phaseTime = 0,
           stable = 0;
    Pair tips;
    QList<int> caught;
    QString phase = "approach", reason;
    bool armed = true;
    double ropeY(double x) const
    {
        const auto a = site.anchors[0], b = site.anchors[1];
        return a.y() + (b.y() - a.y()) * std::clamp((x - a.x()) / (b.x() - a.x()), 0., 1.);
    }
    void update()
    {
        QTransform m;
        m.translate(pos.x(), pos.y());
        m.rotateRadians(angle);
        for (int i = 0; i < 2; ++i)
            tips[i] = m.map(site.hooks[i]);
    }
    QList<P> rope(Pair points) const
    {
        QList<P> v{site.anchors[0]};
        for (int i : caught)
            v << points[i];
        v << site.anchors[1];
        return v;
    }
    void change(QString p)
    {
        if (phase != p) {
            phase = p;
            phaseTime = 0;
        }
    }
    void finish(QString p, QString why)
    {
        change(p);
        reason = why;
        caught.clear();
        extension = tension = 0;
    }
    void reset(Site geometry, Obj tuning, double speed, double offset, double tilt, bool ready)
    {
        *this = Trial{};
        site = geometry;
        settings = tuning;
        angle = qDegreesToRadians(tilt);
        armed = ready;
        rest = length(site.anchors[1] - site.anchors[0]);
        const double ymax = std::max(std::abs(site.hooks[0].y()), std::abs(site.hooks[1].y()));
        inertia = std::max(.5, (site.keel * site.keel + ymax * ymax) / 3);
        pos.setX((site.anchors[0].x() + site.anchors[1].x()) * .5 + offset);
        velocity.setY(-speed);
        update();
        pos.setY(std::max(ropeY(tips[0].x()) - tips[0].y(), ropeY(tips[1].x()) - tips[1].y()) +
                 std::clamp(speed * .8, 3., 7.));
        update();
    }
    double depth() const
    {
        return site.keel * std::cos(angle) +
               .65 * std::max(std::abs(site.hooks[0].x()), std::abs(site.hooks[1].x())) *
                   std::abs(std::sin(angle));
    }
    void capture(Pair before)
    {
        double remaining = dt;
        while (armed && std::abs(angle) <= qDegreesToRadians(30.) && caught.size() < 2) {
            auto old = rope(before), now = rope(tips);
            int hook = -1, segment = -1;
            double best = 2, speed = 0;
            for (int j = 0; j < 2; ++j)
                if (!caught.contains(j))
                    for (int k = 0; k + 1 < old.size(); ++k) {
                        P span = old[k + 1] - old[k], off = before[j] - old[k], ds = now[k + 1] - now[k] - span,
                          dv = tips[j] - now[k] - off;
                        double a = cross(ds, dv), b = cross(span, dv) + cross(ds, off), c = cross(span, off), f,
                               derivative;
                        if (std::abs(a) <= eps * std::abs(b)) {
                            if (b >= 0)
                                continue;
                            f = -c / b;
                            derivative = b;
                        } else {
                            double disc = b * b - 4 * a * c;
                            if (disc <= 0)
                                continue;
                            derivative = -std::sqrt(disc);
                            f = b < 0 ? 2 * c / (-b - derivative) : (-b + derivative) / (2 * a);
                        }
                        if (f < -eps || f > 1 + eps)
                            continue;
                        f = std::clamp(f, 0., 1.);
                        auto hit = span + f * ds;
                        double l2 = dot(hit, hit);
                        if (l2 <= eps)
                            continue;
                        double along = dot(hit, off + f * dv) / l2;
                        if (along <= eps || along >= 1 - eps || f >= best)
                            continue;
                        best = f;
                        hook = j;
                        segment = k;
                        speed = -derivative / (std::sqrt(l2) * remaining);
                    }
            if (hook < 0)
                break;
            if (speed > settings["maxSpeed"].toDouble(10))
                return finish("overload", "capture-speed");
            caught.insert(segment, hook);
            best = std::min(best, 1. - 1e-6);
            for (int j = 0; j < 2; ++j)
                before[j] += best * (tips[j] - before[j]);
            remaining *= 1 - best;
        }
        if (caught.size() == 2)
            change("brake");
        else if (caught.size() == 1) {
            change("single");
            if (phaseTime >= .42)
                finish("missed", "single-hook");
        } else if (tips[0].y() < ropeY(tips[0].x()) - 1.2 && tips[1].y() < ropeY(tips[1].x()) - 1.2)
            finish("missed", armed ? "alignment" : "folded");
    }
    void step()
    {
        if (!reason.isEmpty())
            return;
        elapsed += dt;
        phaseTime += dt;
        auto before = tips;
        if (!caught.isEmpty()) {
            auto path = rope(tips);
            QList<P> directions;
            double len = 0, twist = 0;
            P pull;
            for (int i = 1; i < path.size(); ++i) {
                auto d = path[i] - path[i - 1];
                double l = length(d);
                len += l;
                directions << (l > eps ? d / l : P());
            }
            for (int i = 0; i < caught.size(); ++i) {
                const auto delta = directions[i + 1] - directions[i];
                pull += delta;
                twist += cross(tips[caught[i]] - pos, delta);
            }
            double payout = phase == "lower" ? settings["payoutSpeed"].toDouble(2) * std::clamp(pull.y(), 0., 2.) *
                                                   std::clamp((pos.y() - depth() - site.deck) / 3, .22, 1.)
                                             : 0;
            rest += payout * dt;
            extension = std::max(0., len - rest);
            if (extension > settings["maxExtension"].toDouble(4))
                return finish("overload", "extension");
            double rate = -dot(pull, velocity) - twist * omega - payout;
            tension = extension > 0 ? std::max(0., (settings["stiffness"].toDouble(120) * extension +
                                                    settings["damping"].toDouble(28) * rate) *
                                                       .5)
                                    : 0;
            velocity += (pull * tension - P(0, 9.81)) * dt;
            omega += tension * twist / inertia * dt;
        }
        pos += velocity * dt;
        angle += omega * dt;
        update();
        if (phase == "approach" || phase == "single")
            capture(before);
        if (!reason.isEmpty())
            return;
        if (pos.y() <= site.deck + depth()) {
            pos.setY(site.deck + depth());
            update();
            if (phase == "lower" && std::abs(velocity.y()) <= 2.5 && std::abs(angle) <= qDegreesToRadians(15.) &&
                pos.x() >= site.anchors[0].x() && pos.x() <= site.anchors[1].x()) {
                velocity = {};
                omega = 0;
                return finish("landed", "deck");
            }
            if (!caught.isEmpty())
                return finish("overload", "deck-impact");
            return finish("missed", armed ? "alignment" : "folded");
        }
        if (phase == "brake") {
            stable = std::abs(velocity.x()) < .4 && std::abs(velocity.y()) < .5 && std::abs(omega) < .12
                         ? stable + dt
                         : 0;
            if (phaseTime > .4 && stable >= .22)
                change("lower");
            else if (phaseTime > 14)
                finish("overload", "unstable");
        }
        if (elapsed > 90)
            finish("missed", "timeout");
    }
};

Obj named(Arr components, const QString &name)
{
    for (const auto &v : components)
        if (v.toObject()["name"] == name)
            return v.toObject();
    return {};
}
Obj byId(Arr parts, const QString &id)
{
    for (const auto &v : parts)
        if (v.toObject()["id"] == id)
            return v.toObject();
    return {};
}
Site geometry(const Obj &project)
{
    Site site;
    const auto cfg = project["recoveryCable"].toObject();
    auto components = project["components"].toArray(), parts = project["parts"].toArray();
    auto hook = byId(components, cfg["hookComponentId"].toString()),
         ship = byId(components, cfg["shipComponentId"].toString());
    const auto motion = ModMotion::resolve(ModMotion::effective(project));
    double end = 1;
    for (const auto &v : motion["tracks"].toArray()) {
        const auto track = v.toObject();
        const auto keys = track["keys"].toArray();
        if (track["componentId"] == hook.value("id") && !keys.isEmpty())
            end = keys.last().toObject()["t"].toDouble(1);
    }
    const auto frames = ModMotion::frames(motion, end);
    const auto hookId = hook["id"].toString();
    if (hook.isEmpty() || !frames.contains(hookId) || !frames.value(hookId).visible) {
        site.error = "请先为抓钩设置可见的展开动画。";
        return site;
    }
    QSet<QString> stage, hooks{hookId};
    for (const auto &id : cfg["stageComponentIds"].toArray())
        stage.insert(id.toString());
    auto expand = [&](QSet<QString> &ids) {
        bool added = true;
        while (added) {
            added = false;
            for (auto v : components) {
                auto c = v.toObject();
                if (ids.contains(c["parentId"].toString()) && !ids.contains(c["id"].toString())) {
                    ids.insert(c["id"].toString());
                    added = true;
                }
            }
        }
        QSet<QString> members;
        for (const auto &v : components)
            if (ids.contains(v.toObject()["id"].toString()))
                for (const auto &id : v.toObject()["memberIds"].toArray())
                    members.insert(id.toString());
        return members;
    };
    auto hookParts = expand(hooks), all = expand(stage);
    const auto instances = NativePartRenderer::instances(project);
    for (const auto &v : instances) {
        const auto part = v.toObject();
        const QString id = part["id"].toString();
        if (all.contains(id) && !hookParts.contains(id))
            site.bounds = site.bounds.united(NativePartRenderer::worldContour(part).boundingRect());
    }
    if (site.bounds.isEmpty()) {
        site.error = "回收预览需要芯级轮廓。";
        return site;
    }
    const P center(xy(hook).x(), site.bounds.center().y());
    site.keel = tidy(site.bounds.height() / 2);
    const auto transform = frames.value(hookId).transform();
    site.stageParts = all;
    site.hookParts = hookParts;
    site.stageCenter = center;
    site.deployed = transform;
    for (int side = 0; side < 2; ++side) {
        QList<QPair<P, P>> candidates;
        double top = -1e9;
        for (const auto &v : instances) {
            const auto part = v.toObject();
            const QString id = part["id"].toString();
            if (!hookParts.contains(id) || !all.contains(id))
                continue;
            const auto mirror = ModMotion::mirror(part);
            const auto pose = mirror * transform * mirror;
            for (const auto &actual : NativePartRenderer::worldContour(part)) {
                if ((actual.x() - center.x()) * (side ? 1 : -1) <= 0)
                    continue;
                top = std::max(top, actual.y());
                candidates.append(qMakePair(actual, pose.map(actual)));
            }
        }
        if (candidates.isEmpty()) {
            site.error = "回收预览需要左右两侧的抓钩。";
            return site;
        }
        QPolygonF edge;
        for (const auto &pair : candidates)
            if (pair.first.y() >= top - .25)
                edge << pair.second;
        site.hooks[side] = xy(coord(edge.boundingRect().center() - center));
    }
    if (site.hooks[0].x() > site.hooks[1].x())
        std::swap(site.hooks[0], site.hooks[1]);
    if (site.hooks[0].x() + center.x() >= site.bounds.left() ||
        site.hooks[1].x() + center.x() <= site.bounds.right()) {
        site.error = "展开后的两个抓钩需要伸出箭体两侧。";
        return site;
    }
    double span = std::max(13., std::ceil(std::max(std::abs(site.hooks[0].x()), std::abs(site.hooks[1].x())) + 4));
    double h = tidy(std::max(site.hooks[0].y(), site.hooks[1].y()) + site.keel + 7);
    site.anchors = {P(-span, h), P(span, h)};
    if (!ship.isEmpty()) {
        auto anchors = cfg["anchorPartIds"].toArray();
        auto deck = byId(parts, cfg["deckPartId"].toString());
        QSet<QString> shipTree{ship["id"].toString()};
        const auto shipParts = expand(shipTree);
        const auto cable = byId(components, cfg["cableComponentId"].toString());
        const auto cableParts = cable["memberIds"].toArray();
        const auto rope = cfg["ropePartId"];
        if (anchors.size() != 2 || deck.isEmpty() || !shipParts.contains(cfg["deckPartId"].toString()) ||
            !shipTree.contains(cfg["cableComponentId"].toString()) || !cableParts.contains(rope) ||
            byId(parts, rope.toString()).isEmpty() || !cableParts.contains(anchors.at(0)) ||
            !cableParts.contains(anchors.at(1))) {
            site.error = "回收船缺少甲板或锚点。";
            return site;
        }
        QTransform local;
        local.rotate(-ship["rotation"].toDouble());
        local.translate(-xy(ship).x(), -xy(ship).y());
        site.toShip = local;
        site.shipParts = shipParts;
        site.shipParts.remove(rope.toString());
        for (int i = 0; i < 2; ++i) {
            auto pt = byId(parts, anchors.at(i).toString());
            if (pt.isEmpty()) {
                site.error = "缺少锚点。";
                return site;
            }
            site.anchors[i] = xy(coord(local.map(NativePartRenderer::worldContour(pt)).boundingRect().center()));
        }
        if (site.anchors[0].x() > site.anchors[1].x())
            std::swap(site.anchors[0], site.anchors[1]);
        site.deck = tidy(local.map(NativePartRenderer::worldContour(deck)).boundingRect().bottom());
        if (site.anchors[1].x() - site.anchors[0].x() < .5 || site.hooks[1].x() - site.hooks[0].x() < .1 ||
            std::min(site.anchors[0].y() - site.hooks[0].y(), site.anchors[1].y() - site.hooks[1].y()) <=
                site.deck + site.keel)
            site.error = "锚点、钩尖或甲板间距不足。";
    }
    return site;
}

QString install(Obj &project)
{
    auto parts = project["parts"].toArray(), components = project["components"].toArray();
    const auto previous = project.value("recoveryCable").toObject();
    const auto priorShip = byId(components, previous["shipComponentId"].toString());
    const auto priorCable = byId(components, previous["cableComponentId"].toString());
    const bool upgrading = !priorShip.isEmpty(), keepCable = !priorCable.isEmpty();
    if (upgrading && previous["artworkVersion"].toInt() == 2)
        return geometry(project).error;
    if (keepCable) {
        auto required = previous["anchorPartIds"].toArray();
        required.append(previous["ropePartId"]);
        if (required.size() != 3)
            return "已有拦阻索缺少索体或锚点零件。";
        for (auto id : std::as_const(required))
            if (!priorCable["memberIds"].toArray().contains(id) || byId(parts, id.toString()).isEmpty())
                return "已有拦阻索缺少索体或锚点零件。";
    }
    Obj cfg = previous;
    if (!upgrading) {
        const auto control = named(components, "回收控制"), core = named(components, "芯级");
        Obj hook, engine;
        for (const auto &v : std::as_const(components)) {
            const auto c = v.toObject();
            if (c["name"] == "发动机" && (engine.isEmpty() || xy(c).y() < xy(engine).y()))
                engine = c;
            if (c["name"] == "抓钩" && hook.isEmpty()) {
                QString parent = c["parentId"].toString();
                QSet<QString> seen;
                while (!parent.isEmpty() && !seen.contains(parent)) {
                    if (parent == control["id"].toString()) {
                        hook = c;
                        break;
                    }
                    seen.insert(parent);
                    parent = byId(components, parent)["parentId"].toString();
                }
            }
        }
        if (control.isEmpty() || core.isEmpty() || hook.isEmpty())
            return "当前项目需要回收控制、其下的抓钩，以及芯级装配。";
        Arr stages{control["id"], core["id"]};
        if (!engine.isEmpty())
            stages.append(engine["id"]);
        cfg = Obj{{"version", 1}, {"hookComponentId", hook["id"]}, {"stageComponentIds", stages}};
        cfg["tuning"] = previous.contains("tuning") ? previous["tuning"].toObject()
                                                    : Obj{{"stiffness", 120},
                                                          {"damping", 28},
                                                          {"maxExtension", 4},
                                                          {"maxSpeed", 10},
                                                          {"payoutSpeed", 2}};
    }
    cfg["artworkVersion"] = 2;
    Obj candidate = project;
    candidate["recoveryCable"] = cfg;
    auto site = geometry(candidate);
    if (!site.error.isEmpty())
        return site.error;
    const double a = site.anchors[0].x(), b = site.anchors[1].x(), port = a - 7.2, starboard = b + 13.6,
                 roof = std::max(site.anchors[0].y(), site.anchors[1].y()) - site.deck + 1.25;
    double x0 = site.bounds.right() - port + 4.5;
    if (x0 + starboard > 200)
        x0 = site.bounds.left() - starboard - 4.5;
    auto origin = upgrading ? xy(priorShip) : keepCable ? xy(priorCable) : P(x0, site.bounds.top());
    const double rotation = (upgrading ? priorShip : priorCable)["rotation"].toDouble();
    const double oldSpan =
        std::max(13., std::ceil(std::max(std::abs(site.hooks[0].x()), std::abs(site.hooks[1].x())) + 4));
    if (upgrading && std::abs(rotation) < .0001 &&
        std::abs(origin.x() - site.bounds.right() - oldSpan - 7.8) < .001)
        origin.setX(tidy(std::max(origin.x(), site.bounds.right() - a + 8.7)));
    const double shift = upgrading ? origin.x() - xy(priorShip).x() : 0;
    QTransform boat;
    boat.translate(origin.x(), origin.y());
    boat.rotate(rotation);
    boat.translate(0, site.deck);
    Arr saved, preserved;
    int insertion = -1;
    if (upgrading) {
        const QSet<QString> replaceable{"船体",     "船体标线", "甲板着陆标线", "左侧支架",
                                        "右侧支架", "左侧支座", "右侧支座"};
        auto members = priorShip["memberIds"].toArray();
        QSet<QString> replaced;
        for (const auto &v : std::as_const(parts)) {
            auto p = v.toObject();
            if (members.contains(p["id"]) &&
                (p["id"] == cfg["deckPartId"] || replaceable.contains(p["name"].toString()))) {
                if (insertion < 0)
                    insertion = saved.size();
                replaced.insert(p["id"].toString());
                continue;
            }
            if (shift && (p["id"] == cfg["ropePartId"] || cfg["anchorPartIds"].toArray().contains(p["id"])))
                p["x"] = tidy(xy(p).x() + shift);
            saved.append(p);
        }
        for (const auto &v : std::as_const(members))
            if (!replaced.contains(v.toString()))
                preserved.append(v);
        parts = {};
    }
    if (std::abs(origin.x()) > 200 || std::abs(origin.y()) > 200 || roof > 200 || starboard - port > 200)
        return "画布没有容纳回收船和支架的空间。";
    Arr base, cables, anchorIds;
    auto rectangle = [](double l, double bot, double r, double t) {
        return QPolygonF{P(l, bot), P(l, t), P(r, t), P(r, bot)};
    };
    auto beam = [](double x, double y, double ex, double ey, double w) {
        P l(x, y), r(ex, ey), off = P(y - ey, ex - x) * w / (2 * length(r - l));
        return QPolygonF{l + off, r + off, r - off, l - off};
    };
    const auto seed = NativePartProject::makeDefault()["parts"].toArray().first().toObject();
    auto add = [&](QString name, QString color, QPolygonF shape, bool front = false) {
        auto rect = shape.boundingRect();
        auto center = rect.center();
        auto id = upgrading && name == "回收甲板" ? previous["deckPartId"].toString() : uid();
        Obj plate = seed, mat = seed["material"].toObject();
        mat["color"] = "Color_White";
        mat["shape"] = "Flat";
        mat["shadow"] = "none";
        mat["tint"] = color;
        plate["material"] = mat;
        plate["kind"] = "panel";
        plate["id"] = id;
        plate["name"] = name;
        plate["rotation"] = rotation;
        plate["x"] = tidy(boat.map(center).x());
        plate["y"] = tidy(boat.map(center).y());
        if (front)
            plate["front"] = true;
        plate["profile"] = Arr{Obj{{"id", uid()}, {"width", tidy(rect.width())}, {"y", 0}},
                               Obj{{"id", uid()}, {"width", tidy(rect.width())}, {"y", tidy(rect.height())}}};
        Arr vertices;
        for (P pt : shape) {
            auto vertex = coord(pt - center);
            vertex["id"] = uid();
            vertex["feather"] = 0;
            vertices.append(vertex);
        }
        plate["vertices"] = vertices;
        parts.append(plate);
        (front ? cables : base).append(id);
        return id;
    };
    auto box = [&](QString name, QString color, double l, double bot, double r, double top) {
        return add(name, color, rectangle(l, bot, r, top));
    };
    const QString steel = "#222d36", steelEdge = "#4d626d", rearSteel = "#344854", deckWhite = "#dae2e1",
                  navy = "#1b3d59", red = "#b6492f";
    for (int side = 0; side < 2; ++side) {
        const double x = side ? b + 1.8 : a + 2.9;
        const QString label = side ? "后排右" : "后排左";
        box(label + "塔柱", rearSteel, x - .44, .25, x + .44, roof - .9);
        box(label + "塔柱边梁", steelEdge, x - .43, .25, x - .29, roof - .9);
    }
    add("后框交叉拉索一", steelEdge, beam(a + 3, .8, b + 1.75, roof - 2.6, .18));
    add("后框交叉拉索二", steelEdge, beam(b + 1.75, .8, a + 3, roof - 2.6, .18));
    add("后框中段横撑", rearSteel, beam(a + 2.7, 3.1, b + 1.8, 3.1, .30));

    add("蓝色船体", navy,
        {{port, -.28},
         {port + 2.1, -3.65},
         {starboard - 3.5, -4.15},
         {starboard - 1.1, -3.15},
         {starboard, -.28}});
    add("船壳侧面高光", "#295779",
        {{port + 1.0, -1.1}, {port + 2.2, -2.26}, {starboard - 1.65, -2.64}, {starboard - .6, -1.52}});
    add("左舷红色浮体", red,
        {{port + .35, -.84}, {port + 1.18, -3.02}, {a + 4.2, -3.28}, {a + 4.95, -1.8}, {a + 4.7, -.88}});
    add("右舷红色浮体", red,
        {{b - 5.6, -1.15}, {b - 5.3, -3.35}, {b + 3.85, -3.65}, {b + 4.6, -2.71}, {b + 4.6, -1.24}});
    add("左浮体外沿", "#cf7753", beam(port + .55, -1.02, a + 4.7, -1.05, .21));
    add("右浮体外沿", "#cf7753", beam(b - 5.55, -1.34, b + 4.55, -1.42, .21));
    const auto deck = add("回收甲板", deckWhite, rectangle(port, -.42, starboard, 0));

    box("左工作甲板", "#eef1e7", port + .2, -.14, a - 1.12, .24);
    box("回收平台黑色围板", steel, a - 1.45, .02, b + 1.4, .72);
    box("回收平台围板饰条", steelEdge, a - 1.48, .56, b + 1.39, .76);
    box("回收甲板着陆标线", "#ecbf63", (a + b) / 2 - 2.8, -.17, (a + b) / 2 + 2.8, -.03);

    box("驾驶舱底座", "#214e73", b + 2.85, -.18, starboard - .65, 2.37);
    box("驾驶舱下层", deckWhite, b + 4.3, 2.12, starboard - 1.18, 4.55);
    box("驾驶舱红色腰线", red, b + 4.3, 2.5, starboard - 1.15, 3.08);
    add("驾驶舱上层", "#f0f2ea",
        {{b + 6, 4.54},
         {b + 6, 6.15},
         {starboard - 2.5, 6.15},
         {starboard - 1.92, 5.54},
         {starboard - 1.92, 4.54}});
    box("驾驶台全景窗", "#23465f", b + 6.12, 4.8, starboard - 2.05, 5.61);
    for (double x = b + 6.95; x < starboard - 2.35; x += 1.14) {
        box("驾驶台窗柱", "#a0b4bb", x, 4.8, x + .11, 5.6);
    }
    box("驾驶舱顶板", "#f7f6e9", b + 5.8, 5.95, starboard - 2.1, 6.27);
    box("蓝色设备舱", "#4c8fb6", b + .95, .97, b + 4.6, 2.15);
    box("驾驶台雷达桅杆", "#e5e9e7", b + 8.15, 6.2, b + 8.38, 8.38);
    box("驾驶台雷达横杆", "#d3ddd8", b + 7.65, 7.74, b + 8.92, 7.95);
    add("驾驶台桅杆斜撑", "#a7b9c2", beam(b + 7.17, 6.25, b + 8.25, 7.46, .15));

    // Both faces of the gantry and the open-sided tower lattice are separate editable panels.
    const double topLeft = a - 1.15, topRight = b + 1.15;
    add("塔顶后缘", steelEdge,
        {{topLeft, roof - .08},
         {topLeft + 2.65, roof + 1.3},
         {topRight + 2.25, roof + 1.3},
         {topRight, roof - .08}});
    add("塔顶右侧腹板", rearSteel,
        {{topRight, roof - 2.9}, {topRight, roof}, {topRight + 2.25, roof + 1.3}, {topRight + 2.25, roof - 1.65}});
    box("塔顶前横梁上弦", steel, topLeft, roof - .62, topRight, roof + .06);
    box("塔顶前横梁下弦", steel, topLeft, roof - 3.22, topRight, roof - 2.64);
    for (int index = 0; index < 9; index++) {
        const double x0 = topLeft + (topRight - topLeft) * index / 9;
        const double x1 = topLeft + (topRight - topLeft) * (index + 1) / 9;
        add("顶梁斜腹杆 " + QString::number(index + 1), rearSteel,
            beam(x0, roof - (index % 2 ? .55 : 2.83), x1, roof - (index % 2 ? 2.83 : .55), .22));
    }
    for (int j = 0; j < 2; ++j) {
        const QString side = j ? "右" : "左";
        const double x = j ? b : a;
        const double outer = side == "左" ? -.94 : .94;
        box(side + "塔柱外弦", steel, x + outer - .22, .38, x + outer + .22, roof - .19);
        box(side + "塔柱内弦", steel, x - outer - .23, .38, x - outer + .23, roof - .19);
        box(side + "塔柱边缘高光", steelEdge, x + outer - .22, .42, x + outer - .11, roof - .20);
        box(side + "塔柱底座", steel, x - 1.6, .29, x + 1.6, .98);
        for (int index = 0; index < 7; index++) {
            const double y0 = .86 + (roof - 1.3) * index / 7;
            const double y1 = .86 + (roof - 1.3) * (index + 1) / 7;
            box(side + "塔柱横腹杆 " + QString::number(index + 1), steel, x - .94, y0 - .11, x + .94, y0 + .11);
            add(side + "塔柱斜腹杆 " + QString::number(index + 1), rearSteel,
                beam(x + (index % 2 ? -.94 : .94), y0, x + (index % 2 ? .94 : -.94), y1, .24));
        }
    }

    QString rope = previous["ropePartId"].toString();
    if (!keepCable) {
        rope = add("拦阻索（静止）", "#d2b472",
                   beam(a, site.anchors[0].y() - site.deck, b, site.anchors[1].y() - site.deck, .11), true);
        for (P anchor : site.anchors)
            anchorIds.append(add(anchorIds.isEmpty() ? "左锚点" : "右锚点", "#98a6a6",
                                 rectangle(anchor.x() - .6, anchor.y() - site.deck - .42, anchor.x() + .6,
                                           anchor.y() - site.deck + .42),
                                 true));
    } else
        anchorIds = previous["anchorPartIds"].toArray();
    if (parts.size() + saved.size() > 2000)
        return "加装后超过项目的 2000 个零件上限。";
    if (upgrading) {
        if (insertion < 0)
            insertion = saved.size();
        for (const auto &v : std::as_const(parts))
            saved.insert(insertion++, v);
        parts = saved;
        for (const auto &v : std::as_const(preserved))
            base.append(v);
    }
    Obj ship = upgrading ? priorShip : coord(origin);
    if (!upgrading) {
        ship["id"] = uid();
        ship["name"] = "回收船";
        ship["rotation"] = rotation;
    }
    ship["x"] = tidy(origin.x());
    ship["memberIds"] = base;
    auto pack = priorShip["packGeometry"].toObject();
    if (!pack.contains("origin"))
        pack["origin"] = coord({});
    pack["collision"] = Arr{coord({port, site.deck}), coord({port + 2.1, site.deck - 3.65}),
                            coord({starboard - 3.5, site.deck - 4.15}), coord({starboard, site.deck})};
    ship["packGeometry"] = pack;
    Obj cable = keepCable ? priorCable : coord(origin);
    if (!keepCable) {
        cable["id"] = uid();
        cable["name"] = "弹性拦阻索";
        cable["rotation"] = rotation;
        cable["memberIds"] = cables;
    } else if (shift)
        cable["x"] = tidy(xy(cable).x() + shift);
    cable["parentId"] = ship["id"];
    auto upsert = [&components](const Obj &c) {
        for (int i = 0; i < components.size(); ++i)
            if (components.at(i).toObject()["id"] == c["id"]) {
                components.replace(i, c);
                return;
            }
        components.append(c);
    };
    upsert(ship);
    upsert(cable);
    cfg["deckPartId"] = deck;
    cfg["ropePartId"] = rope;
    cfg["anchorPartIds"] = anchorIds;
    cfg["shipComponentId"] = ship["id"];
    cfg["cableComponentId"] = cable["id"];
    project["components"] = components;
    project["parts"] = parts;
    project["recoveryCable"] = cfg;
    return {};
}
class RecoveryView : public QWidget {
    Obj shipArtwork;
    struct Layer {
        Obj scene;
        std::array<QTransform, 2> poses;
        std::array<bool, 2> visible;
    };
    QList<Layer> stage;
    QImage backdrop;
    QRectF shipBounds;

  public:
    Trial trial;
    explicit RecoveryView(const Obj &project, const Site &site, QWidget *parent = nullptr) : QWidget(parent)
    {
        setMinimumHeight(300);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
        setObjectName("recoveryArtwork");
        Arr boat;
        const auto motion = ModMotion::resolve(ModMotion::effective(project));
        const std::array<QHash<QString, ModMotion::Frame>, 2> frames = {ModMotion::frames(motion, 0),
                                                                        ModMotion::frames(motion, 1)};
        QHash<QString, QString> animated;
        QHash<QString, QString> hierarchy;
        for (const auto &v : project["components"].toArray()) {
            const auto c = v.toObject();
            const auto id = c["id"].toString();
            hierarchy[id] = c["parentId"].toString();
            for (const auto &n : c["memberIds"].toArray())
                animated[n.toString()] = id;
        }
        auto subset = [&](const Arr &parts) {
            Obj copy = project;
            copy["parts"] = parts;
            copy["resolvedInstances"] = true;
            return copy;
        };
        for (const auto &v : NativePartRenderer::instances(project)) {
            const auto part = v.toObject();
            const auto id = part["id"].toString();
            if (site.shipParts.contains(id)) {
                boat.append(part);
                continue;
            }
            if (!site.stageParts.contains(id))
                continue;
            auto owner = animated.value(id);
            QSet<QString> seen;
            while (!owner.isEmpty() && !frames[0].contains(owner) && !seen.contains(owner)) {
                seen.insert(owner);
                owner = hierarchy.value(owner);
            }
            const auto mirror = ModMotion::mirror(part);
            Layer layer;
            layer.scene = subset(Arr{part});
            for (int endpoint = 0; endpoint < 2; ++endpoint) {
                const auto f = frames[endpoint].value(owner);
                layer.poses[endpoint] = mirror * f.transform() * mirror;
                layer.visible[endpoint] = f.visible;
            }
            stage.append(layer);
        }
        shipArtwork = subset(boat);
        shipBounds = site.toShip.mapRect(NativePartRenderer::artworkBounds(shipArtwork));
    }
    void paintEvent(QPaintEvent *) override
    {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        const auto &s = trial.site;
        const double mid = shipBounds.center().x();
        const double high =
            std::max(std::max(s.anchors[0].y(), s.anchors[1].y()) + 2 * s.keel + 9, shipBounds.bottom());
        const double scale = std::max(.05, std::min((width() - 32) / std::max(1., shipBounds.width()),
                                                    (height() - 32) / std::max(1., high - shipBounds.top())));
        QTransform screen;
        screen.translate(width() * .5, height() - 16.);
        screen.scale(scale, -scale);
        screen.translate(-mid, -shipBounds.top());
        if (backdrop.size() != size()) {
            backdrop = QImage(size(), QImage::Format_ARGB32_Premultiplied);
            backdrop.fill(QColor("#101d2a"));
            QPainter fixed(&backdrop);
            fixed.setRenderHint(QPainter::Antialiasing);
            fixed.setTransform(s.toShip * screen);
            NativePartRenderer::paintArtwork(fixed, shipArtwork, scale);
        }
        p.drawImage(QPoint(), backdrop);
        p.setTransform(screen);
        p.setPen(QPen(QColor("#f8c86e"), 2 / scale));
        p.drawPolyline(QPolygonF(trial.rope(trial.tips)));
        p.translate(trial.pos);
        p.rotate(qRadiansToDegrees(trial.angle));
        p.translate(-s.stageCenter);
        int endpoint = trial.armed ? 1 : 0;
        for (const auto &layer : std::as_const(stage)) {
            if (!layer.visible[endpoint])
                continue;
            p.save();
            p.setTransform(layer.poses[endpoint], true);
            NativePartRenderer::paintArtwork(p, layer.scene, scale);
            p.restore();
        }
    }
};
} // namespace
Obj simulate(const Obj &tuning, double speed, double offset, double tilt, bool armed)
{
    Trial trial;
    trial.reset(Site{}, tuning, speed, offset, tilt, armed);
    while (trial.reason.isEmpty())
        trial.step();
    return {{"elapsed", trial.elapsed},
            {"phase", trial.phase},
            {"reason", trial.reason},
            {"x", trial.pos.x()},
            {"y", trial.pos.y()}};
}
void populate(QVBoxLayout *body, Obj &project, std::function<void()> changed, std::function<void()> refresh)
{
    auto *feedback = new QLabel;
    feedback->setWordWrap(true);
    body->addWidget(feedback);
    const auto cfg = project.value("recoveryCable").toObject();
    const bool installed =
        !byId(project.value("components").toArray(), cfg["shipComponentId"].toString()).isEmpty();
    if (!installed || cfg["artworkVersion"].toInt() != 2) {
        feedback->setText(
            "准备“回收控制”装配、带展开轨道的“抓钩”子装配和“芯级”后，可自动生成回收船、双锚点及弹性拦阻索。");
        auto *add = new QPushButton(installed ? "更新回收船外观" : "添加回收船和拦阻索");
        add->setObjectName("advancedRecoveryAdd");
        body->addWidget(add);
        QObject::connect(add, &QPushButton::clicked, add, [&project, feedback, changed, refresh] {
            QString error = install(project);
            if (!error.isEmpty()) {
                feedback->setText(error);
                return;
            }
            changed();
            refresh();
        });
        if (!installed)
            return;
    }
    const auto s = geometry(project);
    if (!s.error.isEmpty()) {
        feedback->setText(s.error);
        return;
    }
    auto *view = new RecoveryView(project, s);
    body->addWidget(view);
    auto *form = new QGridLayout;
    body->addLayout(form);
    int index = 0;
    auto spin = [&](QString name, QString key, double v, double lo, double hi) {
        auto *box = new QDoubleSpinBox;
        box->setObjectName("recovery_" + key);
        box->setRange(lo, hi);
        box->setDecimals(4);
        box->setValue(v);
        box->setSingleStep(.1);
        form->addWidget(new QLabel(name), index / 2, 2 * (index % 2));
        form->addWidget(box, index / 2, 2 * (index % 2) + 1);
        ++index;
        return box;
    };
    struct Setting {
        QString key, label;
        double def, lo, hi;
    };
    for (const auto &field : QList<Setting>{{"stiffness", "刚度", 120, .1, 2000},
                                            {"damping", "阻尼", 28, 0, 180},
                                            {"payoutSpeed", "放索速度", 2, .1, 12},
                                            {"maxExtension", "伸长上限", 4, .1, 300},
                                            {"maxSpeed", "捕获限速", 10, .1, 100}}) {
        auto *b = spin(field.label, field.key,
                       project["recoveryCable"].toObject()["tuning"].toObject()[field.key].toDouble(field.def),
                       field.lo, field.hi);
        QObject::connect(b, &QDoubleSpinBox::valueChanged, b, [&project, key = field.key, changed](double x) {
            auto cfg = project["recoveryCable"].toObject(), t = cfg["tuning"].toObject();
            t[key] = x;
            cfg["tuning"] = t;
            project["recoveryCable"] = cfg;
            changed();
        });
    }
    const double extent = std::ceil((s.anchors[1].x() - s.anchors[0].x()) * .65);
    auto *speed = spin("下降速度", "speed", 4, 1, 100), *offset = spin("横向偏移", "offset", 0, -extent, extent),
         *tilt = spin("倾斜角", "tilt", 0, -90, 90);
    auto *armed = new QCheckBox("抓钩已展开");
    speed->setSingleStep(.5);
    offset->setSingleStep(.25);
    armed->setObjectName("recoveryArmed");
    armed->setChecked(true);
    body->addWidget(armed);
    auto *timer = new QTimer(view);
    timer->setInterval(25);
    auto *scenarios = new QHBoxLayout;
    body->addLayout(scenarios);
    auto *controls = new QHBoxLayout;
    body->addLayout(controls);
    auto *play = new QPushButton("开始试验"), *reset = new QPushButton("重置");
    play->setObjectName("recoveryPlay");
    controls->addWidget(play);
    controls->addWidget(reset);
    auto draw = [view, feedback] {
        const auto &t = view->trial;
        static const QHash<QString, QString> labels = {{"approach", "下降接近"},
                                                       {"brake", "双钩捕获 · 缓冲"},
                                                       {"single", "单侧挂索"},
                                                       {"lower", "放索下降"},
                                                       {"deck", "已落到甲板"},
                                                       {"folded", "抓钩未展开"},
                                                       {"unstable", "未稳定，已释放"},
                                                       {"extension", "超出伸长限制"},
                                                       {"capture-speed", "超出捕获限速"},
                                                       {"single-hook", "单侧挂索，已释放"},
                                                       {"alignment", "偏离捕获范围"},
                                                       {"deck-impact", "触板速度过高"},
                                                       {"timeout", "捕获超时"}};
        feedback->setText(QString("%1  ·  %2 s  ·  竖向速度 %3 m/s  ·  伸长 %4 m  ·  张力 %5")
                              .arg(labels.value(t.reason.isEmpty() ? t.phase : t.reason))
                              .arg(t.elapsed, 0, 'f', 2)
                              .arg(t.velocity.y(), 0, 'f', 2)
                              .arg(t.extension, 0, 'f', 2)
                              .arg(t.tension, 0, 'f', 2));
        view->update();
    };
    auto initialize = [=, &project] {
        timer->stop();
        play->setText("开始试验");
        view->trial.reset(s, project["recoveryCable"].toObject()["tuning"].toObject(), speed->value(),
                          offset->value(), tilt->value(), armed->isChecked());
        draw();
    };
    for (int i = 0; i < form->count(); ++i)
        if (auto box = qobject_cast<QDoubleSpinBox *>(form->itemAt(i)->widget()))
            QObject::connect(box, &QDoubleSpinBox::valueChanged, view, initialize);
    QObject::connect(armed, &QCheckBox::toggled, view, initialize);
    QObject::connect(reset, &QPushButton::clicked, reset, initialize);
    QObject::connect(play, &QPushButton::clicked, play, [=] {
        if (timer->isActive()) {
            timer->stop();
            play->setText("继续");
            return;
        }
        if (view->trial.elapsed == 0 || !view->trial.reason.isEmpty())
            initialize();
        timer->start();
        play->setText("暂停");
    });
    QObject::connect(timer, &QTimer::timeout, view, [=] {
        for (int i = 0; i < 3; ++i)
            view->trial.step();
        draw();
        if (!view->trial.reason.isEmpty()) {
            timer->stop();
            play->setText("重试");
        }
    });
    for (const QString &name : QStringList{"居中", "偏左", "偏右", "超速", "未展开"}) {
        auto *b = new QPushButton(name);
        b->setObjectName("recoveryScenario_" + name);
        scenarios->addWidget(b);
        QObject::connect(b, &QPushButton::clicked, b, [=, &project] {
            const auto span = (s.anchors[1].x() - s.anchors[0].x()) / 2;
            double free = name == "偏左" ? span + s.hooks[0].x() : span - s.hooks[1].x();
            const double distance = std::max(0., std::min(span / 2, free - std::min(.5, span * .05)));
            offset->setValue((name == "偏左"   ? -1
                              : name == "偏右" ? 1
                                               : 0) *
                             std::floor(distance / offset->singleStep()) * offset->singleStep());
            speed->setValue(
                name == "超速"
                    ? std::max(14.,
                               project["recoveryCable"].toObject()["tuning"].toObject()["maxSpeed"].toDouble(10) +
                                   2)
                    : 4);
            tilt->setValue(0);
            armed->setChecked(name != "未展开");
            initialize();
        });
    }
    initialize();
}
} // namespace ModRecovery
