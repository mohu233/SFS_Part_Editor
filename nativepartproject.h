#ifndef NATIVEPARTPROJECT_H
#define NATIVEPARTPROJECT_H

#include <QByteArray>
#include <QJsonObject>
#include <QString>

namespace NativePartProject {

QJsonObject load(const QByteArray &contents, QString *error = nullptr);
QJsonObject makeDefault();

}

#endif
