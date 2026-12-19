#pragma once
#include <QImage>
#include <QJsonArray>
#include <QJsonObject>
#include <functional>
class QObject;

namespace NativePack {
QJsonObject componentProject(const QJsonObject &source, const QString &componentId, bool includeSolarFamily);
QJsonObject partArtwork(const QJsonObject &source, int index);
QJsonObject animationPack(const QJsonObject &project, int density, bool includeBody, QString *error);
QJsonObject build(const QJsonObject &project, int density, const QString &selectedComponent, QString *error);
QJsonArray extrusionEdges(const QImage &image, const QRectF &bounds, const QPointF &pivot, int side,
                          double angle);
void write(QObject *context, const QJsonObject &payload, const QString &path, const QString &serial,
           std::function<void(const QJsonObject &)> done);
} // namespace NativePack
