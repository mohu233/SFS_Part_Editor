#include "modmotion.h"
#include <QSet>
#include <QMap>
#include <QtMath>
#include <algorithm>
#include <cmath>
#include <functional>

namespace ModMotion {
using Obj = QJsonObject;
using Arr = QJsonArray;
namespace {
double number(const Obj &o, const QString &name, double fallback = 0) { return o.value(name).toDouble(fallback); }
double round4(double x) { return std::floor(x * 10000 + .5) / 10000; }
QPointF point(const Obj &o) { return {number(o, "x"), number(o, "y")}; }
double foldAngle(const Obj &key)
{
    return number(key, "foldAngle", qRadiansToDegrees(std::acos(std::clamp(number(key, "scaleX", 1), -1., 1.))));
}
QString angleField(const Obj &track) { return track["hingeType"] == "fold" ? "foldAngle" : "rotation"; }
QTransform rotate(double deg) { return QTransform().rotate(deg); }
QString cid(const Obj &track) { return track["componentId"].toString(); }
} // namespace

QTransform mirror(const QJsonObject &instance)
{
    if (!instance.value("reflected").toBool())
        return QTransform();
    const double a = qDegreesToRadians(instance.value("mirrorAngle").toDouble());
    const double c = std::cos(a), s = std::sin(a);
    const double d = instance.value("mirrorDistance").toDouble();
    return QTransform(1 - 2 * c * c, -2 * c * s, -2 * c * s, 1 - 2 * s * s, 2 * d * c, 2 * d * s);
}

QTransform Frame::transform() const
{
    return QTransform::fromTranslate(-pivot.x(), -pivot.y()) * basis *
           QTransform::fromTranslate(position.x(), position.y());
}

Obj newTrack(const Obj &component, const QString &type)
{
    Obj first{{"t", 0}, {"x", 0}, {"y", 0}, {"scaleX", 1}, {"rotation", 0}, {"visible", true}}, last = first;
    last["t"] = 1;
    Obj track{{"componentId", component["id"]},
              {"parentId", QJsonValue::Null},
              {"x", number(component, "x")},
              {"y", number(component, "y")},
              {"hingeType", type}};
    if (type == "rotate")
        first["rotation"] = 90;
    if (type == "fold") {
        first["foldAngle"] = 180;
        last["foldAngle"] = 0;
        track["axisAngle"] = 90;
    }
    if (type == "parallelogram") {
        last["rotation"] = 90;
        track["rectWidth"] = 1;
        track["rectHeight"] = 1;
        track["direction"] = 1;
        track["stretch"] = .2;
        track["extrusionSide"] = -1;
        track["axisAngle"] = 0;
        track["extrusion"] = 0;
    }
    track["keys"] = Arr{first, last};
    return track;
}

Obj effective(const Obj &project)
{
    auto animation = project["animation"].toObject();
    auto tracks = animation["tracks"].toArray();
    QHash<QString, QString> parent;
    QSet<QString> animated;
    for (const auto &entry : project["components"].toArray()) {
        const auto c = entry.toObject();
        parent.insert(c["id"].toString(), c["parentId"].toString());
    }
    for (const auto &v : std::as_const(tracks))
        animated.insert(cid(v.toObject()));
    for (int i = 0; i < tracks.size(); ++i) {
        auto tr = tracks.at(i).toObject();
        if (tr["parentId"].isString() || tr["fixedToBody"].toBool())
            continue;
        QSet<QString> seen;
        QString p = parent.value(cid(tr));
        while (!p.isEmpty() && !seen.contains(p)) {
            if (animated.contains(p)) {
                tr["parentId"] = p;
                tracks.replace(i, tr);
                break;
            }
            seen.insert(p);
            p = parent.value(p);
        }
    }
    if (!tracks.isEmpty())
        animation["tracks"] = tracks;
    return animation;
}

Obj sample(const Obj &track, double time)
{
    const auto keys = track["keys"].toArray();
    if (keys.isEmpty())
        return {};
    const double t = std::isfinite(time) ? std::clamp(time, 0., 1.) : 0;
    int r = 0;
    while (r < keys.size() && number(keys.at(r).toObject(), "t") <= t)
        ++r;
    const auto a = keys.at(std::max(0, r - 1)).toObject(),
               b = keys.at(std::min<int>(r, keys.size() - 1)).toObject();
    const double span = number(b, "t") - number(a, "t"), f = span > 0 ? (t - number(a, "t")) / span : 0;
    Obj out{{"t", t}, {"visible", a["visible"].toBool(true)}};
    for (const auto k : {"x", "y", "rotation", "scaleX"}) {
        const double fallback = QLatin1StringView(k) == "scaleX" ? 1 : 0;
        const auto x = number(a, k, fallback);
        out[k] = x + f * (number(b, k, fallback) - x);
    }
    if (track["hingeType"] == "fold" || a.contains("foldAngle") || b.contains("foldAngle"))
        out["foldAngle"] = foldAngle(a) + f * (foldAngle(b) - foldAngle(a));
    return out;
}

Arr steps(const Obj &animation)
{
    if (animation.contains("sequence"))
        return animation["sequence"].toObject()["steps"].toArray();
    const auto tracks = animation["tracks"].toArray();
    Arr result;
    if (tracks.isEmpty())
        return result;
    const int n = tracks.size(),
              total = std::max(1000 * n, qRound(10000 * std::clamp(number(animation, "duration", 2), .1, 60.)));
    for (int i = 0; i < n; ++i) {
        const auto track = tracks[i].toObject();
        const auto field = angleField(track);
        result.append(Obj{{"id", "auto-track:" + cid(track)},
                          {"componentId", cid(track)},
                          {"mode", "track"},
                          {"duration", (total / n + (i < total % n)) / 10000.},
                          {"fromAngle", sample(track, 0).value(field)},
                          {"toAngle", sample(track, 1).value(field)}});
    }
    return result;
}

Obj resolve(const Obj &animation, QString *error)
{
    if (error)
        error->clear();
    auto fail = [&](const QString &why) {
        if (error)
            *error = why;
        return Obj{};
    };
    const auto tracks = animation["tracks"].toArray();
    if (tracks.isEmpty())
        return animation;
    QHash<QString, Obj> byId;
    for (const auto &v : tracks) {
        const auto track = v.toObject();
        const auto id = cid(track);
        if (id.isEmpty() || byId.contains(id) || track["keys"].toArray().isEmpty())
            return fail("轨道缺少关键帧或装配重复。");
        byId.insert(id, track);
    }
    for (auto it = byId.cbegin(); it != byId.cend(); ++it) {
        QSet<QString> seen;
        for (QString p = it.key(); !p.isEmpty(); p = byId.value(p)["parentId"].toString()) {
            if (!byId.contains(p) || seen.contains(p))
                return fail("父铰链不存在或形成循环。");
            seen.insert(p);
        }
    }
    struct Timed {
        Obj step;
        int start, end;
    };
    QHash<QString, QList<Timed>> groups;
    QSet<QString> ids, simultaneous;
    int start = 0, total = 0;
    const auto sequence = steps(animation);
    if (sequence.size() > 64)
        return fail("动作顺序最多 64 步。");
    for (const auto &v : sequence) {
        auto s = v.toObject();
        const auto id = cid(s), stepId = s["id"].toString(), mode = s["mode"].toString("angle");
        if (!byId.contains(id) || stepId.trimmed().isEmpty() || ids.contains(stepId))
            return fail("动作标识重复或缺少铰链。");
        ids.insert(stepId);
        if (!s["withPrevious"].toBool()) {
            start = total;
            simultaneous.clear();
        }
        if (simultaneous.contains(id))
            return fail("同一铰链在同一时刻只能执行一个动作。");
        simultaneous.insert(id);
        if (mode != "track" && mode != "move" && mode != "angle")
            return fail("动作模式无效。");
        if (!groups[id].isEmpty() && (mode == "track" || groups[id].first().step["mode"] == "track"))
            return fail("使用原关键帧的铰链只能有一个步骤。");
        if (number(s, "duration") < .1 || number(s, "duration") > 60)
            return fail("动作时长应为 0.1 至 60 秒。");
        const int end = start + qRound(10000 * number(s, "duration"));
        total = std::max(total, end);
        if (total > 600000)
            return fail("动作总时长不能超过 60 秒。");
        if (mode == "angle") {
            const auto kind = byId.value(id)["hingeType"].toString();
            const double lo = (kind == "fold" || kind == "parallelogram") ? 0 : -360,
                         hi = kind == "fold"            ? 180
                              : kind == "parallelogram" ? 90
                                                        : 360;
            for (const auto field : {"fromAngle", "toAngle"})
                if (!s[field].isDouble() || number(s, field) < lo || number(s, field) > hi)
                    return fail("动作角度超出铰链范围。");
        }
        groups[id].append({s, start, end});
    }
    Arr result;
    for (const auto &v : tracks) {
        auto track = v.toObject();
        const auto plan = groups.value(cid(track));
        const auto original = track["keys"].toArray();
        QMap<double, Obj> poses;
        auto pose = sample(track, 1);
        if (plan.isEmpty()) {
            poses[0] = pose;
            poses[1] = pose;
        } else if (plan.first().step["mode"] == "track") {
            const auto &entry = plan.first();
            poses[0] = poses[entry.start / double(total)] = sample(track, 0);
            for (const auto &raw : original) {
                auto k = raw.toObject();
                poses[(entry.start + (entry.end - entry.start) * number(k, "t")) / total] = k;
            }
            poses[entry.end / double(total)] = poses[1] = pose;
        } else {
            const QString angle = angleField(track);
            for (const auto &e : plan)
                if (e.step["mode"] != "move") {
                    pose[angle] = e.step["fromAngle"];
                    break;
                }
            for (const auto &e : plan)
                if (e.step["mode"] == "move") {
                    if (e.step.contains("fromX")) {
                        pose["x"] = e.step["fromX"];
                        pose["y"] = e.step["fromY"];
                    }
                    break;
                }
            poses[0] = pose;
            for (const auto &e : plan) {
                auto s = e.step;
                if (s["mode"] == "move") {
                    const bool absolute = s.contains("fromX");
                    const double x = number(s, "fromX", number(pose, "x")),
                                 y = number(s, "fromY", number(pose, "y"));
                    const double tx = absolute ? number(s, "toX") : round4(x + number(s, "dx"));
                    const double ty = absolute ? number(s, "toY") : round4(y + number(s, "dy"));
                    if ((x == tx && y == ty) ||
                        std::max({std::abs(x), std::abs(y), std::abs(tx), std::abs(ty)}) > 200)
                        return fail("移动起止位置相同或累计偏移超过 200 米。");
                    if (e.start > 0 && (x != number(pose, "x") || y != number(pose, "y")))
                        poses[(e.start - 1) / double(total)] = pose;
                    pose["x"] = x;
                    pose["y"] = y;
                    poses[e.start / double(total)] = pose;
                    pose["x"] = tx;
                    pose["y"] = ty;
                } else {
                    poses[e.start / double(total)] = pose;
                    pose[angle] = s["toAngle"];
                }
                poses[e.end / double(total)] = pose;
            }
            poses[1] = pose;
        }
        Arr keys;
        for (auto it = poses.cbegin(); it != poses.cend(); ++it) {
            auto k = it.value();
            k["t"] = it.key();
            keys.append(k);
        }
        track["keys"] = keys;
        result.append(track);
    }
    return Obj{{"duration", total ? total / 10000. : number(animation, "duration", 2)}, {"tracks", result}};
}

QHash<QString, Frame> frames(const Obj &resolved, double t)
{
    QHash<QString, Obj> tracks;
    for (const auto &v : resolved["tracks"].toArray())
        tracks.insert(cid(v.toObject()), v.toObject());
    QHash<QString, Frame> memo;
    QSet<QString> active;
    std::function<Frame(QString)> visit = [&](QString id) {
        if (memo.contains(id))
            return memo.value(id);
        if (active.contains(id) || !tracks.contains(id))
            return Frame{};
        active.insert(id);
        const auto tr = tracks.value(id), k = sample(tr, t);
        const bool fold = tr["hingeType"] == "fold", parallel = tr["hingeType"] == "parallelogram";
        const double local = parallel ? 0 : number(k, "rotation"), axis = number(tr, "axisAngle", fold ? 90 : 0);
        const double rad = qDegreesToRadians(fold ? foldAngle(k) : number(k, "rotation")), c = std::cos(rad),
                     s = std::sin(rad);
        const double direction = number(tr, "direction", 1), stretch = number(tr, "stretch", parallel ? .2 : 0);
        Frame f;
        f.pivot = point(tr);
        f.position = f.pivot + point(k);
        f.visible = k["visible"].toBool(true);
        f.spriteRotation = fold ? 90 - axis : parallel ? 0 : number(tr, "spriteRotation");
        f.scaleX = fold ? c + stretch * (1 - std::abs(c)) : parallel ? 1 : number(k, "scaleX", 1);
        if (fold && std::abs(f.scaleX) < 1e-12)
            f.scaleX = 0;
        f.rotation = local - f.spriteRotation;
        const QString p = tr["parentId"].toString();
        Frame parent;
        if (tracks.contains(p)) {
            parent = visit(p);
            f.position = parent.transform().map(f.position);
            f.visible = f.visible && parent.visible;
            f.rotation += parent.rotation + parent.spriteRotation;
        }
        // Qt multiplies row vectors. A fold projects just its own plate, while
        // the parallelogram's affine carrier propagates into every descendant.
        f.affine = parent.affine || parallel;
        if (parallel) {
            const QTransform shear(1, 0, direction * s, stretch + (1 - stretch) * c, 0, 0);
            f.basis = rotate(-axis) * shear * rotate(axis) * parent.children;
            f.children = f.basis;
        } else {
            f.basis = rotate(f.spriteRotation) * QTransform::fromScale(f.scaleX, 1) *
                      rotate(local - f.spriteRotation) * parent.children;
            f.children = rotate(local) * parent.children;
        }
        if ((parallel || fold) && number(tr, "extrusion") > 0) {
            const double lift =
                -number(tr, "extrusionSide", -1) * (parallel ? direction : 1) * number(tr, "extrusion") * s;
            f.lift = (rotate(axis) * parent.children).map(QPointF(0, lift));
        }
        active.remove(id);
        memo.insert(id, f);
        return f;
    };
    for (auto it = tracks.cbegin(); it != tracks.cend(); ++it)
        visit(it.key());
    return memo;
}

Obj bake(const Obj &resolved)
{
    QHash<QString, Obj> tracks;
    for (const auto &v : resolved["tracks"].toArray())
        tracks.insert(cid(v.toObject()), v.toObject());
    struct Slot {
        double t = 0;
        QSet<QString> ids;
    };
    QMap<float, Slot> schedule;
    int count = std::max(120, int(std::ceil(std::clamp(number(resolved, "duration", 2), .1, 60.) * 30)));
    for (int i = 0; i <= count; ++i) {
        const double t = double(i) / count;
        auto &s = schedule[float(t)];
        s.t = t;
        for (auto it = tracks.cbegin(); it != tracks.cend(); ++it)
            s.ids.insert(it.key());
    }
    for (auto it = tracks.cbegin(); it != tracks.cend(); ++it) {
        auto place = [&](double t) {
            auto &s = schedule[float(t)];
            s.t = t;
            s.ids.insert(it.key());
        };
        QSet<QString> seen;
        for (auto p = it.key(); tracks.contains(p) && !seen.contains(p);
             p = tracks.value(p)["parentId"].toString()) {
            seen.insert(p);
            Obj prev;
            for (const auto &v : tracks.value(p)["keys"].toArray()) {
                const auto k = v.toObject();
                const double time = number(k, "t");
                place(time);
                if (!prev.isEmpty() && prev["visible"] != k["visible"])
                    place(time - std::min(.00001, (time - number(prev, "t")) / 2));
                prev = k;
            }
        }
    }
    QHash<QString, Arr> curves;
    for (const auto &s : std::as_const(schedule)) {
        const auto poses = frames(resolved, s.t);
        for (const auto &id : s.ids) {
            const auto f = poses.value(id);
            Obj pose{{"t", s.t},           {"x", f.position.x()}, {"y", f.position.y()}, {"rotation", f.rotation},
                     {"scaleX", f.scaleX}, {"visible", f.visible}};
            if (f.spriteRotation || tracks.value(id)["hingeType"] == "fold")
                pose["spriteRotation"] = f.spriteRotation;
            if (f.affine) {
                const auto m = rotate(-f.spriteRotation) * f.basis;
                pose["matrix"] = Obj{{"a", m.m11()}, {"b", m.m12()}, {"c", m.m21()}, {"d", m.m22()}};
            }
            const auto track = tracks.value(id);
            if ((track["hingeType"] == "fold" || track["hingeType"] == "parallelogram") &&
                number(track, "extrusion") > 0)
                pose["lift"] = Obj{{"x", f.lift.x()}, {"y", f.lift.y()}};
            curves[id].append(pose);
        }
    }
    Obj out;
    for (auto it = curves.cbegin(); it != curves.cend(); ++it)
        out[it.key()] = it.value();
    return out;
}
} // namespace ModMotion
