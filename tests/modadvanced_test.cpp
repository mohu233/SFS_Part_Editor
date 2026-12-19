#include "modadvanced.h"
#include "nativepartproject.h"
#include "modmotion.h"
#include "modrecovery.h"
#include "nativeparteditor.h"
#include <QtWidgets>
#include <QtTest>
class AdvancedTest : public QObject {
    Q_OBJECT
  private slots:
    void recoveryAgainstJs()
    {
        const auto regular = ModRecovery::simulate({}, 4, 0, 0, true);
        QCOMPARE(regular["reason"].toString(), QString("deck"));
        QVERIFY(std::abs(regular["elapsed"].toDouble() - 9.4) < 1e-8);
        QCOMPARE(ModRecovery::simulate({}, 4, 0, 0, false)["reason"].toString(), QString("folded"));
        QCOMPARE(ModRecovery::simulate({}, 12, 0, 0, true)["reason"].toString(), QString("capture-speed"));
        const auto offset = ModRecovery::simulate({}, 4, 3, 0, true);
        QVERIFY(std::abs(offset["elapsed"].toDouble() - 13.133333333333228) < 1e-8);
        QVERIFY(std::abs(offset["x"].toDouble() + .75700407755033) < 1e-8);
        const auto tilt = ModRecovery::simulate({}, 4, 0, qRadiansToDegrees(.05), true);
        QVERIFY(std::abs(tilt["elapsed"].toDouble() - 9.775) < 1e-8);
    }
    void mirroredFoldOnCarrier()
    {
        // Reference positions, carrier and side-wall vectors captured from the original solar model.
        auto a = ModMotion::newTrack({{"id", "a"}, {"x", 1}, {"y", 2}}, "parallelogram");
        a["rectWidth"] = 2;
        a["rectHeight"] = 3;
        a["axisAngle"] = 30;
        a["direction"] = -1;
        a["extrusion"] = .75;
        auto b = ModMotion::newTrack({{"id", "b"}, {"x", 3}, {"y", 4}}, "fold");
        b["axisAngle"] = 60;
        b["extrusion"] = .5;
        b["extrusionSide"] = 1;
        b["parentId"] = "a";
        QJsonObject animation{{"duration", 2}, {"tracks", QJsonArray{a, b}}};
        auto steps = ModMotion::steps(animation);
        for (int i = 0; i < steps.size(); ++i) {
            auto s = steps.at(i).toObject();
            s["duration"] = 2;
            if (i)
                s["withPrevious"] = true;
            steps.replace(i, s);
        }
        animation["sequence"] = QJsonObject{{"steps", steps}};
        auto pose = ModMotion::bake(ModMotion::resolve(animation))["b"].toArray().at(45).toObject();
        QCOMPARE(pose["t"].toDouble(), .375);
        QCOMPARE(pose["x"].toDouble(), 2.6971317084175395);
        QCOMPARE(pose["y"].toDouble(), 3.711171993535949);
        QCOMPARE(pose["rotation"].toDouble(), -30.);
        QCOMPARE(pose["scaleX"].toDouble(), -.3826834323650897);
        const auto matrix = pose["matrix"].toObject(), lift = pose["lift"].toObject();
        QCOMPARE(matrix["a"].toDouble(), -.4685279135562854);
        QCOMPARE(matrix["b"].toDouble(), .06058368557300965);
        QCOMPARE(matrix["c"].toDouble(), .293137109848783);
        QCOMPARE(matrix["d"].toDouble(), .6687522067072836);
        QCOMPARE(lift["x"].toDouble(), .5655632216289765);
        QCOMPARE(lift["y"].toDouble(), -.07313097768445362);
        const auto mirror = ModMotion::mirror({{"reflected", true}, {"mirrorAngle", 35}, {"mirrorDistance", 2}});
        const auto original = QPointF(pose["x"].toDouble(), pose["y"].toDouble());
        QVERIFY(QLineF(original, mirror.map(mirror.map(original))).length() < 1e-10);
    }
    void sampleAndBake()
    {
        auto fold = ModMotion::newTrack({{"id", "a"}, {"x", 1}, {"y", 2}}, "fold");
        auto arm = ModMotion::newTrack({{"id", "b"}, {"x", 3}, {"y", 2}}, "rotate");
        arm["parentId"] = "a";
        QJsonObject animation{{"duration", 2}, {"tracks", QJsonArray{fold, arm}}};
        QString error;
        auto resolved = ModMotion::resolve(animation, &error);
        QVERIFY2(error.isEmpty(), qPrintable(error));
        QCOMPARE(resolved["duration"].toDouble(), 2.);
        auto poses = ModMotion::frames(resolved, .25);
        QCOMPARE(poses["a"].scaleX, 0.);
        QCOMPARE(poses["b"].position, QPointF(1, 2));
        QCOMPARE(poses["b"].rotation, 90.);
        auto baked = ModMotion::bake(resolved);
        QCOMPARE(baked["a"].toArray().size(), 121);
        QCOMPARE(baked["b"].toArray().size(), 121);
        auto steps = ModMotion::steps(animation);
        auto second = steps.at(1).toObject();
        second["withPrevious"] = true;
        steps.replace(1, second);
        animation["sequence"] = QJsonObject{{"steps", steps}};
        QCOMPARE(ModMotion::resolve(animation, &error)["duration"].toDouble(), 1.);
        second["componentId"] = "a";
        steps.replace(1, second);
        animation["sequence"] = QJsonObject{{"steps", steps}};
        QVERIFY(ModMotion::resolve(animation, &error).isEmpty());
        QVERIFY(!error.isEmpty());
    }
    void allModulesAndEdges()
    {
        NativePartEditor editor;
        QToolBar bar;
        installModAdvanced(&editor, &bar);
        const auto original = editor.project();
        auto run = [&](int page, std::function<void(QDialog *)> handler) {
            bool accepted = false;
            QTimer::singleShot(0, &editor, [&] {
                auto d = qobject_cast<QDialog *>(QApplication::activeModalWidget());
                if (!d)
                    return;
                handler(d);
                d->findChild<QDialogButtonBox *>()->button(QDialogButtonBox::Ok)->click();
                accepted = !d->isVisible();
                if (!accepted) {
                    qWarning() << d->findChild<QLabel *>("advancedMessage")->text();
                    d->reject();
                }
            });
            bar.actions().at(page)->trigger();
            return accepted;
        };
        QVERIFY(run(0, [](QDialog *d) {
            auto pane = [&] { return d->findChild<QScrollArea *>()->widget(); };
            for (int i = 0; i < 11; ++i) {
                auto choice = pane()->findChild<QComboBox *>("advancedModule");
                QVERIFY(choice);
                choice->setCurrentIndex(i);
                choice->activated(i);
                auto button = pane()->findChild<QPushButton *>("advancedEnableModule");
                QVERIFY(button);
                button->click();
                if (auto add = pane()->findChild<QPushButton *>("advancedNewJet"))
                    add->click();
                if (i == 0) {
                    auto custom = pane()->findChild<QPushButton *>("advancedCustomExit");
                    QVERIFY(custom);
                    custom->click();
                    auto reset = pane()->findChild<QPushButton *>("advancedAutoExit");
                    QVERIFY(reset);
                    reset->click();
                    auto preview = d->findChild<QWidget *>("modAdvancedPreview");
                    auto on = pane()->findChild<QCheckBox *>("advancedFlamePreview");
                    auto slider = pane()->findChild<QSlider *>("advancedDeflection");
                    QVERIFY(preview && on && slider);
                    auto still = preview->grab().toImage();
                    on->click();
                    QVERIFY(slider->isEnabled());
                    auto flame = preview->grab().toImage();
                    QVERIFY(flame != still);
                    slider->setValue(85);
                    QVERIFY(preview->grab().toImage() != flame);
                }
            }
        }));
        auto games = editor.project()["components"].toArray().first().toObject()["gameModules"].toObject();
        QCOMPARE(games.size(), 11);
        QCOMPARE(games["rcs"].toObject()["nozzles"].toArray().size(), 1);
        QCOMPARE(games["engine"].toObject()["gimbalPoints"].toArray().size(), 1);
        QVERIFY(!games["engine"].toObject()["gimbalPoints"].toArray().first().toObject().contains("exit"));
        QCOMPARE(games["fuel"].toObject()["capacity"].toDouble(), 12.);
        QCOMPARE(games["control"].toObject()["torque"].toDouble(), 2.);
        QVERIFY(run(1, [](QDialog *d) {
            auto pane = [&] { return d->findChild<QScrollArea *>()->widget(); };
            pane()->findChild<QPushButton *>("advancedEdge")->click();
            auto x = pane()->findChild<QDoubleSpinBox *>("components.0.attachments.edges.0.end.x");
            QVERIFY(x);
            x->setValue(-1.);
            d->findChild<QDialogButtonBox *>()->button(QDialogButtonBox::Ok)->click();
            QVERIFY(d->isVisible());
            QVERIFY(d->findChild<QLabel *>("advancedMessage")->text().contains("0.05"));
            x->setValue(2.);
            pane()->findChild<QPushButton *>("advancedAddContour")->click();
        }));
        QCOMPARE(editor.project()["components"]
                     .toArray()
                     .first()
                     .toObject()["attachments"]
                     .toObject()["edges"]
                     .toArray()
                     .size(),
                 2);
        QVERIFY(run(2, [](QDialog *d) {
            auto pane = [&] { return d->findChild<QScrollArea *>()->widget(); };
            pane()->findChild<QPushButton *>("advancedTrack_fold")->click();
            auto extrude = pane()->findChild<QDoubleSpinBox *>("animation.tracks.0.extrusion");
            QVERIFY(extrude);
            extrude->setValue(1.5);
            auto view = d->findChild<QWidget *>("modAdvancedPreview");
            auto draw = pane()->findChild<QPushButton *>("advancedDrawHinge");
            QVERIFY(view && draw);
            draw->click();
            QVERIFY(!view->grab().isNull());
            const auto mid = view->rect().center();
            QTest::mousePress(view, Qt::LeftButton, Qt::ShiftModifier, mid - QPoint(60, 15));
            QTest::mouseRelease(view, Qt::LeftButton, Qt::ShiftModifier, mid + QPoint(60, 0));
            auto angle = pane()->findChild<QDoubleSpinBox *>("animation.tracks.0.axisAngle");
            auto length = pane()->findChild<QDoubleSpinBox *>("animation.tracks.0.axisLength");
            QVERIFY(angle && length);
            QCOMPARE(angle->value(), 0.);
            QVERIFY(length->value() > .005);
            d->findChild<QSlider *>("advancedTimeline")->setValue(5000);
            pane()->findChild<QPushButton *>("advancedKey")->click();
            QVERIFY(!d->grab().isNull());
            auto key = pane()->findChild<QDoubleSpinBox *>("animation.tracks.0.keys.1.t");
            QVERIFY(key);
            key->setValue(1);
            QCOMPARE(key->value(), .5);
            QVERIFY(d->findChild<QLabel *>("advancedMessage")->text().contains("已有关键帧"));
            auto timeline = d->findChild<QSlider *>("advancedTimeline");
            auto reverse = d->findChild<QPushButton *>("advancedRetract");
            auto pause = d->findChild<QPushButton *>("advancedPause");
            QVERIFY(reverse && pause && timeline);
            timeline->setValue(10000);
            reverse->click();
            QTRY_VERIFY_WITH_TIMEOUT(timeline->value() < 10000, 1000);
            pause->click();
            int tick = timeline->value();
            QTest::qWait(45);
            QCOMPARE(timeline->value(), tick);
            d->findChild<QPushButton *>("advancedPlay")->click();
            QTRY_VERIFY_WITH_TIMEOUT(timeline->value() > tick, 1000);
        }));
        QCOMPARE(editor.project()["animation"]
                     .toObject()["tracks"]
                     .toArray()
                     .first()
                     .toObject()["keys"]
                     .toArray()
                     .size(),
                 3);
        QVERIFY(run(3, [](QDialog *d) {
            auto pane = [&] { return d->findChild<QScrollArea *>()->widget(); };
            for (const auto &name : QStringList{"advancedSequence", "deleteStep", "advancedStep_move"}) {
                auto *button = pane()->findChild<QPushButton *>(name);
                QVERIFY2(button, qPrintable(name));
                button->click();
            }
            auto draw = pane()->findChild<QPushButton *>("drawMotionStep");
            auto preview = d->findChild<QWidget *>("modAdvancedPreview");
            QVERIFY(draw && preview);
            draw->click();
            QVERIFY(!preview->grab().isNull());
            auto mid = preview->rect().center();
            QTest::mousePress(preview, Qt::LeftButton, Qt::ShiftModifier, mid);
            QTest::mouseRelease(preview, Qt::LeftButton, Qt::ShiftModifier, mid + QPoint(12, -73));
            auto x = pane()->findChild<QDoubleSpinBox *>("motionSteps.0.fromX");
            auto y = pane()->findChild<QDoubleSpinBox *>("motionSteps.0.fromY");
            QVERIFY(x && y);
            QCOMPARE(x->value(), 0.);
            QVERIFY(y->value() < -.05);
        }));
        QVERIFY(!editor.project()["animation"].toObject()["sequence"].toObject()["steps"].toArray().isEmpty());
        QCOMPARE(editor.project()["animation"]
                     .toObject()["sequence"]
                     .toObject()["steps"]
                     .toArray()
                     .first()
                     .toObject()["mode"]
                     .toString(),
                 QString("move"));
        for (int i = 0; i < 4; ++i)
            editor.findChild<QAbstractButton *>("undo")->click();
        QCOMPARE(editor.project(), original);
    }

    void recoveryArtwork()
    {
        using Obj = QJsonObject;
        using Arr = QJsonArray;
        Obj p = NativePartProject::makeDefault();
        Arr parts, components;
        for (int i = 0; i < 3; ++i) {
            auto part = NativePartProject::makeDefault()["parts"].toArray().first().toObject();
            part["x"] = i == 2 ? 5 : 0;
            part["y"] = i == 0 ? 0 : 4;
            part["mirror"] = i == 2;
            parts.append(part);
            Obj c{{"id", QString::number(i)},
                  {"name", QStringList{"芯级", "回收控制", "抓钩"}.at(i)},
                  {"x", 0},
                  {"y", 0},
                  {"rotation", 0},
                  {"memberIds", Arr{part["id"]}}};
            if (i == 2)
                c["parentId"] = "1";
            components.append(c);
        }
        p["components"] = components;
        p["parts"] = parts;
        p["animation"] =
            Obj{{"duration", 2}, {"tracks", Arr{ModMotion::newTrack(components.last().toObject(), "rotate")}}};
        auto install = [&] {
            QWidget panel;
            ModRecovery::populate(new QVBoxLayout(&panel), p, [] {}, [] {});
            auto add = panel.findChild<QPushButton *>("advancedRecoveryAdd");
            QVERIFY(add);
            add->click();
            QVERIFY2(p["recoveryCable"].toObject()["artworkVersion"].toInt() == 2,
                     qPrintable(panel.findChild<QLabel *>()->text()));
        };
        install();
        QVERIFY(p["parts"].toArray().size() > 80);
        QCOMPARE(p["components"].toArray().size(), 5);
        auto cfg = p["recoveryCable"].toObject();
        auto count = p["parts"].toArray().size();
        auto deck = cfg["deckPartId"];
        auto anchors = cfg["anchorPartIds"];
        QString error;
        QVERIFY2(!NativePartProject::load(QJsonDocument(p).toJson(), &error).isEmpty(), qPrintable(error));
        {
            QWidget panel;
            ModRecovery::populate(new QVBoxLayout(&panel), p, [] {}, [] {});
            auto spin = panel.findChild<QDoubleSpinBox *>("recovery_stiffness");
            QVERIFY2(spin, qPrintable(panel.findChild<QLabel *>()->text()));
            spin->setValue(128.);
            QCOMPARE(p["recoveryCable"].toObject()["tuning"].toObject()["stiffness"].toDouble(), 128.);
            QVERIFY(!panel.grab().isNull());
            auto view = panel.findChild<QWidget *>("recoveryArtwork");
            auto armed = panel.findChild<QCheckBox *>("recoveryArmed");
            auto run = panel.findChild<QPushButton *>("recoveryPlay");
            auto fast = panel.findChild<QPushButton *>("recoveryScenario_超速");
            QVERIFY(view && run && fast && armed);
            fast->click();
            QCOMPARE(panel.findChild<QDoubleSpinBox *>("recovery_speed")->value(), 14.);
            const auto deployed = view->grab().toImage();
            run->click();
            QCOMPARE(run->text(), QString("暂停"));
            armed->click();
            QCOMPARE(run->text(), QString("开始试验"));
            QVERIFY(view->grab().toImage() != deployed);
            run->click();
            panel.findChild<QDoubleSpinBox *>("recovery_offset")->setValue(.25);
            QCOMPARE(run->text(), QString("开始试验"));
        }
        // Downgrade the marker and ensure an upgrade retains anchors, deck identity and user artwork.
        cfg["artworkVersion"] = 1;
        p["recoveryCable"] = cfg;
        install();
        QCOMPARE(p["recoveryCable"].toObject()["deckPartId"], deck);
        QCOMPARE(p["recoveryCable"].toObject()["anchorPartIds"], anchors);
        QVERIFY(p["parts"].toArray().size() >= count);
        QVERIFY2(!NativePartProject::load(QJsonDocument(p).toJson(), &error).isEmpty(), qPrintable(error));
    }
    void placeAndDragSnap()
    {
        NativePartEditor editor;
        QToolBar bar;
        installModAdvanced(&editor, &bar);
        bool saved = false;
        QTimer::singleShot(0, &editor, [&] {
            auto d = qobject_cast<QDialog *>(QApplication::activeModalWidget());
            if (!d)
                return;
            auto closeOnFailure = qScopeGuard([&] {
                if (d->isVisible()) {
                    QTest::keyClick(d, Qt::Key_Escape);
                    if (d->isVisible())
                        d->reject();
                }
            });
            auto view = d->findChild<QWidget *>("modAdvancedPreview");
            QVERIFY(view);
            QVERIFY(!d->grab().isNull());
            auto add = d->findChild<QPushButton *>("advancedPlaceSnap");
            QVERIFY(add);
            add->click();
            const auto center = view->rect().center();
            QTest::mouseClick(view, Qt::LeftButton, Qt::NoModifier, center);
            QTest::keyClick(d, Qt::Key_Escape);
            QVERIFY(d->isVisible());
            auto field = d->findChild<QDoubleSpinBox *>("components.0.attachments.snaps.0.x");
            QVERIFY(field);
            const double old = field->value();
            QTest::mousePress(view, Qt::LeftButton, Qt::NoModifier, center);
            QTest::mouseMove(view, center + QPoint(36, 0));
            QTest::mouseRelease(view, Qt::LeftButton, Qt::NoModifier, center + QPoint(36, 0));
            QVERIFY(field->value() > old + .1);
            d->findChild<QDialogButtonBox *>()->button(QDialogButtonBox::Ok)->click();
            saved = !d->isVisible();
        });
        bar.actions().at(1)->trigger();
        QVERIFY(saved);
        const auto at = editor.project()["components"].toArray().first().toObject()["attachments"].toObject();
        QCOMPARE(at["snaps"].toArray().size(), 1);
        QVERIFY(at["snaps"].toArray().first().toObject()["x"].toDouble() > .1);
    }
    void scopedMotionExport()
    {
        using Obj = QJsonObject;
        using Arr = QJsonArray;
        NativePartEditor editor;
        auto input = editor.project();
        auto parts = input["parts"].toArray();
        auto root = NativePartProject::makeDefault()["parts"].toArray().first().toObject();
        auto outside = NativePartProject::makeDefault()["parts"].toArray().first().toObject();
        parts.append(root);
        parts.append(outside);
        input["parts"] = parts;
        auto component = [](const QString &id, const Obj &part) {
            return Obj{{"id", id}, {"name", id},    {"x", 0},
                       {"y", 0},   {"rotation", 0}, {"memberIds", Arr{part["id"]}}};
        };
        auto wing = component("wing", parts.first().toObject());
        auto solar = component("solar", root), other = component("other", outside);
        wing["parentId"] = "solar";
        solar["gameModules"] = Obj{{"solar", Obj{}}};
        input["components"] = Arr{wing, solar, other};
        auto tracks = Arr{ModMotion::newTrack(other, "rotate"), ModMotion::newTrack(wing, "fold")};
        auto animation = Obj{{"tracks", tracks}, {"duration", 4}};
        auto steps = ModMotion::steps(animation);
        auto second = steps.at(1).toObject();
        second["withPrevious"] = true;
        steps.replace(1, second);
        animation["sequence"] = Obj{{"steps", steps}};
        input["animation"] = animation;
        QString error;
        QVERIFY2(editor.applyExternalProject(input, "fixture", &error), qPrintable(error));
        const auto before = editor.project();
        QToolBar toolbar;
        Obj subject;
        bool body = false, validParent = false;
        installModAdvanced(&editor, &toolbar, [&](QWidget *parent, const Obj &candidate, bool includeBody) {
            validParent = parent == QApplication::activeModalWidget();
            subject = candidate;
            body = includeBody;
        });
        QTimer::singleShot(0, &editor, [&] {
            auto d = qobject_cast<QDialog *>(QApplication::activeModalWidget());
            if (!d)
                return;
            auto guard = qScopeGuard([&] { d->reject(); });
            auto box = d->findChild<QCheckBox *>("advancedIncludeBody");
            auto send = d->findChild<QPushButton *>("advancedExportMotion");
            QVERIFY(box && send && send->isEnabled());
            QVERIFY(!box->isChecked());
            box->click();
            auto tilt = d->findChild<QDoubleSpinBox *>("animation.tracks.1.axisAngle");
            QVERIFY(tilt);
            tilt->setValue(57.);
            send->click();
            QVERIFY2(!subject.isEmpty(), qPrintable(d->findChild<QLabel *>("advancedMessage")->text()));
        });
        toolbar.actions().at(2)->trigger();
        QVERIFY(body && validParent);
        QCOMPARE(subject["name"].toString(), QString("solar"));
        QCOMPARE(subject["components"].toArray().size(), 2);
        QCOMPARE(subject["parts"].toArray().size(), 2);
        auto anim = subject["animation"].toObject();
        QCOMPARE(anim["tracks"].toArray().size(), 1);
        QCOMPARE(anim["tracks"].toArray().first().toObject()["axisAngle"].toDouble(), 57.);
        auto scopedSteps = anim["sequence"].toObject()["steps"].toArray();
        QCOMPARE(scopedSteps.size(), 1);
        QVERIFY(!scopedSteps.first().toObject().contains("withPrevious"));
        QCOMPARE(scopedSteps.first().toObject()["duration"].toDouble(), 2.);
        QCOMPARE(before, editor.project());
        // An action from another root may share the original phase. It must stay intact.
        QTimer::singleShot(0, &editor, [&] {
            auto d = qobject_cast<QDialog *>(QApplication::activeModalWidget());
            if (!d)
                return;
            auto guard = qScopeGuard([&] {
                if (d->isVisible())
                    d->reject();
            });
            auto pane = [&] { return d->findChild<QScrollArea *>()->widget(); };
            QCOMPARE(pane()->findChildren<QPushButton *>("deleteStep").size(), 1);
            auto single = pane()->findChild<QPushButton *>("previewStep");
            QVERIFY(single);
            single->click();
            QTRY_VERIFY_WITH_TIMEOUT(d->findChild<QSlider *>("advancedTimeline")->value() > 0, 1000);
            pane()->findChild<QPushButton *>("deleteStep")->click();
            QCOMPARE(pane()->findChildren<QPushButton *>("deleteStep").size(), 0);
            pane()->findChild<QPushButton *>("resetSequence")->click();
            auto length = pane()->findChild<QDoubleSpinBox *>("motionSteps.0.duration");
            QVERIFY(length);
            length->setValue(1.25);
            d->findChild<QDialogButtonBox *>()->button(QDialogButtonBox::Ok)->click();
        });
        toolbar.actions().at(3)->trigger();
        const auto after = editor.project()["animation"].toObject()["sequence"].toObject()["steps"].toArray();
        QCOMPARE(after.size(), 2);
        QVERIFY(after.contains(steps.first()));
        for (const auto &v : after)
            if (v.toObject()["componentId"] == "wing")
                QCOMPARE(v.toObject()["duration"].toDouble(), 1.25);
    }
    void captureMovingAssembly()
    {
        NativePartEditor editor;
        QToolBar toolbar;
        installModAdvanced(&editor, &toolbar);
        auto project = editor.project();
        auto left = project["parts"].toArray().first().toObject();
        auto right = NativePartProject::makeDefault()["parts"].toArray().first().toObject();
        left["x"] = -4;
        right["x"] = 4;
        project["parts"] = QJsonArray{left, right};
        const QJsonObject owner{{"id", "body"},  {"name", "主体"},
                                {"x", 0},        {"y", 0},
                                {"rotation", 0}, {"memberIds", QJsonArray{left["id"], right["id"]}}};
        project["components"] = QJsonArray{owner};
        QString error;
        QVERIFY2(editor.applyExternalProject(project, "fixture", &error), qPrintable(error));
        const auto before = editor.project();
        QTimer::singleShot(0, &editor, [&] {
            auto d = qobject_cast<QDialog *>(QApplication::activeModalWidget());
            if (!d)
                return;
            auto guard = qScopeGuard([&] {
                if (d->isVisible()) {
                    QTest::keyClick(d, Qt::Key_Escape);
                    if (d->isVisible())
                        d->reject();
                }
            });
            auto pane = [&] { return d->findChild<QScrollArea *>()->widget(); };
            auto view = d->findChild<QWidget *>("modAdvancedPreview");
            auto pick = pane()->findChild<QPushButton *>("advancedPickMoving");
            QVERIFY(view && pick);
            pick->click();
            QVERIFY(!view->grab().isNull());
            QTest::mousePress(view, Qt::LeftButton, Qt::NoModifier, QPoint(1, 1));
            QTest::mouseRelease(view, Qt::LeftButton, Qt::NoModifier,
                                QPoint(view->width() / 2 - 1, view->height() - 2));
            QCOMPARE(d->findChild<QComboBox *>("advancedComponent")->count(), 2);
            auto make = pane()->findChild<QPushButton *>("advancedTrack_parallelogram");
            QVERIFY(make);
            make->click();
            auto draw = pane()->findChild<QPushButton *>("advancedDrawHinge");
            QVERIFY(draw);
            draw->click();
            QVERIFY(!view->grab().isNull());
            auto p = view->rect().center();
            QTest::mousePress(view, Qt::LeftButton, Qt::AltModifier, p - QPoint(70, 50));
            QTest::mouseRelease(view, Qt::LeftButton, Qt::AltModifier, p + QPoint(35, 20));
            d->findChild<QDialogButtonBox *>()->button(QDialogButtonBox::Ok)->click();
            QVERIFY2(!d->isVisible(), qPrintable(d->findChild<QLabel *>("advancedMessage")->text()));
        });
        toolbar.actions().at(2)->trigger();
        const auto components = editor.project()["components"].toArray();
        QCOMPARE(components.size(), 2);
        QCOMPARE(components.first().toObject()["memberIds"].toArray(), QJsonArray{right["id"]});
        QCOMPARE(components.last().toObject()["parentId"].toString(), QString("body"));
        const auto tracks = editor.project()["animation"].toObject()["tracks"].toArray();
        QCOMPARE(tracks.size(), 1);
        const auto tr = tracks.first().toObject();
        QCOMPARE(tr["componentId"], components.last().toObject()["id"]);
        QVERIFY(std::abs(tr["rectWidth"].toDouble() / tr["rectHeight"].toDouble() - 1.5) < .001);
        editor.findChild<QAbstractButton *>("undo")->click();
        QCOMPARE(before, editor.project());
    }
    void dialogUndoAndCancel()
    {
        NativePartEditor editor;
        QToolBar bar;
        installModAdvanced(&editor, &bar);
        const auto before = editor.project();
        auto run = [&](int i, bool save) {
            bool ok = false;
            QTimer::singleShot(0, &editor, [&] {
                auto d = qobject_cast<QDialog *>(QApplication::activeModalWidget());
                if (!d)
                    return;
                auto b = d->findChild<QPushButton *>(i == 0   ? "advancedEnableModule"
                                                     : i == 1 ? "advancedSnap"
                                                              : "advancedTrack_fold");
                if (!b) {
                    d->reject();
                    return;
                }
                b->click();
                if (save)
                    d->findChild<QDialogButtonBox *>()->button(QDialogButtonBox::Ok)->click();
                else
                    d->reject();
                ok = !d->isVisible();
                if (!ok) {
                    qWarning() << d->findChild<QLabel *>("advancedMessage")->text();
                    d->reject();
                }
            });
            bar.actions().at(i)->trigger();
            return ok;
        };
        QVERIFY(run(0, false));
        QCOMPARE(editor.project(), before);
        QVERIFY(run(0, true));
        auto c = editor.project()["components"].toArray().first().toObject();
        QCOMPARE(c["gameModules"].toObject()["engine"].toObject()["thrust"].toDouble(), 105.);
        QVERIFY(run(1, true));
        QVERIFY(run(2, true));
        QCOMPARE(editor.project()["animation"].toObject()["tracks"].toArray().size(), 1);
        for (int i = 0; i < 3; ++i)
            editor.findChild<QAbstractButton *>("undo")->click();
        QCOMPARE(editor.project(), before);
        for (int i = 0; i < 3; ++i)
            editor.findChild<QAbstractButton *>("redo")->click();
        QCOMPARE(editor.project()["animation"].toObject()["tracks"].toArray().size(), 1);
    }
};
QTEST_MAIN(AdvancedTest)
#include "modadvanced_test.moc"
