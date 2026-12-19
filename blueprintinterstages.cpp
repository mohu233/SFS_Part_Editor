#include "blueprintinterstages.h"

#include "blueprintcatalog.h"

#include <QFile>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QPointF>
#include <QRectF>
#include <QTransform>
#include <QVariant>
#include <QtMath>

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <optional>
#include <vector>

namespace {

constexpr double positionMargin = 0.05;
constexpr double widthMargin = 0.001;
constexpr double fairingOffset = 0.4;
constexpr double nan = std::numeric_limits<double>::quiet_NaN();
using Variables = QHash<QString, QVariant>;

using Geometry = BlueprintInterstages::Geometry;

struct Trigger
{
    int owner;
    QJsonObject rule;
    QPointF position;
    QPointF direction;
    QString share;
    size_t order;
};

struct Candidate
{
    const Trigger *trigger;
    double offset;
    double distance;
    QPointF difference;
};

struct Receiver
{
    int owner;
    QJsonObject rule;
    QTransform transform;
    QTransform inverse;
    QPointF localPosition;
    QPointF position;
    QPointF direction;
    std::optional<QRectF> localArea;
    QHash<int, double> types;
    std::vector<Candidate> candidates;
    std::optional<Geometry> match;
};

bool isSeparator(const QJsonObject &part)
{
    const QJsonValue id = part.value(QStringLiteral("n"));
    return id == QStringLiteral("Separator") || id == QStringLiteral("Separator New");
}

double number(const QJsonObject &record, const QString &key)
{
    return record.value(key).toDouble(nan);
}

double numeric(const QVariant &value)
{
    bool ok = false;
    const double result = value.toDouble(&ok);
    return ok ? result : nan;
}

QVariant expression(const QJsonValue &entry, const Variables &variables)
{
    if (entry.isString())
        return variables.value(entry.toString());
    if (!entry.isArray())
        return entry.toVariant();

    const QJsonArray sequence = entry.toArray();
    if (sequence.isEmpty())
        return nan;
    const QString op = sequence.at(0).toString();
    if (op == QLatin1String("min") || op == QLatin1String("max")) {
        const bool minimum = op == QLatin1String("min");
        double result = minimum ? std::numeric_limits<double>::infinity()
                                : -std::numeric_limits<double>::infinity();
        for (qsizetype i = 1; i < sequence.size(); ++i) {
            const double next = numeric(expression(sequence.at(i), variables));
            if (std::isnan(next))
                return nan;
            result = minimum ? std::min(result, next) : std::max(result, next);
        }
        return result;
    }

    const double a = numeric(expression(sequence.at(1), variables));
    if (op == QLatin1String("abs")) return std::abs(a);
    if (op == QLatin1String("sqrt")) return std::sqrt(a);
    if (op == QLatin1String("sign")) return std::isnan(a) || a == 0 ? a : std::copysign(1.0, a);

    const double b = numeric(expression(sequence.at(2), variables));
    if (op == QLatin1String("+")) return a + b;
    if (op == QLatin1String("-")) return a - b;
    if (op == QLatin1String("*")) return a * b;
    if (op == QLatin1String("/")) return a / b;
    if (op == QLatin1String("%")) return std::fmod(a, b);
    if (op == QLatin1String("^")) return std::pow(a, b);
    return nan;
}

double evaluated(const QJsonValue &entry, const Variables &variables)
{
    return numeric(expression(entry, variables));
}

bool enabled(const QJsonValue &entry, const Variables &variables)
{
    const QVariant value = expression(entry, variables);
    return value.typeId() == QMetaType::Bool && value.toBool();
}

QPointF point(const QJsonValue &value, const Variables &variables)
{
    const QJsonArray pair = value.toArray();
    return {evaluated(pair.at(0), variables), evaluated(pair.at(1), variables)};
}

QTransform transform(const QPointF &position, const QPointF &scale, double rotation)
{
    const double radians = qDegreesToRadians(rotation);
    const double c = std::cos(radians);
    const double s = std::sin(radians);
    return {c * scale.x(), s * scale.x(), -s * scale.y(), c * scale.y(), position.x(), position.y()};
}

QTransform moduleTransform(const QTransform &root, const QJsonValue &steps, const Variables &variables)
{
    QTransform local;
    for (const QJsonValue &item : steps.toArray()) {
        const QJsonObject step = item.toObject();
        const QTransform next = transform(point(step.value(QStringLiteral("position")), variables),
                                          point(step.value(QStringLiteral("scale")), variables),
                                          evaluated(step.value(QStringLiteral("angle")), variables));
        local *= next;
    }
    return local * root;
}

QPointF direction(const QTransform &matrix, const QJsonValue &value)
{
    const QJsonArray pair = value.toArray();
    const double x = pair.at(0).toDouble(nan) / std::hypot(matrix.m11(), matrix.m12());
    const double y = pair.at(1).toDouble(nan) / std::hypot(matrix.m21(), matrix.m22());
    return {matrix.m11() * x + matrix.m21() * y, matrix.m12() * x + matrix.m22() * y};
}

double floatPrecision(double value)
{
    // Materialize binary32 as Math.fround does even when GCC keeps excess precision.
    const volatile float rounded = float(value);
    return rounded;
}

QPointF f32(const QPointF &point)
{
    return {floatPrecision(point.x()), floatPrecision(point.y())};
}

bool finite(const QPointF &point)
{
    return std::isfinite(point.x()) && std::isfinite(point.y());
}

double squared(const QPointF &point)
{
    return QPointF::dotProduct(point, point);
}

void addVariables(Variables &target, const QJsonObject &fields)
{
    for (auto it = fields.constBegin(); it != fields.constEnd(); ++it)
        target.insert(it.key(), it.value().toVariant());
}

const QJsonObject &rules()
{
    static const QJsonObject definitions = [] {
        QFile file(QStringLiteral(":/sfs-editor/blueprint-interstages.json"));
        if (!file.open(QIODevice::ReadOnly))
            return QJsonObject{};
        const QJsonObject data = QJsonDocument::fromJson(file.readAll()).object();
        return data.value(QStringLiteral("version")) == 1 ? data.value(QStringLiteral("parts")).toObject() : QJsonObject{};
    }();
    return definitions;
}

std::vector<Candidate> candidates(const Receiver &receiver, const std::array<std::vector<const Trigger *>, 2> &ordered)
{
    QRectF bounds;
    if (receiver.localArea)
        bounds = receiver.transform.mapRect(*receiver.localArea);
    else {
        const QPointF margin(positionMargin, positionMargin);
        bounds = QRectF(receiver.position - margin, receiver.position + margin);
    }
    if (!finite(bounds.topLeft()) || !finite(bounds.bottomRight()))
        return {};

    const int axis = bounds.width() <= bounds.height() ? 0 : 1;
    const auto coordinate = [](const QPointF &p, int a) { return a == 0 ? p.x() : p.y(); };
    const double min = coordinate(bounds.topLeft(), axis);
    const double max = coordinate(bounds.bottomRight(), axis);
    const auto &sorted = ordered[size_t(axis)];
    auto it = std::lower_bound(sorted.cbegin(), sorted.cend(), min, [&](const Trigger *trigger, double pos) {
        return coordinate(trigger->position, axis) < pos;
    });
    std::vector<Candidate> matches;
    for (; it != sorted.cend(); ++it) {
        const Trigger *trigger = *it;
        if (coordinate(trigger->position, axis) > max)
            break;
        if (!bounds.contains(trigger->position) || squared(trigger->direction + receiver.direction) >= 0.01)
            continue;
        const auto accepted = receiver.types.constFind(trigger->rule.value(QStringLiteral("type")).toInt());
        if (accepted == receiver.types.constEnd())
            continue;
        const double distance = squared(receiver.position - trigger->position);
        QPointF difference;
        if (receiver.localArea) {
            const QPointF local = receiver.inverse.map(trigger->position);
            const QRectF area = *receiver.localArea;
            if (local.x() <= area.left() || local.x() >= area.right()
                || local.y() <= area.top() || local.y() >= area.bottom()) {
                continue;
            }
            difference = f32(local - receiver.localPosition);
        } else if (distance >= positionMargin * positionMargin) {
            continue;
        }
        matches.push_back({trigger, accepted.value(), distance, difference});
    }
    std::sort(matches.begin(), matches.end(), [](const Candidate &a, const Candidate &b) {
        return a.trigger->order < b.trigger->order;
    });
    return matches;
}

double priorityScore(int priority, const Candidate &match, double width, double defaultOutput)
{
    switch (priority) {
    case 0: return -match.distance;
    case 1: return match.distance;
    case 2: return -width;
    case 3: return width;
    case 4: return -std::abs(defaultOutput - width - match.trigger->rule.value(QStringLiteral("offset")).toDouble());
    default: return 0;
    }
}

bool wins(const QJsonArray &priorities, const Candidate &next, double width,
          const Candidate &current, double currentWidth, double defaultOutput)
{
    for (const QJsonValue &priority : priorities) {
        const double first = priorityScore(priority.toInt(), next, width, defaultOutput);
        const double second = priorityScore(priority.toInt(), current, currentWidth, defaultOutput);
        if (first != second)
            return first > second;
    }
    return false;
}

void adapt(Receiver &receiver, std::vector<Variables> &states, QHash<QString, const Receiver *> &occupied, bool claimOnly)
{
    Variables &variables = states[size_t(receiver.owner)];
    const auto &rule = receiver.rule;
    const QPointF range = point(rule.value(QStringLiteral("range")), variables);
    const double defaultOutput = evaluated(rule.value(QStringLiteral("defaultOutput")), variables);
    const QJsonArray priorities = rule.value(QStringLiteral("priorities")).toArray();
    const Candidate *best = nullptr;
    double bestWidth = 0;
    const bool ignoreOccupied = rule.value(QStringLiteral("ignoreOccupied")).toBool();
    const bool separatorFix = rule.value(QStringLiteral("applySeparatorFix")).toBool();

    for (const Candidate &candidate : receiver.candidates) {
        const Trigger &trigger = *candidate.trigger;
        const auto *claimant = occupied.value(trigger.share);
        const bool free = !claimant || claimant == &receiver;
        const auto &triggerVariables = states[size_t(trigger.owner)];
        if ((!ignoreOccupied && !free) || !enabled(trigger.rule.value(QStringLiteral("enabled")), triggerVariables))
            continue;
        const double offset = trigger.rule.value(QStringLiteral("offset")).toDouble();
        if (separatorFix && offset == fairingOffset && (!free || candidate.difference.y() < widthMargin))
            continue;
        const double width = evaluated(trigger.rule.value(QStringLiteral("output")), triggerVariables);
        if (width > range.x() - widthMargin && width < range.y() + widthMargin
            && (!best || wins(priorities, candidate, width, *best, bestWidth, defaultOutput))) {
            best = &candidate;
            bestWidth = width;
        }
    }

    const double output = floatPrecision(best ? bestWidth + best->offset
        + best->trigger->rule.value(QStringLiteral("offset")).toDouble() : defaultOutput);
    const QPointF difference = best ? best->difference : QPointF();
    const QString outputVariable = rule.value(QStringLiteral("outputVariable")).toString();
    const QString dxVariable = rule.value(QStringLiteral("differenceXVariable")).toString();
    const QString dyVariable = rule.value(QStringLiteral("differenceYVariable")).toString();
    if (claimOnly) {
        const auto unchanged = [&](const QString &key, double expected) {
            return key.isEmpty() || floatPrecision(numeric(variables.value(key))) == expected;
        };
        if (best && !ignoreOccupied && unchanged(outputVariable, output)
            && unchanged(dxVariable, difference.x()) && unchanged(dyVariable, difference.y())) {
            occupied.insert(best->trigger->share, &receiver);
        }
        return;
    }

    if (!outputVariable.isEmpty()) variables.insert(outputVariable, output);
    if (!dxVariable.isEmpty()) variables.insert(dxVariable, difference.x());
    if (!dyVariable.isEmpty()) variables.insert(dyVariable, difference.y());
    const QString occupiedVariable = rule.value(QStringLiteral("occupiedVariable")).toString();
    if (!occupiedVariable.isEmpty())
        variables.insert(occupiedVariable, best != nullptr);
    if (best && !ignoreOccupied)
        occupied.insert(best->trigger->share, &receiver);
    receiver.match = best ? std::optional(Geometry{difference.y(), output}) : std::nullopt;
}

QHash<int, Geometry> resolve(const QJsonArray &parts)
{
    if (std::none_of(parts.constBegin(), parts.constEnd(), [](const QJsonValue &part) { return isSeparator(part.toObject()); }))
        return {};

    std::vector<Variables> states(size_t(parts.size()));
    std::vector<Trigger> triggers;
    std::vector<Receiver> receivers;
    const QJsonObject &definitions = rules();
    for (int owner = 0; owner < parts.size(); ++owner) {
        const QJsonObject part = parts.at(owner).toObject();
        const QJsonObject definition = definitions.value(part.value(QStringLiteral("n")).toString()).toObject();
        if (definition.isEmpty())
            continue;
        const QJsonObject pose = NativeBlueprintDocument::partTransform(part);
        const QPointF scale(number(pose, QStringLiteral("scaleX")), number(pose, QStringLiteral("scaleY")));
        if (scale.x() == 0 || scale.y() == 0)
            continue;

        auto &variables = states[size_t(owner)];
        const QJsonObject preset = BlueprintCatalog::entryFor(part).value(QStringLiteral("defaults")).toObject();
        for (const QJsonObject &source : {definition.value(QStringLiteral("defaults")).toObject(), preset, part}) {
            addVariables(variables, source.value(QStringLiteral("N")).toObject());
            addVariables(variables, source.value(QStringLiteral("B")).toObject());
        }
        const QTransform root = transform({number(pose, QStringLiteral("x")), number(pose, QStringLiteral("y"))},
                                          scale, number(pose, QStringLiteral("rotation")));

        for (const QJsonValue &item : definition.value(QStringLiteral("triggers")).toArray()) {
            const QJsonObject rule = item.toObject();
            const QTransform matrix = moduleTransform(root, rule.value(QStringLiteral("transform")), variables);
            const QPointF position = f32(matrix.map(point(rule.value(QStringLiteral("position")), variables)));
            const QPointF normal = direction(matrix, rule.value(QStringLiteral("normal")));
            if (!finite(position) || !finite(normal))
                continue;
            const size_t order = triggers.size();
            const QString share = rule.contains(QStringLiteral("module"))
                ? QStringLiteral("%1/%2/%3").arg(owner).arg(rule.value(QStringLiteral("module")).toInt())
                    .arg(rule.value(QStringLiteral("shareIndex")).toInt())
                : QString::number(order);
            triggers.push_back({owner, rule, position, normal, share, order});
        }
        for (const QJsonValue &item : definition.value(QStringLiteral("receivers")).toArray()) {
            const QJsonObject rule = item.toObject();
            const QTransform matrix = moduleTransform(root, rule.value(QStringLiteral("transform")), variables);
            const double a = matrix.m11(), b = matrix.m12(), c = matrix.m21(), d = matrix.m22();
            const double x = matrix.dx(), y = matrix.dy();
            const double determinant = a * d - b * c;
            if (determinant == 0)
                continue;
            const QTransform inverse(d / determinant, -b / determinant, -c / determinant, a / determinant,
                                     (c * y - d * x) / determinant, (b * x - a * y) / determinant);
            const QPointF localPosition = point(rule.value(QStringLiteral("position")), variables);
            const QPointF position = f32(matrix.map(localPosition));
            const QPointF normal = direction(matrix, rule.value(QStringLiteral("normal")));
            if (!finite(position) || !finite(normal))
                continue;

            std::optional<QRectF> area;
            if (rule.value(QStringLiteral("kind")) == 1) {
                const QJsonArray values = rule.value(QStringLiteral("area")).toArray();
                const QPointF from(evaluated(values.at(0), variables), evaluated(values.at(1), variables));
                const QPointF size(evaluated(values.at(2), variables), evaluated(values.at(3), variables));
                const QPointF margin(positionMargin, positionMargin);
                area = QRectF(from - margin, from + size + margin);
            }
            QHash<int, double> types{{rule.value(QStringLiteral("type")).toInt(), rule.value(QStringLiteral("outputOffset")).toDouble()}};
            for (const QJsonValue &item : rule.value(QStringLiteral("extraTypes")).toArray()) {
                const QJsonObject extra = item.toObject();
                const int type = extra.value(QStringLiteral("type")).toInt();
                if (!types.contains(type) && enabled(extra.value(QStringLiteral("enabled")), variables))
                    types.insert(type, extra.value(QStringLiteral("outputOffset")).toDouble());
            }
            receivers.push_back({owner, rule, matrix, inverse, localPosition, position, normal, area, types, {}, {}});
        }
    }

    std::array<std::vector<const Trigger *>, 2> ordered;
    for (auto &entries : ordered) {
        entries.reserve(triggers.size());
        for (const Trigger &trigger : triggers)
            entries.push_back(&trigger);
    }
    std::stable_sort(ordered[0].begin(), ordered[0].end(),
        [](const Trigger *left, const Trigger *right) { return left->position.x() < right->position.x(); });
    std::stable_sort(ordered[1].begin(), ordered[1].end(),
        [](const Trigger *left, const Trigger *right) { return left->position.y() < right->position.y(); });

    std::vector<Receiver *> reverse;
    reverse.reserve(receivers.size());
    for (Receiver &receiver : receivers) {
        receiver.candidates = candidates(receiver, ordered);
        reverse.push_back(&receiver);
    }
    std::stable_sort(reverse.begin(), reverse.end(),
        [](const Receiver *left, const Receiver *right) { return left->owner > right->owner; });

    for (int pass = 0; pass < 2; ++pass) {
        QHash<QString, const Receiver *> occupied;
        for (Receiver &receiver : receivers)
            adapt(receiver, states, occupied, true);
        for (Receiver *receiver : reverse)
            adapt(*receiver, states, occupied, false);
    }
    QHash<int, Geometry> result;
    for (const Receiver &receiver : receivers) {
        if (receiver.match && isSeparator(parts.at(receiver.owner).toObject()))
            result.insert(receiver.owner, *receiver.match);
    }
    return result;
}

} // namespace

QHash<int, BlueprintInterstages::Geometry> BlueprintInterstages::geometryFor(const QJsonArray &parts)
{
    return resolve(parts);
}

NativeBlueprintDocument BlueprintInterstages::forExport(const NativeBlueprintDocument &document)
{
    NativeBlueprintDocument result = document;
    const auto interstages = resolve(document.parts());
    for (auto position = interstages.constBegin(); position != interstages.constEnd(); ++position) {
        result.setInterstageGeometry(position.key(), std::max(0.0, position->height), position->bottomWidth);
    }
    return result;
}

void BlueprintInterstages::collapseDetached(const NativeBlueprintDocument &before, NativeBlueprintDocument &next,
                                            int replacedPart, const QList<int> &oldToNew)
{
    const QJsonArray oldParts = before.parts();
    if (std::none_of(oldParts.constBegin(), oldParts.constEnd(), [](const QJsonValue &value) {
        const QJsonObject part = value.toObject();
        return isSeparator(part) && part.value(QStringLiteral("N")).toObject().value(QStringLiteral("height")).toDouble() > 0;
    })) return;

    const QJsonArray parts = next.parts();
    // Appending parts preserves the old prefix. Deletion supplies the surviving
    // index of each old part so a shifted stage is never mistaken for a new one.
    if (oldToNew.isEmpty() ? oldParts.size() > parts.size() : oldToNew.size() != oldParts.size())
        return;

    const auto previous = resolve(oldParts);
    if (previous.isEmpty())
        return;
    const auto current = resolve(parts);
    for (auto it = previous.constBegin(); it != previous.constEnd(); ++it) {
        const int priorIndex = it.key();
        const int index = oldToNew.isEmpty() ? priorIndex : oldToNew.at(priorIndex);
        if (priorIndex == replacedPart || index < 0 || index >= parts.size() || current.contains(index))
            continue;
        const QJsonObject oldPart = oldParts.at(priorIndex).toObject();
        const QJsonObject part = parts.at(index).toObject();
        if (oldPart.value(QStringLiteral("n")) != part.value(QStringLiteral("n")))
            continue;
        const QJsonObject oldNumbers = oldPart.value(QStringLiteral("N")).toObject();
        const QJsonObject numbers = part.value(QStringLiteral("N")).toObject();
        const double height = number(oldNumbers, QStringLiteral("height"));
        const double bottomWidth = number(oldNumbers, QStringLiteral("width_b"));
        if (!(height > 0 && std::abs(height - it->height) < 1e-5
              && std::abs(bottomWidth - it->bottomWidth) < 1e-5
              && height == number(numbers, QStringLiteral("height"))
              && bottomWidth == number(numbers, QStringLiteral("width_b")))) {
            continue;
        }
        const auto preset = BlueprintCatalog::entryFor(part).value(QStringLiteral("defaults")).toObject()
            .value(QStringLiteral("N")).toObject();
        const double width = numbers.value(QStringLiteral("width")).toDouble(
            preset.value(QStringLiteral("width")).toDouble(2));
        next.setInterstageGeometry(index, 0, width);
    }
}
