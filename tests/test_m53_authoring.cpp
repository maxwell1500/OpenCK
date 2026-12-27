#include <QtTest/QtTest>
#include <QDir>
#include <QFile>
#include <QTemporaryDir>

#include "src/model/tools/facegenexporter.hpp"
#include "src/model/tools/navmeshvertexedit.hpp"
#include "src/model/tools/roomboundtool.hpp"
#include "src/model/tools/viewportsim.hpp"

class TestM53Authoring : public QObject
{
    Q_OBJECT

private slots:
    void testFaceGenExportAndRetailGuard()
    {
        QVERIFY(FaceGenExporter::isUnsafeRetailDirectory(
            QStringLiteral("C:/XboxGames/The Elder Scrolls V- Skyrim Special Edition (PC)/Content/Data")));
        QVERIFY(FaceGenExporter::isUnsafeRetailDirectory(
            QStringLiteral("C:/Program Files (x86)/Steam/steamapps/common/Skyrim Special Edition/Data")));

        FaceGenRequest blocked;
        blocked.outputDataDir = QStringLiteral("C:/XboxGames/Skyrim/Data");
        blocked.pluginFilename = QStringLiteral("Test.esp");
        blocked.npcFormId = 0x00012345u;
        const FaceGenResult blockedRes = FaceGenExporter::exportNpc(blocked);
        QVERIFY(!blockedRes.ok);

        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        FaceGenRequest req;
        req.outputDataDir = tmp.path();
        req.pluginFilename = QStringLiteral("MyMod.esp");
        req.npcFormId = 0x0000ABCDu;
        req.npcEditorId = QStringLiteral("TestNpc");
        req.tintTextureSize = 64;

        const FaceGenResult res = FaceGenExporter::exportNpc(req);
        QVERIFY2(res.ok, qPrintable(res.error));
        QVERIFY(res.faceGeomPath.endsWith(QStringLiteral("MyMod.esp/0000ABCD.nif")));
        QVERIFY(res.faceTintPath.endsWith(QStringLiteral("MyMod.esp/0000ABCD.dds")));

        QFile dds(res.faceTintPath);
        QVERIFY(dds.open(QIODevice::ReadOnly));
        const QByteArray ddsBytes = dds.readAll();
        QVERIFY(ddsBytes.startsWith("DDS "));
        QCOMPARE(ddsBytes.size(), 128 + 64 * 64 * 4);

        QFile nif(res.faceGeomPath);
        QVERIFY(nif.open(QIODevice::ReadOnly));
        const QByteArray nifBytes = nif.readAll();
        QVERIFY(nifBytes.startsWith("Gamebryo File Format, Version 20.2.0.7"));
    }

    void testNavMeshVertexEdit()
    {
        QVector<QVector3D> verts = {
            {0.0f, 0.0f, 0.0f},
            {100.0f, 0.0f, 0.0f},
            {50.0f, 100.0f, 10.0f},
        };
        QVector<NavMeshVertexTriangle> tris = {{0, 1, 2}};

        const int picked = NavMeshVertexEdit::pickNearestVertex(
            verts, {100.0f, 2.0f, 50.0f}, {0.0f, 0.0f, -1.0f}, 10.0f);
        QCOMPARE(picked, 1);

        QVERIFY(NavMeshVertexEdit::nudgeVertex(verts, 1, {0.0f, 5.0f, 2.0f}));
        QCOMPARE(verts[1], QVector3D(100.0f, 5.0f, 2.0f));

        QVERIFY(NavMeshVertexEdit::snapVertexToHeight(verts, 1, [](float x, float y) {
            return (x + y) * 0.1f;
        }));
        QVERIFY(qAbs(verts[1].z() - 10.5f) < 0.001f);

        const QVector<int> connected = NavMeshVertexEdit::findConnectedTriangles(tris, 2);
        QCOMPARE(connected.size(), 1);
        QCOMPARE(connected[0], 0);
    }

    void testRoomBoundsPortalsAndOcclusion()
    {
        QVector<QVector3D> roomAPts = {{0, 0, 0}, {200, 100, 120}};
        QVector<QVector3D> roomBPts = {{220, 0, 0}, {420, 100, 120}};
        RoomBoundBox roomA = RoomBoundTool::fitAroundPoints(roomAPts, 10.0f);
        roomA.formId = 0x1001u;
        RoomBoundBox roomB = RoomBoundTool::fitAroundPoints(roomBPts, 10.0f);
        roomB.formId = 0x1002u;

        QVERIFY(RoomBoundTool::containsPoint(roomA, {100, 50, 60}));
        QVERIFY(!RoomBoundTool::containsPoint(roomA, {350, 50, 60}));

        const RoomPortal portal = RoomBoundTool::makePortalBetween(roomA, roomB);
        QCOMPARE(portal.roomA, 0x1001u);
        QCOMPARE(portal.roomB, 0x1002u);
        QVERIFY(qAbs(portal.center.x() - 210.0f) < 0.001f);
        QVERIFY(portal.normal.x() > 0.99f);

        const OcclusionPlane occ = RoomBoundTool::makeOcclusionPlane({50, 50, 50}, {0, 2, 0}, 300.0f, 200.0f);
        QVERIFY(qAbs(occ.normal.length() - 1.0f) < 0.001f);
    }

    void testViewportSimSettleAndReset()
    {
        ViewportSim sim;
        QVERIFY(sim.usesJoltPhysics());
        SimBody crate;
        crate.refIndex = 7;
        crate.position = {1.0f, 5.0f, 2.0f};
        crate.halfHeight = 0.5f;
        sim.captureSnapshot({crate});

        sim.runToSettle(300, 1.0f / 60.0f, 0.0f, -9.81f);
        QVERIFY(sim.allSettled());
        QVERIFY(qAbs(sim.bodies()[0].position.y() - 0.5f) < 0.05f);

        sim.resetToSnapshot();
        QCOMPARE(sim.bodies()[0].position, QVector3D(1.0f, 5.0f, 2.0f));
        QVERIFY(!sim.bodies()[0].settled);
    }
};

QTEST_MAIN(TestM53Authoring)
#include "test_m53_authoring.moc"
