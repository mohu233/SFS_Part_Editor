#ifndef BLUEPRINTINTERSTAGES_H
#define BLUEPRINTINTERSTAGES_H

#include "nativeblueprintdocument.h"

#include <QHash>

namespace BlueprintInterstages {

struct Geometry
{
    double height;
    double bottomWidth;
};

QHash<int, Geometry> geometryFor(const QJsonArray &parts);
NativeBlueprintDocument forExport(const NativeBlueprintDocument &document);
void collapseDetached(const NativeBlueprintDocument &before, NativeBlueprintDocument &next,
                      int replacedPart = -1, const QList<int> &oldToNew = {});

}

#endif
