#include "referencescan.h"

#include <QJsonObject>
#include <algorithm>
#include <cmath>

namespace ReferenceScan {
namespace {
constexpr int maxSize = 768, maxParts = 10;

int contrast(QRgb a, QRgb b)
{
    return std::max({std::abs(qRed(a) - qRed(b)), std::abs(qGreen(a) - qGreen(b)),
                     std::abs(qBlue(a) - qBlue(b)), std::abs(qAlpha(a) - qAlpha(b))});
}

int median(QVector<int> values)
{
    auto middle = values.begin() + values.size() / 2;
    std::nth_element(values.begin(), middle, values.end());
    return *middle;
}

struct Region {
    QRect bounds;
    int id, area;
};
} // namespace

QJsonArray detect(const QImage &image, QString *error)
{
    if (error)
        error->clear();
    auto fail = [error](const QString &reason) {
        if (error)
            *error = reason + QStringLiteral("。请裁剪为纯色或透明底的正视图，或使用 MCP 让 AI 识别。");
        return QJsonArray{};
    };
    QImage src = image;
    if (qMax(src.width(), src.height()) > maxSize)
        src = src.scaled(maxSize, maxSize, Qt::KeepAspectRatio, Qt::FastTransformation);
    src = src.convertToFormat(QImage::Format_ARGB32_Premultiplied);
    const int w = src.width(), h = src.height();
    if (w < 8 || h < 8)
        return fail(QStringLiteral("参考图尺寸太小"));

    // Premultiplied channels ignore arbitrary RGB stored in fully transparent pixels.
    auto pixel = [&](int x, int y) { return reinterpret_cast<const QRgb *>(src.constScanLine(y))[x]; };
    QVector<int> r, g, b, a;
    auto sample = [&](QRgb c) {
        r.append(qRed(c));
        g.append(qGreen(c));
        b.append(qBlue(c));
        a.append(qAlpha(c));
    };
    for (int x = 0; x < w; ++x) {
        sample(pixel(x, 0));
        sample(pixel(x, h - 1));
    }
    for (int y = 1; y < h - 1; ++y) {
        sample(pixel(0, y));
        sample(pixel(w - 1, y));
    }
    const QRgb bg = qRgba(median(r), median(g), median(b), median(a));
    QVector<int> labels(w * h);
    int edge = 0, foreground = 0;
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x)
            if (contrast(pixel(x, y), bg) >= 36) {
                labels[y * w + x] = -1;
                ++foreground;
                if (!x || !y || x == w - 1 || y == h - 1)
                    ++edge;
            }
    if (edge > r.size() / 6 || foreground > w * h * .85)
        return fail(QStringLiteral("图像边缘没有清晰的背景"));

    QVector<Region> regions;
    QVector<int> queue;
    int id = 0, retained = 0;
    for (int i = 0; i < w * h; ++i) {
        if (labels[i] != -1)
            continue;
        queue.clear();
        queue.append(i);
        labels[i] = ++id;
        QRect box;
        auto visit = [&](int j) {
            if (labels[j] == -1) {
                labels[j] = id;
                queue.append(j);
            }
        };
        for (int n = 0; n < queue.size(); ++n) {
            const int p = queue[n], x = p % w, y = p / w;
            box |= QRect(x, y, 1, 1);
            if (x > 0) visit(p - 1);
            if (x + 1 < w) visit(p + 1);
            if (y > 0) visit(p - w);
            if (y + 1 < h) visit(p + w);
        }
        const int area = int(queue.size());
        if (area < qMax(12, foreground / 200) || qMin(box.width(), box.height()) < 2)
            continue;
        retained += area;
        regions.append({box, id, area});
        if (regions.size() > maxParts)
            break;
    }
    if (regions.isEmpty())
        return fail(QStringLiteral("未检测到明显的零件轮廓"));
    if (regions.size() > maxParts || retained < foreground * .85)
        return fail(QStringLiteral("图中零散轮廓太多"));

    QJsonArray parts;
    auto add = [&](const QString &kind, QRect box, double top = 1, double bottom = 1) {
        QJsonObject obj{{"kind", kind}, {"left", double(box.x()) / w}, {"top", double(box.y()) / h},
                        {"right", double(box.right() + 1) / w}, {"bottom", double(box.bottom() + 1) / h}};
        if (kind == "tank" || kind == "fairing") {
            obj["top_ratio"] = qBound(.02, top, 1.);
            obj["bottom_ratio"] = qBound(.02, bottom, 1.);
        }
        parts.append(obj);
    };
    const Region main = *std::max_element(regions.begin(), regions.end(),
        [](Region a, Region b) { return a.area < b.area; });
    for (const auto &region : regions) {
        const QRect box = region.bounds;
        if (region.area < box.width() * box.height() * .25)
            return fail(QStringLiteral("轮廓过于稀疏，无法确定零件范围"));
        if (region.id != main.id && (box.center().x() < main.bounds.left() || box.center().x() > main.bounds.right())) {
            add("panel", box);
            continue;
        }
        // A sustained narrow span gives the core width even when wings touch the body.
        QVector<QRect> rows(box.height());
        QVector<int> counts(w + 1);
        for (int y = box.top(); y <= box.bottom(); ++y) {
            auto &row = rows[y - box.top()];
            for (int x = box.left(); x <= box.right(); ++x)
                if (labels[y * w + x] == region.id)
                    row |= QRect(x, y, 1, 1);
            ++counts[row.width()];
        }
        const int height = box.height();
        for (int width = 3; width * 1.5 < box.width(); ++width) {
            if (counts[width] < qMax(4, height / 6))
                continue;
            QVector<int> origins;
            for (auto row : rows)
                if (row.width() == width)
                    origins.append(row.x());
            const QRect core(median(origins), box.top(), width, height);
            QRect left, right;
            for (auto row : rows) {
                if (row.left() < core.left()) left |= QRect(row.topLeft(), QPoint(core.left() - 1, row.y()));
                if (row.right() > core.right()) right |= QRect(QPoint(core.right() + 1, row.y()), row.bottomRight());
            }
            const bool centered = std::all_of(rows.cbegin(), rows.cend(),
                [&](QRect row) { return row.intersects(core); });
            // A wide base or upper stage reaching either end is not a pair of wings.
            if (centered && qMin(left.width(), right.width()) > width / 4
                && qMin(left.height(), right.height()) >= 2
                && qMin(left.top(), right.top()) > box.top() && qMax(left.bottom(), right.bottom()) < box.bottom()
                && qMax(left.top(), right.top()) <= qMin(left.bottom(), right.bottom())) {
                add("panel", left);
                add("panel", right);
                for (auto &row : rows)
                    row &= core;
            }
            break;
        }
        QVector<int> cuts{0};
        const int minSpan = qMax(3, height / 18);
        for (int y = minSpan; y <= height - minSpan; ++y) {
            if (y - cuts.last() < minSpan)
                continue;
            const auto above = rows[y - 1], below = rows[y];
            const int width = below.width();
            const bool shoulder = cuts.size() == 1 && rows.first().width() < width * .65
                && rows[y - minSpan].width() < width * .95 && rows[y + minSpan - 1].width() == width;
            int changed = 0;
            for (int x = qMax(above.left(), below.left()); x <= qMin(above.right(), below.right()); ++x)
                changed += contrast(pixel(x, above.y()), pixel(x, below.y())) >= 60;
            if (shoulder || qAbs(above.width() - width) > qMax(2, width / 4) || changed > width * .65)
                cuts.append(y);
        }
        cuts.append(height);
        for (int i = 1; i < cuts.size(); ++i) {
            QRect part;
            for (int y = cuts[i - 1]; y < cuts[i]; ++y)
                part |= rows[y];
            const double top = double(rows[cuts[i - 1]].width()) / part.width();
            const double bottom = double(rows[cuts[i] - 1].width()) / part.width();
            add(i == 1 && top < .7 && bottom > .85 ? "fairing" : "tank", part, top, bottom);
        }
    }
    if (parts.size() > maxParts)
        return fail(QStringLiteral("分段太多，无法可靠估计零件"));
    return parts;
}
} // namespace ReferenceScan
