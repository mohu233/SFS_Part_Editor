#pragma once
#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QTransform>

namespace ModMotion {
struct Frame {
    QPointF pivot, position, lift;
    QTransform basis, children;
    double rotation = 0, scaleX = 1, spriteRotation = 0;
    bool visible = true, affine = false;
    QTransform transform() const;
};
QTransform mirror(const QJsonObject &instance);
QJsonObject newTrack(const QJsonObject &component, const QString &type);
QJsonArray steps(const QJsonObject &animation);
QJsonObject effective(const QJsonObject &project);
QJsonObject resolve(const QJsonObject &animation, QString *error = nullptr);
QJsonObject sample(const QJsonObject &track, double t);
QHash<QString, Frame> frames(const QJsonObject &resolved, double t);
QJsonObject bake(const QJsonObject &resolved);
} // namespace ModMotion
