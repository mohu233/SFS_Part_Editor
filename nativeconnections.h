#pragma once
#include <QJsonArray>
#include <QJsonObject>
#include <QList>

namespace NativeConnections {
QJsonObject diagnoseBlueprint(const QJsonArray &parts, const QList<int> &selection = {});
QJsonObject diagnoseAssembly(const QJsonObject &project, const QJsonObject &first, const QJsonObject &second);
QJsonObject segment(const QJsonObject &project, const QJsonObject &component, const QJsonObject &reference);
QJsonObject worldPoint(const QJsonObject &component, const QJsonObject &point);
} // namespace NativeConnections
