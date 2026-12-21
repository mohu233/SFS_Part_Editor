#include "nativeparttools.h"
#include "nativepartproject.h"
#include "nativepartrenderer.h"
#include "nativeui.h"
#include <QApplication>
#include <QBoxLayout>
#include <QClipboard>
#include <QCheckBox>
#include <QColorDialog>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QDropEvent>
#include <QFile>
#include <QFileDialog>
#include <QFormLayout>
#include <QGroupBox>
#include <QHeaderView>
#include <QInputDialog>
#include <QJsonDocument>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPainter>
#include <QPushButton>
#include <QShortcut>
#include <QSignalBlocker>
#include <QStyledItemDelegate>
#include <QTableWidget>
#include <QTimer>
#include <QToolButton>
#include <QTreeWidget>
#include <QUuid>
#include <algorithm>
#include <cmath>

namespace {
using Obj = QJsonObject;
using Arr = QJsonArray;
QString uid()
{
    return QUuid::createUuid().toString(QUuid::WithoutBraces);
}
QString id(const Obj &o)
{
    return o.value("id").toString();
}
double tidy(double d)
{
    return std::floor(d * 10000. + .5) / 10000.;
}
double pos(double d)
{
    return tidy(std::clamp(d, -200., 200.));
}
QPointF xy(const Obj &o)
{
    return {o.value("x").toDouble(), o.value("y").toDouble()};
}
void setXY(Obj &o, QPointF p)
{
    o["x"] = pos(p.x());
    o["y"] = pos(p.y());
}
void setFlag(Obj &o, const QString &key, bool enabled)
{
    if (enabled)
        o[key] = true;
    else
        o.remove(key);
}
void put(Obj &o, const QString &k, const Arr &a)
{
    if (a.isEmpty())
        o.remove(k);
    else
        o[k] = a;
}
int findId(const Arr &a, const QString &key)
{
    for (int i = 0; i < a.size(); ++i)
        if (id(a[i].toObject()) == key)
            return i;
    return -1;
}
Obj owner(const Obj &p, const QString &key, const QString &collection = "components")
{
    for (const auto &v : p.value(collection).toArray())
        if (v.toObject().value("memberIds").toArray().contains(key))
            return v.toObject();
    return {};
}
QSet<QString> members(const Obj &o)
{
    QSet<QString> ids;
    for (const auto &v : o.value("memberIds").toArray())
        ids.insert(v.toString());
    return ids;
}
QSet<QString> chosen(const Obj &p, const QSet<int> &rows)
{
    QSet<QString> ids;
    auto parts = p.value("parts").toArray();
    for (int i : rows)
        ids.insert(id(parts.at(i).toObject()));
    return ids;
}
NativePartTools::Selection pick(const Obj &p, const QSet<QString> &ids, const QString &node = {})
{
    NativePartTools::Selection s;
    s.node = node;
    const auto a = p.value("parts").toArray();
    for (int i = 0; i < a.size(); ++i) {
        if (!ids.contains(id(a[i].toObject())))
            continue;
        s.parts.insert(i);
        if (s.part < 0)
            s.part = i;
    }
    return s;
}
Obj container(const QString &name, const Arr &parts, const QPointF &center)
{
    Arr list;
    for (const auto &v : parts)
        list.append(v.toObject().value("id"));
    Obj c{{"name", name}, {"id", uid()}, {"memberIds", list}, {"rotation", 0}};
    setXY(c, center);
    return c;
}
void appendMembers(Obj &p, const QString &target, const Arr &newParts)
{
    auto cs = p.value("components").toArray();
    int index = findId(cs, target);
    if (index < 0)
        return;
    auto c = cs[index].toObject();
    auto list = c.value("memberIds").toArray();
    for (const auto &v : newParts)
        list.append(v.toObject().value("id"));
    c["memberIds"] = list;
    cs[index] = c;
    p["components"] = cs;
}
QDoubleSpinBox *number(QWidget *w, const QString &name, double low = -200, double high = 200)
{
    auto *s = new QDoubleSpinBox(w);
    s->setObjectName(name);
    s->setRange(low, high);
    s->setDecimals(4);
    s->setSingleStep(.01);
    s->setKeyboardTracking(false);
    return s;
}
// Draw row details on demand instead of creating widgets for thousands of layers.
class LayerRow final : public QStyledItemDelegate {
public:
    LayerRow(QListWidget *list, NativePartEditor *owner) : QStyledItemDelegate(list), editor(owner) {}
    void paint(QPainter *painter, const QStyleOptionViewItem &option, const QModelIndex &index) const override
    {
        const auto part = editor->project().value("parts").toArray().at(index.row()).toObject();
        QStringList hints;
        if (part.value("front").toBool())
            hints << tr("前景");
        if (part.value("mirror").toBool())
            hints << tr("镜像");
        const auto kind = part.value("kind");
        if (kind == "pipe")
            hints << tr("管路");
        else if (kind == "panel")
            hints << tr("面片");
        else if (kind == "fairing")
            hints << tr("整流罩");
        hints << QString::number(part.value("rotation").toDouble(), 'g', 4) + "°";
        auto small = option.font;
        small.setPixelSize(10);
        const QFontMetrics fm(small);
        const auto caption = fm.elidedText(hints.join(" · "), Qt::ElideLeft, qMax(0, option.rect.width() - 76));
        auto name = option;
        name.rect.adjust(0, 0, -fm.horizontalAdvance(caption) - 9, 0);
        QStyledItemDelegate::paint(painter, name, index);
        painter->save();
        painter->setFont(small);
        painter->setPen(QColor("#869eaf"));
        painter->drawText(option.rect.adjusted(0, 0, -4, 0), Qt::AlignVCenter | Qt::AlignRight, caption);
        painter->restore();
    }
private:
    NativePartEditor *editor;
};

class AssemblyRow final : public QStyledItemDelegate {
public:
    explicit AssemblyRow(QTreeWidget *tree) : QStyledItemDelegate(tree) {}

    void paint(QPainter *painter, const QStyleOptionViewItem &option, const QModelIndex &index) const override
    {
        if (!(index.flags() & Qt::ItemIsUserCheckable)) {
            QStyledItemDelegate::paint(painter, option, index);
            return;
        }
        const auto count = index.data(Qt::UserRole + 2).toString();
        const bool visible = index.data(Qt::CheckStateRole).toInt() == Qt::Checked;
        auto row = option;
        initStyleOption(&row, index);
        row.features &= ~QStyleOptionViewItem::HasCheckIndicator;
        auto small = row.font;
        small.setPixelSize(10);
        const int countWidth = QFontMetrics(small).horizontalAdvance(count);
        const auto eye = eyeRect(option.rect);
        row.rect.setRight(qMax(row.rect.left(), eye.left() - countWidth - 6));
        const auto *style = row.widget ? row.widget->style() : QApplication::style();
        style->drawControl(QStyle::CE_ItemViewItem, &row, painter, row.widget);
        painter->save();
        painter->setFont(small);
        painter->setPen(QColor("#869eaf"));
        painter->drawText(option.rect.adjusted(0, 0, -eye.width() - 3, 0),
                          Qt::AlignRight | Qt::AlignVCenter, count);
        (visible ? shown : hidden).paint(painter, eye.left() + 4, eye.center().y() - 7, 15, 15);
        painter->restore();
    }

    bool editorEvent(QEvent *event, QAbstractItemModel *model, const QStyleOptionViewItem &option,
                     const QModelIndex &index) override
    {
        if (event->type() == QEvent::MouseButtonPress || event->type() == QEvent::MouseButtonRelease ||
            event->type() == QEvent::MouseButtonDblClick) {
            const auto *mouse = static_cast<QMouseEvent *>(event);
            if (!(index.flags() & Qt::ItemIsUserCheckable) || mouse->button() != Qt::LeftButton ||
                !eyeRect(option.rect).contains(mouse->position().toPoint()))
                return false;
            if (event->type() == QEvent::MouseButtonRelease) {
                const bool visible = index.data(Qt::CheckStateRole).toInt() == Qt::Checked;
                model->setData(index, visible ? Qt::Unchecked : Qt::Checked, Qt::CheckStateRole);
            }
            return true;
        }
        return QStyledItemDelegate::editorEvent(event, model, option, index);
    }

private:
    static QRect eyeRect(const QRect &row) { return {row.right() - 22, row.top(), 23, row.height()}; }
    const QIcon shown = NativeUi::icon("eye", QColor("#869eaf"));
    const QIcon hidden = NativeUi::icon("eye-off", QColor("#869eaf"));
};

class AssemblyTree final : public QTreeWidget {
public:
    using QTreeWidget::QTreeWidget;
    std::function<void(QString, QString, QString, QString)> transfer;
    void dropEvent(QDropEvent *event) override
    {
        if (event->source() != this || !currentItem()) {
            event->ignore();
            return;
        }
        auto *t = itemAt(event->position().toPoint()), *s = currentItem();
        QString type = s->data(0, Qt::UserRole).toString(), source = s->data(0, Qt::UserRole + 1).toString();
        QString kind = t ? t->data(0, Qt::UserRole).toString() : QString();
        QString target = t ? t->data(0, Qt::UserRole + 1).toString() : QString();
        // The model owns the order. Never let QTreeWidget delete the original rows.
        event->ignore();
        QTimer::singleShot(0, this, [this, type, source, kind, target] { transfer(type, source, kind, target); });
    }
};
QString pointKey(const Obj &part)
{
    return part.value("kind") == "panel" ? "vertices" : "profile";
}
Obj checkedPart(Obj p, QString *error)
{
    const Obj fixture{{"version", 2}, {"name", "check"}, {"parts", Arr{p}}};
    const auto result = NativePartProject::load(QJsonDocument(fixture).toJson(QJsonDocument::Compact), error);
    if (result.isEmpty())
        return {};
    if (p.value("kind") == "pipe")
        p["bend"] = result.value("parts").toArray().at(0).toObject().value("bend");
    return p;
}
}

NativePartTools::NativePartTools(NativePartEditor *editor, QVBoxLayout *parts, QVBoxLayout *inspector,
                                 QHBoxLayout *viewBar)
    : e(editor)
{
    auto *editCommands = new QToolButton;
    editCommands->setObjectName("editCommands");
    editCommands->setText(tr("编辑"));
    editCommands->setToolTip(tr("复制、粘贴和编组"));
    editCommands->setPopupMode(QToolButton::InstantPopup);
    auto *editMenu = new QMenu(editCommands);
    editCommands->setMenu(editMenu);
    viewBar->addWidget(editCommands);
    auto action = [this, editMenu](QBoxLayout *layout, const QString &label, const QString &name, auto fn,
                         QKeySequence key = {}) {
        auto *b = new QToolButton(e);
        b->setText(label);
        b->setObjectName(name);
        b->setToolTip(label +
                      (key.isEmpty() ? QString() : QString(" (%1)").arg(key.toString(QKeySequence::NativeText))));
        if (layout) {
            layout->addWidget(b);
        } else {
            b->hide();
            auto *entry = editMenu->addAction(label, b, &QToolButton::click);
            if (!key.isEmpty())
                entry->setText(label + '\t' + key.toString(QKeySequence::NativeText));
        }
        connect(b, &QToolButton::clicked, this, fn);
        if (!key.isEmpty()) {
            auto *sc = new QShortcut(key, e);
            sc->setContext(Qt::WidgetWithChildrenShortcut);
            connect(sc, &QShortcut::activated, b, &QToolButton::click);
        }
        return b;
    };
    action(
        nullptr, tr("复制"), "copyPart",
        [this] {
            const auto data = copy();
            if (data.isEmpty())
                return;
            QApplication::clipboard()->setText(QString::fromUtf8(data));
            clearPaste();
            e->setStatus(tr("已复制所选内容"));
        },
        QKeySequence::Copy);
    action(
        nullptr, tr("粘贴"), "pastePart", [this] { paste(QApplication::clipboard()->text().toUtf8()); },
        QKeySequence::Paste);
    action(
        nullptr, tr("创建副本"), "duplicatePart",
        [this] {
            clearPaste();
            paste(copy());
        },
        QKeySequence(Qt::CTRL | Qt::Key_D));
    editMenu->addSeparator();
    action(nullptr, tr("编组"), "groupParts", [this] { group(false); }, QKeySequence(Qt::CTRL | Qt::Key_G));
    action(
        nullptr, tr("解组"), "ungroupParts", [this] { group(true); },
        QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_G));

    const auto headerActions = [](QVBoxLayout *section, const QString &name) {
        auto *header = new QWidget;
        header->setObjectName(name);
        auto *row = new QHBoxLayout(header);
        row->setContentsMargins(0, 0, 0, 0);
        row->setSpacing(0);
        section->addWidget(header);
        return row;
    };
    const auto iconAction = [](QToolButton *button, const QString &icon) {
        button->setAccessibleName(button->text());
        button->setIcon(NativeUi::icon(icon));
        button->setIconSize({14, 14});
        button->setFixedWidth(24);
        button->setToolButtonStyle(Qt::ToolButtonIconOnly);
    };
    const auto command = [](QToolButton *button, const QString &icon = {}) {
        button->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        if (!icon.isEmpty()) {
            button->setIcon(NativeUi::icon(icon));
            button->setIconSize({14, 14});
            button->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
        }
    };
    auto *create = new QHBoxLayout;
    auto *surfaces = new QHBoxLayout;
    create->setSpacing(3);
    surfaces->setSpacing(3);
    parts->insertLayout(0, create);
    parts->insertLayout(1, surfaces);
    command(action(create, tr("添加油箱"), "addTank", [this] { add("tank"); }), "plus");
    command(action(create, tr("添加管路"), "addPipe", [this] { add("pipe"); }), "plus");
    command(action(surfaces, tr("添加面片"), "addPanel", [this] { add("panel"); }), "plus");
    command(action(surfaces, tr("添加整流罩"), "addFairing", [this] { add("fairing"); }), "plus");
    layers = e->findChild<QListWidget *>("partList");
    layers->setItemDelegate(new LayerRow(layers, e));
    layers->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    auto *assembly = static_cast<QVBoxLayout *>(e->findChild<QGroupBox *>("assemblySection")->layout());
    auto *header = headerActions(assembly, "assemblyHeaderActions");
    auto *multi = new QToolButton;
    multi->setObjectName("multiComponents");
    multi->setText(tr("多选"));
    multi->setToolTip(tr("多选装配零件（也可按住 Ctrl 或 Shift 选择）"));
    multi->setCheckable(true);
    multi->setFixedWidth(36);
    header->addWidget(multi);
    renameComponent = action(header, tr("重命名装配或文件夹"), "renameComponent", [this] { rename(); });
    iconAction(renameComponent, "pencil");
    removeComponent = action(header, tr("删除装配或文件夹"), "deleteComponent", [this] {
        removeSelection();
    });
    iconAction(removeComponent, "delete");
    auto *top = new QHBoxLayout;
    top->setSpacing(3);
    assembly->addLayout(top);
    command(action(top, tr("新建零件"), "addComponent", [this] { add("component"); }));
    command(action(top, tr("导入零件"), "importComponents", [this] {
        auto files = QFileDialog::getOpenFileNames(
            e, tr("导入装配零件"), {}, tr("SFS 工程文件 (*.sfsproj *.sfs-texture.json *.json);;所有文件 (*)"));
        QString error;
        if (!files.isEmpty() && !e->importComponents(files, &error))
            e->setStatus(tr("无法导入零件。%1").arg(error));
    }));
    auto *features = new QHBoxLayout;
    features->setSpacing(3);
    assembly->addLayout(features);
    auto *modules = new QToolButton;
    modules->setObjectName("componentModules");
    modules->setText(tr("添加属性"));
    command(modules, "plus");
    features->addWidget(modules);
    auto *edges = new QToolButton;
    edges->setObjectName("componentEdges");
    edges->setText(tr("连接点与边"));
    command(edges, "line");
    features->addWidget(edges);
    command(action(assembly, tr("新建文件夹"), "addFolder", [this] { add("folder"); }), "folder");
    auto *t = new AssemblyTree;
    tree = t;
    t->setHeaderHidden(true);
    t->setIndentation(14);
    t->setIconSize({14, 14});
    t->setItemDelegate(new AssemblyRow(t));
    t->setUniformRowHeights(true);
    t->setMinimumHeight(152);
    t->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    t->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    t->setObjectName("assemblyTree");
    t->setDragDropMode(QAbstractItemView::InternalMove);
    t->setSelectionMode(QAbstractItemView::ExtendedSelection);
    t->setToolTip(tr("拖动零件到装配中，拖动装配到另一装配或文件夹中。拖到空白处可移回顶层。"));
    t->transfer = [this](const auto &a, const auto &b, const auto &c, const auto &d) { drop(a, b, c, d); };
    assembly->addWidget(t, 1);
    connect(multi, &QToolButton::toggled, t, [t](bool on) {
        t->setSelectionMode(on ? QAbstractItemView::MultiSelection : QAbstractItemView::ExtendedSelection);
    });
    connect(t, &QTreeWidget::itemSelectionChanged, this, [this] {
        auto *item = tree->currentItem();
        if (!item)
            return;
        const auto rows = tree->selectedItems();
        if (rows.size() > 1) {
            QSet<QString> ids;
            QStringList components;
            for (auto *row : rows) {
                const auto type = row->data(0, Qt::UserRole).toString();
                const auto key = row->data(0, Qt::UserRole + 1).toString();
                if (type == "parts")
                    ids.insert(key);
                else if (type == "components")
                    components.append(key);
                else if (type == "groups") {
                    const auto groups = e->m_project.value(type).toArray();
                    ids.unite(members(groups.at(findId(groups, key)).toObject()));
                }
            }
            if (!components.isEmpty() && rows.size() != components.size()) {
                e->setStatus(tr("请分别多选装配或图层。"));
                syncTree();
                return;
            }
            auto included = QSet<QString>(components.cbegin(), components.cend());
            for (int n = -1; n != included.size();) {
                n = included.size();
                for (const auto &v : e->m_project.value("components").toArray()) {
                    auto c = v.toObject();
                    if (included.contains(id(c)) || included.contains(c.value("parentId").toString())) {
                        included.insert(id(c));
                        ids.unite(members(c));
                    }
                }
            }
            auto s = pick(e->m_project, ids);
            if (rows.size() == components.size())
                s.components = components;
            e->select(s);
            return;
        }
        if (!rows.isEmpty())
            item = rows.front();
        if (!item->isSelected()) {
            e->select({});
            return;
        }
        auto key = item->data(0, Qt::UserRole + 1).toString();
        auto type = item->data(0, Qt::UserRole).toString();
        if (type == "parts") {
            e->select(pick(e->m_project, {key}));
            return;
        }
        const auto a = e->m_project.value(type).toArray();
        auto ids = members(a.at(findId(a, key)).toObject());
        if (type == "components") {
            QSet<QString> roots{key};
            for (int n = -1; n != roots.size();) {
                n = roots.size();
                for (const auto &v : a) {
                    auto o = v.toObject();
                    if (!roots.contains(o.value("parentId").toString()))
                        continue;
                    roots.insert(id(o));
                    ids.unite(members(o));
                }
            }
        }
        e->select(pick(e->m_project, ids, key));
    });
    connect(t, &QTreeWidget::itemChanged, this, [this](QTreeWidgetItem *item, int) {
        if (!(item->flags() & Qt::ItemIsUserCheckable))
            return;
        auto type = item->data(0, Qt::UserRole).toString();
        auto key = item->data(0, Qt::UserRole + 1).toString();
        bool hidden = item->checkState(0) == Qt::Unchecked;
        QTimer::singleShot(0, this, [this, type, key, hidden] { setHidden(type, key, hidden); });
    });
    auto collapse = [this](QTreeWidgetItem *item, bool value) {
        if (item->data(0, Qt::UserRole) != "assemblyFolders")
            return;
        const auto key = item->data(0, Qt::UserRole + 1).toString();
        QTimer::singleShot(0, this, [this, key, value] { setCollapsed(key, value); });
    };
    connect(t, &QTreeWidget::itemExpanded, this, [collapse](auto *item) { collapse(item, false); });
    connect(t, &QTreeWidget::itemCollapsed, this, [collapse](auto *item) { collapse(item, true); });
    auto *edit = headerActions(parts, "layerHeaderActions");
    scopeLayers = new QToolButton;
    scopeLayers->setObjectName("scopeLayers");
    scopeLayers->setText(tr("本组"));
    scopeLayers->setToolTip(tr("选中一个装配时，只显示它的直属图层"));
    scopeLayers->setCheckable(true);
    scopeLayers->setFixedWidth(36);
    edit->addWidget(scopeLayers);
    connect(scopeLayers, &QToolButton::toggled, this, [this] { syncLayerScope(); });
    iconAction(action(edit, tr("重命名"), "renamePart", [this] { rename(); }), "pencil");
    auto *renameAssembly = new QShortcut(QKeySequence(Qt::Key_F2), e);
    renameAssembly->setContext(Qt::WidgetWithChildrenShortcut);
    connect(renameAssembly, &QShortcut::activated, this, [this] { rename(true); });
    iconAction(action(edit, tr("删除所选对象"), "deletePart", [this] { removeSelection(); }), "delete");
    auto *layerActions = new QHBoxLayout;
    layerActions->setSpacing(2);
    parts->addLayout(layerActions);
    iconAction(action(layerActions, tr("上移"), "raisePart", [this] { layer(1); }), "up");
    iconAction(action(layerActions, tr("下移"), "lowerPart", [this] { layer(-1); }), "down");
    command(action(layerActions, tr("置顶"), "frontPart", [this] { layer(2); }));
    command(action(layerActions, tr("置底"), "backPart", [this] { layer(-2); }));
    editMenu->addSeparator();
    action(nullptr, tr("重命名工程"), "renameProject", [this] {
        auto p = e->m_project;
        bool ok = false;
        const auto name = QInputDialog::getText(e, tr("重命名工程"), tr("工程名称"), QLineEdit::Normal,
                                                p.value("name").toString(), &ok)
                              .trimmed()
                              .left(80);
        if (ok) {
            p["name"] = name.isEmpty() ? tr("未命名零件") : name;
            e->commitProject(p, e->m_selection, tr("修改工程名称"));
        }
    });
    auto *pose = new QHBoxLayout;
    pose->setSpacing(1);
    auto *properties = e->findChild<QGroupBox *>("propertiesSection");
    static_cast<QFormLayout *>(properties->layout())->addRow(pose);
    command(action(pose, tr("−90°"), "rotateBack", [this] { rotate(-90); }));
    command(action(pose, tr("+90°"), "rotateForward", [this] { rotate(90); }));
    mirror = action(pose, tr("镜像"), "mirrorPart", [this] { flag("mirror"); });
    front = action(pose, tr("前景"), "pinPart", [this] { flag("front"); });
    command(mirror);
    command(front);
    mirror->setCheckable(true);
    front->setCheckable(true);
    auto *material = new QGroupBox(tr("材质"));
    material->setObjectName("materialSection");
    inspector->addWidget(material);
    command(action(new QVBoxLayout(material), tr("编辑材质"), "editMaterial", [this] { editMaterial(); }), "material");
    auto *symmetry = new QGroupBox(tr("左右对称"));
    symmetry->setObjectName("symmetrySection");
    inspector->addWidget(symmetry);
    auto *symmetryLayout = new QVBoxLayout(symmetry);
    auto *symmetryActions = new QHBoxLayout;
    symmetryLayout->addLayout(symmetryActions);
    autoMirror = action(symmetryActions, tr("自动镜像"), "autoMirror", [this] { flag("autoMirror"); });
    command(autoMirror);
    autoMirror->setCheckable(true);
    command(action(symmetryActions, tr("镜像轴"), "symmetryAxis", [this] { flag("axisX"); }));

    shape = new QGroupBox(tr("轮廓"));
    shape->setObjectName("profileSection");
    auto *form = new QFormLayout(shape);
    point = new QComboBox;
    point->setObjectName("profileStation");
    form->addRow(point);
    vx = number(shape, "stationWidth");
    vy = number(shape, "stationY");
    feather = number(shape, "edgeFeather", 0);
    form->addRow(tr("宽度"), vx);
    form->addRow(tr("高度 Y"), vy);
    form->addRow(tr("边缘虚化"), feather);
    auto *points = new QHBoxLayout;
    action(points, tr("加点"), "addStation", [this] { addStation(); });
    action(points, tr("删点"), "removeStation", [this] { removeStation(); });
    action(points, tr("蒙版"), "panelMasks", [this] { editMasks(); });
    form->addRow(points);
    bend = number(shape, "pipeBend", -150, 150);
    bend->setSuffix("°");
    cap = new QComboBox;
    cap->setObjectName("pipeCap");
    cap->addItem(tr("直口"), "");
    cap->addItem(tr("圆头"), "round");
    cap->addItem(tr("锥头"), "nose");
    diameter = number(shape, "pipeDiameter", .02, 200);
    form->addRow(tr("弯曲"), bend);
    form->addRow(tr("端头"), cap);
    form->addRow(tr("端头直径"), diameter);
    inspector->addWidget(shape);
    connect(point, &QComboBox::currentIndexChanged, this, [this] { syncPoint(); });
    for (auto *field : {vx, vy, feather})
        connect(field, &QDoubleSpinBox::editingFinished, this, [this] {
            Obj p = e->m_project;
            if (reshape(p, station(), {vx->value(), vy->value()}, true))
                e->commitProject(p, e->m_selection, tr("调整轮廓"));
            else
                syncPoint();
        });
    connect(cap, &QComboBox::activated, this, [this] {
        auto o = current();
        if (cap->currentIndex())
            o["endCap"] = cap->currentData().toString();
        else {
            o.remove("endCap");
            o.remove("endDiameter");
        }
        commitPart(o, tr("修改管路端头"));
    });
    connect(bend, &QDoubleSpinBox::editingFinished, this, [this] {
        auto o = current();
        o["bend"] = bend->value();
        commitPart(o, tr("修改管路弯曲"));
    });
    connect(diameter, &QDoubleSpinBox::editingFinished, this, [this] {
        auto o = current();
        o["endDiameter"] = diameter->value();
        commitPart(o, tr("修改端头直径"));
    });
    connect(e, &NativePartEditor::projectChanged, this, [this] { rebuildTree(); });
    connect(layers, &QListWidget::itemDoubleClicked, this, [this] { rename(); });
}

Obj NativePartTools::current() const
{
    return e->m_project.value("parts").toArray().at(e->m_selection.part).toObject();
}

void NativePartTools::expandGroup(Selection &s) const
{
    const auto group =
        owner(e->m_project, id(e->m_project.value("parts").toArray().at(s.part).toObject()), "groups");
    if (group.isEmpty())
        return;
    const int row = s.part;
    s = pick(e->m_project, members(group), id(group));
    s.part = row;
}

void NativePartTools::rebuildTree()
{
    QSignalBlocker guard(tree);
    QHash<QString, bool> expanded;
    for (QTreeWidgetItemIterator it(tree); *it; ++it)
        if ((*it)->childCount())
            expanded.insert((*it)->data(0, Qt::UserRole + 1).toString(), (*it)->isExpanded());
    tree->clear();
    QHash<QString, QTreeWidgetItem *> nodes;
    QHash<QString, QString> parents, grouped, owned;
    for (const auto *type : {"assemblyFolders", "components", "groups", "parts"}) {
        for (const auto &v : e->m_project.value(type).toArray()) {
            const Obj item = v.toObject();
            auto *row = new QTreeWidgetItem;
            const auto key = id(item);
            QString kind = QString::fromLatin1(type);
            row->setText(0, item.value("name").toString());
            row->setData(0, Qt::UserRole, kind);
            row->setData(0, Qt::UserRole + 1, key);
            row->setFlags(Qt::ItemIsSelectable | Qt::ItemIsEnabled | Qt::ItemIsDragEnabled |
                          Qt::ItemIsDropEnabled);
            if (kind == "components" || kind == "assemblyFolders") {
                row->setFlags(row->flags() | Qt::ItemIsUserCheckable);
                row->setCheckState(0, item.value("hidden").toBool() ? Qt::Unchecked : Qt::Checked);
                row->setToolTip(0, item.value("name").toString());
                if (item.value("hidden").toBool())
                    row->setForeground(0, QColor("#8096a9"));
            }
            QString parent;
            if (kind == "assemblyFolders") {
                row->setIcon(0, NativeUi::icon("folder"));
                expanded[key] = !item.value("collapsed").toBool();
            } else if (kind == "components") {
                parent = item.value("parentId").toString(item.value("folderId").toString());
                if (!parent.isEmpty() && !expanded.contains(parent))
                    expanded.insert(parent, true);
                row->setData(0, Qt::UserRole + 2, tr("%1 个油箱").arg(item.value("memberIds").toArray().size()));
                for (const auto &m : item.value("memberIds").toArray())
                    owned[m.toString()] = key;
            } else if (kind == "groups") {
                for (const auto &m : item.value("memberIds").toArray()) {
                    parent = owned.value(m.toString());
                    grouped[m.toString()] = key;
                }
            } else
                parent = grouped.value(key, owned.value(key));
            parents[key] = parent;
            nodes[key] = row;
        }
    }
    // Attach the complete hierarchy in one model update, after assembling detached rows.
    QList<QTreeWidgetItem *> roots;
    for (const auto *type : {"assemblyFolders", "components", "groups", "parts"})
        for (const auto &v : e->m_project.value(type).toArray()) {
            const auto key = id(v.toObject());
            auto *row = nodes.value(key);
            if (auto *parent = nodes.value(parents.value(key)))
                parent->addChild(row);
            else
                roots.append(row);
        }
    for (const auto &v : e->m_project.value("assemblyFolders").toArray()) {
        auto *folder = nodes.value(id(v.toObject()));
        folder->setData(0, Qt::UserRole + 2, QString::number(folder->childCount()));
    }
    tree->addTopLevelItems(roots);
    // Show subassemblies by default. Individual tank layers already have their own pane.
    for (auto it = expanded.cbegin(); it != expanded.cend(); ++it)
        if (it.value() && nodes.contains(it.key()))
            nodes.value(it.key())->setExpanded(true);
    syncTree();
}

void NativePartTools::syncTree()
{
    QSignalBlocker guard(tree);
    tree->clearSelection();
    const auto &s = e->m_selection;
    const bool assembly = !s.node.isEmpty() &&
        (findId(e->m_project.value("components").toArray(), s.node) >= 0 ||
         findId(e->m_project.value("assemblyFolders").toArray(), s.node) >= 0);
    renameComponent->setEnabled(assembly);
    removeComponent->setEnabled(assembly);
    QString key = s.node.isEmpty() ? id(current()) : s.node;
    const auto selected = chosen(e->m_project, s.parts);
    for (QTreeWidgetItemIterator it(tree); *it; ++it) {
        const auto row = (*it)->data(0, Qt::UserRole + 1).toString();
        if (!s.components.isEmpty()) {
            if (s.components.contains(row))
                (*it)->setSelected(true);
        } else if (s.node.isEmpty() && s.parts.size() > 1) {
            if (selected.contains(row))
                (*it)->setSelected(true);
        } else if (row == key) {
            // Do not let setCurrentItem auto-expand a closed folder on a canvas selection.
            auto *parent = (*it)->parent();
            while (parent && parent->isExpanded())
                parent = parent->parent();
            if (parent)
                (*it)->setSelected(true);
            else
                tree->setCurrentItem(*it, 0, QItemSelectionModel::ClearAndSelect);
            break;
        }
    }
}

void NativePartTools::syncLayerScope()
{
    if (!scopeLayers->isChecked() && !filteredLayers)
        return;
    QSignalBlocker guard(layers);
    auto ids = scopeLayers->isChecked() ? e->selectedComponentIds() : QStringList();
    const auto components = e->m_project.value("components").toArray();
    const int row = ids.size() == 1 ? findId(components, ids.front()) : -1;
    const auto included = members(components.at(row).toObject());
    const auto parts = e->m_project.value("parts").toArray();
    // Preserve the model indices used for canvas selection, shortcuts, and drag/drop.
    for (int i = 0; i < layers->count(); ++i) {
        bool hidden = row >= 0 && !included.contains(id(parts.at(i).toObject()));
        if (layers->isRowHidden(i) != hidden)
            layers->setRowHidden(i, hidden);
    }
    filteredLayers = row >= 0;
    if (layers->currentItem() && !layers->currentItem()->isHidden())
        layers->scrollToItem(layers->currentItem());
}

void NativePartTools::refresh()
{
    syncTree();
    syncLayerScope();
    const auto part = current();
    const bool single = e->m_selection.parts.size() == 1 && e->m_selection.decal < 0;
    shape->setVisible(single);
    autoMirror->setChecked(e->m_project.value("symmetry").toObject().value("autoMirror").toBool());
    mirror->setChecked(part.value("mirror").toBool() ||
                       owner(e->m_project, id(part), "groups").value("mirror").toBool());
    front->setChecked(part.value("front").toBool());
    const bool panel = part.value("kind") == "panel", pipe = part.value("kind") == "pipe";
    const auto points = part.value(pointKey(part)).toArray();
    const int row = lastPart == id(part) ? point->currentIndex() : -1;
    lastPart = id(part);
    const QSignalBlocker guard(point);
    point->clear();
    for (int i = 0; i < points.size(); ++i)
        point->addItem((panel ? tr("顶点 %1") : tr("截面 %1")).arg(i + 1));
    if (!points.isEmpty())
        point->setCurrentIndex(row < 0 ? int(points.size()) - 1 : qMin(row, int(points.size()) - 1));
    shape->setTitle(panel ? tr("面片轮廓") : tr("截面轮廓"));
    auto *form = shape->findChild<QFormLayout *>();
    static_cast<QLabel *>(form->labelForField(vx))->setText(panel ? tr("位置 X") : tr("宽度"));
    vx->setMinimum(panel ? -200 : .02);
    form->setRowVisible(feather, panel);
    shape->findChild<QToolButton *>("panelMasks")->setVisible(panel);
    form->setRowVisible(cap, pipe);
    form->setRowVisible(bend, pipe);
    int capIndex = cap->findData(part.value("endCap").toString());
    cap->setCurrentIndex(qMax(0, capIndex));
    form->setRowVisible(diameter, pipe && capIndex > 0);
    if (pipe) {
        bend->setValue(part.value("bend").toDouble());
        double width = points.at(0).toObject().value("width").toDouble(.02);
        diameter->setMinimum(width);
        diameter->setValue(part.value("endDiameter").toDouble(width));
    }
    syncPoint();
}

void NativePartTools::syncPoint()
{
    const auto part = current();
    auto a = part.value(pointKey(part)).toArray();
    auto o = a.at(station()).toObject();
    vx->setValue(o.value(part.value("kind") == "panel" ? "x" : "width").toDouble());
    vy->setValue(o.value("y").toDouble());
    feather->setValue(o.value("feather").toDouble());
    shape->findChild<QToolButton *>("removeStation")
        ->setEnabled(a.size() > (part.value("kind") == "panel" ? 3 : 2));
}

int NativePartTools::station() const
{
    return point->currentIndex();
}
void NativePartTools::selectStation(int row)
{
    point->setCurrentIndex(row);
}

void NativePartTools::commitPart(const Obj &part, const QString &description)
{
    if (e->m_selection.part < 0 || part == current())
        return;
    QString error;
    auto checked = checkedPart(part, &error);
    if (checked.isEmpty()) {
        e->setStatus(error);
        refresh();
        return;
    }
    auto project = e->m_project;
    auto a = project.value("parts").toArray();
    a[e->m_selection.part] = checked;
    project["parts"] = a;
    e->commitProject(project, e->m_selection, description);
}

void NativePartTools::add(const QString &kind)
{
    const bool panel = kind == "panel", pipe = kind == "pipe", fairing = kind == "fairing",
               assembly = kind == "component";
    auto p = e->m_project;
    auto parts = p.value("parts").toArray(), cs = p.value("components").toArray();
    auto s = e->m_selection;
    if (kind == "folder") {
        auto folders = p.value("assemblyFolders").toArray();
        Obj f{{"id", uid()}, {"name", tr("新建文件夹 %1").arg(folders.size() + 1)}};
        folders.append(f);
        p["assemblyFolders"] = folders;
        e->commitProject(p, pick(p, {}, id(f)), tr("新建装配文件夹"));
        return;
    }
    if (parts.size() >= 2000)
        return e->setStatus(tr("一个工程最多 2000 个零件。"));
    const auto center = e->canvasCenter();
    const double step = e->snapStep();
    auto placed = [step](double v) { return pos(step ? std::floor(v / step + .5) * step : v); };
    auto active = current();
    auto component = cs.at(findId(cs, s.node)).toObject();
    if (component.isEmpty())
        component = owner(p, id(active));
    Obj part = NativePartProject::makeDefault().value("parts").toArray().at(0).toObject();
    auto profile = part.value("profile").toArray();
    const double w = panel ? 1.5 : pipe ? .32 : profile.at(0).toObject().value("width").toDouble();
    const double h = panel ? .75 : pipe ? 2. : fairing ? 1. : profile.at(1).toObject().value("y").toDouble();
    for (int i = 0; i < 2; ++i) {
        auto o = profile[i].toObject();
        o["y"] = i * h;
        o["width"] = w;
        profile[i] = o;
    }
    part["profile"] = profile;
    if (panel || pipe || fairing)
        part["kind"] = kind;
    if (panel || fairing)
        part["front"] = true;
    if (pipe)
        part["bend"] = 45;
    if (panel) {
        Arr vertices;
        for (auto v : {QPointF(-w / 2, 0), QPointF(-w / 2, h), QPointF(w / 2, h), QPointF(w / 2, 0)})
            vertices.append(Obj{{"id", uid()}, {"x", v.x()}, {"y", v.y()}, {"feather", 0}});
        part["vertices"] = vertices;
        auto m = part.value("material").toObject();
        m["shape"] = "Flat Smooth";
        part["material"] = m;
    }
    auto unique = [](const Arr &values, const QString &prefix) {
        QSet<QString> names;
        for (const auto &v : values)
            names.insert(v.toObject().value("name").toString());
        int n = int(values.size()) + 1;
        while (names.contains(prefix + QString::number(n)))
            ++n;
        return prefix + QString::number(n);
    };
    const auto label = panel ? tr("面片") : fairing ? tr("整流罩") : pipe ? tr("管路油箱") : tr("油箱");
    part["name"] = assembly ? tr("油箱 1") : unique(parts, label + " ");
    auto bounds = NativePartRenderer::sceneBounds(p);
    if (assembly) {
        Arr loose;
        for (const auto &v : parts)
            if (owner(p, id(v.toObject())).isEmpty())
                loose.append(v);
        if (!loose.isEmpty()) {
            auto scoped = p;
            scoped["parts"] = loose;
            auto c =
                container(p.value("name").toString(), loose, NativePartRenderer::sceneBounds(scoped).center());
            c["symmetry"] =
                Obj{{"axisX", tidy(p.value("symmetry").toObject().value("axisX").toDouble() - xy(c).x())},
                    {"rotation", 0}};
            cs.append(c);
        }
        const double gap = step ? step : .25;
        double y = bounds.isEmpty() ? center.y() : bounds.bottom() + gap;
        if (step && !bounds.isEmpty())
            y = std::ceil((y - 1e-8) / step) * step;
        if (y + h / 2 > 200)
            y = bounds.top() - gap - h;
        setXY(part, {component.value("x").toDouble(bounds.isEmpty() ? center.x() : bounds.center().x()), y});
        auto c = container(unique(cs, tr("零件 ")), Arr{part}, xy(part) + QPointF(0, h / 2));
        cs.append(c);
        p["components"] = cs;
        s.node = id(c);
    } else {
        const bool automatic = autoMirror->isChecked();
        if (automatic)
            part["mirror"] = true;
        if (!component.isEmpty()) {
            const auto rows = pick(p, members(component)).parts;
            bounds = {};
            for (const auto &r : NativePartRenderer::selectionBounds(p, rows))
                bounds |= r;
        }
        const double gap = w / 2 + .5;
        const double beside = bounds.right() + gap <= 200 ? bounds.right() + gap : bounds.left() - gap;
        QPointF where =
            active.isEmpty() ? QPointF(center.x(), center.y() - h / 2) : QPointF(beside, xy(active).y());
        if (pipe && !active.isEmpty() && active.value("kind") != "pipe" && !automatic) {
            auto under = NativePartRenderer::sceneBounds({{"parts", Arr{active}}});
            where = {under.center().x(), under.top() + .15 * under.height()};
        }
        where = {placed(where.x()), placed(where.y())};
        if (automatic) {
            auto sym = (component.isEmpty() ? p : component).value("symmetry").toObject();
            auto angle =
                qDegreesToRadians(component.value("rotation").toDouble() + sym.value("rotation").toDouble());
            QPointF normal(std::cos(angle), std::sin(angle));
            double distance = QPointF::dotProduct(where - xy(component), normal) - sym.value("axisX").toDouble();
            if (std::abs(distance) < gap) {
                auto target = where + (gap - distance) * normal;
                if (std::abs(target.x()) > 200 || std::abs(target.y()) > 200)
                    target = where - (gap + distance) * normal;
                where = {placed(target.x()), placed(target.y())};
            }
        }
        setXY(part, where);
        appendMembers(p, id(component), Arr{part});
        s.node.clear();
    }
    int i = parts.size();
    if (!pipe && !assembly && p.value("customLayerOrder").toBool())
        for (int j = 0; j < parts.size(); ++j)
            if (parts[j].toObject().value("kind") == "pipe" && !parts[j].toObject().value("front").toBool()) {
                i = j;
                break;
            }
    parts.insert(i, part);
    p["parts"] = parts;
    s.part = i;
    s.decal = -1;
    s.parts = {i};
    e->useSelectionTool();
    e->commitProject(p, s, assembly ? tr("添加装配零件") : tr("添加%1").arg(label));
    e->fitIfNeeded(s.parts);
}

namespace {

Arr mergedSteps(const Obj &animation)
{
    if (animation.contains("sequence"))
        return animation.value("sequence").toObject().value("steps").toArray();
    const auto tracks = animation.value("tracks").toArray();
    const int count = tracks.size();
    if (!count)
        return {};
    const int total = qMax(count * 1000, int(std::round(animation.value("duration").toDouble(2) * 10000)));
    Arr list;
    for (int i = 0; i < count; ++i) {
        const auto track = tracks.at(i).toObject();
        const auto key = track.value("componentId").toString();
        const auto frames = track.value("keys").toArray();
        auto angle = track.value("hingeType") == "fold" ? "foldAngle" : "rotation";
        list.append(Obj{{"id", "auto-track:" + key},
                        {"mode", "track"},
                        {"componentId", key},
                        {"duration", (total / count + (i < total % count)) / 10000.},
                        {"fromAngle", frames.first().toObject().value(angle).toDouble()},
                        {"toAngle", frames.last().toObject().value(angle).toDouble()}});
    }
    return list;
}

Arr baseOrder(const Arr &parts, bool custom)
{
    if (custom)
        return parts;
    Arr result;
    for (bool pipe : {false, true})
        for (const auto &v : parts)
            if ((v.toObject().value("kind") == "pipe") == pipe)
                result.append(v);
    return result;
}

void wrapLoose(Obj &project)
{
    Arr loose;
    QSet<QString> owned;
    auto cs = project.value("components").toArray();
    for (const auto &item : cs)
        owned.unite(members(item.toObject()));
    for (const auto &v : project.value("parts").toArray())
        if (!owned.contains(id(v.toObject())))
            loose.append(v);
    if (loose.isEmpty())
        return;
    auto scene = project;
    scene["parts"] = loose;
    const auto center = NativePartRenderer::artworkBounds(scene).center();
    auto component = container(project.value("name").toString(), loose, center);
    const double axis = project.value("symmetry").toObject().value("axisX").toDouble();
    component["symmetry"] = Obj{{"axisX", tidy(axis - xy(component).x())}, {"rotation", 0}};
    cs.append(component);
    project["components"] = cs;
}

// Remap only schema references. Arbitrary strings and plug-in data must survive a merge.
QJsonValue mappedReferences(QJsonValue value, const QHash<QString, QString> &map, const QString &key = {})
{
    static const QSet<QString> fields{
        "partId",      "memberIds",         "partIds",         "mirroredPartIds", "parentId",
        "componentId", "foregroundPartIds", "trackId",         "trackIds",        "from",
        "to",          "shipComponentId",   "cableComponentId"};
    if (value.isString() && fields.contains(key))
        return map.value(value.toString(), value.toString());
    if (value.isArray()) {
        auto a = value.toArray();
        for (int i = 0; i < a.size(); ++i)
            a[i] = mappedReferences(a.at(i), map, key);
        return a;
    }
    if (value.isObject()) {
        auto o = value.toObject();
        for (const auto &field : o.keys())
            o[field] = mappedReferences(o.value(field), map, field);
        return o;
    }
    return value;
}

Obj cloneAssembly(Obj incoming)
{
    // Loose instances inherit the source mirror frame before joining another project.
    wrapLoose(incoming);
    QHash<QString, QString> ids;
    for (const auto *list : {"parts", "components", "groups"}) {
        auto objects = incoming.value(list).toArray();
        for (int i = 0; i < objects.size(); ++i) {
            auto item = objects.at(i).toObject();
            QString key = uid();
            ids.insert(id(item), key);
            item["id"] = key;
            for (const auto *field : {"vertices", "profile", "decals"}) {
                if (!item.contains(field))
                    continue;
                auto rows = item.value(field).toArray();
                for (int row = 0; row < rows.size(); ++row) {
                    auto child = rows.at(row).toObject();
                    auto replacement = uid();
                    ids.insert(id(child), replacement);
                    child["id"] = replacement;
                    rows[row] = child;
                }
                item[field] = rows;
            }
            if (QString::fromLatin1(list) == "components")
                item.remove("folderId");
            objects[i] = item;
        }
        if (!objects.isEmpty())
            incoming[list] = objects;
    }
    for (const auto *list : {"components", "groups", "animation", "recoveryCable"})
        if (incoming.contains(list))
            incoming[list] = mappedReferences(incoming.value(list), ids);
    incoming.remove("assemblyFolders");
    return incoming;
}

void placeAssembly(Obj &copy, const QRectF &previous, double step)
{
    auto local = NativePartRenderer::artworkBounds(copy);
    if (previous.isEmpty() || local.isEmpty())
        return;
    const double gap = step > 0 ? step : .25;
    double above = previous.bottom() + gap - local.top();
    if (step > 0)
        above = std::ceil((above - 1e-8) / step) * step;
    const double below = previous.top() - gap - local.bottom();
    auto animation = copy.value("animation").toObject();
    auto tracks = animation.value("tracks").toArray();
    double low = -400., high = 400.;
    for (const auto &a : {copy.value("parts").toArray(), copy.value("components").toArray(),
                          copy.value("groups").toArray(), tracks}) {
        for (const auto &v : a) {
            const double y = xy(v.toObject()).y();
            low = qMax(low, -200 - y);
            high = qMin(high, 200 - y);
        }
    }
    const double dy = std::clamp(above <= high ? above : below, low, high);
    auto move = [dy](Arr a) {
        for (int i = 0; i < a.size(); ++i) {
            auto item = a.at(i).toObject();
            item["y"] = pos(xy(item).y() + dy);
            a[i] = item;
        }
        return a;
    };
    for (const auto *key : {"parts", "components", "groups"})
        if (copy.contains(key))
            copy[key] = move(copy.value(key).toArray());
    if (!tracks.isEmpty()) {
        animation["tracks"] = move(tracks);
        copy["animation"] = animation;
    }
}

} // namespace

bool NativePartEditor::importComponents(const QStringList &paths, QString *error)
{
    if (error)
        error->clear();
    if (paths.isEmpty())
        return false;
    auto p = m_project;
    wrapLoose(p);
    QSet<QString> added;
    for (const QString &file : paths) {
        QFile input(file);
        if (!input.open(QIODevice::ReadOnly)) {
            if (error)
                *error = input.errorString();
            return false;
        }
        auto fragment = NativePartProject::load(input.readAll(), error);
        if (fragment.isEmpty())
            return false;
        if (fragment.value("parts").toArray().isEmpty()) {
            if (error)
                *error = tr("%1 没有零件。").arg(file);
            return false;
        }
        if (fragment.value("parts").toArray().size() + p.value("parts").toArray().size() > 2000) {
            if (error)
                *error = tr("导入后会超过 2000 个零件。");
            return false;
        }
        auto copy = cloneAssembly(fragment);
        placeAssembly(copy, NativePartRenderer::artworkBounds(p), snapStep());
        if (fragment.value("customLayerOrder").toBool() && !p.value("customLayerOrder").toBool()) {
            p["parts"] = baseOrder(p.value("parts").toArray(), false);
            p["customLayerOrder"] = true;
        }
        if (p.value("customLayerOrder").toBool())
            copy["parts"] = baseOrder(copy.value("parts").toArray(), fragment.value("customLayerOrder").toBool());
        for (const auto &v : copy.value("parts").toArray())
            added.insert(id(v.toObject()));
        for (const auto *key : {"parts", "components", "groups"}) {
            auto list = p.value(key).toArray();
            for (const auto &v : copy.value(key).toArray())
                list.append(v);
            put(p, key, list);
        }
        if (copy.contains("recoveryCable") && !p.contains("recoveryCable"))
            p["recoveryCable"] = copy.value("recoveryCable");
        const auto incoming = copy.value("animation").toObject();
        if (incoming.value("tracks").toArray().isEmpty())
            continue;
        auto animation = p.value("animation").toObject();
        auto tracks = animation.value("tracks").toArray(), steps = mergedSteps(animation);
        for (const auto &v : incoming.value("tracks").toArray())
            tracks.append(v);
        for (const auto &v : mergedSteps(incoming)) {
            auto step = v.toObject();
            step["id"] = uid();
            steps.append(step);
        }
        if (steps.size() > 64) {
            if (error)
                *error = tr("合并后动作步骤超过 64 个。");
            return false;
        }
        if (!animation.contains("duration"))
            animation["duration"] = incoming.value("duration");
        animation["tracks"] = tracks;
        auto sequence = animation.value("sequence").toObject();
        sequence["steps"] = steps;
        animation["sequence"] = sequence;
        p["animation"] = animation;
    }
    if (NativePartProject::load(QJsonDocument(p).toJson(QJsonDocument::Compact), error).isEmpty())
        return false;
    auto last = p.value("components").toArray().last().toObject();
    useSelectionTool();
    commitProject(p, pick(p, members(last), id(last)), tr("已导入 %1 个装配工程").arg(paths.size()));
    fitIfNeeded(pick(p, added).parts);
    return true;
}

void NativePartTools::group(bool dissolve)
{
    auto p = e->m_project;
    auto s = e->m_selection;
    const auto ids = chosen(p, s.parts);
    if (ids.size() < 2)
        return e->setStatus(tr("请至少选择两个零件。"));
    auto a = p.value("parts").toArray();
    const auto parent = id(owner(p, id(current())));
    for (const auto &key : ids)
        if (id(owner(p, key)) != parent)
            return e->setStatus(tr("请在同一装配内编组。"));
    Arr kept, selected;
    QSet<QString> inherited, names;
    bool found = false;
    for (const auto &v : p.value("groups").toArray()) {
        auto o = v.toObject();
        auto all = members(o);
        if ((dissolve && all == ids) || (!dissolve && all.intersects(ids))) {
            if (o.value("mirror").toBool())
                inherited.unite(all);
            found = true;
        } else {
            kept.append(o);
            names.insert(o.value("name").toString());
        }
    }
    if (dissolve && !found)
        return e->setStatus(tr("请选择完整组合。"));
    bool mirrored = true;
    for (int i = 0; i < a.size(); ++i) {
        auto item = a[i].toObject();
        if (inherited.contains(id(item)))
            item["mirror"] = true;
        a[i] = item;
        if (!ids.contains(id(item)))
            continue;
        mirrored &= item.value("mirror").toBool();
        item.remove("mirror");
        selected.append(item);
    }
    s.node.clear();
    if (!dissolve) {
        auto mid = NativePartRenderer::sceneBounds({{"parts", selected}}).center();
        int n = 1;
        while (names.contains(tr("组合 %1").arg(n)))
            ++n;
        Obj g = container(tr("组合 %1").arg(n), selected, mid);
        if (mirrored) {
            g["mirror"] = true;
            for (int row : s.parts) {
                auto item = a[row].toObject();
                item.remove("mirror");
                a[row] = item;
            }
        }
        kept.append(g);
        s.node = id(g);
    }
    p["parts"] = a;
    put(p, "groups", kept);
    e->commitProject(p, s, dissolve ? tr("解除组合") : tr("编组"));
}

void NativePartTools::flag(const QString &field)
{
    auto p = e->m_project;
    auto s = e->m_selection;
    if (field == "autoMirror" || field == "axisX") {
        auto sym = p.value("symmetry").toObject();
        if (field == "autoMirror") {
            sym["axisX"] = sym.value("axisX").toDouble();
            sym[field] = autoMirror->isChecked();
            p["symmetry"] = sym;
        } else {
            auto part = current();
            auto cs = p.value("components").toArray();
            auto component = owner(p, id(part));
            const int active = findId(cs, s.node);
            if (active >= 0)
                component = cs.at(active).toObject();
            const bool local = s.parts.size() == 1 && s.node.isEmpty() && part.contains("mirrorAxis");
            if (local)
                sym = part.value("mirrorAxis").toObject();
            else if (!component.isEmpty())
                sym = component.value("symmetry").toObject();
            const double limit = local ? qMax(400., std::ceil(std::abs(sym.value("axisX").toDouble())))
                                 : component.isEmpty() ? 200
                                                       : 400;
            auto label = local                 ? tr("零件专用轴偏移")
                         : component.isEmpty() ? tr("项目镜像轴 X")
                                               : tr("装配局部轴偏移");
            bool ok;
            const double x = QInputDialog::getDouble(e, tr("镜像设置"), label, sym.value("axisX").toDouble(),
                                                     -limit, limit, 4, &ok);
            if (!ok)
                return;
            sym["axisX"] = x;
            if (local) {
                auto parts = p.value("parts").toArray();
                part["mirrorAxis"] = sym;
                parts[s.part] = part;
                p["parts"] = parts;
            } else if (!component.isEmpty()) {
                sym["rotation"] = sym.value("rotation").toDouble();
                component["symmetry"] = sym;
                cs[findId(cs, id(component))] = component;
                p["components"] = cs;
            } else {
                sym["autoMirror"] = sym.value("autoMirror").toBool();
                p["symmetry"] = sym;
            }
        }
        e->findChild<QToolButton *>("symmetryGuide")->setChecked(true);
    } else {
        if (s.parts.isEmpty())
            return refresh();
        auto a = p.value("parts").toArray(), g = p.value("groups").toArray();
        const auto keys = chosen(p, s.parts);
        bool enable = false;
        for (int row : s.parts) {
            auto v = a[row].toObject();
            enable |= !v.value(field).toBool() &&
                      !(field == "mirror" && owner(p, id(v), "groups").value("mirror").toBool());
        }
        QSet<QString> byGroup;
        if (field == "mirror")
            for (int i = 0; i < g.size(); ++i) {
                auto o = g[i].toObject();
                if (!keys.contains(members(o)))
                    continue;
                setFlag(o, field, enable);
                g[i] = o;
                byGroup.unite(members(o));
            }
        for (int row : s.parts) {
            auto item = a[row].toObject();
            setFlag(item, field, enable && !byGroup.contains(id(item)));
            a[row] = item;
        }
        p["parts"] = a;
        put(p, "groups", g);
        if (field == "mirror" && enable)
            e->findChild<QToolButton *>("symmetryGuide")->setChecked(true);
    }
    e->commitProject(p, s, field == "front" ? tr("变更前景固定") : tr("调整镜像设置"));
}

void NativePartTools::rotate(double degrees)
{
    auto p = e->m_project;
    auto s = e->m_selection;
    if (s.parts.isEmpty())
        return;
    if (s.decal >= 0) {
        auto a = current().value("decals").toArray();
        e->changeValue("rotation",
                       std::fmod(a.at(s.decal).toObject().value("rotation").toDouble() + degrees, 360.));
        return;
    }
    if (!rotateBy(p, degrees))
        return e->setStatus(tr("变换后有零件超出坐标范围。"));
    e->commitProject(p, s, tr("旋转所选零件"));
}

bool NativePartTools::rotateBy(Obj &p, double degrees) const
{
    const auto s = e->m_selection;
    auto ids = chosen(p, s.parts);
    QRectF bounds;
    for (const auto &r : NativePartRenderer::selectionBounds(p, s.parts))
        bounds |= r;
    QPointF center = s.parts.size() == 1 ? xy(current()) : bounds.center();
    for (const auto *key : {"groups", "components"}) {
        auto a = p.value(key).toArray();
        int i = findId(a, s.node);
        if (i >= 0)
            center = xy(a[i].toObject());
    }
    QTransform t;
    t.translate(center.x(), center.y());
    t.rotate(degrees);
    t.translate(-center.x(), -center.y());
    QSet<QString> moving;
    auto anim = p.value("animation").toObject();
    for (const QString key : {"parts", "groups", "components", "tracks"}) {
        auto a = (key == "tracks" ? anim : p).value(key).toArray();
        for (int i = 0; i < a.size(); ++i) {
            auto o = a[i].toObject();
            const bool track = key == "tracks";
            if (track) {
                if (!moving.contains(o.value("componentId").toString()))
                    continue;
            } else if (key == "parts") {
                if (!ids.contains(id(o)))
                    continue;
            } else {
                if (members(o).isEmpty() || !ids.contains(members(o)) || (ids.size() == 1 && id(o) != s.node))
                    continue;
                if (key == "components")
                    moving.insert(id(o));
            }
            auto v = t.map(xy(o));
            if (std::abs(v.x()) > 200.000001 || std::abs(v.y()) > 200.000001)
                return false;
            setXY(o, v);
            const QString angle = track ? "axisAngle" : "rotation";
            if (!track || o.value("hingeType") == "fold" || o.value("hingeType") == "parallelogram") {
                double next =
                    o.value(angle).toDouble(track && o.value("hingeType") == "fold" ? 90. : 0.) + degrees;
                o[angle] = tidy(next - 360 * std::floor((next + 180) / 360));
            }
            a[i] = o;
        }
        if (key == "tracks") {
            if (!a.isEmpty()) {
                anim[key] = a;
                p["animation"] = anim;
            }
        } else if (!a.isEmpty())
            p[key] = a;
    }
    return true;
}

void NativePartTools::layer(int action)
{
    auto p = e->m_project;
    const auto selection = e->m_selection;
    const auto ids = chosen(p, selection.parts);
    if (ids.isEmpty())
        return;
    auto base = baseOrder(p.value("parts").toArray(), p.value("customLayerOrder").toBool());
    Arr normal, pinned;
    QSet<QString> covers;
    for (const auto &v : base) {
        const auto o = v.toObject();
        (o.value("front").toBool() ? pinned : normal).append(o);
        if (o.value("kind") == "fairing")
            covers.insert(id(o));
    }
    for (const auto &v : p.value("components").toArray()) {
        const auto c = v.toObject();
        if (c.value("gameModules").toObject().contains("fairing") && !members(c).intersects(covers))
            covers.unite(members(c));
    }
    const bool behind = e->findChild<QToolButton *>("interiorPreview")->isChecked();
    const auto scope = selection.parts.size() == 1 ? members(owner(p, id(current()))) : QSet<QString>{};
    auto append = [](Arr &to, const Arr &items) {
        for (const auto &v : items)
            to.append(v);
    };
    auto reorder = [&](const Arr &tier) {
        Arr result;
        if (std::abs(action) == 2) {
            for (bool moving : {action < 0, action > 0})
                for (const auto &v : tier)
                    if (ids.contains(id(v.toObject())) == moving)
                        result.append(v);
            return result;
        }
        // Collect each selected run by its closest unselected neighbour in the same visible group.
        QHash<int, int> neighbours;
        QHash<int, Arr> swaps;
        QSet<int> moved;
        for (int i = action > 0 ? int(tier.size()) - 1 : 0; i >= 0 && i < tier.size(); i -= action) {
            auto key = id(tier.at(i).toObject());
            if (!scope.isEmpty() && !scope.contains(key))
                continue;
            int group = behind && covers.contains(key) ? 1 : 0;
            if (!ids.contains(key)) {
                neighbours[group] = i;
            } else if (neighbours.contains(group)) {
                int anchor = neighbours.value(group);
                if (action > 0)
                    swaps[anchor].prepend(tier.at(i));
                else
                    swaps[anchor].append(tier.at(i));
                moved.insert(i);
            }
        }
        for (int i = 0; i < tier.size(); ++i) {
            if (moved.contains(i))
                continue;
            if (action < 0)
                append(result, swaps.value(i));
            result.append(tier.at(i));
            if (action > 0)
                append(result, swaps.value(i));
        }
        return result;
    };
    QSet<QString> pinnedSlots;
    for (const auto &item : pinned)
        pinnedSlots.insert(id(item.toObject()));
    Arr lower, upper;
    if (action < 0) {
        auto combined = normal;
        append(combined, pinned);
        const auto result = reorder(combined);
        if (combined == result)
            return;
        int split = result.size();
        while (split && result.at(split - 1).toObject().value("front").toBool())
            --split;
        for (int i = 0; i < result.size(); ++i) {
            auto item = result.at(i).toObject();
            if (i < split) {
                pinnedSlots.remove(id(item));
                item.remove("front");
                lower.append(item);
            } else
                upper.append(item);
        }
    } else {
        auto remaining = pinnedSlots - ids;
        const bool promote = action == 2 && remaining.intersects(covers);
        Arr ordinary, foreground;
        for (const auto &v : normal) {
            auto item = v.toObject();
            if (promote && ids.contains(id(item)) && !covers.contains(id(item))) {
                item["front"] = true;
                foreground.append(item);
                pinnedSlots.insert(id(item));
            } else
                ordinary.append(item);
        }
        append(foreground, pinned);
        lower = reorder(ordinary);
        upper = reorder(foreground);
    }
    Arr ordered;
    int lo = 0, hi = 0;
    for (const auto &v : base)
        ordered.append(pinnedSlots.contains(id(v.toObject())) ? upper.at(hi++) : lower.at(lo++));
    if (base == ordered)
        return;
    p["parts"] = ordered;
    p["customLayerOrder"] = true;
    e->applyExternalProject(p, tr("调整零件图层"));
}

void NativePartTools::rename(bool componentOnly)
{
    auto p = e->m_project;
    const auto &s = e->m_selection;
    QString target = s.node.isEmpty() ? id(current()) : s.node;
    if (componentOnly) {
        const auto selected = e->selectedComponentIds();
        if (selected.size() != 1)
            return;
        target = selected.front();
    }
    for (const auto *type : {"parts", "groups", "components", "assemblyFolders"}) {
        auto a = p.value(type).toArray();
        int n = findId(a, target);
        if (n < 0)
            continue;
        auto o = a[n].toObject();
        bool ok;
        auto name =
            QInputDialog::getText(e, tr("重命名"), tr("名称"), QLineEdit::Normal, o.value("name").toString(), &ok)
                .trimmed()
                .left(80);
        if (!ok || name.isEmpty())
            return;
        o["name"] = name;
        a[n] = o;
        p[type] = a;
        e->commitProject(p, s, tr("重命名"));
        return;
    }
}

static void clearMotion(Obj &p, const QSet<QString> &removed)
{
    if (removed.isEmpty() || !p.contains("animation"))
        return;
    auto a = p.value("animation").toObject();
    Arr tracks;
    for (const auto &v : a.value("tracks").toArray()) {
        Obj track = v.toObject();
        if (removed.contains(track.value("componentId").toString()))
            continue;
        if (removed.contains(track.value("parentId").toString()))
            track["parentId"] = QJsonValue::Null;
        tracks.append(track);
    }
    a["tracks"] = tracks;
    if (a.contains("sequence")) {
        auto seq = a.value("sequence").toObject();
        Arr steps;
        for (const auto &v : seq.value("steps").toArray())
            if (!removed.contains(v.toObject().value("componentId").toString()))
                steps.append(v);
        seq["steps"] = steps;
        a["sequence"] = seq;
    }
    p["animation"] = a;
}

void NativePartTools::removeSelection()
{
    auto s = e->m_selection;
    if (!s.components.isEmpty())
        return e->setStatus(tr("要删除装配，请单独选择一个装配并确认删除。"));
    if (s.decal >= 0)
        return e->changeDecal(0);
    auto p = e->m_project;
    auto c = p.value("components").toArray(), f = p.value("assemblyFolders").toArray();
    int folder = findId(f, s.node), node = findId(c, s.node);
    QSet<QString> deleted = chosen(p, s.parts), noMotion;
    if (folder >= 0) {
        f.removeAt(folder);
        put(p, "assemblyFolders", f);
        deleted.clear();
    } else if (node >= 0) {
        if (QMessageBox::question(e, tr("删除装配零件"), tr("删除当前装配及其直属零件？子装配将保留。")) !=
            QMessageBox::Yes)
            return;
        deleted = members(c[node].toObject());
        noMotion.insert(s.node);
    } else if (deleted.isEmpty())
        return;
    Arr groups, parts, comps;
    QSet<QString> remirror;
    for (const auto *type : {"groups", "components"}) {
        for (const auto &v : p.value(type).toArray()) {
            auto item = v.toObject();
            bool group = QString::fromLatin1(type) == "groups";
            if (node >= 0 && id(item) == s.node)
                continue;
            if (folder >= 0 && item.value("folderId") == s.node)
                item.remove("folderId");
            if (node >= 0 && item.value("parentId") == s.node) {
                auto parent = c.at(node).toObject();
                item.remove("parentId");
                for (const auto *key : {"parentId", "folderId"})
                    if (parent.contains(key))
                        item[key] = parent.value(key);
            }
            Arr m;
            for (const auto &member : item.value("memberIds").toArray())
                if (!deleted.contains(member.toString()))
                    m.append(member);
            if (group && m.size() < 2) {
                if (item.value("mirror").toBool() && !m.isEmpty())
                    remirror.insert(m.at(0).toString());
                continue;
            }
            if (!group && m.isEmpty() && !members(item).isEmpty())
                noMotion.insert(id(item));
            item["memberIds"] = m;
            (group ? groups : comps).append(item);
        }
    }
    for (const auto &v : p.value("parts").toArray()) {
        Obj item = v.toObject();
        if (deleted.contains(id(item)))
            continue;
        if (remirror.contains(id(item)))
            item["mirror"] = true;
        parts.append(item);
    }
    p["parts"] = parts;
    put(p, "groups", groups);
    put(p, "components", comps);
    clearMotion(p, noMotion);
    int n = std::clamp(s.part, 0, qMax(0, int(parts.size()) - 1));
    Selection next;
    if (!parts.isEmpty())
        next = {n, -1, {n}};
    const auto oldOwner = id(owner(e->m_project, id(current())));
    if (node < 0 && noMotion.contains(oldOwner))
        next = pick(p, {}, oldOwner);
    e->commitProject(p, next, tr("删除所选对象"));
}

void NativePartTools::setHidden(const QString &type, const QString &key, bool hidden)
{
    auto p = e->m_project;
    auto a = p.value(type).toArray();
    int i = findId(a, key);
    if (i < 0)
        return;
    auto o = a[i].toObject();
    setFlag(o, "hidden", hidden);
    a[i] = o;
    p[type] = a;
    auto selection = e->m_selection;
    if (hidden) {
        const auto nowHidden = NativePartRenderer::hiddenComponentIds(p);
        const auto selected = chosen(p, selection.parts);
        for (const auto &value : p.value("components").toArray()) {
            const auto component = value.toObject();
            if (nowHidden.contains(id(component)) &&
                (members(component).intersects(selected) || id(component) == selection.node)) {
                selection = {};
                break;
            }
        }
        if (selection.node == key)
            selection = {};
    }
    e->commitProject(p, selection, hidden ? tr("隐藏装配") : tr("显示装配"));
}

void NativePartTools::setCollapsed(const QString &key, bool collapsed)
{
    auto p = e->m_project;
    auto a = p.value("assemblyFolders").toArray();
    int n = findId(a, key);
    if (n < 0)
        return;
    auto o = a[n].toObject();
    setFlag(o, "collapsed", collapsed);
    a[n] = o;
    p["assemblyFolders"] = a;
    e->commitProject(p, e->m_selection, collapsed ? tr("折叠文件夹") : tr("展开文件夹"));
}

void NativePartTools::drop(const QString &type, const QString &key, const QString &kind, const QString &target)
{
    auto p = e->m_project;
    auto c = p.value("components").toArray();
    if (type == "components") {
        const int from = findId(c, key);
        if (from < 0 || key == target || (!kind.isEmpty() && kind != "components" && kind != "assemblyFolders"))
            return;
        auto o = c[from].toObject();
        o.remove("folderId");
        o.remove("parentId");
        if (kind == "components") {
            QString parent = target;
            while (!parent.isEmpty()) {
                if (parent == key)
                    return e->setStatus(tr("禁止建立循环装配关系。"));
                parent = c.at(findId(c, parent)).toObject().value("parentId").toString();
            }
            o["parentId"] = target;
        } else if (kind == "assemblyFolders")
            o["folderId"] = target;
        c[from] = o;
    } else if ((type == "parts" || type == "groups") && kind == "components") {
        const int destination = findId(c, target);
        if (destination < 0)
            return;
        const auto g = p.value("groups").toArray();
        auto group = type == "groups" ? g.at(findId(g, key)).toObject() : owner(p, key, "groups");
        auto ids = group.isEmpty() ? QSet<QString>{key} : members(group);
        auto dest = c[destination].toObject();
        auto targetIds = dest.value("memberIds").toArray();
        const bool emptyDestination = targetIds.isEmpty();
        Arr parts = p.value("parts").toArray();
        for (int i = 0; i < parts.size(); ++i) {
            auto part = parts[i].toObject();
            if (!ids.contains(id(part)) || targetIds.contains(id(part)))
                continue;
            if (part.value("mirror").toBool() || part.contains("mirrorAxis") || group.value("mirror").toBool()) {
                auto src = owner(p, id(part));
                auto sym =
                    part.value("mirrorAxis").toObject((src.isEmpty() ? p : src).value("symmetry").toObject());
                const double angle = src.value("rotation").toDouble() + sym.value("rotation").toDouble();
                const double rad = qDegreesToRadians(angle);
                const auto axis = sym.value("axisX").toDouble() +
                                  QPointF::dotProduct(xy(src) - xy(dest), {std::cos(rad), std::sin(rad)});
                const auto defaultAxis = dest.value("symmetry").toObject();
                const double relative = angle - dest.value("rotation").toDouble();
                const double delta = qDegreesToRadians(relative - defaultAxis.value("rotation").toDouble());
                const double direction = std::cos(delta) < 0 ? -1 : 1;
                if (std::abs(std::sin(delta)) < 1e-8 &&
                    std::abs(axis - direction * defaultAxis.value("axisX").toDouble()) < 1e-8)
                    part.remove("mirrorAxis");
                else
                    part["mirrorAxis"] =
                        Obj{{"axisX", axis}, {"rotation", relative - 360 * std::floor((relative + 180) / 360)}};
                parts[i] = part;
            }
            targetIds.append(id(part));
        }
        p["parts"] = parts;
        QSet<QString> emptied;
        for (int i = 0; i < c.size(); ++i) {
            if (i == destination)
                continue;
            auto src = c[i].toObject();
            Arr kept;
            for (const auto &v : src.value("memberIds").toArray())
                if (!ids.contains(v.toString()))
                    kept.append(v);
            if (!members(src).isEmpty() && kept.isEmpty())
                emptied.insert(id(src));
            src["memberIds"] = kept;
            c[i] = src;
        }
        // Moving an entire articulated assembly into an unused destination carries its hinge and sequence.
        if (emptyDestination && emptied.size() == 1 && p.contains("animation")) {
            const auto from = *emptied.cbegin();
            const auto previous = p.value("components").toArray();
            const auto original = previous.at(findId(previous, from)).toObject();
            auto animation = p.value("animation").toObject();
            auto tracks = animation.value("tracks").toArray();
            QSet<QString> tracked;
            for (const auto &v : tracks)
                tracked.insert(v.toObject().value("componentId").toString());
            if (members(original) == ids && tracked.contains(from) && !tracked.contains(target)) {
                const QHash<QString, QString> mapping{{from, target}};
                p["animation"] = mappedReferences(animation, mapping);
            }
        }
        clearMotion(p, emptied);
        dest["memberIds"] = targetIds;
        c[destination] = dest;
    } else
        return;
    p["components"] = c;
    QString error;
    if (NativePartProject::load(QJsonDocument(p).toJson(QJsonDocument::Compact), &error).isEmpty())
        return e->setStatus(error);
    e->commitProject(p, e->m_selection, tr("调整装配层级"));
}

QByteArray NativePartTools::copy() const
{
    const auto &s = e->m_selection;
    const auto p = e->m_project;
    if (s.decal >= 0) {
        const auto part = current(), decal = part.value("decals").toArray().at(s.decal).toObject();
        auto frame = e->decalBounds(part);
        if (frame.isEmpty())
            return {};
        auto a = xy(decal) - frame.topLeft();
        Obj anchor{{"x", std::clamp(a.x() / frame.width(), 0., 1.)},
                   {"y", std::clamp(a.y() / frame.height(), 0., 1.)}};
        Obj o{{"partId", id(part)}, {"anchor", anchor}, {"decal", decal}};
        return "SFS-DECAL-1\n" + QJsonDocument(o).toJson(QJsonDocument::Compact);
    }
    auto ids = chosen(p, s.parts);
    if (ids.isEmpty())
        return {};
    Arr parts, groups;
    QSet<QString> individual;
    for (const auto &v : p.value("groups").toArray()) {
        auto g = v.toObject();
        if (ids.contains(members(g)))
            groups.append(g);
        else if (g.value("mirror").toBool())
            individual.unite(members(g));
    }
    Arr pipes;
    for (const auto &v : p.value("parts").toArray()) {
        auto o = v.toObject();
        if (!ids.contains(id(o)))
            continue;
        if (individual.contains(id(o)))
            o["mirror"] = true;
        if (!p.value("customLayerOrder").toBool() && o.value("kind") == "pipe")
            pipes.append(o);
        else
            parts.append(o);
    }
    for (const auto &v : pipes)
        parts.append(v);
    Obj fragment{{"version", 2}, {"name", tr("剪贴板")}, {"parts", parts}};
    put(fragment, "groups", groups);
    for (const auto *key : {"decalsOnTop", "customLayerOrder"})
        if (p.contains(key))
            fragment[key] = p.value(key);
    return "SFS-PARTS-1\n" + QJsonDocument(fragment).toJson(QJsonDocument::Compact);
}

void NativePartTools::paste(const QByteArray &text)
{
    const auto newline = text.indexOf('\n');
    if (newline < 0 || text.size() > 64 * 1024 * 1024)
        return;
    const auto header = text.left(newline).trimmed();
    const auto data = text.mid(newline + 1);
    const int count = pasted == data ? pasteCount + 1 : 1;
    auto p = e->m_project;
    const auto part = current();
    QString error;
    if (header == "SFS-DECAL-1") {
        if (part.isEmpty())
            return e->setStatus(tr("请先选择贴花目标。"));
        const auto clip = QJsonDocument::fromJson(data).object();
        auto decal = clip.value("decal").toObject();
        const auto anchor = clip.value("anchor").toObject();
        if (!clip.value("partId").isString() || !anchor.value("x").isDouble() || !anchor.value("y").isDouble() ||
            !QRectF(0, 0, 1, 1).contains(xy(anchor)) || decal.isEmpty())
            return e->setStatus(tr("贴花数据无效。"));
        const bool same = clip.value("partId") == id(part);
        const auto frame = e->decalBounds(part);
        const double step =
            std::min({e->snapStep() > 0 ? e->snapStep() : .1, frame.width() / 4, frame.height() / 4}) *
            (same ? count : count - 1);
        auto v = same ? xy(decal)
                      : frame.topLeft() + QPointF(xy(anchor).x() * frame.width(), xy(anchor).y() * frame.height());
        v += QPointF(step, -step);
        v.setY(std::clamp(v.y(), frame.top(), frame.bottom()));
        double half = frame.width() / 2;
        const auto profile = part.value("profile").toArray();
        if (part.value("kind") != "panel") {
            for (int i = 1; i < profile.size(); ++i) {
                auto a = profile[i - 1].toObject(), b = profile[i].toObject();
                if (xy(b).y() < v.y())
                    continue;
                double t = (v.y() - xy(a).y()) / (xy(b).y() - xy(a).y());
                half = (a.value("width").toDouble() * (1 - t) + b.value("width").toDouble() * t) / 2;
                break;
            }
            v.setX(std::clamp(v.x(), -half, half));
        } else
            v.setX(std::clamp(v.x(), frame.left(), frame.right()));
        setXY(decal, v);
        decal["id"] = uid();
        auto check = part;
        check["decals"] = Arr{decal};
        auto parsed = NativePartProject::load(
            QJsonDocument(Obj{{"version", 2}, {"parts", Arr{check}}}).toJson(QJsonDocument::Compact), &error);
        if (parsed.isEmpty())
            return e->setStatus(error);
        e->addDecal(e->m_selection.part,
                    parsed.value("parts").toArray().at(0).toObject().value("decals").toArray().at(0).toObject());
        e->useSelectionTool();
    } else if (header == "SFS-PARTS-1") {
        const auto fragment = NativePartProject::load(data, &error);
        if (fragment.isEmpty())
            return e->setStatus(error);
        auto incoming = fragment.value("parts").toArray(), extra = fragment.value("groups").toArray();
        auto a = p.value("parts").toArray(), g = p.value("groups").toArray();
        if (incoming.isEmpty() || incoming.size() + a.size() > 2000)
            return e->setStatus(tr("粘贴数量无效或超过 2000 个零件。"));
        const double delta = (e->snapStep() > 0 ? e->snapStep() : .25) * count;
        auto offset = [&](const QString &key, double requested) {
            double lower = -400, upper = 400;
            for (const auto &items : {incoming, extra})
                for (const auto &v : items) {
                    double pos = v.toObject().value(key).toDouble();
                    lower = std::max(lower, -200 - pos);
                    upper = std::min(upper, 200 - pos);
                }
            double f = std::clamp(requested, lower, upper), b = std::clamp(-requested, lower, upper);
            return std::abs(b) > std::abs(f) ? b : f;
        };
        const QPointF shift(offset("x", delta), offset("y", -delta));
        QHash<QString, QString> mapping;
        QSet<QString> ids;
        for (int i = 0; i < incoming.size(); ++i) {
            auto o = incoming[i].toObject();
            auto key = uid();
            mapping.insert(id(o), key);
            o["id"] = key;
            ids.insert(key);
            for (const auto *field : {"profile", "vertices", "decals"}) {
                if (!o.contains(field))
                    continue;
                auto list = o.value(field).toArray();
                for (int j = 0; j < list.size(); ++j) {
                    auto item = list[j].toObject();
                    item["id"] = uid();
                    list[j] = item;
                }
                o[field] = list;
            }
            setXY(o, xy(o) + shift);
            incoming[i] = o;
        }
        for (const auto &v : extra) {
            auto o = v.toObject();
            o["id"] = uid();
            Arr list;
            for (const auto &key : o.value("memberIds").toArray())
                list.append(mapping.value(key.toString()));
            o["memberIds"] = list;
            setXY(o, xy(o) + shift);
            g.append(o);
        }
        if (fragment.value("customLayerOrder").toBool() && !p.value("customLayerOrder").toBool()) {
            Arr sorted;
            for (bool pipe : {false, true})
                for (const auto &v : a)
                    if ((v.toObject().value("kind") == "pipe") == pipe)
                        sorted.append(v);
            a = sorted;
            p["customLayerOrder"] = true;
        }
        for (const auto &v : incoming)
            a.append(v);
        p["parts"] = a;
        put(p, "groups", g);
        const auto cs = p.value("components").toArray();
        appendMembers(p, findId(cs, e->m_selection.node) >= 0 ? e->m_selection.node : id(owner(p, id(part))),
                      incoming);
        auto s = pick(p, ids);
        if (extra.size() == 1 && members(extra.at(0).toObject()).size() == ids.size())
            s.node = id(g.last().toObject());
        e->useSelectionTool();
        e->commitProject(p, s, tr("粘贴 %1 个零件").arg(ids.size()));
        e->fitIfNeeded(s.parts);
    } else
        return;
    pasted = data;
    pasteCount = count;
}

bool NativePartTools::reshape(Obj &project, int row, const QPointF &where, bool showError)
{
    auto a = project.value("parts").toArray();
    const int index = e->m_selection.part;
    auto part = a.at(index).toObject();
    const bool panel = part.value("kind") == "panel";
    const auto key = pointKey(part);
    auto stations = part.value(key).toArray();
    if (row < 0 || row >= stations.size())
        return false;
    auto o = stations[row].toObject();
    if (panel) {
        setXY(o, where);
        if (showError)
            o["feather"] = feather->value();
    } else {
        double low = row ? stations[row - 1].toObject().value("y").toDouble() + .01 : -200.;
        double high = row + 1 < stations.size() ? stations[row + 1].toObject().value("y").toDouble() - .01 : 200.;
        o["y"] = tidy(std::clamp(where.y(), low, std::max(low, high)));
        o["width"] = tidy(std::clamp(where.x(), .02, 200.));
    }
    stations[row] = o;
    part[key] = stations;
    QString error;
    const auto checked = checkedPart(part, &error);
    if (checked.isEmpty()) {
        if (showError)
            e->setStatus(error);
        return false;
    }
    a[index] = checked;
    project["parts"] = a;
    return true;
}

void NativePartTools::addStation(const QPointF *local)
{
    auto part = current();
    const auto key = pointKey(part);
    auto a = part.value(key).toArray();
    if (a.size() < 2 || a.size() >= 300)
        return e->setStatus(tr("截面或顶点数量超出范围。"));
    int top = station() + 1;
    if (key == "vertices") {
        auto left = a.at(top - 1).toObject(), right = a.at(top % a.size()).toObject();
        Obj o{{"id", uid()}, {"feather", left.value("feather").toDouble()}};
        setXY(o, (xy(left) + xy(right)) / 2);
        a.insert(top, o);
    } else {
        top = std::clamp(top, 1, int(a.size()) - 1);
        auto l = a.at(top - 1).toObject(), r = a.at(top).toObject();
        double y = local ? pos(local->y()) : tidy((xy(l).y() + xy(r).y()) / 2);
        if (local) {
            top = 0;
            while (top < a.size() && xy(a[top].toObject()).y() < y)
                ++top;
            l = a.at(top - 1).toObject();
        }
        double w =
            local ? std::abs(local->x()) * 2 : (l.value("width").toDouble() + r.value("width").toDouble()) / 2;
        if (local && w <= .05) {
            const auto below = a.at(qMax(0, top - 1)).toObject();
            const auto above = a.at(qMin(int(a.size()) - 1, top)).toObject();
            const double span = xy(above).y() - xy(below).y();
            const double fraction = span > 0 ? (y - xy(below).y()) / span : 0;
            w = below.value("width").toDouble() * (1 - fraction) + above.value("width").toDouble() * fraction;
        }
        Obj o{{"id", uid()}, {"y", y}, {"width", tidy(std::clamp(w, .02, 200.))}};
        if (l.contains("material"))
            o["material"] = l.value("material");
        a.insert(top, o);
    }
    part[key] = a;
    commitPart(part, tr("添加轮廓点"));
    if (current().value(key).toArray().size() == a.size())
        selectStation(top);
}

bool NativePartTools::removeStation()
{
    auto part = current();
    const auto key = pointKey(part);
    auto points = part.value(key).toArray();
    if (station() < 0 || station() >= points.size() || points.size() <= (key == "vertices" ? 3 : 2))
        return false;
    points.removeAt(station());
    part[key] = points;
    commitPart(part, tr("删除轮廓点"));
    return current().value(key).toArray().size() == points.size();
}

void NativePartTools::editMasks()
{
    auto p = current();
    if (p.value("kind") != "panel")
        return;
    QDialog dialog(e);
    dialog.setWindowTitle(tr("面片蒙版"));
    auto *layout = new QVBoxLayout(&dialog);
    auto *table = new QTableWidget(0, 4);
    table->setHorizontalHeaderLabels({"X", "Y", tr("宽"), tr("高")});
    table->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
    layout->addWidget(table);
    const QStringList fields{"x", "y", "width", "height"};
    auto insert = [&](const Obj &o) {
        int r = table->rowCount();
        if (r >= 64)
            return;
        table->insertRow(r);
        for (int i = 0; i < 4; ++i) {
            auto *field = number(table, fields[i], i < 2 ? -200 : .01, i < 2 ? 200 : 400);
            field->setValue(o.value(fields[i]).toDouble(i < 2 ? 0 : .25));
            table->setCellWidget(r, i, field);
            if (!i)
                field->setProperty("originalMask", o);
        }
    };
    for (const auto &v : p.value("panelMasks").toArray())
        insert(v.toObject());
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    connect(buttons->addButton(tr("添加"), QDialogButtonBox::ActionRole), &QPushButton::clicked, &dialog,
            [&] { insert({}); });
    connect(buttons->addButton(tr("删除选中"), QDialogButtonBox::ActionRole), &QPushButton::clicked, &dialog,
            [&] { table->removeRow(table->currentRow()); });
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    layout->addWidget(buttons);
    dialog.resize(530, 325);
    if (dialog.exec() != QDialog::Accepted)
        return;
    Arr masks;
    for (int r = 0; r < table->rowCount(); ++r) {
        Obj o = table->cellWidget(r, 0)->property("originalMask").toJsonObject();
        for (int i = 0; i < 4; ++i)
            o[fields[i]] = static_cast<QDoubleSpinBox *>(table->cellWidget(r, i))->value();
        masks.append(o);
    }
    put(p, "panelMasks", masks);
    commitPart(p, tr("编辑面片蒙版"));
}

void NativePartTools::editMaterial()
{
    auto part = current();
    if (part.isEmpty())
        return;
    QFile file(":/sfs-editor/catalog.json");
    if (!file.open(QIODevice::ReadOnly))
        return;
    auto catalog = QJsonDocument::fromJson(file.readAll()).object();
    QDialog d(e);
    d.setWindowTitle(tr("零件材质"));
    auto *form = new QFormLayout(&d);
    auto *scope = new QComboBox;
    scope->addItems({tr("整个零件"), tr("镜像副本")});
    scope->setObjectName("materialScope");
    auto profile = part.value("profile").toArray();
    const int row = station();
    if (row >= 0 && row + 1 < profile.size() && part.value("kind") != "panel")
        scope->addItem(tr("当前截面向上"));
    form->addRow(tr("应用范围"), scope);
    QStringList keys{"color", "shape", "shadow"}, labels{tr("纹理"), tr("形状"), tr("阴影")};
    QList<QComboBox *> choices;
    for (int i = 0; i < 3; ++i) {
        auto *cb = new QComboBox;
        for (const auto &v : catalog.value(keys[i] + "s").toArray())
            cb->addItem(id(v.toObject()));
        if (i == 2)
            cb->addItems({"auto", "none"});
        choices.append(cb);
        form->addRow(labels[i], cb);
    }
    auto *tint = new QPushButton;
    form->addRow(tr("染色"), tint);
    auto *intensity = number(&d, "materialIntensity", 0, 2.5);
    form->addRow(tr("强度"), intensity);
    auto *flip = new QCheckBox(tr("水平翻转"));
    form->addRow(flip);
    auto *follow = new QCheckBox(tr("镜像材质跟随原件"));
    auto *local = new QCheckBox(tr("单独设置当前截面材质"));
    follow->setObjectName("materialFollow");
    local->setObjectName("materialLocal");
    form->insertRow(1, follow);
    form->insertRow(2, local);
    auto updateEnabled = [&] {
        const bool enabled =
            scope->currentIndex() == 0 || (scope->currentIndex() == 1 ? !follow->isChecked() : local->isChecked());
        for (auto *cb : choices)
            cb->setEnabled(enabled);
        flip->setEnabled(enabled);
        tint->setEnabled(enabled);
        intensity->setEnabled(enabled);
    };
    connect(follow, &QCheckBox::toggled, &d, updateEnabled);
    connect(local, &QCheckBox::toggled, &d, updateEnabled);
    auto load = [&] {
        auto mat = part.value("material").toObject();
        auto extra = scope->currentIndex() == 1   ? part.value("mirrorMaterial").toObject()
                     : scope->currentIndex() == 2 ? profile.at(row).toObject().value("material").toObject()
                                                  : Obj();
        form->setRowVisible(follow, scope->currentIndex() == 1);
        form->setRowVisible(local, scope->currentIndex() == 2);
        local->setChecked(!extra.isEmpty());
        follow->setChecked(extra.value("follow").toBool());
        updateEnabled();
        for (auto it = extra.constBegin(); it != extra.constEnd(); ++it)
            mat[it.key()] = it.value();
        for (int i = 0; i < 3; ++i)
            choices[i]->setCurrentText(mat.value(keys[i]).toString());
        intensity->setValue(mat.value("intensity").toDouble());
        tint->setText(mat.value("tint").toString("#ffffff"));
        flip->setChecked(mat.value("flipX").toBool());
    };
    load();
    connect(scope, &QComboBox::currentIndexChanged, &d, load);
    connect(tint, &QPushButton::clicked, &d, [&] {
        auto color = QColorDialog::getColor(QColor(tint->text()), &d);
        if (color.isValid())
            tint->setText(color.name());
    });
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    connect(buttons, &QDialogButtonBox::accepted, &d, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &d, &QDialog::reject);
    form->addRow(buttons);
    if (d.exec() != QDialog::Accepted)
        return;
    QString key = scope->currentIndex() == 1 ? "mirrorMaterial" : "material";
    Obj target = scope->currentIndex() == 2 ? profile.at(row).toObject() : part;
    auto mat = target.value(key).toObject();
    if (scope->currentIndex() == 2 && !local->isChecked()) {
        target.remove("material");
        profile[row] = target;
        part["profile"] = profile;
        return commitPart(part, tr("恢复零件材质"));
    }
    if (scope->currentIndex() == 1) {
        setFlag(mat, "follow", follow->isChecked());
        if (follow->isChecked()) {
            part[key] = mat;
            return commitPart(part, tr("镜像材质跟随原件"));
        }
    }
    for (int i = 0; i < 3; ++i)
        mat[keys[i]] = choices[i]->currentText();
    mat["tint"] = tint->text();
    mat["intensity"] = intensity->value();
    mat["flipX"] = flip->isChecked();
    target[key] = mat;
    if (scope->currentIndex() == 2) {
        profile[row] = target;
        part["profile"] = profile;
    } else
        part = target;
    commitPart(part, tr("编辑材质"));
}
