#pragma once

#include "nativepartrenderer.h"
#include "referenceplacement.h"
#include <QUuid>
#include <QtTest>

inline void testReferenceGeometry()
{
    using NativePartRenderer::worldContour;
    using NativePartRenderer::worldPoint;
    using ReferencePlacement::build;
    const QJsonObject ref{{"x", 10}, {"y", -3}, {"width", 8}, {"height", 12}};
    const QJsonObject box{{"kind", "tank"}, {"left", 0}, {"top", 0}, {"right", .5}, {"bottom", .5}};
    auto with = [](QJsonObject object, const QJsonObject &patch) {
        for (auto it = patch.begin(); it != patch.end(); ++it)
            object.insert(it.key(), it.value());
        return object;
    };
    const QJsonArray boxes{with(box, {{"name", "锥段"}, {"top_ratio", .75}, {"bottom_ratio", .5}}),
                           with(box, {{"kind", "panel"}}), with(box, {{"kind", "fairing"}}),
                           with(box, {{"kind", "pipe"}})};
    QString error;
    const auto parts = build(ref, boxes, &error);
    QVERIFY2(error.isEmpty(), qPrintable(error));
    QCOMPARE(parts.size(), 4);
    const auto tank = parts.at(0).toObject(), panel = parts.at(1).toObject();
    const auto fairing = parts.at(2).toObject(), pipe = parts.at(3).toObject();
    QCOMPARE(tank.value("name").toString(), QStringLiteral("锥段"));
    QVERIFY(!tank.contains("kind"));
    QCOMPARE(worldContour(tank), QPolygonF({{7, -3}, {6.5, 3}, {9.5, 3}, {9, -3}}));
    QVERIFY(panel.value("kind") == "panel" && panel.value("vertices").toArray().size() == 4);
    QVERIFY(fairing.value("kind") == "fairing" && fairing.value("front").toBool());
    QCOMPARE(worldContour(fairing), QPolygonF({{6, -3}, {7, 3}, {9, 3}, {10, -3}}));
    QVERIFY(pipe.value("kind") == "pipe" && pipe.value("bend") == 0);
    for (const auto &part : {panel, pipe})
        QCOMPARE(worldContour(part).boundingRect(), QRectF(6, -3, 4, 6));

    QSet<QString> ids;
    for (const auto &batch : {parts, build(ref, boxes, &error)}) {
        QCOMPARE(batch.size(), 4);
        for (const auto &entry : batch) {
            const auto id = entry.toObject().value("id").toString();
            QVERIFY(!QUuid::fromString(id).isNull() && !ids.contains(id));
            ids.insert(id);
        }
    }
    // The upper-left quarter is centered at (-2, 3) relative to the reference.
    const auto turned = with(ref, {{"rotation", 90}});
    const auto rotatedBox = with(box, {{"rotation_deg", 90}});
    const auto rotated = build(turned, {rotatedBox}, &error).at(0).toObject();
    QCOMPARE(worldPoint(rotated, {0, 3}), QPointF(7, -5));
    QCOMPARE(worldPoint(rotated, {0, 6}), QPointF(7, -8));
    const auto mirrored = build(with(turned, {{"reflected", true}}), {rotatedBox}, &error).at(0).toObject();
    QCOMPARE(worldPoint(mirrored, {0, 3}), QPointF(7, -1));
    QCOMPARE(worldPoint(mirrored, {0, 6}), QPointF(7, 2));

    const QJsonArray badPatches{QJsonObject{{"id", "injected"}}, QJsonObject{{"kind", "unknown"}},
                                QJsonObject{{"left", -.1}}, QJsonObject{{"right", 0}}, QJsonObject{{"top", .8}},
                                QJsonObject{{"right", .001}}, QJsonObject{{"bottom", true}}, QJsonObject{{"top", "0"}},
                                QJsonObject{{"rotation_deg", 361}}, QJsonObject{{"rotation_deg", QJsonValue::Null}},
                                QJsonObject{{"name", "<b>"}}, QJsonObject{{"top_ratio", 0}},
                                QJsonObject{{"kind", "panel"}, {"bottom_ratio", 1}}};
    for (const auto &patch : badPatches) {
        error.clear();
        QVERIFY(build(ref, {box, with(box, patch.toObject())}, &error).isEmpty());
        QVERIFY(!error.isEmpty());
    }
    QVERIFY(build(ref, {}, &error).isEmpty());
    QJsonArray many;
    for (int i = 0; i < 11; ++i)
        many.append(box);
    QVERIFY(build(ref, many, &error).isEmpty());
    QVERIFY(build(with(ref, {{"x", -200}}), {box}, &error).isEmpty());
    auto missingOrigin = ref;
    missingOrigin.remove("x");
    QVERIFY(build(missingOrigin, {box}, &error).isEmpty());
}
