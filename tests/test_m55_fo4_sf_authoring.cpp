#include <QtTest/QtTest>
#include <QJsonArray>
#include <QJsonObject>

#include "src/model/tools/precombinebuilder.hpp"
#include "src/model/tools/procedurallandscape.hpp"
#include "src/model/tools/worldspacebuilder.hpp"

class TestM55Fo4SfAuthoring : public QObject
{
    Q_OBJECT

private slots:
    void testProceduralHeightfieldForFo4AndStarfield()
    {
        for (WorldspaceFormat fmt : {WorldspaceFormat::Fallout4, WorldspaceFormat::Starfield})
        {
            ProceduralLandscapeOptions opts;
            opts.format = fmt;
            opts.biome = ProceduralBiome::AlpinePeaks;
            opts.seed = 1337;
            opts.gridSize = 2;
            const ProceduralHeightfield hf =
                ProceduralLandscapeGenerator::synthesizeHeightfield(65, 65, 0.0f, 0.0f, opts);
            QCOMPARE(hf.heights.size(), 65 * 65);
            QCOMPARE(hf.colorsRgb.size(), 65 * 65 * 3);
            QVERIFY(hf.maxHeight > hf.minHeight);
        }
    }

    void testPrecombineAndPrevisManifest()
    {
        QVector<PrecombineInputRef> refs;
        refs.append({0x00001001u, 0, 0, {100.0f, 200.0f, 0.0f}, 50.0f, QStringLiteral("wall.nif"), true});
        refs.append({0x00001002u, 0, 0, {300.0f, 200.0f, 10.0f}, 40.0f, QStringLiteral("roof.nif"), true});
        refs.append({0x00001003u, 1, 0, {4200.0f, 100.0f, 0.0f}, 60.0f, QStringLiteral("rock.nif"), true});
        refs.append({0x00001004u, 4, 0, {16500.0f, 0.0f, 0.0f}, 60.0f, QStringLiteral("far.nif"), true});
        refs.append({0x00001005u, 0, 0, {150.0f, 150.0f, 0.0f}, 16.0f, QStringLiteral("mug.nif"), false});

        const PrecombineManifest m =
            PrecombineBuilder::build(QStringLiteral("M55Commonwealth"), QStringLiteral("Fallout4"), refs, 1);

        QCOMPARE(m.skippedNonStatic, 1);
        QCOMPARE(m.clusters.size(), 3);
        // Cell (0,0) cluster holds 2 static refs and sees (0,0) + (1,0), NOT (4,0).
        QCOMPARE(m.clusters[0].cellX, 0);
        QCOMPARE(m.clusters[0].refFormIds.size(), 2);
        QCOMPARE(m.clusters[0].visibleCells.size(), 2);
        QVERIFY(m.clusters[0].boundsMin.x() <= 50.0f);
        QVERIFY(m.clusters[0].boundsMax.x() >= 340.0f);

        const QJsonObject json = m.toJson();
        QCOMPARE(json.value(QStringLiteral("targetFormat")).toString(), QStringLiteral("Fallout4"));
        QCOMPARE(json.value(QStringLiteral("clusters")).toArray().size(), 3);
    }
};

QTEST_MAIN(TestM55Fo4SfAuthoring)
#include "test_m55_fo4_sf_authoring.moc"
