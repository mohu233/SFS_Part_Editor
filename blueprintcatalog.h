#ifndef BLUEPRINTCATALOG_H
#define BLUEPRINTCATALOG_H

#include <QJsonArray>
#include <QJsonObject>

namespace BlueprintCatalog {

const QJsonArray &entries();
QJsonObject entryFor(const QJsonObject &part);

}

#endif
