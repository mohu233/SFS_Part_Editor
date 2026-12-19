#include "adbblueprint.h"
#include "nativeblueprinteditor.h"
#include "nativeextras.h"
#include "nativeparteditor.h"
#include <QAction>
#include <QApplication>
#include <QComboBox>
#include <QDialog>
#include <QDockWidget>
#include <QGroupBox>
#include <QLabel>
#include <QMainWindow>
#include <QPushButton>
#include <QSplitter>
#include <QTabWidget>
#include <QToolBar>
#include <QTreeWidget>
#include <QtTest>

namespace {
using Obj = QJsonObject;
using Arr = QJsonArray;
Obj installed;
QByteArray packBytes;
} // namespace
void queryAdbDevices(QObject *context, AdbBlueprintReply done)
{
    const Arr devices{
        Obj{{"serial", "blocked"}, {"state", "unauthorized"}},
        Obj{{"serial", "test-device"}, {"model", "test"}, {"state", "device"}, {"transport", "usb"}}};
    QTimer::singleShot(0, context, [done, devices] { done({{"ok", true}, {"devices", devices}}); });
}
void installAdbBlueprint(QObject *context, const Obj &payload, AdbBlueprintReply done)
{
    installed = payload;
    QTimer::singleShot(0, context,
                       [done] { done({{"ok", true}, {"message", "成功"}, {"path", "fake/Blueprint.txt"}}); });
}
void installAdbPack(QObject *context, const QString &serial, const QString &path, const QString &name,
                    AdbBlueprintReply done)
{
    QFile f(path);
    if (f.open(QIODevice::ReadOnly))
        packBytes = f.readAll();
    installed = {{"serial", serial}, {"name", name}};
    QTimer::singleShot(0, context,
                       [done] { done({{"ok", true}, {"message", "成功"}, {"path", "fake/Android.pack"}}); });
}
class IntegrationTest : public QObject {
    Q_OBJECT
  private slots:
    void initTestCase()
    {
        QStandardPaths::setTestModeEnabled(true);
        configureNativeAppearance();
    }
    void resourceBoundary()
    {
        QDirIterator all(":/sfs-editor", QDir::Files, QDirIterator::Subdirectories);
        int count = 0;
        while (all.hasNext()) {
            const QString file = all.next();
            const QString suffix = QFileInfo(file).suffix().toLower();
            QVERIFY2(QStringList({"png", "ico", "json"}).contains(suffix), qPrintable(file));
            ++count;
        }
        QVERIFY(count > 30);
        for (auto name : {"blueprint-skins.json", "blueprint-connections.json", "catalog.json",
                          "assets/engine-flames/valiant.png"})
            QVERIFY(QFile::exists(QString(":/sfs-editor/") + name));
    }
    void switchAndDiagnose()
    {
        QMainWindow window;
        auto *tabs = new QTabWidget;
        auto *mod = new NativePartEditor;
        auto *bp = new NativeBlueprintEditor;
        tabs->addTab(mod, "MOD");
        tabs->addTab(bp, "BP");
        window.setCentralWidget(tabs);
        installNativeTools(&window, tabs, mod, bp);
        window.resize(1440, 900);
        window.show();
        auto *modBar = window.findChild<QToolBar *>("modTools");
        auto *bpBar = window.findChild<QToolBar *>("blueprintTools");
        QVERIFY(modBar && bpBar);
        QVERIFY(modBar->isVisible());
        QVERIFY(!bpBar->isVisible());
        auto *dock = window.findChild<QDockWidget *>("modConnectionDock");
        QVERIFY(dock);
        QFile samples(QFINDTESTDATA("reference/native-pack.json"));
        QVERIFY(samples.open(QIODevice::ReadOnly));
        const auto group = QJsonDocument::fromJson(samples.readAll()).array().at(1)["project"].toObject();
        QString why;
        QVERIFY2(mod->applyExternalProject(group, "测试装配", &why), qPrintable(why));
        const auto before = mod->project();
        const auto boxes = mod->findChildren<QGroupBox *>();
        QVERIFY(boxes.size() >= 4);
        for (auto *box : boxes) {
            QVERIFY(box->isCheckable());
            box->setChecked(false);
            QCoreApplication::processEvents();
            QVERIFY(box->maximumHeight() < 100);
            box->setChecked(true);
            QCOMPARE(box->maximumHeight(), QWIDGETSIZE_MAX);
        }
        auto *splitter = mod->findChild<QSplitter *>();
        QCoreApplication::processEvents();
        QTRY_VERIFY(mod->findChild<QWidget *>("decalLayers")->height() > 20);
        QVERIFY(splitter);
        QCOMPARE(splitter->count(), 3);
        QCOMPARE(before, mod->project());
        dock->toggleViewAction()->trigger();
        QTRY_VERIFY(dock->isVisible());
        auto *a = dock->findChild<QComboBox *>("connectionSource");
        auto *b = dock->findChild<QComboBox *>("connectionTarget");
        QVERIFY(a && b && a->count() >= 3 && a->count() == b->count());
        a->setCurrentIndex(1);
        b->setCurrentIndex(2);
        auto *swap = dock->findChild<QPushButton *>("connectionSwap");
        QVERIFY(swap && swap->isEnabled());
        swap->click();
        QCOMPARE(a->currentIndex(), 2);
        QCOMPARE(b->currentIndex(), 1);
        if (qEnvironmentVariableIsSet("SFS_CAPTURE_TEST_UI"))
            QVERIFY(window.grab().save("mod-workspace.png"));
        QCOMPARE(mod->project(), before);
        bool reached = false;
        QTimer::singleShot(5, &window, [&] {
            auto *d = qobject_cast<QDialog *>(QApplication::activeModalWidget());
            if (!d)
                return;
            auto *combo = d->findChild<QComboBox *>("packScope");
            reached = combo && combo->count() >= 3;
            d->reject();
        });
        auto *pack = window.findChild<QAction *>("exportPack");
        QVERIFY(pack);
        pack->trigger();
        QVERIFY(reached);
        QCOMPARE(mod->project(), before);
        tabs->setCurrentWidget(bp);
        QVERIFY(!modBar->isVisible());
        QVERIFY(bpBar->isVisible());
        QVERIFY(!dock->isVisible());
        QVERIFY2(bp->openBlueprint(QFINDTESTDATA("reference/blueprint/Blueprint.txt"), {}, &why),
                 qPrintable(why));
        bp->focusParts({0, 1});
        auto *bd = window.findChild<QDockWidget *>("blueprintConnectionDock");
        QVERIFY(bd);
        bd->toggleViewAction()->trigger();
        auto *tree = bd->findChild<QTreeWidget *>("blueprintConnectionResults");
        QVERIFY(tree);
        QTRY_COMPARE(tree->topLevelItemCount(), 1);
        if (qEnvironmentVariableIsSet("SFS_CAPTURE_TEST_UI"))
            QVERIFY(window.grab().save("blueprint-workspace.png"));
        const auto row = tree->topLevelItem(0)->data(0, Qt::UserRole).toJsonObject();
        QCOMPARE(row["first"].toInt(), 0);
        QCOMPARE(row["second"].toInt(), 1);
        tabs->setCurrentWidget(mod);
        QVERIFY(!bd->isVisible());
        QCOMPARE(mod->project(), before);
    }
    void deviceDialogs_data()
    {
        QTest::addColumn<bool>("pack");
        QTest::newRow("blueprint") << false;
        QTest::newRow("pack") << true;
    }
    void deviceDialogs()
    {
        QFETCH(bool, pack);
        if (pack &&
            !QFileInfo::exists(QCoreApplication::applicationDirPath() + "/SFS-Solar-Pack-Exporter.exe"))
            QSKIP("Build the Android exporter first");
        installed = {};
        packBytes.clear();
        QMainWindow window;
        auto *tabs = new QTabWidget;
        auto *mod = new NativePartEditor;
        auto *bp = new NativeBlueprintEditor;
        tabs->addTab(mod, "MOD");
        tabs->addTab(bp, "BP");
        window.setCentralWidget(tabs);
        installNativeTools(&window, tabs, mod, bp);
        window.show();
        QString why;
        if (pack)
            QVERIFY2(mod->openProject(QFINDTESTDATA("reference/mod/legacy-v2.sfs-texture.json"), &why),
                     qPrintable(why));
        else {
            tabs->setCurrentWidget(bp);
            QVERIFY2(bp->openBlueprint(QFINDTESTDATA("reference/blueprint/Blueprint.txt"), {}, &why),
                     qPrintable(why));
        }
        bool clicked = false, success = false, valid = false;
        QElapsedTimer elapsed;
        elapsed.start();
        QTimer timer;
        connect(&timer, &QTimer::timeout, &window, [&] {
            auto *dialog = window.findChild<QDialog *>("androidTransfer");
            if (!dialog)
                return;
            if (elapsed.elapsed() > 90000) {
                dialog->done(0);
                return;
            }
            auto *devices = dialog->findChild<QTreeWidget *>("androidDevices");
            auto *apply = dialog->findChild<QPushButton *>("androidApply");
            if (!apply || !devices || devices->topLevelItemCount() != 2)
                return;
            if (!clicked) {
                valid = !apply->isEnabled() && devices->topLevelItem(0)->isDisabled() &&
                        !devices->topLevelItem(1)->isDisabled();
                devices->setCurrentItem(devices->topLevelItem(1));
                clicked = true;
                apply->click();
                valid = valid && !apply->isEnabled() && !devices->isEnabled();
                return;
            }
            if (!apply->isEnabled())
                return;
            success = dialog->findChild<QLabel *>("androidStatus")->text().contains("成功");
            dialog->reject();
        });
        timer.start(15);
        auto *action = window.findChild<QAction *>(pack ? "installPack" : "installBlueprint");
        QVERIFY(action);
        action->trigger();
        timer.stop();
        QVERIFY(valid);
        QVERIFY(clicked);
        QVERIFY(success);
        QCOMPARE(installed.value("serial").toString(), QString("test-device"));
        if (pack) {
            QVERIFY(installed.value("name").toString().endsWith("-Android.pack"));
            QVERIFY(QJsonDocument::fromJson(packBytes).object().value("AndroidBuild").isString());
        } else {
            const auto original = bp->devicePayload(&why);
            QVERIFY2(!original.isEmpty(), qPrintable(why));
            QCOMPARE(installed.value("blueprint"), original["blueprint"]);
            QCOMPARE(installed.value("version"), original["version"]);
            QVERIFY(installed.value("blueprint").toString().contains("9007199254740993"));
        }
    }
};
QTEST_MAIN(IntegrationTest)
#include "nativeintegration_test.moc"
