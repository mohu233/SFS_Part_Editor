#include "nativepack.h"

#include <QJsonArray>
#include <QPainter>
#include <QtMath>

#include <algorithm>
#include <cmath>
#include <vector>

namespace {
constexpr int maxSegments = 32;
constexpr int alphaCutoff = 128;
constexpr double tolerance = 1.25;

struct Sample {
    QPointF position;
    QRgb color;
};

using Run = std::vector<Sample>;

std::vector<Run> silhouette(const QImage &image, int side)
{
    std::vector<Run> runs;
    int previousLeft = 0, previousRight = 0;
    bool contiguous = false;
    for (int y = image.height() - 1; y >= 0; --y) {
        const auto *row = reinterpret_cast<const QRgb *>(image.constScanLine(y));
        const auto solid = [&](int x) { return x >= 0 && x < image.width() && qAlpha(row[x]) >= alphaCutoff; };
        int edge = side == -1 ? 0 : image.width() - 1;
        while (edge >= 0 && edge < image.width() && !solid(edge))
            edge -= side;
        if (edge < 0 || edge >= image.width()) {
            contiguous = false;
            continue;
        }
        int inner = edge;
        while (solid(inner - side))
            inner -= side;
        const int left = std::min(inner, edge), right = std::max(inner, edge);
        if (!contiguous || left > previousRight + 1 || right < previousLeft - 1)
            runs.emplace_back();
        previousLeft = left;
        previousRight = right;
        contiguous = true;
        // Sample one pixel toward the interior unless this row is a single pixel wide.
        runs.back().push_back(
            {{double(edge + (side == 1)), image.height() - y - .5}, row[edge == inner ? edge : edge - side]});
    }
    if (runs.size() > maxSegments) {
        std::stable_sort(runs.begin(), runs.end(), [](const Run &a, const Run &b) { return a.size() > b.size(); });
        runs.resize(maxSegments);
        std::sort(runs.begin(), runs.end(),
                  [](const Run &a, const Run &b) { return a.front().position.y() < b.front().position.y(); });
    }
    return runs;
}

struct Segment {
    const Run *run;
    int from, to, split;
    double error;
};

Segment fit(const Run &run, int from, int to)
{
    Segment result{&run, from, to, from, 0};
    const auto origin = run[from].position;
    const auto delta = run[to].position - origin;
    // Match the normalized JS hypot calculation. Tied errors can otherwise
    // choose a different run for the very last available segment.
    const double magnitude = std::max(std::abs(delta.x()), std::abs(delta.y()));
    const double x = delta.x() / magnitude, y = delta.y() / magnitude;
    const double length = magnitude * std::sqrt(x * x + y * y);
    for (int i = from + 1; i < to; ++i) {
        const auto p = run[i].position - origin;
        const double error = std::abs(delta.x() * p.y() - delta.y() * p.x()) / length;
        if (error > result.error) {
            result.error = error;
            result.split = i;
        }
    }
    return result;
}

std::vector<Segment> reduce(std::vector<Run> &runs)
{
    std::vector<Segment> result;
    result.reserve(maxSegments);
    for (auto &run : runs) {
        if (run.size() == 1)
            run.push_back(run.front());
        run.front().position.ry() -= .5;
        run.back().position.ry() += .5;
        result.push_back(fit(run, 0, int(run.size()) - 1));
    }
    while (result.size() < maxSegments) {
        auto worst = std::max_element(result.begin(), result.end(),
                                      [](const Segment &a, const Segment &b) { return a.error < b.error; });
        if (worst == result.end() || worst->error <= tolerance)
            break;
        const auto segment = *worst;
        *worst = fit(*segment.run, segment.from, segment.split);
        result.insert(worst + 1, fit(*segment.run, segment.split, segment.to));
    }
    return result;
}
} // namespace

QJsonArray NativePack::extrusionEdges(const QImage &image, const QRectF &bounds, const QPointF &pivot, int side,
                                      double angle)
{
    if (image.isNull() || (side != -1 && side != 1) || !bounds.isValid() || !std::isfinite(bounds.left()) ||
        !std::isfinite(bounds.top()) || !std::isfinite(bounds.right()) || !std::isfinite(bounds.bottom()) ||
        !std::isfinite(angle) || !std::isfinite(pivot.x()) || !std::isfinite(pivot.y()))
        return {};

    QImage raster = image;
    QRectF extent = bounds;
    angle = std::fmod(angle, 360.);
    const double radians = qDegreesToRadians(angle);
    const double cs = std::cos(radians), sn = std::sin(radians);
    if (angle != 0) {
        const double w = std::abs(image.width() * cs) + std::abs(image.height() * sn);
        const double h = std::abs(image.width() * sn) + std::abs(image.height() * cs);
        const double scale = std::min(1., std::sqrt(4000000. / (w * h)));
        const int width = qCeil(w * scale), height = qCeil(h * scale);
        raster = QImage(width, height, QImage::Format_ARGB32_Premultiplied);
        if (raster.isNull())
            return {};
        raster.fill(Qt::transparent);
        QPainter painter(&raster);
        painter.setRenderHint(QPainter::SmoothPixmapTransform);
        painter.translate(width / 2., height / 2.);
        painter.rotate(angle);
        painter.scale(scale, scale);
        painter.drawImage(QRectF(-image.width() / 2., -image.height() / 2., image.width(), image.height()), image);
        painter.end();
        const double density = image.width() * scale / bounds.width();
        extent = {-width / (2 * density), -height / (2 * density), width / density, height / density};
    }
    raster = raster.convertToFormat(QImage::Format_ARGB32);
    if (raster.isNull())
        return {};
    const auto relative = [&](QPointF p) {
        const double x = extent.left() + p.x() * (extent.width() / raster.width());
        const double y = extent.top() + p.y() * (extent.height() / raster.height());
        if (angle == 0)
            return QPointF(x, y) - pivot;
        return QPointF(bounds.center().x() + x * cs - y * sn, bounds.center().y() + x * sn + y * cs) - pivot;
    };
    auto runs = silhouette(raster, side);
    QJsonArray edges;
    for (const auto &segment : reduce(runs)) {
        const auto &samples = *segment.run;
        const auto start = relative(samples[segment.from].position);
        const auto end = relative(samples[segment.to].position);
        const QRgb color = samples[(segment.from + segment.to + 1) / 2].color;
        const QString shade = QStringLiteral("rgb(%1,%2,%3)")
                                  .arg(qRound(qRed(color) * .78))
                                  .arg(qRound(qGreen(color) * .78))
                                  .arg(qRound(qBlue(color) * .78));
        edges.append(
            QJsonObject{{"x0", start.x()}, {"y0", start.y()}, {"x1", end.x()}, {"y1", end.y()}, {"color", shade}});
    }
    return edges;
}
