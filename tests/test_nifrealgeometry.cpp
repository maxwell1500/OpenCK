#include <QtTest>
#include <QFile>
#include <QTemporaryDir>
#include <QVector3D>

#include "nifparser.hpp"
#include "nifblockfile.hpp"
#include "bgsmfile.hpp"
#include "model/tools/assetresolver.hpp"
#include "libs/files/nif/ddsdecoder.hpp"
#include "libs/files/ba2/bsaarchive.hpp"

// Loads shipped NIFs from the user's installs through the real readers. Each
// case skips when its install is absent, so this runs anywhere. The point is
// that a mesh which renders as a primitive cube in the editor must be either
// real indexed geometry here or an explained failure - never a silent success
// with zero vertices.
namespace {

const QString sSkyrimSeData = QStringLiteral(
    "C:/XboxGames/The Elder Scrolls V- Skyrim Special Edition (PC)/Content/Data");
const QString sFo4DataH = QStringLiteral("H:/New folder/Fallout 4/Content/Data");
const QString sFo4DataG = QStringLiteral("G:/New folder/Fallout 4/Content/Data");
const QString sOblivionData = QStringLiteral(
    "D:/XboxGames/The Elder Scrolls IV- Oblivion Remastered/Content/OblivionRemastered/Content/Dev/ObvData/Data");
const QString sMorrowindData = QStringLiteral(
    "C:/XboxGames/The Elder Scrolls III- Morrowind (PC)/Content/Morrowind GOTY English/Data Files");

QString fo4DataDir()
{
    if (QFileInfo::exists(sFo4DataH)) return sFo4DataH;
    if (QFileInfo::exists(sFo4DataG)) return sFo4DataG;
    return QString();
}

void collectShapes(const Nif::Node* node, QVector<Nif::TriShape>& out)
{
    if (!node) return;
    for (const Nif::TriShape& s : node->shapes)
        out.append(s);
    for (const Nif::Node* c : node->children)
        collectShapes(c, out);
}

// Lowercased, forward-slash form: the two readers record paths with whichever
// separator their game shipped.
QString normalized(const QString& path)
{
    QString p = path;
    p.replace(QLatin1Char('\\'), QLatin1Char('/'));
    return p.toLower();
}

} // namespace

class TestNifRealGeometry : public QObject
{
    Q_OBJECT

private slots:
    void skyrimSeThroneLoads();
    void fo4BusStopLoads();
    void bgsmSlots();
    void oblivionMeshLoads();
    void morrowindMeshLoads();
    void morrowindSampleSplits();
    void unsupportedNifExplains();
    void skyrimSeStudioPrefixTexturesResolve();
    void skyrimSeLeafAnimNodeLoadsGeometry();
};

void TestNifRealGeometry::skyrimSeThroneLoads()
{
    if (!QFileInfo::exists(sSkyrimSeData)) QSKIP("Skyrim SE data dir not found");
    const QString path = AssetResolver::resolveOrExtract(
        QStringLiteral("Furniture/Windhelm/WindhelmThrone.nif"), sSkyrimSeData);
    if (path.isEmpty()) QSKIP("WindhelmThrone.nif not resolvable");

    Nif::NifParser parser;
    QVERIFY2(parser.load(path), qPrintable(parser.lastError()));
    QCOMPARE(parser.shapeCount(), 7);
    QCOMPARE(parser.totalVertexCount(), 2649);

    QVector<Nif::TriShape> shapes;
    collectShapes(parser.getRoot(), shapes);

    QStringList textures;
    QVector3D bmin(1e30f, 1e30f, 1e30f), bmax(-1e30f, -1e30f, -1e30f);
    for (const Nif::TriShape& s : shapes) {
        if (!s.texture.isEmpty())
            textures.append(normalized(s.texture));
        for (const Nif::Vector3& v : s.vertices) {
            bmin.setX(qMin(bmin.x(), v.x));
            bmin.setY(qMin(bmin.y(), v.y));
            bmin.setZ(qMin(bmin.z(), v.z));
            bmax.setX(qMax(bmax.x(), v.x));
            bmax.setY(qMax(bmax.y(), v.y));
            bmax.setZ(qMax(bmax.z(), v.z));
        }
    }
    qDebug() << "textures:" << textures << "extent:" << (bmax - bmin);

    QVERIFY(textures.contains(QStringLiteral("textures/architecture/windhelm/bearsymbol.dds")));
    const QImage throneDiffuse = DdsDecoder::decodeFile(
        AssetResolver::resolveOrExtract(QStringLiteral("textures/architecture/windhelm/bearsymbol.dds"),
                                        sSkyrimSeData));
    QVERIFY(!throneDiffuse.isNull());

    // A misdecoded vertex array lands tens of thousands of units away, so the
    // extents pin down both the stride and the position encoding. The largest
    // WindhelmThrone shape spans 305 x 241 x 366 game units (Z-up); matching
    // the engine's bytes-116 vertex start is what keeps the mesh off the
    // tangent/normal columns.
    const QVector3D extent = bmax - bmin;
    QVERIFY(qAbs(extent.x() - 304.9f) < 1.0f);
    QVERIFY(qAbs(extent.y() - 241.3f) < 1.0f);
    QVERIFY(qAbs(extent.z() - 365.6f) < 1.0f);
}

void TestNifRealGeometry::skyrimSeStudioPrefixTexturesResolve()
{
    if (!QFileInfo::exists(sSkyrimSeData)) QSKIP("Skyrim SE data dir not found");
    const QString texPath = QStringLiteral("skyrimhd/build/pc/data/textures/landscape/trees/ReachTreeBranch01.dds");
    const QString resolved = AssetResolver::resolveOrExtract(texPath, sSkyrimSeData);
    QVERIFY2(!resolved.isEmpty(), "Studio build prefix texture did not resolve");
    QVERIFY(QFileInfo::exists(resolved));
    const QImage img = DdsDecoder::decodeFile(resolved);
    QVERIFY2(!img.isNull(), "Decoded texture image is null");
    QVERIFY(img.width() > 0 && img.height() > 0);
}

void TestNifRealGeometry::skyrimSeLeafAnimNodeLoadsGeometry()
{
    if (!QFileInfo::exists(sSkyrimSeData)) QSKIP("Skyrim SE data dir not found");
    const QString path = AssetResolver::resolveOrExtract(
        QStringLiteral("Landscape/Plants/TestMountainFlower01Blue.nif"), sSkyrimSeData);
    if (path.isEmpty()) QSKIP("TestMountainFlower01Blue.nif not resolvable");

    Nif::NifParser parser;
    QVERIFY2(parser.load(path), qPrintable(parser.lastError()));
    QVERIFY2(parser.shapeCount() >= 3, "Failed to load leaf anim shapes");
    QVERIFY2(parser.totalVertexCount() > 0, "No geometry loaded for leaf anim node");
}

void TestNifRealGeometry::fo4BusStopLoads()
{
    const QString dataDir = fo4DataDir();
    if (dataDir.isEmpty()) QSKIP("Fallout 4 data dir not found");
    const QString path = AssetResolver::resolveOrExtract(
        QStringLiteral("Meshes/Furniture/BusStop/BusStop01.nif"), dataDir);
    if (path.isEmpty()) QSKIP("BusStop01.nif not resolvable");

    Nif::NifParser parser;
    QVERIFY2(parser.load(path), qPrintable(parser.lastError()));
    QCOMPARE(parser.totalVertexCount(), 136);

    QVector<Nif::TriShape> shapes;
    collectShapes(parser.getRoot(), shapes);
    QVERIFY(!shapes.isEmpty());
    QVERIFY(shapes.first().materialPath.endsWith(QStringLiteral("BusStop01Bench.BGSM"),
                                                 Qt::CaseInsensitive));

    // The whole point of the material link: the diffuse map the .bgsm names has
    // to be reachable from the install, or the shape still renders untextured.
    BgsmFile::Textures tex;
    const QString matPath = AssetResolver::resolveOrExtract(
        BgsmFile::normalizeMaterialPath(shapes.first().materialPath), dataDir);
    QVERIFY(!matPath.isEmpty());
    QVERIFY(BgsmFile::read(matPath, tex));
    QVERIFY(!tex.diffuse.isEmpty());
    // ...and has to decode, or the shape still draws untextured.
    const QString texFile = AssetResolver::resolveOrExtract(
        QStringLiteral("textures/") + tex.diffuse, dataDir);
    QVERIFY(!texFile.isEmpty());
    const QImage diffuseImage = DdsDecoder::decodeFile(texFile);
    QVERIFY(!diffuseImage.isNull());
    QVERIFY(diffuseImage.width() > 8 && diffuseImage.height() > 8);
}

void TestNifRealGeometry::bgsmSlots()
{
    // A shipped NIF records this path with the whole build tree in front of it;
    // everything before the last "materials" folder has to go.
    QCOMPARE(BgsmFile::normalizeMaterialPath(
                 QStringLiteral("C:\\projects\\Fallout4\\Build\\PC\\Data\\materials\\a\\b.BGSM")),
             QStringLiteral("materials/a/b.BGSM"));

    const QString dataDir = fo4DataDir();
    if (dataDir.isEmpty()) QSKIP("Fallout 4 data dir not found");
    const QString path = AssetResolver::resolveOrExtract(
        QStringLiteral("Materials/Default.bgsm"), dataDir);
    if (path.isEmpty()) QSKIP("Default.bgsm not resolvable");

    BgsmFile::Textures tex;
    QVERIFY(BgsmFile::read(path, tex));
    QCOMPARE(tex.diffuse, QStringLiteral("Shared/FlatGray01_d.dds"));
    QCOMPARE(tex.normal, QStringLiteral("Shared/FlatFlat_n.dds"));
}

void TestNifRealGeometry::oblivionMeshLoads()
{
    if (!QFileInfo::exists(sOblivionData)) QSKIP("Oblivion data dir not found");

    // A pre-20.2.0.5 container records no block sizes, so this exercises the
    // walked boundaries as much as the field layouts.
    AssetResolver res(sOblivionData);
    QString asset;
    for (const QString& p : res.allPaths()) {
        const QString lp = p.toLower();
        if (lp.contains(QStringLiteral("architecture")) && lp.endsWith(QStringLiteral(".nif"))
            && (lp.contains(QStringLiteral("niche")) || lp.contains(QStringLiteral("statue")))) {
            asset = p;
            break;
        }
    }
    if (asset.isEmpty()) QSKIP("no architecture niche/statue mesh in the archive");
    const QString path = AssetResolver::resolveOrExtract(asset, sOblivionData);
    if (path.isEmpty()) QSKIP("Oblivion mesh not extractable");

    Nif::NifParser parser;
    const bool ok = parser.load(path);
    qDebug() << asset << "->" << path << "ok" << ok
             << "shapes" << parser.shapeCount() << "verts" << parser.totalVertexCount()
             << "error" << parser.lastError();
    QVERIFY2(ok, qPrintable(parser.lastError()));
    QVERIFY(parser.totalVertexCount() > 0);

    QVector<Nif::TriShape> shapes;
    collectShapes(parser.getRoot(), shapes);
    QStringList textures;
    for (const Nif::TriShape& s : shapes) {
        if (!s.texture.isEmpty())
            textures.append(normalized(s.texture));
    }
    qDebug() << "textures" << textures;
    QVERIFY(!textures.isEmpty());
    QVERIFY2(!AssetResolver::resolveOrExtract(textures.first(), sOblivionData).isEmpty(),
             qPrintable(textures.first()));
}

void TestNifRealGeometry::morrowindMeshLoads()
{
    if (!QFileInfo::exists(sMorrowindData)) QSKIP("Morrowind data dir not found");
    const QString path = AssetResolver::resolveOrExtract(
        QStringLiteral("meshes/m/probe_journeyman_01.nif"), sMorrowindData);
    if (path.isEmpty()) QSKIP("Morrowind mesh not resolvable");

    Nif::NifParser parser;
    const bool ok = parser.load(path);
    qDebug() << path << "ok" << ok << "shapes" << parser.shapeCount()
             << "verts" << parser.totalVertexCount() << "error" << parser.lastError();
    QVERIFY2(ok, qPrintable(parser.lastError()));
    QVERIFY(parser.totalVertexCount() > 0);

    QVector<Nif::TriShape> shapes;
    collectShapes(parser.getRoot(), shapes);
    QStringList textures;
    for (const Nif::TriShape& s : shapes) {
        if (!s.texture.isEmpty())
            textures.append(normalized(s.texture));
    }
    qDebug() << "textures" << textures;
    QVERIFY(!textures.isEmpty());
    // Morrowind names the .tga; the shipped archive carries the .dds.
    const QString texName = textures.first();
    QString texFile = AssetResolver::resolveOrExtract(texName, sMorrowindData);
    if (texFile.isEmpty() && texName.endsWith(QLatin1String(".tga"), Qt::CaseInsensitive))
        texFile = AssetResolver::resolveOrExtract(
            QStringLiteral("textures/") + texName.left(texName.size() - 4) + QStringLiteral(".dds"),
            sMorrowindData);
    QVERIFY2(!texFile.isEmpty(), qPrintable(texName));
    QVERIFY(!DdsDecoder::decodeFile(texFile).isNull());
}

void TestNifRealGeometry::morrowindSampleSplits()
{
    if (!QFileInfo::exists(sMorrowindData)) QSKIP("Morrowind data dir not found");

    // The 4.x container records no block sizes, so every mesh needs its payloads
    // walked to be addressable at all. One layout gap is enough to lose a whole
    // file, so this samples the archive rather than trusting one mesh.
    AssetResolver res(sMorrowindData);
    QStringList meshes;
    for (const QString& p : res.allPaths()) {
        const QString lp = p.toLower();
        if (lp.startsWith(QStringLiteral("meshes")) && lp.endsWith(QStringLiteral(".nif")))
            meshes.append(p);
    }
    if (meshes.isEmpty()) QSKIP("no Morrowind meshes in the archive");

    const int sample = qMin(200, meshes.size());
    const int stride = qMax(1, meshes.size() / sample);
    QMap<QString, int> failures;
    int walked = 0, attempted = 0;
    for (int i = 0; i < meshes.size() && attempted < sample; i += stride) {
        ++attempted;
        const QString path = AssetResolver::resolveOrExtract(meshes.at(i), sMorrowindData);
        if (path.isEmpty()) continue;
        NifBlockFile file;
        if (!file.load(path)) { ++failures[QStringLiteral("load: ") + file.lastError()]; continue; }
        if (file.isNetImmerse() && file.count() != file.declaredBlockCount()) {
            ++failures[file.lastWalkError()];
            qDebug() << "SPLITFAIL" << meshes.at(i) << file.lastWalkError();
            continue;
        }
        ++walked;
    }
    qDebug() << "walked" << walked << "of" << attempted << "failures" << failures;
    QVERIFY2(failures.isEmpty(), qPrintable(failures.keys().join(QStringLiteral(" | "))));
}

void TestNifRealGeometry::unsupportedNifExplains()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = dir.filePath(QStringLiteral("junk.nif"));
    QFile f(path);
    QVERIFY(f.open(QIODevice::WriteOnly));
    f.write("Gamebryo File Format, Version 20.2.0.7\n");
    f.write(QByteArray(32, '\x01'));
    f.close();

    Nif::NifParser parser;
    QVERIFY(!parser.load(path));
    QVERIFY(!parser.lastError().isEmpty());
}

#include "test_nifrealgeometry.moc"
QTEST_MAIN(TestNifRealGeometry)
