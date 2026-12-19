#include "nativepartproject.h"

#include <QFile>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QMap>
#include <QPointF>
#include <QRegularExpression>
#include <QSet>
#include <QUuid>

#include <algorithm>
#include <cmath>
#include <vector>

namespace {

constexpr double limit = 200;
constexpr double minimumInterval = 0.01;

struct InvalidProject {
    QString message;
};

void require(bool condition, const QString &message)
{
    if (!condition)
        throw InvalidProject{message};
}

double tidy(double value)
{
    return std::floor(value * 10000 + 0.5) / 10000;
}

double number(const QJsonValue &value, double min, double max)
{
    const double result = value.toDouble();
    require(value.isDouble() && std::isfinite(result) && result >= min && result <= max,
            QStringLiteral("项目坐标或尺寸超出范围"));
    return tidy(result);
}

double numberOr(const QJsonValue &value, double fallback, double min, double max)
{
    return value.isNull() || value.isUndefined() ? fallback : number(value, min, max);
}

// A JS default parameter applies to a missing key, but never to an explicit null.
double numberIfPresent(const QJsonValue &value, double fallback, double min, double max)
{
    return value.isUndefined() ? fallback : number(value, min, max);
}

void keepFlag(QJsonObject &object, const QString &key, bool active = true)
{
    if (object.value(key) != QJsonValue(active))
        object.remove(key);
}

QString label(const QJsonValue &value, const QString &fallback)
{
    const QString name = value.toString().trimmed().left(80);
    return name.isEmpty() ? fallback : name;
}

bool isColor(const QJsonValue &value)
{
    static const QRegularExpression hex(QStringLiteral("\\A#[0-9a-fA-F]{6}\\z"));
    return hex.match(value.toString()).hasMatch();
}

QString newId()
{
    return QUuid::createUuid().toString(QUuid::WithoutBraces);
}

QString uniqueId(const QJsonValue &value, QSet<QString> &used)
{
    QString id = value.toString();
    if (id.trimmed().isEmpty() || id.size() > 128 || used.contains(id))
        id = newId();
    used.insert(id);
    return id;
}

const QJsonObject &catalog()
{
    static const QJsonObject data = [] {
        QFile file(QStringLiteral(":/sfs-editor/catalog.json"));
        if (!file.open(QIODevice::ReadOnly))
            return QJsonObject{};
        return QJsonDocument::fromJson(file.readAll()).object();
    }();
    return data;
}

QJsonObject defaultMaterial()
{
    const QJsonObject defaults = catalog().value(QStringLiteral("default")).toObject();
    return {{QStringLiteral("color"), defaults.value(QStringLiteral("color"))},
            {QStringLiteral("shape"), defaults.value(QStringLiteral("shape"))},
            {QStringLiteral("shadow"), defaults.value(QStringLiteral("shadow"))},
            {QStringLiteral("intensity"), defaults.value(QStringLiteral("intensity"))},
            {QStringLiteral("tint"), QStringLiteral("#ffffff")}};
}

QJsonObject material(const QJsonValue &source, QJsonObject base)
{
    const QJsonObject raw = source.toObject();
    // A station inherits the supported material settings only. Preserve vendor
    // extensions at their own level instead of copying them to every station.
    static const QSet<QString> fields{"color", "shape", "shadow", "tint", "intensity", "flipX", "follow"};
    for (const auto &key : base.keys()) {
        if (!fields.contains(key))
            base.remove(key);
    }
    for (auto it = raw.begin(); it != raw.end(); ++it) {
        if (!fields.contains(it.key()))
            base.insert(it.key(), it.value());
    }
    const auto takeCatalogId = [&raw, &base](const QString &key, const QString &collection) {
        const QJsonValue id = raw.value(key);
        const QJsonArray entries = catalog().value(collection).toArray();
        for (const QJsonValue &entry : entries) {
            if (entry.toObject().value(QStringLiteral("id")) == id) {
                base.insert(key, id);
                return;
            }
        }
        if (key == QStringLiteral("shadow")
            && (id == QStringLiteral("auto") || id == QStringLiteral("none")))
            base.insert(key, id);
    };
    takeCatalogId(QStringLiteral("color"), QStringLiteral("colors"));
    takeCatalogId(QStringLiteral("shape"), QStringLiteral("shapes"));
    takeCatalogId(QStringLiteral("shadow"), QStringLiteral("shadows"));

    if (isColor(raw.value(QStringLiteral("tint"))))
        base.insert(QStringLiteral("tint"), raw.value(QStringLiteral("tint")));
    const QJsonValue intensity = raw.value(QStringLiteral("intensity"));
    if (!intensity.isNull() && !intensity.isUndefined())
        base.insert(QStringLiteral("intensity"), number(intensity, 0, 2.5));
    if (raw.value(QStringLiteral("flipX")).isBool())
        base.insert(QStringLiteral("flipX"), raw.value(QStringLiteral("flipX")));
    else
        base.remove(QStringLiteral("flipX"));
    return base;
}

QString imageSource(const QJsonValue &value, qsizetype maxBytes)
{
    static const QRegularExpression header(QStringLiteral("\\Adata:image/(png|jpeg|webp);base64,"));
    const QString data = value.toString();
    const QRegularExpressionMatch match = header.match(data);
    require(match.hasMatch(), QStringLiteral("只接受内嵌 PNG、JPEG 或 WebP 图片"));

    const QByteArray encoded = data.mid(match.capturedEnd()).toLatin1();
    const int padding = encoded.endsWith("==") ? 2 : encoded.endsWith('=') ? 1 : 0;
    require(encoded.size() >= 16 && encoded.size() % 4 == 0,
            QStringLiteral("图像数据格式无效"));
    require(encoded.size() / 4 * 3 - padding <= maxBytes,
            QStringLiteral("内嵌图片超过大小上限"));
    const auto decoded = QByteArray::fromBase64Encoding(encoded, QByteArray::AbortOnBase64DecodingErrors);
    require(bool(decoded), QStringLiteral("图像数据格式无效"));

    const QString type = match.captured(1);
    const QByteArray &bytes = decoded.decoded;
    const bool valid = (type == QStringLiteral("png") && bytes.startsWith("\x89PNG\r\n\x1a\n"))
        || (type == QStringLiteral("jpeg") && bytes.startsWith("\xff\xd8\xff"))
        || (type == QStringLiteral("webp") && bytes.startsWith("RIFF") && bytes.mid(8, 4) == "WEBP");
    require(valid, QStringLiteral("图像数据与声明格式不符"));
    return data;
}

void normalizePoint(QJsonObject &point)
{
    point.insert(QStringLiteral("x"), number(point.value(QStringLiteral("x")), -limit, limit));
    point.insert(QStringLiteral("y"), number(point.value(QStringLiteral("y")), -limit, limit));
}

QJsonObject decal(const QJsonObject &raw, QSet<QString> &used)
{
    const QString type = raw.value(QStringLiteral("type")).toString();
    const bool isImage = type == QStringLiteral("image");
    const bool isStroke = type == QStringLiteral("stroke");
    const bool isLine = type == QStringLiteral("line");
    require(isImage || isStroke || isLine || type == QStringLiteral("rect")
                || type == QStringLiteral("ellipse"),
            QStringLiteral("未知表面图形"));

    QJsonObject result = raw;
    result.insert(QStringLiteral("id"), uniqueId(raw.value(QStringLiteral("id")), used));
    normalizePoint(result);
    const double minimumSize = isLine ? -limit : isStroke ? 0 : 0.005;
    const double maximumSize = isStroke ? 2 * limit : limit;
    result.insert(QStringLiteral("width"), number(raw.value(QStringLiteral("width")), minimumSize, maximumSize));
    result.insert(QStringLiteral("height"), number(raw.value(QStringLiteral("height")), minimumSize, maximumSize));
    result.insert(QStringLiteral("rotation"), numberOr(raw.value(QStringLiteral("rotation")), 0, -360, 360));
    result.insert(QStringLiteral("opacity"), numberOr(raw.value(QStringLiteral("opacity")), 1, 0, 1));
    if (isImage) {
        result.insert(QStringLiteral("src"), imageSource(raw.value(QStringLiteral("src")), 768 * 1024));
        result.insert(QStringLiteral("name"), label(raw.value(QStringLiteral("name")), QStringLiteral("图片贴花")));
        return result;
    }

    const QJsonValue color = raw.value(QStringLiteral("color"));
    result.insert(QStringLiteral("color"), isColor(color) ? color : QJsonValue(QStringLiteral("#47647c")));
    result.insert(QStringLiteral("lineWidth"), numberOr(raw.value(QStringLiteral("lineWidth")), 0.035, 0.005, 5));
    if (isStroke) {
        const QJsonArray originalPoints = raw.value(QStringLiteral("points")).toArray();
        require(!originalPoints.isEmpty() && originalPoints.size() <= 1024,
                QStringLiteral("每笔需要 1 到 1024 个点"));
        QJsonArray points;
        for (const QJsonValue &entry : originalPoints) {
            QJsonObject point = entry.toObject();
            normalizePoint(point);
            points.append(point);
        }
        result.insert(QStringLiteral("points"), points);
    }
    return result;
}

constexpr double panelEpsilon = 1e-9;

double turn(const QPointF &a, const QPointF &b, const QPointF &c)
{
    return (b.x() - a.x()) * (c.y() - a.y()) - (b.y() - a.y()) * (c.x() - a.x());
}

bool edgesMeet(const QPointF &a, const QPointF &b, const QPointF &c, const QPointF &d)
{
    const auto overlaps = [](double start, double end, double otherStart, double otherEnd) {
        return std::max(start, end) >= std::min(otherStart, otherEnd) - panelEpsilon
            && std::max(otherStart, otherEnd) >= std::min(start, end) - panelEpsilon;
    };
    const auto opposite = [](double first, double second) {
        return (first <= panelEpsilon && second >= -panelEpsilon)
            || (first >= -panelEpsilon && second <= panelEpsilon);
    };
    return overlaps(a.x(), b.x(), c.x(), d.x()) && overlaps(a.y(), b.y(), c.y(), d.y())
        && opposite(turn(a, b, c), turn(a, b, d)) && opposite(turn(c, d, a), turn(c, d, b));
}

QJsonArray panelVertices(const QJsonArray &raw, QSet<QString> &used)
{
    require(raw.size() >= 3 && raw.size() <= 300, QStringLiteral("面片需要 3 到 300 个顶点"));

    QJsonArray result;
    std::vector<QPointF> points;
    points.reserve(raw.size());
    for (const QJsonValue &entry : raw) {
        QJsonObject vertex = entry.toObject();
        vertex.insert(QStringLiteral("id"), uniqueId(vertex.value(QStringLiteral("id")), used));
        normalizePoint(vertex);
        vertex.insert(QStringLiteral("feather"), numberOr(vertex.value(QStringLiteral("feather")), 0, 0, limit));
        result.append(vertex);
        points.emplace_back(vertex.value(QStringLiteral("x")).toDouble(), vertex.value(QStringLiteral("y")).toDouble());
    }

    const QString error = QStringLiteral("面片轮廓不能相交、重叠或含有短于 0.01 m 的边");
    double doubleArea = 0;
    for (size_t index = 0; index < points.size(); ++index) {
        const QPointF &a = points[index];
        const QPointF &b = points[(index + 1) % points.size()];
        const QPointF &c = points[(index + 2) % points.size()];
        const QPointF edge = b - a;
        require(std::hypot(edge.x(), edge.y()) >= minimumInterval - panelEpsilon, error);
        require(std::abs(turn(a, b, c)) > panelEpsilon || QPointF::dotProduct(edge, c - b) >= 0, error);
        for (size_t other = index + 2; other < points.size(); ++other) {
            if (index == 0 && other + 1 == points.size())
                continue;
            require(!edgesMeet(a, b, points[other], points[(other + 1) % points.size()]), error);
        }
        if (index >= 1 && index + 1 < points.size())
            doubleArea += turn(points.front(), a, b);
    }
    require(std::abs(doubleArea) / 2 > panelEpsilon, error);
    return result;
}

QJsonArray panelMasks(const QJsonValue &raw)
{
    if (raw.isUndefined())
        return {};
    const QJsonArray input = raw.toArray();
    require(raw.isArray() && input.size() <= 64, QStringLiteral("每个面片最多可设置 64 个矩形蒙版"));
    QJsonArray result;
    const QString error = QStringLiteral("蒙版坐标超出面片的局部范围，或宽高小于 0.01 m");
    for (const QJsonValue &entry : input) {
        QJsonObject mask = entry.toObject();
        const double rawX = mask.value(QStringLiteral("x")).toDouble();
        const double rawY = mask.value(QStringLiteral("y")).toDouble();
        // The original editor rounds the two end points independently.
        const double width = mask.value(QStringLiteral("width")).toDouble();
        const double height = mask.value(QStringLiteral("height")).toDouble();
        require(width >= minimumInterval && height >= minimumInterval, error);
        normalizePoint(mask);
        const double right = tidy(rawX + width);
        const double top = tidy(rawY + height);
        const double normalizedWidth = tidy(right - mask.value(QStringLiteral("x")).toDouble());
        const double normalizedHeight = tidy(top - mask.value(QStringLiteral("y")).toDouble());
        require(right <= limit && top <= limit && normalizedWidth >= minimumInterval
                    && normalizedHeight >= minimumInterval, error);
        mask.insert(QStringLiteral("width"), normalizedWidth);
        mask.insert(QStringLiteral("height"), normalizedHeight);
        result.append(mask);
    }
    return result;
}

QJsonObject part(const QJsonObject &raw, QSet<QString> &used)
{
    const QString kind = raw.value(QStringLiteral("kind")).toString();
    const QJsonArray inputProfile = raw.value(QStringLiteral("profile")).toArray();
    require(inputProfile.size() >= 2 && inputProfile.size() <= 300,
            QStringLiteral("每个零件需要 2 到 300 个截面"));

    QJsonObject result = raw;
    keepFlag(result, QStringLiteral("mirror"));
    keepFlag(result, QStringLiteral("front"));
    result.insert(QStringLiteral("id"), uniqueId(raw.value(QStringLiteral("id")), used));
    result.insert(QStringLiteral("name"), label(raw.value(QStringLiteral("name")),
        kind == QStringLiteral("fairing") ? QStringLiteral("整流罩") : QStringLiteral("未命名零件")));
    result.insert(QStringLiteral("x"), numberOr(raw.value(QStringLiteral("x")), 0, -limit, limit));
    result.insert(QStringLiteral("y"), numberOr(raw.value(QStringLiteral("y")), 0, -limit, limit));
    result.insert(QStringLiteral("rotation"), numberOr(raw.value(QStringLiteral("rotation")), 0, -360, 360));

    const QJsonObject partMaterial = material(raw.value(QStringLiteral("material")), defaultMaterial());
    result.insert(QStringLiteral("material"), partMaterial);
    std::vector<QJsonObject> profile;
    profile.reserve(inputProfile.size());
    double maxWidth = 0;
    for (const QJsonValue &entry : inputProfile) {
        QJsonObject station = entry.toObject();
        station.insert(QStringLiteral("id"), uniqueId(station.value(QStringLiteral("id")), used));
        station.insert(QStringLiteral("y"), number(station.value(QStringLiteral("y")), -limit, limit));
        const double width = number(station.value(QStringLiteral("width")), 0.02, limit);
        station.insert(QStringLiteral("width"), width);
        maxWidth = std::max(maxWidth, width);
        if (station.value(QStringLiteral("material")).isObject())
            station.insert(QStringLiteral("material"), material(station.value(QStringLiteral("material")), partMaterial));
        else
            station.remove(QStringLiteral("material"));
        profile.push_back(station);
    }
    const auto y = [](const QJsonObject &station) { return station.value(QStringLiteral("y")).toDouble(); };
    std::sort(profile.begin(), profile.end(), [&y](const QJsonObject &a, const QJsonObject &b) { return y(a) < y(b); });
    QJsonArray stations;
    for (const QJsonObject &station : profile) {
        if (!stations.isEmpty())
            require(y(station) - y(stations.last().toObject()) >= minimumInterval - 1e-8,
                    QStringLiteral("各截面间距须至少为 0.01 m"));
        stations.append(station);
    }
    result.insert(QStringLiteral("profile"), stations);

    const QJsonValue inputDecals = raw.value(QStringLiteral("decals"));
    require(inputDecals.isArray() && inputDecals.toArray().size() <= 250, QStringLiteral("表面图形列表无效"));
    QJsonArray decals;
    for (const QJsonValue &entry : inputDecals.toArray())
        decals.append(decal(entry.toObject(), used));
    result.insert(QStringLiteral("decals"), decals);

    const QJsonValue originalMirror = raw.value(QStringLiteral("mirrorMaterial"));
    QJsonObject mirrored = originalMirror.toObject();
    if (originalMirror.isUndefined()) {
        const QJsonObject legacy = raw.value(QStringLiteral("mirrorShadow")).toObject();
        for (const QString &key : {QStringLiteral("shadow"), QStringLiteral("intensity"), QStringLiteral("flipX")}) {
            if (legacy.contains(key))
                mirrored.insert(key, legacy.value(key));
        }
    }
    result.remove(QStringLiteral("mirrorShadow"));
    result.remove(QStringLiteral("mirrorMaterial"));
    if (originalMirror.isObject() || !mirrored.isEmpty()) {
        QJsonObject settings = material(mirrored, {});
        if (mirrored.value(QStringLiteral("follow")).toBool())
            settings.insert(QStringLiteral("follow"), true);
        if (originalMirror.isObject() || !settings.isEmpty())
            result.insert(QStringLiteral("mirrorMaterial"), settings);
    }

    const QJsonValue originalAxis = raw.value(QStringLiteral("mirrorAxis"));
    if (!originalAxis.isUndefined()) {
        const QJsonObject axis = originalAxis.toObject();
        const QJsonValue x = axis.value(QStringLiteral("axisX"));
        const QJsonValue angle = axis.value(QStringLiteral("rotation"));
        require(x.isDouble() && std::isfinite(2 * x.toDouble()) && angle.isDouble()
                    && std::abs(angle.toDouble()) <= 360, QStringLiteral("油箱镜像轴无效"));
    }
    if (kind == QStringLiteral("panel")) {
        const QJsonArray vertices = panelVertices(raw.value(QStringLiteral("vertices")).toArray(), used);
        result.insert(QStringLiteral("vertices"), vertices);
        const QJsonArray masks = panelMasks(raw.value(QStringLiteral("panelMasks")));
        if (masks.isEmpty())
            result.remove(QStringLiteral("panelMasks"));
        else
            result.insert(QStringLiteral("panelMasks"), masks);
    } else if (kind == QStringLiteral("pipe")) {
        constexpr double rad = 3.14159265358979323846 / 180;
        const double length = y(profile.back()) - y(profile.front());
        const double bound = std::floor(std::min(150.0, 0.9 * length / (maxWidth / 2 * rad)) * 10000) / 10000;
        const double bend = numberOr(raw.value(QStringLiteral("bend")), 45, -150, 150);
        result.insert(QStringLiteral("bend"), std::clamp(bend, -bound, bound));
        const QJsonValue cap = raw.value(QStringLiteral("endCap"));
        if (cap == QStringLiteral("round") || cap == QStringLiteral("nose")) {
            if (raw.contains(QStringLiteral("endDiameter")))
                result.insert(QStringLiteral("endDiameter"), number(raw.value(QStringLiteral("endDiameter")), 0.02, limit));
        } else {
            result.remove(QStringLiteral("endCap"));
            result.remove(QStringLiteral("endDiameter"));
        }
    }
    return result;
}

QJsonObject symmetry(const QJsonValue &value, bool component)
{
    const auto error = component ? QStringLiteral("组件镜像设置无效") : QStringLiteral("镜像设置无效");
    require(value.isObject(), error);
    QJsonObject settings = value.toObject();
    const double extent = component ? 2 * limit : limit;
    settings.insert("axisX", numberIfPresent(settings.value("axisX"), 0, -extent, extent));
    if (component) {
        settings.insert("rotation", numberIfPresent(settings.value("rotation"), 0, -360, 360));
    } else {
        const QJsonValue flag = settings.value("autoMirror");
        require(flag.isUndefined() || flag.isBool(), error);
        settings.insert("autoMirror", flag.toBool());
    }
    return settings;
}

// Unlike editable part coordinates, game module parameters are never rounded.
bool moduleNumber(const QJsonValue &value, double low, double high)
{
    return value.isDouble() && std::isfinite(value.toDouble())
        && value.toDouble() >= low && value.toDouble() <= high;
}

bool objectId(const QJsonValue &value)
{
    const auto id = value.toString();
    return !id.trimmed().isEmpty() && id.size() <= 128;
}

QPointF modulePoint(const QJsonValue &value, const QString &error)
{
    const auto point = value.toObject();
    const auto x = point.value("x"), y = point.value("y");
    require(moduleNumber(x, -600, 600) && moduleNumber(y, -600, 600), error);
    return {x.toDouble(), y.toDouble()};
}

void optionalModuleNumber(const QJsonObject &object, const QString &key, double low, double high, const QString &error)
{
    require(!object.contains(key) || moduleNumber(object.value(key), low, high), error);
}

void optionalModulePoint(const QJsonObject &object, const QString &key, const QString &error)
{
    if (object.contains(key))
        modulePoint(object.value(key), error);
}

void optionalModuleFlag(const QJsonObject &object, const QString &key, const QString &error)
{
    require(!object.contains(key) || object.value(key).isBool(), error);
}

void keepList(QJsonObject &object, const QString &key, const QJsonArray &values)
{
    if (values.isEmpty())
        object.remove(key);
    else
        object.insert(key, values);
}

void validateActivation(const QJsonValue &value)
{
    const auto points = value.toArray();
    const auto error = QStringLiteral("激活区需要四个有效角点");
    require(points.size() == 4, error);
    QPointF corners[4];
    for (int i = 0; i < 4; ++i)
        corners[i] = modulePoint(points.at(i), error);
    bool clockwise = true, counterclockwise = true;
    for (int i = 0; i < 4; ++i) {
        const auto cross = turn(corners[i], corners[(i + 1) % 4], corners[(i + 2) % 4]);
        clockwise &= cross < -1e-8;
        counterclockwise &= cross > 1e-8;
    }
    require(clockwise || counterclockwise, QStringLiteral("激活区面积太小或轮廓无效"));
}

QJsonObject contourReference(const QJsonValue &value)
{
    auto face = value.toObject();
    auto edge = face.value("edge").toObject();
    require(objectId(face.value("partId")) && face.value("reflected").isBool() && face.value("edge").isObject(),
            QStringLiteral("轮廓边引用无效"));
    const auto kind = edge.value("kind").toString(), side = edge.value("side").toString();
    const bool panel = kind == "panel", longitudinal = side == "left" || side == "right";
    const bool profile = kind == "profile" && (longitudinal || side == "top" || side == "bottom");
    const auto error = QStringLiteral("轮廓边格式无效");
    require(profile || panel, error);
    if (panel || longitudinal) {
        require(objectId(edge.value("from")) && objectId(edge.value("to")) && edge.value("from") != edge.value("to"), error);
    } else {
        edge.remove("from");
        edge.remove("to");
    }
    if (panel)
        edge.remove("side");
    face.insert("edge", edge);
    return face;
}

QJsonObject attachmentSegment(const QJsonValue &value)
{
    auto edge = value.toObject();
    const auto error = QStringLiteral("连接边的端点无效");
    const auto start = modulePoint(edge.value("start"), error);
    const auto delta = modulePoint(edge.value("end"), error) - start;
    const auto width = std::hypot(delta.x(), delta.y());
    require(width >= .05 - 1e-8, QStringLiteral("连接边至少需要 0.05 m"));
    if (edge.contains("normal")) {
        const auto message = QStringLiteral("连接边法线必须垂直于边");
        const auto normal = modulePoint(edge.value("normal"), message);
        const auto magnitude = std::hypot(normal.x(), normal.y());
        const double alignment = magnitude ? (delta.x()*normal.y() - delta.y()*normal.x()) / (width*magnitude) : 0;
        require(std::abs(alignment) >= .999, message);
        const double sign = alignment > 0 ? 1 : -1;
        auto out = edge.value("normal").toObject();
        out.insert("x", -sign * delta.y() / width);
        out.insert("y", sign * delta.x() / width);
        edge.insert("normal", out);
    }
    return edge;
}

// De-duplicate by geometry only. Unknown metadata stays with the first occurrence.
QJsonArray edgeIdentity(const QJsonObject &face)
{
    if (face.contains("start")) {
        QJsonArray identity;
        for (const auto *key : {"start", "end", "normal"}) {
            const auto point = face.value(key).toObject();
            identity.append(point.value("x"));
            identity.append(point.value("y"));
        }
        return identity;
    }
    const auto edge = face.value("edge").toObject();
    return {face.value("partId"), face.value("reflected"), edge.value("kind"),
            edge.value("side"), edge.value("from"), edge.value("to")};
}

void normalizeDocking(QJsonObject &config)
{
    QJsonArray seen, faces;
    if (config.contains("face")) {
        const auto face = contourReference(config.value("face"));
        config.insert("face", face);
        seen.append(edgeIdentity(face));
    }
    if (config.contains("faces")) {
        const auto list = config.value("faces");
        require(list.isArray() && list.toArray().size() < 128, QStringLiteral("对接边列表无效"));
        for (const auto &item : list.toArray()) {
            const auto face = contourReference(item);
            const auto key = edgeIdentity(face);
            if (!seen.contains(key)) {
                faces.append(face);
                seen.append(key);
            }
        }
        keepList(config, "faces", faces);
    }
    if (config.contains("edge")) {
        const auto edge = attachmentSegment(config.value("edge"));
        require(edge.contains("normal"), QStringLiteral("对接边需要指定朝向"));
        config.insert("edge", edge);
    }
}

void normalizeEngine(QJsonObject &config)
{
    optionalModulePoint(config, "mount", QStringLiteral("发动机安装点坐标无效"));
    optionalModuleNumber(config, "mountWidth", .001, 1200, QStringLiteral("发动机安装宽度超出范围"));
    optionalModuleNumber(config, "gimbalAngle", 0, 30, QStringLiteral("偏转角超出范围"));
    const auto points = config.value("gimbalPoints");
    const auto error = QStringLiteral("喷口偏转点数据无效");
    require(points.isUndefined() || (points.isArray() && points.toArray().size() <= 16), error);
    for (const auto &p : points.toArray()) {
        modulePoint(p, error);
        const auto point = p.toObject();
        optionalModulePoint(point, "exit", error);
        optionalModuleNumber(point, "width", .001, 1200, QStringLiteral("喷口宽度超出范围"));
        for (const auto *key : {"partIds", "mirroredPartIds"}) {
            if (!point.contains(key))
                continue;
            const auto list = point.value(key);
            const auto ids = list.toArray();
            require(list.isArray() && ids.size() <= 500 && std::all_of(ids.constBegin(), ids.constEnd(), objectId),
                    QStringLiteral("偏转零件列表无效"));
        }
    }
    keepList(config, "gimbalPoints", points.toArray());
    const auto groups = config.value("activationGroups");
    require(groups.isUndefined() || (groups.isArray() && groups.toArray().size() <= 16),
            QStringLiteral("发动机分组列表无效"));
    QSet<QString> groupIds;
    QSet<int> assigned;
    QJsonArray result;
    for (const auto &item : groups.toArray()) {
        auto group = item.toObject();
        const auto id = group.value("id").toString(), name = group.value("name").toString();
        const auto indices = group.value("pointIndices"), zones = group.value("zones");
        require(objectId(id) && !groupIds.contains(id) && !name.trimmed().isEmpty() && name.size() <= 60
                && indices.isArray() && indices.toArray().size() <= points.toArray().size()
                && zones.isArray() && zones.toArray().size() <= 16, QStringLiteral("发动机分组的名称、喷口或激活区无效"));
        groupIds.insert(id);
        for (const auto &v : indices.toArray()) {
            const int index = v.toInt(-1);
            require(index >= 0 && index < points.toArray().size() && !assigned.contains(index),
                    QStringLiteral("一个喷口只能分配给一个发动机组"));
            assigned.insert(index);
        }
        for (const auto &zone : zones.toArray())
            validateActivation(zone);
        group.insert("name", name.trimmed());
        result.append(group);
    }
    keepList(config, "activationGroups", result);
}

void normalizeExhausts(QJsonObject &config, bool rcs)
{
    const auto list = config.value(rcs ? "nozzles" : "exhausts");
    const auto error = QStringLiteral("喷口列表无效");
    require(list.isUndefined() || (list.isArray() && list.toArray().size() <= 16), error);
    for (const auto &item : list.toArray()) {
        modulePoint(item, error);
        const auto point = item.toObject();
        optionalModuleNumber(point, "width", .001, 1200, QStringLiteral("喷口宽度超出范围"));
        if (!rcs) {
            optionalModuleNumber(point, "angle", -360, 360, QStringLiteral("尾焰角超出范围"));
            continue;
        }
        const auto dx = point.value("dx"), dy = point.value("dy");
        require(moduleNumber(dx, -600, 600) && moduleNumber(dy, -600, 600)
                && std::hypot(dx.toDouble(), dy.toDouble()) > 1e-8, QStringLiteral("姿控喷口需要有效的推力方向"));
        optionalModuleNumber(point, "length", .001, 1200, QStringLiteral("尾焰长度超出范围"));
        optionalModuleNumber(point, "thrust", .001, 100000, QStringLiteral("喷口推力超出范围"));
    }
}

void normalizeRcs(QJsonObject &config)
{
    normalizeExhausts(config, true);
    optionalModuleNumber(config, "torqueAngleThreshold", 0, 90, QStringLiteral("姿控喷口转向角范围无效"));
    const auto areas = config.value("activationAreas"), mirrors = config.value("activationAreaMirrors");
    const int count = areas.toArray().size();
    require(areas.isUndefined() || (areas.isArray() && count <= 16), QStringLiteral("姿控喷口激活区列表无效"));
    for (const auto &zone : areas.toArray())
        validateActivation(zone);
    keepList(config, "activationAreas", areas.toArray());
    const auto error = QStringLiteral("姿控喷口激活区镜像列表无效");
    require(mirrors.isUndefined() || (mirrors.isArray() && mirrors.toArray().size() <= count), error);
    QSet<int> seen;
    for (const auto &item : mirrors.toArray()) {
        const int index = item.toInt(-1);
        require(index >= 0 && index < count, error);
        seen.insert(index);
    }
    QJsonArray result;
    for (int i = 0; i < count; ++i)
        if (seen.contains(i)) result.append(i);
    keepList(config, "activationAreaMirrors", result);
}

QJsonObject gameModules(const QJsonValue &value)
{
    require(value.isObject(), QStringLiteral("零件功能列表格式无效"));
    QJsonObject modules = value.toObject();
    // Same defaults as gameModuleDefinitions. Module fields retain their full
    // precision, unlike positions in the part editor. Leave future modules intact.
    struct Field {
        const char *module, *key;
        double fallback, minimum, maximum;
        bool integer = false;
    };
    static const Field fields[] = {
        {"heatShield", "tolerance", 2, 0, 2, true}, {"control", "torque", 2, .001, 10000},
        {"parachute", "canopyCount", 1, 1, 3, true}, {"parachute", "canopyScale", 1, .25, 3},
        {"engine", "thrust", 105, .001, 100000}, {"engine", "isp", 280, .001, 100000},
        {"rcs", "thrust", .18, .001, 100000}, {"rcs", "isp", 120, .001, 100000},
        {"rcs", "propellant", .14, .001, 100000}, {"separator", "force", 40, .001, 10000},
        {"fuel", "capacity", 12, .001, 100000}, {"fuel", "amount", 12, 0, 100000},
        {"escapeTower", "thrust", 35, .001, 100000}, {"escapeTower", "isp", 200, .001, 100000},
        {"escapeTower", "propellant", .55, .001, 100000}
    };
    for (const auto &field : fields) {
        if (!modules.contains(field.module))
            continue;
        require(modules.value(field.module).isObject(), QStringLiteral("零件功能模块格式无效"));
        auto config = modules.value(field.module).toObject();
        const auto v = config.value(field.key);
        const bool amount = QLatin1StringView(field.key) == QLatin1StringView("amount");
        const double fallback = amount ? config.value("capacity").toDouble() : field.fallback;
        const double x = v.isUndefined() || v.isNull() ? fallback : v.toDouble(-1);
        require(x >= field.minimum && x <= field.maximum && (!field.integer || std::trunc(x) == x),
                QStringLiteral("零件功能参数超出范围"));
        require(!amount || x <= fallback, QStringLiteral("初始燃料不能超过容量"));
        config.insert(field.key, x);
        modules.insert(field.module, config);
    }
    for (const auto *name : {"engine", "rcs", "solar", "fairing", "separator", "docking", "parachute", "escapeTower"}) {
        const QString kind = QString::fromLatin1(name);
        if (!modules.contains(kind))
            continue;
        require(modules.value(kind).isObject(), QStringLiteral("零件功能模块格式无效"));
        auto config = modules.value(kind).toObject();
        const auto mode = config.value("activationMode");
        require(mode.isUndefined() || mode == "whole" || mode == "custom" || (kind == "docking" && mode == "edge"),
                QStringLiteral("点击范围模式无效"));
        if (config.contains("activation"))
            validateActivation(config.value("activation"));
        if (kind == "solar" && config.contains("activationOpen"))
            validateActivation(config.value("activationOpen"));
        if (kind == "engine") normalizeEngine(config);
        if (kind == "rcs") normalizeRcs(config);
        if (kind == "docking") normalizeDocking(config);
        if (kind == "fairing") optionalModuleFlag(config, "jettison", QStringLiteral("整流罩抛离设置无效"));
        if (kind == "parachute") optionalModulePoint(config, "position", QStringLiteral("降落伞位置坐标无效"));
        if (kind == "separator") {
            optionalModulePoint(config, "position", QStringLiteral("分离位置坐标无效"));
            optionalModuleNumber(config, "width", .001, 1200, QStringLiteral("分离宽度超出范围"));
            optionalModuleFlag(config, "activatedByLES", QStringLiteral("逃逸联动参数无效"));
        }
        if (kind == "escapeTower") {
            optionalModulePoint(config, "position", QStringLiteral("逃逸塔推力点坐标无效"));
            normalizeExhausts(config, false);
            optionalModuleFlag(config, "orangeFlame", QStringLiteral("逃逸塔尾焰颜色设置无效"));
            optionalModuleFlag(config, "poweredJettison", QStringLiteral("正常抛塔点火设置无效"));
        }
        modules.insert(kind, config);
    }
    QJsonObject engine = modules.value("engine").toObject();
    if (engine.contains("flame")) {
        const QString message = QStringLiteral("尾焰样式或尺寸超出范围");
        require(engine.value("flame").isObject(), QStringLiteral("尾焰参数格式无效"));
        auto flame = engine.value("flame").toObject();
        if (!flame.contains("style"))
            flame.insert("style", "frontier");
        const auto style = flame.value("style").toString();
        require(style == "frontier" || style == "vacuum" || style == "valiant", message);
        for (const QString &key : {QStringLiteral("widthScale"), QStringLiteral("lengthScale")}) {
            const double scale = flame.contains(key) ? flame.value(key).toDouble() : 1;
            require(scale >= .1 && scale <= 5, message);
            flame.insert(key, scale);
        }
        engine.insert("flame", flame);
        modules.insert("engine", engine);
    }
    return modules;
}

QJsonObject attachments(const QJsonValue &value)
{
    require(value.isObject(), QStringLiteral("装配连接数据无效"));
    auto result = value.toObject();
    for (const QString &field : {QStringLiteral("snaps"), QStringLiteral("edges")}) {
        const auto list = result.value(field);
        require(list.isUndefined() || (list.isArray() && list.toArray().size() <= 128),
                QStringLiteral("吸附点或连接边列表无效"));
    }
    QJsonArray snaps, edges;
    for (const auto &entry : result.value("snaps").toArray()) {
        const auto point = entry.toObject();
        const auto x = point.value("x"), y = point.value("y");
        require(x.isDouble() && y.isDouble() && std::abs(x.toDouble()) <= 600 && std::abs(y.toDouble()) <= 600,
                QStringLiteral("吸附点或连接边列表无效"));
        const auto nearby = [&](const QJsonValue &other) {
            const auto existing = other.toObject();
            return std::hypot(existing.value("x").toDouble() - x.toDouble(),
                              existing.value("y").toDouble() - y.toDouble()) < .05 - 1e-8;
        };
        if (std::none_of(snaps.constBegin(), snaps.constEnd(), nearby))
            snaps.append(entry);
    }
    QJsonArray seen;
    for (const auto &item : result.value("edges").toArray()) {
        const auto raw = item.toObject();
        const auto edge = raw.contains("start") || raw.contains("end") ? attachmentSegment(item) : contourReference(item);
        const auto identity = edgeIdentity(edge);
        if (!seen.contains(identity)) {
            edges.append(edge);
            seen.append(identity);
        }
    }
    if (snaps.isEmpty() && edges.isEmpty()) {
        result.remove("snaps");
        result.remove("edges");
    } else {
        result.insert("snaps", snaps);
        result.insert("edges", edges);
    }
    return result;
}

QJsonObject packGeometry(const QJsonValue &value)
{
    require(value.isObject(), QStringLiteral("Pack 装配几何数据无效"));
    auto geometry = value.toObject();
    const auto point = [](const QJsonValue &v) {
        auto out = v.toObject();
        out.insert("x", number(out.value("x"), -3 * limit, 3 * limit));
        out.insert("y", number(out.value("y"), -3 * limit, 3 * limit));
        return out;
    };
    const auto polygon = [&point](const QJsonValue &v) {
        const auto vertices = v.toArray();
        require(vertices.size() >= 3 && vertices.size() <= 300, QStringLiteral("Pack 碰撞轮廓无效"));
        QJsonArray result;
        for (const auto &vertex : vertices)
            result.append(point(vertex));
        return result;
    };
    if (geometry.contains("origin"))
        geometry.insert("origin", point(geometry.value("origin")));
    if (geometry.contains("collision"))
        geometry.insert("collision", polygon(geometry.value("collision")));
    if (geometry.contains("collisionPieces")) {
        const auto pieces = geometry.value("collisionPieces");
        require(pieces.isArray() && pieces.toArray().size() <= 64, QStringLiteral("Pack 碰撞体列表无效"));
        QJsonArray result;
        for (const auto &piece : pieces.toArray())
            result.append(polygon(piece));
        geometry.insert("collisionPieces", result);
    }
    if (geometry.contains("mass"))
        geometry.insert("mass", number(geometry.value("mass"), .001, 100000));
    if (geometry.contains("recoveryContact")) {
        auto contact = geometry.value("recoveryContact").toObject();
        const auto role = contact.value("role"), mount = contact.value("mountOnly");
        const auto boxes = contact.value("boxes").toArray();
        require((role == "hook" || role == "pad") && (role != "hook" || contact.value("trackId").isString())
                && (mount.isUndefined() || (role == "pad" && mount.isBool())) && boxes.size() == 2,
                QStringLiteral("回收碰撞设置无效"));
        if (role != "hook") contact.remove("trackId");
        if (!mount.toBool()) contact.remove("mountOnly");
        QJsonArray normalized;
        for (const auto &box : boxes) {
            auto record = point(box);
            for (const auto *key : {"width", "height"})
                record.insert(key, number(record.value(key), .05, limit));
            normalized.append(record);
        }
        contact.insert("boxes", normalized);
        geometry.insert("recoveryContact", contact);
    }
    if (geometry.contains("foregroundPartIds")) {
        const auto ids = geometry.value("foregroundPartIds");
        const auto message = QStringLiteral("Pack 前景零件列表无效");
        require(ids.isArray() && ids.toArray().size() <= 2000, message);
        QSet<QString> seen;
        for (const auto &id : ids.toArray()) {
            require(id.isString() && !seen.contains(id.toString()), message);
            seen.insert(id.toString());
        }
    }
    if (geometry.contains("motionControls")) {
        const auto controls = geometry.value("motionControls");
        require(controls.isArray() && controls.toArray().size() <= 16, QStringLiteral("Pack 动画控制列表无效"));
        static const QRegularExpression identifier(QStringLiteral("\\A[a-z][a-z0-9_]{0,31}\\z"));
        QSet<QString> seen, assigned;
        QJsonArray result;
        for (const auto &item : controls.toArray()) {
            auto control = item.toObject();
            const auto id = control.value("id").toString();
            const auto tracks = control.value("trackIds").toArray(), zones = control.value("zones").toArray();
            require(identifier.match(id).hasMatch() && !seen.contains(id) && !tracks.isEmpty()
                    && !zones.isEmpty() && zones.size() <= 16, QStringLiteral("Pack 动画控制设置无效"));
            seen.insert(id);
            for (const auto &track : tracks) {
                require(track.isString() && !assigned.contains(track.toString()),
                        QStringLiteral("动画轨道只能分配给一个控制区域"));
                assigned.insert(track.toString());
            }
            QJsonArray normalized;
            for (const auto &zone : zones)
                normalized.append(polygon(zone));
            control.insert("zones", normalized);
            control.insert("name", label(control.value("name"), id));
            result.append(control);
        }
        geometry.insert("motionControls", result);
    }
    for (const QString &key : {QStringLiteral("bodySort"), QStringLiteral("foregroundSort"),
                               QStringLiteral("fairingExteriorSort")}) {
        if (!geometry.contains(key))
            continue;
        const auto field = geometry.value(key);
        const bool body = key == QStringLiteral("bodySort");
        require(field.isDouble() && field.toDouble() == field.toInt(), QStringLiteral("Pack 显示图层无效"));
        number(field, body ? -16 : 0, body ? 16 : 128);
    }
    require(!geometry.contains("skipBuildCollider") || geometry.value("skipBuildCollider").isBool(),
            QStringLiteral("Pack 建造碰撞设置无效"));
    return geometry;
}

QJsonArray assemblies(const QJsonValue &raw, const QSet<QString> &partIds, QSet<QString> &used, bool groups)
{
    if (raw.isUndefined())
        return {};
    const QString error = groups ? QStringLiteral("零件组合列表无效") : QStringLiteral("组件列表无效");
    require(raw.isArray(), error);
    QSet<QString> remaining = partIds;
    QJsonArray result;
    for (const QJsonValue &item : raw.toArray()) {
        QJsonObject entry = item.toObject();
        const QJsonValue members = entry.value(QStringLiteral("memberIds"));
        require(members.isArray() && (!groups || members.toArray().size() >= 2), error);
        for (const QJsonValue &id : members.toArray()) {
            require(id.isString() && remaining.remove(id.toString()),
                    QStringLiteral("装配成员必须是唯一且存在的零件"));
        }
        entry.insert(QStringLiteral("id"), uniqueId(entry.value(QStringLiteral("id")), used));
        entry.insert(QStringLiteral("name"), label(entry.value(QStringLiteral("name")),
            groups ? QStringLiteral("零件组合") : QStringLiteral("组件")));
        if (groups) {
            normalizePoint(entry);
            entry.insert("rotation", number(entry.value("rotation"), -360, 360));
            keepFlag(entry, QStringLiteral("mirror"));
        } else {
            entry.insert("x", numberIfPresent(entry.value("x"), 0, -limit, limit));
            entry.insert("y", numberIfPresent(entry.value("y"), 0, -limit, limit));
            entry.insert("rotation", numberIfPresent(entry.value("rotation"), 0, -360, 360));
            if (entry.contains("symmetry"))
                entry.insert("symmetry", symmetry(entry.value("symmetry"), true));
            require(!entry.contains("hidden") || entry.value("hidden").isBool(), QStringLiteral("装配零件的隐藏状态无效"));
            keepFlag(entry, QStringLiteral("hidden"));
            if (entry.value("parentId").isNull())
                entry.remove("parentId");
            if (entry.contains("gameModules")) {
                const auto modules = gameModules(entry.value("gameModules"));
                if (modules.isEmpty())
                    entry.remove("gameModules");
                else
                    entry.insert("gameModules", modules);
            }
            if (entry.contains("attachments")) {
                const auto data = attachments(entry.value("attachments"));
                if (data.isEmpty())
                    entry.remove("attachments");
                else
                    entry.insert("attachments", data);
            }
            if (entry.contains("packGeometry"))
                entry.insert("packGeometry", packGeometry(entry.value("packGeometry")));
        }
        result.append(entry);
    }
    return result;
}

bool usableContour(const QJsonObject &part, const QJsonObject &edge)
{
    const bool panel = part.value("kind") == "panel", pipe = part.value("kind") == "pipe";
    if (part.isEmpty() || panel != (edge.value("kind") == "panel"))
        return false;
    const auto vertices = part.value(panel ? "vertices" : "profile").toArray();
    if (vertices.size() < 2)
        return false;
    constexpr double minWidth = .05 - 1e-8;
    const auto side = edge.value("side");
    if (!panel) {
        if (side == "top")
            return vertices.last().toObject().value("width").toDouble() >= minWidth;
        if (side == "bottom")
            return !(pipe && part.contains("endCap")) && vertices.first().toObject().value("width").toDouble() >= minWidth;
        if (pipe && part.value("bend").toDouble() != 0)
            return false;
    }
    for (int i = 0; i < vertices.size() - (panel ? 0 : 1); ++i) {
        const auto a = vertices.at(i).toObject(), b = vertices.at((i + 1) % vertices.size()).toObject();
        if (a.value("id") != edge.value("from") || b.value("id") != edge.value("to"))
            continue;
        const double dx = panel ? a.value("x").toDouble() - b.value("x").toDouble()
                                : (a.value("width").toDouble() - b.value("width").toDouble()) / 2;
        return std::hypot(dx, a.value("y").toDouble() - b.value("y").toDouble()) >= minWidth;
    }
    return false;
}

void pruneModuleGeometry(QJsonArray &components, const QJsonArray &parts, const QJsonArray &groups)
{
    if (components.isEmpty())
        return;
    QHash<QString, QJsonObject> byId;
    QSet<QString> mirrored;
    for (const auto &item : parts) {
        const auto part = item.toObject();
        const auto id = part.value("id").toString();
        byId.insert(id, part);
        if (part.value("mirror").toBool()) mirrored.insert(id);
    }
    for (const auto &item : groups) {
        const auto group = item.toObject();
        if (group.value("mirror").toBool())
            for (const auto &id : group.value("memberIds").toArray()) mirrored.insert(id.toString());
    }
    for (int i = 0; i < components.size(); ++i) {
        auto component = components.at(i).toObject();
        auto modules = component.value("gameModules").toObject();
        QSet<QString> members;
        for (const auto &member : component.value("memberIds").toArray())
            members.insert(member.toString());
        const auto valid = [&](const QJsonObject &face) {
            const auto id = face.value("partId").toString();
            return members.contains(id) && (!face.value("reflected").toBool() || mirrored.contains(id))
                && usableContour(byId.value(id), face.value("edge").toObject());
        };
        auto engine = modules.value("engine").toObject();
        auto points = engine.value("gimbalPoints").toArray();
        if (!points.isEmpty()) {
            for (const auto *key : {"partIds", "mirroredPartIds"}) {
                QSet<QString> available = members;
                if (QLatin1StringView(key) == QLatin1StringView("mirroredPartIds")) available.intersect(mirrored);
                for (int j = 0; j < points.size(); ++j) {
                    auto point = points.at(j).toObject();
                    QJsonArray ids;
                    for (const auto &item : point.value(key).toArray())
                        if (available.remove(item.toString())) ids.append(item);
                    keepList(point, key, ids);
                    points[j] = point;
                }
            }
            engine.insert("gimbalPoints", points);
            modules.insert("engine", engine);
        }
        if (modules.contains("docking")) {
            auto docking = modules.value("docking").toObject();
            if (docking.contains("face") && !valid(docking.value("face").toObject()))
                docking.remove("face");
            QJsonArray faces;
            for (const auto &face : docking.value("faces").toArray())
                if (valid(face.toObject())) faces.append(face);
            if (!docking.contains("face") && !docking.contains("edge") && !faces.isEmpty()) {
                docking.insert("face", faces.takeAt(0));
                docking.remove("activation");
                docking.remove("activationMode");
            }
            keepList(docking, "faces", faces);
            modules.insert("docking", docking);
        }
        if (!modules.isEmpty()) component.insert("gameModules", modules);
        auto contacts = component.value("attachments").toObject();
        if (!contacts.value("edges").toArray().isEmpty()) {
            QJsonArray edges;
            for (const auto &item : contacts.value("edges").toArray())
                if (item.toObject().contains("start") || valid(item.toObject())) edges.append(item);
            contacts.insert("edges", edges);
            if (edges.isEmpty() && contacts.value("snaps").toArray().isEmpty()) {
                contacts.remove("snaps");
                contacts.remove("edges");
            }
            if (contacts.isEmpty()) component.remove("attachments");
            else component.insert("attachments", contacts);
        }
        components[i] = component;
    }
}

QJsonObject recoveryCable(const QJsonValue &raw, const QJsonArray &components)
{
    auto cable = raw.toObject();
    // Unknown future formats must survive a trip through this editor.
    if (cable.value("version").toInt() > 1)
        return cable;
    if (cable.value("version") != 1)
        return {};
    for (const auto *key : {"shipComponentId", "cableComponentId", "hookComponentId", "deckPartId", "ropePartId"})
        if (!objectId(cable.value(key))) return {};
    const auto ship = cable.value("shipComponentId").toString(), rope = cable.value("cableComponentId").toString();
    const auto stages = cable.value("stageComponentIds").toArray(), anchors = cable.value("anchorPartIds").toArray();
    if (stages.isEmpty() || stages.size() > 2000 || anchors.size() != 2
        || !std::all_of(anchors.constBegin(), anchors.constEnd(), objectId)
        || !std::all_of(stages.constBegin(), stages.constEnd(), objectId)
        || stages.contains(ship) || stages.contains(rope)
        || QSet<QString>{ship, rope, cable.value("hookComponentId").toString()}.size() != 3
        || QSet<QString>{cable.value("deckPartId").toString(), cable.value("ropePartId").toString(),
                         anchors[0].toString(), anchors[1].toString()}.size() != 4)
        return {};
    const auto linked = [&](const QJsonValue &value) {
        const auto id = value.toObject().value("id");
        return id == ship || id == rope;
    };
    if (std::none_of(components.constBegin(), components.constEnd(), linked))
        return {};
    QSet<QString> seen;
    QJsonArray uniqueStages;
    for (const auto &id : stages) {
        if (!seen.contains(id.toString())) uniqueStages.append(id);
        seen.insert(id.toString());
    }
    cable.insert("stageComponentIds", uniqueStages);
    if (cable.value("artworkVersion") != 2)
        cable.remove("artworkVersion");
    auto tuning = cable.value("tuning").toObject();
    struct Setting { const char *name; double fallback, low, high; };
    static const Setting settings[] = {
        {"stiffness",120,.1,2000}, {"damping",28,0,180}, {"payoutSpeed",2,.1,12},
        {"maxExtension",4,.1,300}, {"maxSpeed",10,.1,100}
    };
    for (const auto &setting : settings) {
        const auto value = tuning.value(setting.name).toDouble(setting.fallback);
        tuning.insert(setting.name, tidy(std::clamp(value, setting.low, setting.high)));
    }
    cable.insert("tuning", tuning);
    return cable;
}

void validateAssemblyLinks(const QJsonArray &components, const QJsonArray &groups)
{
    QHash<QString, QString> parents;
    QHash<QString, QString> owner;
    for (const QJsonValue &item : components) {
        const QJsonObject component = item.toObject();
        const QString id = component.value(QStringLiteral("id")).toString();
        const QJsonValue parent = component.value(QStringLiteral("parentId"));
        require(parent.isUndefined() || parent.isNull() || (parent.isString() && !parent.toString().isEmpty()),
                QStringLiteral("装配零件父级无效"));
        parents.insert(id, parent.toString());
        for (const QJsonValue &member : component.value(QStringLiteral("memberIds")).toArray())
            owner.insert(member.toString(), id);
    }
    QSet<QString> resolved;
    for (auto it = parents.cbegin(); it != parents.cend(); ++it) {
        QSet<QString> path;
        for (QString next = it.key(); !next.isEmpty() && !resolved.contains(next); next = parents.value(next)) {
            require(parents.contains(next) && !path.contains(next),
                    QStringLiteral("装配零件父级不存在或形成循环"));
            path.insert(next);
        }
        resolved.unite(path);
    }
    for (const QJsonValue &group : groups) {
        const QJsonArray members = group.toObject().value(QStringLiteral("memberIds")).toArray();
        const QString firstOwner = owner.value(members.first().toString());
        for (const QJsonValue &id : members) {
            require(owner.value(id.toString()) == firstOwner,
                    QStringLiteral("编组成员必须位于同一组件，或全部未分配组件"));
        }
    }
}

void importFolders(QJsonObject &project, QJsonArray &components, QSet<QString> &used)
{
    QHash<QString, QString> folderIds;
    const auto value = project.take("assemblyFolders");
    require(value.isUndefined() || value.isArray(), QStringLiteral("装配文件夹列表无效"));
    QJsonArray folders;
    for (const auto &item : value.toArray()) {
        require(item.isObject(), QStringLiteral("装配文件夹无效"));
        auto folder = item.toObject();
        const auto oldId = folder.value("id").toString();
        const auto id = uniqueId(folder.value("id"), used);
        if (!oldId.trimmed().isEmpty() && oldId.size() <= 128 && !folderIds.contains(oldId))
            folderIds.insert(oldId, id);
        folder.insert("id", id);
        folder.insert("name", label(folder.value("name"), QStringLiteral("装配文件夹")));
        keepFlag(folder, QStringLiteral("collapsed"));
        keepFlag(folder, QStringLiteral("hidden"));
        folders.append(folder);
    }
    if (!folders.isEmpty())
        project.insert("assemblyFolders", folders);
    for (qsizetype i = 0; i < components.size(); ++i) {
        auto entry = components.at(i).toObject();
        if (!entry.contains("folderId"))
            continue;
        const QString original = entry.take("folderId").toString();
        if (!entry.contains("parentId") && folderIds.contains(original))
            entry.insert("folderId", folderIds.value(original));
        components.replace(i, entry);
    }
}

QJsonObject normalizeAnimation(const QJsonValue &value, const QJsonArray &components)
{
    QJsonObject animation = value.toObject();
    const auto duration = animation.value("duration");
    const auto tracks = animation.value("tracks");
    require(tracks.isArray() && (duration.isUndefined() || duration.isNull() || duration.isDouble()),
            QStringLiteral("太阳翼动画格式无效"));
    require(tracks.toArray().size() <= 64, QStringLiteral("太阳翼轨道最多 64 条"));
    animation.insert("duration", tidy(std::clamp(duration.toDouble(2), .1, 60.)));
    QSet<QString> ids;
    for (const auto &item : components)
        ids.insert(item.toObject().value("id").toString());
    QHash<QString, QString> parents;
    QJsonArray output;
    for (const auto &item : tracks.toArray()) {
        auto track = item.toObject();
        const auto id = track.value("componentId").toString();
        require(ids.contains(id), QStringLiteral("太阳翼轨道引用了不存在的装配零件"));
        require(!parents.contains(id), QStringLiteral("一个装配零件只能拥有一条太阳翼轨道"));
        if (!track.contains("parentId"))
            track.insert("parentId", QJsonValue::Null);
        const auto parent = track.value("parentId");
        require(parent.isNull() || !parent.toString().isEmpty(), QStringLiteral("太阳翼父铰链需要指向另一条轨道"));
        parents.insert(id, parent.toString());
        if (!parent.isNull() || !track.value("fixedToBody").toBool())
            track.remove("fixedToBody");
        normalizePoint(track);
        const auto keys = track.value("keys").toArray();
        require(!keys.isEmpty() && keys.size() <= 64, QStringLiteral("每条太阳翼轨道需要 1 至 64 个关键帧"));
        const auto hinge = track.value("hingeType").toString();
        const bool parallel = hinge == "parallelogram";
        if (hinge == "fold")
            track.insert("axisAngle", numberOr(track.value("axisAngle"), 90, -360, 360));
        QMap<double, QJsonObject> sorted;
        for (const auto &original : keys) {
            auto frame = original.toObject();
            const double t = number(frame.value("t"), 0, 1);
            frame.insert("t", t);
            frame.insert("x", numberOr(frame.value("x"), 0, -limit, limit));
            frame.insert("y", numberOr(frame.value("y"), 0, -limit, limit));
            frame.insert("rotation", numberOr(frame.value("rotation"), 0, parallel ? 0 : -360, parallel ? 90 : 360));
            const double scale = numberOr(frame.value("scaleX"), 1, -1, 1);
            frame.insert("scaleX", scale);
            require(!frame.contains("visible") || frame.value("visible").isBool(), QStringLiteral("太阳翼关键帧的可见性无效"));
            frame.insert("visible", frame.value("visible").toBool(true));
            if (hinge == "fold" || frame.contains("foldAngle")) {
                const double angle = tidy(std::acos(scale) / (3.14159265358979323846 / 180));
                frame.insert("foldAngle", numberIfPresent(frame.value("foldAngle"), angle, 0, 180));
            }
            sorted.insert(t, frame);
        }
        QJsonArray frames;
        for (const auto &frame : std::as_const(sorted))
            frames.append(frame);
        track.insert("keys", frames);
        output.append(track);
    }
    for (auto it = parents.constBegin(); it != parents.constEnd(); ++it) {
        QSet<QString> path;
        for (QString id = it.key(); !id.isEmpty(); id = parents.value(id)) {
            require(parents.contains(id), QStringLiteral("太阳翼父铰链需要指向另一条轨道"));
            require(!path.contains(id), QStringLiteral("太阳翼铰链不能互相循环引用"));
            path.insert(id);
        }
    }
    animation.insert("tracks", output);
    return animation;
}

} // namespace

QJsonObject NativePartProject::load(const QByteArray &contents, QString *error)
{
    if (error)
        error->clear();
    try {
        QJsonParseError parseError;
        const QJsonDocument document = QJsonDocument::fromJson(contents, &parseError);
        require(parseError.error == QJsonParseError::NoError && document.isObject(),
                QStringLiteral("无法读取项目 JSON"));
        const QJsonObject raw = document.object();
        const QJsonValue version = raw.value(QStringLiteral("version"));
        QJsonObject project;
        QJsonArray input;
        if (version == 1) {
            input.append(QJsonObject{{QStringLiteral("name"), raw.value(QStringLiteral("name"))},
                                     {QStringLiteral("profile"), raw.value(QStringLiteral("profile"))},
                                     {QStringLiteral("material"), raw.value(QStringLiteral("material"))},
                                     {QStringLiteral("decals"), raw.value(QStringLiteral("decals"))}});
        } else {
            require(version == 2 && raw.value(QStringLiteral("parts")).isArray(),
                    QStringLiteral("需要本编辑器导出的版本 1 或 2 项目"));
            input = raw.value(QStringLiteral("parts")).toArray();
            require(input.size() <= 2000, QStringLiteral("一个项目最多 2000 个零件"));
            project = raw;
        }

        QSet<QString> used;
        QSet<QString> partIds;
        QSet<QString> originalIds;
        QSet<QString> ambiguous;
        QJsonArray parts;
        for (const QJsonValue &entry : input) {
            const QJsonObject rawPart = entry.toObject();
            const QJsonObject normalized = part(rawPart, used);
            const QString originalId = rawPart.value(QStringLiteral("id")).toString();
            if (!originalId.isEmpty() && originalIds.contains(originalId))
                ambiguous.insert(originalId);
            originalIds.insert(originalId);
            partIds.insert(normalized.value(QStringLiteral("id")).toString());
            parts.append(normalized);
        }
        partIds.subtract(ambiguous);
        project.insert(QStringLiteral("version"), 2);
        project.insert(QStringLiteral("name"), label(raw.value(QStringLiteral("name")),
            version == 1 ? QStringLiteral("未命名零件") : QStringLiteral("未命名项目")));
        project.insert(QStringLiteral("parts"), parts);

        const QJsonArray groups = assemblies(project.value(QStringLiteral("groups")), partIds, used, true);
        QJsonArray components = assemblies(project.value(QStringLiteral("components")), partIds, used, false);
        validateAssemblyLinks(components, groups);
        pruneModuleGeometry(components, parts, groups);
        importFolders(project, components, used);
        if (!groups.isEmpty())
            project.insert(QStringLiteral("groups"), groups);
        else
            project.remove("groups");
        if (!components.isEmpty())
            project.insert(QStringLiteral("components"), components);
        else
            project.remove("components");

        keepFlag(project, QStringLiteral("customLayerOrder"));
        keepFlag(project, QStringLiteral("decalsOnTop"), false);
        if (project.contains("symmetry"))
            project.insert("symmetry", symmetry(project.value("symmetry"), false));
        if (project.contains("animation"))
            project.insert("animation", normalizeAnimation(project.value("animation"), components));
        if (project.contains("recoveryCable")) {
            const auto cable = recoveryCable(project.value("recoveryCable"), components);
            if (cable.isEmpty())
                project.remove("recoveryCable");
            else
                project.insert("recoveryCable", cable);
        }

        // Fields for editing modes that have yet to move to Qt remain in the document.
        if (project.contains(QStringLiteral("reference"))) {
            QJsonObject reference = raw.value(QStringLiteral("reference")).toObject();
            require(raw.value("reference").isObject() &&
                    (!reference.contains("visible") || reference.value("visible").isBool()), QStringLiteral("参考图设置无效"));
            reference.insert("name", label(reference.value("name"), QStringLiteral("参考图")));
            reference.insert("visible", reference.value("visible").toBool(true));
            reference.insert(QStringLiteral("src"), imageSource(reference.value(QStringLiteral("src")), 1024 * 1024));
            normalizePoint(reference);
            reference.insert(QStringLiteral("width"), number(reference.value(QStringLiteral("width")), 0.005, 2 * limit));
            reference.insert(QStringLiteral("height"), number(reference.value(QStringLiteral("height")), 0.005, 2 * limit));
            reference.insert(QStringLiteral("rotation"), numberIfPresent(reference.value(QStringLiteral("rotation")), 0, -360, 360));
            reference.insert(QStringLiteral("opacity"), number(reference.value(QStringLiteral("opacity")), 0, 1));
            project.insert(QStringLiteral("reference"), reference);
        }
        return project;
    } catch (const InvalidProject &failure) {
        if (error)
            *error = failure.message;
        return {};
    }
}

QJsonObject NativePartProject::makeDefault()
{
    const QString name = QStringLiteral("油箱零件");
    const QJsonObject defaults = catalog().value(QStringLiteral("default")).toObject();
    const double width = defaults.value(QStringLiteral("width")).toDouble(2);
    const double height = defaults.value(QStringLiteral("height")).toDouble(4);
    const QJsonArray stations{QJsonObject{{QStringLiteral("id"), newId()}, {QStringLiteral("y"), 0},
                                          {QStringLiteral("width"), width}},
                              QJsonObject{{QStringLiteral("id"), newId()}, {QStringLiteral("y"), height},
                                          {QStringLiteral("width"), width}}};
    const QJsonObject tank{{QStringLiteral("id"), newId()}, {QStringLiteral("name"), name},
                           {QStringLiteral("x"), 0}, {QStringLiteral("y"), 0}, {QStringLiteral("rotation"), 0},
                           {QStringLiteral("profile"), stations}, {QStringLiteral("material"), defaultMaterial()},
                           {QStringLiteral("decals"), QJsonArray{}}};
    return {{QStringLiteral("version"), 2}, {QStringLiteral("name"), name},
            {QStringLiteral("parts"), QJsonArray{tank}}};
}
