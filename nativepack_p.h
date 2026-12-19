#pragma once
#include "nativepack.h"
#include <QHash>
namespace NativePack {
using Obj = QJsonObject;
using Arr = QJsonArray;
using IdSet = QSet<QString>;
using Owners = QHash<QString, QString>;
inline QPointF xy(const Obj &o)
{
    return {o["x"].toDouble(), o["y"].toDouble()};
}
inline Obj point(QPointF p)
{
    return {{"x", p.x()}, {"y", p.y()}};
}
inline QString id(const Obj &o)
{
    return o["id"].toString();
}
inline void merge(Obj &o, const Obj &fields)
{
    for (auto i = fields.begin(); i != fields.end(); ++i)
        o[i.key()] = i.value();
}
inline IdSet ids(const Arr &list)
{
    IdSet s;
    for (auto v : list)
        s.insert(v.toString());
    return s;
}
inline void require(bool valid, const QString &why)
{
    if (!valid)
        throw why;
}
struct Axis {
    double angle = 0, distance = 0;
    QPointF normal;
    Arr instances;
    QPointF reflect(QPointF p, bool vector = false) const;
    int side(QPointF p) const;
};
QList<Axis> axesFor(const Arr &instances);
QString png(const QImage &image);
Obj artwork(const Obj &project, int density, const Owners &owners, const Obj &animation, const Arr &controls,
            const Arr &gimbal, const QJsonValue &foreground, bool includeBody = true,
            bool separateFairing = true);
} // namespace NativePack
