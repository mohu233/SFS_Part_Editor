#ifndef NATIVEPARTRENDERER_H
#define NATIVEPARTRENDERER_H

#include <QImage>
#include <QJsonArray>
#include <QPolygonF>
#include <QJsonObject>
#include <QList>
#include <QRectF>
#include <QSet>

class QPainter;

namespace NativePartRenderer {

QSet<QString> hiddenComponentIds(const QJsonObject &project);
QJsonArray instances(const QJsonObject &project);
QPolygonF worldContour(const QJsonObject &instance);
QPointF worldPoint(const QJsonObject &instance, const QPointF &local);
QRectF artworkBounds(const QJsonObject &project);
void paintArtwork(QPainter &painter, const QJsonObject &project, double density);
// The painter uses SFS world coordinates: X goes right and Y goes up.
QList<QRectF> selectionBounds(const QJsonObject &project, const QSet<int> &indices);
QList<int> partsInBox(const QJsonObject &project, const QRectF &box, bool crossing);
QRectF sceneBounds(const QJsonObject &project);
QJsonObject hitPartInstance(const QJsonObject &project, const QPointF &world, int *partIndex = nullptr);
QPointF localPoint(const QJsonObject &instance, const QPointF &world);
int hitPart(const QJsonObject &project, const QPointF &world);
void paint(QPainter &painter, const QJsonObject &project, double pixelsPerMeter);
double pngExportDensity(const QJsonObject &project, double requestedPixelsPerMeter, QString *error = nullptr);
QImage exportPng(const QJsonObject &project, double requestedPixelsPerMeter,
                 QString *error = nullptr, double *actualPixelsPerMeter = nullptr);

}

#endif
