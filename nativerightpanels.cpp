#include "nativerightpanels.h"

#include "modadvanced.h"
#include "nativeparteditor.h"
#include "nativeui.h"

#include <QAction>
#include <QComboBox>
#include <QGroupBox>
#include <QHash>
#include <QJsonArray>
#include <QLabel>
#include <QListWidget>
#include <QPushButton>
#include <QToolBar>
#include <QVBoxLayout>

namespace {
using Obj = QJsonObject;

void summary(QGroupBox *box, const QString &text)
{
    if (box->property("summary").toString() != text) {
        box->setProperty("summary", text);
        box->update();
    }
}

QString motionDetail(const Obj &step, const QString &hinge)
{
    const auto mode = step["mode"].toString();
    QString detail;
    if (mode == "move") {
        const bool absolute = step.contains("fromX");
        const double dx = absolute ? step["toX"].toDouble() - step["fromX"].toDouble() : step["dx"].toDouble();
        const double dy = absolute ? step["toY"].toDouble() - step["fromY"].toDouble() : step["dy"].toDouble();
        detail = QString("移动 (%1, %2) m").arg(dx, 0, 'g', 4).arg(dy, 0, 'g', 4);
    } else if (mode == "track") {
        detail = "原关键帧";
    } else {
        const QString action = hinge == "fold" ? "翻折" : hinge == "parallelogram" ? "平行四边形" : "旋转";
        detail = QString("%1 · %2° → %3°").arg(action).arg(step["fromAngle"].toDouble()).arg(step["toAngle"].toDouble());
    }
    return detail + QString(" · %1 s").arg(step["duration"].toDouble(1));
}

class RightPanels final : public QObject
{
    NativePartEditor *editor;
    QToolBar *tools;
    QGroupBox *connections, *modules, *actions, *recovery;
    QComboBox *choices;
    QPushButton *enable, *preview;
    QLabel *cable;
    QListWidget *steps, *installed, *attachmentList;
    QString currentId;
    Obj last;

    void trigger(const QString &action) const
    {
        if (auto *entry = tools->findChild<QAction *>(action))
            entry->trigger();
    }

    QPushButton *button(QBoxLayout *row, const QString &name, const QString &label, const QString &icon = {})
    {
        auto *b = new QPushButton(label);
        b->setObjectName("inspector_" + name);
        if (!icon.isEmpty()) {
            b->setIcon(NativeUi::icon(icon));
            b->setIconSize(QSize(14, 14));
        }
        row->addWidget(b);
        connect(b, &QPushButton::clicked, this, [this, name] { trigger(name); });
        return b;
    }

    static QHBoxLayout *row(QGroupBox *section)
    {
        auto *buttons = new QHBoxLayout;
        buttons->setSpacing(4);
        static_cast<QVBoxLayout *>(section->layout())->addLayout(buttons);
        return buttons;
    }

    static QListWidget *list(QGroupBox *section, const QString &name)
    {
        auto *view = new QListWidget;
        view->setObjectName(name);
        view->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
        view->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        view->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
        view->setTextElideMode(Qt::ElideRight);
        section->layout()->addWidget(view);
        return view;
    }

    static void fitList(QListWidget *view)
    {
        view->setVisible(view->count() > 0);
        if (view->count())
            view->setFixedHeight(qMin(view->count(), 4) * view->sizeHintForRow(0) + 2 * view->frameWidth());
    }

    void updateConnections(const Obj &attachments, bool selected)
    {
        const auto snaps = attachments["snaps"].toArray(), edges = attachments["edges"].toArray();
        summary(connections, selected ? QString("%1 吸附点 · %2 边").arg(snaps.size()).arg(edges.size())
                                      : QString("未选择零件"));
        attachmentList->clear();
        for (int i = 0; i < snaps.size(); ++i) {
            const auto point = snaps.at(i).toObject();
            attachmentList->addItem(QString("吸附点 %1 · (%2, %3)").arg(i + 1)
                                        .arg(point["x"].toDouble()).arg(point["y"].toDouble()));
        }
        static const QHash<QString, QString> sides{{"top", "上边"}, {"bottom", "下边"},
                                                  {"left", "左边"}, {"right", "右边"}};
        for (int i = 0; i < edges.size(); ++i) {
            const auto ref = edges.at(i).toObject(), edge = ref["edge"].toObject();
            auto label = edge.isEmpty() ? QString("自定义") : sides.value(edge["side"].toString(), "面片");
            if (ref["reflected"].toBool())
                label += " · 镜像";
            attachmentList->addItem(QString("连接边 %1 · %2").arg(i + 1).arg(label));
        }
        fitList(attachmentList);
    }

    void updateModules(const Obj &game)
    {
        installed->clear();
        QStringList names;
        int index = 1;
        for (const auto &entry : ModAdvanced::moduleChoices()) {
            const bool present = game[entry.first].isObject();
            choices->setItemText(index, (present ? "✓ " : "") + entry.second);
            choices->setItemData(index++, present, Qt::UserRole + 1);
            if (present) {
                names << entry.second;
                auto *item = new QListWidgetItem(NativeUi::icon("pencil"), entry.second, installed);
                item->setData(Qt::UserRole, entry.first);
                item->setToolTip("编辑" + entry.second);
            }
        }
        choices->setCurrentIndex(0);
        enable->setEnabled(false);
        enable->setText("添加");
        summary(modules, names.join(" · "));
        fitList(installed);
    }

    void updateActions(const Obj &project, const QHash<QString, QString> &names)
    {
        const auto subject = ModAdvanced::motionOverview(project, currentId);
        const auto animation = subject["animation"].toObject();
        QHash<QString, QString> hinges;
        for (const auto &v : animation["tracks"].toArray()) {
            const auto track = v.toObject();
            hinges.insert(track["componentId"].toString(), track["hingeType"].toString());
        }
        steps->clear();
        int phase = 0;
        for (const auto &v : animation["sequence"].toObject()["steps"].toArray()) {
            const auto step = v.toObject();
            const auto id = step["componentId"].toString();
            const auto order = step["withPrevious"].toBool() ? QString("   ↳") : QString::number(++phase);
            const auto text = order + "  " + names.value(id) + "\n    " + motionDetail(step, hinges.value(id));
            auto *item = new QListWidgetItem(text, steps);
            item->setToolTip(text);
        }
        summary(actions, steps->count() ? QString("%1 · %2 个动作").arg(subject["name"].toString()).arg(steps->count())
                                        : subject["name"].toString());
        fitList(steps);
        preview->setEnabled(steps->count() > 0);
    }

    void refresh()
    {
        const auto project = editor->project();
        const auto id = editor->selectedComponentIds().value(0);
        const bool selected = !id.isEmpty() || editor->selectedPartIndex() >= 0;
        // Ignore canvas-only changes, especially while dragging geometry in large projects.
        const Obj state{{"components", project["components"]}, {"animation", project["animation"]},
                        {"recoveryCable", project["recoveryCable"]}, {"selected", selected}};
        if (id == currentId && last == state)
            return;
        last = state;
        currentId = id;
        Obj component;
        QHash<QString, QString> names;
        for (const auto &v : project["components"].toArray()) {
            const auto c = v.toObject();
            const auto key = c["id"].toString();
            names.insert(key, c["name"].toString());
            if (key == id)
                component = c;
        }
        for (auto *box : {connections, modules, actions})
            box->setEnabled(selected);
        updateConnections(component["attachments"].toObject(), selected);
        updateModules(component["gameModules"].toObject());
        updateActions(project, names);
        const auto cfg = project["recoveryCable"].toObject();
        const auto tuning = cfg["tuning"].toObject();
        const bool ready = names.contains(cfg["shipComponentId"].toString());
        summary(recovery, ready ? "弹性拦阻索" : "未配置");
        cable->setVisible(ready);
        cable->setText(QString("抓钩   %1\n伸长上限   %2 m\n捕获限速   %3 m/s")
                           .arg(names.value(cfg["hookComponentId"].toString(), "未设置"))
                           .arg(tuning["maxExtension"].toDouble(4)).arg(tuning["maxSpeed"].toDouble(10)));
    }

public:
    RightPanels(NativePartEditor *owner, QToolBar *toolbar, QVBoxLayout *layout)
        : QObject(owner), editor(owner), tools(toolbar)
    {
        auto section = [layout](int index, const QString &name, const QString &title) {
            auto *box = new QGroupBox(title);
            box->setObjectName(name);
            auto *body = new QVBoxLayout(box);
            body->setContentsMargins(8, 8, 8, 8);
            body->setSpacing(5);
            layout->insertWidget(index, box);
            return box;
        };
        connections = section(1, "assemblyConnectionsSection", "装配连接");
        auto *pick = row(connections);
        button(pick, "modPickSnap", "添加吸附点");
        button(pick, "modPickEdge", "选择连接边");
        attachmentList = list(connections, "inspectorAttachmentList");
        connect(attachmentList, &QListWidget::itemActivated, this, [this] { trigger("modAdvanced1"); });
        button(row(connections), "modAdvanced1", "编辑吸附点与连接边", "pencil");

        modules = section(2, "gameModulesSection", "游戏功能");
        auto *select = row(modules);
        choices = new QComboBox;
        choices->setObjectName("inspectorModule");
        choices->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
        choices->addItem("选择功能模块");
        for (const auto &entry : ModAdvanced::moduleChoices())
            choices->addItem(entry.second, entry.first);
        select->addWidget(choices, 1);
        enable = new QPushButton("添加");
        enable->setIcon(NativeUi::icon("plus"));
        enable->setIconSize(QSize(14, 14));
        enable->setObjectName("inspectorAddModule");
        select->addWidget(enable);
        connect(choices, &QComboBox::currentIndexChanged, this, [this](int index) {
            enable->setEnabled(index > 0);
            const bool present = choices->currentData(Qt::UserRole + 1).toBool();
            enable->setText(present ? "编辑" : "添加");
            enable->setIcon(NativeUi::icon(present ? "pencil" : "plus"));
        });
        connect(enable, &QPushButton::clicked, this, [this] { trigger("modModule_" + choices->currentData().toString()); });
        installed = list(modules, "inspectorModuleList");
        connect(installed, &QListWidget::currentItemChanged, this, [this](QListWidgetItem *item) {
            if (item)
                choices->setCurrentIndex(choices->findData(item->data(Qt::UserRole)));
        });
        connect(installed, &QListWidget::itemActivated, this, [this](QListWidgetItem *item) {
            trigger("modModule_" + item->data(Qt::UserRole).toString());
        });

        actions = section(3, "actionsSection", "动作组");
        auto *motion = row(actions);
        button(motion, "modAddStep", "添加动作", "plus");
        preview = button(motion, "modPreviewGroup", "预览整组");
        steps = list(actions, "inspectorStepList");
        connect(steps, &QListWidget::itemActivated, this, [this] { trigger("modAdvanced3"); });
        auto *edit = row(actions);
        button(edit, "modAdvanced2", "铰链与轨道");
        button(edit, "modAdvanced3", "编辑步骤");

        recovery = section(4, "recoverySection", "回收系统");
        cable = new QLabel;
        cable->setTextFormat(Qt::PlainText);
        cable->setWordWrap(true);
        recovery->layout()->addWidget(cable);
        button(row(recovery), "modAdvanced4", "配置回收装置", "sliders");
        connect(editor, &NativePartEditor::projectChanged, this, &RightPanels::refresh);
        connect(editor, &NativePartEditor::selectionChanged, this, &RightPanels::refresh);
        refresh();
    }
};
} // namespace

void installRightPanels(NativePartEditor *editor, QToolBar *tools)
{
    auto *inspector = editor->findChild<QWidget *>("partInspector");
    if (auto *layout = inspector ? qobject_cast<QVBoxLayout *>(inspector->layout()) : nullptr)
        new RightPanels(editor, tools, layout);
}
