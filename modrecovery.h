#pragma once
#include <QJsonObject>
#include <functional>
class QVBoxLayout;
namespace ModRecovery {
QJsonObject simulate(const QJsonObject &tuning, double speed, double offset, double tilt, bool armed);
void populate(QVBoxLayout *body, QJsonObject &project, std::function<void()> changed,
              std::function<void()> refresh);
} // namespace ModRecovery
