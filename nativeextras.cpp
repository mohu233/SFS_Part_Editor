#include "nativeextras.h"
#include "adbblueprint.h"
#include "blueprintcatalog.h"
#include "modadvanced.h"
#include "nativeblueprinteditor.h"
#include "nativeconnections.h"
#include "nativepack.h"
#include "nativeparteditor.h"
#include "nativerightpanels.h"
#include "referenceassistant.h"
#include "nativeui.h"
#include <QTabBar>
#include "nativepartrenderer.h"
#include <QAction>
#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QDockWidget>
#include <QFileDialog>
#include <QFormLayout>
#include <QGroupBox>
#include <QHeaderView>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLabel>
#include <QMainWindow>
#include <QMenu>
#include <QMessageBox>
#include <QPushButton>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSettings>
#include <QSignalBlocker>
#include <QSplitter>
#include <QStandardPaths>
#include <QStatusBar>
#include <QTabWidget>
#include <QTimer>
#include <QToolBar>
#include <QToolButton>
#include <QTreeWidget>
#include <QVBoxLayout>
#include <functional>

namespace {
using Obj = QJsonObject;
using Arr = QJsonArray;
QString metricText(const Obj &result)
{
    const auto m = result["metrics"].toObject();
    QStringList fields;
    for (auto key : {"gap", "angle", "overlap", "snapDistance"}) {
        const auto value = m[key];
        if (!value.isDouble())
            continue;
        const QString k = key;
        const QString label = k == "gap"       ? "间隙"
                              : k == "angle"   ? "角差"
                              : k == "overlap" ? "重合"
                                               : "吸附点距离";
        fields << QString("%1 %2%3").arg(label, QString::number(value.toDouble(), 'f', 4),
                                         k == "angle" ? "°" : " m");
    }
    return fields.join("   ·   ");
}
QLabel *description(const QString &s)
{
    auto *label = new QLabel(s);
    label->setTextFormat(Qt::PlainText);
    label->setWordWrap(true);
    label->setTextInteractionFlags(Qt::TextSelectableByMouse);
    return label;
}
QString selectedOwner(NativePartEditor *editor)
{
    const auto p = editor->project();
    const int index = editor->selectedPartIndex();
    if (index < 0 || index >= p["parts"].toArray().size())
        return {};
    for (auto c : p["components"].toArray())
        if (c.toObject()["memberIds"].toArray().contains(p["parts"][index]["id"]))
            return c.toObject()["id"].toString();
    return {};
}

void blueprintDock(QMainWindow *window, QTabWidget *tabs, NativeBlueprintEditor *bp, QToolBar *bar)
{
    auto *dock = new QDockWidget("蓝图连接诊断", window);
    dock->setObjectName("blueprintConnectionDock");
    dock->setAllowedAreas(Qt::LeftDockWidgetArea | Qt::RightDockWidgetArea);
    auto *content = new QWidget;
    auto *layout = new QVBoxLayout(content);
    auto *summary = description({});
    layout->addWidget(summary);
    auto *tree = new QTreeWidget;
    tree->setObjectName("blueprintConnectionResults");
    tree->setHeaderLabels({"零件对", "连接状态"});
    tree->setRootIsDecorated(false);
    tree->header()->setSectionResizeMode(0, QHeaderView::Stretch);
    tree->setMinimumWidth(315);
    layout->addWidget(tree, 1);
    auto *details = description({});
    layout->addWidget(details);
    auto *overlay = new QCheckBox("在画布上显示诊断结果");
    overlay->setChecked(true);
    layout->addWidget(overlay);
    auto *focus = new QPushButton("选中这两个零件");
    layout->addWidget(focus);
    layout->addWidget(
        description("连接边要求间隙 ≤ 0.05 m，夹角 ≤ 5°，投影重合 ≥ 0.05 m。旧版吸附距离参考 0.75 m。"));
    dock->setWidget(content);
    window->addDockWidget(Qt::RightDockWidgetArea, dock);
    dock->hide();
    auto *action = dock->toggleViewAction();
    action->setObjectName("blueprintConnectionCheck");
    bar->addAction(action);
    auto *timer = new QTimer(dock);
    timer->setSingleShot(true);
    timer->setInterval(40);
    auto schedule = [=] {
        if (dock->isVisible())
            timer->start();
    };
    QObject::connect(bp, &NativeBlueprintEditor::blueprintChanged, dock, schedule);
    QObject::connect(bp, &NativeBlueprintEditor::selectionChanged, dock, schedule);
    QObject::connect(dock, &QDockWidget::visibilityChanged, bp, [=](bool on) {
        if (on)
            schedule();
        else {
            timer->stop();
            bp->setConnectionOverlay({});
        }
    });
    QObject::connect(tabs, &QTabWidget::currentChanged, dock, [=] {
        if (tabs->currentWidget() != bp)
            dock->hide();
    });
    QObject::connect(tree, &QTreeWidget::currentItemChanged, bp, [=](QTreeWidgetItem *item) {
        const Obj row = item ? item->data(0, Qt::UserRole).toJsonObject() : Obj{};
        overlay->setEnabled(item != nullptr);
        bp->setConnectionOverlay(overlay->isChecked() ? row["overlays"].toObject() : Obj{});
        details->setText(row["message"].toString() + "\n" + metricText(row));
        focus->setEnabled(item != nullptr);
    });
    QObject::connect(overlay, &QCheckBox::toggled, bp, [=](bool on) {
        const auto row =
            tree->currentItem() ? tree->currentItem()->data(0, Qt::UserRole).toJsonObject() : Obj{};
        bp->setConnectionOverlay(on ? row["overlays"].toObject() : Obj{});
    });
    QObject::connect(focus, &QPushButton::clicked, bp, [=] {
        if (!tree->currentItem() || timer->isActive())
            return;
        const auto r = tree->currentItem()->data(0, Qt::UserRole).toJsonObject();
        bp->focusParts({r["first"].toInt(), r["second"].toInt()});
    });
    QObject::connect(timer, &QTimer::timeout, bp, [=] {
        const auto parts = bp->blueprint()["parts"].toArray();
        const auto ids = bp->selectedPartIndices();
        const auto report = NativeConnections::diagnoseBlueprint(parts, ids);
        QString text = ids.size() == 1 ? "所选零件与附近零件"
                       : ids.isEmpty() ? "全部零件"
                                       : QString("所选 %1 件").arg(ids.size());
        const auto groups = report["groups"].toArray();
        if (groups.size() > 1)
            text += QString(" · %1 组独立零件").arg(groups.size());
        if (!report["unknownIndices"].toArray().isEmpty())
            text += QString(" · %1 件连接数据不完整").arg(report["unknownIndices"].toArray().size());
        if (report["truncated"].toBool())
            text += "\n已达显示或扫描上限，可选两件直接比较。";
        if (report["pairs"].toArray().isEmpty())
            text += parts.size() < 2 ? "\n添加两个零件后即可检查。" : "\n未发现邻近零件，可选两件直接比较。";
        summary->setText(text);
        auto name = [&](int i) {
            const auto part = parts[i].toObject();
            return QString("#%1 %2").arg(i + 1).arg(
                BlueprintCatalog::entryFor(part)["label"].toString(part["n"].toString()));
        };
        const auto selected =
            tree->currentItem() ? tree->currentItem()->data(0, Qt::UserRole).toJsonObject() : Obj{};
        tree->clear();
        focus->setEnabled(false);
        QTreeWidgetItem *restore = nullptr;
        for (auto value : report["pairs"].toArray()) {
            const auto row = value.toObject();
            const QString label = name(row["first"].toInt()) + " / " + name(row["second"].toInt());
            const QString state = row["method"] == "surface"   ? "已对齐"
                                  : row["method"] == "overlap" ? "重叠可连接"
                                  : row["state"] == "unknown"  ? "待确认"
                                                               : "未对齐";
            auto *item = new QTreeWidgetItem(tree, {label, state});
            item->setData(0, Qt::UserRole, row);
            item->setToolTip(0, label + "\n" + row["message"].toString());
            if (selected["first"] == row["first"] && selected["second"] == row["second"])
                restore = item;
        }
        tree->setCurrentItem(restore ? restore : tree->topLevelItem(0));
    });
}

QAction *assemblyDock(QMainWindow *window, QTabWidget *tabs, NativePartEditor *editor)
{
    auto *dock = new QDockWidget("装配连接诊断", window);
    dock->setObjectName("modConnectionDock");
    dock->setAllowedAreas(Qt::LeftDockWidgetArea | Qt::RightDockWidgetArea);
    auto *panel = new QWidget;
    auto *layout = new QFormLayout(panel);
    auto *first = new QComboBox;
    auto *second = new QComboBox;
    first->setObjectName("connectionSource");
    second->setObjectName("connectionTarget");
    for (auto *combo : {first, second}) {
        combo->setMinimumContentsLength(15);
        combo->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    }
    layout->addRow("零件 A", first);
    layout->addRow("零件 B", second);
    auto *use = new QPushButton("使用当前选区");
    auto *swap = new QPushButton("交换 A / B");
    swap->setObjectName("connectionSwap");
    layout->addRow(use, swap);
    auto *overlay = new QCheckBox("在画布上显示诊断结果");
    overlay->setChecked(true);
    layout->addRow(overlay);
    auto *report = description({}), *snap = description({}), *edges = description({}),
         *collision = description({});
    report->setObjectName("connectionSummary");
    layout->addRow(report);
    layout->addRow("吸附点", snap);
    layout->addRow("连接边", edges);
    layout->addRow("碰撞体", collision);
    layout->addRow(
        description("连接边要求间隙 ≤ 0.05 m，夹角 ≤ 5°，投影重合 ≥ 0.05 m。旧版吸附距离参考 0.75 m。"));
    panel->setMinimumWidth(300);
    dock->setWidget(panel);
    window->addDockWidget(Qt::RightDockWidgetArea, dock);
    dock->hide();
    auto *action = dock->toggleViewAction();
    action->setObjectName("modConnections");
    action->setIcon(NativeUi::icon("connect"));
    action->setText("连接诊断");
    auto compare = [=] {
        if (!dock->isVisible())
            return;
        const auto p = editor->project();
        Obj a, b;
        for (QJsonValue v : p["components"].toArray()) {
            if (v["id"] == first->currentData().toString())
                a = v.toObject();
            if (v["id"] == second->currentData().toString())
                b = v.toObject();
        }
        const auto r = NativeConnections::diagnoseAssembly(p, a, b);
        swap->setEnabled(!r.isEmpty());
        overlay->setEnabled(!r.isEmpty());
        editor->setConnectionOverlay(overlay->isChecked() ? r : Obj{});
        if (r.isEmpty()) {
            report->setText(first->count() < 3 ? "画布上至少需要两个可见的装配零件。"
                                               : "请选择两个不同的装配零件。");
            for (auto *label : {snap, edges, collision})
                label->setText("待检查");
            return;
        }
        const auto status = r["status"].toString();
        report->setText(status == "blocked"            ? "建造碰撞体重叠"
                        : status == "possible-overlap" ? "按外形估算可能重叠"
                        : status == "points-only"      ? "仅有吸附点可比较"
                        : status == "no-guides"        ? "请添加连接边或吸附点"
                        : status == "aligned"          ? "接触边已对齐（编辑器估算）"
                                                       : "接触边尚未对齐");
        const auto distance = r["metrics"]["snapDistance"];
        snap->setText(
            !distance.isDouble()
                ? "缺少成对吸附点"
                : QString("最近 %1 m · %2")
                      .arg(QString::number(distance.toDouble(), 'f', 4),
                           distance.toDouble() <= .75 + 1e-9 ? "在参考吸附范围内" : "超出参考吸附范围"));
        auto metrics = r["metrics"].toObject();
        metrics.remove("snapDistance");
        edges->setText(!metrics.value("gap").isDouble()
                           ? "缺少成对连接边"
                           : metricText({{"metrics", metrics}}) + "\n" +
                                 (status == "misaligned"
                                      ? r["message"].toString()
                                      : QString("可配对 %1 组").arg(r["compatibleCount"].toInt())));
        const auto test = r["collision"].toObject();
        collision->setText(r["disabled"].toBool() ? "至少一个零件已禁用建造碰撞体"
                           : test["overlap"].isNull()
                               ? "缺少可检查的碰撞轮廓"
                               : (test["approximate"].toBool() ? QString("按外形估算 · ") : QString()) +
                                     (test["overlap"].toBool() ? "轮廓重叠" : "轮廓分开或仅在边缘接触"));
    };
    auto selected = [=] {
        QStringList list;
        for (const QString &key : editor->selectedComponentIds())
            if (first->findData(key) > 0)
                list.append(key);
        return list;
    };
    auto refresh = [=](bool opening) {
        if (!dock->isVisible())
            return;
        const auto project = editor->project();
        const auto hidden = NativePartRenderer::hiddenComponentIds(project);
        QHash<QString, int> counts;
        for (QJsonValue v : project["components"].toArray())
            if (!hidden.contains(v["id"].toString()))
                ++counts[v["name"].toString()];
        const QSignalBlocker blockA(first), blockB(second);
        for (auto *combo : {first, second}) {
            const auto old = combo->currentData();
            combo->clear();
            combo->addItem("选择装配零件", QString());
            QHash<QString, int> index;
            for (QJsonValue v : project["components"].toArray()) {
                if (hidden.contains(v["id"].toString()))
                    continue;
                const QString name = v["name"].toString();
                combo->addItem(counts.value(name) > 1 ? name + QString(" (%1)").arg(++index[name]) : name,
                               v["id"]);
            }
            combo->setCurrentIndex(std::max(0, combo->findData(old)));
        }
        const auto choices = selected();
        if (opening && !first->currentIndex() && !second->currentIndex()) {
            if (!choices.isEmpty())
                first->setCurrentIndex(first->findData(choices[0]));
            if (choices.size() > 1)
                second->setCurrentIndex(second->findData(choices[1]));
        }
        use->setEnabled(choices.size() == 2);
        compare();
    };
    QObject::connect(use, &QPushButton::clicked, editor, [=] {
        auto keys = selected();
        if (keys.size() != 2)
            return;
        const QSignalBlocker block(first);
        first->setCurrentIndex(first->findData(keys[0]));
        second->setCurrentIndex(second->findData(keys[1]));
        compare();
    });
    QObject::connect(swap, &QPushButton::clicked, editor, [=] {
        const QSignalBlocker block(first);
        const int current = first->currentIndex();
        first->setCurrentIndex(second->currentIndex());
        second->setCurrentIndex(current);
    });
    for (auto *combo : {first, second})
        QObject::connect(combo, &QComboBox::currentIndexChanged, editor, compare);
    QObject::connect(overlay, &QCheckBox::toggled, editor, compare);
    QObject::connect(dock, &QDockWidget::visibilityChanged, editor, [=](bool on) {
        if (on)
            refresh(true);
        else
            editor->setConnectionOverlay({});
    });
    QObject::connect(editor, &NativePartEditor::projectChanged, dock, [=] { refresh(false); });
    QObject::connect(editor, &NativePartEditor::selectionChanged, dock, [=] {
        if (dock->isVisible())
            use->setEnabled(selected().size() == 2);
    });
    QObject::connect(tabs, &QTabWidget::currentChanged, dock, [=] {
        if (tabs->currentWidget() != editor)
            dock->hide();
    });
    return action;
}

// Keep collapsed panels and user widths separate from the undoable project.
void installPanelPreferences(NativePartEditor *editor)
{
    auto *settings = new QSettings(QSettings::IniFormat, QSettings::UserScope, "SFS",
                                   QCoreApplication::applicationName(), editor);
    settings->beginGroup("mod-workspace");
    for (const auto *name : {"partSplitter", "layersSplitter"}) {
        auto *splitter = editor->findChild<QSplitter *>(name);
        const auto key = "sizes/" + splitter->objectName();
        const auto state = settings->value(key).toByteArray();
        if (!state.isEmpty())
            splitter->restoreState(state);
        QObject::connect(splitter, &QSplitter::splitterMoved, settings,
                         [=] { settings->setValue(key, splitter->saveState()); });
    }
    const auto sections = editor->findChildren<QGroupBox *>();
    for (auto *section : sections) {
        if (!section->layout() || section->isCheckable())
            continue;
        NativeUi::installSection(section, settings);
    }
}

QString savePath(QWidget *parent, const QString &title, const QString &name, const QString &filter,
                 const QString &suffix)
{
    QFileDialog dialog(parent, title, {}, filter);
    dialog.setAcceptMode(QFileDialog::AcceptSave);
    dialog.setDefaultSuffix(suffix);
    dialog.selectFile(name);
    if (dialog.exec() != QDialog::Accepted)
        return {};
    return dialog.selectedFiles().value(0);
}
enum class SelectionExport { PartPng, ComponentPng, ComponentProject, ComponentJson };
void saveSelection(NativePartEditor *editor, SelectionExport mode)
{
    const bool json = mode == SelectionExport::ComponentJson;
    const bool project = mode == SelectionExport::ComponentProject || json;
    const bool part = mode == SelectionExport::PartPng;
    const auto selected = editor->selectedComponentIds();
    if (!part && (selected.size() > 1 || (!project && selected.isEmpty()))) {
        QMessageBox::information(editor, "导出选区", "请先选定一个装配零件。");
        return;
    }
    const Obj source = editor->project();
    const auto subject = part ? NativePack::partArtwork(source, editor->selectedPartIndex())
                              : NativePack::componentProject(source, selected.value(0), project);
    if (subject.isEmpty()) {
        QMessageBox::information(editor, "导出选区", "请先选定要导出的零件。");
        return;
    }
    QString name = subject["name"].toString().trimmed();
    name.replace(QRegularExpression(QStringLiteral("[\\\\/:*?\"<>|]")), "_");
    if (name.isEmpty())
        name = "SFS";
    QString error;
    QImage image;
    if (!project) {
        auto *density = editor->findChild<QComboBox *>("exportDensity");
        double actual = 0;
        image = NativePartRenderer::exportPng(subject, density ? density->currentData().toInt() : 112, &error,
                                              &actual);
        if (image.isNull()) {
            QMessageBox::warning(editor, "导出 PNG", error);
            return;
        }
        name += "-" + QString::number(actual) + "pxm";
    }
    const QString extension = json ? ".json" : project ? ".sfsproj" : ".png";
    QString path = savePath(editor, json ? "保存零件 JSON" : project ? "保存装配零件工程" : "导出选区 PNG",
                            name + extension, json ? "零件 JSON (*.json)" :
                            project ? "SFS 工程文件 (*.sfsproj);;旧版工程 (*.json)" : "PNG 图片 (*.png)",
                            extension.mid(1));
    if (path.isEmpty())
        return;
    QSaveFile output(path);
    const QByteArray bytes = project ? QJsonDocument(subject).toJson() : QByteArray{};
    if (!output.open(QIODevice::WriteOnly) ||
        (project ? output.write(bytes) != bytes.size() : !image.save(&output, "PNG")) || !output.commit())
        QMessageBox::warning(editor, "导出失败", output.errorString());
    else if (auto *window = qobject_cast<QMainWindow *>(editor->window()))
        window->statusBar()->showMessage("已导出 " + path, 6000);
}

class OperationDialog final : public QDialog {
  public:
    bool applying = false;
    using QDialog::QDialog;
    void reject() override
    {
        if (!applying)
            QDialog::reject();
    }
};

void saveAnimation(QWidget *parent, NativePartEditor *editor, const Obj &project, bool includeBody)
{
    auto *density = editor->findChild<QComboBox *>("exportDensity");
    QString error;
    const auto pack = NativePack::animationPack(project, density ? density->currentData().toInt() : 112,
                                                includeBody, &error);
    if (pack.isEmpty()) {
        QMessageBox::warning(parent, "动画导出失败", error);
        return;
    }
    QString name = project["name"].toString().trimmed().left(80);
    name.replace(QRegularExpression(QStringLiteral("[\\\\/:*?\"<>|]")), "_");
    const auto path =
        savePath(parent, "导出动画零件包", name + "-Android.pack", "SFS 零件包 (*.pack)", "pack");
    if (path.isEmpty())
        return;
    if (!path.endsWith(".pack", Qt::CaseInsensitive)) {
        QMessageBox::warning(parent, "无法导出", "请选择扩展名为 .pack 的文件。");
        return;
    }
    OperationDialog dialog(parent);
    dialog.setWindowTitle("动画导出");
    dialog.applying = true;
    auto *layout = new QVBoxLayout(&dialog);
    layout->addWidget(description("正在生成 Android 动画零件包…"));
    Obj result;
    QTimer::singleShot(0, &dialog, [&] {
        NativePack::write(&dialog, pack, path, {}, [&](const Obj &reply) {
            result = reply;
            dialog.applying = false;
            dialog.accept();
        });
    });
    dialog.exec();
    if (!result.value("ok").toBool())
        QMessageBox::warning(parent, "动画导出失败", result.value("message").toString());
    else
        QMessageBox::information(parent, "动画导出完成", result.value("message").toString());
}

void transfer(QMainWindow *window, NativePartEditor *editor, NativeBlueprintEditor *bp, bool device)
{
    const bool pack = editor != nullptr;
    OperationDialog dialog(window);
    dialog.setObjectName("androidTransfer");
    dialog.setWindowTitle(!pack ? "安装蓝图到手机" : device ? "安装 MOD 到手机" : "导出 Android 零件包");
    auto *layout = new QVBoxLayout(&dialog);
    auto *scope = new QComboBox;
    scope->setObjectName("packScope");
    scope->addItem("全部装配", QString());
    if (pack) {
        for (auto c : editor->project()["components"].toArray()) {
            const auto v = c.toObject();
            if (!v["memberIds"].toArray().isEmpty())
                scope->addItem(v["name"].toString(), v["id"]);
        }
        scope->setCurrentIndex(std::max(0, scope->findData(selectedOwner(editor))));
        layout->addWidget(scope);
    } else {
        delete scope;
        scope = nullptr;
    }
    auto *refresh = new QPushButton("刷新设备", &dialog);
    auto *devices = new QTreeWidget(&dialog);
    devices->setObjectName("androidDevices");
    devices->setHeaderLabels({"设备", "序列号", "连接", "状态"});
    devices->setRootIsDecorated(false);
    devices->header()->setSectionResizeMode(QHeaderView::ResizeToContents);
    if (device) {
        layout->addWidget(description("开启 USB 调试，用数据线连接电脑，并在手机上确认调试授权。"));
        layout->addWidget(refresh);
        layout->addWidget(devices);
    } else {
        refresh->hide();
        devices->hide();
    }
    auto *status = description(device ? QString() : QString("每个独立装配导出为一个游戏零件。"));
    status->setObjectName("androidStatus");
    status->setMinimumWidth(460);
    layout->addWidget(status);
    auto *buttons = new QHBoxLayout;
    auto *close = new QPushButton("关闭"), *apply = new QPushButton(!pack    ? "安装当前蓝图"
                                                                    : device ? "打包并安装"
                                                                             : "导出 .pack");
    apply->setObjectName("androidApply");
    buttons->addStretch();
    buttons->addWidget(close);
    buttons->addWidget(apply);
    layout->addLayout(buttons);
    QTimer timeout(&dialog);
    timeout.setSingleShot(true);
    int generation = 0;
    auto controls = [&] {
        const bool busy = timeout.isActive();
        devices->setEnabled(!busy);
        refresh->setEnabled(!busy);
        if (scope)
            scope->setEnabled(!busy);
        close->setEnabled(!dialog.applying);
        apply->setEnabled(!busy &&
                          (!device || (devices->currentItem() && devices->currentItem()->isSelected() &&
                                       !devices->currentItem()->isDisabled())));
    };
    QObject::connect(&timeout, &QTimer::timeout, &dialog, [&] {
        ++generation;
        status->setText(dialog.applying ? "等待操作超时，请先核对输出或设备内容，再决定是否重试。"
                                        : "等待设备检测超时，请检查连接。");
        dialog.applying = false;
        controls();
    });
    QObject::connect(devices, &QTreeWidget::itemSelectionChanged, &dialog, controls);
    QObject::connect(close, &QPushButton::clicked, &dialog, &QDialog::reject);
    QObject::connect(refresh, &QPushButton::clicked, &dialog, [&] {
        const QString previous = devices->currentItem() ? devices->currentItem()->text(1) : QString();
        const int request = ++generation;
        timeout.start(25000);
        status->setText("正在检测 Android 设备…");
        controls();
        queryAdbDevices(&dialog, [&, request, previous](const Obj &reply) {
            if (request != generation)
                return;
            timeout.stop();
            devices->clear();
            bool ready = false, auth = false;
            for (auto entry : reply["devices"].toArray()) {
                const auto v = entry.toObject();
                QString name;
                for (const auto key : {"model", "device", "product", "serial"})
                    if (!(name = v[key].toString()).isEmpty())
                        break;
                const auto serial = v["serial"].toString(), state = v["state"].toString(),
                           type = v["transport"].toString();
                if (serial.isEmpty())
                    continue;
                const QString text = state == "device"         ? "可安装"
                                     : state == "unauthorized" ? "未授权"
                                     : state == "offline"      ? "离线"
                                                               : state;
                auto *row = new QTreeWidgetItem(devices, {name, serial,
                                                          type == "network"    ? "网络"
                                                          : type == "emulator" ? "模拟器"
                                                                               : "USB",
                                                          text});
                row->setDisabled(state != "device");
                if (state == "device" && serial == previous)
                    devices->setCurrentItem(row);
                ready |= state == "device";
                auth |= state == "unauthorized";
            }
            status->setText(!reply["ok"].toBool() ? reply["message"].toString()
                            : ready               ? "请选择安装设备。"
                            : auth                ? "请解锁设备并确认 USB 调试授权，再刷新。"
                                                  : "没有可安装的设备，请检查连接。");
            controls();
        });
    });
    QObject::connect(apply, &QPushButton::clicked, &dialog, [&] {
        if (timeout.isActive())
            return;
        const QString serial = device && devices->currentItem() ? devices->currentItem()->text(1) : QString();
        if (device && serial.isEmpty())
            return;
        QString path, error;
        if (!device) {
            QString name =
                scope->currentIndex() > 0 ? scope->currentText() : editor->project()["name"].toString();
            name.replace(QRegularExpression(QStringLiteral("[\\\\/:*?\"<>|]")), "_");
            path = savePath(&dialog, "导出 SFS Android 零件包",
                            QStandardPaths::writableLocation(QStandardPaths::DownloadLocation) + "/" + name +
                                "-Android.pack",
                            "SFS 零件包 (*.pack)", "pack");
            if (path.isEmpty())
                return;
            if (!path.endsWith(".pack", Qt::CaseInsensitive)) {
                status->setText("请选择扩展名为 .pack 的文件。");
                return;
            }
        }
        const int request = ++generation;
        dialog.applying = true;
        timeout.start(pack ? 540000 : 120000);
        controls();
        status->setText(pack ? "正在准备零件贴图和动画…" : "正在安装蓝图…");
        status->repaint();
        auto done = [&, request](const Obj &response) {
            if (request != generation)
                return;
            timeout.stop();
            dialog.applying = false;
            QString message = response["message"].toString();
            window->statusBar()->showMessage(message, 7000);
            if (response["ok"].toBool() && device) {
                message +=
                    "\n" + response["path"].toString() + "\n" +
                    (pack ? "请重启游戏并在 MOD 列表启用零件包。" : "请重新进入建造界面，在蓝图菜单中加载。");
            }
            status->setText(message);
            controls();
            if (!device && response["ok"].toBool())
                dialog.accept();
        };
        if (pack) {
            auto *density = editor->findChild<QComboBox *>("exportDensity");
            const Obj payload =
                NativePack::build(editor->project(), density ? density->currentData().toInt() : 112,
                                  scope->currentData().toString(), &error);
            if (payload.isEmpty()) {
                done({{"message", error}});
                return;
            }
            status->setText("正在生成 Android 零件包…");
            NativePack::write(&dialog, payload, path, serial, done);
        } else {
            Obj payload = bp->devicePayload(&error);
            if (payload.isEmpty()) {
                done({{"message", error}});
                return;
            }
            payload["serial"] = serial;
            installAdbBlueprint(&dialog, payload, done);
        }
    });
    dialog.resize(550, device ? 410 : 180);
    controls();
    if (device)
        refresh->click();
    dialog.exec();
    // The child views may emit selection changes while QDialog destroys them.
    QObject::disconnect(devices, nullptr, &dialog, nullptr);
}
} // namespace

void configureNativeAppearance()
{
    QApplication::setStyle("Fusion");
    QPalette palette;
    const QColor text("#e2eef8"), muted("#829bb0"), accent("#85d3f6");
    palette.setColor(QPalette::Window, QColor("#101d2a"));
    palette.setColor(QPalette::Base, QColor("#0e1c2a"));
    palette.setColor(QPalette::AlternateBase, QColor("#142538"));
    palette.setColor(QPalette::Button, QColor("#1b3045"));
    palette.setColor(QPalette::Light, QColor("#36536d"));
    palette.setColor(QPalette::Mid, QColor("#2a4257"));
    palette.setColor(QPalette::Dark, QColor("#0a1824"));
    palette.setColor(QPalette::ToolTipBase, QColor("#172e42"));
    palette.setColor(QPalette::ToolTipText, text);
    palette.setColor(QPalette::Link, accent);
    palette.setColor(QPalette::Highlight, QColor("#245375"));
    palette.setColor(QPalette::HighlightedText, QColor("#f3fbff"));
    palette.setColor(QPalette::PlaceholderText, muted);
    for (auto role : {QPalette::ButtonText, QPalette::Text, QPalette::WindowText}) {
        palette.setColor(role, text);
        palette.setColor(QPalette::Disabled, role, muted);
    }
    QApplication::setPalette(palette);
}

void installNativeTools(QMainWindow *window, QTabWidget *tabs, NativePartEditor *mod,
                        NativeBlueprintEditor *bp)
{
    window->setStyleSheet(QStringLiteral(R"(
        QMainWindow::separator { background:#28435b; width:4px; height:4px; }
        QToolBar { background:#0e1a27; border:0; border-bottom:1px solid #243b50; spacing:4px; padding:5px 9px; }
        QToolBar QToolButton { color:#dfecf7; border:1px solid transparent; border-radius:4px; padding:5px 10px; }
        QToolBar QToolButton:hover { background:#1e3a50; }
        QToolBar QToolButton:checked { background:#244962; border-color:#457793; color:#c0eeff; }
        QToolBar QToolButton::menu-indicator { subcontrol-position:right center; }
        QDockWidget { color:#d9edfa; }
        QDockWidget::title { background:#182b3f; padding:8px; }
        QDockWidget QLabel { color:#c2d8e8; }
        QDockWidget QTreeWidget::item { padding:4px; }
        QDockWidget QPushButton, QDockWidget QComboBox { padding:5px; }
        QTabBar::tab { background:#132438; padding:7px 14px; color:#b4ccde; border-bottom:2px solid transparent; }
        QTabBar::tab:selected { background:#1d384f; color:#f0f9ff; border-bottom-color:#7bd0f6; }
        QTabBar::tab:hover:!selected { background:#193148; }
        QTabWidget::pane { border:0; }
    )"));
    tabs->tabBar()->hide();
    auto *project = qobject_cast<QHBoxLayout *>(mod->findChild<QFrame *>("projectBar")->layout());
    project->insertWidget(0, NativeUi::identity(tabs));
    auto *line = new QFrame;
    line->setProperty("separator", true);
    line->setFixedSize(1, 28);
    project->insertWidget(1, line);
    project->insertSpacing(2, 12);
    auto *savePart = new QPushButton(NativeUi::icon("save"), "保存零件 JSON");
    savePart->setObjectName("saveComponentJson");
    project->insertWidget(project->indexOf(mod->findChild<QPushButton *>("saveProject")), savePart);
    QObject::connect(savePart, &QPushButton::clicked, mod, [mod] {
        saveSelection(mod, SelectionExport::ComponentJson);
    });

    auto *tools = new QToolBar("MOD 工具", mod);
    tools->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
    tools->setIconSize({16, 16});
    tools->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    project->insertWidget(project->indexOf(mod->findChild<QPushButton *>("newProject")), tools);
    auto *blue = window->addToolBar("蓝图工具");
    tools->setObjectName("modTools");
    blue->setObjectName("blueprintTools");
    for (auto *bar : {tools, blue})
        bar->setMovable(false);
    blue->addWidget(NativeUi::identity(tabs));
    installModAdvanced(mod, tools, [mod](QWidget *parent, const Obj &project, bool includeBody) {
        saveAnimation(parent, mod, project, includeBody);
    });
    installRightPanels(mod, tools);
    installReferenceAssistant(mod);
    installPanelPreferences(mod);
    // Keep one set of commands for the toolbar, assembly tree and inspector.
    const auto command = [tools](int index) {
        return tools->findChild<QAction *>("modAdvanced" + QString::number(index));
    };
    for (auto *action : tools->actions())
        tools->removeAction(action);
    QObject::connect(mod->findChild<QToolButton *>("componentModules"), &QToolButton::clicked, command(0), &QAction::trigger);
    QObject::connect(mod->findChild<QToolButton *>("componentEdges"), &QToolButton::clicked, command(1), &QAction::trigger);
    auto *guide = qobject_cast<QHBoxLayout *>(mod->findChild<QFrame *>("guideTools")->layout());
    const auto addCommand = [guide](QAction *action, int index) {
        auto *button = new QToolButton;
        button->setObjectName(action->objectName() + "Button");
        button->setDefaultAction(action);
        button->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
        guide->insertWidget(index, button);
    };
    addCommand(assemblyDock(window, tabs, mod), 1);
    command(3)->setIcon(NativeUi::icon("layers"));
    addCommand(command(3), -1);
    auto *edit = mod->findChild<QToolButton *>("editCommands");
    edit->setIcon(NativeUi::icon("more"));
    edit->menu()->addSeparator();
    edit->menu()->addAction(command(2));
    edit->menu()->addAction(command(4));

    tools->addAction(NativeUi::icon("export"), "导出 .pack", mod, [=] { transfer(window, mod, nullptr, false); })
        ->setObjectName("exportPack");
    auto *selection = new QToolButton(tools);
    selection->setObjectName("saveSelection");
    selection->setPopupMode(QToolButton::InstantPopup);
    selection->setText("导出选区与安装 MOD");
    selection->setToolTip(selection->text());
    selection->setIcon(NativeUi::icon("chevron"));
    selection->setFixedWidth(22);
    auto *menu = new QMenu(selection);
    selection->setMenu(menu);
    menu->addAction("单个图形 PNG…", mod, [=] { saveSelection(mod, SelectionExport::PartPng); });
    menu->addAction("装配零件 PNG…", mod, [=] { saveSelection(mod, SelectionExport::ComponentPng); });
    menu->addAction("装配零件工程…", mod, [=] { saveSelection(mod, SelectionExport::ComponentProject); });
    menu->addSeparator();
    menu->addAction("安装 MOD 到手机", mod, [=] { transfer(window, mod, nullptr, true); })
        ->setObjectName("installPack");
    tools->addWidget(selection);
    blueprintDock(window, tabs, bp, blue);
    blue->addAction("安装蓝图到手机", bp, [=] { transfer(window, nullptr, bp, true); })
        ->setObjectName("installBlueprint");
    auto change = [=] {
        tools->setVisible(tabs->currentWidget() == mod);
        blue->setVisible(tabs->currentWidget() == bp);
    };
    QObject::connect(tabs, &QTabWidget::currentChanged, window, change);
    change();
}
