#include "nativeparteditor.h"
#include "nativeui.h"
#include "nativepartproject.h"
#include "nativeparttools.h"
#include "nativepartrenderer.h"

#include <QApplication>
#include <QBoxLayout>
#include <QBuffer>
#include <QButtonGroup>
#include <QCheckBox>
#include <QColorDialog>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QFrame>
#include <QGroupBox>
#include <QImageReader>
#include <QInputDialog>
#include <QItemSelectionModel>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLabel>
#include <QLineEdit>
#include <QLineF>
#include <QListWidget>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPolygonF>
#include <QPushButton>
#include <QRegularExpression>
#include <QResizeEvent>
#include <QSaveFile>
#include <QScrollArea>
#include <QTabWidget>
#include <QShortcut>
#include <QSignalBlocker>
#include <QSplitter>
#include <QStandardPaths>
#include <QTimer>
#include <QToolButton>
#include <QUndoStack>
#include <QUuid>
#include <QWheelEvent>
#include <QtMath>

#include <algorithm>
#include <cmath>
#include <functional>
#include <limits>
#include <utility>

namespace {

constexpr double positionLimit = 200;
constexpr int imageByteLimit = 768 * 1024;
constexpr int maxDecals = 250;
constexpr int maxStrokePoints = 1024;
constexpr double boxClickDistance = 4;

const auto partsKey = QStringLiteral("parts");
const auto decalsKey = QStringLiteral("decals");
const auto profileKey = QStringLiteral("profile");
const auto typeKey = QStringLiteral("type");
const auto idKey = QStringLiteral("id");
const auto nameKey = QStringLiteral("name");
const auto xKey = QStringLiteral("x");
const auto yKey = QStringLiteral("y");
const auto widthKey = QStringLiteral("width");
const auto heightKey = QStringLiteral("height");
const auto rotationKey = QStringLiteral("rotation");
const auto opacityKey = QStringLiteral("opacity");
const auto lineWidthKey = QStringLiteral("lineWidth");
const auto colorKey = QStringLiteral("color");
const auto srcKey = QStringLiteral("src");
const auto pointsKey = QStringLiteral("points");
const auto imageType = QStringLiteral("image");
const auto rectType = QStringLiteral("rect");
const auto ellipseType = QStringLiteral("ellipse");
const auto lineType = QStringLiteral("line");
const auto strokeType = QStringLiteral("stroke");
const auto decalsOnTopKey = QStringLiteral("decalsOnTop");
const auto referenceKey = QStringLiteral("reference");

QString newId()
{
    return QUuid::createUuid().toString(QUuid::WithoutBraces);
}

double tidy(double value)
{
    return std::floor(value * 10000 + 0.5) / 10000;
}

double position(double value)
{
    return tidy(std::clamp(value, -positionLimit, positionLimit));
}

double signedDegrees(double value)
{
    return tidy(value - 360. * std::floor((value + 180.) / 360.));
}

QRectF referenceRect(const QJsonObject &reference)
{
    const double w = reference.value(widthKey).toDouble(), h = reference.value(heightKey).toDouble();
    return {-w / 2, -h / 2, w, h};
}

void scaleReference(QJsonObject &reference, double width, double height, double scale)
{
    scale = std::clamp(scale, .005 / qMin(width, height), 400. / qMax(width, height));
    reference[widthKey] = tidy(width * scale);
    reference[heightKey] = tidy(height * scale);
}

QPointF at(const QJsonObject &object)
{
    return { object.value(xKey).toDouble(), object.value(yKey).toDouble() };
}

void setAt(QJsonObject &object, const QPointF &point)
{
    object.insert(xKey, position(point.x()));
    object.insert(yKey, position(point.y()));
}

QJsonObject partAt(const QJsonObject &project, int index)
{
    return project.value(partsKey).toArray().at(index).toObject();
}

QJsonObject decalAt(const QJsonObject &part, int index)
{
    return part.value(decalsKey).toArray().at(index).toObject();
}

void replacePart(QJsonObject &project, int index, const QJsonObject &part)
{
    auto parts = project.value(partsKey).toArray();
    parts.replace(index, part);
    project.insert(partsKey, parts);
}

void replaceDecal(QJsonObject &part, int index, const QJsonObject &decal)
{
    auto decals = part.value(decalsKey).toArray();
    decals.replace(index, decal);
    part.insert(decalsKey, decals);
}

QTransform pose(const QJsonObject &object)
{
    const auto center = at(object);
    QTransform transform;
    transform.translate(center.x(), center.y());
    transform.rotate(object.value(rotationKey).toDouble());
    if (object.value(QStringLiteral("reflected")).toBool())
        transform.scale(-1, 1);
    return transform;
}

QString safeFilename(QString name)
{
    name.replace(QRegularExpression(QStringLiteral(R"([<>:"/\\|?*])")), QStringLiteral("_"));
    return name.isEmpty() ? QStringLiteral("part") : name;
}

QString decalLabel(const QJsonObject &decal)
{
    const auto type = decal.value(typeKey).toString();
    if (type == rectType)
        return QObject::tr("矩形");
    if (type == ellipseType)
        return QObject::tr("椭圆");
    if (type == lineType)
        return QObject::tr("直线");
    if (type == strokeType)
        return QObject::tr("画笔");
    return decal.value(nameKey).toString(QObject::tr("图片贴花"));
}

bool fail(QString *error, const QString &message)
{
    if (error)
        *error = message;
    return false;
}

bool writePng(const QString &path, const QImage &image, QString *error)
{
    QSaveFile output(path);
    if (!output.open(QIODevice::WriteOnly))
        return fail(error, output.errorString());
    if (!image.save(&output, "PNG"))
        return fail(error, QObject::tr("无法编码 PNG。"));
    if (!output.commit())
        return fail(error, output.errorString());
    return true;
}

QJsonObject makeDecal(const QString &type, const QPointF &origin, double width, double height)
{
    return {
        { idKey, newId() }, { typeKey, type }, { xKey, position(origin.x()) },
        { yKey, position(origin.y()) }, { widthKey, tidy(width) }, { heightKey, tidy(height) },
        { rotationKey, 0 }, { opacityKey, 1 }
    };
}

QRectF decalFrame(const QJsonObject &part)
{
    if (part.value(QStringLiteral("kind")).toString() == QStringLiteral("panel")) {
        QPolygonF polygon;
        for (const auto &entry : part.value(QStringLiteral("vertices")).toArray())
            polygon.append(at(entry.toObject()));
        return polygon.boundingRect();
    }

    const auto profile = part.value(profileKey).toArray();
    if (profile.size() < 2)
        return {};
    const double bottom = profile.first().toObject().value(yKey).toDouble();
    const double top = profile.last().toObject().value(yKey).toDouble();
    const double centerY = (bottom + top) / 2;
    auto previous = profile.first().toObject();
    for (qsizetype i = 1; i < profile.size(); ++i) {
        const auto next = profile.at(i).toObject();
        const double nextY = next.value(yKey).toDouble();
        if (centerY <= nextY) {
            const double previousY = previous.value(yKey).toDouble();
            const double weight = (centerY - previousY) / (nextY - previousY);
            const double width = previous.value(widthKey).toDouble() * (1 - weight)
                + next.value(widthKey).toDouble() * weight;
            return { -width / 2, bottom, width, top - bottom };
        }
        previous = next;
    }
    return {};
}

QPainterPath decalOutline(const QJsonObject &decal)
{
    const double width = decal.value(widthKey).toDouble();
    const double height = decal.value(heightKey).toDouble();
    const auto type = decal.value(typeKey).toString();
    const QRectF bounds(-width / 2, -height / 2, width, height);
    QPainterPath path;
    if (type == ellipseType) {
        path.addEllipse(bounds);
    } else if (type == strokeType) {
        const auto points = decal.value(pointsKey).toArray();
        if (points.size() == 1) {
            const auto radius = decal.value(lineWidthKey).toDouble(0.035) / 2;
            path.addEllipse(at(points.first().toObject()), radius, radius);
        } else if (!points.isEmpty()) {
            QPolygonF samples;
            for (const auto &point : points)
                samples << at(point.toObject());
            const auto bounds = samples.boundingRect();
            auto factor = [](double desired,double actual) {
                return actual <= 1e-9 || desired == qMax(.005,actual) ? 1. : desired / actual;
            };
            path.addPolygon(QTransform::fromScale(factor(width,bounds.width()),factor(height,bounds.height())).map(samples));
        }
    } else if (type == lineType) {
        path.moveTo(-width / 2, -height / 2);
        path.lineTo(width / 2, height / 2);
    } else {
        path.addRect(bounds);
    }
    return pose(decal).map(path);
}

class EditProjectCommand final : public QUndoCommand
{
public:
    EditProjectCommand(const QString &description, std::function<void()> undo, std::function<void()> redo)
        : QUndoCommand(description), m_undo(std::move(undo)), m_redo(std::move(redo))
    {
    }

    void undo() override { m_undo(); }
    void redo() override { m_redo(); }

private:
    std::function<void()> m_undo;
    std::function<void()> m_redo;
};

} // namespace

class NativePartCanvas final : public QWidget
{
public:
    enum class Tool { Select, Box, Station, Rectangle, Circle, Line, Brush, Measure, Pan, Reference, Mask };

    explicit NativePartCanvas(NativePartEditor *editor) : QWidget(editor), m_editor(editor)
    {
        setObjectName(QStringLiteral("partCanvas"));
        setAccessibleName(tr("零件正视图绘图画布"));
        setMinimumSize(260, 260);
        setFocusPolicy(Qt::StrongFocus);
        setMouseTracking(true);
    }

    QPointF viewPoint(const QPointF &world) const
    {
        return transform().map(world);
    }

    void fit()
    {
        fitScene();
    }

    void bindZoomReadout(QLabel *level, QDoubleSpinBox *widthField)
    {
        m_level = level;
        m_widthField = widthField;
        connect(widthField, &QDoubleSpinBox::editingFinished, this, [this] {
            if (qAbs(m_widthField->value() - width() / m_scale) > .0005)
                zoom(width() / m_widthField->value() / m_scale);
        });
        updateReadout();
    }

    void updateReadout()
    {
        if (!m_level)
            return;
        m_level->setText(tr("%1 px/m").arg(qRound(m_scale)));
        const QSignalBlocker guard(m_widthField);
        m_widthField->setRange(width() / 1000., width() / 5.);
        m_widthField->setValue(width() / m_scale);
    }

    void zoom(double factor)
    {
        zoomAt(factor, { width() / 2.0, height() / 2.0 });
    }

    void setTool(Tool tool)
    {
        cancelGesture();
        m_activeHandle.clear();
        m_tool = tool;
        refreshCursor();
    }

    void clearHandle() { m_activeHandle.clear(); }
    bool placingMasks() const { return m_tool == Tool::Mask; }
    void chooseMask(int index) { m_selectedMask = index; update(); }

    void removeActive()
    {
        if (m_tool==Tool::Mask || m_operation!=Operation::None)
            return;
        if (m_tool==Tool::Reference) {
            auto project=m_editor->m_project;
            project.remove(referenceKey);
            m_editor->commitProject(project,m_editor->m_selection,tr("移除参考底图"));
            return;
        }
        if (m_activeHandle.isEmpty())
            return m_editor->m_tools->removeSelection();
        const auto part=partAt(m_editor->m_project,m_editor->m_selection.part);
        const auto points=part.value(part.value("kind")=="panel"?"vertices":"profile").toArray();
        const auto point=points.at(m_editor->m_tools->station()).toObject();
        if (!m_edgeSelected && point.value(idKey) == m_activeHandle && m_editor->m_tools->removeStation())
            clearHandle();
    }

    void setGrid(bool enabled) { m_grid = enabled; update(); }
    double snapStep() const { return m_snap ? m_step : 0.; }
    QPointF sceneCenter() const { return m_center; }
    void setSnap(bool enabled) { m_snap = enabled; }
    void setGridStep(double step) { m_step = step; update(); }
    void setInk(const QColor &color) { m_ink = color; }
    void setBrushInk(const QColor &color) { m_brushInk = color; }
    void setBrushWidth(double width) { m_brushWidth = width; }
    double viewScale() const { return m_scale; }
    void setInterior(bool value) { cancelGesture(); m_interior = value; update(); }
    void setPartsTransparency(double value) { m_partsOpacity = 1 - value / 100.; update(); }
    void setCollisions(bool value) { m_collisions = value; update(); }
    void setSymmetryGuide(bool value) { m_symmetryGuide = value; update(); }
    void setConnectionOverlay(const QJsonObject &overlay) { m_overlay = overlay; update(); }

    void cancelGesture()
    {
        if (m_operation == Operation::Reference)
            m_editor->refreshReference(m_editor->m_project.value(referenceKey).toObject());
        if (m_operation == Operation::Pan)
            m_center = m_startCenter;
        m_operation = Operation::None;
        m_preview = {};
        m_brushPoints.clear();
        refreshCursor();
        update();
    }

protected:
    void resizeEvent(QResizeEvent *event) override
    {
        QWidget::resizeEvent(event);
        if (m_fitOnResize && width() > 100 && height() > 100) {
            fitScene();
            m_fitOnResize = false;
        }
        updateReadout();
    }

    void paintEvent(QPaintEvent *) override
    {
        QPainter painter(this);
        painter.fillRect(rect(), QColor("#3c638e"));
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setRenderHint(QPainter::SmoothPixmapTransform);
        const auto &project = m_preview.isEmpty() ? m_editor->m_project : m_preview;

        painter.save();
        painter.setWorldTransform(transform());
        const auto reference = project.value(referenceKey).toObject();
        if (reference.value("visible").toBool())
            paintReference(painter, reference, false);
        painter.save();
        painter.resetTransform();
        paintGrid(painter);
        painter.restore();
        paintPreview(painter, project);
        if (m_symmetryGuide)
            paintSymmetry(painter,project);
        if (m_tool == Tool::Reference && reference.value("visible").toBool() && !m_space)
            paintReference(painter, reference, true);
        else if (m_tool == Tool::Mask)
            paintMasks(painter,project);
        else {
            if (m_selectedMask >= 0)
                paintMasks(painter,project);
            paintSelection(painter, project);
        }
        painter.restore();
        paintConnections(painter);

        if (m_operation == Operation::Box) {
            painter.setPen(QPen(QColor("#a6e8ff"), 1, Qt::DashLine));
            painter.setBrush(QColor(139, 211, 246, 30));
            painter.drawRect(QRectF(m_press, m_last).normalized());
        }
        if (m_tool == Tool::Measure && !m_ruler.isNull()) {
            const auto line = transform().map(m_ruler);
            painter.setPen(QPen(QColor("#ffdd83"), 2, Qt::DashLine));
            painter.drawLine(line);
            painter.drawText(line.center() + QPointF(8,-8), tr("%1 m").arg(tidy(m_ruler.length())));
        }

        painter.setPen(Qt::NoPen);
        painter.setBrush(QColor(17, 45, 72, 220));
        painter.drawRoundedRect(QRectF(9, 10, 65, 24), 3, 3);
        painter.setBrush(QColor("#8bd3f6"));
        painter.drawEllipse(QPointF(19, 22), 2.3, 2.3);
        painter.setPen(QColor("#d6edff"));
        painter.drawText(QRect(26, 10, 46, 24), Qt::AlignVCenter, tr("正视图"));
    }

    void wheelEvent(QWheelEvent *event) override
    {
        const auto angle = event->angleDelta();
        const auto distance = event->pixelDelta().y();
        if (angle.y() || distance)
            zoomAt(std::exp(distance ? distance * .0015 : angle.y() * .0015), event->position());
        event->accept();
    }

    void mousePressEvent(QMouseEvent *event) override
    {
        if ((event->button() != Qt::LeftButton && event->button() != Qt::MiddleButton)
            || m_operation != Operation::None)
            return;
        setFocus(Qt::MouseFocusReason);
        m_button = event->button();
        m_press = m_last = event->position();
        m_startWorld = toWorld(m_press);
        m_startCenter = m_center;
        if (event->button() == Qt::MiddleButton || m_tool == Tool::Pan || m_space) {
            m_operation = Operation::Pan;
        } else if (m_tool == Tool::Mask) {
            beginPanelEdit(event->modifiers(),true);
        } else if (m_tool == Tool::Reference) {
            beginReference();
        } else if (m_tool == Tool::Box) {
            m_operation = Operation::Box;
            m_boxModifiers = event->modifiers();
        } else if (m_tool == Tool::Measure) {
            m_operation = Operation::Measure;
            const auto origin = snapped(m_startWorld, event->modifiers());
            m_ruler = QLineF(origin, origin);
        } else if (m_tool == Tool::Station) {
            const int index = m_editor->m_selection.part;
            auto part = partAt(m_editor->m_project, index);
            if (part.isEmpty() || part.value("kind") == "panel") {
                m_editor->setStatus(tr("请先选择油箱、整流罩或管路。"));
            } else {
                int hit = -1;
                auto instance = hitInstance(m_editor->m_project, m_startWorld, &hit);
                const auto pt = snapped(NativePartRenderer::localPoint(hit == index ? instance : part, m_startWorld),
                                        event->modifiers());
                m_editor->select({index,-1,{index}});
                m_editor->m_tools->addStation(&pt);
                m_editor->useSelectionTool();
            }
        } else if (m_tool == Tool::Select) {
            clearHandle();
            if (!beginTransform(event->modifiers()) && !beginPanelEdit(event->modifiers(),false)
                && !beginPoint(event->modifiers()))
                beginSelection(event->modifiers());
        } else {
            beginDecal(event->modifiers());
        }
        refreshCursor();
        update();
        event->accept();
    }

    void mouseMoveEvent(QMouseEvent *event) override
    {
        const auto world = toWorld(event->position());
        const auto coordinates = tr("X %1　Y %2 m").arg(world.x(), 0, 'f', 2).arg(world.y(), 0, 'f', 2);
        if (auto *label = m_editor->findChild<QLabel *>(QStringLiteral("partCoordinates")))
            label->setText(coordinates);
        updateGesture(event->position(), event->modifiers());
    }

    void mouseReleaseEvent(QMouseEvent *event) override
    {
        if (event->button() != m_button || m_operation == Operation::None)
            return;
        updateGesture(event->position(), event->modifiers());
        const auto operation = m_operation;
        m_operation = Operation::None;
        if (operation == Operation::Mask) {
            commitMask();
        } else if (operation == Operation::Box) {
            boxSelect(event->modifiers());
        } else if (operation == Operation::Draw || operation == Operation::Brush) {
            if (operation == Operation::Brush || (m_last - m_press).manhattanLength() >= 4)
                m_editor->addDecal(m_target, m_newDecal);
        } else if (!m_preview.isEmpty()) {
            const auto description = operation == Operation::MoveDecal ? tr("移动贴花")
                : operation == Operation::Point ? tr("拖动轮廓点")
                : operation == Operation::Rotate ? tr("旋转零件")
                : operation == Operation::Bend ? tr("调整管路弯曲")
                : operation == Operation::Reference ? tr("调整参考底图") : tr("移动零件");
            m_editor->commitProject(m_preview, m_editor->m_selection, description);
        }
        m_preview = {};
        m_brushPoints.clear();
        refreshCursor();
        update();
        event->accept();
    }

    void keyPressEvent(QKeyEvent *event) override
    {
        if (event->key() != Qt::Key_Space) {
            QWidget::keyPressEvent(event);
            return;
        }
        m_space = true;
        refreshCursor();
        event->accept();
    }

    void keyReleaseEvent(QKeyEvent *event) override
    {
        if (event->key() != Qt::Key_Space) {
            QWidget::keyReleaseEvent(event);
            return;
        }
        m_space = false;
        refreshCursor();
        event->accept();
    }

    void focusOutEvent(QFocusEvent *event) override
    {
        m_space = false;
        refreshCursor();
        QWidget::focusOutEvent(event);
    }

    bool event(QEvent *event) override
    {
        if ((event->type() == QEvent::UngrabMouse || event->type() == QEvent::WindowDeactivate)
            && m_operation != Operation::None)
            cancelGesture();
        return QWidget::event(event);
    }

private:
    enum class Operation { None, Pan, Box, MovePart, MoveDecal, Draw, Brush, Point, Measure, Reference, Rotate, Bend, Mask };

    QTransform transform() const
    {
        QTransform result;
        result.translate(width() / 2.0, height() / 2.0);
        result.scale(m_scale, -m_scale);
        result.translate(-m_center.x(), -m_center.y());
        return result;
    }

    QPointF toWorld(const QPointF &screen) const
    {
        return transform().inverted().map(screen);
    }

    void fitScene()
    {
        auto bounds = NativePartRenderer::sceneBounds(m_editor->m_project);
        const auto reference = m_editor->m_project.value(referenceKey).toObject();
        if (bounds.isEmpty() && reference.value("visible").toBool())
            bounds = pose(reference).mapRect(referenceRect(reference));
        if (!bounds.isEmpty()) {
            m_center = bounds.center();
            m_scale = std::clamp(qMin((width() - 100) / qMax(.5, bounds.width()),
                                     (height() - 100) / qMax(.5, bounds.height())), 5., 240.);
        }
        updateReadout();
        update();
    }

    void zoomAt(double factor, const QPointF &screen)
    {
        const auto anchor = toWorld(screen);
        m_scale = std::clamp(m_scale * factor, 5., 1000.);
        m_center += anchor - toWorld(screen);
        m_fitOnResize = false;
        updateReadout();
        update();
    }

    double gridCoordinate(double value, Qt::KeyboardModifiers modifiers) const
    {
        return m_snap && !modifiers.testFlag(Qt::AltModifier)
            ? std::floor(value / m_step + .5) * m_step : value;
    }

    QPointF snapped(const QPointF &point, Qt::KeyboardModifiers modifiers) const
    {
        return {position(gridCoordinate(point.x(), modifiers)), position(gridCoordinate(point.y(), modifiers))};
    }

    void paintConnections(QPainter &painter) const
    {
        if (m_overlay.isEmpty())
            return;
        painter.save();
        const auto overlays = m_overlay.value("overlays").toObject();
        const auto pair = m_overlay.value("collision").toObject().value("pair").toObject();
        const QColor first("#8ce7ff"), second("#ffd584");
        painter.setPen(QPen(QColor("#ffafa2"), 1.5, Qt::DashLine));
        painter.setBrush(QColor(255, 102, 85, 29));
        for (auto key : {"first", "second"}) {
            QPolygonF polygon;
            for (const auto &v : pair.value(key).toArray())
                polygon << viewPoint(at(v.toObject()));
            if (polygon.size() >= 3)
                painter.drawPolygon(polygon);
        }
        painter.setBrush(Qt::NoBrush);
        for (const auto &v : overlays.value("lines").toArray()) {
            const auto line = v.toObject();
            const auto role = line.value("role").toString();
            const bool source = role == "first", joint = role == "joint";
            const auto a = viewPoint(at(line.value("start").toObject()));
            const auto b = viewPoint(at(line.value("end").toObject()));
            painter.setPen(QPen(joint ? QColor("#edfaff") : source ? first : second,
                                joint ? 1.2 : 3.5, source ? Qt::SolidLine : Qt::DashLine));
            painter.drawLine(a, b);
            if (line.contains("normal") && !line.value("nativeWithoutNormal").toBool()) {
                QPointF n = at(line.value("normal").toObject());
                auto mid = (a + b) / 2.;
                painter.drawLine(mid, mid + QPointF(13 * n.x(), -13 * n.y()));
            }
        }
        const auto points = overlays.value("points").toArray();
        if (points.size() == 2) {
            const auto a = viewPoint(at(points.at(0).toObject())), b = viewPoint(at(points.at(1).toObject()));
            painter.setPen(QPen(QColor("#edfaff"), 1.2, Qt::DashLine));
            painter.drawLine(a, b);
            painter.setPen(QPen(second, 2));
            painter.drawEllipse(b, 8, 8);
            painter.setPen(QPen(first, 2));
            painter.drawEllipse(a, 5, 5);
        }
        painter.restore();
    }

    // Interior preview is a view-only ordering. Keep export and undo data untouched.
    QJsonObject previewProject(const QJsonObject &project) const
    {
        if (!m_interior)
            return project;
        const auto parts = project.value(partsKey).toArray();
        QSet<QString> fairings;
        for (const auto &v : parts)
            if (v.toObject().value("kind") == "fairing")
                fairings.insert(v.toObject().value(idKey).toString());
        for (const auto &value : project.value("components").toArray()) {
            const auto c = value.toObject();
            if (!c.value("gameModules").toObject().contains("fairing"))
                continue;
            const auto ids = c.value("memberIds").toArray();
            if (std::none_of(ids.cbegin(), ids.cend(), [&](const auto &id) { return fairings.contains(id.toString()); }))
                for (const auto &id : ids)
                    fairings.insert(id.toString());
        }
        if (fairings.isEmpty())
            return project;
        QJsonArray ordered;
        const bool custom = project.value("customLayerOrder").toBool();
        for (bool cover : {true, false})
            for (bool front : {false, true})
                for (bool pipe : {false, true})
                    for (const auto &v : parts) {
                        auto part = v.toObject();
                        if (cover != fairings.contains(part.value(idKey).toString())
                            || part.value("front").toBool() != front || (!custom && part.value("kind") == "pipe") != pipe)
                            continue;
                        if (cover)
                            part.remove("front");
                        ordered.append(part);
                    }
        auto result = project;
        result[partsKey] = ordered;
        result["customLayerOrder"] = true;
        return result;
    }

    QJsonObject hitInstance(const QJsonObject &project, const QPointF &where, int *index) const
    {
        auto hit = NativePartRenderer::hitPartInstance(previewProject(project), where, index);
        if (m_interior && *index >= 0) {
            const auto parts = project.value(partsKey).toArray();
            for (int i = 0; i < parts.size(); ++i)
                if (parts.at(i).toObject().value(idKey) == hit.value(idKey)) {
                    *index = i;
                    break;
                }
        }
        return hit;
    }

    void paintSymmetry(QPainter &painter, const QJsonObject &project) const
    {
        const auto &s = m_editor->m_selection;
        const auto active = partAt(project,s.part);
        QJsonObject component;
        for (const auto &v : project.value("components").toArray()) {
            const auto c = v.toObject();
            if (c.value("id") == s.node) {
                component = c;
                break;
            }
            if (c.value("memberIds").toArray().contains(active.value(idKey)))
                component = c;
        }
        auto axis = (component.isEmpty() ? project : component).value("symmetry").toObject();
        if (s.parts.size()==1 && s.node.isEmpty() && active.contains("mirrorAxis"))
            axis = active.value("mirrorAxis").toObject();
        const double radians = qDegreesToRadians(component.value(rotationKey).toDouble() + axis.value(rotationKey).toDouble());
        const QPointF n(std::cos(radians),std::sin(radians));
        const QPointF mid = m_center + n * (axis.value("axisX").toDouble() + QPointF::dotProduct(at(component)-m_center,n));
        const QPointF end = QPointF(-n.y(),n.x()) * (std::hypot(width(),height()) / (2*m_scale));
        painter.save();
        QPen pen(QColor(166,237,255,204),1.25);
        pen.setCosmetic(true);
        pen.setDashPattern({5.6,4});
        painter.setPen(pen);
        painter.drawLine(mid-end,mid+end);
        painter.restore();
    }

    void paintPreview(QPainter &painter, const QJsonObject &project) const
    {
        const auto scene = previewProject(project);
        const auto ratio = devicePixelRatioF();
        if (m_partsOpacity >= 1) {
            NativePartRenderer::paint(painter, scene, m_scale * ratio);
        } else if (m_partsOpacity > 0) {
            // Composite once, so overlapping parts do not become darker than their neighbours.
            QImage artwork(size() * ratio, QImage::Format_ARGB32_Premultiplied);
            artwork.setDevicePixelRatio(ratio);
            artwork.fill(Qt::transparent);
            QPainter layer(&artwork);
            layer.setRenderHints(painter.renderHints());
            layer.setWorldTransform(transform());
            NativePartRenderer::paint(layer, scene, m_scale * ratio);
            layer.end();
            painter.save();
            painter.resetTransform();
            painter.setOpacity(m_partsOpacity);
            painter.drawImage(QPointF(), artwork);
            painter.restore();
        }
        if (!m_collisions)
            return;
        painter.save();
        QSet<QString> visible;
        const auto parts = project.value(partsKey).toArray();
        const auto viewport = transform().inverted().mapRect(QRectF(rect()));
        for (int row : NativePartRenderer::partsInBox(project,viewport,true))
            visible.insert(parts.at(row).toObject().value(idKey).toString());
        const auto active = partAt(project,m_editor->m_selection.part).value(idKey);
        QList<QPolygonF> normal,selected;
        for (const auto &v : NativePartRenderer::instances(scene)) {
            const auto part = v.toObject();
            if (!visible.contains(part.value(idKey).toString()))
                continue;
            const bool current = active == part.value(idKey) && !part.value("reflected").toBool();
            (current ? selected : normal).append(NativePartRenderer::worldContour(part));
        }
        for (bool fill : {true,false}) {
            for (bool current : {false,true}) {
                QPen pen(current ? QColor("#ffdb80") : QColor("#a0e9d9"),current ? 2 : 1.25);
                pen.setCosmetic(true);
                painter.setPen(fill ? QPen(Qt::NoPen) : pen);
                painter.setBrush(fill ? QBrush(current ? QColor(255,209,105,36) : QColor(110,240,204,23)) : QBrush(Qt::NoBrush));
                for (const auto &outline : current ? selected : normal)
                    painter.drawPolygon(outline);
            }
        }
        painter.restore();
    }

    QList<QJsonObject> panelInstances(const QJsonObject &project) const
    {
        const auto &s = m_editor->m_selection;
        const auto active = partAt(project,s.part);
        if (s.parts.size()!=1 || active.value("kind")!="panel" ||
            NativePartRenderer::selectionBounds(project,s.parts).isEmpty())
            return {};
        QList<QJsonObject> result;
        for (const auto &v : NativePartRenderer::instances(project))
            if (v.toObject().value(idKey)==active.value(idKey))
                result.append(v.toObject());
        return result;
    }

    void paintMasks(QPainter &painter,const QJsonObject &project) const
    {
        for (const auto &instance : panelInstances(project)) {
            painter.save();
            painter.setWorldTransform(pose(instance),true);
            QPen pen(QColor("#b2d3f0"),1,Qt::DashLine);
            pen.setCosmetic(true);
            painter.setPen(pen);
            painter.setBrush(Qt::NoBrush);
            QPolygonF shape;
            for (const auto &v : instance.value("vertices").toArray())
                shape << at(v.toObject());
            if (placingMasks())
                painter.drawPolygon(shape);
            pen.setColor(QColor("#ffd79a"));
            painter.setPen(pen);
            painter.setBrush(QColor(255,177,100,48));
            int index = -1;
            for (const auto &v : instance.value("panelMasks").toArray()) {
                ++index;
                if (!placingMasks() && index != m_selectedMask)
                    continue;
                pen.setStyle(index == m_selectedMask ? Qt::SolidLine : Qt::DashLine);
                painter.setPen(pen);
                const auto mask=v.toObject();
                painter.drawRect(QRectF(at(mask),QSizeF(mask.value(widthKey).toDouble(),mask.value(heightKey).toDouble())));
            }
            if (m_operation==Operation::Mask) {
                pen.setStyle(Qt::SolidLine);
                painter.setPen(pen);
                painter.drawRect(m_mask);
            }
            painter.restore();
        }
    }

    static double distanceToEdge(QPointF point,QPointF a,QPointF b)
    {
        const QPointF dir=b-a;
        const double len2=QPointF::dotProduct(dir,dir);
        const double weight=len2 ? std::clamp(QPointF::dotProduct(point-a,dir)/len2,0.,1.) : 0.;
        return QLineF(point,a+dir*weight).length();
    }

    bool beginPanelEdit(Qt::KeyboardModifiers modifiers,bool masking)
    {
        if (!masking && modifiers & (Qt::ControlModifier | Qt::MetaModifier))
            return false;
        const auto &project=m_editor->m_project;
        const auto &s=m_editor->m_selection;
        if (!masking && (s.decal>=0 || !s.node.isEmpty()))
            return false;
        const auto instances=panelInstances(project);
        if (instances.isEmpty())
            return false;
        double closest = masking ? std::numeric_limits<double>::infinity() : 7 / m_scale;
        int edge = -1, vertex = -1;
        double vertexDistance=10 / m_scale;
        QJsonObject nearest;
        for (const auto &instance : instances) {
            const auto local=pose(instance).inverted().map(m_startWorld);
            QPolygonF polygon;
            for (const auto &v : instance.value("vertices").toArray())
                polygon << at(v.toObject());
            if (masking && polygon.containsPoint(local,Qt::OddEvenFill)) {
                nearest=instance;
                break;
            }
            for (int i=0;i<polygon.size();++i) {
                const double d=distanceToEdge(local,polygon[i],polygon[(i+1)%polygon.size()]);
                if (d<closest) {
                    closest=d;
                    edge=i;
                    nearest=instance;
                }
                const double gap=QLineF(local,polygon[i]).length();
                if (!masking && gap<vertexDistance) {
                    vertexDistance=gap;
                    vertex=i;
                    m_instance=instance;
                    m_originLocal=polygon[i];
                }
            }
        }
        if (!masking) {
            if (vertex>=0) {
                m_target=vertex;
                m_operation=Operation::Point;
                m_editor->m_tools->selectStation(vertex);
                m_activeHandle=m_instance.value("vertices").toArray().at(vertex).toObject().value(idKey).toString();
                m_edgeSelected=false;
                return true;
            }
            if (edge<0)
                return false;
            m_editor->m_tools->selectStation(edge);
            m_activeHandle=nearest.value("vertices").toArray().at(edge).toObject().value(idKey).toString();
            m_edgeSelected=true;
            m_editor->setStatus(tr("已选中第 %1 条边，可加点或调整边缘虚化。").arg(edge+1));
            return true;
        }
        if (nearest.isEmpty())
            return false;
        m_instance=nearest;
        m_target=s.part;
        m_originLocal=snapped(pose(nearest).inverted().map(m_startWorld),modifiers);
        m_operation=Operation::Mask;
        m_mask={};
        return true;
    }

    void commitMask()
    {
        if (QLineF(m_press,m_last).length()<4 || m_mask.width()<.01-1e-8 || m_mask.height()<.01-1e-8) {
            m_editor->setStatus(tr("请拖出宽高至少 0.01 m 的蒙版矩形。"));
            return;
        }
        auto next=m_editor->m_project;
        auto part=partAt(next,m_target);
        auto masks=part.value("panelMasks").toArray();
        if (part.value(idKey)!=m_instance.value(idKey) || masks.size()>=64)
            return;
        masks.append(QJsonObject{{xKey,tidy(m_mask.left())},{yKey,tidy(m_mask.top())},
                                 {widthKey,tidy(m_mask.width())},{heightKey,tidy(m_mask.height())}});
        part["panelMasks"]=masks;
        replacePart(next,m_target,part);
        m_editor->commitProject(next,m_editor->m_selection,tr("已添加蒙版矩形"));
        m_editor->findChild<QComboBox *>("panelMaskList")->setCurrentIndex(masks.size());
    }

    void paintReference(QPainter &painter, const QJsonObject &ref, bool frame)
    {
        if (m_referenceSource != ref.value(srcKey).toString()) {
            m_referenceSource = ref.value(srcKey).toString();
            QByteArray bytes = QByteArray::fromBase64(m_referenceSource.section(',', 1).toLatin1());
            QBuffer source(&bytes);
            source.open(QIODevice::ReadOnly);
            QImageReader reader(&source);
            reader.setAutoTransform(true);
            m_referenceImage = reader.read();
        }
        const auto box = referenceRect(ref);
        painter.save();
        painter.setWorldTransform(pose(ref), true);
        if (!frame) {
            painter.setOpacity(ref.value(opacityKey).toDouble(.5));
            painter.scale(1,-1);
            painter.drawImage(box, m_referenceImage);
        } else {
            QPen pen(QColor("#8ce7ff"), 1.6, Qt::DashLine);
            pen.setCosmetic(true);
            painter.setPen(pen);
            painter.setBrush(Qt::NoBrush);
            painter.drawRect(box);
            pen.setStyle(Qt::SolidLine);
            painter.setPen(pen);
            painter.setBrush(QColor("#15304a"));
            const QPointF top(0,box.bottom()), tip = top + QPointF(0,30 / m_scale);
            painter.drawLine(top, tip);
            painter.drawEllipse(tip,6 / m_scale,6 / m_scale);
            for (const auto &corner : {box.topLeft(),box.topRight(),box.bottomLeft(),box.bottomRight()})
                painter.drawEllipse(corner,5 / m_scale,5 / m_scale);
        }
        painter.restore();
    }

    void beginReference()
    {
        const auto ref = m_editor->m_project.value(referenceKey).toObject();
        if (!ref.value("visible").toBool())
            return;
        const auto box = referenceRect(ref);
        const auto local = pose(ref).inverted().map(m_startWorld);
        m_rotatingReference = QLineF(local, {0, box.bottom() + 30 / m_scale}).length() * m_scale <= 12;
        double closest = 11;
        m_corner = {};
        for (const auto &corner : {box.topLeft(),box.topRight(),box.bottomLeft(),box.bottomRight()}) {
            const auto distance = QLineF(local, corner).length() * m_scale;
            if (distance < closest) {
                closest = distance;
                m_corner = corner;
            }
        }
        if (m_rotatingReference || !m_corner.isNull() || box.contains(local))
            m_operation = Operation::Reference;
    }

    void moveReference(const QPointF &world, Qt::KeyboardModifiers modifiers)
    {
        auto ref = m_editor->m_project.value(referenceKey).toObject();
        const auto center = at(ref);
        if (QLineF(m_press, m_last).length() > 2) {
            if (m_rotatingReference) {
                if (QLineF(world, center).length() * m_scale < 3)
                    return;
                auto angle = [&](QPointF p) {
                    return qRadiansToDegrees(std::atan2(p.y() - center.y(), p.x() - center.x()));
                };
                double value = ref.value(rotationKey).toDouble() + angle(world) - angle(m_startWorld);
                if (modifiers & Qt::ShiftModifier)
                    value = 15 * std::floor(value / 15 + .5);
                ref[rotationKey] = signedDegrees(value);
            } else if (!m_corner.isNull()) {
                // Keep the opposite corner fixed and project onto the rotated diagonal.
                const auto box = referenceRect(ref);
                const auto corner = pose(ref).map(m_corner), opposite = 2 * center - corner;
                const auto diagonal = corner - opposite;
                const auto moved = corner + world - m_startWorld;
                const QPointF dest(gridCoordinate(moved.x(), modifiers), gridCoordinate(moved.y(), modifiers));
                double lower = .005 / qMin(box.width(),box.height());
                double upper = 400. / qMax(box.width(),box.height());
                auto constrain = [&](double origin, double span) {
                    if (std::abs(span) < 1e-10)
                        return;
                    const double a = 2 * (-200 - origin) / span, b = 2 * (200 - origin) / span;
                    lower = qMax(lower,qMin(a,b));
                    upper = qMin(upper,qMax(a,b));
                };
                constrain(opposite.x(), diagonal.x());
                constrain(opposite.y(), diagonal.y());
                const double projected = QPointF::dotProduct(dest - opposite, diagonal) /
                                         QPointF::dotProduct(diagonal, diagonal);
                const double scale = std::clamp(projected, lower, qMax(lower,upper));
                setAt(ref, opposite + scale * diagonal / 2);
                scaleReference(ref,box.width(),box.height(),scale);
            } else {
                setAt(ref, snapped(center + world - m_startWorld, modifiers));
            }
        }
        m_editor->refreshReference(ref);
        m_preview = m_editor->m_project;
        m_preview[referenceKey] = ref;
    }

    void paintGrid(QPainter &painter) const
    {
        if (!m_grid)
            return;
        const auto first = toWorld({ 0, double(height()) });
        const auto last = toWorld({ double(width()), 0 });
        const auto drawLines = [&](double step, const QPen &pen) {
            if (step * m_scale < 7)
                return;
            painter.setPen(pen);
            for (int i = qCeil(first.x() / step); i * step <= last.x(); ++i) {
                const double pixel = viewPoint({i * step, 0}).x();
                painter.drawLine(QPointF(pixel, 0), QPointF(pixel, height()));
            }
            for (int i = qCeil(first.y() / step); i * step <= last.y(); ++i) {
                const double pixel = viewPoint({0, i * step}).y();
                painter.drawLine(QPointF(0, pixel), QPointF(width(), pixel));
            }
        };
        QPen minor(QColor("#31557f"));
        minor.setDashPattern({1, 4});
        drawLines(m_step, minor);
        drawLines(qMax(1., m_step), QPen(QColor("#2c4c73"), 1.15));
        painter.setPen(QPen(QColor("#263e60"), 1.7));
        const QPointF origin = viewPoint({ 0, 0 });
        painter.drawLine(QPointF(origin.x(), 0), QPointF(origin.x(), height()));
        painter.drawLine(QPointF(0, origin.y()), QPointF(width(), origin.y()));
    }

    // Return the on-screen positions with unbent model coordinates for drag deltas.
    template<class Visit>
    void handles(const QJsonObject &project, Visit visit) const
    {
        const auto &s = m_editor->m_selection;
        if ((m_tool != Tool::Select && m_tool != Tool::Station) || s.parts.size() != 1 || s.decal >= 0
                || !s.node.isEmpty() || NativePartRenderer::selectionBounds(project, s.parts).isEmpty())
            return;
        const auto part = partAt(project, s.part);
        const auto matrix = pose(part);
        const bool panel = part.value("kind") == "panel";
        const auto points = part.value(panel ? "vertices" : "profile").toArray();
        if (points.size() < 2) return;
        const double root = at(points.first().toObject()).y();
        const double height = at(points.last().toObject()).y() - root;
        const double k = part.value("kind") == "pipe" && height > 0
                ? qDegreesToRadians(part.value("bend").toDouble()) / height : 0;
        for (int i = 0; i < points.size(); ++i) {
            const auto p = points.at(i).toObject();
            if (panel) {
                visit(i, at(p), matrix.map(at(p)));
                continue;
            }
            for (int side : {-1, 1}) {
                const QPointF local(side * p.value("width").toDouble() / 2, at(p).y());
                QPointF bent = local;
                if (k) {
                    const auto angle = k * (local.y() - root);
                    bent = {(1 - std::cos(angle)) / k + local.x() * std::cos(angle),
                        root + std::sin(angle) * (1 / k - local.x())};
                }
                visit(i, local, matrix.map(bent));
            }
        }
    }

    bool beginPoint(Qt::KeyboardModifiers modifiers)
    {
        if (modifiers & (Qt::ControlModifier | Qt::MetaModifier)) return false;
        double closest = 8;
        handles(m_editor->m_project, [&](int i, const QPointF &local, const QPointF &world) {
            const double distance = QLineF(m_press, viewPoint(world)).length();
            if (distance > closest) return;
            closest = distance;
            m_originLocal = local;
            m_target = i;
            m_operation = Operation::Point;
        });
        if (m_operation != Operation::Point) return false;
        m_instance = partAt(m_editor->m_project, m_editor->m_selection.part);
        m_editor->m_tools->selectStation(m_target);
        m_activeHandle=m_instance.value(profileKey).toArray().at(m_target).toObject().value(idKey).toString();
        m_edgeSelected=false;
        return true;
    }

    struct TransformHandle {
        QPointF pivot, start, end;
        double angle = 0;
        bool pipe = false;
    };

    bool transformHandle(const QJsonObject &project, TransformHandle &handle) const
    {
        const auto &s = m_editor->m_selection;
        if (m_tool!=Tool::Select || m_space || s.part<0 || s.decal>=0 ||
            NativePartRenderer::selectionBounds(project,s.parts).isEmpty())
            return false;
        QJsonObject target;
        if (!s.node.isEmpty()) {
            for (const auto *type : {"groups","components"})
                for (const auto &v : project.value(type).toArray())
                    if (v.toObject().value(idKey) == s.node)
                        target = v.toObject();
        }
        const bool group = !target.isEmpty();
        if (!group && s.parts.size()!=1)
            return false;
        if (!group)
            target = partAt(project,s.part);
        handle.angle = target.value(rotationKey).toDouble();
        handle.pivot = at(target);
        const auto frame = pose(target);
        const double lever = 30 / m_scale;
        if (group || target.value("kind")=="panel") {
            auto bounds = decalFrame(target);
            if (group) {
                const auto inv = frame.inverted();
                QSet<QString> ids;
                for (int row : s.parts)
                    ids.insert(partAt(project,row).value(idKey).toString());
                for (const auto &v : NativePartRenderer::instances(project)) {
                    const auto inst = v.toObject();
                    if (!ids.contains(inst.value(idKey).toString()))
                        continue;
                    if (inst.value("reflected").toBool() && project.value("groups").toArray().contains(target))
                        continue;
                    bounds |= inv.map(NativePartRenderer::worldContour(inst)).boundingRect();
                }
            }
            if (bounds.isEmpty())
                return false;
            QPointF top(bounds.center().x(),bounds.bottom());
            handle.start = frame.map(top);
            handle.end = frame.map(top + QPointF(0,lever));
        } else {
            const auto profile = target.value(profileKey).toArray();
            if (profile.isEmpty())
                return false;
            handle.pipe = target.value("kind")=="pipe";
            handle.start = NativePartRenderer::worldPoint(target,QPointF(0,at(profile.last().toObject()).y()));
            const auto theta = qDegreesToRadians(handle.angle - target.value("bend").toDouble());
            handle.end = handle.start + lever * QPointF(-std::sin(theta),std::cos(theta));
        }
        return true;
    }

    void drawTransform(QPainter &painter, const QJsonObject &project) const
    {
        TransformHandle h;
        if (!transformHandle(project,h))
            return;
        painter.save();
        QPen pen(QColor("#ffdc98"),1.5);
        pen.setCosmetic(true);
        painter.setPen(pen);
        painter.setBrush(QColor("#294762"));
        painter.drawLine(h.start,h.end);
        painter.drawEllipse(h.end,5.5/m_scale,5.5/m_scale);
        if (h.pipe) {
            auto dx=QPointF(7/m_scale,0),dy=QPointF(0,7/m_scale);
            painter.drawPolygon(QPolygonF{h.start+dx,h.start+dy,h.start-dx,h.start-dy});
        }
        painter.restore();
    }

    bool beginTransform(Qt::KeyboardModifiers modifiers)
    {
        if (modifiers & (Qt::ControlModifier | Qt::MetaModifier))
            return false;
        TransformHandle h;
        if (!transformHandle(m_editor->m_project,h))
            return false;
        if (h.pipe && QLineF(m_startWorld,h.start).length()*m_scale<=11) {
            auto part = partAt(m_editor->m_project,m_editor->m_selection.part);
            const auto root = part.value(profileKey).toArray().first().toObject();
            m_pivot = pose(part).map(QPointF(0.,at(root).y()));
            m_initialAngle = part.value("bend").toDouble();
            m_operation = Operation::Bend;
        } else if (QLineF(m_startWorld,h.end).length()*m_scale<=12) {
            m_pivot = h.pivot;
            m_initialAngle = h.angle;
            m_operation = Operation::Rotate;
        } else {
            return false;
        }
        return true;
    }

    void moveTransform(const QPointF &world, Qt::KeyboardModifiers modifiers)
    {
        if (QLineF(m_press,m_last).length()<=2) {
            m_preview = {};
            return;
        }
        if (QLineF(m_pivot,world).length()*m_scale<=3)
            return;
        auto angle = [&](QPointF p) { return qRadiansToDegrees(std::atan2(p.y()-m_pivot.y(), p.x()-m_pivot.x())); };
        const double delta = signedDegrees(angle(world)-angle(m_startWorld));
        double value = m_initialAngle + (m_operation == Operation::Bend ? -2 : 1)*delta;
        if (modifiers & Qt::ShiftModifier)
            value = 15 * std::floor(value / 15 + .5);
        auto next = m_editor->m_project;
        if (m_operation == Operation::Bend) {
            const int row = m_editor->m_selection.part;
            auto part = partAt(next,row);
            const auto profile = part.value(profileKey).toArray();
            const double length = at(profile.last().toObject()).y() - at(profile.first().toObject()).y();
            double width = .02;
            for (const auto &station : profile)
                width = qMax(width,station.toObject().value(widthKey).toDouble());
            const double limit = std::floor(qMin(150.,qRadiansToDegrees(1.8*length/width))*10000)/10000.;
            part["bend"] = tidy(std::clamp(value,-limit,limit));
            replacePart(next,row,part);
        } else if (!m_editor->m_tools->rotateBy(next,signedDegrees(value)-m_initialAngle)) {
            return;
        }
        m_preview = next;
    }

    void paintSelection(QPainter &painter, const QJsonObject &project) const
    {
        const auto &selection = m_editor->m_selection;
        QPen outline(QColor("#a6e8ff"), 1, Qt::DashLine);
        outline.setCosmetic(true);
        painter.setPen(outline);
        painter.setBrush(Qt::NoBrush);
        auto parts = selection.parts;
        if (selection.decal >= 0)
            parts.remove(selection.part);
        for (const QRectF &bounds : NativePartRenderer::selectionBounds(project, parts))
            painter.drawRect(bounds);
        painter.save();
        QPen pen(QColor("#a6e8ff"),1);
        pen.setCosmetic(true);
        painter.setPen(pen);
        handles(project, [&](int row, const QPointF &, const QPointF &pt) {
            painter.setBrush(row == m_editor->m_tools->station() ? QColor("#ffcd68") : QColor("#142233"));
            painter.drawEllipse(pt, 4.5 / m_scale, 4.5 / m_scale);
        });
        painter.restore();
        if (selection.decal >= 0) {
            const auto part = partAt(project, selection.part);
            painter.drawPath(pose(part).map(decalOutline(decalAt(part, selection.decal))));
        }
        if (m_operation == Operation::Draw || m_operation == Operation::Brush) {
            painter.drawPath(pose(m_instance).map(decalOutline(m_newDecal)));
        }
        drawTransform(painter,project);
    }

    void refreshCursor()
    {
        if (m_operation == Operation::Pan)
            setCursor(Qt::ClosedHandCursor);
        else if (m_space || m_tool == Tool::Pan)
            setCursor(Qt::OpenHandCursor);
        else
            setCursor(m_tool == Tool::Select ? Qt::ArrowCursor : Qt::CrossCursor);
    }

    int hitDecal(const QJsonObject &part, const QPointF &local) const
    {
        const auto decals = part.value(decalsKey).toArray();
        for (int index = int(decals.size()) - 1; index >= 0; --index) {
            const auto decal = decals.at(index).toObject();
            const auto type = decal.value(typeKey).toString();
            const auto path = decalOutline(decal);
            if (type == lineType || type == strokeType) {
                QPainterPathStroker stroke;
                stroke.setWidth(qMax(6 / m_scale, decal.value(lineWidthKey).toDouble(.035)));
                if (stroke.createStroke(path).contains(local) || path.contains(local))
                    return index;
            } else if (path.contains(local)) {
                return index;
            }
        }
        return -1;
    }

    void togglePartSelection(int index)
    {
        auto selection = m_editor->m_selection;
        selection.node.clear();
        selection.components.clear();
        if (selection.parts.remove(index)) {
            selection.part = selection.parts.isEmpty() ? -1 : *selection.parts.begin();
        } else {
            selection.parts.insert(index);
            selection.part = index;
        }
        selection.decal = -1;
        m_editor->select(selection);
    }

    void beginSelection(Qt::KeyboardModifiers modifiers)
    {
        const auto &project = m_editor->m_project;
        int index = -1;
        m_instance = hitInstance(project, m_startWorld, &index);
        auto selection = m_editor->m_selection;
        if (index < 0) {
            m_editor->select({});
            return;
        }
        if (modifiers & (Qt::ControlModifier | Qt::MetaModifier)) {
            togglePartSelection(index);
            return;
        }
        m_target = index;
        if (selection.parts.size() < 2 || !selection.parts.contains(index)) {
            m_targetDecal = hitDecal(m_instance, NativePartRenderer::localPoint(m_instance, m_startWorld));
            selection = { index, m_targetDecal, { index } };
            if (m_targetDecal < 0 && !modifiers.testFlag(Qt::AltModifier))
                m_editor->m_tools->expandGroup(selection);
        } else {
            m_targetDecal = -1;
            selection.part = index;
            selection.decal = -1;
        }
        m_editor->select(selection);
        m_operation = m_targetDecal >= 0 ? Operation::MoveDecal : Operation::MovePart;
    }

    void beginDecal(Qt::KeyboardModifiers modifiers)
    {
        const auto project = m_editor->m_project;
        int index = m_editor->m_selection.part;
        int hitIndex = -1;
        const auto hit = hitInstance(project, m_startWorld, &hitIndex);
        if (m_tool == Tool::Brush)
            index = hitIndex;
        const auto part = partAt(project, index);
        if (part.isEmpty()) {
            m_editor->setStatus(m_tool == Tool::Brush ? tr("请在零件表面开始绘制。") : tr("请先选择零件。"));
            return;
        }
        m_target = index;
        m_instance = index == hitIndex ? hit : part;
        m_originLocal = NativePartRenderer::localPoint(m_instance, m_startWorld);
        m_operation = m_tool == Tool::Brush ? Operation::Brush : Operation::Draw;
        m_newDecal = {};
        m_brushPoints.clear();
        if (m_operation == Operation::Brush)
            updateBrush(m_originLocal);
        else {
            m_originLocal = snapped(m_originLocal, modifiers);
            updateShape(m_originLocal, modifiers);
        }
    }

    void updateShape(const QPointF &to, Qt::KeyboardModifiers modifiers)
    {
        double dx = std::clamp(to.x() - m_originLocal.x(), -positionLimit, positionLimit);
        double dy = std::clamp(to.y() - m_originLocal.y(), -positionLimit, positionLimit);
        const bool line = m_tool == Tool::Line;
        if (modifiers.testFlag(Qt::ShiftModifier)) {
            if (line) {
                if (std::abs(dx) >= std::abs(dy))
                    dy = 0;
                else
                    dx = 0;
            } else {
                const double size = qMax(std::abs(dx), std::abs(dy));
                dx = dx < 0 ? -size : size;
                dy = dy < 0 ? -size : size;
            }
        }
        const auto type = line ? lineType : m_tool == Tool::Circle ? ellipseType : rectType;
        const auto id = m_newDecal.value(idKey).toString();
        m_newDecal = makeDecal(type, m_originLocal + QPointF(dx / 2, dy / 2),
                              line ? dx : qMax(.005, std::abs(dx)),
                              line ? dy : qMax(.005, std::abs(dy)));
        if (!id.isEmpty())
            m_newDecal.insert(idKey, id);
        m_newDecal.insert(colorKey, m_ink.name());
        m_newDecal.insert(lineWidthKey, .035);
    }

    void updateBrush(const QPointF &point)
    {
        const QPointF next(position(point.x()), position(point.y()));
        if (!m_brushPoints.isEmpty() && QLineF(m_brushPoints.last(), next).length() < 1.25 / m_scale)
            return;
        if (m_brushPoints.size() == maxStrokePoints) {
            QPolygonF reduced;
            for (qsizetype i = 0; i < m_brushPoints.size(); i += 2)
                reduced.append(m_brushPoints.at(i));
            reduced.append(m_brushPoints.last());
            m_brushPoints = std::move(reduced);
        }
        m_brushPoints.append(next);
        const auto bounds = m_brushPoints.boundingRect();
        const auto middle = bounds.center();
        m_newDecal = makeDecal(strokeType, middle, qMax(.005, bounds.width()), qMax(.005, bounds.height()));
        m_newDecal.insert(colorKey, m_brushInk.name());
        m_newDecal.insert(lineWidthKey, m_brushWidth);
        QJsonArray points;
        for (const auto &sample : std::as_const(m_brushPoints))
            points.append(QJsonObject{ { xKey, tidy(sample.x() - middle.x()) },
                                       { yKey, tidy(sample.y() - middle.y()) } });
        m_newDecal.insert(pointsKey, points);
    }

    void boxSelect(Qt::KeyboardModifiers modifiers)
    {
        const auto &project = m_editor->m_project;
        const auto end = toWorld(m_last);
        QList<int> hits;
        if (QLineF(m_press, m_last).length() < boxClickDistance) {
            int hit = -1;
            hitInstance(project, end, &hit);
            if (m_boxModifiers & (Qt::ControlModifier | Qt::MetaModifier)) {
                if (hit >= 0)
                    togglePartSelection(hit);
                return;
            }
            if (hit >= 0)
                hits.append(hit);
        } else {
            const QRectF box = QRectF(toWorld(m_press), end).normalized();
            hits = NativePartRenderer::partsInBox(project, box, m_last.x() < m_press.x());
        }

        NativePartEditor::Selection selection;
        if ((modifiers | m_boxModifiers) & (Qt::ControlModifier | Qt::MetaModifier | Qt::ShiftModifier))
            selection = m_editor->m_selection;
        selection.decal = -1;
        selection.node.clear();
        selection.components.clear();
        for (const int index : hits) {
            selection.parts.insert(index);
            selection.part = index;
        }
        m_editor->select(selection);
        m_editor->useSelectionTool();
    }

    void updateGesture(const QPointF &screen, Qt::KeyboardModifiers modifiers)
    {
        if (m_operation == Operation::None)
            return;
        m_last = screen;
        const auto world = toWorld(screen);
        if (m_operation == Operation::Pan) {
            const auto delta = screen - m_press;
            m_center = m_startCenter + QPointF(-delta.x() / m_scale, delta.y() / m_scale);
            m_fitOnResize = false;
        } else if (m_operation == Operation::Mask) {
            const auto local=snapped(pose(m_instance).inverted().map(world),modifiers);
            m_mask=QRectF(m_originLocal,local).normalized();
        } else if (m_operation == Operation::Bend || m_operation == Operation::Rotate) {
            moveTransform(world,modifiers);
        } else if (m_operation == Operation::Reference) {
            moveReference(world, modifiers);
        } else if (m_operation == Operation::Measure) {
            m_ruler.setP2(snapped(world, modifiers));
            m_editor->setStatus(tr("距离 %1 m，ΔX %2，ΔY %3").arg(tidy(m_ruler.length()))
                                .arg(tidy(m_ruler.dx())).arg(tidy(m_ruler.dy())));
        } else if (m_operation == Operation::Point) {
            const auto delta = NativePartRenderer::localPoint(m_instance, world)
                             - NativePartRenderer::localPoint(m_instance, m_startWorld);
            auto next = snapped(m_originLocal + delta, modifiers);
            if (std::abs(delta.x()) * m_scale <= 1) next.setX(m_originLocal.x());
            if ((modifiers & Qt::ShiftModifier) || std::abs(delta.y()) * m_scale <= 1)
                next.setY(m_originLocal.y());
            if (m_instance.value("kind") != "panel") next.setX(std::abs(next.x()) * 2);
            auto draft = m_editor->m_project;
            if (m_editor->m_tools->reshape(draft, m_target, next, false)) m_preview = draft;
        } else if (m_operation == Operation::Draw || m_operation == Operation::Brush) {
            const auto local = NativePartRenderer::localPoint(m_instance, world);
            if (m_operation == Operation::Brush)
                updateBrush(local);
            else
                updateShape(snapped(local, modifiers), modifiers);
        } else if (m_operation == Operation::MovePart || m_operation == Operation::MoveDecal) {
            updateMove(world, QLineF(m_press, screen).length() > 2, modifiers);
        }
        update();
    }

    void updateMove(const QPointF &world, bool moved, Qt::KeyboardModifiers modifiers)
    {
        m_preview = {};
        if (!moved)
            return;
        auto project = m_editor->m_project;
        if (m_operation == Operation::MoveDecal) {
            auto part = partAt(project, m_target);
            auto decal = decalAt(part, m_targetDecal);
            const auto offset = NativePartRenderer::localPoint(m_instance, world)
                - NativePartRenderer::localPoint(m_instance, m_startWorld);
            setAt(decal, snapped(at(decal) + offset, modifiers));
            replaceDecal(part, m_targetDecal, decal);
            replacePart(project, m_target, part);
        } else {
            moveSelection(project, world - m_startWorld, modifiers);
        }
        m_preview = project;
    }

    void moveSelection(QJsonObject &project, QPointF delta, Qt::KeyboardModifiers modifiers) const
    {
        auto parts = project.value(partsKey).toArray();
        const auto indexes = m_editor->m_selection.parts;
        QSet<QString> ids;
        double minX = -2 * positionLimit, maxX = 2 * positionLimit;
        double minY = -2 * positionLimit, maxY = 2 * positionLimit;
        const auto constrain = [&](const QJsonObject &object) {
            const auto original = at(object);
            minX = qMax(minX, -positionLimit - original.x());
            maxX = qMin(maxX, positionLimit - original.x());
            minY = qMax(minY, -positionLimit - original.y());
            maxY = qMin(maxY, positionLimit - original.y());
        };
        for (const int index : indexes) {
            const auto part = parts.at(index).toObject();
            ids.insert(part.value(idKey).toString());
            constrain(part);
        }
        const auto groupKey = QStringLiteral("groups");
        const auto componentKey = QStringLiteral("components");
        const auto animationKey = QStringLiteral("animation");
        const auto tracksKey = QStringLiteral("tracks");
        const auto memberKey = QStringLiteral("memberIds");
        const auto trackComponentKey = QStringLiteral("componentId");
        QSet<QString> componentIds;
        const auto fullySelected = [this, &ids, &memberKey](const QJsonObject &object) {
            const auto members = object.value(memberKey).toArray();
            return (ids.size() > 1 || object.value("id") == m_editor->m_selection.node) && !members.isEmpty()
                && std::all_of(members.begin(), members.end(),
                               [&ids](const QJsonValue &member) { return ids.contains(member.toString()); });
        };
        const auto anchorIndexes = [&](const QJsonArray &items, const auto &matches) {
            QList<int> anchors;
            for (int index = 0; index < items.size(); ++index) {
                const auto item = items.at(index).toObject();
                if (matches(item)) {
                    anchors.append(index);
                    constrain(item);
                }
            }
            return anchors;
        };
        auto components = project.value(componentKey).toArray();
        auto groups = project.value(groupKey).toArray();
        auto animation = project.value(animationKey).toObject();
        auto tracks = animation.value(tracksKey).toArray();
        const auto groupAnchors = anchorIndexes(groups, fullySelected);
        const auto componentAnchors = anchorIndexes(components, fullySelected);
        const auto source = parts.at(m_target).toObject();
        const auto sourceId = source.value(idKey);
        bool mirrorAxisMoves = false;
        for (const int index : componentAnchors) {
            const auto component = components.at(index).toObject();
            componentIds.insert(component.value(idKey).toString());
            mirrorAxisMoves |= component.value(memberKey).toArray().contains(sourceId);
        }
        const auto trackAnchors = anchorIndexes(tracks, [&](const auto &track) {
            return componentIds.contains(track.value(trackComponentKey).toString());
        });

        // The reflected copy moves with the pointer when its assembly carries the mirror axis.
        if (!mirrorAxisMoves && m_instance.value(QStringLiteral("reflected")).toBool()) {
            const auto angle = qDegreesToRadians(m_instance.value(QStringLiteral("mirrorAngle")).toDouble());
            const QPointF normal(std::cos(angle), std::sin(angle));
            delta -= 2 * QPointF::dotProduct(delta, normal) * normal;
        }
        const QPointF anchor = at(mirrorAxisMoves ? m_instance : source);
        const QPointF target = anchor + delta;
        const double dx = tidy(gridCoordinate(target.x(), modifiers) - anchor.x());
        const double dy = tidy(gridCoordinate(target.y(), modifiers) - anchor.y());
        const QPointF translation(std::clamp(dx, minX, maxX), std::clamp(dy, minY, maxY));
        const auto apply = [&translation](QJsonArray &items, const auto &selected) {
            for (const int index : selected) {
                auto item = items.at(index).toObject();
                setAt(item, at(item) + translation);
                items.replace(index, item);
            }
        };
        apply(parts, indexes);
        project.insert(partsKey, parts);
        if (!groupAnchors.isEmpty()) {
            apply(groups, groupAnchors);
            project.insert(groupKey, groups);
        }
        if (!componentAnchors.isEmpty()) {
            apply(components, componentAnchors);
            project.insert(componentKey, components);
        }
        if (!trackAnchors.isEmpty()) {
            apply(tracks, trackAnchors);
            animation.insert(tracksKey, tracks);
            project.insert(animationKey, animation);
        }
    }

    NativePartEditor *m_editor;
    Tool m_tool = Tool::Select;
    Operation m_operation = Operation::None;
    Qt::MouseButton m_button = Qt::NoButton;
    Qt::KeyboardModifiers m_boxModifiers;
    QPointF m_center{ 0, 2 };
    QLineF m_ruler;
    QPointF m_press, m_last, m_startCenter, m_startWorld, m_originLocal;
    QJsonObject m_preview, m_newDecal, m_instance;
    QPolygonF m_brushPoints;
    QColor m_ink{ "#c7d4dc" };
    QColor m_brushInk{ "#47647c" };
    double m_brushWidth = .035;
    double m_partsOpacity = 1;
    bool m_interior = false, m_collisions = false, m_rotatingReference = false;
    bool m_symmetryGuide = false;
    QPointF m_corner;
    QPointF m_pivot;
    double m_initialAngle = 0;
    QString m_referenceSource;
    QImage m_referenceImage;
    QJsonObject m_overlay;
    QString m_activeHandle;
    bool m_edgeSelected = false;
    QRectF m_mask;
    int m_selectedMask = -1;
    QLabel *m_level = nullptr;
    QDoubleSpinBox *m_widthField = nullptr;
    double m_scale = 96;
    double m_step = .25;
    int m_target = -1;
    int m_targetDecal = -1;
    bool m_fitOnResize = true;
    bool m_grid = true;
    bool m_snap = true;
    bool m_space = false;
};

struct NativePartEditor::Controls
{
    QListWidget *parts = nullptr;
    QListWidget *decals = nullptr;
    QLineEdit *name = nullptr;
    QLabel *status = nullptr;
    QLabel *propertyHeading = nullptr;
    QLineEdit *partName = nullptr;
    QGroupBox *properties = nullptr;
    QComboBox *density = nullptr;
    QToolButton *select = nullptr;
    QToolButton *moveUp = nullptr;
    QToolButton *moveDown = nullptr;
    QToolButton *remove = nullptr;
    QToolButton *decalsOnTop = nullptr;
    QPushButton *image = nullptr;
    QPushButton *color = nullptr;
    QList<QDoubleSpinBox *> fields;
    QList<QDoubleSpinBox *> referenceFields;
    QToolButton *moveReference = nullptr;
    QToolButton *placeMask = nullptr;
    QComboBox *maskList = nullptr;
    QToolButton *removeMask = nullptr;
    QString maskPart;
    QCheckBox *showReference = nullptr;
    QLabel *referenceName = nullptr;
    QWidget *referenceForm = nullptr;
    QString draftPath;
    QTimer *draftTimer = nullptr;
    // Disconnect editingFinished before QWidget closes a focused spin box.
    QObject fieldConnections;
};

NativePartEditor::NativePartEditor(QWidget *parent)
    : QWidget(parent),
      m_project(NativePartProject::makeDefault()),
      m_controls(std::make_unique<Controls>()),
      m_history(new QUndoStack(this))
{
    setObjectName(QStringLiteral("nativePartEditor"));
    m_history->setUndoLimit(80);
    buildControls();
    connect(this, &NativePartEditor::projectChanged, this, &NativePartEditor::refreshLists);
    connect(this, &NativePartEditor::selectionChanged, this, &NativePartEditor::refreshLists);
    connect(this, &NativePartEditor::projectChanged, m_canvas, qOverload<>(&QWidget::update));
    connect(this, &NativePartEditor::selectionChanged, m_canvas, qOverload<>(&QWidget::update));
    connect(this, &NativePartEditor::selectionChanged, m_canvas, &NativePartCanvas::clearHandle);
    applyProject(m_project, m_project.value(partsKey).toArray().isEmpty() ? Selection{} : Selection{ 0, -1, { 0 } });
}

NativePartEditor::~NativePartEditor()
{
    if (m_controls->draftTimer && m_controls->draftTimer->isActive())
        saveDraft();
}

void NativePartEditor::resizeEvent(QResizeEvent *event)
{
    QWidget::resizeEvent(event);
    const bool compact = width() < 1260;
    const auto style = compact ? Qt::ToolButtonIconOnly : Qt::ToolButtonTextBesideIcon;
    auto *guides = findChild<QFrame *>("guideTools");
    for (auto *button : guides->findChildren<QToolButton *>())
        button->setToolButtonStyle(style);
    findChild<QLabel *>("widthLabel")->setVisible(!compact);
    if (auto *names = findChild<QWidget *>("brandNames"))
        names->setVisible(width() >= 1120);
    for (auto *button : findChild<QFrame *>("projectBar")->findChildren<QPushButton *>()) {
        if (button->objectName() == "newProject" || button->objectName() == "exportPng")
            continue;
        if (button->accessibleName().isEmpty()) {
            button->setAccessibleName(button->text());
            button->setToolTip(button->text());
        }
        button->setText(width() < 1040 ? QString() : button->accessibleName());
    }
}

void NativePartEditor::buildControls()
{
    setStyleSheet(NativeUi::editorStyle());

    auto *layout = new QVBoxLayout(this);
    layout->setSpacing(0);
    layout->setContentsMargins(0, 0, 0, 0);
    const auto toolbar = [this, layout](const QString &name) {
        auto *frame = new QFrame(this);
        frame->setObjectName(name);
        frame->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
        frame->setMinimumWidth(920);
        auto *row = new QHBoxLayout(frame);
        row->setContentsMargins(13, 5, 13, 5);
        row->setSpacing(5);
        layout->addWidget(frame);
        return row;
    };
    const auto button = [this](QLayout *container, const QString &label, const QString &name = {}) {
        auto *control = new QPushButton(label, this);
        control->setObjectName(name);
        container->addWidget(control);
        return control;
    };
    const auto toolButton = [this](QLayout *container, const QString &label, const QString &name) {
        auto *control = new QToolButton(this);
        control->setText(label);
        control->setObjectName(name);
        container->addWidget(control);
        return control;
    };
    const auto shortcut = [this](const QKeySequence &key, const std::function<void()> &callback) {
        auto *binding = new QShortcut(key, this);
        binding->setContext(Qt::WidgetWithChildrenShortcut);
        connect(binding, &QShortcut::activated, this, callback);
    };

    auto *projectBar = toolbar(QStringLiteral("projectBar"));
    projectBar->setContentsMargins(18, 10, 18, 10);
    projectBar->parentWidget()->setMinimumHeight(63);
    projectBar->addWidget(new QLabel(tr("项目")));
    m_controls->name = new QLineEdit;
    m_controls->name->setObjectName("projectName");
    m_controls->name->setAccessibleName(tr("项目名称"));
    m_controls->name->setMaxLength(80);
    m_controls->name->setMinimumWidth(50);
    m_controls->name->setMaximumWidth(200);
    projectBar->addWidget(m_controls->name, 1);
    projectBar->addStretch(1);
    connect(m_controls->name, &QLineEdit::editingFinished, &m_controls->fieldConnections, [this] {
        auto next = m_project;
        const auto name = m_controls->name->text().trimmed();
        next[nameKey] = name.isEmpty() ? tr("未命名零件") : name;
        m_controls->name->setText(next.value(nameKey).toString());
        commitProject(next, m_selection, tr("修改工程名称"));
    });
    auto *reset = button(projectBar, tr("新建"), QStringLiteral("newProject"));
    reset->setToolTip(tr("新建项目，打开油箱模板"));
    reset->setAccessibleName(tr("新建项目"));
    reset->setIcon(NativeUi::icon("reset"));
    reset->setText({});
    reset->setFixedWidth(32);
    auto *open = button(projectBar, tr("打开"), QStringLiteral("openProject"));
    auto *save = button(projectBar, tr("保存装配图"), QStringLiteral("saveProject"));
    open->setIcon(NativeUi::icon("open"));
    save->setIcon(NativeUi::icon("component"));
    projectBar->addWidget(reset);
    m_controls->density = new QComboBox(this);
    m_controls->density->setObjectName(QStringLiteral("exportDensity"));
    m_controls->density->setAccessibleName(tr("导出分辨率"));
    for (const int density : { 64, 112, 128, 256 })
        m_controls->density->addItem(tr("%1 px/m").arg(density), density);
    m_controls->density->setCurrentIndex(1);
    projectBar->addWidget(m_controls->density);
    auto *exportButton = button(projectBar, tr("导出 PNG"), QStringLiteral("exportPng"));
    exportButton->setIcon(NativeUi::icon("export", QColor("#102332")));
    connect(reset, &QPushButton::clicked, this, [this] {
        resetProject(NativePartProject::makeDefault());
        setStatus(tr("已打开官方油箱模板"));
    });
    connect(open, &QPushButton::clicked, this, &NativePartEditor::chooseProject);
    connect(save, &QPushButton::clicked, this, &NativePartEditor::saveProject);
    connect(exportButton, &QPushButton::clicked, this, &NativePartEditor::chooseExport);
    shortcut(QKeySequence::Open, [open] { open->click(); });
    shortcut(QKeySequence::Save, [save] { save->click(); });

    auto *viewBar = toolbar(QStringLiteral("viewBar"));
    auto *undo = toolButton(viewBar, tr("撤销"), QStringLiteral("undo"));
    auto *redo = toolButton(viewBar, tr("重做"), QStringLiteral("redo"));
    viewBar->parentWidget()->setMinimumHeight(43);
    undo->setIcon(NativeUi::icon("undo"));
    redo->setIcon(NativeUi::icon("redo"));
    const auto separator = [](QBoxLayout *row) {
        auto *line = new QFrame;
        line->setProperty("separator", true);
        line->setFixedSize(1, 28);
        row->addWidget(line);
    };
    separator(viewBar);
    undo->setToolTip(tr("撤销（Ctrl+Z）"));
    redo->setToolTip(tr("重做（Ctrl+Shift+Z）"));
    undo->setEnabled(false);
    redo->setEnabled(false);
    connect(undo, &QToolButton::clicked, m_history, &QUndoStack::undo);
    connect(redo, &QToolButton::clicked, m_history, &QUndoStack::redo);
    connect(m_history, &QUndoStack::canUndoChanged, undo, &QToolButton::setEnabled);
    connect(m_history, &QUndoStack::canRedoChanged, redo, &QToolButton::setEnabled);
    shortcut(QKeySequence::Undo, [undo] { undo->click(); });
    shortcut(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_Z), [redo] { redo->click(); });
    shortcut(QKeySequence(Qt::CTRL | Qt::Key_Y), [redo] { redo->click(); });

    m_canvas = new NativePartCanvas(this);
    auto *grid = toolButton(viewBar, tr("网格"), QStringLiteral("grid"));
    auto *snap = toolButton(viewBar, tr("吸附"), QStringLiteral("snap"));
    grid->setIcon(NativeUi::icon("grid"));
    grid->setToolTip(tr("显示或隐藏网格"));
    snap->setIcon(NativeUi::icon("snap"));
    for (auto *control : {grid, snap})
        control->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    grid->setCheckable(true);
    grid->setChecked(true);
    snap->setCheckable(true);
    snap->setChecked(true);
    snap->setToolTip(tr("拖动时按住 Alt 可临时关闭吸附。"));
    auto *step = new QComboBox(this);
    step->setObjectName(QStringLiteral("gridStep"));
    step->setAccessibleName(tr("网格间距"));
    for (const double spacing : { .125, .25, .5, 1., 2., 5. })
        step->addItem(tr("%1 m").arg(spacing), spacing);
    step->setCurrentIndex(1);
    viewBar->addWidget(step);
    connect(grid, &QToolButton::toggled, m_canvas, &NativePartCanvas::setGrid);
    connect(snap, &QToolButton::toggled, m_canvas, &NativePartCanvas::setSnap);
    connect(step, &QComboBox::currentIndexChanged, m_canvas, [this, step] {
        m_canvas->setGridStep(step->currentData().toDouble());
    });
    auto *guideTools = new QFrame;
    guideTools->setObjectName("guideTools");
    auto *guideRow = new QHBoxLayout(guideTools);
    guideRow->setContentsMargins(0, 0, 0, 0);
    guideRow->setSpacing(4);
    viewBar->addWidget(guideTools);
    viewBar->addStretch(1);
    auto *widthLabel = new QLabel(tr("视图宽度"));
    widthLabel->setObjectName("widthLabel");
    viewBar->addWidget(widthLabel);
    auto *viewWidth = new QDoubleSpinBox;
    viewWidth->setObjectName("viewWidth");
    viewWidth->setAccessibleName(tr("视图宽度"));
    viewWidth->setDecimals(3);
    viewWidth->setSingleStep(.25);
    viewWidth->setSuffix(" m");
    viewWidth->setButtonSymbols(QAbstractSpinBox::NoButtons);
    viewWidth->setFixedWidth(81);
    viewBar->addWidget(viewWidth);
    auto *zoom = new QFrame;
    zoom->setObjectName("zoomControl");
    auto *zoomRow = new QHBoxLayout(zoom);
    zoomRow->setContentsMargins(1, 1, 1, 1);
    zoomRow->setSpacing(0);
    viewBar->addWidget(zoom);
    auto *zoomOut = toolButton(zoomRow, tr("−"), "zoomOut");
    zoomOut->setIcon(NativeUi::icon("minus"));
    zoomOut->setAccessibleName(tr("缩小"));
    auto *level = new QLabel;
    level->setObjectName("zoomLevel");
    level->setMinimumWidth(57);
    level->setAlignment(Qt::AlignCenter);
    zoomRow->addWidget(level);
    auto *zoomIn = toolButton(zoomRow, tr("+"), "zoomIn");
    zoomIn->setIcon(NativeUi::icon("plus"));
    zoomIn->setAccessibleName(tr("放大"));
    m_canvas->bindZoomReadout(level, viewWidth);
    auto *fit = toolButton(viewBar, tr("适应"), "zoomFit");
    fit->setIcon(NativeUi::icon("fit"));
    fit->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    connect(zoomOut, &QToolButton::clicked, m_canvas, [this] { m_canvas->zoom(1 / 1.2); });
    connect(zoomIn, &QToolButton::clicked, m_canvas, [this] { m_canvas->zoom(1.2); });
    connect(fit, &QToolButton::clicked, m_canvas, &NativePartCanvas::fit);
    shortcut(QKeySequence(Qt::Key_0), [fit] { fit->click(); });

    auto *middle = new QWidget(this);
    auto *workspace = new QHBoxLayout(middle);
    workspace->setContentsMargins(0, 0, 0, 0);
    workspace->setSpacing(0);
    layout->addWidget(middle, 1);
    auto *railFrame = new QFrame;
    railFrame->setObjectName("toolRail");
    railFrame->setFixedWidth(64);
    auto *rail = new QVBoxLayout(railFrame);
    rail->setContentsMargins(7, 9, 7, 9);
    rail->setSpacing(4);
    workspace->addWidget(railFrame);
    auto *tools = new QButtonGroup(this);
    const auto tool = [&](const QString &label, const QString &name, Qt::Key key, NativePartCanvas::Tool mode) {
        if (mode == NativePartCanvas::Tool::Rectangle || mode == NativePartCanvas::Tool::Measure) {
            auto *line = new QFrame;
            line->setProperty("separator", true);
            line->setFixedSize(40, 1);
            rail->addSpacing(3);
            rail->addWidget(line, 0, Qt::AlignCenter);
            rail->addSpacing(3);
        }
        const QHash<int, QString> icons = {{Qt::Key_V, "select"}, {Qt::Key_Q, "box-select"}, {Qt::Key_A, "station"},
            {Qt::Key_R, "rect"}, {Qt::Key_C, "circle"}, {Qt::Key_L, "line"}, {Qt::Key_B, "brush"},
            {Qt::Key_M, "measure"}, {Qt::Key_H, "pan"}};
        auto *target = toolButton(rail, label, name);
        target->setFixedSize(50, 46);
        target->setIcon(NativeUi::icon(icons.value(key)));
        target->setIconSize({19, 19});
        target->setToolButtonStyle(Qt::ToolButtonTextUnderIcon);
        auto *hint = new QLabel(QKeySequence(key).toString(), target);
        hint->setAttribute(Qt::WA_TransparentForMouseEvents);
        hint->move(40, 1);
        target->setCheckable(true);
        target->setToolTip(tr("%1（%2）").arg(label, QKeySequence(key).toString(QKeySequence::NativeText)));
        tools->addButton(target);
        connect(target, &QToolButton::clicked, this, [this, mode] {
            m_canvas->setTool(mode);
            m_canvas->setFocus(Qt::OtherFocusReason);
        });
        shortcut(QKeySequence(key), [target] { target->click(); });
        shortcut(QKeySequence(Qt::SHIFT | key), [target] { target->click(); });
        if (mode == NativePartCanvas::Tool::Select)
            target->setChecked(true);
        return target;
    };
    using Tool = NativePartCanvas::Tool;
    m_controls->select = tool(tr("选择"), QStringLiteral("selectPart"), Qt::Key_V, Tool::Select);
    auto *box = tool(tr("框选"), QStringLiteral("boxSelect"), Qt::Key_Q, Tool::Box);
    box->setToolTip(tr("框选（Q）· 向右选完全框住的零件，向左选相交的零件，Shift 追加。"));
    tool(tr("截面"), QStringLiteral("placeStation"), Qt::Key_A, Tool::Station);
    tool(tr("矩形"), QStringLiteral("placeRectangle"), Qt::Key_R, Tool::Rectangle);
    tool(tr("圆形"), QStringLiteral("placeCircle"), Qt::Key_C, Tool::Circle);
    tool(tr("线条"), QStringLiteral("placeLine"), Qt::Key_L, Tool::Line);
    tool(tr("画笔"), QStringLiteral("placeBrush"), Qt::Key_B, Tool::Brush);
    tool(tr("测量"), QStringLiteral("measure"), Qt::Key_M, Tool::Measure);
    tool(tr("平移"), QStringLiteral("pan"), Qt::Key_H, Tool::Pan);
    shortcut(QKeySequence(Qt::Key_Escape), [this] { m_controls->select->click(); });
    rail->addStretch(1);

    auto *splitter = new QSplitter(Qt::Horizontal, this);
    splitter->setChildrenCollapsible(false);
    workspace->addWidget(splitter, 1);
    splitter->setObjectName("partSplitter");
    splitter->setHandleWidth(6);
    auto *leftScroll = new QScrollArea;
    leftScroll->setFrameShape(QFrame::NoFrame);
    leftScroll->setWidgetResizable(true);
    leftScroll->setMinimumWidth(211);
    leftScroll->setObjectName("treeScroll");
    auto *sidebar = new QWidget;
    sidebar->setObjectName("partSidebar");
    leftScroll->setWidget(sidebar);
    auto *sidebarLayout = new QVBoxLayout(sidebar);
    sidebarLayout->setContentsMargins(7, 7, 7, 7);
    sidebarLayout->setSpacing(6);
    auto *panels = new QSplitter(Qt::Vertical);
    panels->setObjectName("layersSplitter");
    panels->setChildrenCollapsible(false);
    panels->setHandleWidth(10);
    sidebarLayout->addWidget(panels, 1);
    auto *assemblies = new QGroupBox(tr("装配零件"), sidebar);
    assemblies->setObjectName("assemblySection");
    new QVBoxLayout(assemblies);
    panels->addWidget(assemblies);
    auto *parts = new QGroupBox(tr("油箱层级"), sidebar);
    parts->setObjectName("layerSection");
    auto *partLayout = new QVBoxLayout(parts);
    m_controls->parts = new QListWidget(parts);
    m_controls->parts->setObjectName(QStringLiteral("partList"));
    m_controls->parts->setSelectionMode(QAbstractItemView::ExtendedSelection);
    m_controls->parts->setUniformItemSizes(true);
    m_controls->parts->setMinimumHeight(125);
    m_controls->parts->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    partLayout->addWidget(m_controls->parts);
    panels->addWidget(parts);
    panels->setSizes({470, 320});
    auto *grip = new QFrame(panels->handle(1));
    grip->setObjectName("panelGrip");
    grip->setFixedSize(24, 3);
    grip->setAttribute(Qt::WA_TransparentForMouseEvents);
    auto *gripLayout = new QHBoxLayout(panels->handle(1));
    gripLayout->setContentsMargins(0, 0, 0, 0);
    gripLayout->addWidget(grip, 0, Qt::AlignCenter);

    auto *decals = new QGroupBox(tr("贴花图层"), sidebar);
    decals->setObjectName("decalsSection");
    auto *decalLayout = new QVBoxLayout(decals);
    m_controls->image = button(decalLayout, tr("导入贴图"), QStringLiteral("importImageDecal"));
    m_controls->image->setToolTip(tr("将 PNG、JPEG 或 WebP 作为所选零件的贴花。"));
    m_controls->decalsOnTop = toolButton(decalLayout, tr("贴花置顶"), QStringLiteral("decalsOnTop"));
    m_controls->decalsOnTop->setCheckable(true);
    m_controls->decals = new QListWidget(decals);
    m_controls->decals->setObjectName(QStringLiteral("decalLayers"));
    decalLayout->addWidget(m_controls->decals);
    auto *layerActions = new QHBoxLayout;
    m_controls->moveUp = toolButton(layerActions, tr("上移"), QStringLiteral("moveDecalUp"));
    m_controls->moveDown = toolButton(layerActions, tr("下移"), QStringLiteral("moveDecalDown"));
    m_controls->remove = toolButton(layerActions, tr("删除"), QStringLiteral("deleteDecal"));
    decalLayout->addLayout(layerActions);
    m_controls->decals->setMinimumHeight(85);
    m_controls->decals->setMaximumHeight(190);
    sidebarLayout->addWidget(decals);
    sidebarLayout->addStretch(0);

    splitter->addWidget(leftScroll);
    splitter->addWidget(m_canvas);

    auto *scroll = new QScrollArea(splitter);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setMinimumWidth(222);
    scroll->setObjectName("inspectorScroll");
    auto *inspector = new QWidget;
    inspector->setObjectName("partInspector");
    scroll->setWidget(inspector);
    auto *inspectorLayout = new QVBoxLayout(inspector);
    inspectorLayout->setContentsMargins(7, 7, 7, 7);
    inspectorLayout->setSpacing(6);
    auto *properties = m_controls->properties = new QGroupBox(tr("属性"), inspector);
    properties->setObjectName("propertiesSection");
    auto *form = new QFormLayout(properties);
    m_controls->propertyHeading = new QLabel(properties);
    m_controls->propertyHeading->setWordWrap(true);
    form->addRow(m_controls->propertyHeading);
    auto *partName = m_controls->partName = new QLineEdit;
    partName->setObjectName("partName");
    partName->setMaxLength(80);
    partName->setAccessibleName(tr("图层名称"));
    form->addRow(partName);
    connect(partName, &QLineEdit::editingFinished, &m_controls->fieldConnections, [this, partName] {
        auto part = partAt(m_project, m_selection.part);
        if (part.isEmpty() || !partName->isVisible())
            return;
        const auto name = partName->text().trimmed();
        if (name.isEmpty() || name == part.value(nameKey).toString()) {
            partName->setText(part.value(nameKey).toString());
            return;
        }
        part[nameKey] = name;
        auto next = m_project;
        replacePart(next, m_selection.part, part);
        commitProject(next, m_selection, tr("修改图层名称"));
    });
    auto *positions = new QHBoxLayout;
    form->addRow(positions);
    const auto field = [&](const QString &label, const QString &key, double minimum, double maximum,
                           double stepSize, const QString &suffix) {
        auto *value = new QDoubleSpinBox(properties);
        value->setObjectName(QStringLiteral("edit") + key.left(1).toUpper() + key.mid(1));
        value->setProperty("projectField", key);
        value->setDecimals(4);
        value->setSingleStep(stepSize);
        value->setRange(minimum, maximum);
        value->setSuffix(suffix);
        value->setAccessibleName(label);
        value->setButtonSymbols(QAbstractSpinBox::NoButtons);
        if (key == xKey || key == yKey) {
            auto *column = new QVBoxLayout;
            column->addWidget(new QLabel(label));
            column->addWidget(value);
            positions->addLayout(column, 1);
        } else {
            form->addRow(label, value);
        }
        m_controls->fields.append(value);
        connect(value, &QDoubleSpinBox::editingFinished, &m_controls->fieldConnections, [this, key, value] {
            if (value->isEnabled() && value->isVisible())
                changeValue(key, value->value());
        });
    };
    field(tr("位置 X"), xKey, -200, 200, .01, tr(" m"));
    field(tr("位置 Y"), yKey, -200, 200, .01, tr(" m"));
    field(tr("旋转"), rotationKey, -360, 360, 1, tr("°"));
    field(tr("宽"), widthKey, -200, 400, .01, tr(" m"));
    field(tr("高"), heightKey, -200, 400, .01, tr(" m"));
    field(tr("不透明度"), opacityKey, 0, 1, .01, {});
    field(tr("线宽"), lineWidthKey, .005, 5, .01, tr(" m"));
    m_controls->color = new QPushButton(tr("选择颜色"), properties);
    m_controls->color->setObjectName(QStringLiteral("decalColor"));
    form->addRow(tr("贴花颜色"), m_controls->color);
    inspectorLayout->addWidget(properties);
    m_tools = std::make_unique<NativePartTools>(this, partLayout, inspectorLayout, viewBar);
    auto *mask = m_controls->placeMask = new QToolButton;
    mask->setText(tr("框选面片蒙版"));
    mask->setObjectName("placePanelMask");
    form->addRow(mask);
    mask->setToolTip(tr("在面片或镜像副本上拖出矩形，可连续添加。按 Esc 结束。"));
    mask->setCheckable(true);
    tools->addButton(mask);
    connect(mask,&QToolButton::toggled,this,[mask](bool on) {
        mask->setText(on ? tr("结束框选") : tr("框选面片蒙版"));
    });
    connect(mask,&QToolButton::clicked,this,[this] {
        if (m_canvas->placingMasks()) {
            useSelectionTool();
            return;
        }
        m_canvas->setTool(Tool::Mask);
        m_canvas->setFocus(Qt::OtherFocusReason);
    });
    auto *maskActions = new QHBoxLayout;
    form->addRow(maskActions);
    auto *maskList = m_controls->maskList = new QComboBox;
    maskList->setObjectName("panelMaskList");
    maskActions->addWidget(maskList,1);
    auto *removeMask = m_controls->removeMask = toolButton(maskActions,tr("删除矩形"),"removePanelMask");
    connect(maskList,&QComboBox::currentIndexChanged,this,[this,removeMask](int row) {
        m_canvas->chooseMask(row-1);
        removeMask->setEnabled(row>0);
    });
    connect(removeMask,&QToolButton::clicked,this,[this,maskList] {
        auto next=m_project;
        auto part=partAt(next,m_selection.part);
        auto masks=part.value("panelMasks").toArray();
        int index=maskList->currentIndex()-1;
        if (index < 0 || index >= masks.size())
            return;
        masks.removeAt(index);
        if (masks.isEmpty()) part.remove("panelMasks");
        else part["panelMasks"]=masks;
        replacePart(next,m_selection.part,part);
        commitProject(next,m_selection,tr("移除蒙版矩形"));
    });
    auto *viewSettings = new QGroupBox(tr("画布和画笔"));
    viewSettings->setObjectName("brushSection");
    auto *viewForm = new QFormLayout(viewSettings);
    const auto guideButton = [&](const QString &text, const QString &name, const QString &symbol) {
        auto *control = toolButton(guideRow, text, name);
        control->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
        control->setIcon(NativeUi::icon(symbol));
        control->setCheckable(true);
        control->setToolTip(text);
        return control;
    };
    auto *collisions = guideButton(tr("碰撞体"), "showCollisions", "collision");
    connect(collisions, &QToolButton::toggled, m_canvas, &NativePartCanvas::setCollisions);
    auto *interior = guideButton(tr("预览内部"), "interiorPreview", "eye");
    interior->setToolTip(tr("将整流罩置于其余零件后方，仅用于编辑视图。"));
    connect(interior, &QToolButton::toggled, m_canvas, &NativePartCanvas::setInterior);
    auto *symmetry = findChild<QGroupBox *>("symmetrySection");
    auto *guide = toolButton(symmetry->layout(), tr("显示对称轴线"), "symmetryGuide");
    guide->setCheckable(true);
    connect(guide, &QToolButton::toggled, m_canvas, &NativePartCanvas::setSymmetryGuide);
    auto *transparency = new QDoubleSpinBox;
    transparency->setObjectName("partsTransparency");
    transparency->setRange(0, 100);
    transparency->setDecimals(0);
    transparency->setSuffix("%");
    viewForm->addRow(tr("预览透明度"), transparency);
    connect(transparency, &QDoubleSpinBox::valueChanged, m_canvas, &NativePartCanvas::setPartsTransparency);
    auto *brushColor = new QPushButton("#47647c");
    brushColor->setObjectName("brushColor");
    viewForm->addRow(tr("画笔颜色"), brushColor);
    connect(brushColor, &QPushButton::clicked, this, [this, brushColor] {
        const QColor color = QColorDialog::getColor(QColor(brushColor->text()), this, tr("画笔颜色"));
        if (color.isValid()) {
            m_canvas->setBrushInk(color);
            brushColor->setText(color.name());
        }
    });
    auto *brushWidth = new QDoubleSpinBox;
    brushWidth->setObjectName("brushWidth");
    brushWidth->setDecimals(4);
    brushWidth->setRange(.005,5);
    brushWidth->setSingleStep(.005);
    brushWidth->setValue(.035);
    brushWidth->setSuffix(" m");
    viewForm->addRow(tr("画笔线宽"), brushWidth);
    connect(brushWidth, &QDoubleSpinBox::valueChanged, m_canvas, &NativePartCanvas::setBrushWidth);
    auto *reference = new QGroupBox(tr("实物参考底图"));
    reference->setObjectName("referenceSection");
    auto *refLayout = new QVBoxLayout(reference);
    auto *load = button(refLayout, tr("导入或更换底图"), "importReference");
    connect(load, &QPushButton::clicked, this, [this] {
        const auto path = QFileDialog::getOpenFileName(this, tr("导入底图"), {}, tr("图片 (*.png *.jpg *.jpeg *.webp)"));
        QString error;
        if (!path.isEmpty() && !importReference(path, &error))
            setStatus(tr("无法导入底图。%1").arg(error));
    });
    auto *refFields = m_controls->referenceForm = new QWidget;
    refLayout->addWidget(refFields);
    auto *refForm = new QFormLayout(refFields);
    refForm->setContentsMargins(0, 0, 0, 0);
    auto *refName = m_controls->referenceName = new QLabel;
    refName->setWordWrap(true);
    refName->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    refName->setTextFormat(Qt::PlainText);
    refName->setTextFormat(Qt::PlainText);
    refForm->addRow(refName);
    auto *show = m_controls->showReference = new QCheckBox(tr("显示底图"));
    show->setObjectName("referenceVisible");
    connect(show, &QCheckBox::clicked, this, [this](bool value) { changeReference("visible", value); });
    refForm->addRow(show);
    auto *buttons = new QHBoxLayout;
    auto *move = m_controls->moveReference = toolButton(buttons, tr("拖动"), "moveReference");
    move->setToolTip(tr("拖动底图移动，拖角点等比缩放，拖顶部手柄旋转。Shift 限制为 15°，Alt 暂停吸附。"));
    move->setCheckable(true);
    tools->addButton(move);
    connect(move, &QToolButton::clicked, this, [this] {
        m_canvas->setTool(Tool::Reference);
        m_canvas->setFocus(Qt::OtherFocusReason);
    });
    for (int degrees : {-90, 90}) {
        auto *turn = toolButton(buttons, degrees < 0 ? tr("−90°") : tr("+90°"),
                                degrees < 0 ? "referenceBack" : "referenceForward");
        connect(turn, &QToolButton::clicked, this, [this, degrees] {
            changeReference(rotationKey, m_project.value(referenceKey).toObject().value(rotationKey).toDouble() + degrees);
        });
    }
    refForm->addRow(buttons);
    const auto referenceField = [&](const QString &label, const QString &key, double lo, double hi) {
        auto *box = new QDoubleSpinBox;
        box->setObjectName("reference" + key.left(1).toUpper() + key.mid(1));
        box->setProperty("referenceKey", key);
        box->setDecimals(4);
        box->setRange(lo,hi);
        box->setSingleStep(key == rotationKey ? 1 : .01);
        box->setKeyboardTracking(false);
        refForm->addRow(label,box);
        m_controls->referenceFields.append(box);
        connect(box, &QDoubleSpinBox::editingFinished, &m_controls->fieldConnections, [this, box, key] {
            if (box->isVisible() && box->value() != m_project.value(referenceKey).toObject().value(key).toDouble())
                changeReference(key,box->value());
        });
    };
    referenceField(tr("位置 X"),xKey,-200,200);
    referenceField(tr("位置 Y"),yKey,-200,200);
    referenceField(tr("宽"),widthKey,.005,400);
    referenceField(tr("高"),heightKey,.005,400);
    referenceField(tr("旋转"),rotationKey,-360,360);
    referenceField(tr("不透明度"),opacityKey,0,1);
    auto *remove = new QPushButton(tr("移除底图"));
    remove->setObjectName("deleteReference");
    refForm->addRow(remove);
    connect(remove, &QPushButton::clicked, this, [this] {
        m_canvas->cancelGesture();
        auto project = m_project;
        project.remove(referenceKey);
        commitProject(project, m_selection, tr("已移除参考底图"));
    });
    inspectorLayout->addWidget(reference);
    inspectorLayout->addWidget(symmetry);
    inspectorLayout->addWidget(viewSettings);
    inspectorLayout->addStretch(1);

    const auto linkPanel = [scroll](QToolButton *control, QGroupBox *panel) {
        connect(panel, &QGroupBox::toggled, control, &QToolButton::setChecked);
        connect(control, &QToolButton::clicked, panel, [scroll, panel](bool open) {
            panel->setChecked(open);
            if (open)
                QTimer::singleShot(0, panel, [scroll, panel] {
                    scroll->ensureVisible(0, panel->y(), 0, 6);
                });
        });
    };
    connect(reference, &QGroupBox::toggled, this, [this, move](bool open) {
        if (!open && move->isChecked())
            useSelectionTool();
    });
    connect(properties, &QGroupBox::toggled, this, [this, mask](bool open) {
        if (!open && mask->isChecked())
            useSelectionTool();
    });
    linkPanel(guideButton(tr("底图"), "referencePanel", "reference"), reference);
    linkPanel(guideButton(tr("对称"), "symmetryPanel", "symmetry"), symmetry);
    separator(guideRow);

    splitter->addWidget(scroll);
    splitter->setSizes({ 224, 900, 247 });
    splitter->setStretchFactor(1, 1);

    auto *statusFrame = new QFrame;
    statusFrame->setObjectName("statusBar");
    auto *status = new QHBoxLayout(statusFrame);
    status->setContentsMargins(12, 5, 12, 5);
    auto *indicator = new QLabel(QStringLiteral("●"));
    indicator->setStyleSheet("color:#8bd3f6; font-size:9px;");
    status->addWidget(indicator);
    m_controls->status = new QLabel(tr("就绪"), this);
    m_controls->status->setObjectName(QStringLiteral("partStatus"));
    m_controls->status->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    auto *positionLabel = new QLabel(tr("X 0.00　Y 0.00 m"), this);
    positionLabel->setObjectName(QStringLiteral("partCoordinates"));
    status->addWidget(m_controls->status, 1);
    status->addWidget(positionLabel);
    status->addSpacing(10);
    auto *stepLabel = new QLabel;
    status->addWidget(stepLabel);
    const auto updateStepLabel = [stepLabel, step, grid] {
        stepLabel->setText(grid->isChecked() ? tr("网格  %1").arg(step->currentText()) : tr("网格关闭"));
    };
    connect(step, &QComboBox::currentIndexChanged, stepLabel, updateStepLabel);
    connect(grid, &QToolButton::toggled, stepLabel, updateStepLabel);
    updateStepLabel();
    layout->addWidget(statusFrame);

    connect(m_controls->parts, &QListWidget::itemSelectionChanged, this, [this] {
        Selection selection;
        for (auto *item : m_controls->parts->selectedItems())
            selection.parts.insert(m_controls->parts->row(item));
        selection.part = m_controls->parts->currentRow();
        if (!selection.parts.contains(selection.part))
            selection.part = selection.parts.isEmpty() ? -1 : *selection.parts.begin();
        select(selection);
    });
    connect(m_controls->decals, &QListWidget::currentRowChanged, this, [this](int row) {
        if (row < 0 || m_selection.part < 0)
            return;
        const auto count = partAt(m_project, m_selection.part).value(decalsKey).toArray().size();
        select({ m_selection.part, int(count) - row - 1, { m_selection.part } });
    });
    connect(m_controls->image, &QPushButton::clicked, this, &NativePartEditor::chooseImage);
    connect(m_controls->moveUp, &QToolButton::clicked, this, [this] { changeDecal(1); });
    connect(m_controls->moveDown, &QToolButton::clicked, this, [this] { changeDecal(-1); });
    connect(m_controls->remove, &QToolButton::clicked, this, [this] { changeDecal(0); });
    shortcut(QKeySequence::Delete, [this] { m_canvas->removeActive(); });
    connect(m_controls->color, &QPushButton::clicked, this, &NativePartEditor::changeColor);
    connect(m_controls->decalsOnTop, &QToolButton::toggled, this, [this](bool enabled) {
        auto next = m_project;
        if (enabled)
            next.remove(decalsOnTopKey);
        else
            next.insert(decalsOnTopKey, false);
        commitProject(next, m_selection, tr("更改贴花置顶"));
    });
}

void NativePartEditor::refreshLists()
{
    const QSignalBlocker blockParts(m_controls->parts);
    const QSignalBlocker blockDecals(m_controls->decals);
    const QSignalBlocker blockTop(m_controls->decalsOnTop);
    const auto syncCount = [](QListWidget *widget, qsizetype count) {
        while (widget->count() > count)
            delete widget->takeItem(widget->count() - 1);
        while (widget->count() < count)
            widget->addItem(new QListWidgetItem);
    };
    const auto parts = m_project.value(partsKey).toArray();
    auto *partList = m_controls->parts;
    const auto partName = [&](int index) {
        return parts.at(index).toObject().value(nameKey).toString(tr("未命名零件"));
    };
    const int previousCount = partList->count();
    // One model change avoids invalidating the accessibility cache for every row.
    if (previousCount > parts.size()) {
        partList->model()->removeRows(parts.size(), previousCount - parts.size());
    } else if (previousCount < parts.size()) {
        QStringList names;
        names.reserve(parts.size() - previousCount);
        for (int index = previousCount; index < parts.size(); ++index)
            names.append(partName(index));
        partList->addItems(names);
    }
    if (m_controls->name->text() != m_project.value(nameKey).toString())
        m_controls->name->setText(m_project.value(nameKey).toString());
    partList->setCurrentRow(m_selection.part, QItemSelectionModel::NoUpdate);
    for (int index = 0; index < parts.size(); ++index) {
        auto *item = partList->item(index);
        if (index < previousCount)
            item->setText(partName(index));
        item->setSelected(m_selection.parts.contains(index));
    }

    const auto decals = partAt(m_project, m_selection.part).value(decalsKey).toArray();
    syncCount(m_controls->decals, decals.size());
    for (int row = 0; row < decals.size(); ++row) {
        const int index = int(decals.size()) - row - 1;
        m_controls->decals->item(row)->setText(decalLabel(decals.at(index).toObject()));
    }
    m_controls->decals->setCurrentRow(m_selection.decal < 0 ? -1 : int(decals.size()) - m_selection.decal - 1);
    m_controls->image->setEnabled(m_selection.part >= 0);
    m_controls->moveUp->setEnabled(m_selection.decal >= 0 && m_selection.decal + 1 < decals.size());
    m_controls->moveDown->setEnabled(m_selection.decal > 0);
    m_controls->remove->setEnabled(m_selection.decal >= 0);
    m_controls->decalsOnTop->setChecked(m_project.value(decalsOnTopKey).toBool(true));
    refreshReference(m_project.value(referenceKey).toObject());
    refreshProperties();
    m_tools->refresh();
}

void NativePartEditor::refreshProperties()
{
    const auto part = partAt(m_project, m_selection.part);
    const auto decal = decalAt(part, m_selection.decal);
    const auto type = decal.value(typeKey).toString();
    const bool isDecal = !decal.isEmpty();
    const bool single = !part.isEmpty() && m_selection.parts.size() == 1;
    const bool canMask = single && !isDecal && part.value("kind") == "panel" && part.value("panelMasks").toArray().size() < 64;
    if (!canMask && m_controls->placeMask->isChecked())
        useSelectionTool();
    m_controls->placeMask->setVisible(canMask);
    auto *maskList=m_controls->maskList;
    const int count=single && !isDecal ? part.value("panelMasks").toArray().size() : 0;
    const int previous=m_controls->maskPart==part.value(idKey).toString() ? maskList->currentIndex() : 0;
    m_controls->maskPart=part.value(idKey).toString();
    const QSignalBlocker maskGuard(maskList);
    maskList->clear();
    maskList->addItem(tr("选择矩形"));
    for (int i=1;i<=count;++i) maskList->addItem(tr("矩形 %1").arg(i));
    maskList->setCurrentIndex(std::clamp(previous,0,count));
    maskList->setVisible(count>0);
    m_controls->removeMask->setVisible(count>0);
    m_controls->removeMask->setEnabled(maskList->currentIndex()>0);
    m_canvas->chooseMask(maskList->currentIndex()-1);
    const auto &object = isDecal ? decal : part;
    const auto caption = !single ? tr("已选择 %1 个零件").arg(m_selection.parts.size())
                                 : isDecal ? decalLabel(decal) : part.value(nameKey).toString();
    const bool namedLayer = single && !isDecal && m_selection.node.isEmpty();
    auto *heading = m_controls->propertyHeading;
    heading->setTextFormat(Qt::PlainText);
    heading->setText(namedLayer ? tr("图层名称") :
        m_selection.parts.isEmpty() ? tr("请选择画布上的零件或贴花。") : caption);
    auto *propertyForm = qobject_cast<QFormLayout *>(heading->parentWidget()->layout());
    propertyForm->setRowVisible(m_controls->partName, namedLayer);
    if (namedLayer)
        m_controls->partName->setText(caption);
    const auto bounds = single && !isDecal ? NativePartRenderer::worldContour(part).boundingRect() : QRectF();
    m_controls->properties->setProperty("summary", bounds.isEmpty() ? QString() :
        tr("%1 × %2 m").arg(bounds.width(), 0, 'g', 5).arg(bounds.height(), 0, 'g', 5));
    m_controls->properties->update();
    for (auto *field : std::as_const(m_controls->fields)) {
        const QSignalBlocker blocker(field);
        const auto key = field->property("projectField").toString();
        const bool isSize = key == widthKey || key == heightKey;
        const bool isStroke = type == lineType || type == strokeType;
        const bool visible = key == xKey || key == yKey || key == rotationKey
            || (isDecal && (isSize || key == opacityKey || (key == lineWidthKey && isStroke)));
        if (isSize)
            field->setRange(type == lineType ? -200 : .005, type == strokeType ? 400 : 200);
        field->setEnabled(single);
        field->setValue(object.value(key).toDouble(key == opacityKey ? 1 : key == lineWidthKey ? .035 : 0));
        field->setVisible(visible);
        if (key != xKey && key != yKey)
            propertyForm->setRowVisible(field, visible);
    }
    const QColor color(decal.value(colorKey).toString());
    m_controls->color->setText(color.isValid() ? color.name() : tr("选择颜色"));
    m_controls->color->setEnabled(type != imageType);
    propertyForm->setRowVisible(m_controls->color, isDecal && type != imageType);
    if (color.isValid())
        m_canvas->setInk(color);
}

void NativePartEditor::applyProject(const QJsonObject &project, const Selection &selection)
{
    m_project = project;
    m_selection = selection;
    emit projectChanged();
}

void NativePartEditor::setConnectionOverlay(const QJsonObject &overlay)
{
    m_canvas->setConnectionOverlay(overlay);
}

QStringList NativePartEditor::selectedComponentIds() const
{
    if (!m_selection.components.isEmpty())
        return m_selection.components;
    const auto components = m_project.value("components").toArray();
    QHash<QString, QString> owner;
    for (const auto &value : components) {
        const auto component = value.toObject();
        const auto key = component.value("id").toString();
        if (key == m_selection.node)
            return {key};
        for (const auto &member : component.value("memberIds").toArray())
            owner.insert(member.toString(), key);
    }
    QStringList result;
    auto append = [&](int row) {
        auto key = owner.value(partAt(m_project, row).value("id").toString());
        if (!key.isEmpty() && !result.contains(key))
            result.append(key);
    };
    append(m_selection.part);
    for (int i = 0, n = m_project.value("parts").toArray().size(); i < n; ++i)
        if (m_selection.parts.contains(i))
            append(i);
    return result;
}

void NativePartEditor::commitProject(const QJsonObject &project, const Selection &selection,
                                     const QString &description)
{
    if (project == m_project)
        return;
    const auto before = m_project;
    const auto beforeSelection = m_selection;
    const auto after = project;
    const auto afterSelection = selection;
    m_history->push(new EditProjectCommand(description,
        [this, before, beforeSelection, description] {
            applyProject(before, beforeSelection);
            setStatus(tr("已撤销 %1").arg(description));
        },
        [this, after, afterSelection, description] {
            applyProject(after, afterSelection);
            setStatus(description);
        }));
}

bool NativePartEditor::applyExternalProject(const QJsonObject &project, const QString &description, QString *error)
{
    if (error)
        error->clear();
    if (!project.value(partsKey).isArray())
        return fail(error, tr("工程缺少零件列表。"));
    const auto incoming = project.value(partsKey).toArray();
    QHash<QString, int> locations;
    for (int i = 0; i < incoming.size(); ++i) {
        const auto id = incoming[i].toObject().value(idKey).toString();
        if (id.isEmpty() || locations.contains(id))
            return fail(error, tr("零件标识为空或重复。"));
        locations.insert(id, i);
    }
    Selection next;
    next.node = m_selection.node;
    for (const auto &component : project.value("components").toArray()) {
        const auto key = component.toObject().value("id").toString();
        if (m_selection.components.contains(key))
            next.components.append(key);
    }
    const auto active = partAt(m_project, m_selection.part);
    next.part = locations.value(active.value(idKey).toString(), -1);
    for (int index : std::as_const(m_selection.parts)) {
        const auto found = locations.value(partAt(m_project, index).value(idKey).toString(), -1);
        if (found >= 0)
            next.parts.insert(found);
    }
    if (next.part < 0 && !next.parts.isEmpty())
        next.part = *std::min_element(next.parts.cbegin(), next.parts.cend());
    if (next.part >= 0 && m_selection.decal >= 0) {
        const auto decalId = decalAt(active, m_selection.decal).value(idKey).toString();
        const auto layers = partAt(project, next.part).value(decalsKey).toArray();
        for (int i = 0; !decalId.isEmpty() && i < layers.size(); ++i)
            if (layers[i].toObject().value(idKey) == decalId)
                next.decal = i;
    }
    m_canvas->cancelGesture();
    commitProject(project, next, description);
    return true;
}

void NativePartEditor::select(const Selection &selection)
{
    if (m_selection.part == selection.part && m_selection.decal == selection.decal
        && m_selection.parts == selection.parts && m_selection.node == selection.node
        && m_selection.components == selection.components)
        return;
    m_selection = selection;
    emit selectionChanged();
}

bool NativePartEditor::openProject(const QString &path, QString *error)
{
    QFile input(path);
    if (!input.open(QIODevice::ReadOnly))
        return fail(error, input.errorString());
    const auto project = NativePartProject::load(input.readAll(), error);
    if (project.isEmpty())
        return false;

    resetProject(project);
    setStatus(tr("已打开 %1").arg(QFileInfo(path).fileName()));
    return true;
}

void NativePartEditor::resetProject(const QJsonObject &project)
{
    m_tools->clearPaste();
    m_controls->select->click(); // Switching tools also cancels any live drag.
    m_history->clear();
    bool guide = project.contains("symmetry");
    for (const auto *field : {"parts","groups"})
        for (const auto &item : project.value(field).toArray())
            guide |= item.toObject().value("mirror").toBool();
    findChild<QToolButton *>("symmetryGuide")->setChecked(guide);
    applyProject(project, project.value(partsKey).toArray().isEmpty() ? Selection{} : Selection{ 0, -1, { 0 } });
    m_canvas->fit();
}

void NativePartEditor::chooseProject()
{
    const auto path = QFileDialog::getOpenFileName(this, tr("打开项目"), {},
        tr("SFS 工程文件 (*.sfsproj *.sfs-texture.json *.json);;所有文件 (*)"));
    if (path.isEmpty())
        return;
    QString error;
    if (!openProject(path, &error))
        setStatus(tr("无法打开项目：%1").arg(error));
}

void NativePartEditor::saveProject()
{
    QFileDialog dialog(this, tr("保存 SFS 工程"), {}, tr("SFS 工程文件 (*.sfsproj)"));
    dialog.setAcceptMode(QFileDialog::AcceptSave);
    dialog.setFileMode(QFileDialog::AnyFile);
    dialog.setDefaultSuffix(QStringLiteral("sfsproj"));
    dialog.selectFile(safeFilename(m_project.value(nameKey).toString()) + QStringLiteral("-装配图.sfsproj"));
    if (dialog.exec() != QDialog::Accepted)
        return;

    QSaveFile output(dialog.selectedFiles().first());
    const auto json = QJsonDocument(m_project).toJson(QJsonDocument::Indented);
    if (!output.open(QIODevice::WriteOnly) || output.write(json) != json.size() || !output.commit()) {
        setStatus(tr("无法保存项目：%1").arg(output.errorString()));
        return;
    }
    setStatus(tr("已保存装配图"));
}

void NativePartEditor::addDecal(int partIndex, const QJsonObject &decal)
{
    auto part = partAt(m_project, partIndex);
    if (part.isEmpty() || decal.isEmpty())
        return;
    auto decals = part.value(decalsKey).toArray();
    if (decals.size() >= maxDecals) {
        setStatus(tr("每个零件最多 250 个贴花。"));
        return;
    }
    const auto type = decal.value(typeKey).toString();
    if (type == lineType && !decal.value(widthKey).toDouble() && !decal.value(heightKey).toDouble())
        return;
    decals.append(decal);
    part.insert(decalsKey, decals);
    auto project = m_project;
    replacePart(project, partIndex, part);
    commitProject(project, { partIndex, int(decals.size()) - 1, { partIndex } }, tr("添加%1").arg(decalLabel(decal)));
    if (type != strokeType)
        m_controls->select->click();
}

static bool prepareProjectImage(const QString &path, bool reference, QString &src, QSize &original, QString *error)
{
    const auto tr = [](const char *text) { return NativePartEditor::tr(text); };
    const auto limit = reference ? 1024 * 1024 : imageByteLimit;
    QFile input(path);
    if (!input.open(QIODevice::ReadOnly))
        return fail(error, input.errorString());
    if (input.size() > 25 * 1024 * 1024)
        return fail(error, tr("图片文件超过 25 MiB。"));
    QByteArray bytes = input.readAll();
    QBuffer source(&bytes);
    source.open(QIODevice::ReadOnly);
    QImageReader reader(&source);
    reader.setDecideFormatFromContent(true);
    reader.setAutoTransform(true);
    auto format = reader.format();
    if (format == "jpg")
        format = "jpeg";
    if (format != "png" && format != "jpeg" && format != "webp")
        return fail(error, tr("请选择 PNG、JPEG 或 WebP 图片。"));
    auto image = reader.read();
    if (image.isNull())
        return fail(error, reader.errorString());
    original = image.size();
    if (bytes.size() > limit || qMax(original.width(), original.height()) > (reference ? 2560 : 2048)) {
        if (!reference)
            format = "png";
        for (int edge = reference ? 2560 : 1536; edge > 32; edge = int(edge * .7)) {
            auto scaled = qMax(image.width(), image.height()) > edge
                ? image.scaled(edge, edge, Qt::KeepAspectRatio, Qt::SmoothTransformation) : image;
            QByteArray encoded;
            QBuffer buffer(&encoded);
            if (!buffer.open(QIODevice::WriteOnly) || !scaled.save(&buffer, format.constData(), format == "png" ? -1 : 88))
                return fail(error, tr("无法处理这张图片。"));
            bytes = encoded;
            if (bytes.size() <= limit)
                break;
        }
        if (bytes.size() > limit)
            return fail(error, tr("无法处理这张图片。"));
    }
    src = QString::fromLatin1(QByteArray("data:image/") + format + QByteArray(";base64,") + bytes.toBase64());
    return true;
}

bool NativePartEditor::importReference(const QString &path, QString *error)
{
    QSize size;
    QString src;
    if (!prepareProjectImage(path, true, src, size, error))
        return false;
    auto ref = m_project.value(referenceKey).toObject();
    const double scale = ref.isEmpty() ? .8 * qMin(double(m_canvas->width()) / size.width(),
        double(m_canvas->height()) / size.height()) / m_canvas->viewScale() : ref.value(widthKey).toDouble() / size.width();
    if (ref.isEmpty()) {
        setAt(ref, canvasCenter());
        ref[rotationKey] = 0;
        ref[opacityKey] = .5;
    }
    scaleReference(ref, size.width(), size.height(), scale);
    ref[nameKey] = QFileInfo(path).fileName().left(80);
    ref[srcKey] = src;
    ref["visible"] = true;
    auto next = m_project;
    next[referenceKey] = ref;
    commitProject(next, m_selection, tr("已导入参考底图"));
    return true;
}

bool NativePartEditor::importImageDecal(const QString &path, QString *error)
{
    const int index = m_selection.part;
    const auto part = partAt(m_project, index);
    if (part.isEmpty())
        return fail(error, tr("请先选择零件。"));
    if (part.value(decalsKey).toArray().size() >= maxDecals)
        return fail(error, tr("每个零件最多 250 个贴花。"));
    QSize original;
    QString src;
    if (!prepareProjectImage(path, false, src, original, error))
        return false;

    const auto frame = decalFrame(part);
    if (frame.isEmpty())
        return fail(error, tr("这个零件没有可放置图片的轮廓。"));
    const double factor = qMin(frame.width() * .8 / original.width(), frame.height() * .65 / original.height());
    auto decal = makeDecal(imageType, frame.center(), qMax(.005, original.width() * factor),
                           qMax(.005, original.height() * factor));
    decal.insert(nameKey, QFileInfo(path).fileName().left(80));
    decal.insert(srcKey, src);
    addDecal(index, decal);
    return true;
}

void NativePartEditor::enableDraftRecovery(const QString &file)
{
    if (m_controls->draftTimer)
        return;
    m_controls->draftPath = file.isEmpty()
        ? QDir(QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation)).filePath("mod-draft.sfsproj")
        : file;
    const QFileInfo draft(m_controls->draftPath);
    if (draft.isFile()) {
        QString error;
        if (openProject(draft.absoluteFilePath(), &error))
            setStatus(tr("已恢复上次的 MOD 草稿"));
        else
            setStatus(tr("无法恢复草稿，已保留原文件。%1").arg(error));
    }
    auto *timer = m_controls->draftTimer = new QTimer(this);
    timer->setSingleShot(true);
    timer->setInterval(350);
    connect(this, &NativePartEditor::projectChanged, timer, [timer] { timer->start(); });
    connect(timer, &QTimer::timeout, this, &NativePartEditor::saveDraft);
}

void NativePartEditor::saveDraft()
{
    const auto path = m_controls->draftPath;
    const auto bytes = QJsonDocument(m_project).toJson(QJsonDocument::Compact);
    QSaveFile output(path);
    if (!QDir().mkpath(QFileInfo(path).absolutePath()) || !output.open(QIODevice::WriteOnly)
        || output.write(bytes) != bytes.size() || !output.commit())
        setStatus(tr("草稿自动保存失败，请手动保存工程。%1").arg(output.errorString()));
}

void NativePartEditor::refreshReference(const QJsonObject &ref)
{
    if (!m_controls->referenceForm)
        return;
    const bool visible = ref.value("visible").toBool();
    m_controls->referenceForm->setVisible(!ref.isEmpty());
    const QString name = ref.value(nameKey).toString();
    m_controls->referenceName->setText(m_controls->referenceName->fontMetrics().elidedText(name, Qt::ElideMiddle, 176));
    m_controls->referenceName->setToolTip(name);
    m_controls->showReference->setChecked(visible);
    for (auto *box : std::as_const(m_controls->referenceFields)) {
        const auto key = box->property("referenceKey").toString();
        const QSignalBlocker blocker(box);
        box->setValue(ref.value(key).toDouble());
    }
    auto *move = m_controls->moveReference;
    if (move->isChecked() && !visible)
        useSelectionTool();
    move->setEnabled(visible);
}

void NativePartEditor::changeReference(const QString &key, double value)
{
    auto ref = m_project.value(referenceKey).toObject();
    if (ref.isEmpty())
        return;
    if (key == "visible")
        ref[key] = value != 0;
    else if (key == widthKey || key == heightKey)
        scaleReference(ref, ref.value(widthKey).toDouble(), ref.value(heightKey).toDouble(), value / ref.value(key).toDouble());
    else
        ref[key] = key == rotationKey ? signedDegrees(value) : tidy(value);
    auto next = m_project;
    next[referenceKey] = ref;
    commitProject(next, m_selection, tr("修改参考底图"));
    refreshReference(ref);
}

void NativePartEditor::chooseImage()
{
    const auto path = QFileDialog::getOpenFileName(this, tr("导入贴图"), {}, tr("图片 (*.png *.jpg *.jpeg *.webp)"));
    if (path.isEmpty())
        return;
    QString error;
    if (!importImageDecal(path, &error))
        setStatus(tr("无法导入贴图：%1").arg(error));
}

void NativePartEditor::changeDecal(int direction)
{
    const int partIndex = m_selection.part;
    const int index = m_selection.decal;
    auto part = partAt(m_project, partIndex);
    auto decals = part.value(decalsKey).toArray();
    if (index < 0 || index >= decals.size() || index + direction < 0 || index + direction >= decals.size())
        return;
    const auto item = decals.takeAt(index);
    if (direction)
        decals.insert(index + direction, item);
    part.insert(decalsKey, decals);
    auto next = m_project;
    replacePart(next, partIndex, part);
    commitProject(next, { partIndex, direction ? index + direction : -1, { partIndex } },
                  direction ? tr("调整贴花图层") : tr("删除贴花"));
}

void NativePartEditor::changeValue(const QString &key, double value)
{
    if (m_selection.parts.size() != 1)
        return;
    const int index = m_selection.part;
    auto part = partAt(m_project, index);
    if (m_selection.decal >= 0) {
        auto decal = decalAt(part, m_selection.decal);
        decal.insert(key, tidy(value));
        replaceDecal(part, m_selection.decal, decal);
    } else {
        part.insert(key, tidy(value));
    }
    auto next = m_project;
    replacePart(next, index, part);
    commitProject(next, m_selection, tr("修改属性"));
}

void NativePartEditor::changeColor()
{
    const int index = m_selection.part;
    auto part = partAt(m_project, index);
    const int decalIndex = m_selection.decal;
    auto decal = decalAt(part, decalIndex);
    const QColor current(decal.value(colorKey).toString(QStringLiteral("#c7d4dc")));
    const auto color = QColorDialog::getColor(current, this, tr("选择贴花颜色"));
    if (!color.isValid())
        return;
    m_canvas->setInk(color);
    if (!decal.isEmpty() && decal.value(typeKey).toString() != imageType) {
        decal.insert(colorKey, color.name());
        replaceDecal(part, decalIndex, decal);
        auto next = m_project;
        replacePart(next, index, part);
        commitProject(next, m_selection, tr("修改贴花颜色"));
    }
}

bool NativePartEditor::exportPng(const QString &path, double pixelsPerMeter, QString *error) const
{
    const auto image = NativePartRenderer::exportPng(m_project, pixelsPerMeter, error);
    return !image.isNull() && writePng(path, image, error);
}

void NativePartEditor::chooseExport()
{
    const auto project = m_project;
    const int requested = m_controls->density->currentData().toInt();
    QString error;
    const double density = NativePartRenderer::pngExportDensity(project, requested, &error);
    if (density <= 0) {
        setStatus(tr("导出失败：%1").arg(error));
        return;
    }

    const auto suggested = safeFilename(project.value(nameKey).toString()) + tr("-%1pxm.png").arg(density);
    auto path = QFileDialog::getSaveFileName(this, tr("导出 PNG"), suggested, tr("PNG 图片 (*.png)"));
    if (path.isEmpty()) {
        setStatus(tr("已取消导出 PNG"));
        return;
    }
    if (!path.endsWith(QStringLiteral(".png"), Qt::CaseInsensitive))
        path += QStringLiteral(".png");

    const auto densityNote = density < requested ? tr(" · %1 → %2 px/m").arg(requested).arg(density)
                                                 : QString{};
    setStatus(tr("正在生成 PNG") + densityNote);
    const auto image = NativePartRenderer::exportPng(project, density, &error);
    if (image.isNull() || !writePng(path, image, &error)) {
        setStatus(tr("导出失败：%1").arg(error));
        return;
    }
    setStatus(tr("已导出 %1 · %2 × %3").arg(QFileInfo(path).fileName()).arg(image.width()).arg(image.height())
              + densityNote);
}

void NativePartEditor::useSelectionTool()
{
    m_controls->select->click();
}

QPointF NativePartEditor::canvasCenter() const { return m_canvas->sceneCenter(); }
QRectF NativePartEditor::decalBounds(const QJsonObject &part) { return decalFrame(part); }
double NativePartEditor::snapStep() const { return m_canvas->snapStep(); }

void NativePartEditor::fitIfNeeded(const QSet<int> &parts)
{
    for (const auto &bounds : NativePartRenderer::selectionBounds(m_project, parts)) {
        if (!m_canvas->rect().contains(viewportPoint(bounds.topLeft()))
            || !m_canvas->rect().contains(viewportPoint(bounds.bottomRight()))) {
            m_canvas->fit();
            return;
        }
    }
}

QJsonObject NativePartEditor::project() const
{
    return m_project;
}

QPoint NativePartEditor::viewportPoint(const QPointF &world) const
{
    return m_canvas->viewPoint(world).toPoint();
}

void NativePartEditor::setStatus(const QString &message)
{
    m_controls->status->setText(message);
}
