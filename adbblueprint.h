#ifndef ADBBLUEPRINT_H
#define ADBBLUEPRINT_H

#include <QJsonObject>
#include <functional>

class QObject;

using AdbBlueprintReply = std::function<void(const QJsonObject &)>;

void queryAdbDevices(QObject *context, AdbBlueprintReply reply);
void installAdbBlueprint(QObject *context, const QJsonObject &payload, AdbBlueprintReply reply);
void installAdbPack(QObject *context, const QString &serial, const QString &localPath, const QString &name,
                    AdbBlueprintReply reply);

#endif
