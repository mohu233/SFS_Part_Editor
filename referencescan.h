#pragma once

#include <QImage>
#include <QJsonArray>

namespace ReferenceScan {
// Offline silhouette estimate. Bounds are normalized, with exclusive right/bottom edges.
QJsonArray detect(const QImage &image, QString *error);
} // namespace ReferenceScan
