#include "blueprintartwork.h"
#include "blueprintskin.h"
#include "blueprintcatalog.h"
#include "nativeblueprinteditor.h"
#include <QPainter>
#include <QDialog>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QMimeData>
#include <QBuffer>
#include <QComboBox>
#include <QCryptographicHash>
#include <QListWidget>
#include <QLineEdit>
#include <QTreeWidget>
#include <QPushButton>
#include <QJsonDocument>
#include <QTemporaryDir>
#include <QTcpServer>
#include <QTcpSocket>
#include <QImageReader>
#include <QLockFile>
#include <QtTest>

class VisualTest : public QObject {
    Q_OBJECT
    static QByteArray encoded(const QImage &image, const char *format = "PNG") {
        QByteArray data;
        QBuffer b(&data);
        b.open(QIODevice::WriteOnly);
        image.save(&b, format);
        return data;
    }
private slots:
    void dropSavePairAndDirectory() {
        NativeBlueprintEditor editor;
        editor.resize(1400,900);
        editor.show();
        QCoreApplication::processEvents();
        const auto dir=QDir(QFINDTESTDATA("reference/blueprint"));
        const auto blueprint=QUrl::fromLocalFile(dir.filePath("Blueprint.txt"));
        const auto version=QUrl::fromLocalFile(dir.filePath("Version.txt"));
        const auto drop=[&](const QList<QUrl> &urls) {
            QMimeData source;
            source.setUrls(urls);
            QDragEnterEvent enter({600,380},Qt::CopyAction,&source,Qt::LeftButton,{});
            QApplication::sendEvent(&editor,&enter);
            if (!enter.isAccepted()) return false;
            QDropEvent event({600,380},Qt::CopyAction,&source,Qt::LeftButton,{});
            QApplication::sendEvent(&editor,&event);
            return event.isAccepted() && event.dropAction()==Qt::CopyAction;
        };
        QVERIFY(drop({version,blueprint}));
        const auto opened=editor.devicePayload();
        QCOMPARE(opened.value("version").toString(),QString("1.5.10.2"));
        QCOMPARE(editor.blueprint().value("parts").toArray().size(),3);
        editor.focusParts({1});
        editor.findChild<QPushButton *>("blueprintPartDuplicate")->click();
        const auto edited=editor.devicePayload();
        QVERIFY(edited!=opened);
        QVERIFY(!drop({version}));
        QVERIFY(!drop({blueprint,blueprint}));
        QVERIFY(!drop({QUrl("https://example.invalid/Blueprint.txt")}));
        QTemporaryDir broken;
        QFile invalid(broken.filePath("Blueprint.txt"));
        QVERIFY(invalid.open(QIODevice::WriteOnly));
        invalid.write("{bad blueprint}");
        invalid.close();
        QVERIFY(!drop({QUrl::fromLocalFile(broken.path())}));
        QCOMPARE(editor.devicePayload(),edited);
        editor.findChild<QPushButton *>("blueprintUndo")->click();
        QCOMPARE(editor.devicePayload(),opened);
        QVERIFY(drop({QUrl::fromLocalFile(dir.path())}));
        QCOMPARE(editor.devicePayload(),opened);
        QVERIFY(!editor.findChild<QPushButton *>("blueprintUndo")->isEnabled());
    }
    void marqueeGroupCopyAndKeyboardHistory() {
        NativeBlueprintEditor editor;
        QVERIFY(editor.openBlueprint(QFINDTESTDATA("reference/blueprint/Blueprint.txt")));
        editor.resize(1400,900);
        editor.show();
        editor.activateWindow();
        QCoreApplication::processEvents();
        auto *canvas=editor.findChild<QWidget *>("blueprintCanvas");
        QVERIFY(canvas);
        canvas->setFocus();
        const auto source=editor.devicePayload();
        QTest::keyClick(canvas,Qt::Key_Q);
        const auto box=[&](QPointF a,QPointF b,Qt::KeyboardModifiers mods={}) {
            QTest::mousePress(canvas,Qt::LeftButton,mods,editor.viewportPoint(a));
            QTest::mouseMove(canvas,editor.viewportPoint(b));
            QTest::mouseRelease(canvas,Qt::LeftButton,mods,editor.viewportPoint(b));
        };
        box({0,1.2},{0,2.8});
        QCOMPARE(editor.selectedPartIndices(),QList<int>{0});
        box({3.4,1.2},{4.4,2.4},Qt::ShiftModifier);
        QCOMPARE(editor.selectedPartIndices(),(QList<int>{0,2}));
        QTest::keyClick(canvas,Qt::Key_C,Qt::ControlModifier);
        QTest::keyClick(canvas,Qt::Key_V,Qt::ControlModifier);
        QCOMPARE(editor.selectedPartIndices(),(QList<int>{3,4}));
        const auto pasted=editor.devicePayload();
        QVERIFY(pasted!=source);
        QVERIFY(pasted.value("blueprint").toString().contains("9007199254740993"));
        QCOMPARE(editor.blueprint().value("parts").toArray().at(3).toObject().value("p").toObject().value("x").toDouble(),.25);
        QTest::keyClick(canvas,Qt::Key_Z,Qt::ControlModifier);
        QCOMPARE(editor.devicePayload(),source);
        QTest::keyClick(canvas,Qt::Key_Y,Qt::ControlModifier);
        QCOMPARE(editor.devicePayload(),pasted);
        QTest::keyClick(canvas,Qt::Key_Z,Qt::ControlModifier);
        QTest::keyClick(canvas,Qt::Key_Z,Qt::ControlModifier|Qt::ShiftModifier);
        QCOMPARE(editor.devicePayload(),pasted);
        QTest::keyClick(canvas,Qt::Key_D,Qt::ControlModifier);
        QCOMPARE(editor.blueprint().value("parts").toArray().size(),7);
        QTest::keyClick(canvas,Qt::Key_Delete);
        QCOMPARE(editor.blueprint().value("parts").toArray().size(),5);
    }
    void selectionShortcutsAndStageProtection() {
        NativeBlueprintEditor editor;
        QVERIFY(editor.openBlueprint(QFINDTESTDATA("reference/blueprint/Blueprint.txt")));
        editor.resize(1400,900);
        editor.show();
        editor.activateWindow();
        QCoreApplication::processEvents();
        auto *parts = editor.findChild<QListWidget *>("blueprintParts");
        auto *members = editor.findChild<QListWidget *>("blueprintStageMembers");
        auto *staging = editor.findChild<QPushButton *>("blueprintStagingToggle");
        auto *unassign = editor.findChild<QPushButton *>("blueprintStageRemoveParts");
        auto *box = editor.findChild<QPushButton *>("blueprintBox");
        auto *name = editor.findChild<QLineEdit *>("blueprintName");
        QVERIFY(parts && members && staging && unassign && box && name);
        const auto click = [](QListWidget *list, int index, Qt::KeyboardModifiers modifiers = Qt::NoModifier) {
            QTest::mouseClick(list->viewport(), Qt::LeftButton, modifiers,
                              list->visualItemRect(list->item(index)).center());
        };
        const auto original = editor.blueprint();
        click(parts, 0);
        click(parts, 2, Qt::ShiftModifier);
        QCOMPARE(editor.selectedPartIndices(), (QList<int>{0,2}));
        click(parts, 2, Qt::ControlModifier);
        QCOMPARE(editor.selectedPartIndices(), QList<int>{0});
        parts->setFocus();
        QTest::keyClick(parts, Qt::Key_Q);
        QVERIFY(box->isChecked());
        QTest::keyClick(parts, Qt::Key_Escape);
        QVERIFY(!box->isChecked());
        name->setFocus();
        name->selectAll();
        QTest::keyClick(name, Qt::Key_Q);
        QCOMPARE(name->text(), QString("q"));
        QVERIFY(!box->isChecked());
        staging->click();
        members->setFocus();
        QCoreApplication::processEvents();
        QCOMPARE(members->count(), 1);
        click(members, 0);
        QCOMPARE(editor.selectedPartIndices(), QList<int>{1});
        QVERIFY(unassign->isEnabled());
        QVERIFY(members->item(0)->font().bold());
        QTest::keyClick(members, Qt::Key_Delete);
        QCOMPARE(editor.blueprint(), original);
        unassign->click();
        QCOMPARE(members->count(), 0);
        QCOMPARE(parts->count(), 3);
        editor.findChild<QPushButton *>("blueprintUndo")->click();
        QCOMPARE(editor.blueprint(), original);
        members->setFocus();
        QTest::keyClick(members, Qt::Key_Escape);
        QVERIFY(!staging->isChecked());
        QVERIFY(staging->hasFocus());
    }
    void parameterGroupsAndHandlePreview() {
        NativeBlueprintEditor editor;
        QVERIFY(editor.openBlueprint(QFINDTESTDATA("reference/blueprint/Blueprint.txt")));
        editor.resize(1400,900);
        editor.show();
        editor.activateWindow();
        QCoreApplication::processEvents();
        editor.focusParts({0});
        auto *tree = editor.findChild<QTreeWidget *>("blueprintParameters");
        auto *canvas = editor.findChild<QWidget *>("blueprintCanvas");
        auto *scale = editor.findChild<QLineEdit *>("blueprintScaleX");
        QVERIFY(tree && canvas && scale);
        QVERIFY(editor.findChild<QLineEdit *>("blueprintParameter-T-marker"));
        QVERIFY(!editor.findChild<QLineEdit *>("blueprintParameter-T-color_tex"));
        QVERIFY(!editor.findChild<QLineEdit *>("blueprintParameter-T-shape_tex"));
        QCOMPARE(tree->topLevelItemCount(), 2);
        tree->topLevelItem(0)->setExpanded(false);
        editor.focusParts({2});
        editor.focusParts({0});
        QVERIFY(!tree->topLevelItem(0)->isExpanded());
        const auto original = editor.blueprint();
        const QPoint start = editor.viewportPoint({1,2}) + QPoint(3,0);
        const auto end = start + QPoint(36,0);
        QTest::mousePress(canvas, Qt::LeftButton, {}, start);
        QTest::mouseMove(canvas, end);
        QVERIFY(scale->text().toDouble() > 1);
        QCOMPARE(editor.blueprint(), original);
        QTest::keyClick(canvas, Qt::Key_Escape);
        QTest::mouseRelease(canvas, Qt::LeftButton, {}, end);
        QCOMPARE(scale->text().toDouble(), 1.0);
        QCOMPARE(editor.blueprint(), original);
    }
    void skinPanelUndoAndPayload() {
        NativeBlueprintEditor editor;
        QString error;
        QVERIFY2(editor.openBlueprint(QFINDTESTDATA("reference/blueprint/Blueprint.txt"),{},&error),qPrintable(error));
        editor.resize(1400,900);
        editor.show();
        editor.focusParts({0});
        const auto original=editor.devicePayload(&error);
        QVERIFY(original.value("blueprint").toString().toUtf8().startsWith("\xef\xbb\xbf"));
        QVERIFY(original.value("blueprint").toString().contains("9007199254740993"));
        QCOMPARE(editor.selectedPartIndices(),QList<int>{0});
        auto *color=editor.findChild<QComboBox *>("blueprintSkinColor");
        auto *shape=editor.findChild<QComboBox *>("blueprintSkinShape");
        auto *reset=editor.findChild<QPushButton *>("blueprintSkinReset");
        QVERIFY(color && shape && reset);
        const auto index=color->findData("Color_Black");
        QVERIFY(index>=0);
        color->setCurrentIndex(index);
        const auto changed=editor.devicePayload(&error);
        QVERIFY(changed.value("blueprint").toString().contains("Color_Black"));
        QVERIFY(changed.value("blueprint").toString().contains("9007199254740993"));
        editor.findChild<QPushButton *>("blueprintUndo")->click();
        QCOMPARE(editor.devicePayload(),original);
        editor.findChild<QPushButton *>("blueprintRedo")->click();
        QCOMPARE(editor.devicePayload(),changed);
        reset->click();
        QCOMPARE(editor.devicePayload(),original);
        bool dialogFound=false;
        QTimer::singleShot(0,&editor,[&]{
            if (auto *dialog=qobject_cast<QDialog*>(QApplication::activeModalWidget())) {
                auto *list=dialog->findChild<QListWidget *>("blueprintArtPresets");
                dialogFound=list && list->count()>0 && dialog->objectName()=="blueprintArtDialog";
                dialog->reject();
            }
        });
        editor.findChild<QPushButton *>("blueprintArtwork")->click();
        QVERIFY(dialogFound);
        QCOMPARE(editor.devicePayload(),original);
    }
    void rendersChangedSkinAndHandlesMissingAsset() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        BlueprintArtwork art(dir.path());
        QJsonObject part{{"n","Fuel Tank"},{"p",QJsonObject{{"x",0},{"y",0}}},
                         {"N",QJsonObject{{"width_a",2},{"width_b",2},{"height",2}}},
                         {"T",QJsonObject{{"color_tex","Color_Black"},{"shape_tex","_"}}}};
        const auto entry=BlueprintCatalog::entryFor(part);
        QVERIFY(!entry.isEmpty());
        const auto look=BlueprintLook::prepare(part,entry,art,false,nullptr);
        QVERIFY(!look.layers.isEmpty());
        QImage image(192,192,QImage::Format_ARGB32_Premultiplied);
        image.fill(Qt::transparent);
        QPainter painter(&image);
        painter.translate(96,192);
        painter.scale(96,-96);
        QVERIFY(look.draw(painter,{2,2},{.5,1},false));
        painter.end();
        QVERIFY(qAlpha(image.pixel(96,96))>200);
        part.insert("T",QJsonObject{{"color_tex","future-mod-skin"}});
        QVERIFY(BlueprintLook::prepare(part,entry,art,false,nullptr).layers.isEmpty());
    }
    void importAndRestore() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QJsonObject item{{"id","Fuel Tank"},{"key","Fuel Tank:0:0"}};
        QImage source(1280,640,QImage::Format_ARGB32);
        source.fill(Qt::red);
        QString error;
        const auto png = encoded(source);
        QVERIFY(BlueprintArtwork::loadImage(png,"jpeg",&error).isNull());
        QVERIFY(BlueprintArtwork::loadImage("invalid","png",&error).isNull());
        const auto thumbnail = BlueprintArtwork::loadImage(png,"png",&error);
        QCOMPARE(thumbnail.size(), QSize(640,320));
        BlueprintArtwork art(dir.path());
        QVERIFY(art.changePicture("part:Fuel Tank",source,&error));
        source.fill(Qt::green);
        QVERIFY(art.changePicture("preset:Fuel Tank:0:0",source,&error));
        BlueprintArtwork loaded(dir.path());
        QCOMPARE(loaded.picture(item,"Fuel Tank").image.pixelColor(0,0),QColor(Qt::green));
        QCOMPARE(loaded.picture(item,"Fuel Tank",true).image.pixelColor(0,0),QColor(Qt::red));
        QVERIFY(loaded.changePicture("preset:Fuel Tank:0:0",{},&error));
        QCOMPARE(loaded.picture(item,"Fuel Tank").image.pixelColor(0,0),QColor(Qt::red));
        QVERIFY(loaded.changePicture("part:Fuel Tank",{},&error));
        QVERIFY(loaded.picture(item,"Fuel Tank").image.isNull());
    }
    void gameCacheAndMask() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        QImage image(40,40,QImage::Format_ARGB32);
        image.fill(Qt::transparent);
        for (int x=10;x<30;++x)
            for (int y=5;y<35;++y)
                image.setPixelColor(x,y,Qt::red);
        const auto uri = "data:image/png;base64,"+QString::fromLatin1(encoded(image).toBase64());
        const QJsonObject entry{{"key","test:0:0"}};
        QJsonObject data{{"version","1.0"},{"schema",1},{"state","ready"},
                         {"parts",QJsonObject{{"test:0:0",uri},{"other:0:0",uri}}}};
        BlueprintArtwork store(dir.path());
        QVERIFY(store.acceptPreviews(QJsonDocument(data).toJson()));
        auto game = store.picture(entry,"test");
        QVERIFY(game.native);
        QCOMPARE(game.image.size(),QSize(20,30));
        QVERIFY(game.hit({.5,.5}));
        data.insert("parts",QJsonObject{{"test:0:0",uri}});
        QVERIFY(store.acceptPreviews(QJsonDocument(data).toJson()));
        QVERIFY(!store.acceptPreviews("invalid"));
        QVERIFY(store.picture(entry,"test").native);
        BlueprintArtwork restored(dir.path());
        QVERIFY(restored.picture({},"other").native);
    }
    void steamHttpAndOfflineLibrary() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost, 0));
        BlueprintArtwork store(dir.path(), server.serverPort());
        const QJsonObject entry{{"key","test:0:0"}};
        QImage source(32,32,QImage::Format_RGB32);
        source.fill(Qt::red);
        QVERIFY(source.save(dir.filePath("local.png")));
        const auto manifest = [&](const QString &origin) {
            QFile file(dir.filePath("index.json"));
            if (!file.open(QIODevice::WriteOnly)) return false;
            QJsonObject data{{"source",origin},{"parts", QJsonObject{{"test","local.png"},{"bad","../local.png"}}}};
            return file.write(QJsonDocument(data).toJson()) > 0;
        };
        QVERIFY(manifest("alien-source"));
        store.setOffline(true);
        QVERIFY(store.picture(entry,"test").image.isNull());
        QVERIFY(manifest("https://github.com/Cratior/SFS-parts-and-images"));
        store.setOffline(true);
        QCOMPARE(store.picture(entry,"test").image.pixelColor(0,0), QColor(Qt::red));
        QVERIFY(store.picture({},"bad").image.isNull());
        source.fill(Qt::blue);
        const auto uri = "data:image/png;base64,"+QString::fromLatin1(encoded(source).toBase64());
        QJsonObject data{{"state","ready"},{"version","test-build"},{"schema",1},
                         {"parts",QJsonObject{{"test:0:0",uri}}}};
        const auto body = QJsonDocument(data).toJson();
        QByteArray request;
        connect(&server,&QTcpServer::newConnection,&server,[&] {
            auto *socket=server.nextPendingConnection();
            connect(socket,&QTcpSocket::readyRead,&server,[&,socket] {
                request += socket->readAll();
                if (!request.contains("\r\n\r\n")) return;
                socket->write("HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nConnection: close\r\nContent-Length: "
                              + QByteArray::number(body.size())+"\r\n\r\n"+body);
                socket->disconnectFromHost();
            });
        });
        QSignalSpy changed(&store,&BlueprintArtwork::changed);
        store.setActive(true);
        QTRY_VERIFY_WITH_TIMEOUT(!changed.isEmpty(), 5000);
        store.setActive(false);
        QVERIFY(request.startsWith("GET /v1/previews HTTP/1.1"));
        QCOMPARE(store.picture(entry,"test").image.pixelColor(0,0),QColor(Qt::blue));
        QVERIFY(store.picture(entry,"test").native);
        BlueprintArtwork cached(dir.path());
        QCOMPARE(cached.picture(entry,"test").image.pixelColor(0,0),QColor(Qt::blue));
        QVERIFY(cached.acceptPreviews(R"({"schema":1,"state":"waiting-build","parts":{}})"));
        QVERIFY(cached.status().contains(QStringLiteral("进入建造界面")));
        QVERIFY(cached.acceptPreviews(R"({"schema":1,"state":"collecting","parts":{}})"));
        QVERIFY(cached.status().contains(QStringLiteral("正在采集")));
    }
    void imageCodecs_data() {
        QTest::addColumn<QByteArray>("format");
        QTest::newRow("PNG") << QByteArray("png");
        QTest::newRow("JPEG") << QByteArray("jpeg");
        QTest::newRow("WebP") << QByteArray("webp");
    }
    void migrateLegacyImagesAtomically() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto repo=dir.filePath("qt-library");
        const auto archive=dir.filePath("legacy.json");
        const auto local=dir.filePath("qt-library/custom-previews.json");
        const auto backup=dir.filePath("backup.json");
        const auto read=[](const QString &path) {
            QFile file(path);
            return file.open(QIODevice::ReadOnly)?file.readAll():QByteArray();
        };
        const auto exported = qEnvironmentVariable("SFS_TEST_LEGACY_ART",QFINDTESTDATA("reference/blueprint/fixture-art.json"));
        QVERIFY(!exported.isEmpty());
        if (!exported.isEmpty()) {
            BlueprintArtwork migrated(dir.filePath("end-to-end"));
            int count=0;
            QString message;
            QVERIFY2(migrated.importLibrary(exported,&count,nullptr,&message),qPrintable(message));
            QCOMPARE(count,2);
            const auto part=migrated.picture({},QStringLiteral("测试")).image;
            const auto preset=migrated.picture({{"key","Fuel Tank:0:0"}},"Fuel Tank").image;
            QCOMPARE(part.size(),QSize(6,9));
            QCOMPARE(preset,part);
            QCOMPARE(part.pixelColor(0,0),QColor("#e41c2f"));
            const auto before=QJsonDocument::fromJson(read(exported)).object().value("images").toObject();
            QCOMPARE(QJsonDocument::fromJson(read(dir.filePath("end-to-end/custom-previews.json"))).object(),before);
        }
        const auto store=[&](const QJsonObject &images) {
            QFile file(archive);
            if (!file.open(QIODevice::WriteOnly)) return false;
            const QJsonObject data{{"format","sfs-blueprint-preview-art"},{"version",1},{"images",images}};
            return file.write(QJsonDocument(data).toJson())>0;
        };
        BlueprintArtwork art(repo);
        QString error;
        QImage image(64,32,QImage::Format_ARGB32);
        image.fill(Qt::red);
        QVERIFY(art.changePicture("part:old",image,&error));
        const auto original=read(local);
        QVERIFY(!original.isEmpty());
        image.fill(Qt::blue);
        const auto png=QString::fromLatin1(encoded(image).toBase64());
        const QJsonObject incoming{{"part:old",png},{"preset:new:0:0",png}};
        const auto candidate=QJsonObject{{"key","new:0:0"}};
        int added=0, kept=0;
        QSignalSpy changed(&art,&BlueprintArtwork::changed);
        const auto failsSafely=[&](const QJsonObject &data) {
            QVERIFY(store(data));
            QVERIFY(!art.importLibrary(archive,&added,&kept,&error));
            QVERIFY(!error.isEmpty());
            QCOMPARE(added,0);
            QCOMPARE(kept,0);
            QCOMPARE(read(local),original);
            QVERIFY(art.picture(candidate,"new").image.isNull());
            QCOMPARE(changed.count(),0);
        };
        auto bad=incoming;
        bad.insert("preset:bad","not-a-valid-base64-string");
        failsSafely(bad);
        bad.insert("preset:bad",QString::fromLatin1(QByteArray("<svg onload='alert(1)'/>").toBase64()));
        failsSafely(bad);
        bad.insert("preset:bad",QString::fromLatin1(encoded(image,"jpeg").toBase64()));
        failsSafely(bad);
        QImage huge(641,1,QImage::Format_RGB32);
        huge.fill(Qt::black);
        bad.insert("preset:bad",QString::fromLatin1(encoded(huge).toBase64()));
        failsSafely(bad);
        bad=incoming;
        bad.insert("../index.json",png);
        failsSafely(bad);
        {
            QLockFile lock(local+".lock");
            QVERIFY(lock.tryLock());
            failsSafely(incoming);
        }
        QVERIFY2(art.importLibrary(archive,&added,&kept,&error),qPrintable(error));
        QCOMPARE(added,1);
        QCOMPARE(kept,1);
        QCOMPARE(changed.count(),1);
        QCOMPARE(art.picture({},"old").image.pixelColor(0,0),QColor(Qt::red));
        QCOMPARE(art.picture(candidate,"new").image.pixelColor(0,0),QColor(Qt::blue));
        const auto merged=read(local);
        QCOMPARE(QJsonDocument::fromJson(merged).object().value("preset:new:0:0").toString(),png);
        QVERIFY(!art.exportLibrary(local,&error));
        QCOMPARE(read(local),merged);
        QVERIFY2(art.exportLibrary(backup,&error),qPrintable(error));
        BlueprintArtwork restored(dir.filePath("restored"));
        QVERIFY2(restored.importLibrary(backup,&added,&kept,&error),qPrintable(error));
        QCOMPARE(added,2);
        QCOMPARE(kept,0);
        QCOMPARE(read(dir.filePath("restored/custom-previews.json")),merged);
        QVERIFY(restored.importLibrary(backup,&added,&kept,&error));
        QCOMPARE(added,0);
        QCOMPARE(kept,2);
        QFile corrupt(local);
        QVERIFY(corrupt.open(QIODevice::WriteOnly));
        corrupt.write("damaged");
        corrupt.close();
        QVERIFY(!art.importLibrary(backup,&added,&kept,&error));
        QCOMPARE(read(local),QByteArray("damaged"));
    }
    void imageCodecs() {
        QFETCH(QByteArray, format);
        QImage source(72,48,QImage::Format_RGB32);
        source.fill(Qt::green);
        QVERIFY2(QImageReader::supportedImageFormats().contains(format),format.constData());
        const auto bytes=encoded(source,format.constData());
        QVERIFY(!bytes.isEmpty());
        QString error;
        const auto image=BlueprintArtwork::loadImage(bytes,QString::fromLatin1(format),&error);
        QVERIFY2(!image.isNull(),qPrintable(error));
        QCOMPARE(image.size(),source.size());
    }
    void interstageAndFairingLayers() {
        QTemporaryDir dir;
        BlueprintArtwork art(dir.path());
        QJsonObject separator{{"n","Separator New"},{"N",QJsonObject{{"width",2},{"height",2},{"width_b",3}}}};
        const auto ring=BlueprintCatalog::entryFor(separator);
        const auto sleeve=BlueprintLook::prepare(separator,ring,art,true,nullptr);
        QVERIFY(!sleeve.layers.isEmpty());
        QCOMPARE(sleeve.foreground.size(), 7);
        QCOMPARE(sleeve.foreground.first().transform.dy(), .5);
        QCOMPARE(sleeve.foreground[1].fill.alpha(), 166);
        separator.insert("B",QJsonObject{{"truss_interstage",true}});
        QVERIFY(BlueprintLook::prepare(separator,ring,art,true,nullptr).foreground.isEmpty());
        QJsonObject fairing{{"n","Fairing"},{"N",QJsonObject{{"width_a",3},{"width_b",4},{"height",3}}}};
        const auto entry=BlueprintCatalog::entryFor(fairing);
        const auto open=BlueprintLook::prepare(fairing,entry,art,true,nullptr);
        QVERIFY(open.hideThumbnail);
        QVERIFY(!open.layers.isEmpty());
        fairing.insert("B",QJsonObject{{"occupied_a",true}});
        const auto covered=BlueprintLook::prepare(fairing,entry,art,true,nullptr);
        QVERIFY(covered.layers.size() < open.layers.size());
    }
    void allStockSkinChoicesMatchReference() {
        // The old skin inspector, preview() and canRender() yielded 1,425
        // rows including stock/inside variants, sleeves and every slot choice.
        // The digest covers the ordered material identifiers and polygon fills
        // for each layer, including cases where the stock artwork is retained.
        QFile file(":/sfs-editor/blueprint-skins.json");
        QVERIFY(file.open(QIODevice::ReadOnly));
        const auto metadata=QJsonDocument::fromJson(file.readAll()).object();
        QTemporaryDir dir;
        BlueprintArtwork art(dir.path());
        QByteArray rows;
        const auto describe=[](const QList<BlueprintLook::Layer> &layers) {
            QStringList materialNames;
            for (const auto &layer : layers) {
                if (layer.fill.isValid()) {
                    auto color=layer.fill.name();
                    if (layer.fill.alpha()!=255)
                        color+=QString::number(layer.fill.alpha(),16).rightJustified(2,'0');
                    materialNames.append(color);
                } else {
                    const auto material=layer.project.value("parts").toArray().first().toObject().value("material").toObject();
                    materialNames.append(material.value("color").toString()+"/"+material.value("shape").toString()
                                         +"/"+material.value("shadow").toString());
                }
            }
            return materialNames.join(',');
        };
        for (const auto &v : BlueprintCatalog::entries()) {
            const auto entry=v.toObject();
            const auto id=entry.value("id").toString();
            const auto skin=metadata.value("parts").toObject().value(id).toObject();
            if (skin.isEmpty()) continue;
            auto base=entry.value("defaults").toObject();
            base.insert("n",id);
            base.insert("p",QJsonObject{{"x",0},{"y",0}});
            const auto record=[&](const QString &kind,const QString &value,const QJsonObject &part,bool interior=false) {
                const auto look=BlueprintLook::prepare(part,entry,art,interior,nullptr);
                rows+=QStringList{entry.value("key").toString(),kind,value,
                                  describe(look.layers),describe(look.foreground)}.join('|').toUtf8()+'\n';
            };
            record("original",{},base);
            if (id=="Fairing" || id=="Fairing Cone" || id=="Fairing Cone Round") record("inside",{},base,true);
            if (id=="Separator" || id=="Separator New") {
                auto part=base;
                auto params=part.value("N").toObject();
                params.insert("height",2);
                part.insert("N",params);
                record("sleeve",{},part,true);
            }
            for (const QString &kind : {QStringLiteral("color"),QStringLiteral("shape")}) {
                const auto slot=skin.value("slots").toObject().value(kind).toObject();
                if (slot.isEmpty()) continue;
                const auto tag=slot.value("tag").toString(skin.value("tag").toString());
                for (const auto &choice : metadata.value(kind+"s").toArray()) {
                    const auto option=choice.toObject();
                    const auto value=option.value("id").toString();
                    if (value==slot.value("reset") || !option.value("tags").toArray().contains(tag)) continue;
                    auto part=base;
                    auto text=part.value("T").toObject();
                    text.insert(slot.value("key").toString(),value);
                    part.insert("T",text);
                    record(kind,value,part);
                }
            }
        }
        const auto expectedPath=qEnvironmentVariable("SFS_TEST_SKIN_REFERENCE",QFINDTESTDATA("reference/blueprint/skin-reference.txt"));
        QVERIFY(!expectedPath.isEmpty());
        if (!expectedPath.isEmpty()) {
            QFile baseline(expectedPath);
            QVERIFY(baseline.open(QIODevice::ReadOnly));
            const auto reference=baseline.readAll().split('\n');
            const auto actual=rows.split('\n');
            QCOMPARE(actual.size(),reference.size());
            for (int i=0;i<actual.size();++i)
                QCOMPARE(actual[i],reference[i]);
        }
        QCOMPARE(rows.count('\n'),1425);
        QCOMPARE(QCryptographicHash::hash(rows,QCryptographicHash::Sha256).toHex(),
                 QByteArray("99afaa761dcb6d8aabac93c9623031526997a01c7821bc52e664c65a00f2bbfb"));
        const auto pixelsPath=qEnvironmentVariable("SFS_TEST_SKIN_PIXELS",QFINDTESTDATA("reference/blueprint/skin-pixels.json"));
        QVERIFY(!pixelsPath.isEmpty());
        if (pixelsPath.isEmpty()) return;
        QFile pixels(pixelsPath);
        QVERIFY(pixels.open(QIODevice::ReadOnly));
        const auto samples=QJsonDocument::fromJson(pixels.readAll()).object().value("sample").toArray();
        QCOMPARE(samples.size(),9);
        for (const auto &element : samples) {
            const auto item=element.toObject();
            QJsonObject entry;
            for (const auto &e : BlueprintCatalog::entries()) {
                if (e.toObject().value("key")==item.value("key")) {
                    entry=e.toObject();
                    break;
                }
            }
            QVERIFY(!entry.isEmpty());
            const auto look=BlueprintLook::prepare(item.value("part").toObject(),entry,art,item.value("inside").toBool(),nullptr);
            const auto bytes=QByteArray::fromBase64(item.value("image").toString().toLatin1());
            const auto expected=QImage::fromData(bytes,"PNG").convertToFormat(QImage::Format_ARGB32_Premultiplied);
            QCOMPARE(expected.size(),QSize(512,360));
            QImage actual(expected.size(),expected.format());
            actual.fill(Qt::transparent);
            QPainter painter(&actual);
            painter.setRenderHints(QPainter::Antialiasing|QPainter::SmoothPixmapTransform);
            painter.translate(256,300);
            painter.scale(64,-64);
            const QSizeF size(item.value("w").toDouble(),item.value("h").toDouble());
            QVERIFY(look.draw(painter,size,{.5,1},false));
            if (!look.foreground.isEmpty()) QVERIFY(look.draw(painter,size,{.5,1},true));
            painter.end();
            qint64 error=0, visible=0;
            for(int y=0;y<expected.height();++y) {
                const auto *ref=expected.constScanLine(y), *output=actual.constScanLine(y);
                for(int x=0;x<expected.width()*4;x+=4) {
                    if (!ref[x+3] && !output[x+3]) continue;
                    ++visible;
                    for (int channel=0;channel<4;++channel) error+=qAbs(int(ref[x+channel])-int(output[x+channel]));
                }
            }
            QVERIFY(visible>0);
            const auto meanError=double(error)/(visible*4.);
            qInfo() << item.value("key").toString() << item.value("inside").toBool() << "mean absolute channel error" << meanError;
            QVERIFY2(meanError < 1.0,qPrintable(item.value("key").toString()));
        }
    }
};
QTEST_MAIN(VisualTest)
#include "nativevisual_test.moc"
