#include "referenceplacement.h"
#include "nativepartproject.h"

#include <QHash>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QSet>
#include <QTransform>
#include <cmath>
#include <limits>

namespace {

// Only an absent key may take the default. Explicit nulls, booleans and strings fail range checks.
double field(const QJsonObject &object, const QString &key, double fallback = std::numeric_limits<double>::quiet_NaN())
{
    const auto value = object.value(key);
    return value.isUndefined() ? fallback : value.toDouble(std::numeric_limits<double>::quiet_NaN());
}

// Remove subtraction noise at the native size limits (e.g. 0.3 - 0.1).
double meters(double value)
{
    return std::round(value * 1e12) / 1e12;
}

}

QJsonArray ReferencePlacement::build(const QJsonObject &reference, const QJsonArray &detections, QString *error)
{
    auto fail = [error](const QString &reason) {
        if (error)
            *error = reason;
        return QJsonArray{};
    };
    if (detections.isEmpty() || detections.size() > 10)
        return fail(QStringLiteral("一次需要放置 1 到 10 个零件"));

    const double x = field(reference, "x"), y = field(reference, "y");
    const double w = field(reference, "width"), h = field(reference, "height");
    const double angle = field(reference, "rotation", 0);
    if (!(std::abs(x) <= 200 && std::abs(y) <= 200 && std::abs(angle) <= 360 &&
          w >= .005 && w <= 400 && h >= .005 && h <= 400))
        return fail(QStringLiteral("参考图位置、尺寸或角度无效"));

    // Same pose as paintReference. Image Y increases downwards, world Y upwards.
    QTransform image;
    image.translate(x, y);
    image.rotate(angle);
    const double side = reference.value("reflected").toBool() ? -1 : 1;
    image.scale(side * w, -h);

    static const QHash<QString, QString> labels{{"tank", "油箱"}, {"panel", "面片"},
                                               {"pipe", "管路油箱"}, {"fairing", "整流罩"}};
    static const QSet<QString> fields{"kind", "name", "left", "right", "top", "bottom",
                                      "rotation_deg", "top_ratio", "bottom_ratio"};
    static const QRegularExpression badName(QStringLiteral("[<>\\p{Cc}]"));
    QJsonArray parts;
    for (const auto &entry : detections) {
        const auto invalid = [&](const QString &reason) {
            return fail(QStringLiteral("第 %1 个零件：%2").arg(parts.size() + 1).arg(reason));
        };
        const auto box = entry.toObject();
        const auto kind = box.value("kind").toString();
        if (!labels.contains(kind))
            return invalid(QStringLiteral("类型须为 tank、panel、pipe 或 fairing"));
        for (auto it = box.begin(); it != box.end(); ++it)
            if (!fields.contains(it.key()))
                return invalid(QStringLiteral("包含未允许的字段"));
        const QString name = box.contains("name") ? box.value("name").toString()
                                                  : labels.value(kind) + " " + QString::number(parts.size() + 1);
        if (name.size() > 80 || name.trimmed().isEmpty() || badName.match(name).hasMatch())
            return invalid(QStringLiteral("名称为空、过长或含有非法字符"));

        const double left = field(box, "left"), right = field(box, "right");
        const double top = field(box, "top"), bottom = field(box, "bottom");
        if (!(0 <= left && left < right && right <= 1 && 0 <= top && top < bottom && bottom <= 1))
            return invalid(QStringLiteral("识别框须在 0 到 1 内，且左小于右、上小于下"));
        const double rotation = field(box, "rotation_deg", 0);
        if (!(std::abs(rotation) <= 360))
            return invalid(QStringLiteral("相对角度须在 -360° 到 360° 之间"));
        if ((kind == "panel" || kind == "pipe") && (box.contains("top_ratio") || box.contains("bottom_ratio")))
            return invalid(QStringLiteral("只有油箱和整流罩可指定上下宽度比例"));
        const double topRatio = field(box, "top_ratio", kind == "fairing" ? .5 : 1);
        const double bottomRatio = field(box, "bottom_ratio", 1);
        if (!(topRatio > 0 && topRatio <= 1 && bottomRatio > 0 && bottomRatio <= 1))
            return invalid(QStringLiteral("截面宽度比例须大于 0 且不超过 1"));

        const double width = (right - left) * w, height = meters((bottom - top) * h);
        const double base = meters(width * bottomRatio), tip = meters(width * topRatio);
        if (height < .01 || height > 200 || base < .02 || base > 200 || tip < .02 || tip > 200)
            return invalid(QStringLiteral("高度须为 0.01 至 200 米，上下宽度须为 0.02 至 200 米"));

        // The editor anchors a profile at its bottom center. Rotate about the box center first.
        const QPointF center = image.map(QPointF((left + right - 1) / 2, (top + bottom - 1) / 2));
        const double degrees = std::fmod(angle + side * rotation, 360.);
        const QPointF origin = center + QTransform().rotate(degrees).map(QPointF(0, -height / 2));
        if (std::abs(meters(origin.x())) > 200 || std::abs(meters(origin.y())) > 200)
            return invalid(QStringLiteral("零件原点超出 ±200 米范围"));
        const QJsonArray profile{QJsonObject{{"y", 0}, {"width", base}},
                                 QJsonObject{{"y", height}, {"width", tip}}};
        QJsonObject part{{"name", name}, {"x", meters(origin.x())}, {"y", meters(origin.y())},
                         {"rotation", degrees}, {"profile", profile}, {"decals", QJsonArray{}}};
        if (kind != "tank")
            part["kind"] = kind;
        if (kind == "panel" || kind == "fairing")
            part["front"] = true;
        if (kind == "pipe")
            part["bend"] = 0;
        if (kind == "panel") {
            QJsonArray vertices;
            for (auto p : {QPointF(-base / 2, 0), QPointF(-base / 2, height),
                           QPointF(base / 2, height), QPointF(base / 2, 0)})
                vertices.append(QJsonObject{{"x", p.x()}, {"y", p.y()}});
            part["vertices"] = vertices;
            part["material"] = QJsonObject{{"shape", "Flat Smooth"}, {"shadow", "none"}};
        }
        parts.append(part);
    }

    // Let the native loader supply unique IDs, material defaults and project precision.
    const QJsonDocument draft(QJsonObject{{"version", 2}, {"parts", parts}});
    return NativePartProject::load(draft.toJson(QJsonDocument::Compact), error).value("parts").toArray();
}
