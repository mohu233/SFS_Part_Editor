#include "nativeblueprinteditor.h"

#include "blueprintcatalog.h"
#include "blueprintskin.h"
#include "blueprintfiles.h"
#include "blueprintinterstages.h"
#include "nativeblueprintdocument.h"

#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QDir>
#include <QFileDialog>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QLabel>
#include <QLineEdit>
#include <QLocale>
#include <QScrollBar>
#include <QListWidget>
#include <QMouseEvent>
#include <QMimeData>
#include <QPainter>
#include <QPainterPath>
#include <QPlainTextEdit>
#include <QPointer>
#include <QPushButton>
#include <QScrollArea>
#include <QSet>
#include <QShortcut>
#include <QSignalBlocker>
#include <QSplitter>
#include <QTabWidget>
#include <QTreeWidget>
#include <QVBoxLayout>
#include <QWheelEvent>

#include <algorithm>
#include <array>
#include <cmath>
#include <functional>
#include <limits>
#include <optional>
#include <utility>

namespace {

constexpr double minViewScale = 1.5;
constexpr double maxViewScale = 480;
constexpr double defaultViewScale = 48;
constexpr double snapStep = 0.25;
constexpr double pi = 3.14159265358979323846;
constexpr double radians = pi / 180;

const auto xKey = QStringLiteral("x");
const auto yKey = QStringLiteral("y");
const auto angleKey = QStringLiteral("rotation");
const auto scaleXKey = QStringLiteral("scaleX");
const auto scaleYKey = QStringLiteral("scaleY");
const auto nameKey = QStringLiteral("n");
const auto interiorKey = QStringLiteral("interiorView");

struct Transform
{
    QPointF position;
    double angle = 0;
    double sx = 1;
    double sy = 1;
};

Transform partTransform(const QJsonObject &part)
{
    const auto values = NativeBlueprintDocument::partTransform(part);
    return {{values.value(xKey).toDouble(), values.value(yKey).toDouble()},
            values.value(angleKey).toDouble(), values.value(scaleXKey).toDouble(1), values.value(scaleYKey).toDouble(1)};
}

QString partLabel(const QJsonObject &part)
{
    return BlueprintCatalog::entryFor(part).value(QStringLiteral("label")).toString(part.value(nameKey).toString());
}

const QPainterPath &shapePath(const QString &name)
{
    static const auto shapes = [] {
        QHash<QString, QPainterPath> result;
        const auto add = [&result](const QString &key, const QPolygonF &vertices) {
            QPainterPath path;
            path.addPolygon(vertices);
            path.closeSubpath();
            result.insert(key, path);
        };
        add(QStringLiteral("generic"), {{-.43,-.5},{.43,-.5},{.5,-.4},{.5,.4},{.43,.5},{-.43,.5},{-.5,.4},{-.5,-.4}});
        add(QStringLiteral("tank"), {{-.44,-.5},{.44,-.5},{.5,-.42},{.5,.42},{.44,.5},{-.44,.5},{-.5,.42},{-.5,-.42}});
        add(QStringLiteral("engine"), {{-.39,-.5},{.39,-.5},{.36,-.31},{.19,-.22},{.45,.43},{.39,.5},{-.39,.5},{-.45,.43},{-.19,-.22},{-.36,-.31}});
        add(QStringLiteral("capsule"), {{-.27,-.5},{.27,-.5},{.47,.28},{.5,.43},{.4,.5},{-.4,.5},{-.5,.43},{-.47,.28}});
        add(QStringLiteral("fairing"), {{-.11,-.5},{.11,-.5},{.38,-.31},{.5,.08},{.5,.5},{-.5,.5},{-.5,.08},{-.38,-.31}});
        add(QStringLiteral("separator"), {{-.47,-.5},{.47,-.5},{.5,-.35},{.5,.32},{.43,.5},{-.43,.5},{-.5,.32},{-.5,-.35}});
        add(QStringLiteral("solar"), {{-.5,-.46},{-.34,-.46},{-.34,-.5},{.5,-.5},{.5,.5},{-.34,.5},{-.34,.46},{-.5,.46}});
        QPolygonF wheel;
        for (int i = 0; i < 16; ++i)
            wheel.append({.5 * std::cos(i * pi / 8), .5 * std::sin(i * pi / 8)});
        add(QStringLiteral("wheel"), wheel);
        for (const auto &alias : {QStringLiteral("fuel"), QStringLiteral("cylinder"), QStringLiteral("pipe")})
            result.insert(alias, result.value(QStringLiteral("tank")));
        for (const auto &alias : {QStringLiteral("nose"), QStringLiteral("cone")})
            result.insert(alias, result.value(QStringLiteral("fairing")));
        for (const auto &alias : {QStringLiteral("command"), QStringLiteral("probe")})
            result.insert(alias, result.value(QStringLiteral("capsule")));
        for (const auto &alias : {QStringLiteral("heatShield"), QStringLiteral("docking"), QStringLiteral("dock"), QStringLiteral("decoupler")})
            result.insert(alias, result.value(QStringLiteral("separator")));
        for (const auto &alias : {QStringLiteral("panel"), QStringLiteral("wing")})
            result.insert(alias, result.value(QStringLiteral("solar")));
        result.insert(QStringLiteral("tire"), result.value(QStringLiteral("wheel")));
        return result;
    }();
    const auto match = shapes.constFind(name);
    return match == shapes.cend() ? *shapes.constFind(QStringLiteral("generic")) : *match;
}

struct Outline
{
    int index = -1;
    Transform pose;
    QSizeF size{1, 1};
    QPointF pivot{0.5, 0.5};
    QPainterPath shape;
    double layer = 0;

    bool visible() const
    {
        return pose.sx && pose.sy && std::isfinite(size.width() * pose.sx)
            && std::isfinite(size.height() * pose.sy);
    }

    QTransform fromShape() const
    {
        QTransform transform;
        transform.translate(pose.position.x(), pose.position.y());
        transform.rotate(std::fmod(pose.angle, 360.0));
        transform.scale(size.width() * pose.sx, -size.height() * pose.sy);
        transform.translate(0.5 - pivot.x(), 0.5 - pivot.y());
        return transform;
    }

    bool intersects(const QRectF &box) const
    {
        if (!visible())
            return false;
        // Project the marquee and rotated bounds on both pairs of axes.
        // A line drag and a marquee touching an edge are valid selections.
        const auto transform = fromShape();
        const auto bounds = transform.mapRect(QRectF(-.5, -.5, 1, 1));
        if (box.right() < bounds.left() || box.left() > bounds.right()
            || box.top() > bounds.bottom() || box.bottom() < bounds.top())
            return false;
        const auto delta = box.center() - bounds.center();
        const auto angle = std::fmod(pose.angle, 360.) * radians;
        const auto c = std::cos(angle), s = std::sin(angle);
        const auto a = box.width() / 2, b = box.height() / 2;
        return std::abs(delta.x()*c+delta.y()*s) <= std::abs(size.width()*pose.sx)/2+a*std::abs(c)+b*std::abs(s)
            && std::abs(delta.y()*c-delta.x()*s) <= std::abs(size.height()*pose.sy)/2+a*std::abs(s)+b*std::abs(c);
    }
};

double positive(const QJsonValue &value, double fallback = 0)
{
    const auto number = value.toDouble();
    return std::isfinite(number) && number > 0 ? number : fallback;
}

Outline makeOutline(int index, const QJsonObject &part, bool interior,
                    const QJsonObject &preset = {}, bool clampPivot = true,
                    const BlueprintInterstages::Geometry *geometry = nullptr)
{
    const auto entry = preset.isEmpty() ? BlueprintCatalog::entryFor(part) : preset;
    const auto bounds = entry.value(QStringLiteral("bounds")).toObject();
    const auto partId = part.value(nameKey).toString();
    const auto fields = part.value(QStringLiteral("N")).toObject();
    const auto defaults = entry.value(QStringLiteral("defaults")).toObject().value(QStringLiteral("N")).toObject();
    const auto numericField = [&fields, &defaults](const QString &key) {
        return fields.value(key).isUndefined() ? defaults.value(key) : fields.value(key);
    };
    double width = positive(entry.value(QStringLiteral("w")), 1);
    double height = positive(entry.value(QStringLiteral("h")), 1);
    const bool fairing = partId == QStringLiteral("Fairing") || partId == QStringLiteral("Fairing Cone")
        || partId == QStringLiteral("Fairing Cone Round");
    double layer = fairing ? (interior ? -1 : 1) : 0;
    if (partId == QStringLiteral("Fuel Tank")) {
        const auto storedWidth = std::max(std::abs(fields.value(QStringLiteral("width_a")).toDouble()),
                                          std::abs(fields.value(QStringLiteral("width_b")).toDouble()));
        if (std::isfinite(storedWidth) && storedWidth > 0)
            width = storedWidth;
        height = positive(fields.value(QStringLiteral("height")), height);
    } else if (partId == QStringLiteral("Separator") || partId == QStringLiteral("Separator New")) {
        const auto collarWidth = positive(numericField(QStringLiteral("width")));
        const auto extension = geometry ? std::max(0.0, geometry->height) : positive(numericField(QStringLiteral("height")));
        const bool truss = partId == QStringLiteral("Separator New")
            && part.value(QStringLiteral("B")).toObject().value(QStringLiteral("truss_interstage")).toBool();
        if (collarWidth > 0 && (!extension || !truss)) {
            const double widthBottom = geometry && geometry->bottomWidth > 0 ? geometry->bottomWidth
                : positive(numericField(QStringLiteral("width_b")), collarWidth);
            width = extension ? std::max(collarWidth, widthBottom) : collarWidth;
            height = 0.5 + extension;
        }
        if (extension && !truss)
            layer = 0.5;
    } else if (partId == QStringLiteral("Fairing")) {
        const auto storedWidth = std::max(positive(numericField(QStringLiteral("width_a"))),
                                          positive(numericField(QStringLiteral("width_b"))));
        const auto storedHeight = positive(numericField(QStringLiteral("height")));
        if (storedWidth > 0 && storedHeight > 0) {
            width = storedWidth + 0.4;
            height = storedHeight;
        }
    } else if (partId == QStringLiteral("Heat Shield") || partId == QStringLiteral("Heat Shield Hollow")) {
        const auto storedWidth = positive(numericField(QStringLiteral("width")));
        if (storedWidth > 0) {
            width = storedWidth;
            height = 0.11 * storedWidth + 0.03;
        }
    }
    const double left = bounds.value(QStringLiteral("minX")).toDouble();
    const double right = bounds.value(QStringLiteral("maxX")).toDouble();
    const double bottom = bounds.value(QStringLiteral("minY")).toDouble();
    const double top = bounds.value(QStringLiteral("maxY")).toDouble();
    QPointF pivot{right > left ? -left / (right - left) : 0.5,
                  top > bottom ? top / (top - bottom) : 0.5};
    if (clampPivot)
        pivot = {std::clamp(pivot.x(), 0.0, 1.0), std::clamp(pivot.y(), 0.0, 1.0)};
    return {index, partTransform(part), {width, height}, pivot,
            shapePath(entry.value(QStringLiteral("shape")).toString()), layer};
}

QList<int> normalizedSelection(QList<int> selection, qsizetype count)
{
    std::sort(selection.begin(), selection.end());
    selection.erase(std::unique(selection.begin(), selection.end()), selection.end());
    selection.removeIf([count](int index) { return index < 0 || index >= count; });
    return selection;
}

double snap(double value, double step)
{
    return step > 0 ? std::floor(value / step + 0.5) * step : value;
}

bool additive(Qt::KeyboardModifiers modifiers)
{
    return modifiers.testAnyFlags(Qt::ShiftModifier | Qt::ControlModifier | Qt::MetaModifier);
}

class BlueprintPartList final : public QListWidget
{
protected:
    QItemSelectionModel::SelectionFlags selectionCommand(const QModelIndex &index, const QEvent *event) const override
    {
        // The canvas and parts list both toggle a single item with Shift / Ctrl / Meta.
        if (event && index.isValid() && (event->type() == QEvent::MouseButtonPress
                                        || event->type() == QEvent::MouseButtonRelease)) {
            const auto *mouse = static_cast<const QMouseEvent *>(event);
            if (mouse->button() == Qt::LeftButton && additive(mouse->modifiers()))
                return event->type() == QEvent::MouseButtonPress ? QItemSelectionModel::Toggle
                                                                  : QItemSelectionModel::NoUpdate;
        }
        return QListWidget::selectionCommand(index, event);
    }
};

bool isEditingField(QWidget *focus)
{
    return qobject_cast<QLineEdit *>(focus) || qobject_cast<QPlainTextEdit *>(focus)
        || qobject_cast<QComboBox *>(focus) || qobject_cast<QCheckBox *>(focus);
}

double axisStretch(double scale, double span, double delta, double step)
{
    if (!span || std::abs(delta) < 1e-9)
        return scale;
    const double start = std::abs(scale * span);
    const double length = std::max(std::min(start, 0.01),
        snap(start + std::copysign(1.0, scale * span) * delta, step));
    return std::copysign(length / std::abs(span), scale);
}

QJsonObject stretch(const Outline &part, const QPointF &handle, const QPointF &delta,
                    bool proportional, double step)
{
    const double angle = std::fmod(part.pose.angle, 360.0) * radians;
    const double c = std::cos(angle), s = std::sin(angle);
    const double width = part.size.width(), height = part.size.height();
    const double localX = c * delta.x() + s * delta.y();
    const double localY = -s * delta.x() + c * delta.y();
    const double fixedU = 1 - handle.x(), fixedV = 1 - handle.y();
    const double spanX = (handle.x() - fixedU) * width, spanY = (fixedV - handle.y()) * height;
    const double sx = part.pose.sx, sy = part.pose.sy;
    double nextX = sx, nextY = sy;
    if (proportional && spanX && spanY) {
        const double x = spanX * sx, y = spanY * sy;
        const double diagonal = std::hypot(x, y);
        const double change = (localX * (x / diagonal) + localY * (y / diagonal)) / diagonal;
        const double longSide = std::max(std::abs(x), std::abs(y));
        const double minimum = std::min(1.0, 0.01 / std::min(std::abs(x), std::abs(y)));
        const double ratio = std::abs(change) < 1e-9 ? 1 : std::max(minimum, snap((1 + change) * longSide, step) / longSide);
        nextX = sx * ratio;
        nextY = sy * ratio;
    } else {
        nextX = axisStretch(sx, spanX, localX, step);
        nextY = axisStretch(sy, spanY, localY, step);
    }
    const double offsetX = (fixedU - part.pivot.x()) * width * (sx - nextX);
    const double offsetY = (part.pivot.y() - fixedV) * height * (sy - nextY);
    return {{xKey, part.pose.position.x() + c * offsetX - s * offsetY},
            {yKey, part.pose.position.y() + s * offsetX + c * offsetY}, {scaleXKey, nextX}, {scaleYKey, nextY}};
}

} // namespace

class NativeBlueprintCanvas final : public QWidget
{
    Q_OBJECT

public:
    explicit NativeBlueprintCanvas(QWidget *parent = nullptr) : QWidget(parent)
    {
        setObjectName(QStringLiteral("blueprintCanvas"));
        setAccessibleName(tr("火箭蓝图画布"));
        setMouseTracking(true);
        setFocusPolicy(Qt::StrongFocus);
        setMinimumSize(240, 250);
    }

    void setParts(const QJsonArray &parts, bool interior, const BlueprintArtwork &art)
    {
        m_outlines.clear();
        m_outlines.reserve(parts.size());
        m_looks.clear();
        m_looks.reserve(parts.size());
        const auto geometry = BlueprintInterstages::geometryFor(parts);
        for (int i = 0; i < parts.size(); ++i) {
            const auto part = parts[i].toObject(), entry = BlueprintCatalog::entryFor(part);
            const auto it = geometry.constFind(i);
            const auto *sleeve = it == geometry.cend() ? nullptr : &it.value();
            m_outlines.append(makeOutline(i, part, interior, entry, true, sleeve));
            m_looks.append(BlueprintLook::prepare(part, entry, art, interior, sleeve));
        }
        // A sleeve covers adjacent stock parts while its ring keeps the original order.
        const auto baseLayer = [this](const Outline &item) {
            return m_looks.at(item.index).foreground.isEmpty() ? item.layer : 0.0;
        };
        std::stable_sort(m_outlines.begin(), m_outlines.end(),
            [&](const Outline &a, const Outline &b) { return baseLayer(a) < baseLayer(b); });
        update();
    }

    void setSelection(const QList<int> &selection) { m_selection = selection; update(); }
    void setGrid(bool shown) { m_grid = shown; update(); }
    void setConnectionOverlay(const QJsonObject &value) { m_connections = value; update(); }
    void setSnap(bool enabled) { m_snap = enabled; }
    void setMirrorAxis(std::optional<double> axis) { m_mirrorAxis = axis; update(); }
    QPointF viewCenter() const { return m_center; }

    void setBox(bool enabled)
    {
        cancelGesture();
        m_box = enabled;
        updateCursor();
        update();
    }

    bool cancelGesture()
    {
        if (m_gesture.type == Gesture::Idle)
            return false;
        if (!m_gesture.patch.isEmpty())
            emit transformPreview(m_gesture.origin.index, {});
        m_gesture = {};
        updateCursor();
        update();
        return true;
    }

    QPointF viewPoint(const QPointF &value) const
    {
        return {width() / 2.0 + (value.x() - m_center.x()) * m_scale,
                height() / 2.0 - (value.y() - m_center.y()) * m_scale};
    }

    void fit()
    {
        cancelGesture();
        m_fitPending = true;
        if (isVisible())
            fitNow();
    }

    void zoom(double factor)
    {
        cancelGesture();
        zoomAt(factor, QRectF(rect()).center());
    }

    void focusParts(const QList<int> &indices)
    {
        if (indices.isEmpty())
            return;
        cancelGesture();
        fitNow(QSet<int>(indices.cbegin(), indices.cend()));
    }

signals:
    void selectionRequested(const QList<int> &selection);
    void partsMoved(const QList<int> &parts, const QPointF &delta);
    void partTransformed(int part, const QJsonObject &changes);
    void transformPreview(int part, const QJsonObject &changes);
    void scaleChanged(double scale);
    void boxCancelled();

protected:
    void showEvent(QShowEvent *event) override
    {
        QWidget::showEvent(event);
        if (m_fitPending)
            fitNow();
    }

    void resizeEvent(QResizeEvent *event) override
    {
        QWidget::resizeEvent(event);
        if (m_fitPending && isVisible())
            fitNow();
    }

    void paintEvent(QPaintEvent *) override
    {
        QPainter painter(this);
        painter.fillRect(rect(), QColor(QStringLiteral("#355a83")));
        if (m_grid)
            paintGrid(painter);
        painter.setRenderHint(QPainter::Antialiasing);
        QTransform view;
        view.translate(width() / 2.0, height() / 2.0);
        view.scale(m_scale, -m_scale);
        view.translate(-m_center.x(), -m_center.y());
        const QRectF viewBounds(worldPoint(rect().bottomLeft()), worldPoint(rect().topRight()));
        const auto selection = QSet<int>(m_selection.cbegin(), m_selection.cend());
        QList<Outline> selected;
        QList<Outline> front;
        painter.setRenderHint(QPainter::SmoothPixmapTransform);
        const auto draw = [&](const Outline &part, bool foreground) {
            const auto &look = m_looks.at(part.index);
            painter.save();
            painter.setTransform(view);
            painter.translate(part.pose.position);
            painter.rotate(std::fmod(part.pose.angle, 360.0));
            painter.scale(part.pose.sx, part.pose.sy);
            const bool painted = look.draw(painter, part.size, part.pivot, foreground);
            painter.restore();
            return painted;
        };
        const auto paintFront = [&] {
            for (const auto &part : std::as_const(front))
                draw(part, true);
            front.clear();
        };
        for (const auto &original : m_outlines) {
            if (original.layer == 1 && !front.isEmpty())
                paintFront();
            const auto part = preview(original);
            if (!part.visible())
                continue;
            if (selection.contains(part.index))
                selected.append(part);
            const auto shape = part.fromShape();
            if (!viewBounds.intersects(shape.mapRect(QRectF(-.5, -.5, 1, 1))))
                continue;
            if (!m_looks.at(part.index).foreground.isEmpty())
                front.append(part);
            if (draw(part, false))
                continue;
            painter.setPen(QPen(QColor(QStringLiteral("#90afc5")), 1));
            painter.setBrush(Qt::NoBrush);
            painter.drawPath(view.map(shape.map(part.shape)));
        }
        paintFront();
        if (m_mirrorAxis) {
            const double x = viewPoint(QPointF(*m_mirrorAxis, 0)).x();
            if (x >= 0 && x <= width()) {
                painter.setPen(QPen(QColor(QStringLiteral("#bcecff")), 1.5, Qt::DashLine));
                painter.drawLine(QPointF(x, 0), QPointF(x, height()));
            }
        }
        for (const auto &part : std::as_const(selected))
            paintSelection(painter, part, m_selection.size() == 1 && !m_box);
        if (!m_connections.isEmpty() && !(m_gesture.moved && (m_gesture.type == Gesture::Parts || !m_gesture.patch.isEmpty()))) {
            const auto toScreen = [this](const QJsonObject &p) {
                return viewPoint({p.value("x").toDouble(), p.value("y").toDouble()});
            };
            const auto color = [](const QString &role) {
                return QColor(role == "first" ? "#8ce7ff" : role == "second" ? "#ffd584" : "#a1edb8");
            };
            for (const auto &value : m_connections.value("lines").toArray()) {
                const auto line = value.toObject();
                const auto role = line.value("role").toString();
                QPen pen(color(role), role == "first" ? 4.0 : 2.5, Qt::SolidLine, Qt::RoundCap);
                if (role == "second") pen.setDashPattern({2.4, 1.6});
                painter.setPen(pen);
                painter.drawLine(toScreen(line.value("start").toObject()), toScreen(line.value("end").toObject()));
            }
            painter.setPen(QPen(QColor("#142838"), 1.5));
            for (const auto &value : m_connections.value("points").toArray()) {
                const auto point = value.toObject();
                painter.setBrush(color(point.value("role").toString()));
                painter.drawEllipse(toScreen(point), 4, 4);
            }
        }
        if (m_gesture.type == Gesture::Box && m_gesture.moved) {
            painter.setPen(QPen(QColor(QStringLiteral("#bcecff")), 1, Qt::DashLine));
            painter.setBrush(QColor(188, 236, 255, 35));
            painter.drawRect(QRectF(m_gesture.start, m_gesture.end).normalized());
        }
        if (m_outlines.isEmpty()) {
            painter.setPen(QColor(QStringLiteral("#eaf6ff")));
            painter.drawText(rect(), Qt::AlignCenter | Qt::TextWordWrap,
                             tr("从零件库添加零件，也可拖入 Blueprint.txt 或存档文件夹"));
        }
    }

    void mousePressEvent(QMouseEvent *event) override
    {
        if (m_gesture.type != Gesture::Idle || (event->button() != Qt::LeftButton && event->button() != Qt::MiddleButton))
            return;
        setFocus(Qt::MouseFocusReason);
        const auto pos = event->position();
        const auto modifiers = event->modifiers();
        const bool left = event->button() == Qt::LeftButton;
        m_gesture.start = pos;
        m_gesture.end = pos;
        m_gesture.append = additive(modifiers);
        if (left && m_box) {
            m_gesture.type = Gesture::Box;
        } else if (left && !modifiers.testAnyFlags(Qt::ControlModifier | Qt::MetaModifier) && beginHandle(pos)) {
            // The selected part's frame takes precedence over the silhouette.
        } else if (const auto *part = left ? hit(pos) : nullptr) {
            m_gesture.origin = *part;
            if (m_gesture.append) {
                m_gesture.type = Gesture::Toggle;
            } else {
                m_gesture.type = Gesture::Parts;
                const bool selected = m_selection.contains(part->index);
                m_gesture.parts = selected ? m_selection : QList<int>{part->index};
                if (!selected)
                    emit selectionRequested(m_gesture.parts);
            }
        } else {
            m_gesture.type = Gesture::Pan;
            m_gesture.panOrigin = m_center;
            m_gesture.clearOnClick = left && !m_gesture.append;
        }
        event->accept();
    }

    void mouseMoveEvent(QMouseEvent *event) override
    {
        if (m_gesture.type == Gesture::Idle) {
            updateCursor(event->position());
            return;
        }
        updateGesture(event->position(), event->modifiers());
        event->accept();
    }

    void mouseReleaseEvent(QMouseEvent *event) override
    {
        if (m_gesture.type == Gesture::Idle || (event->button() != Qt::LeftButton && event->button() != Qt::MiddleButton))
            return;
        updateGesture(event->position(), event->modifiers());
        const auto finished = std::exchange(m_gesture, {});
        updateCursor(event->position());
        if (finished.type == Gesture::Parts && finished.moved && !finished.delta.isNull()) {
            emit partsMoved(finished.parts, finished.delta);
        } else if ((finished.type == Gesture::Stretch || finished.type == Gesture::Rotate) && !finished.patch.isEmpty()) {
            emit partTransformed(finished.origin.index, finished.patch);
        } else if (finished.type == Gesture::Box && finished.moved) {
            selectBox(finished);
        } else if ((finished.type == Gesture::Toggle || finished.type == Gesture::Box) && !finished.moved) {
            const auto *part = hit(finished.start);
            selectPoint(part ? part->index : -1, finished.append);
        } else if (finished.type == Gesture::Pan && !finished.moved && finished.clearOnClick) {
            emit selectionRequested({});
        }
        update();
        event->accept();
    }

    void wheelEvent(QWheelEvent *event) override
    {
        if (m_gesture.type != Gesture::Idle)
            return;
        const double delta = event->pixelDelta().isNull() ? event->angleDelta().y() : event->pixelDelta().y();
        zoomAt(std::exp(std::clamp(delta, -600.0, 600.0) * 0.0018), event->position());
        event->accept();
    }

    void keyPressEvent(QKeyEvent *event) override
    {
        if (event->key() == Qt::Key_Escape) {
            if (cancelGesture()) {
                event->accept();
                return;
            }
            if (m_box) {
                emit boxCancelled();
                event->accept();
                return;
            }
        }
        QWidget::keyPressEvent(event);
    }

    bool event(QEvent *event) override
    {
        if (event->type() == QEvent::UngrabMouse || event->type() == QEvent::WindowDeactivate
            || event->type() == QEvent::Hide) {
            cancelGesture();
        }
        return QWidget::event(event);
    }

private:
    struct Frame
    {
        QPointF anchor, tip, rotation;
        QTransform orientation;
        QRectF bounds;
        std::array<QPointF, 8> handles;
    };

    struct Gesture
    {
        enum Type { Idle, Pan, Parts, Toggle, Box, Stretch, Rotate } type = Idle;
        Outline origin;
        QPointF start, end, panOrigin, delta, handle;
        QList<int> parts;
        QJsonObject patch;
        double pointerAngle = 0;
        double angleDelta = 0;
        bool append = false;
        bool moved = false;
        bool clearOnClick = false;
    };

    QPointF worldPoint(const QPointF &value) const
    {
        return {m_center.x() + (value.x() - width() / 2.0) / m_scale,
                m_center.y() - (value.y() - height() / 2.0) / m_scale};
    }

    void fitNow(const QSet<int> &only = {})
    {
        if (width() <= 0 || height() <= 0)
            return;
        m_fitPending = false;
        QRectF extent;
        for (const auto &part : m_outlines) {
            if (part.visible() && (only.isEmpty() || only.contains(part.index)))
                extent = extent.united(part.fromShape().mapRect(QRectF(-.5, -.5, 1, 1)));
        }
        if (extent.isEmpty() || !std::isfinite(extent.width()) || !std::isfinite(extent.height())) {
            m_center = {};
            m_scale = defaultViewScale;
        } else {
            m_center = {extent.left() / 2 + extent.right() / 2, extent.top() / 2 + extent.bottom() / 2};
            const double padding = std::min({56.0, width() * 0.16, height() * 0.16});
            m_scale = std::clamp(std::min((width() - 2 * padding) / std::max(.1, extent.width()),
                                          (height() - 2 * padding) / std::max(.1, extent.height())),
                                 minViewScale, maxViewScale);
        }
        emit scaleChanged(m_scale);
        update();
    }

    void zoomAt(double factor, const QPointF &position)
    {
        const auto world = worldPoint(position);
        m_scale = std::clamp(m_scale * factor, minViewScale, maxViewScale);
        m_center += world - worldPoint(position);
        m_fitPending = false;
        emit scaleChanged(m_scale);
        update();
    }

    void paintGrid(QPainter &painter) const
    {
        const auto bottomLeft = worldPoint(rect().bottomLeft());
        const auto topRight = worldPoint(rect().topRight());
        const double minor = std::pow(10.0, std::ceil(std::log10(28 / m_scale))) / 4;
        const auto axis = [&](double minimum, double maximum, bool vertical) {
            const double first = std::ceil(minimum / minor), last = std::floor(maximum / minor);
            if (!std::isfinite(first) || !std::isfinite(last))
                return;
            for (int offset = 0; offset <= 512 && offset <= last - first; ++offset) {
                const double tick = first + offset;
                const QColor color = tick == 0 ? QColor(153, 203, 232, 122)
                    : std::fmod(tick, 4) == 0 ? QColor(126, 177, 208, 74) : QColor(103, 151, 189, 38);
                painter.setPen(QPen(color, 1));
                if (vertical) {
                    const double x = viewPoint({tick * minor, 0}).x();
                    painter.drawLine(QPointF(x, 0), QPointF(x, height()));
                } else {
                    const double y = viewPoint({0, tick * minor}).y();
                    painter.drawLine(QPointF(0, y), QPointF(width(), y));
                }
            }
        };
        axis(bottomLeft.x(), topRight.x(), true);
        axis(bottomLeft.y(), topRight.y(), false);
    }

    const Outline *hit(const QPointF &position) const
    {
        const auto world = worldPoint(position);
        const Outline *best = nullptr;
        for (auto it = m_outlines.crbegin(); it != m_outlines.crend(); ++it) {
            if (!it->visible() || (best && best->layer >= it->layer))
                continue;
            bool invertible = false;
            const auto inv = it->fromShape().inverted(&invertible);
            if (!invertible)
                continue;
            const auto uv = inv.map(world);
            const auto &picture = m_looks.at(it->index).thumbnail;
            if (picture.image.isNull() ? it->shape.contains(uv) : picture.hit(uv + QPointF(.5, .5))) {
                best = &*it;
                if (best->layer == 1)
                    break;
            }
        }
        return best;
    }

    Outline preview(Outline outline) const
    {
        if (m_gesture.type == Gesture::Parts && m_gesture.parts.contains(outline.index)) {
            outline.pose.position += m_gesture.delta;
        } else if (outline.index == m_gesture.origin.index && !m_gesture.patch.isEmpty()) {
            const auto &patch = m_gesture.patch;
            outline.pose.position.setX(patch.value(xKey).toDouble(outline.pose.position.x()));
            outline.pose.position.setY(patch.value(yKey).toDouble(outline.pose.position.y()));
            outline.pose.angle = patch.value(angleKey).toDouble(outline.pose.angle);
            outline.pose.sx = patch.value(scaleXKey).toDouble(outline.pose.sx);
            outline.pose.sy = patch.value(scaleYKey).toDouble(outline.pose.sy);
        }
        return outline;
    }

    static constexpr std::array<QPointF, 8> corners{{{0,0},{.5,0},{1,0},{1,.5},{1,1},{.5,1},{0,1},{0,.5}}};

    Frame frame(const Outline &part, bool handles) const
    {
        Frame result;
        result.anchor = viewPoint(part.pose.position);
        const double sx = m_scale * part.pose.sx * part.size.width();
        const double sy = m_scale * part.pose.sy * part.size.height();
        const QPointF middle((.5 - part.pivot.x()) * sx, (.5 - part.pivot.y()) * sy);
        const double minimum = handles ? 30 : 0;
        const QSizeF size(std::max(minimum, std::abs(sx) + 6), std::max(minimum, std::abs(sy) + 6));
        result.bounds = QRectF(middle - QPointF(size.width(), size.height()) / 2, size);
        result.orientation.translate(result.anchor.x(), result.anchor.y());
        result.orientation.rotate(-std::fmod(part.pose.angle, 360.0));
        result.tip = result.orientation.map(QPointF(middle.x(), result.bounds.top()));
        result.rotation = result.orientation.map(QPointF(middle.x(), result.bounds.top() - 30));
        if (handles) {
            for (size_t i = 0; i < corners.size(); ++i) {
                const auto &corner = corners[i];
                result.handles[i] = result.orientation.map(result.bounds.topLeft() + QPointF(corner.x() * size.width(), corner.y() * size.height()));
            }
        }
        return result;
    }

    void paintSelection(QPainter &painter, const Outline &part, bool handles) const
    {
        const auto box = frame(part, handles);
        QPainterPath path;
        path.addRect(box.bounds);
        const QColor highlight(QStringLiteral("#bcecff"));
        painter.setPen(QPen(highlight, 1.25, Qt::DashLine));
        painter.setBrush(Qt::NoBrush);
        painter.drawPath(box.orientation.map(path));
        if (!handles)
            return;
        painter.drawLine(box.tip, box.rotation);
        painter.setPen(QPen(highlight, 1.25));
        painter.setBrush(QColor(QStringLiteral("#254669")));
        for (const auto &point : box.handles)
            painter.drawRect(QRectF(point - QPointF(4, 4), QSizeF(8, 8)));
        painter.drawEllipse(box.rotation, 9, 9);
        painter.drawArc(QRectF(box.rotation - QPointF(4, 4), QSizeF(8, 8)), 22 * 16, 270 * 16);
    }

    bool beginHandle(const QPointF &position)
    {
        if (m_selection.size() != 1)
            return false;
        const auto match = std::find_if(m_outlines.cbegin(), m_outlines.cend(),
            [this](const Outline &part) { return part.index == m_selection.front(); });
        if (match == m_outlines.cend() || !match->visible())
            return false;
        const auto box = frame(*match, true);
        const auto near = [&position](const QPointF &point, double distance) {
            const auto delta = position - point;
            return std::hypot(delta.x(), delta.y()) <= distance;
        };
        if (near(box.rotation, 11)) {
            m_gesture.type = Gesture::Rotate;
            m_gesture.origin = *match;
            m_gesture.pointerAngle = std::atan2(box.anchor.y() - position.y(), position.x() - box.anchor.x());
            return true;
        }
        for (size_t i = 0; i < corners.size(); ++i) {
            if (near(box.handles[i], 8)) {
                m_gesture.type = Gesture::Stretch;
                m_gesture.origin = *match;
                m_gesture.handle = {match->pose.sx < 0 ? 1 - corners[i].x() : corners[i].x(),
                                    match->pose.sy < 0 ? 1 - corners[i].y() : corners[i].y()};
                return true;
            }
        }
        return false;
    }

    void updateGesture(const QPointF &position, Qt::KeyboardModifiers modifiers)
    {
        const QPointF pixels = position - m_gesture.start;
        m_gesture.moved |= std::hypot(pixels.x(), pixels.y()) >= 3;
        if (!m_gesture.moved)
            return;
        const QPointF delta(pixels.x() / m_scale, -pixels.y() / m_scale);
        const double step = m_snap && !modifiers.testFlag(Qt::AltModifier) ? snapStep : 0;
        switch (m_gesture.type) {
        case Gesture::Pan:
            m_center = m_gesture.panOrigin - delta;
            setCursor(Qt::ClosedHandCursor);
            break;
        case Gesture::Parts: {
            const auto &point = m_gesture.origin.pose.position;
            m_gesture.delta = QPointF(snap(point.x() + delta.x(), step), snap(point.y() + delta.y(), step)) - point;
            setCursor(Qt::ClosedHandCursor);
            break;
        }
        case Gesture::Box:
            m_gesture.end = position;
            break;
        case Gesture::Stretch: {
            const auto patch = stretch(m_gesture.origin, m_gesture.handle, delta,
                                       modifiers.testFlag(Qt::ShiftModifier), step);
            if (std::any_of(patch.constBegin(), patch.constEnd(), [](const QJsonValue &v) {
                    return !v.isDouble() || !std::isfinite(v.toDouble());
                }))
                return;
            m_gesture.patch = patch;
            setCursor(Qt::SizeAllCursor);
            break;
        }
        case Gesture::Rotate: {
            const auto relative = position - viewPoint(m_gesture.origin.pose.position);
            if (std::hypot(relative.x(), relative.y()) < 4)
                return;
            const double next = std::atan2(-relative.y(), relative.x());
            const double change = next - m_gesture.pointerAngle;
            m_gesture.angleDelta += std::atan2(std::sin(change), std::cos(change));
            m_gesture.pointerAngle = next;
            const double rotation = m_gesture.origin.pose.angle + snap(m_gesture.angleDelta / radians, 0.0001);
            if (!std::isfinite(rotation))
                return;
            m_gesture.patch = {{angleKey, modifiers.testFlag(Qt::ShiftModifier) ? snap(rotation, 15) : rotation}};
            setCursor(Qt::ClosedHandCursor);
            break;
        }
        case Gesture::Idle:
        case Gesture::Toggle:
            break;
        }
        if (!m_gesture.patch.isEmpty())
            emit transformPreview(m_gesture.origin.index, m_gesture.patch);
        update();
    }

    void selectPoint(int index, bool append)
    {
        if (!append) {
            emit selectionRequested(index < 0 ? QList<int>{} : QList<int>{index});
        } else if (index >= 0) {
            auto selection = m_selection;
            if (!selection.removeOne(index))
                selection.append(index);
            emit selectionRequested(selection);
        }
    }

    void selectBox(const Gesture &gesture)
    {
        const QRectF box = QRectF(worldPoint(gesture.start), worldPoint(gesture.end)).normalized();
        auto selected = gesture.append ? m_selection : QList<int>{};
        for (const auto &part : m_outlines) {
            if (part.intersects(box))
                selected.append(part.index);
        }
        emit selectionRequested(selected);
    }

    void updateCursor(const std::optional<QPointF> &position = {})
    {
        if (position && !m_box && m_selection.size() == 1) {
            const auto part = std::find_if(m_outlines.cbegin(), m_outlines.cend(), [this](const Outline &item) {
                return item.index == m_selection.front() && item.visible();
            });
            if (part != m_outlines.cend()) {
                const auto box = frame(*part, true);
                if (QLineF(*position, box.rotation).length() <= 11) {
                    setCursor(Qt::OpenHandCursor);
                    return;
                }
                for (const QPointF &handle : box.handles) {
                    if (QLineF(*position, handle).length() > 8)
                        continue;
                    const auto center = (box.handles[0] + box.handles[4]) / 2;
                    const int sector = qRound(QLineF(center, handle).angle() / 45) % 4;
                    constexpr Qt::CursorShape cursors[] = {
                        Qt::SizeHorCursor, Qt::SizeBDiagCursor, Qt::SizeVerCursor, Qt::SizeFDiagCursor};
                    setCursor(cursors[sector]);
                    return;
                }
            }
        }
        if (m_box)
            setCursor(Qt::CrossCursor);
        else if (position && hit(*position))
            setCursor(Qt::OpenHandCursor);
        else
            unsetCursor();
    }

    QList<Outline> m_outlines;
    QList<BlueprintLook> m_looks;
    QJsonObject m_connections;
    QList<int> m_selection;
    Gesture m_gesture;
    QPointF m_center;
    double m_scale = defaultViewScale;
    std::optional<double> m_mirrorAxis;
    bool m_grid = true;
    bool m_snap = false;
    bool m_box = false;
    bool m_fitPending = false;
};

namespace {

QString defaultName()
{
    return QObject::tr("未命名火箭");
}

struct State
{
    NativeBlueprintDocument document;
    QString name = defaultName();
    QString version = BlueprintFiles::defaultVersion();
    QList<int> selection;
};

struct HistoryStep
{
    State state;
    qsizetype size = 0;
};

void remember(QList<HistoryStep> &stack, const State &state)
{
    constexpr qsizetype historyBudget = 8 * 1024 * 1024;
    stack.append({state, QString::fromUtf8(state.document.serialize(false)).size()});
    qsizetype length = 0;
    for (const auto &entry : std::as_const(stack))
        length += entry.size;
    while (stack.size() > 1 && (length > historyBudget || stack.size() > 60))
        length -= stack.takeFirst().size;
}

QPushButton *button(QLayout *layout, const QString &text, const char *name = "", bool checkable = false)
{
    auto *result = new QPushButton(text);
    result->setObjectName(QString::fromLatin1(name));
    result->setCheckable(checkable);
    layout->addWidget(result);
    return result;
}

QWidget *scrollContent(QWidget *content)
{
    auto *result = new QScrollArea;
    result->setFrameShape(QFrame::NoFrame);
    result->setWidgetResizable(true);
    result->setWidget(content);
    return result;
}

QString displayNumber(double value)
{
    return QString::number(value, 'g', QLocale::FloatingPointShortest);
}

QString parameterPath(const QString &group, const QString &key)
{
    return group + QLatin1Char('.') + key;
}

const std::array<QString, 3> parameterGroups{QStringLiteral("N"), QStringLiteral("B"), QStringLiteral("T")};

} // namespace

struct NativeBlueprintEditor::Ui
{
    explicit Ui(NativeBlueprintEditor *owner) : editor(owner) {}

    void build();
    void redraw(bool documentChanged);
    void updateSelectionWidgets();
    void updateCanvasHint();
    void updateFields();
    void updateParameters(const QJsonObject &part);
    void updateStages();
    void updateStageSelection();
    void filterCatalog();
    void addFromCatalog(QListWidgetItem *item);
    void copyParts();
    void pasteParts();
    void duplicateParts();
    void removeParts();
    void showMirror();
    void setSelection(const QList<int> &selection);
    void resetDocument(State next, const QString &description);
    void setStatus(const QString &message) { status->setText(message); }

    int selectedPart() const { return state.selection.size() == 1 ? state.selection.front() : -1; }
    int selectedStage() const { return stages->currentRow(); }
    QString resolvedName() const { return state.name.trimmed().isEmpty() ? defaultName() : state.name.trimmed(); }

    bool push(State next, const QString &description, bool collapseDetached = true, int replacedPart = -1,
              const QList<int> &oldToNew = {});
    void bindField(QLineEdit *field, std::function<bool()> commit);
    bool editFromField(QLineEdit *field, const QString &description,
                       const std::function<bool(State &, QString *)> &apply);
    bool finishActiveField();
    void clearFieldError();
    void applyHistory(bool forward);
    bool edit(const QString &description, const std::function<bool(NativeBlueprintDocument &, QString *)> &apply);
    void setTransform(int part, const QJsonObject &changes);
    void editParameter(const QString &group, const QString &key, const QJsonValue &value);
    void chooseOpen();
    bool openFiles(const QStringList &paths);
    void chooseExport();
    void editJson(bool partOnly);
    void newStage();
    void removeStage();
    void moveStage(int offset);
    void addSelectedToStage();
    void removeSelectedFromStage();

    NativeBlueprintEditor *editor;
    NativeBlueprintCanvas *canvas = nullptr;
    BlueprintArtwork artwork;
    BlueprintSkinPanel *skins = nullptr;
    QLabel *artStatus = nullptr;
    State state;
    QList<HistoryStep> past;
    QList<HistoryStep> future;
    QList<QByteArray> clipboard;
    int pasteCount = 0;
    QLineEdit *title = nullptr;
    QLabel *version = nullptr;
    QLabel *status = nullptr;
    QLabel *canvasHint = nullptr;
    QLabel *stageHint = nullptr;
    QLabel *count = nullptr;
    QLabel *scale = nullptr;
    QLabel *partTitle = nullptr;
    QLabel *partId = nullptr;
    QWidget *partFields = nullptr;
    QListWidget *parts = nullptr;
    QListWidget *catalog = nullptr;
    QLineEdit *catalogSearch = nullptr;
    QComboBox *catalogCategory = nullptr;
    QLabel *catalogCount = nullptr;
    QTreeWidget *parameters = nullptr;
    QSet<QString> collapsedGroups;
    QHash<QString, QWidget *> parameterEditors;
    QHash<QString, QJsonValue::Type> parameterTypes;
    QHash<QString, QLineEdit *> transforms;
    QHash<const QWidget *, std::function<bool()>> fieldCommits;
    // QWidget can send a final focus-out after the editor's private state is gone.
    QObject fieldConnections;
    QPointer<QLineEdit> rejectedField;
    QString fieldError;
    QTabWidget *inspector = nullptr;
    QListWidget *stages = nullptr;
    QListWidget *stageMembers = nullptr;
    QPushButton *box = nullptr;
    QPushButton *copy = nullptr;
    QPushButton *paste = nullptr;
    QPushButton *duplicate = nullptr;
    QPushButton *remove = nullptr;
    QPushButton *mirror = nullptr;
    QPushButton *undo = nullptr;
    QPushButton *redo = nullptr;
    QPushButton *interior = nullptr;
    QPushButton *stageDelete = nullptr;
    QPushButton *stageUp = nullptr;
    QPushButton *stageDown = nullptr;
    QPushButton *stageAssign = nullptr;
    QPushButton *stageUnassign = nullptr;
};

void NativeBlueprintEditor::Ui::build()
{
    editor->setObjectName(QStringLiteral("nativeBlueprintEditor"));
    editor->setStyleSheet(QStringLiteral(R"(
        QWidget#nativeBlueprintEditor { background: #101d2a; color: #eef6fb; font-size: 13px; }
        QWidget#nativeBlueprintEditor QLabel { color: #c8dae7; }
        QWidget#nativeBlueprintEditor QLabel#blueprintPartTitle { color: #eef6fb; font-weight: 600; }
        QWidget#nativeBlueprintEditor QPushButton {
            background: #192b3d; color: #eef6fb; border: 1px solid #395269; border-radius: 4px; padding: 6px 10px; }
        QWidget#nativeBlueprintEditor QPushButton:hover { background: #26425a; }
        QWidget#nativeBlueprintEditor QPushButton:checked { background: #244962; color: #bcecff; }
        QWidget#nativeBlueprintEditor QPushButton:disabled { background: #172635; color: #768d9f; }
        QWidget#nativeBlueprintEditor QPushButton#blueprintExport { background: #87cdec; color: #102332; font-weight: 600; }
        QWidget#nativeBlueprintEditor QCheckBox { color: #eef6fb; }
        QWidget#nativeBlueprintEditor QLineEdit,
        QWidget#nativeBlueprintEditor QListWidget,
        QWidget#nativeBlueprintEditor QTreeWidget { background: #142334; color: #eef6fb; border: 1px solid #2c4256; }
        QWidget#nativeBlueprintEditor QLineEdit { padding: 4px 6px; border-radius: 3px; }
        QWidget#nativeBlueprintEditor QListWidget::item { min-height: 26px; padding-left: 5px; }
        QWidget#nativeBlueprintEditor QListWidget::item:selected,
        QWidget#nativeBlueprintEditor QTreeWidget::item:selected { background: #254d69; color: #bcecff; }
        QWidget#nativeBlueprintEditor QTabWidget::pane { border: 1px solid #2c4256; background: #162838; }
        QWidget#nativeBlueprintEditor QTabBar::tab { background: #192b3d; color: #bfd1df; padding: 7px 12px; }
        QWidget#nativeBlueprintEditor QTabBar::tab:selected { background: #244962; color: #eef6fb; }
        QWidget#nativeBlueprintEditor QSplitter::handle { background: #2c4256; }
    )"));

    auto *layout = new QVBoxLayout(editor);
    layout->setContentsMargins(10, 8, 10, 7);
    auto *files = new QHBoxLayout;
    layout->addLayout(files);
    title = new QLineEdit;
    title->setObjectName(QStringLiteral("blueprintName"));
    title->setAccessibleName(tr("蓝图名称"));
    title->setPlaceholderText(defaultName());
    files->addWidget(title, 2);
    version = new QLabel;
    version->setObjectName(QStringLiteral("blueprintVersion"));
    files->addWidget(version);
    files->addStretch();
    auto *pictures = button(files, tr("零件图片"), "blueprintArtwork");
    auto *fresh = button(files, tr("新建火箭"), "blueprintNew");
    auto *open = button(files, tr("打开存档"), "blueprintOpen");
    auto *save = button(files, tr("导出存档"), "blueprintExport");

    auto *tools = new QHBoxLayout;
    layout->addLayout(tools);
    undo = button(tools, tr("撤销"), "blueprintUndo");
    redo = button(tools, tr("重做"), "blueprintRedo");
    box = button(tools, tr("框选"), "blueprintBox", true);
    paste = button(tools, tr("粘贴"), "blueprintPartPaste");
    auto *grid = button(tools, tr("网格"), "blueprintGrid", true);
    grid->setChecked(true);
    auto *snapButton = button(tools, tr("吸附"), "blueprintSnap", true);
    snapButton->setToolTip(tr("按 0.25 m 吸附，按住 Alt 临时关闭"));
    interior = button(tools, tr("预览内部"), "blueprintInterior", true);
    auto *stagingToggle = button(tools, tr("分离顺序"), "blueprintStagingToggle", true);
    auto *raw = button(tools, tr("蓝图 JSON"), "blueprintRaw");
    tools->addStretch();
    auto *zoomOut = button(tools, tr("−"), "blueprintZoomOut");
    zoomOut->setAccessibleName(tr("缩小"));
    scale = new QLabel(tr("48 px/m"));
    tools->addWidget(scale);
    auto *zoomIn = button(tools, tr("+"), "blueprintZoomIn");
    zoomIn->setAccessibleName(tr("放大"));
    auto *fit = button(tools, tr("适应画布"), "blueprintFit");

    auto *workspace = new QSplitter;
    workspace->setChildrenCollapsible(false);
    layout->addWidget(workspace, 1);
    auto *left = new QSplitter(Qt::Vertical);
    left->setChildrenCollapsible(false);
    auto *palette = new QWidget;
    auto *paletteLayout = new QVBoxLayout(palette);
    catalogCount = new QLabel;
    paletteLayout->addWidget(catalogCount);
    artStatus = new QLabel(artwork.status());
    artStatus->setObjectName("blueprintPreviewStatus");
    artStatus->setWordWrap(true);
    artStatus->setTextFormat(Qt::PlainText);
    paletteLayout->addWidget(artStatus);
    catalogSearch = new QLineEdit;
    catalogSearch->setObjectName(QStringLiteral("blueprintCatalogSearch"));
    catalogSearch->setPlaceholderText(tr("搜索名称或游戏 ID"));
    catalogSearch->setAccessibleName(catalogSearch->placeholderText());
    paletteLayout->addWidget(catalogSearch);
    catalogCategory = new QComboBox;
    catalogCategory->setObjectName(QStringLiteral("blueprintCatalogCategory"));
    catalogCategory->setAccessibleName(tr("按零件分类筛选"));
    catalogCategory->addItem(tr("全部分类"), QString{});
    for (const QJsonValue &value : BlueprintCatalog::entries()) {
        const auto entry = value.toObject();
        const auto category = entry.value(QStringLiteral("category")).toString();
        const auto label = entry.value(QStringLiteral("categoryLabel")).toString(category);
        if (!category.isEmpty() && catalogCategory->findData(category) < 0)
            catalogCategory->addItem(label, category);
    }
    paletteLayout->addWidget(catalogCategory);
    catalog = new QListWidget;
    catalog->setObjectName(QStringLiteral("blueprintCatalog"));
    catalog->setIconSize({38,38});
    catalog->setAccessibleName(tr("可添加零件"));
    paletteLayout->addWidget(catalog, 1);
    left->addWidget(palette);

    auto *rocket = new QWidget;
    auto *rocketLayout = new QVBoxLayout(rocket);
    count = new QLabel(tr("火箭零件"));
    rocketLayout->addWidget(count);
    parts = new BlueprintPartList;
    parts->setObjectName(QStringLiteral("blueprintParts"));
    parts->setAccessibleName(tr("火箭零件"));
    parts->setSelectionMode(QAbstractItemView::ExtendedSelection);
    rocketLayout->addWidget(parts, 1);
    auto *partActions = new QHBoxLayout;
    rocketLayout->addLayout(partActions);
    copy = button(partActions, tr("复制"), "blueprintPartCopy");
    duplicate = button(partActions, tr("副本"), "blueprintPartDuplicate");
    mirror = button(partActions, tr("镜像"), "blueprintPartMirror");
    remove = button(partActions, tr("删除"), "blueprintPartRemove");
    left->addWidget(rocket);
    left->setSizes({450, 260});
    left->setMinimumWidth(235);
    workspace->addWidget(left);

    canvas = new NativeBlueprintCanvas;
    workspace->addWidget(canvas);
    inspector = new QTabWidget;
    inspector->setObjectName(QStringLiteral("blueprintInspector"));
    inspector->setMinimumWidth(275);
    workspace->addWidget(inspector);
    workspace->setStretchFactor(1, 1);
    workspace->setSizes({260, 820, 310});

    auto *properties = new QWidget;
    auto *propertiesLayout = new QVBoxLayout(properties);
    partTitle = new QLabel;
    partTitle->setTextFormat(Qt::PlainText);
    partTitle->setObjectName(QStringLiteral("blueprintPartTitle"));
    partTitle->setWordWrap(true);
    propertiesLayout->addWidget(partTitle);
    partFields = new QWidget;
    auto *fieldsLayout = new QVBoxLayout(partFields);
    fieldsLayout->setContentsMargins(0, 0, 0, 0);
    partId = new QLabel;
    partId->setTextFormat(Qt::PlainText);
    partId->setTextInteractionFlags(Qt::TextSelectableByMouse);
    partId->setWordWrap(true);
    fieldsLayout->addWidget(partId);
    auto *partArt = button(fieldsLayout, tr("此零件的显示图片…"), "blueprintPartArtwork");
    auto *transformForm = new QFormLayout;
    fieldsLayout->addLayout(transformForm);
    const auto addTransform = [this, transformForm](const QString &key, const QString &text, const char *name) {
        auto *field = new QLineEdit;
        field->setObjectName(QString::fromLatin1(name));
        field->setAccessibleName(text);
        transformForm->addRow(text, field);
        transforms.insert(key, field);
        bindField(field, [this, key, field] {
            const int index = selectedPart();
            return index < 0 || editFromField(field, tr("已更新零件变换。"), [&](State &next, QString *error) {
                bool valid = false;
                const double value = field->text().toDouble(&valid);
                if (!valid || !std::isfinite(value)) {
                    *error = tr("请输入有效数字。");
                    return false;
                }
                return next.document.setPartTransform(index, {{key, value}}, error);
            });
        });
    };
    addTransform(xKey, tr("位置 X（m）"), "blueprintX");
    addTransform(yKey, tr("位置 Y（m）"), "blueprintY");
    addTransform(scaleXKey, tr("横向倍率"), "blueprintScaleX");
    addTransform(scaleYKey, tr("纵向倍率"), "blueprintScaleY");
    addTransform(angleKey, tr("角度（°）"), "blueprintRotation");

    auto *rotation = new QHBoxLayout;
    fieldsLayout->addLayout(rotation);
    auto *rotatePositive = button(rotation, tr("+90°"), "blueprintRotateLeft");
    auto *rotateNegative = button(rotation, tr("−90°"), "blueprintRotateRight");
    const auto rotate = [this](double offset) {
        if (const int index = selectedPart(); index >= 0)
            setTransform(index, {{angleKey, partTransform(state.document.part(index)).angle + offset}});
    };
    QObject::connect(rotatePositive, &QPushButton::clicked, editor, [rotate] { rotate(90); });
    QObject::connect(rotateNegative, &QPushButton::clicked, editor, [rotate] { rotate(-90); });

    skins = new BlueprintSkinPanel;
    fieldsLayout->addWidget(skins);
    QObject::connect(skins, &BlueprintSkinPanel::edited, editor, [this](const QJsonObject &changes) {
        const auto index = selectedPart();
        if (index >= 0)
            edit(tr("已更新零件贴图。"), [=](auto &doc, QString *error) { return doc.setSkin(index, changes, error); });
    });
    propertiesLayout->addWidget(partFields);
    parameters = new QTreeWidget;
    parameters->setObjectName(QStringLiteral("blueprintParameters"));
    parameters->setAccessibleName(tr("零件参数"));
    parameters->setColumnCount(2);
    parameters->setHeaderHidden(true);
    parameters->setSelectionMode(QAbstractItemView::NoSelection);
    parameters->setColumnWidth(0, 126);
    parameters->setMinimumHeight(120);
    QObject::connect(parameters, &QTreeWidget::itemCollapsed, editor, [this](QTreeWidgetItem *item) {
        collapsedGroups.insert(item->data(0, Qt::UserRole).toString());
    });
    QObject::connect(parameters, &QTreeWidget::itemExpanded, editor, [this](QTreeWidgetItem *item) {
        collapsedGroups.remove(item->data(0, Qt::UserRole).toString());
    });
    fieldsLayout->addWidget(parameters, 1);
    auto *rawPart = button(fieldsLayout, tr("编辑零件 JSON"), "blueprintPartRaw");
    propertiesLayout->addStretch();
    inspector->addTab(scrollContent(properties), tr("零件参数"));

    auto *stagePanel = new QWidget;
    auto *stageLayout = new QVBoxLayout(stagePanel);
    stageHint = new QLabel;
    stageHint->setWordWrap(true);
    stageLayout->addWidget(stageHint);
    stages = new QListWidget;
    stages->setObjectName(QStringLiteral("blueprintStages"));
    stages->setAccessibleName(tr("分离阶段"));
    stages->setMinimumHeight(75);
    stageLayout->addWidget(stages, 1);
    auto *stageActions = new QHBoxLayout;
    stageLayout->addLayout(stageActions);
    auto *add = button(stageActions, tr("新建阶段"), "blueprintStageAdd");
    stageUp = button(stageActions, tr("上移"), "blueprintStageUp");
    stageDown = button(stageActions, tr("下移"), "blueprintStageDown");
    stageDelete = button(stageActions, tr("删除"), "blueprintStageRemove");
    stageLayout->addWidget(new QLabel(tr("阶段零件")));
    stageMembers = new QListWidget;
    stageMembers->setObjectName(QStringLiteral("blueprintStageMembers"));
    stageMembers->setAccessibleName(tr("阶段零件"));
    stageMembers->setSelectionMode(QAbstractItemView::ExtendedSelection);
    stageMembers->setMinimumHeight(75);
    stageLayout->addWidget(stageMembers, 1);
    auto *memberActions = new QHBoxLayout;
    stageLayout->addLayout(memberActions);
    stageAssign = button(memberActions, tr("加入所选"), "blueprintStageAddParts");
    stageUnassign = button(memberActions, tr("移除选中成员"), "blueprintStageRemoveParts");
    inspector->addTab(stagePanel, tr("分离顺序"));

    status = new QLabel;
    status->setTextFormat(Qt::PlainText);
    status->setObjectName(QStringLiteral("blueprintStatus"));
    status->setWordWrap(true);
    auto *footer = new QHBoxLayout;
    footer->addWidget(status, 1);
    canvasHint = new QLabel;
    canvasHint->setObjectName(QStringLiteral("blueprintCanvasHint"));
    footer->addWidget(canvasHint);
    layout->addLayout(footer);

    QObject::connect(fresh, &QPushButton::clicked, editor, [this] {
        resetDocument(State{}, tr("已新建火箭。"));
    });
    QObject::connect(pictures, &QPushButton::clicked, editor, [this] {
        artwork.showDialog(editor, state.document.parts(), {});
    });
    QObject::connect(partArt, &QPushButton::clicked, editor, [this] {
        artwork.showDialog(editor, state.document.parts(), state.document.part(selectedPart()));
    });
    QObject::connect(&artwork, &BlueprintArtwork::changed, editor, [this] {
        artStatus->setText(artwork.status());
        for (int row = 0; row < catalog->count(); ++row) {
            auto *item = catalog->item(row);
            const auto entry = item->data(Qt::UserRole + 1).toJsonObject();
            const auto pic = artwork.picture(entry, entry.value("id").toString());
            item->setIcon(pic.image.isNull() ? QIcon() : QIcon(QPixmap::fromImage(
                pic.image.scaled(38,38,Qt::KeepAspectRatio,Qt::SmoothTransformation))));
        }
        const auto &doc = state.document;
        canvas->setParts(doc.parts(), doc.data().value(interiorKey).toBool(), artwork);
        skins->display(doc.part(selectedPart()), artwork);
    });
    QObject::connect(open, &QPushButton::clicked, editor, [this] { chooseOpen(); });
    QObject::connect(save, &QPushButton::clicked, editor, [this] { chooseExport(); });
    QObject::connect(undo, &QPushButton::clicked, editor, [this] { applyHistory(false); });
    QObject::connect(redo, &QPushButton::clicked, editor, [this] { applyHistory(true); });
    bindField(title, [this] {
        State next = state;
        next.name = title->text();
        push(std::move(next), {}, false);
        return true;
    });
    QObject::connect(catalogSearch, &QLineEdit::textChanged, editor, [this] { filterCatalog(); });
    QObject::connect(catalogCategory, &QComboBox::currentIndexChanged, editor, [this] { filterCatalog(); });
    QObject::connect(catalog, &QListWidget::itemClicked, editor, [this](QListWidgetItem *item) { addFromCatalog(item); });
    for (const auto key : {Qt::Key_Return, Qt::Key_Enter}) {
        auto *add = new QShortcut(QKeySequence(key), catalog);
        add->setContext(Qt::WidgetShortcut);
        QObject::connect(add, &QShortcut::activated, editor, [this] { addFromCatalog(catalog->currentItem()); });
    }
    QObject::connect(copy, &QPushButton::clicked, editor, [this] { copyParts(); });
    QObject::connect(paste, &QPushButton::clicked, editor, [this] { pasteParts(); });
    QObject::connect(duplicate, &QPushButton::clicked, editor, [this] { duplicateParts(); });
    QObject::connect(remove, &QPushButton::clicked, editor, [this] { removeParts(); });
    QObject::connect(mirror, &QPushButton::clicked, editor, [this] { showMirror(); });

    QObject::connect(box, &QPushButton::toggled, canvas, &NativeBlueprintCanvas::setBox);
    QObject::connect(box, &QPushButton::toggled, editor, [this] { updateCanvasHint(); });
    QObject::connect(canvas, &NativeBlueprintCanvas::boxCancelled, editor, [this] { box->setChecked(false); });
    QObject::connect(grid, &QPushButton::toggled, canvas, &NativeBlueprintCanvas::setGrid);
    QObject::connect(snapButton, &QPushButton::toggled, canvas, &NativeBlueprintCanvas::setSnap);
    QObject::connect(interior, &QPushButton::toggled, editor, [this](bool enabled) {
        edit(enabled ? tr("内部视图已开启。") : tr("内部视图已关闭。"),
            [enabled](auto &doc, QString *) { return doc.setInteriorView(enabled); });
    });
    QObject::connect(zoomOut, &QPushButton::clicked, editor, [this] { canvas->zoom(1 / 1.25); });
    QObject::connect(zoomIn, &QPushButton::clicked, editor, [this] { canvas->zoom(1.25); });
    QObject::connect(fit, &QPushButton::clicked, canvas, &NativeBlueprintCanvas::fit);
    QObject::connect(canvas, &NativeBlueprintCanvas::scaleChanged, editor, [this](double value) {
        scale->setText(tr("%1 px/m").arg(QString::number(value, 'f', 3)));
    });
    QObject::connect(canvas, &NativeBlueprintCanvas::selectionRequested, editor, [this](const auto &selection) {
        setSelection(selection);
    });
    QObject::connect(canvas, &NativeBlueprintCanvas::partsMoved, editor, [this](const QList<int> &indices, const QPointF &delta) {
        edit(tr("已移动零件。"), [&](auto &doc, QString *error) { return doc.translateParts(indices, delta, error); });
    });
    QObject::connect(canvas, &NativeBlueprintCanvas::partTransformed, editor,
        [this](int index, const QJsonObject &changes) { setTransform(index, changes); });
    QObject::connect(canvas, &NativeBlueprintCanvas::transformPreview, editor,
        [this](int index, const QJsonObject &changes) {
            if (index != selectedPart())
                return;
            const auto base = NativeBlueprintDocument::partTransform(state.document.part(index));
            for (auto it = transforms.cbegin(); it != transforms.cend(); ++it) {
                if ((*it)->hasFocus() || *it == rejectedField)
                    continue;
                const QSignalBlocker block(*it);
                (*it)->setText(displayNumber(changes.value(it.key()).toDouble(base.value(it.key()).toDouble())));
            }
        });
    QObject::connect(parts, &QListWidget::itemSelectionChanged, editor, [this] {
        QList<int> indices;
        for (const auto *item : parts->selectedItems())
            indices.append(item->data(Qt::UserRole).toInt());
        setSelection(indices);
    });

    QObject::connect(raw, &QPushButton::clicked, editor, [this] { editJson(false); });
    QObject::connect(rawPart, &QPushButton::clicked, editor, [this] { editJson(true); });
    QObject::connect(stagingToggle, &QPushButton::toggled, editor, [this](bool shown) {
        inspector->setCurrentIndex(shown ? 1 : 0);
    });
    QObject::connect(inspector, &QTabWidget::currentChanged, editor, [stagingToggle](int index) {
        const QSignalBlocker block(stagingToggle);
        stagingToggle->setChecked(index == 1);
    });
    QObject::connect(add, &QPushButton::clicked, editor, [this] { newStage(); });
    QObject::connect(stageUp, &QPushButton::clicked, editor, [this] { moveStage(-1); });
    QObject::connect(stageDown, &QPushButton::clicked, editor, [this] { moveStage(1); });
    QObject::connect(stageDelete, &QPushButton::clicked, editor, [this] { removeStage(); });
    QObject::connect(stageAssign, &QPushButton::clicked, editor, [this] { addSelectedToStage(); });
    QObject::connect(stageUnassign, &QPushButton::clicked, editor, [this] { removeSelectedFromStage(); });
    QObject::connect(stages, &QListWidget::currentRowChanged, editor, [this] { updateStages(); });
    QObject::connect(stageMembers, &QListWidget::itemSelectionChanged, editor, [this] {
        stageUnassign->setEnabled(selectedStage() >= 0 && !stageMembers->selectedItems().isEmpty());
    });
    const auto selectMember = [this](QListWidgetItem *item) {
        const qint64 index = item->data(Qt::UserRole).toLongLong();
        if (index >= 0 && index < state.document.parts().size())
            setSelection({int(index)});
    };
    QObject::connect(stageMembers, &QListWidget::itemClicked, editor, selectMember);
    QObject::connect(stageMembers, &QListWidget::itemActivated, editor, selectMember);

    const auto shortcut = [this, stagePanel](const QKeySequence &keys, QPushButton *target, bool outsideField = false) {
        auto *binding = new QShortcut(keys, editor);
        binding->setContext(Qt::WidgetWithChildrenShortcut);
        binding->setAutoRepeat(target != box);
        QObject::connect(binding, &QShortcut::activated, target, [this, stagePanel, target, outsideField] {
            QWidget *focus = QApplication::focusWidget();
            if (target == remove && (focus == stagePanel || stagePanel->isAncestorOf(focus)))
                return;
            if (target == copy && focus == partId && partId->hasSelectedText()) {
                QApplication::clipboard()->setText(partId->selectedText());
                return;
            }
            if (!outsideField || !isEditingField(focus))
                target->click();
        });
    };
    shortcut(QKeySequence::Open, open);
    shortcut(QKeySequence::Save, save);
    shortcut(QKeySequence::Undo, undo, true);
    shortcut(QKeySequence::Redo, redo, true);
    shortcut(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_Z), redo, true);
    shortcut(QKeySequence::Copy, copy, true);
    shortcut(QKeySequence::Paste, paste, true);
    shortcut(QKeySequence(Qt::CTRL | Qt::Key_D), duplicate, true);
    shortcut(QKeySequence::Delete, remove, true);
    shortcut(QKeySequence(Qt::Key_Q), box, true);
    shortcut(QKeySequence(Qt::SHIFT | Qt::Key_Q), box, true);
    auto *escape = new QShortcut(QKeySequence(Qt::Key_Escape), editor);
    escape->setContext(Qt::WidgetWithChildrenShortcut);
    QObject::connect(escape, &QShortcut::activated, editor, [this, stagePanel, stagingToggle] {
        QWidget *focus = QApplication::focusWidget();
        if (focus == stagePanel || stagePanel->isAncestorOf(focus)) {
            stagingToggle->setChecked(false);
            stagingToggle->setFocus();
        } else if (!canvas->cancelGesture() && !isEditingField(focus)) {
            box->setChecked(false);
        }
    });
    filterCatalog();
    redraw(true);
}

void NativeBlueprintEditor::Ui::updateSelectionWidgets()
{
    {
        const QSignalBlocker block(parts);
        const auto selected = QSet<int>(state.selection.cbegin(), state.selection.cend());
        for (int i = 0; i < parts->count(); ++i)
            parts->item(i)->setSelected(selected.contains(i));
        if (state.selection.size() == 1)
            parts->scrollToItem(parts->item(state.selection.front()));
    }
    canvas->setSelection(state.selection);
    const bool selected = !state.selection.isEmpty();
    for (auto *action : {copy, duplicate, remove, mirror})
        action->setEnabled(selected);
    paste->setEnabled(!clipboard.isEmpty());
    updateCanvasHint();
    updateFields();
    updateStageSelection();
}

void NativeBlueprintEditor::Ui::updateCanvasHint()
{
    const int count = state.selection.size();
    const QString selection = count ? tr("已选 %1 件 · ").arg(count) : QString();
    canvasHint->setText(selection + (box->isChecked() ? tr("拖动框选 · Shift 追加 · 中键平移")
        : count > 1 ? tr("拖动所选可一起移动 · Ctrl+D 复制")
        : count == 1 ? tr("拖方块拉伸 · 拖圆柄旋转") : tr("滚轮缩放 · 拖动空白处平移")));
    canvasHint->setToolTip(box->isChecked() || count > 1 ? tr("Ctrl+C 复制，Ctrl+V 粘贴。")
        : count == 1 ? tr("按住 Shift 拖角点可等比拉伸，旋转时按住 Shift 可按 15° 吸附。") : QString());
}

void NativeBlueprintEditor::Ui::redraw(bool documentChanged)
{
    {
        const QSignalBlocker titleBlock(title), interiorBlock(interior);
        if (title->text() != state.name)
            title->setText(state.name);
        interior->setChecked(state.document.data().value(interiorKey).toBool());
    }
    version->setText(tr("版本 %1").arg(state.version));
    undo->setEnabled(!past.isEmpty());
    redo->setEnabled(!future.isEmpty());
    if (documentChanged) {
        const auto list = state.document.parts();
        count->setText(tr("火箭零件 · %1 件").arg(list.size()));
        const QSignalBlocker block(parts);
        const auto scroll = parts->verticalScrollBar()->value();
        parts->clear();
        for (int i = 0; i < list.size(); ++i) {
            const auto part = list[i].toObject();
            auto *item = new QListWidgetItem(tr("#%1  %2").arg(i + 1).arg(partLabel(part)), parts);
            item->setData(Qt::UserRole, i);
            item->setToolTip(part.value(nameKey).toString());
        }
        parts->verticalScrollBar()->setValue(scroll);
        canvas->setParts(list, state.document.data().value(interiorKey).toBool(), artwork);
    }
    updateSelectionWidgets();
    updateStages();
}

void NativeBlueprintEditor::Ui::updateFields()
{
    const auto part = state.document.part(selectedPart());
    if (part.isEmpty()) {
        partTitle->setText(state.selection.isEmpty() ? tr("选中零件后可以修改参数。")
                                                     : tr("已选 %1 个零件").arg(state.selection.size()));
        partFields->hide();
        return;
    }

    partTitle->setText(partLabel(part));
    partId->setText(part.value(nameKey).toString());
    partFields->show();
    const auto values = NativeBlueprintDocument::partTransform(part);
    for (auto it = transforms.cbegin(); it != transforms.cend(); ++it) {
        const QSignalBlocker block(*it);
        const auto next = displayNumber(values.value(it.key()).toDouble());
        if (*it != rejectedField && (*it)->text() != next)
            (*it)->setText(next);
    }
    skins->display(part, artwork);
    updateParameters(part);
}

void NativeBlueprintEditor::Ui::updateParameters(const QJsonObject &part)
{
    QHash<QString, QJsonValue::Type> types;
    for (const auto &group : parameterGroups) {
        const auto fields = part.value(group).toObject();
        for (auto it = fields.constBegin(); it != fields.constEnd(); ++it) {
            if (group == QStringLiteral("T") && skins->handles(it.key()))
                continue;
            if (it.value().isBool() || it.value().isDouble() || it.value().isString())
                types.insert(parameterPath(group, it.key()), it.value().type());
        }
    }
    const bool rebuild = types != parameterTypes;
    if (rebuild) {
        parameterTypes = types;
        for (auto *field : std::as_const(parameterEditors)) {
            if (field == rejectedField)
                clearFieldError();
            fieldCommits.remove(field);
            QObject::disconnect(field, nullptr, &fieldConnections, nullptr);
        }
        parameterEditors.clear();
        parameters->clear();
    }
    parameters->setVisible(!types.isEmpty());
    const std::array<QString, 3> labels{tr("数值 N"), tr("开关 B"), tr("文本 T")};
    for (size_t i = 0; i < parameterGroups.size(); ++i) {
        const auto &group = parameterGroups[i];
        const auto fields = part.value(group).toObject();
        QTreeWidgetItem *heading = nullptr;
        for (auto it = fields.constBegin(); it != fields.constEnd(); ++it) {
            const auto key = it.key();
            const auto path = parameterPath(group, key);
            if (!types.contains(path))
                continue;
            const auto value = it.value();
            QWidget *field = parameterEditors.value(path);
            if (rebuild) {
                if (!heading) {
                    heading = new QTreeWidgetItem(parameters, {labels[i]});
                    heading->setFirstColumnSpanned(true);
                    heading->setData(0, Qt::UserRole, group);
                    heading->setExpanded(!collapsedGroups.contains(group));
                }
                auto *row = new QTreeWidgetItem(heading, {key});
                row->setToolTip(0, path);
                if (value.isBool()) {
                    auto *checkbox = new QCheckBox;
                    QObject::connect(checkbox, &QCheckBox::toggled, &fieldConnections, [this, group, key](bool checked) {
                        editParameter(group, key, checked);
                    });
                    field = checkbox;
                } else {
                    auto *input = new QLineEdit;
                    const bool numeric = value.isDouble();
                    bindField(input, [this, group, key, input, numeric] {
                        const int index = selectedPart();
                        return index < 0 || editFromField(input, tr("已更新零件参数。"), [&](State &next, QString *error) {
                            if (!numeric)
                                return next.document.setPartParameter(index, group, key, input->text(), error);
                            bool valid = false;
                            const double value = input->text().toDouble(&valid);
                            if (!valid || !std::isfinite(value)) {
                                *error = tr("请输入有效数字。");
                                return false;
                            }
                            return next.document.setPartParameter(index, group, key, value, error);
                        });
                    });
                    field = input;
                }
                field->setObjectName(QStringLiteral("blueprintParameter-") + group + QLatin1Char('-') + key);
                field->setAccessibleName(path);
                parameterEditors.insert(path, field);
                parameters->setItemWidget(row, 1, field);
            }
            const QSignalBlocker block(field);
            if (value.isBool()) {
                qobject_cast<QCheckBox *>(field)->setChecked(value.toBool());
            } else {
                auto *input = qobject_cast<QLineEdit *>(field);
                const auto text = value.isDouble() ? displayNumber(value.toDouble()) : value.toString();
                if (input != rejectedField && input->text() != text)
                    input->setText(text);
            }
        }
    }
}

void NativeBlueprintEditor::Ui::updateStages()
{
    const auto list = state.document.stages(), documentParts = state.document.parts();
    stageHint->setText(list.isEmpty() ? tr("新建阶段后，选中零件即可加入。")
                                      : tr("从上到下执行，同一阶段的零件成组激活。"));
    const int oldIndex = selectedStage();
    const int index = list.isEmpty() ? -1 : std::clamp(oldIndex, 0, int(list.size() - 1));
    {
        const QSignalBlocker block(stages);
        const auto scroll = stages->verticalScrollBar()->value();
        stages->clear();
        for (int i = 0; i < list.size(); ++i)
            stages->addItem(tr("阶段 %1").arg(i + 1));
        stages->setCurrentRow(index);
        stages->verticalScrollBar()->setValue(scroll);
    }

    const QSignalBlocker block(stageMembers);
    stageMembers->clear();
    QSet<qint64> included;
    if (index >= 0) {
        const auto members = list[index].toObject().value(QStringLiteral("partIndexes")).toArray();
        for (const auto &value : members) {
            if (!value.isDouble())
                continue;
            constexpr auto invalid = std::numeric_limits<qint64>::min();
            const auto id = value.toInteger(invalid);
            if (id == invalid || included.contains(id))
                continue;
            included.insert(id);
            const auto label = id >= 0 && id < documentParts.size() ? partLabel(documentParts[id].toObject()) : tr("缺失零件");
            const auto number = id < std::numeric_limits<qint64>::max() ? id + 1 : id;
            auto *member = new QListWidgetItem(tr("#%1  %2").arg(number).arg(label), stageMembers);
            member->setData(Qt::UserRole, id);
        }
    }
    stageDelete->setEnabled(index >= 0);
    stageUp->setEnabled(index > 0);
    stageDown->setEnabled(index >= 0 && index + 1 < list.size());
    updateStageSelection();
}

void NativeBlueprintEditor::Ui::updateStageSelection()
{
    QSet<qint64> included;
    const auto selected = QSet<int>(state.selection.cbegin(), state.selection.cend());
    for (int row = 0; row < stageMembers->count(); ++row) {
        auto *member = stageMembers->item(row);
        const auto id = member->data(Qt::UserRole).toLongLong();
        included.insert(id);
        auto font = member->font();
        font.setBold(id >= 0 && id < state.document.partCount() && selected.contains(int(id)));
        member->setFont(font);
    }
    stageAssign->setEnabled(selectedStage() >= 0 && std::any_of(state.selection.cbegin(), state.selection.cend(),
        [&included](int part) { return !included.contains(part); }));
    stageUnassign->setEnabled(selectedStage() >= 0 && !stageMembers->selectedItems().isEmpty());
}

void NativeBlueprintEditor::Ui::setSelection(const QList<int> &selection)
{
    const auto next = normalizedSelection(selection, state.document.parts().size());
    if (next == state.selection)
        return;
    clearFieldError();
    state.selection = next;
    updateSelectionWidgets();
    emit editor->selectionChanged();
}

void NativeBlueprintEditor::Ui::resetDocument(State next, const QString &description)
{
    canvas->cancelGesture();
    clearFieldError();
    const bool changedSelection = next.selection != state.selection;
    past.clear();
    future.clear();
    state = std::move(next);
    redraw(true);
    canvas->fit();
    setStatus(description);
    emit editor->blueprintChanged();
    if (changedSelection)
        emit editor->selectionChanged();
}

bool NativeBlueprintEditor::Ui::push(State next, const QString &description, bool collapseDetached,
                                     int replacedPart, const QList<int> &oldToNew)
{
    if (collapseDetached && next.document != state.document)
        BlueprintInterstages::collapseDetached(state.document, next.document, replacedPart, oldToNew);
    if (next.document == state.document && next.name == state.name && next.version == state.version) {
        updateFields();
        return false;
    }
    canvas->cancelGesture();
    const bool docChanged = next.document != state.document;
    const bool selectionChanged = next.selection != state.selection;
    if (selectionChanged)
        clearFieldError();
    remember(past, state);
    future.clear();
    state = std::move(next);
    redraw(docChanged);
    if (!description.isEmpty())
        setStatus(description);
    emit editor->blueprintChanged();
    if (selectionChanged)
        emit editor->selectionChanged();
    return true;
}

void NativeBlueprintEditor::Ui::applyHistory(bool forward)
{
    auto &from = forward ? future : past;
    auto &to = forward ? past : future;
    if (from.isEmpty())
        return;
    canvas->cancelGesture();
    const auto next = from.takeLast().state;
    const bool docChanged = next.document != state.document;
    const bool selectionChanged = next.selection != state.selection;
    remember(to, state);
    clearFieldError();
    state = next;
    redraw(docChanged);
    setStatus(forward ? tr("已重做编辑。") : tr("已撤销编辑。"));
    emit editor->blueprintChanged();
    if (selectionChanged)
        emit editor->selectionChanged();
}

bool NativeBlueprintEditor::Ui::edit(const QString &description,
                                    const std::function<bool(NativeBlueprintDocument &, QString *)> &apply)
{
    auto next = state;
    QString error;
    if (!apply(next.document, &error)) {
        if (!error.isEmpty())
            setStatus(error);
        redraw(false);
        return false;
    }
    return push(std::move(next), description);
}

void NativeBlueprintEditor::Ui::setTransform(int part, const QJsonObject &changes)
{
    if (part >= 0)
        edit(tr("已更新零件变换。"), [&](auto &doc, QString *error) { return doc.setPartTransform(part, changes, error); });
}

void NativeBlueprintEditor::Ui::editParameter(const QString &group, const QString &key, const QJsonValue &value)
{
    if (const int index = selectedPart(); index >= 0) {
        edit(tr("已更新零件参数。"), [&](auto &doc, QString *error) {
            return doc.setPartParameter(index, group, key, value, error);
        });
    }
}

void NativeBlueprintEditor::Ui::bindField(QLineEdit *field, std::function<bool()> commit)
{
    fieldCommits.insert(field, commit);
    QObject::connect(field, &QLineEdit::editingFinished, &fieldConnections, [commit] { commit(); });
}

bool NativeBlueprintEditor::Ui::editFromField(QLineEdit *field, const QString &description,
                                             const std::function<bool(State &, QString *)> &apply)
{
    State next = state;
    QString error;
    if (!apply(next, &error)) {
        rejectedField = field;
        fieldError = error;
        setStatus(error);
        return false;
    }
    const bool corrected = field == rejectedField;
    if (corrected)
        clearFieldError();
    if (!push(std::move(next), description) && corrected)
        setStatus({});
    return true;
}

void NativeBlueprintEditor::Ui::clearFieldError()
{
    rejectedField.clear();
    fieldError.clear();
}

bool NativeBlueprintEditor::Ui::finishActiveField()
{
    QWidget *active = QApplication::focusWidget();
    if (!rejectedField || active == rejectedField) {
        const auto commit = fieldCommits.value(active);
        if (commit)
            commit();
    }
    if (!rejectedField)
        return true;
    setStatus(fieldError);
    rejectedField->setFocus(Qt::OtherFocusReason);
    rejectedField->selectAll();
    return false;
}

void NativeBlueprintEditor::Ui::filterCatalog()
{
    const auto query = catalogSearch->text().trimmed();
    const auto category = catalogCategory->currentData().toString();
    const auto &entries = BlueprintCatalog::entries();
    catalog->clear();
    for (const auto &value : entries) {
        const auto entry = value.toObject();
        const auto entryCategory = entry.value(QStringLiteral("category")).toString();
        const auto alternatives = entry.value(QStringLiteral("categories")).toArray();
        if (!category.isEmpty() && entryCategory != category && !alternatives.contains(category))
            continue;
        const auto id = entry.value(QStringLiteral("id")).toString();
        const auto label = entry.value(QStringLiteral("label")).toString(id);
        const auto categoryLabel = entry.value(QStringLiteral("categoryLabel")).toString();
        if (!query.isEmpty() && !label.contains(query, Qt::CaseInsensitive)
            && !id.contains(query, Qt::CaseInsensitive) && !categoryLabel.contains(query, Qt::CaseInsensitive))
            continue;
        auto *item = new QListWidgetItem(label, catalog);
        const auto pic = artwork.picture(entry,id);
        if (!pic.image.isNull())
            item->setIcon(QPixmap::fromImage(pic.image.scaled(38,38,Qt::KeepAspectRatio,Qt::SmoothTransformation)));
        item->setData(Qt::UserRole, entry.value(QStringLiteral("key")).toString(id));
        item->setData(Qt::UserRole + 1, entry);
        item->setToolTip(tr("添加 %1 · %2").arg(label, id));
    }
    catalogCount->setText(catalog->count() ? tr("零件库 · %1 / %2").arg(catalog->count()).arg(entries.size())
                                          : tr("没有符合筛选条件的零件。"));
}

void NativeBlueprintEditor::Ui::addFromCatalog(QListWidgetItem *item)
{
    if (!item)
        return;
    const auto entry = item->data(Qt::UserRole + 1).toJsonObject();
    QString error;
    const auto part = NativeBlueprintDocument::catalogPart(entry, &error);
    if (part.isEmpty()) {
        setStatus(error);
        return;
    }
    auto source = part;
    source.insert(QStringLiteral("p"), QJsonObject{{xKey, 0}, {yKey, 0}});
    const auto shape = makeOutline(-1, source, false, entry, false);
    const auto footprint = shape.fromShape().mapRect(QRectF(-.5, -.5, 1, 1));
    const bool wasEmpty = state.document.partCount() == 0;
    const double center = state.document.data().value(QStringLiteral("center")).toDouble(10);
    QPointF anchor = wasEmpty ? QPointF(center, 4) : canvas->viewCenter();
    const int previousIndex = selectedPart();
    if (previousIndex >= 0) {
        const auto geometry = BlueprintInterstages::geometryFor(state.document.parts());
        const auto sleeve = geometry.constFind(previousIndex);
        const auto previous = makeOutline(previousIndex, state.document.part(previousIndex), false, {}, false,
                                          sleeve == geometry.cend() ? nullptr : &sleeve.value());
        const auto bounds = previous.fromShape().mapRect(QRectF(-.5, -.5, 1, 1));
        anchor = {bounds.center().x(), bounds.bottom() + 0.125};
    }
    const auto rounded = [](double value) { return QString::number(value, 'f', 6).toDouble(); };
    const QPointF position(rounded(anchor.x() - footprint.center().x()), rounded(anchor.y() - footprint.top()));
    State next = state;
    int created = -1;
    if (!next.document.addCatalogPart(entry, position, &created, &error)) {
        setStatus(error);
        return;
    }
    next.selection = {created};
    if (push(std::move(next), tr("已添加 %1").arg(entry.value(QStringLiteral("label")).toString()))
        && wasEmpty)
        canvas->fit();
}

void NativeBlueprintEditor::Ui::copyParts()
{
    if (state.selection.isEmpty())
        return;
    clipboard.clear();
    clipboard.reserve(state.selection.size());
    for (int index : state.selection)
        clipboard.append(state.document.serializePart(index, false));
    pasteCount = 0;
    paste->setEnabled(true);
    setStatus(tr("已复制 %1 个零件，按 Ctrl+V 粘贴。").arg(clipboard.size()));
}

void NativeBlueprintEditor::Ui::pasteParts()
{
    if (clipboard.isEmpty())
        return;
    State next = state;
    const double offset = 0.25 * (pasteCount + 1.0);
    QString error;
    if (!next.document.appendSerializedParts(clipboard, QPointF(offset, offset), &next.selection, &error)) {
        setStatus(error);
        return;
    }
    if (push(std::move(next), tr("已粘贴 %1 个零件。").arg(clipboard.size()))) {
        ++pasteCount;
        box->setChecked(false);
    }
}

void NativeBlueprintEditor::Ui::duplicateParts()
{
    if (state.selection.isEmpty())
        return;
    State next = state;
    QString error;
    if (!next.document.duplicateParts(state.selection, &next.selection, &error)) {
        setStatus(error);
        return;
    }
    if (push(std::move(next), tr("已复制所选零件。")))
        box->setChecked(false);
}

void NativeBlueprintEditor::Ui::removeParts()
{
    if (state.selection.isEmpty())
        return;
    State next = state;
    QList<int> mapping;
    QString error;
    if (!next.document.removeParts(state.selection, &mapping, &error)) {
        setStatus(error);
        return;
    }
    next.selection = next.document.partCount() ? QList<int>{std::min(state.selection.front(),
        static_cast<int>(next.document.partCount() - 1))} : QList<int>{};
    push(std::move(next), tr("已删除所选零件。"), true, -1, mapping);
}

void NativeBlueprintEditor::Ui::showMirror()
{
    if (state.selection.isEmpty())
        return;
    canvas->cancelGesture();
    QDialog dialog(editor);
    dialog.setObjectName(QStringLiteral("blueprintMirrorDialog"));
    dialog.setWindowTitle(tr("镜像零件"));
    auto *layout = new QVBoxLayout(&dialog);
    auto *form = new QFormLayout;
    layout->addLayout(form);
    auto *axis = new QLineEdit(displayNumber(state.document.data().value(QStringLiteral("center")).toDouble(10)));
    axis->setObjectName(QStringLiteral("blueprintMirrorAxis"));
    form->addRow(tr("镜像轴 X（m）"), axis);
    auto *message = new QLabel;
    layout->addWidget(message);
    auto *actions = new QHBoxLayout;
    layout->addLayout(actions);
    auto *cancel = button(actions, tr("关闭"), "blueprintMirrorCancel");
    auto *move = button(actions, tr("镜像所选"), "blueprintMirrorMove");
    auto *duplicate = button(actions, tr("镜像复制"), "blueprintMirrorCopy");
    duplicate->setDefault(true);

    const auto axisValue = [axis]() -> std::optional<double> {
        bool valid = false;
        const double value = axis->text().toDouble(&valid);
        return valid && std::isfinite(value) ? std::optional<double>(value) : std::nullopt;
    };
    const auto apply = [&, this](bool makeCopies) {
        if (!axisValue()) {
            message->setText(tr("请输入有效镜像轴坐标。"));
            axis->setFocus();
            return;
        }
        State next = state;
        QString error;
        if (!next.document.mirrorParts(state.selection, *axisValue(), makeCopies, &next.selection, &error)) {
            message->setText(error);
            return;
        }
        push(std::move(next), makeCopies ? tr("已镜像复制所选零件。") : tr("已镜像所选零件。"));
        box->setChecked(false);
        dialog.accept();
    };
    QObject::connect(axis, &QLineEdit::textChanged, &dialog, [&, this] { canvas->setMirrorAxis(axisValue()); });
    QObject::connect(cancel, &QPushButton::clicked, &dialog, &QDialog::reject);
    QObject::connect(move, &QPushButton::clicked, &dialog, [apply] { apply(false); });
    QObject::connect(duplicate, &QPushButton::clicked, &dialog, [apply] { apply(true); });
    canvas->setMirrorAxis(axisValue());
    axis->selectAll();
    dialog.exec();
    canvas->setMirrorAxis({});
}

void NativeBlueprintEditor::Ui::chooseOpen()
{
    const auto selected = QFileDialog::getOpenFileNames(editor, tr("打开 Blueprint.txt 和可选的 Version.txt"),
        {}, tr("SFS 蓝图文件 (*.txt *.json);;所有文件 (*)"));
    if (!selected.isEmpty())
        openFiles(selected);
}

bool NativeBlueprintEditor::Ui::openFiles(const QStringList &selected)
{
    QString versionPath, path, error;
    if (!BlueprintFiles::selectPaths(selected, &path, &versionPath, &error)
        || !editor->openBlueprint(path, versionPath, &error)) {
        setStatus(tr("打开失败：%1").arg(error));
        return false;
    }
    return true;
}

void NativeBlueprintEditor::Ui::chooseExport()
{
    if (!finishActiveField())
        return;
    const auto directory = QFileDialog::getExistingDirectory(editor, tr("选择蓝图存档的父文件夹"));
    if (directory.isEmpty())
        return;
    QString output, error;
    if (editor->exportBlueprint(directory, &output, &error))
        setStatus(tr("已导出 %1").arg(output));
    else
        setStatus(tr("导出失败：%1").arg(error));
}

void NativeBlueprintEditor::Ui::editJson(bool partOnly)
{
    const int index = selectedPart();
    if (partOnly && index < 0)
        return;
    QDialog dialog(editor);
    dialog.setWindowTitle(partOnly ? tr("零件 JSON") : tr("蓝图 JSON"));
    dialog.resize(700, 520);
    auto *layout = new QVBoxLayout(&dialog);
    auto *source = new QPlainTextEdit(&dialog);
    source->setObjectName(QStringLiteral("blueprintJsonText"));
    source->setLineWrapMode(QPlainTextEdit::NoWrap);
    source->setPlainText(QString::fromUtf8(partOnly ? state.document.serializePart(index)
                                                   : state.document.serialize(true, false)));
    layout->addWidget(source);
    auto *message = new QLabel;
    message->setWordWrap(true);
    layout->addWidget(message);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Apply | QDialogButtonBox::Cancel);
    layout->addWidget(buttons);
    buttons->button(QDialogButtonBox::Apply)->setText(tr("应用"));
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    QObject::connect(buttons->button(QDialogButtonBox::Apply), &QPushButton::clicked, &dialog, [&, this] {
        QByteArray text = source->toPlainText().toUtf8();
        if (text.size() > 24 * 1024 * 1024) {
            message->setText(tr("JSON 文件过大。"));
            return;
        }
        QString error;
        auto next = state;
        if (partOnly) {
            if (!next.document.replacePart(index, text, &error)) {
                message->setText(error);
                return;
            }
        } else {
            if (state.document.hasBom() && !text.startsWith("\xef\xbb\xbf"))
                text.prepend("\xef\xbb\xbf");
            if (!NativeBlueprintDocument::parse(text, &next.document, &error)) {
                message->setText(error);
                return;
            }
            next.selection = normalizedSelection(next.selection, next.document.parts().size());
        }
        push(std::move(next), tr("已应用 JSON 参数。"), partOnly, index);
        dialog.accept();
    });
    dialog.exec();
}

void NativeBlueprintEditor::Ui::newStage()
{
    int index = -1;
    if (edit(tr("已添加阶段。"), [&index](auto &doc, QString *error) {
        index = doc.addStage({}, error);
        return index >= 0;
    })) {
        stages->setCurrentRow(index);
    }
}

void NativeBlueprintEditor::Ui::removeStage()
{
    const int index = selectedStage();
    if (index >= 0)
        edit(tr("已删除阶段。"), [index](auto &doc, QString *error) { return doc.removeStage(index, error); });
}

void NativeBlueprintEditor::Ui::moveStage(int offset)
{
    const int index = selectedStage(), target = index + offset;
    if (index >= 0 && target >= 0 && target < stages->count() &&
        edit(tr("已调整阶段顺序。"), [index, target](auto &doc, QString *error) { return doc.moveStage(index, target, error); })) {
        stages->setCurrentRow(target);
    }
}

void NativeBlueprintEditor::Ui::addSelectedToStage()
{
    const int index = selectedStage();
    if (index >= 0 && !state.selection.isEmpty()) {
        edit(tr("已将所选零件加入阶段。"), [&](auto &doc, QString *error) {
            return doc.addStageParts(index, state.selection, error);
        });
    }
}

void NativeBlueprintEditor::Ui::removeSelectedFromStage()
{
    const int index = selectedStage();
    QList<qint64> selected;
    for (const auto *item : stageMembers->selectedItems())
        selected.append(item->data(Qt::UserRole).toLongLong());
    if (index >= 0 && !selected.isEmpty()) {
        edit(tr("已从阶段移除零件。"), [&](auto &doc, QString *error) {
            return doc.removeStageParts(index, selected, error);
        });
    }
}

NativeBlueprintEditor::NativeBlueprintEditor(QWidget *parent)
    : QWidget(parent), m_ui(std::make_unique<Ui>(this))
{
    setAcceptDrops(true);
    m_ui->build();
}

NativeBlueprintEditor::~NativeBlueprintEditor() = default;

void NativeBlueprintEditor::showEvent(QShowEvent *event)
{
    QWidget::showEvent(event);
    m_ui->artwork.setActive(true);
}

void NativeBlueprintEditor::hideEvent(QHideEvent *event)
{
    m_ui->artwork.setActive(false);
    QWidget::hideEvent(event);
}

static QStringList droppedBlueprintFiles(const QMimeData *mime)
{
    const auto urls = mime->urls();
    if (urls.isEmpty() || urls.size() > 2)
        return {};
    QStringList paths;
    for (const auto &url : urls) {
        if (!url.isLocalFile())
            return {};
        const QFileInfo item(url.toLocalFile());
        if (item.isDir() && urls.size() == 1) {
            const QDir directory(item.absoluteFilePath());
            for (const auto &name : {QStringLiteral("Blueprint.txt"), QStringLiteral("BlueprintPersistent.txt")}) {
                const auto file = directory.filePath(name);
                if (QFileInfo(file).isFile())
                    return {file};
            }
            return {};
        }
        const auto suffix = item.suffix().toLower();
        if (!item.isFile() || (suffix != QStringLiteral("txt") && suffix != QStringLiteral("json")))
            return {};
        paths.append(item.absoluteFilePath());
    }
    QString blueprintPath, versionPath, error;
    return BlueprintFiles::selectPaths(paths, &blueprintPath, &versionPath, &error) ? paths : QStringList{};
}

void NativeBlueprintEditor::dragEnterEvent(QDragEnterEvent *event)
{
    if (event->possibleActions().testFlag(Qt::CopyAction) && !droppedBlueprintFiles(event->mimeData()).isEmpty()) {
        event->setDropAction(Qt::CopyAction);
        event->accept();
    } else {
        event->ignore();
    }
}

void NativeBlueprintEditor::dropEvent(QDropEvent *event)
{
    const auto paths = droppedBlueprintFiles(event->mimeData());
    if (!paths.isEmpty() && event->possibleActions().testFlag(Qt::CopyAction) && m_ui->openFiles(paths)) {
        event->setDropAction(Qt::CopyAction);
        event->accept();
    } else {
        event->ignore();
    }
}

bool NativeBlueprintEditor::openBlueprint(const QString &blueprintPath, const QString &versionPath, QString *error)
{
    BlueprintFiles::Input input;
    State next;
    if (!BlueprintFiles::read(blueprintPath, versionPath, &input, error) ||
        !NativeBlueprintDocument::parse(input.blueprint, &next.document, error)) {
        return false;
    }
    next.name = input.name;
    next.version = input.version;
    const auto count = next.document.parts().size();
    m_ui->resetDocument(std::move(next), tr("已打开 %1 · %2 个零件。").arg(input.name).arg(count));
    return true;
}

bool NativeBlueprintEditor::exportBlueprint(const QString &parentFolder, QString *resultDir, QString *error) const
{
    if (m_ui->rejectedField) {
        if (resultDir)
            resultDir->clear();
        if (error)
            *error = m_ui->fieldError;
        return false;
    }
    const auto document = BlueprintInterstages::forExport(m_ui->state.document);
    return BlueprintFiles::write(parentFolder, m_ui->resolvedName(), m_ui->state.version,
                                 document.serialize(), resultDir, error);
}

QJsonObject NativeBlueprintEditor::blueprint() const
{
    return m_ui->state.document.data();
}

QJsonObject NativeBlueprintEditor::devicePayload(QString *error)
{
    if (error)
        error->clear();
    if (!m_ui->finishActiveField()) {
        if (error)
            *error = m_ui->fieldError;
        return {};
    }
    const auto doc = BlueprintInterstages::forExport(m_ui->state.document);
    const QByteArray bytes = doc.serialize();
    if (!BlueprintFiles::validateExport(m_ui->state.version, bytes, error))
        return {};
    // QString::fromUtf8 consumes a BOM. The game expects the source's encoding.
    QString text = QString::fromUtf8(bytes);
    if (doc.hasBom() && !text.startsWith(QChar::ByteOrderMark))
        text.prepend(QChar::ByteOrderMark);
    return {{"name", m_ui->resolvedName()}, {"version", m_ui->state.version}, {"blueprint", text}};
}

QList<int> NativeBlueprintEditor::selectedPartIndices() const
{
    return m_ui->state.selection;
}

void NativeBlueprintEditor::focusParts(const QList<int> &indices)
{
    const auto selected = normalizedSelection(indices, m_ui->state.document.partCount());
    m_ui->setSelection(selected);
    m_ui->canvas->focusParts(selected);
}

QPoint NativeBlueprintEditor::viewportPoint(const QPointF &world) const
{
    return m_ui->canvas->viewPoint(world).toPoint();
}

void NativeBlueprintEditor::setConnectionOverlay(const QJsonObject &overlay)
{
    m_ui->canvas->setConnectionOverlay(overlay);
}

#include "nativeblueprinteditor.moc"
