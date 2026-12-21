#include "adbblueprint.h"
#include "nativeblueprinteditor.h"
#include "nativeextras.h"
#include "nativeparteditor.h"
#include "nativepartproject.h"
#include "referenceassistant.h"
#include "referencegeometry_test.h"
#include "referencescan.h"
#include "referencesession.h"
#include <QCheckBox>
#include <QPainter>
#include <QLocalSocket>
#include <QClipboard>
#include <QAction>
#include <QApplication>
#include <QComboBox>
#include <QDialog>
#include <QDockWidget>
#include <QGroupBox>
#include <QLabel>
#include <QMainWindow>
#include <QPushButton>
#include <QScrollArea>
#include <QScrollBar>
#include <QSplitter>
#include <QToolButton>
#include <QListWidget>
#include <QLineEdit>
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
    void referenceGeometry() { testReferenceGeometry(); }

    void referenceSession()
    {
        const auto send = [](const Obj &pair, Obj message) {
            message["token"] = pair["token"];
            QLocalSocket socket;
            QEventLoop loop;
            QObject::connect(&socket, &QLocalSocket::readyRead, &loop, [&] {
                if (socket.canReadLine())
                    loop.quit();
            });
            QObject::connect(&socket, &QLocalSocket::connected, &loop, [&] {
                socket.write(QJsonDocument(message).toJson(QJsonDocument::Compact) + '\n');
            });
            QTimer::singleShot(3000, &loop, &QEventLoop::quit);
            socket.connectToServer(pair["pipe"].toString());
            if (!socket.canReadLine())
                loop.exec();
            return QJsonDocument::fromJson(socket.readAll()).object();
        };
        QImage image(256,256,QImage::Format_RGBA8888);
        image.setText("Original", "private-title");
        QRandomGenerator rng(42);
        for (int y = 0; y < image.height(); ++y)
            for (int x = 0; x < image.width(); ++x)
                image.setPixel(x, y, rng.generate() | 0xff000000);
        int previews = 0;
        ReferenceSession session(this);
        auto start = [&] {
            QString why;
            const Obj ref{{"width", 2}, {"height", 2}, {"name", "private-title"}};
            QVERIFY2(session.start(image, ref, [&](const Arr &, QString *) { ++previews; return true; }, &why),
                     qPrintable(why));
        };
        auto pairing = [] {
            QFile f(ReferenceSession::fileName());
            return f.open(QIODevice::ReadOnly) ? QJsonDocument::fromJson(f.readAll()).object() : Obj{};
        };
        start();
        const auto pair = pairing();
        QVERIFY(!pair.isEmpty());
        auto invalid = pair;
        invalid["token"] = "wrong";
        const Obj read{{"op","get_reference"}};
        QCOMPARE(send(invalid, read).value("code").toString(), "UNAUTHORIZED");
        QCOMPARE(send(pair, {{"op", "apply"}}).value("code").toString(), "BAD_REQUEST");
        const auto reply = send(pair, read);
        QVERIFY(reply["ok"].toBool());
        QVERIFY(!reply.contains("name") && !reply.contains("token"));
        const auto png = QByteArray::fromBase64(reply["image_png"].toString().toLatin1());
        QVERIFY(png.size() > 65536 && !png.contains("private-title"));
        QCOMPARE(QImage::fromData(png).size(), image.size());
        Obj proposal{{"op","preview"}, {"scope",reply["scope"]}, {"parts",Arr{Obj{}}}};
        session.stop();
        QVERIFY(!QFile::exists(ReferenceSession::fileName()));
        start();
        const auto renewed = pairing();
        QVERIFY(renewed["token"] != pair["token"]);
        const auto scope = send(renewed, read)["scope"].toString();
        QVERIFY(!scope.isEmpty());
        QCOMPARE(send(renewed, proposal).value("code").toString(), "STALE_SCOPE");
        QCOMPARE(previews, 0);
        proposal["scope"] = scope;
        QCOMPARE(send(renewed, proposal).value("status").toString(), "preview_only");
        QCOMPARE(send(renewed, proposal).value("code").toString(), "PREVIEW_PENDING");
        QCOMPARE(previews, 1);
        session.stop();
    }

    void referencePlacement()
    {
        NativePartEditor editor;
        installReferenceAssistant(&editor);
        editor.resize(1250, 800);
        editor.show();
        QTRY_VERIFY(editor.isActiveWindow());
        auto *open = editor.findChild<QPushButton *>("referencePlacement");
        QVERIFY(open && !open->isEnabled());
        QTemporaryDir temp;
        QImage image(400, 600, QImage::Format_ARGB32);
        image.fill(Qt::transparent);
        QString why;
        QVERIFY(ReferenceScan::detect(image, &why).isEmpty());
        QPainter p(&image);
        p.setPen(Qt::NoPen);
        p.setBrush(Qt::white);
        p.drawPolygon(QPolygon{{180, 60}, {220, 60}, {240, 180}, {160, 180}});
        p.fillRect(160, 180, 80, 300, Qt::white);
        p.fillRect(40, 220, 100, 100, QColor("#10387a"));
        p.fillRect(260, 220, 100, 100, QColor("#10387a"));
        p.end();
        const auto path = temp.filePath("reference.png");
        QVERIFY(image.save(path));
        QVERIFY2(editor.importReference(path, &why), qPrintable(why));
        QVERIFY(open->isEnabled());
        const auto before = editor.project();
        open->click();
        auto *dialog = editor.findChild<QDialog *>("referenceAssistant");
        QVERIFY(dialog && dialog->isVisible() && dialog->isModal());
        auto *list = dialog->findChild<QListWidget *>("referenceCandidates");
        auto *apply = dialog->findChild<QPushButton *>("applyReference");
        auto *share = dialog->findChild<QCheckBox *>("shareReference");
        QVERIFY(list && share && !share->isChecked() && apply && !apply->isEnabled());
        dialog->findChild<QPushButton *>("scanReference")->click();
        QCOMPARE(list->count(), 4);
        QVERIFY(apply->isEnabled());
        QCOMPARE(editor.project(), before);
        for (int i = 0; i < list->count(); ++i)
            list->item(i)->setCheckState(Qt::Unchecked);
        QVERIFY(!apply->isEnabled());
        list->item(0)->setCheckState(Qt::Checked);
        list->item(1)->setCheckState(Qt::Checked);
        apply->click();
        const auto after = editor.project();
        const auto n = before["parts"].toArray().size();
        QCOMPARE(after["parts"].toArray().size(), n + 2);
        QCOMPARE(after["reference"], before["reference"]);
        QCOMPARE(after["parts"].toArray().at(n).toObject()["kind"].toString(), "fairing");
        const auto added = after["components"].toArray().last().toObject();
        QCOMPARE(added["memberIds"].toArray().size(), 2);
        QCOMPARE(editor.selectedComponentIds(), QStringList{added["id"].toString()});
        const auto loaded = NativePartProject::load(QJsonDocument(after).toJson(), &why);
        QVERIFY2(!loaded.isEmpty(), qPrintable(why));
        QCOMPARE(loaded["components"].toArray().last().toObject()["memberIds"], added["memberIds"]);
        editor.findChild<QToolButton *>("undo")->click();
        QCOMPARE(editor.project(), before);
        editor.findChild<QToolButton *>("redo")->click();
        QCOMPARE(editor.project(), after);
        QTRY_VERIFY(!editor.findChild<QDialog *>("referenceAssistant"));

        open->click();
        dialog = editor.findChild<QDialog *>("referenceAssistant");
        share = dialog->findChild<QCheckBox *>("shareReference");
        list = dialog->findChild<QListWidget *>("referenceCandidates");
        share->click();
        const auto session = ReferenceSession::fileName();
        QVERIFY(share->isChecked() && QFile::exists(session));
        const QString python = qEnvironmentVariable("SFS_MCP_PYTHON");
        if (!python.isEmpty()) {
            QProcess client;
            client.setProcessChannelMode(QProcess::MergedChannels);
            client.start(python, {QFINDTESTDATA("../tools/reference-mcp/smoke_test.py"), "--session", session});
            QTRY_VERIFY_WITH_TIMEOUT(client.state() == QProcess::NotRunning, 30000);
            const auto output = client.readAll();
            QVERIFY2(client.exitCode() == 0 && output.contains("PASS preview_only count=2"), output.constData());
            QCOMPARE(list->count(), 2);
            QCOMPARE(editor.project(), after);
            share->click();
            QCOMPARE(list->count(), 0);
            QVERIFY(!QFile::exists(session));
            share->click();
        }
        editor.findChild<QToolButton *>("undo")->click();
        QVERIFY(!dialog->isVisible() && !QFile::exists(session));
        QCOMPARE(editor.project(), before);
        QTRY_VERIFY(!editor.findChild<QDialog *>("referenceAssistant"));
        open->click();
        dialog = editor.findChild<QDialog *>("referenceAssistant");
        dialog->findChild<QPushButton *>("scanReference")->click();
        if (QGuiApplication::platformName() == "offscreen") {
            QApplication::clipboard()->setText(R"([{"kind":"panel","left":0.1,"top":0.4,"right":0.3,"bottom":0.5}])");
            dialog->findChild<QPushButton *>("pasteReference")->click();
            QCOMPARE(dialog->findChild<QListWidget *>("referenceCandidates")->count(), 1);
            dialog->findChild<QCheckBox *>("referencePartsOnly")->click();
            QVERIFY(!dialog->grab().isNull());
            dialog->findChild<QPushButton *>("applyReference")->click();
            const auto part = editor.project()["parts"].toArray().last().toObject();
            QCOMPARE(part["material"].toObject()["tint"].toString(), "#10387a");
            editor.findChild<QToolButton *>("undo")->click();
            QTRY_VERIFY(!editor.findChild<QDialog *>("referenceAssistant"));
            open->click();
            dialog = editor.findChild<QDialog *>("referenceAssistant");
            dialog->findChild<QPushButton *>("scanReference")->click();
        }
        dialog->reject();
        QCOMPARE(editor.project(), before);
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
    void workspacePanels()
    {
        QMainWindow window;
        auto *tabs = new QTabWidget;
        auto *mod = new NativePartEditor;
        auto *bp = new NativeBlueprintEditor;
        tabs->addTab(mod, "MOD 制作");
        tabs->addTab(bp, "改文件");
        window.setCentralWidget(tabs);
        installNativeTools(&window, tabs, mod, bp);
        window.resize(1280, 800);
        window.show();
        QTRY_VERIFY(window.isActiveWindow());
        auto *assembly = mod->findChild<QGroupBox *>("assemblySection");
        auto *layers = mod->findChild<QGroupBox *>("layerSection");
        auto *tree = mod->findChild<QTreeWidget *>("assemblyTree");
        auto *list = mod->findChild<QListWidget *>("partList");
        QVERIFY(assembly && layers && tree && list);
        assembly->setChecked(true);
        layers->setChecked(true);
        QTRY_VERIFY(tree->isVisible() && list->isVisible());
        auto *sidebar = mod->findChild<QScrollArea *>("treeScroll");
        QVERIFY(sidebar);
        QTRY_COMPARE(sidebar->horizontalScrollBar()->maximum(), 0);
        const auto initial = mod->project();
        QTest::mouseClick(assembly, Qt::LeftButton, {}, {45, 15});
        QVERIFY(!tree->isVisible() && list->isVisible());
        QTest::mouseClick(assembly, Qt::LeftButton, {}, {45, 15});
        QVERIFY(tree->isVisible());
        auto *reference = mod->findChild<QGroupBox *>("referenceSection");
        auto *button = mod->findChild<QToolButton *>("referencePanel");
        QVERIFY(reference && button);
        reference->setChecked(false);
        button->click();
        QVERIFY(reference->isChecked());
        QTest::mouseClick(reference, Qt::LeftButton, {}, {45, 15});
        QVERIFY(!button->isChecked());
        mod->findChild<QToolButton *>("blueprintMode")->click();
        QCOMPARE(tabs->currentWidget(), bp);
        window.findChild<QToolBar *>("blueprintTools")->findChild<QToolButton *>("modMode")->click();
        QCOMPARE(tabs->currentWidget(), mod);
        QCOMPARE(mod->project(), initial);
        auto *name = mod->findChild<QLineEdit *>("projectName");
        QVERIFY(name);
        name->setFocus();
        name->selectAll();
        QTest::keyClicks(name, "abc0vr");
        QTest::keyClick(name, Qt::Key_Return);
        QCOMPARE(mod->project()["name"].toString(), "abc0vr");
        QVERIFY(mod->findChild<QToolButton *>("selectPart")->isChecked());
        mod->findChild<QToolButton *>("undo")->click();
        QCOMPARE(mod->project(), initial);
        auto *canvas = mod->findChild<QWidget *>("partCanvas");
        auto *profile = mod->findChild<QGroupBox *>("profileSection");
        QVERIFY(canvas && profile);
        profile->setChecked(false);
        mod->findChild<QToolButton *>("placeStation")->click();
        QTest::mouseClick(canvas, Qt::LeftButton, {}, mod->viewportPoint({0, 2}));
        QCOMPARE(mod->project()["parts"][0]["profile"].toArray().size(), 3);
        QTest::mouseClick(canvas, Qt::LeftButton, {}, mod->viewportPoint({1, 2}));
        QTRY_VERIFY(canvas->hasFocus());
        QCOMPARE(mod->findChild<QComboBox *>("profileStation")->currentIndex(), 1);
        QTest::keyClick(canvas, Qt::Key_Delete);
        QCOMPARE(mod->project()["parts"][0]["profile"].toArray().size(), 2);
        mod->findChild<QToolButton *>("addPanel")->click();
        auto *properties = mod->findChild<QGroupBox *>("propertiesSection");
        properties->setChecked(true);
        auto *mask = mod->findChild<QToolButton *>("placePanelMask");
        mask->click();
        QVERIFY(mask->isChecked());
        properties->setChecked(false);
        QVERIFY(mod->findChild<QToolButton *>("selectPart")->isChecked());
        properties->setChecked(true);
        mod->findChild<QToolButton *>("undo")->click();
        mod->findChild<QToolButton *>("addComponent")->click();
        auto *scope = mod->findChild<QToolButton *>("scopeLayers");
        QVERIFY(scope && list->count() == 2);
        scope->click();
        QVERIFY(list->isRowHidden(0) && !list->isRowHidden(1));
        scope->click();
        QVERIFY(!list->isRowHidden(0));
        const auto before = mod->project();
        auto *modules = mod->findChild<QGroupBox *>("gameModulesSection");
        auto *choice = mod->findChild<QComboBox *>("inspectorModule");
        auto *add = mod->findChild<QPushButton *>("inspectorAddModule");
        QVERIFY(modules && choice && add);
        modules->setChecked(true);
        choice->setCurrentIndex(choice->findData("control"));
        QVERIFY(add->isEnabled());
        bool reached = false;
        QTimer::singleShot(0, &window, [&] {
            auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
            if (!dialog)
                return;
            auto *area = dialog->findChild<QScrollArea *>();
            auto *module = area && area->widget() ? area->widget()->findChild<QComboBox *>("advancedModule") : nullptr;
            reached = module && module->currentData().toString() == "control";
            dialog->reject();
        });
        add->click();
        QVERIFY(reached);
        QCOMPARE(mod->project(), before);
        auto *row = tree->topLevelItem(1);
        QVERIFY(row);
        const auto bounds = tree->visualItemRect(row);
        QTest::mouseClick(tree->viewport(), Qt::LeftButton, {}, {bounds.right() - 10, bounds.center().y()});
        QTRY_VERIFY(mod->project()["components"][1]["hidden"].toBool());
        QCOMPARE(mod->selectedPartIndex(), -1);
        QTest::keyClick(canvas, Qt::Key_Delete);
        QCOMPARE(mod->project()["parts"], before["parts"]);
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
