#include "blueprintfiles.h"
#include "blueprintinterstages.h"
#include "nativeblueprintdocument.h"
#include "nativeblueprinteditor.h"

#include <QAbstractButton>
#include <QDialog>
#include <QDir>
#include <QTimer>
#include <QFile>
#include <QFileInfo>
#include <QItemSelectionModel>
#include <QJsonArray>
#include <QLineEdit>
#include <QListWidget>
#include <QMouseEvent>
#include <QTemporaryDir>
#include <QtTest>

namespace {

const QByteArray versionText = QByteArrayLiteral("\"1.5.10.2\"\n");

QByteArray read(const QString &path)
{
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray{};
}

void mouse(QWidget *widget, QEvent::Type type, const QPoint &point,
           Qt::MouseButton button, Qt::MouseButtons buttons)
{
    QMouseEvent event(type, QPointF(point), QPointF(widget->mapToGlobal(point)),
                      button, buttons, Qt::NoModifier);
    QCoreApplication::sendEvent(widget, &event);
}

void drag(QWidget *widget, const QPoint &from, const QPoint &to)
{
    mouse(widget, QEvent::MouseButtonPress, from, Qt::LeftButton, Qt::LeftButton);
    mouse(widget, QEvent::MouseMove, (from + to) / 2, Qt::NoButton, Qt::LeftButton);
    mouse(widget, QEvent::MouseMove, to, Qt::NoButton, Qt::LeftButton);
    mouse(widget, QEvent::MouseButtonRelease, to, Qt::LeftButton, Qt::NoButton);
}

bool press(NativeBlueprintEditor &editor, const char *name)
{
    auto *button = editor.findChild<QAbstractButton *>(QString::fromLatin1(name));
    if (!button || !button->isEnabled())
        return false;
    button->click();
    QCoreApplication::processEvents();
    return true;
}

bool edit(NativeBlueprintEditor &editor, const char *name, const QString &value)
{
    auto *input = editor.findChild<QLineEdit *>(QString::fromLatin1(name));
    if (!input || !input->isEnabled())
        return false;
    input->setFocus();
    input->setText(value);
    QTest::keyClick(input, Qt::Key_Return);
    QCoreApplication::processEvents();
    return true;
}

QJsonObject part(const NativeBlueprintEditor &editor, int index)
{
    return editor.blueprint().value(QStringLiteral("parts")).toArray().at(index).toObject();
}

QJsonArray indexes(const NativeBlueprintEditor &editor)
{
    QJsonArray result;
    for (const QJsonValue &row : editor.blueprint().value(QStringLiteral("stages")).toArray())
        result.append(row.toObject().value(QStringLiteral("partIndexes")));
    return result;
}

struct SavedBlueprint
{
    QString folder;
    QByteArray blueprint;
    QByteArray version;
};

SavedBlueprint save(const NativeBlueprintEditor &editor, const QString &parent, QString *error)
{
    SavedBlueprint result;
    if (QDir().mkpath(parent) && editor.exportBlueprint(parent, &result.folder, error)) {
        const QDir dir(result.folder);
        result.blueprint = read(dir.filePath(QStringLiteral("Blueprint.txt")));
        result.version = read(dir.filePath(QStringLiteral("Version.txt")));
    }
    return result;
}

} // namespace

class NativeBlueprintEditorTest : public QObject
{
    Q_OBJECT

private slots:
    void oldSaveDragEditStageUndoRedoAndExport()
    {
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const QString browser = qEnvironmentVariable("SFS_BLUEPRINT_WEB_PARITY");
        const QDir artifacts(browser.isEmpty() ? directory.path() : browser);
        const QDir reference(QFINDTESTDATA("reference/blueprint"));
        const QDir source(browser.isEmpty() ? reference.path() : artifacts.filePath("legacy-blueprint"));

        NativeBlueprintEditor editor;
        editor.resize(1400, 900);
        editor.show();
        QCoreApplication::processEvents();

        QString error;
        QVERIFY2(editor.openBlueprint(source.filePath(QStringLiteral("Blueprint.txt")),
                                      source.filePath(QStringLiteral("Version.txt")), &error), qPrintable(error));
        const QJsonObject initial = editor.blueprint();
        QCOMPARE(initial.value(QStringLiteral("parts")).toArray().size(), 3);
        const auto opened = save(editor, artifacts.filePath(QStringLiteral("native-opened")), &error);
        QVERIFY2(!opened.blueprint.isEmpty(), qPrintable(error));
        QCOMPARE(opened.version, versionText);
        QCOMPARE(opened.blueprint, read(reference.filePath("opened.txt")));
        QVERIFY(opened.blueprint.startsWith("\xef\xbb\xbf"));
        QVERIFY(opened.blueprint.contains("9007199254740993"));
        QVERIFY(opened.blueprint.contains("1.25e-4"));
        QVERIFY(opened.blueprint.contains("1e+07"));

        auto *list = editor.findChild<QListWidget *>(QStringLiteral("blueprintParts"));
        auto *canvas = editor.findChild<QWidget *>(QStringLiteral("blueprintCanvas"));
        QVERIFY(list);
        QVERIFY(canvas);
        list->setCurrentRow(0, QItemSelectionModel::ClearAndSelect);
        QVERIFY(press(editor, "blueprintSnap"));
        drag(canvas, editor.viewportPoint(QPointF(0, 2)), editor.viewportPoint(QPointF(0.5, 2.75)));
        const auto moved = part(editor, 0).value(QStringLiteral("p")).toObject();
        QCOMPARE(moved.value(QStringLiteral("x")).toDouble(), 0.5);
        QCOMPARE(moved.value(QStringLiteral("y")).toDouble(), 1.75);

        QVERIFY(edit(editor, "blueprintRotation", QStringLiteral("22.5")));
        QCOMPARE(part(editor, 0).value(QStringLiteral("o")).toObject().value(QStringLiteral("z")).toDouble(), 22.5);
        QVERIFY(edit(editor, "blueprintParameter-N-fuel_percent", QStringLiteral("0.375")));
        QCOMPARE(part(editor, 0).value(QStringLiteral("N")).toObject().value(QStringLiteral("fuel_percent")).toDouble(), 0.375);

        QVERIFY(press(editor, "blueprintStagingToggle"));
        QVERIFY(press(editor, "blueprintStageAdd"));
        auto *stages = editor.findChild<QListWidget *>(QStringLiteral("blueprintStages"));
        QVERIFY(stages);
        QCOMPARE(stages->count(), 3);
        stages->setCurrentRow(2);
        QVERIFY(press(editor, "blueprintStageAddParts"));
        QVERIFY(press(editor, "blueprintStageUp"));
        const QJsonArray expected{QJsonArray{1}, QJsonArray{0}, QJsonArray{2}};
        QCOMPARE(indexes(editor), expected);
        const QJsonObject edited = editor.blueprint();
        const auto after = save(editor, artifacts.filePath(QStringLiteral("native-after")), &error);
        QVERIFY2(!after.blueprint.isEmpty(), qPrintable(error));
        QCOMPARE(after.version, versionText);
        QCOMPARE(after.blueprint, read(reference.filePath("after.txt")));

        for (int action = 0; action < 6; ++action)
            QVERIFY(press(editor, "blueprintUndo"));
        QCOMPARE(editor.blueprint(), initial);
        const auto undone = save(editor, artifacts.filePath(QStringLiteral("native-undone")), &error);
        QCOMPARE(undone.blueprint, opened.blueprint);
        QCOMPARE(undone.version, opened.version);

        for (int action = 0; action < 6; ++action)
            QVERIFY(press(editor, "blueprintRedo"));
        QCOMPARE(editor.blueprint(), edited);
        const auto redone = save(editor, artifacts.filePath(QStringLiteral("native-redone")), &error);
        QCOMPARE(redone.blueprint, after.blueprint);
        QCOMPARE(redone.version, after.version);

        if (!browser.isEmpty())
            qInfo().noquote() << "Saved native comparison state in" << after.folder;
    }

    void structuralEditsMatchBrowserExports()
    {
        QTemporaryDir output;
        QVERIFY(output.isValid());
        NativeBlueprintEditor editor;
        editor.resize(1400, 900);
        editor.show();
        QCoreApplication::processEvents();
        QString error;
        const QDir original(QFINDTESTDATA("reference/blueprint"));
        const auto source = original.filePath("Blueprint.txt");
        const auto version = original.filePath("Version.txt");
        QVERIFY2(editor.openBlueprint(source, version, &error), qPrintable(error));
        auto *parts = editor.findChild<QListWidget *>("blueprintParts");
        auto *catalog = editor.findChild<QListWidget *>("blueprintCatalog");
        auto *search = editor.findChild<QLineEdit *>("blueprintCatalogSearch");
        QVERIFY(parts && catalog && search);
        const auto check = [&](const QString &file, const QByteArray &expectedVersion = versionText) {
            const auto saved = save(editor, output.path(), &error);
            QVERIFY2(!saved.blueprint.isEmpty(), qPrintable(error));
            const auto expected = read(original.filePath(file));
            QVERIFY2(!expected.isEmpty(), qPrintable(file));
            if (saved.blueprint != expected)
                qWarning().noquote() << "Export differs from browser reference" << file;
            QCOMPARE(saved.blueprint, expected);
            QCOMPARE(saved.version, expectedVersion);
        };
        QVERIFY(!press(editor, "blueprintUndo"));
        QVERIFY(!press(editor, "blueprintRedo"));
        QCOMPARE(parts->count(), 3);
        check("opened.txt");
        parts->setCurrentRow(0, QItemSelectionModel::ClearAndSelect);
        QVERIFY(press(editor, "blueprintPartDuplicate"));
        check("duplicate.txt");
        QVERIFY(press(editor, "blueprintPartCopy"));
        QVERIFY(press(editor, "blueprintPartPaste"));
        QVERIFY(press(editor, "blueprintPartPaste"));
        check("paste-twice.txt");

        const auto mirror = [&](const QString &axis, const char *buttonName) {
            bool applied = false;
            QObject timerContext;
            QTimer::singleShot(0, &timerContext, [&] {
                auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
                if (!dialog)
                    return;
                auto *field = dialog->findChild<QLineEdit *>("blueprintMirrorAxis");
                auto *button = dialog->findChild<QAbstractButton *>(QString::fromLatin1(buttonName));
                if (field && button) {
                    field->setText(axis);
                    button->click();
                    applied = !dialog->isVisible();
                }
                if (!applied)
                    dialog->reject();
            });
            return press(editor, "blueprintPartMirror") && applied;
        };
        QVERIFY(mirror("-1.25", "blueprintMirrorMove"));
        check("mirror-move.txt");
        parts->setCurrentRow(2, QItemSelectionModel::ClearAndSelect);
        QVERIFY(mirror("2.25", "blueprintMirrorCopy"));
        check("mirror-copy.txt");
        parts->setCurrentRow(1, QItemSelectionModel::ClearAndSelect);
        QVERIFY(press(editor, "blueprintPartRemove"));
        check("remove.txt");
        QVERIFY(press(editor, "blueprintUndo"));
        check("mirror-copy.txt");
        QVERIFY(press(editor, "blueprintRedo"));
        check("remove.txt");

        QVERIFY(press(editor, "blueprintNew"));
        QVERIFY(!press(editor, "blueprintUndo"));
        QVERIFY(!press(editor, "blueprintRedo"));
        QCOMPARE(parts->count(), 0);
        const auto choose = [&](const QString &filter, const QString &key) {
            search->setText(filter);
            QCoreApplication::processEvents();
            for (int i = 0; i < catalog->count(); ++i) {
                auto *item = catalog->item(i);
                if (item->data(Qt::UserRole).toString() == key && !item->isHidden()) {
                    catalog->scrollToItem(item);
                    QTest::mouseClick(catalog->viewport(), Qt::LeftButton, {},
                                      catalog->visualItemRect(item).center());
                    QCoreApplication::processEvents();
                    return true;
                }
            }
            return false;
        };
        const QByteArray defaultVersion = QByteArrayLiteral("\"1.7.00.0\"\n");
        QVERIFY(choose("fuel tank", "Fuel Tank:0:1"));
        check("add-first.txt", defaultVersion);
        QVERIFY(choose(QStringLiteral("太空舱"), "Capsule:0:0"));
        check("add-next.txt", defaultVersion);

        // Opening one file still uses its sibling Version.txt, even after New.
        QVERIFY2(editor.openBlueprint(source, {}, &error), qPrintable(error));
        QVERIFY(!press(editor, "blueprintUndo"));
        QVERIFY(!press(editor, "blueprintRedo"));
        check("opened.txt");
    }

    void siblingVersionOverridesFallbackAndFailedOpenPreservesHistory()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto source = dir.filePath(QStringLiteral("Blueprint.txt"));
        const auto version = dir.filePath(QStringLiteral("Version.txt"));
        const auto alternate = dir.filePath(QStringLiteral("other.txt"));
        QVERIFY(QFile::copy(QFINDTESTDATA("reference/blueprint/Blueprint.txt"), source));
        const auto put = [](const QString &path, const QByteArray &contents) {
            QFile file(path);
            return file.open(QIODevice::WriteOnly) && file.write(contents) == contents.size();
        };
        NativeBlueprintEditor editor;
        QString error, path, selectedVersion;
        QVERIFY(BlueprintFiles::selectPaths({source}, &path, &selectedVersion, &error));
        QCOMPARE(path, source);
        QVERIFY(selectedVersion.isEmpty());
        QVERIFY2(editor.openBlueprint(path, selectedVersion, &error), qPrintable(error));
        QCOMPARE(save(editor, dir.path(), &error).version, QByteArray("\"1.7.00.0\"\n"));
        QVERIFY(put(version, QByteArray("\xef\xbb\xbf\"1.5.10.2\"\r\n")));
        QVERIFY(put(alternate, "1.6.4"));
        QVERIFY2(editor.openBlueprint(source, {}, &error), qPrintable(error));
        QCOMPARE(save(editor, dir.path(), &error).version, versionText);
        QVERIFY(BlueprintFiles::selectPaths({version, source}, &path, &selectedVersion, &error));
        QCOMPARE(selectedVersion, version);
        QVERIFY(!BlueprintFiles::selectPaths({version}, &path, &selectedVersion, &error));
        QVERIFY(!BlueprintFiles::selectPaths({source, alternate}, &path, &selectedVersion, &error));

        QVERIFY(press(editor, "blueprintStageAdd"));
        const auto edited = editor.blueprint();
        QVERIFY(put(version, "broken"));
        QVERIFY(!editor.openBlueprint(source, {}, &error));
        QVERIFY(error.contains("Version.txt"));
        QCOMPARE(editor.blueprint(), edited);
        QVERIFY(press(editor, "blueprintUndo"));
        QVERIFY(!press(editor, "blueprintUndo"));
        QVERIFY(press(editor, "blueprintRedo"));
        QCOMPARE(editor.blueprint(), edited);

        // An explicit --version-file wins even when the sibling is invalid.
        QVERIFY(press(editor, "blueprintUndo"));
        QVERIFY2(editor.openBlueprint(source, alternate, &error), qPrintable(error));
        QCOMPARE(save(editor, dir.path(), &error).version, QByteArray("\"1.6.4\"\n"));
        QVERIFY(!press(editor, "blueprintRedo"));
        QVERIFY(!press(editor, "blueprintUndo"));
        QVERIFY(press(editor, "blueprintStageAdd"));
        QVERIFY(press(editor, "blueprintUndo"));
        QVERIFY(press(editor, "blueprintNew"));
        QVERIFY(!press(editor, "blueprintRedo"));
        QVERIFY(!press(editor, "blueprintUndo"));
        QVERIFY(editor.blueprint().value("parts").toArray().isEmpty());
    }

    void invalidPositionBlocksExportUntilCorrected()
    {
        NativeBlueprintEditor editor;
        editor.resize(1400, 900);
        editor.show();
        QString error;
        QVERIFY2(editor.openBlueprint(QFINDTESTDATA("reference/blueprint/Blueprint.txt"), {}, &error),
                 qPrintable(error));
        const auto opened = editor.blueprint();
        auto *parts = editor.findChild<QListWidget *>("blueprintParts");
        QVERIFY(parts);
        parts->setCurrentRow(0, QItemSelectionModel::ClearAndSelect);
        QVERIFY(edit(editor, "blueprintX", "invalid"));
        const bool previous = QCoreApplication::testAttribute(Qt::AA_DontUseNativeDialogs);
        QCoreApplication::setAttribute(Qt::AA_DontUseNativeDialogs);
        bool openedDialog = false;
        QTimer::singleShot(0, &editor, [&openedDialog] {
            if (auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget())) {
                openedDialog = true;
                dialog->reject();
            }
        });
        const bool clicked = press(editor, "blueprintExport");
        QCoreApplication::setAttribute(Qt::AA_DontUseNativeDialogs, previous);
        QVERIFY(clicked);
        QVERIFY(!openedDialog);
        QCOMPARE(editor.blueprint(), opened);
        QVERIFY(!press(editor, "blueprintUndo"));
        QVERIFY(edit(editor, "blueprintX", "1.75"));
        QCOMPARE(part(editor, 0).value("p").toObject().value("x").toDouble(), 1.75);
        QVERIFY(press(editor, "blueprintUndo"));
        QCOMPARE(editor.blueprint(), opened);
    }

    void preservesSignedAndZeroScalesAndUntouchedFields()
    {
        const QByteArray input = QByteArrayLiteral(
            "{\"parts\":[{\"n\":\"A\",\"p\":{\"x\":0.0,\"y\":0},\"o\":{\"x\":0,\"y\":-1.25,\"z\":0},"
            "\"N\":{\"newExponent\":1.25e-4},\"B\":{\"engine_on\":false},\"T\":{\"name\":\"old\"},"
            "\"future\":{\"id\":9007199254740993}}],\"stages\":[]}");
        NativeBlueprintDocument document;
        QString error;
        QVERIFY2(NativeBlueprintDocument::parse(input, &document, &error), qPrintable(error));
        QVERIFY2(document.setPartTransform(0, {{QStringLiteral("rotation"), 22.5}}, &error), qPrintable(error));
        QVERIFY2(document.setPartParameter(0, QStringLiteral("B"), QStringLiteral("engine_on"), true, &error),
                 qPrintable(error));
        QVERIFY2(document.setPartParameter(0, QStringLiteral("T"), QStringLiteral("name"), QStringLiteral("updated"), &error),
                 qPrintable(error));
        const QJsonObject part = document.part(0);
        QCOMPARE(part.value(QStringLiteral("o")).toObject().value(QStringLiteral("x")).toDouble(), 0.0);
        QCOMPARE(part.value(QStringLiteral("o")).toObject().value(QStringLiteral("y")).toDouble(), -1.25);
        QCOMPARE(part.value(QStringLiteral("B")).toObject().value(QStringLiteral("engine_on")).toBool(), true);
        QCOMPARE(part.value(QStringLiteral("T")).toObject().value(QStringLiteral("name")).toString(), QStringLiteral("updated"));
        QVERIFY(document.serialize().contains("1.25e-4"));
        QVERIFY(document.serialize().contains("9007199254740993"));
        QVERIFY(document.serialize().contains("0.0"));
    }

    void interstageMatchesOriginalAndCollapsesAfterDrag()
    {
        const QByteArray input = QByteArrayLiteral(
            "{\"parts\":["
            "{\"n\":\"Separator\",\"p\":{\"x\":0,\"y\":0},\"N\":{\"height\":0,\"height_max\":3,\"width\":2,\"width_b\":2}},"
            "{\"n\":\"Fuel Tank\",\"p\":{\"x\":0,\"y\":1.5},\"N\":{\"height\":2,\"width_a\":2.5,\"width_b\":2.5,\"width_original\":2.5}}"
            "],\"stages\":[]}");
        NativeBlueprintDocument source;
        QString error;
        QVERIFY2(NativeBlueprintDocument::parse(input, &source, &error), qPrintable(error));
        const auto height = [](const NativeBlueprintDocument &doc) {
            return doc.part(0).value(QStringLiteral("N")).toObject().value(QStringLiteral("height")).toDouble();
        };
        const auto bottomWidth = [](const NativeBlueprintDocument &doc) {
            return doc.part(0).value(QStringLiteral("N")).toObject().value(QStringLiteral("width_b")).toDouble();
        };
        const auto attached = BlueprintInterstages::forExport(source);
        QCOMPARE(height(source), 0.0);
        QCOMPARE(height(attached), 1.0);
        QCOMPARE(bottomWidth(attached), 2.5);
        auto moved = attached;
        QVERIFY2(moved.translateParts({1}, QPointF(4, 0), &error), qPrintable(error));
        BlueprintInterstages::collapseDetached(attached, moved);
        QCOMPARE(height(moved), 0.0);
        QCOMPARE(bottomWidth(moved), 2.0);
    }

    void rotatedInterstageUsesGameFloatPrecision()
    {
        const QByteArray input = QByteArrayLiteral(
            "{\"parts\":["
            "{\"n\":\"Separator\",\"p\":{\"x\":3.125,\"y\":-4.75},\"o\":{\"x\":1.2,\"y\":0.75,\"z\":37.5},"
            "\"N\":{\"height\":0,\"height_max\":4.5,\"width\":2,\"width_b\":2}},"
            "{\"n\":\"Fuel Tank\",\"p\":{\"x\":2.322212551005217,\"y\":-3.6643627163106234},"
            "\"o\":{\"x\":0.7,\"y\":0.75,\"z\":37.5},"
            "\"N\":{\"height\":1,\"width_a\":2.75,\"width_b\":2.75,\"width_original\":2.75}}],\"stages\":[]}");
        NativeBlueprintDocument source;
        QString error;
        QVERIFY2(NativeBlueprintDocument::parse(input, &source, &error), qPrintable(error));
        const auto exported = BlueprintInterstages::forExport(source);
        const auto parameters = exported.part(0).value(QStringLiteral("N")).toObject();
        // The reference is the exact float promoted to a JSON number by the original exporter.
        QVERIFY(parameters.value(QStringLiteral("height")).toDouble() == 1.3000000715255737);
        QCOMPARE(parameters.value(QStringLiteral("width_b")).toDouble(), 2.75);

        const QString browser = qEnvironmentVariable("SFS_BLUEPRINT_WEB_PARITY");
        const QDir reference(QFINDTESTDATA("reference/blueprint"));
        NativeBlueprintEditor fromFile;
        QVERIFY2(fromFile.openBlueprint(reference.filePath("interstage-input.txt"),
                                        reference.filePath("Version.txt"), &error), qPrintable(error));
        QTemporaryDir output;
        QVERIFY(output.isValid());
        const auto actual = save(fromFile, output.path(), &error);
        QVERIFY2(!actual.blueprint.isEmpty(), qPrintable(error));
        QCOMPARE(actual.blueprint, read(reference.filePath("interstage-export.txt")));
        QCOMPARE(actual.version, versionText);

        if (!browser.isEmpty()) {
            const QDir stress(QDir(browser).filePath(QStringLiteral("separator-stress")));
            const QDir input(stress.filePath(QStringLiteral("input")));
            const QDir original(stress.filePath(QStringLiteral("original-browser-export")));
            NativeBlueprintEditor editor;
            QVERIFY2(editor.openBlueprint(input.filePath(QStringLiteral("Blueprint.txt")),
                                          input.filePath(QStringLiteral("Version.txt")), &error), qPrintable(error));
            const auto native = save(editor, stress.filePath(QStringLiteral("native-export")), &error);
            QVERIFY2(!native.blueprint.isEmpty(), qPrintable(error));
            QCOMPARE(native.blueprint, read(original.filePath(QStringLiteral("Blueprint.txt"))));
            QCOMPARE(native.version, read(original.filePath(QStringLiteral("Version.txt"))));
        }
    }

    void structureCommandsPreserveIndicesAndUntouchedValues()
    {
        const QByteArray input = QByteArrayLiteral(
            "{\"parts\":["
            "{\"n\":\"A\",\"p\":{\"x\":1.25,\"y\":2.0},\"o\":{\"x\":-1.5,\"y\":0,\"z\":35},"
            "\"custom\":{\"large\":9007199254740993,\"tolerance\":1.25e-4}},"
            "{\"n\":\"B\",\"p\":{\"x\":5,\"y\":-4}},{\"n\":\"C\",\"p\":{\"x\":10,\"y\":-5}}],"
            "\"stages\":[{\"stageId\":8,\"partIndexes\":[0e0,1.0,2e0,false,\"1\",-1,8],\"metadata\":1e+3}]}");
        QString error;
        NativeBlueprintDocument document;
        QVERIFY2(NativeBlueprintDocument::parse(input, &document, &error), qPrintable(error));
        const auto original = document;
        QList<int> selected;
        QVERIFY2(document.duplicateParts({0}, &selected, &error), qPrintable(error));
        QCOMPARE(selected, QList<int>{3});
        QCOMPARE(document.part(3).value(QStringLiteral("p")).toObject().value(QStringLiteral("x")).toDouble(), 1.5);
        QCOMPARE(document.part(3).value(QStringLiteral("p")).toObject().value(QStringLiteral("y")).toDouble(), 2.25);
        QVERIFY(document.serializePart(3, false).contains("9007199254740993"));
        QCOMPARE(document.stages(), original.stages());

        QVERIFY2(document.appendSerializedParts({document.serializePart(0, false)}, QPointF(.5, .5), &selected, &error),
                 qPrintable(error));
        QCOMPARE(selected, QList<int>{4});
        QCOMPARE(document.part(4).value(QStringLiteral("p")).toObject().value(QStringLiteral("x")).toDouble(), 1.75);
        QCOMPARE(document.stages(), original.stages());

        QVERIFY2(document.mirrorParts({0}, 10, true, &selected, &error), qPrintable(error));
        QCOMPARE(selected, QList<int>{5});
        const auto mirrored = NativeBlueprintDocument::partTransform(document.part(5));
        QCOMPARE(mirrored.value(QStringLiteral("x")).toDouble(), 18.75);
        QCOMPARE(mirrored.value(QStringLiteral("rotation")).toDouble(), -35.0);
        QCOMPARE(mirrored.value(QStringLiteral("scaleX")).toDouble(), 1.5);
        QCOMPARE(mirrored.value(QStringLiteral("scaleY")).toDouble(), 0.0);
        QCOMPARE(document.stages(), original.stages());

        const auto clipboardCopy = document.serializePart(5, false);
        QVERIFY2(document.mirrorParts({5}, 10, false, &selected, &error), qPrintable(error));
        QCOMPARE(selected, QList<int>{5});
        QCOMPARE(document.part(5), original.part(0));
        QVERIFY(clipboardCopy.contains("1.25e-4"));

        QList<int> mapping;
        QVERIFY2(document.removeParts({1, 4, 1}, &mapping, &error), qPrintable(error));
        QCOMPARE(mapping, (QList<int>{0, -1, 1, 2, -1, 3}));
        const auto stage = document.stages().at(0).toObject();
        QCOMPARE(stage.value(QStringLiteral("stageId")).toInt(), 8);
        QCOMPARE(stage.value(QStringLiteral("partIndexes")).toArray(),
                 (QJsonArray{0, 1, false, QStringLiteral("1"), -1, 8}));
        QVERIFY(document.serialize(false).contains("\"partIndexes\":[0e0,1,false,\"1\",-1,8]"));
        QVERIFY(document.serialize(false).contains("\"metadata\":1e+3"));
    }

    void structureCommandsRefuseToCaptureDanglingStageRefs()
    {
        const QByteArray input = QByteArrayLiteral(
            "{\"parts\":[{\"n\":\"A\",\"p\":{\"x\":0,\"y\":0}}],"
            "\"stages\":[{\"partIndexes\":[1.0]}]}");
        NativeBlueprintDocument document;
        QString error;
        QVERIFY2(NativeBlueprintDocument::parse(input, &document, &error), qPrintable(error));
        const auto original = document.serialize(false);
        const QJsonObject entry{{QStringLiteral("id"), QStringLiteral("A")}};
        QVERIFY(!document.addCatalogPart(entry, QPointF(10, 4), nullptr, &error));
        QVERIFY(error.contains(QStringLiteral("缺失的零件")));
        QVERIFY(!document.duplicateParts({0}, nullptr, &error));
        QVERIFY(!document.mirrorParts({0}, 10, true, nullptr, &error));
        QVERIFY(!document.appendSerializedParts({document.serializePart(0, false)}, QPointF(.25, .25), nullptr, &error));
        QCOMPARE(document.serialize(false), original);
        QVERIFY2(document.mirrorParts({0}, 10, false, nullptr, &error), qPrintable(error));
        QCOMPARE(document.stages().at(0).toObject().value(QStringLiteral("partIndexes")).toArray(), QJsonArray{1});
    }

    void removingMatingPartCollapsesShiftedInterstage()
    {
        const QByteArray input = QByteArrayLiteral(
            "{\"parts\":["
            "{\"n\":\"Unrelated\",\"p\":{\"x\":20,\"y\":0}},"
            "{\"n\":\"Separator\",\"p\":{\"x\":0,\"y\":0},\"N\":{\"height\":0,\"height_max\":3,\"width\":2,\"width_b\":2}},"
            "{\"n\":\"Fuel Tank\",\"p\":{\"x\":0,\"y\":1.5},\"N\":{\"height\":2,\"width_a\":2.5,\"width_b\":2.5,\"width_original\":2.5}}"
            "],\"stages\":[]}");
        NativeBlueprintDocument document;
        QString error;
        QVERIFY2(NativeBlueprintDocument::parse(input, &document, &error), qPrintable(error));
        const auto attached = BlueprintInterstages::forExport(document);
        QCOMPARE(attached.part(1).value(QStringLiteral("N")).toObject().value(QStringLiteral("height")).toDouble(), 1.0);
        auto reduced = attached;
        QList<int> indices;
        QVERIFY2(reduced.removeParts({0, 2}, &indices, &error), qPrintable(error));
        BlueprintInterstages::collapseDetached(attached, reduced, -1, indices);
        const auto fields = reduced.part(0).value(QStringLiteral("N")).toObject();
        QCOMPARE(fields.value(QStringLiteral("height")).toDouble(), 0.0);
        QCOMPARE(fields.value(QStringLiteral("width_b")).toDouble(), 2.0);
    }

    void savePairDoesNotOverwriteAndRejectsInvalidVersion()
    {
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        QString oldPath;
        QString newPath;
        QString error;
        const QByteArray fixture = read(QFINDTESTDATA("reference/blueprint/Blueprint.txt"));
        QVERIFY(!fixture.isEmpty());
        const QString parent = directory.path();
        const QString name = QStringLiteral("CON");
        QVERIFY2(BlueprintFiles::write(parent, name, QStringLiteral("1.5.10.2"), fixture, &oldPath, &error), qPrintable(error));
        QVERIFY2(BlueprintFiles::write(parent, name, QStringLiteral("1.6.0"), fixture, &newPath, &error), qPrintable(error));
        QCOMPARE(QFileInfo(oldPath).fileName(), QStringLiteral("_CON"));
        QCOMPARE(QFileInfo(newPath).fileName(), QStringLiteral("_CON (2)"));
        QCOMPARE(read(QDir(oldPath).filePath(QStringLiteral("Blueprint.txt"))), fixture);
        QCOMPARE(read(QDir(oldPath).filePath(QStringLiteral("Version.txt"))), versionText);
        QVERIFY(!BlueprintFiles::write(parent, name, QStringLiteral("1.invalid"), fixture, &newPath, &error));
        QVERIFY(newPath.isEmpty());
        QCOMPARE(QDir(parent).entryList(QDir::Dirs | QDir::NoDotAndDotDot | QDir::Hidden).size(), 2);
    }
};

QTEST_MAIN(NativeBlueprintEditorTest)
#include "nativeblueprinteditor_test.moc"
