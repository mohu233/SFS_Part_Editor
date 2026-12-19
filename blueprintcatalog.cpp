#include "blueprintcatalog.h"

#include <QFile>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>

#include <algorithm>
#include <cmath>
#include <limits>

namespace {

using Catalog = QHash<QString, QList<QJsonObject>>;

const Catalog &catalog()
{
    static const Catalog data = [] {
        Catalog entriesById;
        for (const QJsonValue &value : BlueprintCatalog::entries()) {
            const QJsonObject entry = value.toObject();
            entriesById[entry.value(QStringLiteral("id")).toString()].append(entry);
        }
        return entriesById;
    }();
    return data;
}

double presetDifference(const QJsonObject &part, const QJsonObject &entry)
{
    double score = 0;
    const QJsonObject defaults = entry.value(QStringLiteral("defaults")).toObject();
    for (const QString &group : {QStringLiteral("N"), QStringLiteral("B"), QStringLiteral("T")}) {
        const QJsonObject fields = defaults.value(group).toObject();
        const QJsonObject actual = part.value(group).toObject();
        for (auto it = fields.constBegin(); it != fields.constEnd(); ++it) {
            const QJsonValue value = actual.value(it.key());
            const QJsonValue expected = it.value();
            if (value.isUndefined())
                score += 0.05;
            else if (value != expected)
                score += value.isDouble() && expected.isDouble()
                    ? std::min(3.0, std::abs(value.toDouble() - expected.toDouble())) : 1.0;
        }
    }
    return score;
}

} // namespace

const QJsonArray &BlueprintCatalog::entries()
{
    static const QJsonArray catalog = [] {
        QFile file(QStringLiteral(":/sfs-editor/blueprint-parts.json"));
        return file.open(QIODevice::ReadOnly) ? QJsonDocument::fromJson(file.readAll()).array() : QJsonArray{};
    }();
    return catalog;
}

QJsonObject BlueprintCatalog::entryFor(const QJsonObject &part)
{
    const auto entries = catalog().constFind(part.value(QStringLiteral("n")).toString());
    if (entries == catalog().constEnd())
        return {};
    double bestScore = std::numeric_limits<double>::infinity();
    QJsonObject best;
    for (const QJsonObject &entry : entries.value()) {
        const double score = presetDifference(part, entry);
        if (score < bestScore) {
            bestScore = score;
            best = entry;
        }
        if (score == 0)
            break;
    }
    return best;
}
