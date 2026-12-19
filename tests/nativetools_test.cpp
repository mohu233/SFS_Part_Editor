#include "nativeblueprintdocument.h"
#include "nativeconnections.h"
#include "nativepack.h"
#include "nativepartproject.h"
#include <QtTest>
#include <cmath>

namespace {
QJsonArray packReference()
{
    QFile file(QFINDTESTDATA("reference/native-pack.json"));
    return file.open(QIODevice::ReadOnly) ? QJsonDocument::fromJson(file.readAll()).array() : QJsonArray{};
}
QJsonValue checkImages(QJsonValue value)
{
    if (value.isArray()) {
        QJsonArray out;
        for (QJsonValue v : value.toArray())
            out.append(checkImages(v));
        return out;
    }
    if (!value.isObject())
        return value;
    QJsonObject result;
    const auto object = value.toObject();
    for (auto i = object.begin(); i != object.end(); ++i) {
        if (i.key() == "image") {
            const auto encoded = i->toString().toLatin1();
            const auto decoded = QImage::fromData(QByteArray::fromBase64(encoded.mid(22)), "PNG");
            result[i.key()] = encoded.startsWith("data:image/png;base64,") && !decoded.isNull();
        } else
            result[i.key()] = checkImages(i.value());
    }
    return result;
}
QJsonObject reference()
{
    QFile f(QFINDTESTDATA("reference/connections.json"));
    return f.open(QIODevice::ReadOnly) ? QJsonDocument::fromJson(f.readAll()).object() : QJsonObject{};
}
void compareResult(const QJsonValue &actual, const QJsonValue &expected, const QString &path)
{
    const auto message =
        path + ": " + actual.toVariant().toString() + " vs " + expected.toVariant().toString();
    QVERIFY2(actual.type() == expected.type(), qPrintable(message));
    if (expected.isArray()) {
        QCOMPARE(actual.toArray().size(), expected.toArray().size());
        for (int i = 0; i < expected.toArray().size(); ++i)
            compareResult(actual[i], expected[i], path + "/" + QString::number(i));
    } else if (expected.isObject()) {
        const auto object = expected.toObject();
        for (auto it = object.constBegin(); it != object.constEnd(); ++it)
            compareResult(actual[it.key()], it.value(), path + "/" + it.key());
    } else if (expected.isDouble()) {
        QVERIFY2(std::abs(actual.toDouble() - expected.toDouble()) < 1e-6, qPrintable(message));
    } else {
        QVERIFY2(actual == expected, qPrintable(message));
    }
}
} // namespace
class NativeToolsTest : public QObject {
    Q_OBJECT
  private slots:
    void extrusionParity()
    {
        QFile sample(QFINDTESTDATA("reference/extrusion.json"));
        QVERIFY(sample.open(QIODevice::ReadOnly));
        const auto rows = QJsonDocument::fromJson(sample.readAll()).array();
        QCOMPARE(rows.size(), 60);
        int row = 0;
        for (QJsonValue v : rows) {
            const auto bytes = QByteArray::fromBase64(v["rgba"].toString().toLatin1());
            const int width = v["width"].toInt(), height = v["height"].toInt();
            QCOMPARE(bytes.size(), 4LL * width * height);
            const QImage image(reinterpret_cast<const uchar *>(bytes.constData()), width, height,
                               QImage::Format_RGBA8888);
            const auto edges = NativePack::extrusionEdges(image, {-1.25, -4.5, 5, 14.5}, {1.25, -3.125},
                                                          v["side"].toInt(), 0);
            QVERIFY(edges.size() <= 32);
            compareResult(edges, v["edges"], QString("extrusion/%1").arg(row++));
        }
        QImage full(60, 120, QImage::Format_ARGB32);
        full.fill(qRgb(100, 200, 10));
        for (double angle : {90., -90., 180., 37.5, -11.25, 45., 360.}) {
            const auto edges = NativePack::extrusionEdges(full, {0, 0, 1, 2}, {}, -1, angle);
            QVERIFY(!edges.isEmpty() && edges.size() <= 32);
            for (QJsonValue edge : edges)
                for (auto key : {"x0", "x1", "y0", "y1"})
                    QVERIFY(std::isfinite(edge[key].toDouble()));
        }
        for (int side : {0, 2})
            QVERIFY(NativePack::extrusionEdges(full, {0, 0, 1, 2}, {}, side, 0).isEmpty());
        QVERIFY(NativePack::extrusionEdges(full, {0, 0, 0, 2}, {}, 1, 0).isEmpty());
    }
    void packParity_data()
    {
        QTest::addColumn<QJsonObject>("sample");
        const auto samples = packReference();
        QVERIFY(samples.size() >= 10);
        for (QJsonValue v : samples)
            QTest::newRow(qPrintable(v["expected"]["name"].toString())) << v.toObject();
    }
    void packParity()
    {
        QFETCH(QJsonObject, sample);
        QString error;
        const auto project = sample.value("project").toObject(),
                   expected = sample.value("expected").toObject();
        const auto output = NativePack::build(project, 112, {}, &error);
        QVERIFY2(!output.isEmpty(), qPrintable(error));
        const auto actual = checkImages(output);
        compareResult(actual, expected, expected["name"].toString());
        if (!QTest::currentTestFailed())
            compareResult(expected, actual, expected["name"].toString());
    }
    void invalidAndScopedPack()
    {
        QString error;
        QVERIFY(NativePack::build({}, 112, {}, &error).isEmpty());
        QVERIFY(!error.isEmpty());
        auto project = packReference().at(1)["project"].toObject();
        const auto target = project.value("components")[0].toObject();
        auto single = NativePack::build(project, 112, target["id"].toString(), &error);
        QVERIFY2(!single.isEmpty(), qPrintable(error));
        QCOMPARE(single.value("parts").toArray().size(), 1);
        QCOMPARE(single.value("name"), target["name"]);
        const auto scoped = NativePack::componentProject(project, target["id"].toString(), true);
        QCOMPARE(scoped["components"].toArray().size(), 1);
        QCOMPARE(scoped["parts"].toArray().size(), target["memberIds"].toArray().size());
        QVERIFY(!scoped["components"][0].toObject().contains("folderId"));
        QVERIFY(!scoped["components"][0].toObject().contains("parentId"));
        QVERIFY(!NativePack::componentProject(project, {}, true)["parts"].toArray().isEmpty());
        QVERIFY(NativePack::componentProject(project, "bad", true).isEmpty());
        auto sprite = NativePack::partArtwork(project, 0);
        QCOMPARE(sprite.value("parts").toArray().size(), 1);
        QCOMPARE(sprite.value("parts")[0]["x"].toDouble(), 0.);
        QCOMPARE(sprite.value("parts")[0]["y"].toDouble(), 0.);
        QCOMPARE(sprite.value("parts")[0]["rotation"].toDouble(), 0.);
        QVERIFY(NativePack::partArtwork(project, -1).isEmpty());
        QVERIFY(NativePack::build(project, 0, {}, &error).isEmpty());
        QVERIFY(NativePack::build(project, 112, "unknown-component", &error).isEmpty());
        QJsonObject broken = target;
        broken["gameModules"] = QJsonObject{{"docking", QJsonObject{}}};
        project["components"] = QJsonArray{broken};
        QVERIFY(NativePack::build(project, 112, {}, &error).isEmpty());
        QVERIFY(error.contains("对接边"));
    }
    void androidPack_data()
    {
        packParity_data();
        for (QJsonValue row : packReference()) {
            const QString name = row["project"]["name"].toString();
            if (name != "animation" && name != "solar")
                continue;
            for (bool includeBody : {true, false}) {
                auto sample = row.toObject();
                sample["includeBody"] = includeBody;
                QTest::newRow(qPrintable(name + (includeBody ? "-with-body" : "-track-only"))) << sample;
            }
        }
    }
    void androidPack()
    {
        QFETCH(QJsonObject, sample);
        if (!QFileInfo::exists(QCoreApplication::applicationDirPath() + "/SFS-Solar-Pack-Exporter.exe"))
            QSKIP("Build the Android exporter first");
        QString error;
        const auto source = sample.value("project").toObject();
        const bool motion = sample.contains("includeBody");
        const bool includeBody = sample.value("includeBody").toBool();
        const auto output = motion ? NativePack::animationPack(source, 112, includeBody, &error)
                                   : NativePack::build(source, 112, {}, &error);
        QVERIFY2(!output.isEmpty(), qPrintable(error));
        if (motion) {
            const auto item = output["parts"].isArray() ? output["parts"][0].toObject() : output;
            QCOMPARE(item["body"].isObject(), includeBody);
            QVERIFY(!item["tracks"].toArray().isEmpty());
            QVERIFY(item["duration"].toDouble() > 0);
            const auto original = sample.value("expected")["parts"][0].toObject();
            compareResult(checkImages(item["tracks"]), original["tracks"], "motion/tracks");
        }
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        QFile file(dir.filePath("实际导出 Android.pack"));
        QJsonObject response;
        QObject context;
        NativePack::write(&context, output, file.fileName(), {},
                          [&](const QJsonObject &result) { response = result; });
        QTRY_VERIFY_WITH_TIMEOUT(!response.isEmpty(), 120000);
        QVERIFY2(response.value("ok").toBool(), qPrintable(response.value("message").toString()));
        QVERIFY(file.open(QIODevice::ReadOnly));
        QVERIFY(file.size() > 1024);
        const auto wrapper = QJsonDocument::fromJson(file.readAll()).object();
        QVERIFY(wrapper.value("WindowsBuild").isNull());
        const auto bundle = QByteArray::fromBase64(wrapper.value("AndroidBuild").toString().toLatin1(),
                                                   QByteArray::AbortOnBase64DecodingErrors);
        QVERIFY(bundle.size() > 1024);
        QCOMPARE(bundle.left(7), QByteArray("UnityFS"));
    }
    void compareBlueprintConnections()
    {
        auto examples = reference()["blueprint"].toArray();
        QCOMPARE(examples.size(), 22);
        int i = 0;
        for (auto row : examples) {
            const auto ex = row.toObject();
            QList<int> ids;
            for (auto id : ex["selection"].toArray())
                ids.append(id.toInt());
            const auto report = NativeConnections::diagnoseBlueprint(ex["parts"].toArray(), ids);
            compareResult(report, ex["expected"], QString::number(i++));
            for (auto pair : report["pairs"].toArray())
                QVERIFY(pair.toObject()["overlays"].isObject());
        }
    }
    void compareAssemblyConnections()
    {
        const auto examples = reference()["assembly"].toArray();
        QCOMPARE(examples.size(), 5);
        for (auto row : examples) {
            const auto ex = row.toObject(), p = ex["project"].toObject();
            const auto result = NativeConnections::diagnoseAssembly(p, p["components"][0].toObject(),
                                                                    p["components"][1].toObject());
            QCOMPARE(result["status"], ex["status"]);
            QCOMPARE(result["collision"]["overlap"], ex["overlap"]);
            QCOMPARE(result["metrics"]["gap"].toDouble(), ex["gap"].toDouble());
        }
    }
    void skinPreservesVendorFields()
    {
        for (const QByteArray &field :
             {QByteArray{}, QByteArray(",\"T\":null"), QByteArray(",\"T\":{\"tag\":-0}")}) {
            const auto source = QByteArray("{\"parts\":[{\"n\":\"Fuel "
                                           "Tank\",\"p\":{\"x\":1e-4,\"y\":0},\"vendor\":9007199254740993") +
                                field + "}]}";
            NativeBlueprintDocument doc;
            QString error;
            QVERIFY2(NativeBlueprintDocument::parse(source, &doc, &error), qPrintable(error));
            auto copy = doc;
            QVERIFY(!doc.setSkin(0, {{"shape_tex", "new"}, {"unrelated", "bad"}}, &error));
            QVERIFY(doc == copy);
            QVERIFY2(doc.setSkin(0, {{"shape_tex", "new"}, {"color_tex", "white"}, {"shade_tex", "smooth"}},
                                 &error),
                     qPrintable(error));
            QCOMPARE(doc.part(0)["T"].toObject()["shape_tex"].toString(), QString("new"));
            QVERIFY(doc.serialize().contains("1e-4"));
            QVERIFY(doc.serialize().contains("9007199254740993"));
            if (field.contains("tag"))
                QVERIFY(doc.serialize().contains("-0"));
            QVERIFY(copy != doc);
        }
    }
};
QTEST_MAIN(NativeToolsTest)
#include "nativetools_test.moc"
