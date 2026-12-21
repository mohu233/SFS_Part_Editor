#include "nativeparteditor.h"
#include "nativepartproject.h"
#include "nativepartrenderer.h"

#include <QAbstractButton>
#include <QAction>
#include <QDir>
#include <QDoubleSpinBox>
#include <QFile>
#include <QFileDialog>
#include <QImage>
#include <QInputDialog>
#include <QItemSelectionModel>
#include <QJsonArray>
#include <QJsonDocument>
#include <QUuid>
#include <QLabel>
#include <QListWidget>
#include <QMouseEvent>
#include <QTemporaryDir>
#include <QTimer>
#include <QTreeWidget>
#include <QComboBox>
#include <QCheckBox>
#include <QDialog>
#include <QtTest>

#include <cmath>

namespace {

const QByteArray legacyV1 = R"json({
    "version": 1,
    "name": "SFS-legacy-v1-parity",
    "profile": [
        {"id":"sfs-original-low","y":0,"width":2},
        {"id":"sfs-original-shoulder","y":2,"width":2},
        {"id":"sfs-original-high","y":4,"width":1.5}
    ],
    "material": {
        "color":"Pattern_Bars","shape":"Edges Faces","shadow":"Smooth",
        "tint":"#b4d9e8","intensity":1.3
    },
    "decals": [
        {"id":"sfs-original-ellipse","type":"ellipse","x":0.15,"y":3.3,
         "width":0.72,"height":0.34,"rotation":20,"opacity":0.75,
         "color":"#db4529","lineWidth":0.035}
    ]
})json";

const QByteArray legacyV2 = R"json({
    "version": 2, "name": "SFS-legacy-v2-parity",
    "parts": [{"id":"sfs-original-part","name":"Main tank","x":-1.25,"y":0.5,
        "profile":[{"y":0,"width":2},{"y":4,"width":2}],
        "decals":[]}],
    "components":[{"id":"assembly","name":"Assembly","x":0,"y":0,"rotation":0,
        "memberIds":["sfs-original-part"],"gameModules":{"futureModule":{"value":"keep"}}}]
})json";

const QByteArray mirroredAssembly = R"json({
    "version": 2, "name": "Mirrored assembly",
    "parts": [
        {"id":"main","name":"Main","x":2.1,"y":0,"mirror":true,
         "profile":[{"y":0,"width":2},{"y":2,"width":2}],"decals":[]},
        {"id":"side","name":"Side","x":4.1,"y":0,
         "profile":[{"y":0,"width":2},{"y":2,"width":2}],"decals":[]},
        {"id":"hidden","name":"Hidden","x":0,"y":0.25,
         "profile":[{"y":0,"width":0.75},{"y":1,"width":0.75}],"decals":[]}
    ],
    "components": [
        {"id":"assembly","name":"Assembly","x":0,"y":0,"rotation":0,"memberIds":["main","side"]},
        {"id":"hidden-assembly","name":"Hidden assembly","x":0,"y":0,"rotation":0,
         "memberIds":["hidden"],"hidden":true}
    ]
})json";

const QByteArray wideTank = R"json({
    "version": 2, "name": "wide-density",
    "parts": [{"id":"wide","name":"Wide tank","x":0,"y":0,
               "profile":[{"y":0,"width":100},{"y":1,"width":100}],"decals":[]}]
})json";

bool writeFile(const QString &path, const QByteArray &data)
{
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(data) == data.size();
}

QJsonObject browserProject(const QString &name)
{
    QFile file(QDir(QFINDTESTDATA("reference/mod")).filePath(name));
    if (!file.open(QIODevice::ReadOnly))
        return {};
    return QJsonDocument::fromJson(file.readAll()).object();
}

// Existing part and decal IDs must survive import. Only the v1 conversion and
// newly drawn/imported decal have fresh UUIDs in these one-part fixtures.
void compareDecalProject(const QJsonObject &actual, const QString &file, bool convertedFromV1)
{
    auto expected = browserProject(file);
    auto parts = expected.value("parts").toArray();
    auto actualParts = actual.value("parts").toArray();
    QCOMPARE(parts.size(), 1);
    QCOMPARE(actualParts.size(), 1);
    auto part = parts.first().toObject();
    auto edited = actualParts.first().toObject();
    if (convertedFromV1) {
        QVERIFY(!QUuid(edited.value("id").toString()).isNull());
        part.insert("id", edited.value("id"));
    }
    auto decals = part.value("decals").toArray();
    auto editedDecals = edited.value("decals").toArray();
    QCOMPARE(decals.size(), 2);
    QCOMPARE(editedDecals.size(), 2);
    auto added = decals.last().toObject();
    const auto id = editedDecals.last().toObject().value("id").toString();
    QVERIFY(!QUuid(id).isNull());
    QVERIFY(id != edited.value("id").toString());
    added.insert("id", id);
    decals.replace(1, added);
    part.insert("decals", decals);
    parts.replace(0, part);
    expected.insert("parts", parts);
    QCOMPARE(actual, expected);
}

QJsonObject firstPart(const NativePartEditor &editor)
{
    return editor.project().value(QStringLiteral("parts")).toArray().first().toObject();
}

// Give fresh GUIDs deterministic names, retaining all relationships between owners,
// members, hinges, steps, profile stations and imported copies.
QByteArray comparableProject(const QJsonObject &project)
{
    auto bytes = QJsonDocument(project).toJson(QJsonDocument::Indented);
    QRegularExpression guid(QStringLiteral("[0-9a-f]{8}(?:-[0-9a-f]{4}){3}-[0-9a-f]{12}"));
    auto matches = guid.globalMatch(QString::fromUtf8(bytes));
    int n = 0;
    while (matches.hasNext()) {
        auto old = matches.next().captured().toLatin1();
        if (bytes.contains(old))
            bytes.replace(old,QByteArray("id-") + QByteArray::number(++n));
    }
    return bytes;
}

QJsonArray decals(const NativePartEditor &editor)
{
    return firstPart(editor).value(QStringLiteral("decals")).toArray();
}

void mouse(QWidget *widget, QEvent::Type type, const QPoint &point,
           Qt::MouseButton button, Qt::MouseButtons buttons, Qt::KeyboardModifiers modifiers)
{
    QMouseEvent event(type, QPointF(point), QPointF(widget->mapToGlobal(point)),
                      button, buttons, modifiers);
    QCoreApplication::sendEvent(widget, &event);
}

void drag(QWidget *widget, const QPoint &from, const QPoint &to,
          Qt::KeyboardModifiers modifiers = Qt::NoModifier)
{
    mouse(widget, QEvent::MouseButtonPress, from, Qt::LeftButton, Qt::LeftButton, modifiers);
    mouse(widget, QEvent::MouseMove, (from + to) / 2, Qt::NoButton, Qt::LeftButton, modifiers);
    mouse(widget, QEvent::MouseMove, to, Qt::NoButton, Qt::LeftButton, modifiers);
    mouse(widget, QEvent::MouseButtonRelease, to, Qt::LeftButton, Qt::NoButton, modifiers);
}

QSet<int> selectedRows(const QListWidget &list)
{
    QSet<int> rows;
    for (const auto *item : list.selectedItems())
        rows.insert(list.row(item));
    return rows;
}

bool activate(QWidget &editor, const QString &name)
{
    if (auto *action = editor.findChild<QAction *>(name)) {
        if (!action->isEnabled())
            return false;
        action->trigger();
        return true;
    }
    if (auto *button = editor.findChild<QAbstractButton *>(name)) {
        if (!button->isEnabled())
            return false;
        button->click();
        return true;
    }
    return false;
}

double field(const QJsonObject &object, const QString &key)
{
    return object.value(key).toDouble();
}

struct ImageDifference {
    double mean = 0;
    double differingCoveragePercent = 0;
};

ImageDifference compareRgba(const QImage &actual, const QImage &expected)
{
    const QImage native = actual.convertToFormat(QImage::Format_ARGB32_Premultiplied);
    const QImage web = expected.convertToFormat(QImage::Format_ARGB32_Premultiplied);
    qint64 totalError = 0;
    qint64 coverageChanges = 0;
    for (int y = 0; y < native.height(); ++y) {
        const auto *a = reinterpret_cast<const QRgb *>(native.constScanLine(y));
        const auto *b = reinterpret_cast<const QRgb *>(web.constScanLine(y));
        for (int x = 0; x < native.width(); ++x) {
            totalError += std::abs(qRed(a[x]) - qRed(b[x])) + std::abs(qGreen(a[x]) - qGreen(b[x]))
                + std::abs(qBlue(a[x]) - qBlue(b[x])) + std::abs(qAlpha(a[x]) - qAlpha(b[x]));
            if ((qAlpha(a[x]) > 127) != (qAlpha(b[x]) > 127))
                ++coverageChanges;
        }
    }
    const double count = double(native.width()) * native.height();
    return {totalError / (4 * count), 100 * coverageChanges / count};
}

} // namespace

class NativePartEditorTest : public QObject
{
    Q_OBJECT

private slots:
    void insertShapesAndEditProfileOnCanvas()
    {
        NativePartEditor editor;
        editor.resize(1450,900);
        editor.show();
        QCoreApplication::processEvents();
        auto *canvas=editor.findChild<QWidget *>("partCanvas");
        QVERIFY(canvas);
        auto selected=[&]{ return editor.project().value("parts").toArray().at(editor.selectedPartIndex()).toObject(); };
        QVERIFY(activate(editor,"placeStation"));
        QTest::mouseClick(canvas,Qt::LeftButton,{},editor.viewportPoint({0,2}));
        QCOMPARE(selected().value("profile").toArray().size(),3);
        auto middle=[&]{return selected().value("profile").toArray().at(1).toObject();};
        QCOMPARE(field(middle(),"width"),2.);
        const auto snapshot=editor.project();
        drag(canvas,editor.viewportPoint({1,2}),editor.viewportPoint({1.5,2.5}));
        QCOMPARE(field(middle(),"width"),3.);
        QCOMPARE(field(middle(),"y"),2.5);
        QVERIFY(activate(editor,"undo"));
        QCOMPARE(editor.project(),snapshot);
        QVERIFY(activate(editor,"removeStation"));
        QCOMPARE(selected().value("profile").toArray().size(),2);
        QVERIFY(activate(editor,"addPipe"));
        QCOMPARE(selected().value("kind").toString(),QString("pipe"));
        QCOMPARE(field(selected(),"bend"),45.);
        QCOMPARE(field(selected(),"x"),0.);
        QCOMPARE(field(selected(),"y"),.5);
        QCOMPARE(field(selected().value("profile").toArray().at(0).toObject(),"width"),.32);
        QVERIFY(activate(editor,"addFairing"));
        QVERIFY(selected().value("front").toBool());
        QCOMPARE(field(selected().value("profile").toArray().at(1).toObject(),"y"),1.);
        QVERIFY(activate(editor,"addPanel"));
        QCOMPARE(selected().value("vertices").toArray().size(),4);
        QCOMPARE(selected().value("material").toObject().value("shape").toString(),QString("Flat Smooth"));
        QVERIFY(activate(editor,"addStation"));
        QCOMPARE(selected().value("vertices").toArray().size(),5);
        QVERIFY(activate(editor,"removeStation"));
        QCOMPARE(selected().value("vertices").toArray().size(),4);
        auto beforeMeasure=editor.project();
        QVERIFY(activate(editor,"measure"));
        drag(canvas,editor.viewportPoint({0,0}),editor.viewportPoint({3,4}));
        QCOMPARE(editor.project(),beforeMeasure);
        QVERIFY(editor.findChild<QLabel *>("partStatus")->text().contains("5 m"));
        QString error;
        QVERIFY2(!NativePartProject::load(QJsonDocument(editor.project()).toJson(),&error).isEmpty(),qPrintable(error));
    }

    void assemblyTreeGroupingAndClipboardRoundTrip()
    {
        NativePartEditor editor;
        auto *list=editor.findChild<QListWidget *>("partList");
        auto *tree=editor.findChild<QTreeWidget *>("assemblyTree");
        QVERIFY(list && tree);
        QVERIFY(activate(editor,"addComponent"));
        QCOMPARE(tree->topLevelItemCount(),2);
        auto cs=[&]{return editor.project().value("components").toArray();};
        QCOMPARE(cs().size(),2);
        QCOMPARE(field(cs().at(1).toObject(),"y"),6.25);
        QVERIFY(activate(editor,"addTank"));
        QCOMPARE(cs().at(1).toObject().value("memberIds").toArray().size(),2);
        list->setCurrentRow(1,QItemSelectionModel::ClearAndSelect);
        list->item(2)->setSelected(true);
        QVERIFY(activate(editor,"groupParts"));
        auto groups=[&]{return editor.project().value("groups").toArray();};
        QCOMPARE(groups().size(),1);
        QVERIFY(activate(editor,"mirrorPart"));
        QVERIFY(groups().at(0).toObject().value("mirror").toBool());
        QVERIFY(activate(editor,"rotateForward"));
        QCOMPARE(field(groups().at(0).toObject(),"rotation"),90.);
        const auto original=editor.project();
        QVERIFY(activate(editor,"duplicatePart"));
        QCOMPARE(groups().size(),2);
        QCOMPARE(editor.project().value("parts").toArray().size(),5);
        QCOMPARE(cs().at(1).toObject().value("memberIds").toArray().size(),4);
        QCOMPARE(field(groups().at(1).toObject(),"x"),field(groups().at(0).toObject(),"x")+.25);
        QVERIFY(groups().at(0).toObject().value("id")!=groups().at(1).toObject().value("id"));
        QString error;
        QVERIFY2(!NativePartProject::load(QJsonDocument(editor.project()).toJson(),&error).isEmpty(),qPrintable(error));
        QVERIFY(activate(editor,"undo"));QCOMPARE(editor.project(),original);
        QVERIFY(activate(editor,"ungroupParts"));
        QVERIFY(groups().isEmpty());
        QVERIFY(editor.project().value("parts").toArray().at(1).toObject().value("mirror").toBool());
        QVERIFY(activate(editor,"deletePart"));
        QCOMPARE(editor.project().value("parts").toArray().size(),1);
        QCOMPARE(cs().at(1).toObject().value("memberIds").toArray().size(),0);
        QVERIFY(activate(editor,"undo"));
        QVERIFY(activate(editor,"undo"));
        QCOMPARE(editor.project(),original);
        QVERIFY(activate(editor,"addFolder"));
        QCOMPARE(tree->topLevelItemCount(),3);
        QVERIFY(activate(editor,"deletePart"));
        QCOMPARE(editor.project(),original);
    }

    void referenceTransformPreviewExportAndDraft()
    {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        const auto draft = temp.filePath("draft.sfsproj");
        const auto png = temp.filePath("reference.png");
        QImage image(80, 40, QImage::Format_ARGB32);
        image.fill(QColor("#d22377"));
        QVERIFY(image.save(png));
        QJsonObject snapshot;
        {
            NativePartEditor editor;
            editor.enableDraftRecovery(draft);
            editor.resize(1450, 960);
            editor.show();
            QCoreApplication::processEvents();
            auto *canvas = editor.findChild<QWidget *>("partCanvas");
            QVERIFY(canvas);
            QString error;
            QVERIFY(editor.exportPng(temp.filePath("before.png"),112,&error));
            QVERIFY2(editor.importReference(png,&error),qPrintable(error));
            auto ref = [&] { return editor.project().value("reference").toObject(); };
            QCOMPARE(field(ref(),"opacity"), .5);
            QVERIFY(std::abs(field(ref(),"width") - 2 * field(ref(),"height")) < .0002);
            QVERIFY(activate(editor,"moveReference"));
            drag(canvas,editor.viewportPoint({0,2}),editor.viewportPoint({.5,2.5}));
            QCOMPARE(field(ref(),"x"), .5);
            QCOMPARE(field(ref(),"y"), 2.5);
            const auto before = ref();
            const double w = field(before,"width"), h = field(before,"height");
            drag(canvas,editor.viewportPoint({.5+w/2,2.5+h/2}),editor.viewportPoint({.5+w,2.5+h}),Qt::AltModifier);
            QVERIFY(std::abs(field(ref(),"width") - 1.5*w) < .02);
            QVERIFY(std::abs(field(ref(),"height") - .75*w) < .02);
            QVERIFY(activate(editor,"undo"));
            QCOMPARE(ref(), before);
            QVERIFY(activate(editor,"referenceForward"));
            QCOMPARE(field(ref(),"rotation"),90.);
            QVERIFY(activate(editor,"referenceVisible"));
            QVERIFY(!ref().value("visible").toBool());
            QVERIFY(activate(editor,"undo"));
            QVERIFY(ref().value("visible").toBool());
            QVERIFY(activate(editor,"moveReference"));
            QTest::keyClick(canvas,Qt::Key_Delete);
            QVERIFY(ref().isEmpty());
            QCOMPARE(editor.project().value("parts").toArray().size(),1);
            QVERIFY(activate(editor,"undo"));
            snapshot = editor.project();
            auto *transparency = editor.findChild<QDoubleSpinBox *>("partsTransparency");
            QVERIFY(transparency);
            transparency->setValue(100);
            const auto withReference = canvas->grab().toImage();
            QVERIFY(activate(editor,"referenceVisible"));
            QVERIFY(withReference != canvas->grab().toImage());
            QVERIFY(activate(editor,"undo"));
            QVERIFY(activate(editor,"interiorPreview"));
            QCOMPARE(editor.project(),snapshot);
            QVERIFY(editor.exportPng(temp.filePath("after.png"),112,&error));
            QCOMPARE(QImage(temp.filePath("before.png")), QImage(temp.filePath("after.png")));
        }
        NativePartEditor reopened;
        reopened.enableDraftRecovery(draft);
        QCOMPARE(reopened.project(),snapshot);
        QVERIFY(!activate(reopened,"undo"));
    }

    void componentSelectionAndConnectionOverlay()
    {
        NativePartEditor editor;
        editor.resize(1450,960);
        editor.show();
        QCoreApplication::processEvents();
        QVERIFY(activate(editor,"addComponent"));
        QCOMPARE(editor.selectedComponentIds().size(),1);
        auto *list = editor.findChild<QListWidget *>("partList");
        auto *canvas = editor.findChild<QWidget *>("partCanvas");
        QVERIFY(list && canvas);
        list->item(0)->setSelected(true);
        QCOMPARE(editor.selectedComponentIds().size(),2);
        auto *tree = editor.findChild<QTreeWidget *>("assemblyTree");
        QVERIFY(tree);
        tree->setCurrentItem(tree->topLevelItem(0),0,QItemSelectionModel::ClearAndSelect);
        tree->topLevelItem(1)->setSelected(true);
        QCOMPARE(editor.selectedComponentIds().size(),2);
        QCOMPARE(selectedRows(*list).size(),2);
        const auto before = canvas->grab().toImage();
        const auto project = editor.project();
        const QJsonArray points{QJsonObject{{"x",-.75},{"y",2}},QJsonObject{{"x",.75},{"y",2}}};
        editor.setConnectionOverlay({{"overlays",QJsonObject{{"points",points}}}});
        QVERIFY(canvas->grab().toImage() != before);
        editor.setConnectionOverlay({});
        QCOMPARE(canvas->grab().toImage(),before);
        QCOMPARE(editor.project(),project);
    }

    void importAssembliesRemapsMotionAndIsAtomic()
    {
        NativePartEditor editor;
        const auto original = editor.project();
        const QString path = QFINDTESTDATA("reference/mod/assembly-normalized.sfsproj");
        QVERIFY(!path.isEmpty());
        QString error;
        QVERIFY(!editor.importComponents({path,path+".missing"},&error));
        QVERIFY(!error.isEmpty());
        QCOMPARE(editor.project(),original);
        QVERIFY2(editor.importComponents({path,path},&error),qPrintable(error));
        const auto merged = editor.project();
        const auto parts = merged.value("parts").toArray(), cs = merged.value("components").toArray();
        const auto animation = merged.value("animation").toObject();
        const auto tracks = animation.value("tracks").toArray();
        auto steps = animation.value("sequence").toObject().value("steps").toArray();
        QCOMPARE(parts.size(),3);
        QCOMPARE(cs.size(),3);
        QCOMPARE(tracks.size(),2);
        QCOMPARE(steps.size(),2);
        QVERIFY(parts.at(1).toObject().value("id") != parts.at(2).toObject().value("id"));
        QVERIFY(cs.at(1).toObject().value("id") != cs.at(2).toObject().value("id"));
        for (int row = 1; row <= 2; ++row) {
            auto p = parts.at(row).toObject(), c = cs.at(row).toObject();
            QVERIFY(c.value("memberIds").toArray().contains(p.value("id")));
            QCOMPARE(field(p,"y"), 4.25 * row);
            QCOMPARE(tracks.at(row-1).toObject().value("componentId"),c.value("id"));
            QCOMPARE(steps.at(row-1).toObject().value("componentId"),c.value("id"));
            QCOMPARE(field(tracks.at(row-1).toObject(),"y"),field(p,"y")+.7);
            QVERIFY(!c.contains("folderId"));
            QVERIFY(c.value("gameModules").toObject().contains("engine"));
        }
        QVERIFY(activate(editor,"undo"));
        QCOMPARE(editor.project(),original);
        QVERIFY(activate(editor,"redo"));
        QCOMPARE(editor.project(),merged);
    }

    void moveLayerAboveCoverAndPreviewInterior()
    {
        NativePartEditor editor;
        editor.resize(1450,960);
        editor.show();
        QCoreApplication::processEvents();
        auto *list = editor.findChild<QListWidget *>("partList");
        auto *canvas = editor.findChild<QWidget *>("partCanvas");
        QVERIFY(list && canvas);
        QVERIFY(activate(editor,"addFairing"));
        auto p = editor.project();
        auto parts = p.value("parts").toArray();
        const auto tank = parts.at(0).toObject().value("id");
        auto cover = parts.at(1).toObject();
        cover["x"] = 0;
        cover["y"] = 0;
        parts[1] = cover;
        p["parts"] = parts;
        QVERIFY(editor.applyExternalProject(p,"cover"));
        const auto point = editor.viewportPoint({0,.5});
        drag(canvas,point,point);
        QCOMPARE(editor.selectedPartIndex(),1);
        QVERIFY(activate(editor,"interiorPreview"));
        drag(canvas,point,point);
        QCOMPARE(editor.selectedPartIndex(),0);
        QCOMPARE(editor.project(),p);
        QVERIFY(activate(editor,"interiorPreview"));
        QVERIFY(activate(editor,"frontPart"));
        QCOMPARE(editor.selectedPartIndex(),1);
        QCOMPARE(editor.project().value("parts").toArray().last().toObject().value("id"),tank);
        QVERIFY(editor.project().value("parts").toArray().last().toObject().value("front").toBool());
        QVERIFY(activate(editor,"undo"));
        QCOMPARE(editor.project(),p);
    }

    void canvasRotationPipeBendAndBrush()
    {
        NativePartEditor editor;
        editor.resize(1450,960);
        editor.show();
        QCoreApplication::processEvents();
        auto *canvas = editor.findChild<QWidget *>("partCanvas");
        auto *line = editor.findChild<QDoubleSpinBox *>("brushWidth");
        QVERIFY(canvas && line);
        const auto original = editor.project();
        const auto grip = editor.viewportPoint({0,4}) - QPoint(0,30);
        drag(canvas,grip,editor.viewportPoint({-2,0}),Qt::ShiftModifier);
        QCOMPARE(field(firstPart(editor),"rotation"),90.);
        QVERIFY(activate(editor,"undo"));
        QCOMPARE(editor.project(),original);
        QVERIFY(activate(editor,"addPipe"));
        const auto initial = editor.project();
        const auto pipe = initial.value("parts").toArray().last().toObject();
        const auto profile = pipe.value("profile").toArray();
        const auto tip = NativePartRenderer::worldPoint(pipe,QPointF(0,field(profile.last().toObject(),"y")));
        const QPointF vertical(field(pipe,"x"),field(pipe,"y")+1.);
        drag(canvas,editor.viewportPoint(tip),editor.viewportPoint(vertical),Qt::ShiftModifier);
        QCOMPARE(field(editor.project().value("parts").toArray().last().toObject(),"bend"),0.);
        QVERIFY(activate(editor,"undo"));
        QCOMPARE(editor.project(),initial);
        QVERIFY(activate(editor,"undo"));
        line->setValue(.12);
        QVERIFY(activate(editor,"placeBrush"));
        drag(canvas,editor.viewportPoint({-.25,1}),editor.viewportPoint({.25,2}));
        QCOMPARE(decals(editor).size(),1);
        QCOMPARE(field(decals(editor).first().toObject(),"lineWidth"),.12);
        QVERIFY(activate(editor,"undo"));
        QCOMPARE(editor.project(),original);
    }

    void mirrorAndStationMaterialControls()
    {
        NativePartEditor editor;
        QVERIFY(activate(editor,"mirrorPart"));
        auto *guide = editor.findChild<QAbstractButton *>("symmetryGuide");
        auto *station = editor.findChild<QComboBox *>("profileStation");
        QVERIFY(guide && station && guide->isChecked());
        station->setCurrentIndex(0);
        auto setMode = [&](int mode, bool value) {
            bool visited = false;
            QTimer::singleShot(0,&editor,[&] {
                auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
                if (!dialog)
                    return;
                auto *scope = dialog->findChild<QComboBox *>("materialScope");
                auto *check = dialog->findChild<QCheckBox *>(mode == 1 ? "materialFollow" : "materialLocal");
                if (scope && check && scope->count() > mode) {
                    scope->setCurrentIndex(mode);
                    check->setChecked(value);
                    visited = true;
                }
                dialog->accept();
            });
            return activate(editor,"editMaterial") && visited;
        };
        QVERIFY(setMode(1,true));
        QVERIFY(firstPart(editor).value("mirrorMaterial").toObject().value("follow").toBool());
        QVERIFY(setMode(2,true));
        QVERIFY(firstPart(editor).value("profile").toArray().first().toObject().contains("material"));
        QVERIFY(setMode(2,false));
        QVERIFY(!firstPart(editor).value("profile").toArray().first().toObject().contains("material"));
    }

    void browserParityForNewShapesAssemblyMergingAndLayers()
    {
        // Captured by exercising addPart, importComponents and movePartLayer in a fresh
        // instance of the original web editor with its actual catalog and renderer.
        const auto expected = browserProject("original-actions.json");
        QVERIFY(!expected.isEmpty());
        NativePartEditor editor;
        QVERIFY(activate(editor,"addPipe"));
        QVERIFY(activate(editor,"addFairing"));
        QVERIFY(activate(editor,"addPanel"));
        QCOMPARE(comparableProject(editor.project()),comparableProject(expected.value("shapes").toObject()));
        QVERIFY(activate(editor,"newProject"));
        const QString path = QFINDTESTDATA("reference/mod/assembly-normalized.sfsproj");
        QString error;
        QVERIFY2(editor.importComponents({path,path},&error),qPrintable(error));
        QCOMPARE(comparableProject(editor.project()),comparableProject(expected.value("merged").toObject()));
        QVERIFY(activate(editor,"newProject"));
        QVERIFY(activate(editor,"addFairing"));
        auto *list = editor.findChild<QListWidget *>("partList");
        QVERIFY(list);
        list->setCurrentRow(0,QItemSelectionModel::ClearAndSelect);
        QVERIFY(activate(editor,"frontPart"));
        QCOMPARE(comparableProject(editor.project()),comparableProject(expected.value("layers").toObject()));
    }

    void drawPanelMaskAndSplitSelectedEdge()
    {
        NativePartEditor editor;
        editor.resize(1450,960);
        editor.show();
        QCoreApplication::processEvents();
        auto *canvas = editor.findChild<QWidget *>("partCanvas");
        QVERIFY(canvas);
        QVERIFY(activate(editor,"addPanel"));
        QVERIFY(activate(editor,"zoomFit"));
        auto panel = [&] { return editor.project().value("parts").toArray().last().toObject(); };
        const auto initial = editor.project();
        const double x = field(panel(),"x"), y = field(panel(),"y");
        QVERIFY(activate(editor,"placePanelMask"));
        QTest::keyClick(canvas,Qt::Key_Delete);
        QCOMPARE(editor.project(),initial);
        drag(canvas,editor.viewportPoint({x-.25,y+.25}),editor.viewportPoint({x+.25,y+.5}));
        const auto masks = panel().value("panelMasks").toArray();
        QCOMPARE(masks.size(),1);
        QCOMPARE(masks.first().toObject(),(QJsonObject{{"x",-.25},{"y",.25},{"width",.5},{"height",.25}}));
        auto *maskList = editor.findChild<QComboBox *>("panelMaskList");
        QVERIFY(maskList);
        QCOMPARE(maskList->currentIndex(),1);
        drag(canvas,editor.viewportPoint({x+.5,y+.5}),editor.viewportPoint({x,y}));
        QCOMPARE(maskList->currentIndex(),2);
        QVERIFY(activate(editor,"placePanelMask"));
        QVERIFY(editor.findChild<QAbstractButton *>("selectPart")->isChecked());
        QVERIFY(activate(editor,"removePanelMask"));
        QCOMPARE(panel().value("panelMasks").toArray(),masks);
        QVERIFY(activate(editor,"undo"));
        QCOMPARE(panel().value("panelMasks").toArray().size(),2);
        QVERIFY(activate(editor,"undo"));
        QVERIFY(activate(editor,"undo"));
        QCOMPARE(editor.project(),initial);
        QVERIFY(activate(editor,"selectPart"));
        const auto edge = editor.viewportPoint({x-.75,y+.375});
        drag(canvas,edge,edge);
        QVERIFY(activate(editor,"addStation"));
        QCOMPARE(panel().value("vertices").toArray().size(),5);
        const auto added = panel().value("vertices").toArray().at(1).toObject();
        QCOMPARE(field(added,"x"),-.75);
        QCOMPARE(field(added,"y"),.375);
    }

    void originalKeyboardToolsAndAssemblyRename()
    {
        NativePartEditor editor;
        editor.resize(1350,900);
        editor.show();
        QCoreApplication::processEvents();
        auto *canvas=editor.findChild<QWidget *>("partCanvas");
        QVERIFY(canvas);
        canvas->setFocus();
        for (auto [key,name] : QList<QPair<Qt::Key,QString>>{
            {Qt::Key_Q,"boxSelect"},{Qt::Key_A,"placeStation"},{Qt::Key_R,"placeRectangle"},
            {Qt::Key_C,"placeCircle"},{Qt::Key_L,"placeLine"},{Qt::Key_B,"placeBrush"},
            {Qt::Key_M,"measure"},{Qt::Key_H,"pan"},{Qt::Key_V,"selectPart"}}) {
            QTest::keyClick(canvas,key);
            QVERIFY2(editor.findChild<QAbstractButton *>(name)->isChecked(),qPrintable(name));
        }
        QTest::keyClick(canvas,Qt::Key_C,Qt::ShiftModifier);
        QVERIFY(editor.findChild<QAbstractButton *>("placeCircle")->isChecked());
        QTest::keyClick(canvas,Qt::Key_Escape);
        QVERIFY(editor.findChild<QAbstractButton *>("selectPart")->isChecked());
        QVERIFY(activate(editor,"addComponent"));
        QVERIFY(activate(editor,"addTank"));
        const auto before=editor.project();
        QTest::keyClick(canvas,Qt::Key_Z,Qt::ControlModifier);
        QVERIFY(editor.project()!=before);
        QTest::keyClick(canvas,Qt::Key_Y,Qt::ControlModifier);
        QCOMPARE(editor.project(),before);
        QTimer::singleShot(0,&editor,[] {
            if (auto *dialog=qobject_cast<QInputDialog *>(QApplication::activeModalWidget())) {
                dialog->setTextValue("Renamed assembly");
                dialog->accept();
            }
        });
        QTest::keyClick(canvas,Qt::Key_F2);
        QCOMPARE(editor.project().value("components").toArray().last().toObject().value("name").toString(),QString("Renamed assembly"));
        QCOMPARE(editor.project().value("parts"),before.value("parts"));
        // The offscreen platform has no window manager to reactivate the parent after a modal dialog.
        QVERIFY(activate(editor,"undo"));
        QCOMPARE(editor.project(),before);
        QVERIFY(activate(editor,"redo"));
        QVERIFY(editor.project()!=before);
    }

    void externalCommandsPreserveSelectionAndExtensions()
    {
        NativePartEditor editor;
        QVERIFY(activate(editor,"addTank"));
        auto initial=editor.project();
        const int index=editor.selectedPartIndex();
        auto incoming=initial; auto a=incoming.value("parts").toArray();
        auto part=a.takeAt(index).toObject(); part["vendor"]=QJsonObject{{"id",17}};
        a.prepend(part); incoming["parts"]=a;
        QString error;
        QVERIFY2(editor.applyExternalProject(incoming,"test",&error),qPrintable(error));
        QCOMPARE(editor.selectedPartIndex(),0);
        QCOMPARE(editor.project(),incoming);
        a.append(part); incoming["parts"]=a;
        QVERIFY(!editor.applyExternalProject(incoming,"invalid",&error));
        QVERIFY(!error.isEmpty());
        QVERIFY(activate(editor,"undo"));
        QCOMPARE(editor.project(),initial);
        QCOMPARE(editor.selectedPartIndex(),index);
    }

    void importsLegacyV2AndKeepsUneditedFields()
    {
        QString error;
        const QJsonObject project = NativePartProject::load(legacyV2, &error);
        QVERIFY2(!project.isEmpty(), qPrintable(error));
        const QJsonArray parts = project.value(QStringLiteral("parts")).toArray();
        QCOMPARE(parts.size(), 1);
        QCOMPARE(field(parts.first().toObject(), QStringLiteral("x")), -1.25);
        const QJsonObject component = project.value(QStringLiteral("components")).toArray().first().toObject();
        QCOMPARE(component.value(QStringLiteral("gameModules")).toObject()
                     .value(QStringLiteral("futureModule")).toObject().value(QStringLiteral("value")).toString(),
                 QStringLiteral("keep"));
    }

    void assemblyDefaultsAndAnimationMatchOriginalImporter()
    {
        NativePartEditor editor;
        QString error;
        QVERIFY2(editor.openProject(QFINDTESTDATA("reference/mod/assembly-input.sfsproj"), &error),
                 qPrintable(error));
        // Captured from importProject with the shared catalog. Includes unsorted
        // duplicate keyframes, engine defaults and an unnamed assembly folder.
        const auto expected = browserProject("assembly-normalized.sfsproj");
        QVERIFY(!expected.isEmpty());
        QCOMPARE(editor.project(), expected);
        QCOMPARE(NativePartProject::load(QJsonDocument(expected).toJson(), &error), expected);

        auto component = expected.value("components").toArray().first().toObject();
        component.insert("gameModules", QJsonObject{{"fuel", QJsonObject{{"capacity", 22}, {"amount", 23}}}});
        auto invalid = expected;
        invalid.insert("components", QJsonArray{component});
        QVERIFY(NativePartProject::load(QJsonDocument(invalid).toJson(), &error).isEmpty());
        QVERIFY(!error.isEmpty());
    }

    void rejectsInvalidLegacyProject()
    {
        QString error;
        QByteArray invalid = legacyV1;
        invalid.replace("\"y\":2,\"width\":2", "\"y\":0,\"width\":2");
        QVERIFY(NativePartProject::load(invalid, &error).isEmpty());
        QVERIFY(!error.isEmpty());
        QVERIFY(NativePartProject::load(QByteArrayLiteral("{\"version\":3,\"parts\":[]}"), &error).isEmpty());
    }

    void openingAProjectStartsFreshHistoryOnlyOnSuccess()
    {
        NativePartEditor editor;
        const auto path = QFINDTESTDATA("reference/mod/legacy-v2.sfs-texture.json");
        const auto image = QFINDTESTDATA("reference/mod/sample-decal.png");
        QString error;
        QVERIFY2(editor.openProject(path, &error), qPrintable(error));
        const auto opened = editor.project();
        QVERIFY(!activate(editor, "undo"));
        QVERIFY(!activate(editor, "redo"));
        QVERIFY2(editor.importImageDecal(image, &error), qPrintable(error));
        const auto edited = editor.project();
        QVERIFY(!editor.openProject(image, &error));
        QCOMPARE(editor.project(), edited);
        QVERIFY(activate(editor, "undo"));
        QCOMPARE(editor.project(), opened);
        QVERIFY(!activate(editor, "undo"));
        QVERIFY2(editor.openProject(path, &error), qPrintable(error));
        QVERIFY(!activate(editor, "redo"));
        QVERIFY2(editor.importImageDecal(image, &error), qPrintable(error));
        QVERIFY2(editor.openProject(QFINDTESTDATA("reference/mod/mirror-test.sfsproj"), &error),
                 qPrintable(error));
        QVERIFY(!activate(editor, "undo"));
        QVERIFY(!activate(editor, "redo"));
        QCOMPARE(editor.project().value("parts").toArray().size(), 2);
    }

    void openingLargeProjectBatchesPartViewUpdates()
    {
        NativePartEditor editor;
        auto *list = editor.findChild<QListWidget *>("partList");
        auto *tree = editor.findChild<QTreeWidget *>("assemblyTree");
        QVERIFY(list && tree);
        QSignalSpy listInserted(list->model(), &QAbstractItemModel::rowsInserted);
        QSignalSpy treeInserted(tree->model(), &QAbstractItemModel::rowsInserted);

        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        auto project = NativePartProject::makeDefault();
        const auto prototype = project.value("parts").toArray().first().toObject();
        QJsonArray parts, members;
        for (int number = 1; number <= 96; ++number) {
            auto part = prototype;
            const auto id = QStringLiteral("test-part-%1").arg(number);
            part["id"] = id;
            part["name"] = id;
            parts.append(part);
            members.append(id);
        }
        project["parts"] = parts;
        project["components"] = QJsonArray{
            QJsonObject{{"id", "test-assembly"}, {"name", "Assembly"}, {"memberIds", members},
                        {"x", 0}, {"y", 0}, {"rotation", 0}, {"folderId", "test-folder"}}};
        project["assemblyFolders"] = QJsonArray{
            QJsonObject{{"id", "test-folder"}, {"name", "Folder"}, {"collapsed", true}}};
        QFile file(temp.filePath("large-project.json"));
        QVERIFY(file.open(QIODevice::WriteOnly));
        const auto bytes = QJsonDocument(project).toJson();
        QCOMPARE(file.write(bytes), bytes.size());
        file.close();

        QString error;
        QVERIFY2(editor.openProject(file.fileName(), &error), qPrintable(error));
        QCOMPARE(listInserted.count(), 1);
        QCOMPARE(treeInserted.count(), 1);
        QCOMPARE(list->count(), parts.size());
        QCOMPARE(list->item(95)->text(), QStringLiteral("test-part-96"));
        QCOMPARE(tree->topLevelItemCount(), 1);
        auto *folder = tree->topLevelItem(0);
        QVERIFY(!folder->isExpanded());
        QCOMPARE(folder->childCount(), 1);
        QCOMPARE(folder->child(0)->childCount(), parts.size());

        QSignalSpy listRemoved(list->model(), &QAbstractItemModel::rowsRemoved);
        QVERIFY2(editor.openProject(QFINDTESTDATA("reference/mod/legacy-v2.sfs-texture.json"), &error),
                 qPrintable(error));
        QCOMPARE(listRemoved.count(), 1);
        QCOMPARE(list->count(), 1);
        QCOMPARE(list->item(0)->text(), QStringLiteral("主油箱"));
    }

    void newProjectResetsHistoryAndStartsWithTankTemplate()
    {
        NativePartEditor editor;
        QString error;
        const auto image = QFINDTESTDATA("reference/mod/sample-decal.png");
        QVERIFY2(editor.openProject(QFINDTESTDATA("reference/mod/mirror-test.sfsproj"), &error),
                 qPrintable(error));
        QVERIFY2(editor.importImageDecal(image, &error), qPrintable(error));
        QVERIFY2(editor.importImageDecal(image, &error), qPrintable(error));
        QVERIFY(activate(editor, "undo")); // Both stacks now contain an edit.
        QVERIFY(activate(editor, "newProject"));
        const auto fresh = editor.project();
        QCOMPARE(fresh.value("parts").toArray().size(), 1);
        QCOMPARE(firstPart(editor).value("name").toString(), QStringLiteral("油箱零件"));
        QVERIFY(decals(editor).isEmpty());
        QVERIFY(!activate(editor, "undo"));
        QVERIFY(!activate(editor, "redo"));
        QVERIFY2(editor.importImageDecal(image, &error), qPrintable(error));
        QVERIFY(activate(editor, "undo"));
        QCOMPARE(editor.project(), fresh);
        QVERIFY(!activate(editor, "undo"));
    }

    void savesAndReopensDedicatedProjectFile()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        NativePartEditor editor;
        const QString input = dir.filePath(QStringLiteral("original.sfs-texture.json"));
        QVERIFY(writeFile(input, legacyV1));
        QString error;
        QVERIFY2(editor.openProject(input, &error), qPrintable(error));
        const QJsonObject expected = editor.project();
        auto *save = editor.findChild<QAbstractButton *>(QStringLiteral("saveProject"));
        QVERIFY(save);

        const bool previous = QCoreApplication::testAttribute(Qt::AA_DontUseNativeDialogs);
        QCoreApplication::setAttribute(Qt::AA_DontUseNativeDialogs);
        bool hasSuffix = false;
        QTimer::singleShot(0, &editor, [&] {
            auto *dialog = editor.findChild<QFileDialog *>();
            if (!dialog)
                return;
            hasSuffix = dialog->defaultSuffix() == QStringLiteral("sfsproj")
                && dialog->selectedFiles().value(0).endsWith(QStringLiteral(".sfsproj"));
            dialog->setDirectory(dir.path());
            dialog->selectFile(QStringLiteral("round-trip"));
            QMetaObject::invokeMethod(dialog, "accept");
            if (dialog->result() != QDialog::Accepted)
                dialog->reject();
        });
        save->click();
        QCoreApplication::setAttribute(Qt::AA_DontUseNativeDialogs, previous);
        QVERIFY(hasSuffix);

        const QString path = dir.filePath(QStringLiteral("round-trip.sfsproj"));
        QVERIFY(QFile::exists(path));
        NativePartEditor reopened;
        QVERIFY2(reopened.openProject(path, &error), qPrintable(error));
        QCOMPARE(reopened.project(), expected);
    }

    void legacyDragDecalUndoRedoAndExport()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = dir.filePath(QStringLiteral("legacy-v1.sfs-texture.json"));
        QVERIFY(writeFile(path, legacyV1));

        NativePartEditor editor;
        editor.resize(1280, 840);
        editor.show();
        QCoreApplication::processEvents();
        QString error;
        QVERIFY2(editor.openProject(path, &error), qPrintable(error));
        QCoreApplication::processEvents();
        QCOMPARE(editor.project().value(QStringLiteral("version")).toInt(), 2);
        const QJsonObject original = editor.project();
        QCOMPARE(decals(editor).size(), 1);
        auto *canvas = editor.findChild<QWidget *>(QStringLiteral("partCanvas"));
        QVERIFY(canvas);

        const QString beforePath = dir.filePath(QStringLiteral("before.png"));
        QVERIFY2(editor.exportPng(beforePath, 112, &error), qPrintable(error));
        const QImage before(beforePath);
        QCOMPARE(before.size(), QSize(228, 452));
        QCOMPARE(before.pixelColor(0, 0).alpha(), 0);

        drag(canvas, editor.viewportPoint(QPointF(0, 1.5)), editor.viewportPoint(QPointF(0.5, 1.75)));
        QCOMPARE(field(firstPart(editor), QStringLiteral("x")), 0.5);
        QCOMPARE(field(firstPart(editor), QStringLiteral("y")), 0.25);
        const QJsonObject moved = editor.project();

        QVERIFY(activate(editor, QStringLiteral("placeRectangle")));
        drag(canvas, editor.viewportPoint(QPointF(0, 1.25)), editor.viewportPoint(QPointF(1, 2.25)));
        QCOMPARE(decals(editor).size(), 2);
        const QJsonObject rectangle = decals(editor).last().toObject();
        QCOMPARE(rectangle.value(QStringLiteral("type")).toString(), QStringLiteral("rect"));
        QCOMPARE(field(rectangle, QStringLiteral("x")), 0.0);
        QCOMPARE(field(rectangle, QStringLiteral("y")), 1.5);
        QCOMPARE(field(rectangle, QStringLiteral("width")), 1.0);
        QCOMPARE(field(rectangle, QStringLiteral("height")), 1.0);
        QCOMPARE(rectangle.value(QStringLiteral("color")).toString(), QStringLiteral("#c7d4dc"));
        const QJsonObject withDecal = editor.project();
        compareDecalProject(withDecal, "original-after.sfs-texture.json", true);

        const QString afterPath = dir.filePath(QStringLiteral("after.png"));
        QVERIFY2(editor.exportPng(afterPath, 112, &error), qPrintable(error));
        const QImage after(afterPath);
        QCOMPARE(after.size(), QSize(228, 452));
        QVERIFY(before != after);
        QVERIFY(activate(editor, QStringLiteral("undo")));
        QCOMPARE(editor.project(), moved);
        QVERIFY(activate(editor, QStringLiteral("undo")));
        QCOMPARE(editor.project(), original);
        QVERIFY(activate(editor, QStringLiteral("redo")));
        QCOMPARE(editor.project(), moved);
        QVERIFY(activate(editor, QStringLiteral("redo")));
        QCOMPARE(editor.project(), withDecal);

        const QString redonePath = dir.filePath(QStringLiteral("redone.png"));
        QVERIFY2(editor.exportPng(redonePath, 112, &error), qPrintable(error));
        QCOMPARE(QImage(redonePath), after);
        compareOriginal(before, QStringLiteral("before"), 0.02);
        compareOriginal(after, QStringLiteral("after"), 0.02);
    }

    void mirrorBoxAndDragMatchBrowser()
    {
        NativePartEditor editor;
        editor.resize(1280, 840);
        editor.show();
        QCoreApplication::processEvents();
        QString error;
        QVERIFY2(editor.openProject(QFINDTESTDATA("reference/mod/mirror-test.sfsproj"), &error), qPrintable(error));
        auto *canvas = editor.findChild<QWidget *>("partCanvas");
        auto *list = editor.findChild<QListWidget *>("partList");
        QVERIFY(canvas && list);
        const auto box = [&](QPointF start, QPointF end) {
            QVERIFY(activate(editor, "boxSelect"));
            drag(canvas, editor.viewportPoint(start), editor.viewportPoint(end));
        };
        box({.6, 4.2}, {3.3, -.2});
        QCOMPARE(selectedRows(*list), QSet<int>{0});
        box({-2.3, 2.2}, {-1.7, 1.8});
        QVERIFY(selectedRows(*list).isEmpty());
        box({-3.2, 9.2}, {3.2, -.2});
        QCOMPARE(selectedRows(*list), (QSet<int>{0, 1}));
        drag(canvas, editor.viewportPoint({2, 1}), editor.viewportPoint({2.5, 1}));
        QCOMPARE(editor.project(), browserProject("mirrored-out.sfsproj"));
    }

    void mirroredDragUsesMovingOrFixedAxis()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString input = dir.filePath(QStringLiteral("mirrored.sfsproj"));
        QVERIFY(writeFile(input, mirroredAssembly));

        NativePartEditor editor;
        editor.resize(1280, 840);
        editor.show();
        QCoreApplication::processEvents();
        QString error;
        QVERIFY2(editor.openProject(input, &error), qPrintable(error));
        const auto original = editor.project();
        auto *canvas = editor.findChild<QWidget *>(QStringLiteral("partCanvas"));
        auto *list = editor.findChild<QListWidget *>(QStringLiteral("partList"));
        QVERIFY(canvas);
        QVERIFY(list);
        list->item(1)->setSelected(true);
        QCOMPARE(selectedRows(*list), (QSet<int>{0, 1}));

        // The reflected anchor starts at -2.1. It snaps to -1.5 after moving right,
        // taking the selected parts and their shared mirror axis with it.
        const QPoint start = editor.viewportPoint({-2.1, 1});
        const QPoint end = editor.viewportPoint({-1.6, 1});
        drag(canvas, start, end);
        auto project = editor.project();
        QCOMPARE(field(project.value("parts").toArray().at(0).toObject(), "x"), 2.7);
        QCOMPARE(field(project.value("parts").toArray().at(1).toObject(), "x"), 4.7);
        QCOMPARE(field(project.value("components").toArray().at(0).toObject(), "x"), 0.6);
        QVERIFY(activate(editor, QStringLiteral("undo")));
        QCOMPARE(editor.project(), original);

        // When only one member is selected its owning assembly stays put.
        list->setCurrentRow(0, QItemSelectionModel::ClearAndSelect);
        QCOMPARE(selectedRows(*list), QSet<int>{0});
        drag(canvas, start, end);
        project = editor.project();
        QCOMPARE(field(project.value("parts").toArray().at(0).toObject(), "x"), 1.5);
        QCOMPARE(field(project.value("parts").toArray().at(1).toObject(), "x"), 4.1);
        QCOMPARE(field(project.value("components").toArray().at(0).toObject(), "x"), 0.0);
    }

    void boxSelectionUsesDirectionVisibleInstancesAndModifiers()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString input = dir.filePath(QStringLiteral("box.sfsproj"));
        QVERIFY(writeFile(input, mirroredAssembly));

        NativePartEditor editor;
        editor.resize(1280, 840);
        editor.show();
        QCoreApplication::processEvents();
        QString error;
        QVERIFY2(editor.openProject(input, &error), qPrintable(error));
        auto *canvas = editor.findChild<QWidget *>(QStringLiteral("partCanvas"));
        auto *list = editor.findChild<QListWidget *>(QStringLiteral("partList"));
        auto *box = editor.findChild<QAbstractButton *>(QStringLiteral("boxSelect"));
        auto *select = editor.findChild<QAbstractButton *>(QStringLiteral("selectPart"));
        QVERIFY(canvas);
        QVERIFY(list);
        QVERIFY(box);
        QVERIFY(select);

        const QPoint a = editor.viewportPoint({-2.8, 0.5});
        const QPoint b = editor.viewportPoint({-1.4, 1.5});
        box->click();
        drag(canvas, a, b);
        QVERIFY(selectedRows(*list).isEmpty());
        QVERIFY(select->isChecked());

        box->click();
        drag(canvas, b, a);
        QCOMPARE(selectedRows(*list), QSet<int>{0});
        QVERIFY(select->isChecked());

        box->click();
        drag(canvas, editor.viewportPoint({-0.6, 0.1}), editor.viewportPoint({0.6, 1.4}));
        QVERIFY(selectedRows(*list).isEmpty());

        box->click();
        drag(canvas, editor.viewportPoint({-3.3, -0.2}), editor.viewportPoint({-0.95, 2.2}));
        QCOMPARE(selectedRows(*list), QSet<int>{0});

        box->click();
        drag(canvas, editor.viewportPoint({3, -0.2}), editor.viewportPoint({5.2, 2.2}), Qt::ShiftModifier);
        QCOMPARE(selectedRows(*list), (QSet<int>{0, 1}));

        box->click();
        const QPoint mirror = editor.viewportPoint({-2.1, 1});
        drag(canvas, mirror, mirror, Qt::ControlModifier);
        QCOMPARE(selectedRows(*list), QSet<int>{1});
        QVERIFY(box->isChecked());
    }

    void pngExportUsesFittedDensityInFileNameAndStatus()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString input = dir.filePath(QStringLiteral("wide.sfsproj"));
        QVERIFY(writeFile(input, wideTank));
        NativePartEditor editor;
        QString error;
        QVERIFY2(editor.openProject(input, &error), qPrintable(error));
        auto *exportButton = editor.findChild<QAbstractButton *>(QStringLiteral("exportPng"));
        auto *status = editor.findChild<QLabel *>(QStringLiteral("partStatus"));
        QVERIFY(exportButton);
        QVERIFY(status);

        const bool previous = QCoreApplication::testAttribute(Qt::AA_DontUseNativeDialogs);
        QCoreApplication::setAttribute(Qt::AA_DontUseNativeDialogs);
        QString suggestedName;
        QTimer::singleShot(0, &editor, [&] {
            auto *dialog = editor.findChild<QFileDialog *>();
            if (!dialog)
                return;
            suggestedName = QFileInfo(dialog->selectedFiles().value(0)).fileName();
            dialog->setDirectory(dir.path());
            dialog->selectFile(suggestedName);
            QMetaObject::invokeMethod(dialog, "accept");
            if (dialog->result() != QDialog::Accepted)
                dialog->reject();
        });
        exportButton->click();
        QCoreApplication::setAttribute(Qt::AA_DontUseNativeDialogs, previous);

        QCOMPARE(suggestedName, QStringLiteral("wide-density-81pxm.png"));
        const QImage png(dir.filePath(suggestedName));
        QCOMPARE(png.size(), QSize(8104, 85));
        QVERIFY(status->text().contains(QStringLiteral("8104 × 85")));
        QVERIFY(status->text().contains(QStringLiteral("112 → 81 px/m")));
    }

    void imageDecalUsesOriginalPlacementAndCanBeUndone()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto external = qEnvironmentVariable("SFS_EDITOR_WEB_PARITY");
        const QDir web(external.isEmpty() ? QFINDTESTDATA("reference/mod") : external);
        const auto imagePath = web.filePath("sample-decal.png");
        const auto projectPath = web.filePath("legacy-v2.sfs-texture.json");
        NativePartEditor editor;
        QString error;
        QVERIFY2(editor.openProject(projectPath, &error), qPrintable(error));
        const QJsonObject before = editor.project();
        const QString beforePath = dir.filePath(QStringLiteral("v2.png"));
        QVERIFY2(editor.exportPng(beforePath, 112, &error), qPrintable(error));
        compareOriginal(QImage(beforePath), "v2", 0.02);
        QVERIFY2(editor.importImageDecal(imagePath, &error), qPrintable(error));
        QCOMPARE(decals(editor).size(), 2);
        const QJsonObject image = decals(editor).last().toObject();
        QCOMPARE(image.value(QStringLiteral("type")).toString(), QStringLiteral("image"));
        QCOMPARE(field(image, QStringLiteral("x")), 0.0);
        QCOMPARE(field(image, QStringLiteral("y")), 2.0);
        QCOMPARE(field(image, QStringLiteral("width")), 1.6);
        QCOMPARE(field(image, QStringLiteral("height")), 1.2);

        const QString path = dir.filePath(QStringLiteral("image.png"));
        QVERIFY2(editor.exportPng(path, 112, &error), qPrintable(error));
        const QImage exported(path);
        QCOMPARE(exported.size(), QSize(228, 452));
        compareDecalProject(editor.project(), "original-with-image.sfs-texture.json", false);
        compareOriginal(exported, "image", 0.25);
        QVERIFY(activate(editor, QStringLiteral("undo")));
        QCOMPARE(editor.project(), before);
    }

private:
    static void compareOriginal(const QImage &image, const QString &label,
                                double maxMeanError)
    {
        const QString root = qEnvironmentVariable("SFS_EDITOR_WEB_PARITY");
        const QDir folder(root.isEmpty() ? QFINDTESTDATA("reference/mod") : root);
        // The browser renders the same pixels for both translated one-part fixtures.
        const QString ref = root.isEmpty() && label == "v2" ? QStringLiteral("before") : label;
        const QImage web(folder.filePath(QStringLiteral("original-%1.png").arg(ref)));
        QVERIFY(!web.isNull());
        QCOMPARE(image.size(), web.size());
        if (!root.isEmpty())
            QVERIFY(image.save(folder.filePath(QStringLiteral("native-%1.png").arg(label))));
        const auto [mean, differingCoverage] = compareRgba(image, web);
        qInfo().nospace() << label << " mean premultiplied RGBA error " << mean
                         << "/255, alpha coverage difference " << differingCoverage << "%";
        QVERIFY(mean <= maxMeanError);
        QCOMPARE(differingCoverage, 0.0);
    }
};

QTEST_MAIN(NativePartEditorTest)
#include "nativeparteditor_test.moc"
