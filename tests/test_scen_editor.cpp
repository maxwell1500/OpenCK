#include <QtTest/QtTest>
#include <QApplication>
#include <QBuffer>
#include <QTableWidget>

#include "libs/files/esm/scenrecord.hpp"
#include "libs/files/esm/esmreader.hpp"
#include "libs/files/esm/esmwriter.hpp"
#include "src/view/window/sceneditorwidget.hpp"

class TestScenEditor : public QObject
{
    Q_OBJECT

private slots:
    void testScenDataRoundTrip()
    {
        ScenRecord rec;
        rec.editorId = QStringLiteral("M51EditorTestScene");
        rec.formId = 0x00012345u;

        ScenData in;
        in.sceneFlags = 3u;
        in.questFormId = 0x0000ABCDu;
        in.lastActionIndex = 3u;
        in.vnam = QByteArray(16, char(0x02));

        ScenPhaseData p0;
        p0.name = QStringLiteral("Opening");
        p0.width = 240u;
        in.phases.append(p0);
        ScenPhaseData p1;
        p1.name = QStringLiteral("Closing");
        p1.width = 200u;
        in.phases.append(p1);

        ScenActorData a0;
        a0.aliasId = 5u;
        a0.flags = 0u;
        a0.behaviorFlags = 0x1Au;
        in.actors.append(a0);

        ScenActionData act0;
        act0.type = ScenActionData::Dialogue;
        act0.name = QStringLiteral("Greet");
        act0.actorAliasId = 5u;
        act0.index = 1u;
        act0.startPhase = 0u;
        act0.endPhase = 0u;
        act0.topicFormId = 0x00002222u;
        in.actions.append(act0);

        ScenActionData act1;
        act1.type = ScenActionData::Timer;
        act1.name = QStringLiteral("Beat");
        act1.actorAliasId = 5u;
        act1.index = 2u;
        act1.startPhase = 0u;
        act1.endPhase = 0u;
        act1.timerSeconds = 1.5f;
        in.actions.append(act1);

        ScenActionData act2;
        act2.type = ScenActionData::Package;
        act2.name = QStringLiteral("Leave");
        act2.actorAliasId = 5u;
        act2.index = 3u;
        act2.startPhase = 1u;
        act2.endPhase = 1u;
        act2.packageFormId = 0x00003333u;
        in.actions.append(act2);

        rec.applyData(in);

        ScenData out;
        QVERIFY(rec.parseData(out));
        QCOMPARE(out.sceneFlags, in.sceneFlags);
        QCOMPARE(out.questFormId, in.questFormId);
        QCOMPARE(out.lastActionIndex, in.lastActionIndex);
        QCOMPARE(out.vnam, in.vnam);
        QCOMPARE(out.phases.size(), 2);
        QCOMPARE(out.phases[0].name, QStringLiteral("Opening"));
        QCOMPARE(out.phases[0].width, 240u);
        QCOMPARE(out.phases[1].name, QStringLiteral("Closing"));
        QCOMPARE(out.actors.size(), 1);
        QCOMPARE(out.actors[0].aliasId, 5u);
        QCOMPARE(out.actors[0].behaviorFlags, 0x1Au);
        QCOMPARE(out.actions.size(), 3);
        QCOMPARE(out.actions[0].type, ScenActionData::Dialogue);
        QCOMPARE(out.actions[0].topicFormId, 0x00002222u);
        QCOMPARE(out.actions[1].type, ScenActionData::Timer);
        QVERIFY(qAbs(out.actions[1].timerSeconds - 1.5f) < 0.001f);
        QCOMPARE(out.actions[2].type, ScenActionData::Package);
        QCOMPARE(out.actions[2].packageFormId, 0x00003333u);

        // Verify widget populates and reflects live edits back to ScenRecord.
        ScenEditorWidget widget(&rec);
        QCOMPARE(widget.sceneData().phases.size(), 2);
        QCOMPARE(widget.sceneData().actors.size(), 1);
        QCOMPARE(widget.sceneData().actions.size(), 3);

        QTableWidget* phasesTable = nullptr;
        for (QTableWidget* t : widget.findChildren<QTableWidget*>())
        {
            if (t->columnCount() == 2 && t->rowCount() == 2)
                phasesTable = t;
        }
        QVERIFY(phasesTable != nullptr);
        // Rename phase 0 via the Phases table.
        phasesTable->item(0, 0)->setText(QStringLiteral("EditedIntro"));

        ScenData afterEdit;
        QVERIFY(rec.parseData(afterEdit));
        QCOMPARE(afterEdit.phases[0].name, QStringLiteral("EditedIntro"));
    }
};

QTEST_MAIN(TestScenEditor)
#include "test_scen_editor.moc"
