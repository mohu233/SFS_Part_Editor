#include "nativeconnections.h"
#include "blueprintcatalog.h"
#include "nativepartrenderer.h"
#include <QFile>
#include <QJsonDocument>
#include <QPainterPath>
#include <QPolygonF>
#include <QtMath>
#include <algorithm>
#include <cmath>
#include <numeric>

namespace NativeConnections {
namespace {
using Obj = QJsonObject;
using Arr = QJsonArray;
using Pt = QPointF;
using Poly = QPolygonF;
constexpr double eps = 1e-7, maxGap = .05, maxAngle = 5, minOverlap = .05;
constexpr int maxRows = 80, maxEdgeChecks = 120000, maxChecks = 12000;
constexpr double inf = std::numeric_limits<double>::infinity();
double dot(Pt a, Pt b)
{
    return QPointF::dotProduct(a, b);
}
double cross(Pt a, Pt b)
{
    return a.x() * b.y() - a.y() * b.x();
}
double norm(Pt v)
{
    return std::hypot(v.x(), v.y());
}
Pt xy(const Obj &v)
{
    return {v["x"].toDouble(), v["y"].toDouble()};
}
Obj point(Pt p)
{
    return {{"x", p.x()}, {"y", p.y()}};
}
Pt normal(Pt v)
{
    return {-v.y(), v.x()};
}
Pt rotate(Pt v, double degrees)
{
    const auto a = qDegreesToRadians(std::fmod(degrees, 360.0));
    return {v.x() * std::cos(a) - v.y() * std::sin(a), v.x() * std::sin(a) + v.y() * std::cos(a)};
}
bool finite(Pt p)
{
    return std::isfinite(p.x()) && std::isfinite(p.y());
}
struct Edge {
    Pt a, b, axis, out;
    double length;
    Edge(Pt a = {}, Pt b = {}, Pt outward = {}) : a(a), b(b), out(outward), length(norm(b - a))
    {
        if (length > 0)
            axis = (b - a) / length;
    }
    Pt closest(Pt p) const
    {
        return a + axis * std::clamp(dot(p - a, axis), 0., length);
    }
    Obj line(const QString &role) const
    {
        Obj line{{"start", point(a)}, {"end", point(b)}, {"role", role}};
        if (!out.isNull())
            line["normal"] = point(out);
        return line;
    }
};
struct Body {
    int index = -1;
    bool missing = true, complete = false;
    QString geometry;
    QList<Edge> lines;
    Poly snaps;
    QList<Poly> colliders;
    QRectF bounds;
};
struct Match {
    Edge first, second;
    Pt start, end;
    double gap = inf, angle = 0, overlap = 0, score = inf;
    bool aligned = false, sameFace = false;
    int count = 0;
};
double span(double a, double b, double c, double d)
{
    return std::min(std::max(a, b), std::max(c, d)) - std::max(std::min(a, b), std::min(c, d));
}
Match nearest(const Body &one, const Body &two, bool mod = false, bool fast = false)
{
    Match best;
    const double tol = mod ? 1e-9 : eps;
    int count = 0;
    for (const Edge &a : one.lines)
        for (const Edge &b : two.lines) {
            Match m;
            m.angle = qRadiansToDegrees(std::acos(std::min(1., std::abs(dot(a.axis, b.axis)))));
            m.overlap = std::max(
                {0., span(a.a.x(), a.b.x(), b.a.x(), b.b.x()), span(a.a.y(), a.b.y(), b.a.y(), b.b.y())});
            if (fast && (m.angle > maxAngle + tol || m.overlap < minOverlap - tol))
                continue;
            const auto test = [&](Pt p, Pt q) {
                double gap = norm(p - q);
                if (gap < m.gap) {
                    m.gap = gap;
                    m.start = p;
                    m.end = q;
                }
            };
            const auto det = cross(a.axis, b.axis);
            if (std::abs(det) > tol) {
                const auto t = cross(b.a - a.a, b.axis) / det, u = cross(b.a - a.a, a.axis) / det;
                if (t >= 0 && t <= a.length && u >= 0 && u <= b.length)
                    test(a.a + t * a.axis, a.a + t * a.axis);
            }
            test(a.a, b.closest(a.a));
            test(a.b, b.closest(a.b));
            test(a.closest(b.a), b.a);
            test(a.closest(b.b), b.b);
            m.sameFace = mod && !a.out.isNull() && !b.out.isNull() && dot(a.out, b.out) >= 0;
            m.aligned = m.gap <= maxGap + tol && m.angle <= maxAngle + tol && m.overlap >= minOverlap - tol &&
                        !m.sameFace;
            m.first = a;
            m.second = b;
            if (m.aligned) {
                ++count;
                if (fast)
                    return m;
            }
            m.score = m.gap / maxGap + m.angle / maxAngle +
                      std::max(0., minOverlap - m.overlap) / minOverlap + int(m.sameFace);
            if (!std::isfinite(best.gap) || m.aligned > best.aligned ||
                (m.aligned == best.aligned &&
                 (m.score < best.score - tol ||
                  (std::abs(m.score - best.score) <= tol && m.overlap > best.overlap))))
                best = m;
        }
    best.count = count;
    return best;
}

Obj stockData(const Obj &part, const Obj &entry)
{
    static const Obj table = [] {
        QFile file(":/sfs-editor/blueprint-connections.json");
        return file.open(QIODevice::ReadOnly) ? QJsonDocument::fromJson(file.readAll()).object() : Obj{};
    }();
    const auto name = part["n"].toString();
    auto data = table[entry["key"].toString()].toObject();
    if (data.isEmpty() || entry["id"] != name)
        return {};
    const Obj n = part["N"].toObject(), defaults = data.value("vars")["N"].toObject();
    if (name == "Fuel Tank") {
        auto number = [&](QString k, double fallback) {
            return n[k].isUndefined() || n[k].isNull() ? fallback : n[k].toDouble();
        };
        const double orig = number("width_original", defaults["width_original"].toDouble());
        double a = number("width_a", orig) / 2, b = number("width_b", orig) / 2,
               h = number("height", defaults["height"].toDouble());
        if (!(a > 0 && b > 0 && h > 0))
            return {};
        const Arr polygon{Arr{-a, 0}, Arr{a, 0}, Arr{b, h}, Arr{-b, h}};
        Arr edges;
        for (int i = 0; i < 4; ++i)
            edges.append(Arr{polygon[i], polygon[(i + 1) % 4]});
        data["lines"] = edges;
        data["points"] = Arr{Arr{0, 0}, Arr{0, h}};
        data["colliders"] = Arr{polygon};
    } else if (name == "Probe" && n.contains("width")) {
        const double width = n["width"].toDouble();
        if (width <= .1)
            return {};
        const double delta = (width - defaults["width"].toDouble()) / 2;
        for (const auto &key : {"lines", "colliders"}) {
            Arr result;
            for (const auto &row : data.value(key).toArray()) {
                Arr path;
                for (const auto &p : row.toArray()) {
                    const double x = p[0].toDouble();
                    path.append(Arr{x + (x > 0 ? delta : x < 0 ? -delta : 0), p[1]});
                }
                result.append(path);
            }
            data[key] = result;
        }
    } else if ((name == "Solar Array 2" || name == "Solar Array 3") && n["state"].toDouble() != 0) {
        data["colliders"] = Arr{};
        data["complete"] = false;
    } else {
        for (const auto &kind : {"N", "B"}) {
            const auto vars = data.value("vars")[kind].toObject();
            for (auto it = vars.constBegin(); it != vars.constEnd(); ++it) {
                const auto val = part[kind][it.key()];
                if (!val.isUndefined() && val != it.value())
                    return {};
            }
        }
    }
    return data;
}

Body blueprintBody(const Obj &part, int index)
{
    const auto entry = BlueprintCatalog::entryFor(part);
    const Obj o = part["o"].toObject();
    const Pt pos = xy(part["p"].toObject());
    const double sx = o["x"].toDouble(1), sy = o["y"].toDouble(1), angle = o["z"].toDouble();
    const auto data = (sx == 0 || sy == 0) ? Obj{} : stockData(part, entry);
    Body body;
    body.index = index;
    Poly samples;
    bool valid = true;
    const auto world = [&](QJsonValue v) {
        const auto p = pos + rotate({v[0].toDouble() * sx, v[1].toDouble() * sy}, angle);
        valid = valid && finite(p);
        return p;
    };
    for (auto v : data["points"].toArray())
        body.snaps.append(world(v));
    samples = body.snaps;
    for (auto v : data["lines"].toArray()) {
        Edge line(world(v[0]), world(v[1]));
        valid = valid && std::isfinite(line.length);
        if (line.length > eps) {
            body.lines.append(line);
            samples << line.a << line.b;
        }
    }
    for (auto row : data["colliders"].toArray()) {
        Poly polygon;
        for (auto v : row.toArray())
            polygon.append(world(v));
        body.colliders.append(polygon);
        samples += polygon;
    }
    if (!valid) {
        body.snaps.clear();
        body.colliders.clear();
        body.lines.clear();
        samples.clear();
    }
    if (samples.isEmpty()) {
        samples.append(pos);
        if (entry.contains("bounds"))
            for (auto x : {"minX", "maxX"})
                for (auto y : {"minY", "maxY"}) {
                    auto p = world(Arr{entry["bounds"][x], entry["bounds"][y]});
                    if (finite(p))
                        samples.append(p);
                }
    }
    body.complete = data["complete"].toBool() && valid;
    body.missing = data.isEmpty() || !valid;
    body.bounds = samples.boundingRect();
    return body;
}

double boundsGap(const QRectF &a, const QRectF &b)
{
    return std::hypot(std::max({0., a.left() - b.right(), b.left() - a.right()}),
                      std::max({0., a.top() - b.bottom(), b.top() - a.bottom()}));
}
bool convex(const Poly &p)
{
    int winding = 0;
    for (int i = 0; i < p.size(); ++i) {
        const auto turn = cross(p[(i + 1) % p.size()] - p[i], p[(i + 2) % p.size()] - p[(i + 1) % p.size()]);
        if (std::abs(turn) <= eps)
            continue;
        if (winding && (turn > 0) != (winding > 0))
            return false;
        winding = turn > 0 ? 1 : -1;
    }
    return winding != 0;
}
bool deepOverlap(const Poly &a, const Poly &b)
{
    auto bounds = [](const Poly &p, Pt axis) {
        double low = inf, high = -inf;
        for (auto v : p) {
            const auto d = dot(v, axis);
            low = std::min(low, d);
            high = std::max(high, d);
        }
        return std::pair{low, high};
    };
    for (const Poly *p : {&a, &b})
        for (int i = 0; i < p->size(); ++i) {
            auto v = normal(p->at(i) - p->at((i + 1) % p->size()));
            if (norm(v) <= eps)
                continue;
            v /= norm(v);
            const auto x = bounds(a, v), y = bounds(b, v);
            if ((x.first < y.first ? y.first - x.second : x.first - y.second) > -.08 + eps)
                return false;
        }
    return true;
}
int collision(const Body &a, const Body &b)
{
    int result = 0;
    for (const auto &one : a.colliders)
        for (const auto &two : b.colliders) {
            if (boundsGap(one.boundingRect(), two.boundingRect()) > eps)
                continue;
            if (!convex(one) || !convex(two))
                result = -1;
            else if (deepOverlap(one, two))
                return 1;
        }
    return result;
}

Obj details(const Body &a, const Body &b, bool mod = false)
{
    const auto m = nearest(a, b, mod);
    const int hit = m.aligned || mod ? 0 : collision(a, b);
    const bool uncertain = !a.complete || !b.complete || hit < 0;
    const QString state = m.aligned || hit > 0 ? "connected" : uncertain ? "unknown" : "disconnected";
    QString message;
    if (m.aligned)
        message = "连接边满足间隙、夹角和重叠要求";
    else if (hit > 0)
        message = "可连接碰撞体达到原版重叠要求";
    else if (a.missing || b.missing)
        message = "缺少零件或当前尺寸的连接数据";
    else if (hit < 0)
        message = "碰撞轮廓相交，无法确认凹形碰撞体是否可连接";
    else if (uncertain)
        message = "连接数据不完整，无法确认能否连接";
    else if (!std::isfinite(m.gap))
        message = "至少一个零件没有可配对的连接边";
    else {
        QStringList reasons;
        if (m.gap > maxGap + eps)
            reasons << "空隙过大";
        if (m.angle > maxAngle + eps)
            reasons << "夹角过大";
        if (m.overlap < minOverlap - eps)
            reasons << "重叠过短";
        if (m.sameFace)
            reasons << "法线同向";
        message = reasons.join("、");
    }
    Arr lines, points;
    Obj metrics{{"gap", QJsonValue::Null},
                {"angle", QJsonValue::Null},
                {"overlap", QJsonValue::Null},
                {"snapDistance", QJsonValue::Null}};
    if (std::isfinite(m.gap)) {
        lines.append(m.first.line("first"));
        lines.append(m.second.line("second"));
        if (m.gap > eps)
            lines.append(Edge(m.start, m.end).line("joint"));
        metrics["gap"] = m.gap;
        metrics["angle"] = m.angle;
        metrics["overlap"] = m.overlap;
    }
    double gap = inf;
    for (auto x : a.snaps)
        for (auto y : b.snaps)
            if (norm(x - y) < gap) {
                gap = norm(x - y);
                auto first = point(x), second = point(y);
                first["role"] = "first";
                second["role"] = "second";
                points = Arr{first, second};
                metrics["snapDistance"] = gap;
            }
    Obj result{{"first", a.index},
               {"second", b.index},
               {"state", state},
               {"message", message},
               {"method", m.aligned ? QJsonValue("surface")
                          : hit > 0 ? QJsonValue("overlap")
                                    : QJsonValue(QJsonValue::Null)},
               {"metrics", metrics},
               {"overlays", Obj{{"lines", lines}, {"points", points}}}};
    if (mod) {
        result["compatibleCount"] = m.count;
        result["sameFace"] = m.sameFace;
    }
    return result;
}
} // namespace

Obj diagnoseBlueprint(const Arr &parts, const QList<int> &selection)
{
    QList<Body> items;
    for (int i = 0; i < parts.size(); ++i)
        items.append(blueprintBody(parts[i].toObject(), i));
    QList<int> chosen, scope;
    QSet<int> seen;
    for (int i : selection)
        if (i >= 0 && i < items.size() && !seen.contains(i)) {
            seen.insert(i);
            chosen.append(i);
        }
    auto report = [&](const QList<int> &ids, const Arr &pairs) {
        Arr unknown;
        for (int i : ids)
            if (!items[i].complete)
                unknown.append(i);
        return Obj{{"pairs", pairs},
                   {"unknownIndices", unknown},
                   {"coverage", Obj{{"known", ids.size() - unknown.size()}, {"total", ids.size()}}}};
    };
    if (chosen.size() == 2)
        return report(chosen, Arr{details(items[chosen[0]], items[chosen[1]])});
    if (chosen.size() > 1)
        scope = chosen;
    else
        for (int i = 0; i < parts.size(); ++i)
            scope.append(i);
    Poly centers;
    for (int i : scope)
        centers.append(items[i].bounds.center());
    const auto rect = centers.boundingRect();
    const bool vertical = rect.height() > rect.width();
    const auto low = [&](int i) { return vertical ? items[i].bounds.top() : items[i].bounds.left(); };
    const auto high = [&](int i) { return vertical ? items[i].bounds.bottom() : items[i].bounds.right(); };
    QList<int> ordered = scope;
    std::stable_sort(ordered.begin(), ordered.end(), [&](int a, int b) { return low(a) < low(b); });
    QList<int> parent(items.size());
    std::iota(parent.begin(), parent.end(), 0);
    auto root = [&](int i) {
        while (parent[i] != i) {
            parent[i] = parent[parent[i]];
            i = parent[i];
        }
        return i;
    };
    struct Pair {
        int first, second, priority;
        double gap;
    };
    QList<Pair> rows;
    bool uncertain = false, limited = false, omitted = false;
    auto gap = [&](int i, int j) { return boundsGap(items[i].bounds, items[j].bounds); };
    auto append = [&](int i, int j, double d) {
        const Body &a = items[i], &b = items[j];
        const bool match = d <= maxGap + eps && nearest(a, b, false, true).aligned;
        const int test = (!match && d <= eps) ? collision(a, b) : 0;
        const int priority = match || test > 0 ? 2 : (!a.complete || !b.complete || test < 0) ? 1 : 0;
        if (priority == 2)
            parent[root(j)] = root(i);
        if (priority == 1)
            uncertain = true;
        rows.append({i, j, priority, d});
    };
    if (chosen.size() == 1) {
        int source = chosen.first();
        ordered.removeAll(source);
        std::stable_sort(ordered.begin(), ordered.end(),
                         [&](int a, int b) { return gap(source, a) < gap(source, b); });
        for (int i : ordered) {
            const double d = gap(source, i);
            if (d > 1 && !rows.isEmpty())
                break;
            if (rows.size() >= maxRows) {
                omitted = true;
                break;
            }
            append(source, i, d);
        }
    } else {
        qint64 visits = 0, checks = 0;
        for (int i = 0; i < ordered.size() && !limited; ++i)
            for (int j = i + 1; j < ordered.size(); ++j) {
                const int a = ordered[i], b = ordered[j];
                if (low(b) - high(a) > 1)
                    break;
                if (++visits > maxChecks * 8 || rows.size() >= maxChecks || checks >= maxEdgeChecks) {
                    limited = true;
                    break;
                }
                const auto d = gap(a, b);
                if (d > 1)
                    continue;
                if (d <= maxGap + eps)
                    checks += items[a].lines.size() * items[b].lines.size();
                append(a, b, d);
            }
    }
    std::stable_sort(rows.begin(), rows.end(), [](const Pair &a, const Pair &b) {
        return a.priority == b.priority ? a.gap < b.gap : a.priority < b.priority;
    });
    qint64 checks = 0;
    Arr pairs;
    if (chosen.size() == 1)
        scope = chosen;
    for (const auto &r : std::as_const(rows)) {
        if (pairs.size() >= maxRows || checks >= maxEdgeChecks)
            break;
        const Body &a = items[r.first], &b = items[r.second];
        pairs.append(details(a, b));
        checks += a.lines.size() * b.lines.size() + a.snaps.size() * b.snaps.size();
        if (chosen.size() == 1)
            scope.append(r.second);
    }
    auto result = report(scope, pairs);
    result["limited"] = limited;
    result["truncated"] = limited || omitted || rows.size() > pairs.size();
    if (chosen.isEmpty() && !uncertain && !limited && result["unknownIndices"].toArray().isEmpty()) {
        QHash<int, int> positions;
        QList<Arr> groups;
        for (int i : scope) {
            const int id = root(i);
            if (!positions.contains(id)) {
                positions[id] = groups.size();
                groups.append(Arr{});
            }
            groups[positions[id]].append(i);
        }
        Arr array;
        for (const auto &g : std::as_const(groups))
            array.append(g);
        result["groups"] = array;
    }
    return result;
}

Obj worldPoint(const Obj &owner, const Obj &p)
{
    return point(xy(owner) + rotate(xy(p), owner["rotation"].toDouble()));
}

Obj segment(const Obj &project, const Obj &owner, const Obj &ref)
{
    Pt a, b, n;
    if (ref["start"].isObject() && ref["end"].isObject()) {
        a = xy(worldPoint(owner, ref["start"].toObject()));
        b = xy(worldPoint(owner, ref["end"].toObject()));
        if (ref["normal"].isObject())
            n = rotate(xy(ref["normal"].toObject()), owner["rotation"].toDouble());
    } else {
        if (!owner["memberIds"].toArray().contains(ref["partId"]))
            return {};
        Obj part;
        for (auto value : NativePartRenderer::instances(project)) {
            const auto candidate = value.toObject();
            if (candidate["id"] == ref["partId"] &&
                candidate["reflected"].toBool() == ref["reflected"].toBool()) {
                part = candidate;
                break;
            }
        }
        if (part.isEmpty())
            return {};
        const Obj edge = ref["edge"].toObject();
        const bool panel = part["kind"] == "panel";
        if (edge["kind"] != (panel ? "panel" : "profile"))
            return {};
        const auto list = part[panel ? "vertices" : "profile"].toArray();
        if (list.size() < 2)
            return {};
        auto at = [&](int i, int side) {
            const Obj v = list[i].toObject();
            return panel ? xy(v) : Pt{side * v["width"].toDouble() / 2, v["y"].toDouble()};
        };
        double winding = -1;
        if (panel) {
            double area = 0;
            for (int i = 0; i < list.size(); ++i)
                area += cross(at(i, 0), at((i + 1) % list.size(), 0));
            winding = area < 0 ? -1 : 1;
        }
        const auto side = edge["side"].toString();
        if (!panel && side == "top") {
            a = at(list.size() - 1, -1);
            b = at(list.size() - 1, 1);
        } else if (!panel && side == "bottom") {
            if (part["kind"] == "pipe")
                return {};
            a = at(0, 1);
            b = at(0, -1);
        } else {
            bool found = false;
            for (int i = 0; i < list.size() - (panel ? 0 : 1); ++i) {
                int j = (i + 1) % list.size();
                if (list[i].toObject()["id"] != edge["from"] || list[j].toObject()["id"] != edge["to"])
                    continue;
                if (side == "right") {
                    a = at(j, 1);
                    b = at(i, 1);
                } else if (panel || side == "left") {
                    a = at(i, -1);
                    b = at(j, -1);
                } else
                    return {};
                found = true;
                break;
            }
            if (!found)
                return {};
        }
        a = NativePartRenderer::worldPoint(part, a);
        b = NativePartRenderer::worldPoint(part, b);
        if (norm(b - a) < .01 - 1e-8)
            return {};
        n = normal((b - a) / norm(b - a)) * winding * (part["reflected"].toBool() ? 1 : -1);
    }
    if (!(norm(b - a) > 0) || !finite(a) || !finite(b))
        return {};
    Obj line{{"start", point(a)}, {"end", point(b)}};
    if (!n.isNull())
        line["normal"] = point(n);
    return line;
}

namespace {
Poly convexHull(Poly points)
{
    std::sort(points.begin(), points.end(),
              [](Pt a, Pt b) { return a.x() == b.x() ? a.y() < b.y() : a.x() < b.x(); });
    Poly hull;
    for (int i = 0; i < 2; ++i) {
        auto start = hull.size();
        for (Pt p : std::as_const(points)) {
            while (hull.size() >= start + 2 &&
                   cross(hull.last() - hull.at(hull.size() - 2), p - hull.last()) <= 0)
                hull.removeLast();
            hull.append(p);
        }
        if (hull.size() > start)
            hull.removeLast();
        std::reverse(points.begin(), points.end());
    }
    return hull;
}

Poly trim(Poly poly, const Edge &rail, bool multi)
{
    if (poly.size() < 3 || rail.out.isNull())
        return poly;
    auto n = normal(rail.axis);
    if (dot(rail.out, n) < 0)
        n = -n;
    double minD = inf, maxD = -inf, minSpan = inf, maxSpan = -inf;
    for (auto p : std::as_const(poly)) {
        const double d = dot(n, p - rail.a), spanValue = dot(rail.axis, p - rail.a);
        minD = std::min(minD, d);
        maxD = std::max(maxD, d);
        minSpan = std::min(minSpan, spanValue);
        maxSpan = std::max(maxSpan, spanValue);
    }
    if (multi && !(minD < 0 && maxD + .002 >= 0 && maxSpan > 0 && minSpan < rail.length))
        return poly;
    Poly next;
    Pt previous = poly.last();
    double d = dot(previous - rail.a, n) + .002;
    for (auto v : std::as_const(poly)) {
        const double delta = dot(v - rail.a, n) + .002;
        if ((d <= 0) != (delta <= 0))
            next.append(previous + (v - previous) * (d / (d - delta)));
        if (delta <= 0)
            next.append(v);
        previous = v;
        d = delta;
    }
    return next.size() >= 3 ? next : poly;
}

Body componentBody(const Obj &project, const Obj &component)
{
    Body result;
    result.missing = false;
    result.complete = true;
    const auto transform = [&](QJsonValue v) { return xy(worldPoint(component, v.toObject())); };
    const auto poly = [&](const Arr &values) {
        Poly p;
        for (auto v : values)
            p.append(transform(v));
        return p;
    };
    for (auto value : component["attachments"]["snaps"].toArray()) {
        auto p = transform(value);
        if (std::none_of(result.snaps.cbegin(), result.snaps.cend(),
                         [p](Pt q) { return norm(p - q) <= .001 + 1e-9; }))
            result.snaps.append(p);
    }
    const auto add = [&](Obj reference, bool docking) {
        const Obj edge = segment(project, component, reference);
        const Edge rail(xy(edge["start"].toObject()), xy(edge["end"].toObject()),
                        xy(edge["normal"].toObject()));
        if (rail.length < .05 - 1e-8)
            return;
        if (!docking)
            for (auto &r : result.lines) {
                if ((r.a == rail.a && r.b == rail.b) || (r.a == rail.b && r.b == rail.a)) {
                    if (r.out.isNull())
                        r.out = rail.out;
                    return;
                }
            }
        result.lines.append(rail);
    };
    for (auto edge : component["attachments"]["edges"].toArray())
        add(edge.toObject(), false);
    const auto g = component["packGeometry"].toObject();
    result.geometry = "disabled";
    if (!g["skipBuildCollider"].toBool()) {
        Poly main = poly(g["collision"].toArray());
        if (main.isEmpty()) {
            for (auto v : NativePartRenderer::instances(project)) {
                auto part = v.toObject();
                if (component["memberIds"].toArray().contains(part["id"]))
                    main += NativePartRenderer::worldContour(part);
            }
            main = convexHull(main);
        }
        result.colliders.append(main);
        for (auto piece : g["collisionPieces"].toArray())
            result.colliders.append(poly(piece.toArray()));
        result.geometry = g.contains("collision") ? "authored" : "approximate";
        const bool multi = result.colliders.size() > 1;
        for (auto &p : result.colliders) {
            double area = 0;
            for (int i = 0; i < p.size(); ++i) {
                const Pt a = p[i], b = p[(i + 1) % p.size()];
                area += cross(a, b);
                if (norm(a - b) <= 1e-9)
                    result.geometry = "unknown";
                if (result.geometry == "approximate" && &p == &result.colliders.first())
                    continue;
                for (int j = i + 2; j < p.size(); ++j) {
                    if ((j + 1) % p.size() == i)
                        continue;
                    const Pt c = p[j], d = p[(j + 1) % p.size()];
                    if (span(a.x(), b.x(), c.x(), d.x()) >= -1e-9 &&
                        span(a.y(), b.y(), c.y(), d.y()) >= -1e-9 &&
                        cross(b - a, c - a) * cross(b - a, d - a) <= 0 &&
                        cross(d - c, a - c) * cross(d - c, b - c) <= 0)
                        result.geometry = "unknown";
                }
            }
            if (std::abs(area) < 2e-9)
                result.geometry = "unknown";
            for (const auto &rail : std::as_const(result.lines))
                p = trim(p, rail, multi);
        }
        if (result.geometry == "unknown")
            result.colliders.clear();
    }
    const auto dock = component["gameModules"]["docking"].toObject();
    if (!dock.isEmpty())
        add(dock.value(dock.contains("edge") ? "edge" : "face").toObject(), true);
    return result;
}
} // namespace

Obj diagnoseAssembly(const Obj &project, const Obj &first, const Obj &second)
{
    if (first.isEmpty() || second.isEmpty() || first["id"] == second["id"])
        return {};
    const auto a = componentBody(project, first), b = componentBody(project, second);
    auto result = details(a, b, true);
    bool overlap = false;
    const bool disabled = a.geometry == "disabled" || b.geometry == "disabled";
    bool unknown = !disabled && (a.geometry == "unknown" || b.geometry == "unknown");
    Obj pair;
    const auto coordinates = [](const Poly &p) {
        Arr result;
        for (Pt v : p)
            result.append(point(v));
        return result;
    };
    for (const auto &one : a.colliders)
        for (const auto &two : b.colliders) {
            if (one.size() < 3 || two.size() < 3) {
                unknown = true;
                continue;
            }
            if (!one.boundingRect().intersects(two.boundingRect()))
                continue;
            const auto intersection = one.intersected(two);
            double area = 0;
            for (int i = 0; i < intersection.size(); ++i)
                area += cross(intersection[i], intersection[(i + 1) % intersection.size()]);
            if (std::abs(area) > 1e-9 && !overlap) {
                overlap = true;
                pair = {{"first", coordinates(one)}, {"second", coordinates(two)}};
            }
        }
    const bool approximate = !disabled && (a.geometry == "approximate" || b.geometry == "approximate");
    Obj collision{{"overlap", unknown && !overlap ? QJsonValue(QJsonValue::Null) : QJsonValue(overlap)},
                  {"approximate", approximate}};
    if (overlap)
        collision["pair"] = pair;
    result["collision"] = collision;
    result["disabled"] = disabled;
    const bool rails = !a.lines.isEmpty() && !b.lines.isEmpty();
    const bool points = !a.snaps.isEmpty() && !b.snaps.isEmpty();
    result["status"] = overlap  ? (approximate ? "possible-overlap" : "blocked")
                       : rails  ? (result["compatibleCount"].toInt() ? "aligned" : "misaligned")
                       : points ? "points-only"
                                : "no-guides";
    return result;
}
} // namespace NativeConnections
