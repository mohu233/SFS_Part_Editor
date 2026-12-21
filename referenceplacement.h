#ifndef REFERENCEPLACEMENT_H
#define REFERENCEPLACEMENT_H

#include <QJsonArray>
#include <QJsonObject>

namespace ReferencePlacement {

// Normalized image boxes (top-left origin). A rejected batch never returns partial parts.
QJsonArray build(const QJsonObject &reference, const QJsonArray &detections, QString *error);

}

#endif
