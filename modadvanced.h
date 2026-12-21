#pragma once
#include <QList>
#include <QPair>
#include <QString>
#include <functional>

class QJsonObject;
class NativePartEditor;
class QToolBar;
class QWidget;

namespace ModAdvanced {
const QList<QPair<QString, QString>> &moduleChoices();
QJsonObject motionOverview(const QJsonObject &project, const QString &componentId);
}

void installModAdvanced(NativePartEditor *editor, QToolBar *toolbar,
                        std::function<void(QWidget *, const QJsonObject &, bool)> exportMotion = {});
