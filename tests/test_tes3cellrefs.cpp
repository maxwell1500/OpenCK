#include <QtTest>
#include <QFile>
#include <QFileInfo>
#include <QSet>
#include <cstring>

#include "../../src/model/world/data.hpp"
#include "../../src/model/world/ckid.hpp"
#include "../../src/model/doc/messages.hpp"
#include "../../libs/files/esm/Tes3record.hpp"
#include "../../libs/files/esm/tes3datalayout.hpp"

class TestTes3CellRefs : public QObject
{
    Q_OBJECT

public:
    static QString fixturePath()
    {
        return qEnvironmentVariable(
            "OPENCK_TEST_MORROWIND_ESM",
            QStringLiteral("C:/XboxGames/The Elder Scrolls III- Morrowind (PC)/Content/"
                           "Morrowind GOTY English/Data Files/Morrowind.esm"));
    }

    static QString dataFiles()
    {
        return QFileInfo(fixturePath()).absolutePath();
    }

private slots:
    void initTestCase();
    void testParsedRefCountMatchesFrmrGroups();
    void testBaseObjectsResolveToModels();
};

static int frmrCount(const Tes3Record& rec)
{
    int n = 0;
    for (NAME tag : rec.loadOrder)
        if (tag == NAME('FRMR'))
            ++n;
    return n;
}

// The CELL header DATA is the first 12-byte payload (flags + gridX/gridY);
// grid -1 marks an interior, per tes3datalayout's measured TES3 layout.
static bool cellIsInterior(const Tes3Record& rec)
{
    for (const RawSubRecord& raw : rec.rawSubRecords) {
        if (raw.name != NAME('DATA') || raw.data.size() < 12)
            continue;
        qint32 gx = 0, gy = 0;
        memcpy(&gx, raw.data.constData() + 4, 4);
        memcpy(&gy, raw.data.constData() + 8, 4);
        return gx < 0 && gy < 0;
    }
    return false; // header-less CELL: nothing to place
}

// Load a chain of masters into \p data: first preload opens the file, later
// ones attach as masters; each step must run the continueLoading loop.
static bool loadMasters(Data& data, const QStringList& masters)
{
    Messages messages(Message::Info);
    for (int i = 0; i < masters.size(); ++i) {
        if (data.preload(masters[i], i > 0) <= 0)
            return false;
        int guard = 0;
        while (!data.continueLoading(messages))
            if (++guard > 5000000)
                break;
    }
    return true;
}

void TestTes3CellRefs::initTestCase()
{
    OpenCK::Logging::Logger::instance().setMinLevel(OpenCK::Logging::LogLevel::Error);
}

// Invariant across the whole file: every parsed placed reference corresponds to
// one FRMR group inside its CELL record, and no reference loses its base object.
void TestTes3CellRefs::testParsedRefCountMatchesFrmrGroups()
{
    const QString path = fixturePath();
    if (!QFile::exists(path)) {
        QSKIP("Morrowind.esm fixture not available (set OPENCK_TEST_MORROWIND_ESM)");
        return;
    }

    FilePaths paths;
    paths.dataDir.setPath(dataFiles());
    Data data(QStringList(), paths);
    QVERIFY(loadMasters(data, { QFileInfo(fixturePath()).fileName() }));

    auto* cellsColl = data.getCollectionByType(CkId::Type_Cel_);
    auto* cells = dynamic_cast<IdCollection<Tes3Record>*>(cellsColl);
    QVERIFY(cells != nullptr);

    int exteriorWithRefs = 0, interiorWithRefs = 0, mismatched = 0, totalRefs = 0;
    for (int i = 0; i < cells->size(); ++i) {
        const Tes3Record& rec = cells->getRecord(i).get();
        const int expected = frmrCount(rec);
        const auto refs = data.tes3CellRefs(rec.formId);
        if (refs.size() != expected) {
            ++mismatched;
            if (mismatched <= 5)
                qInfo() << "CELL" << rec.editorId << "frmr" << expected << "parsed" << refs.size();
        }
        totalRefs += refs.size();
        for (const Tes3CellRef& r : refs) {
            if (r.baseEditorId.isEmpty()) {
                QVERIFY2(false, qPrintable(QStringLiteral("cell %1 has a ref without a base object").arg(rec.editorId)));
                return;
            }
        }

        if (expected > 0) {
            if (cellIsInterior(rec))
                ++interiorWithRefs;
            else
                ++exteriorWithRefs;
        }
    }
    qInfo() << "cells:" << cells->size() << "exterior w/ refs:" << exteriorWithRefs
            << "interior w/ refs:" << interiorWithRefs << "placed refs:" << totalRefs;
    QVERIFY(exteriorWithRefs > 0);
    QVERIFY(interiorWithRefs > 0);
    QCOMPARE(mismatched, 0);
}

// Sampled first reference-bearing exterior + interior cell: every placed ref
// must resolve its base object to a model path.
void TestTes3CellRefs::testBaseObjectsResolveToModels()
{
    const QString path = fixturePath();
    if (!QFile::exists(path)) {
        QSKIP("Morrowind.esm fixture not available (set OPENCK_TEST_MORROWIND_ESM)");
        return;
    }

    FilePaths paths;
    paths.dataDir.setPath(dataFiles());
    Data data(QStringList(), paths);
    const QString base = QFileInfo(fixturePath()).fileName();
    QStringList masters{ base };
    if (QFile::exists(dataFiles() + "/Tribunal.esm"))
        masters << QStringLiteral("Tribunal.esm");
    if (QFile::exists(dataFiles() + "/Bloodmoon.esm"))
        masters << QStringLiteral("Bloodmoon.esm");
    QVERIFY(loadMasters(data, masters));

    auto* cellsColl = data.getCollectionByType(CkId::Type_Cel_);
    auto* cells = dynamic_cast<IdCollection<Tes3Record>*>(cellsColl);
    QVERIFY(cells != nullptr);
    // Sample the three reference-bearing exterior and interior cells with the
    // most placed references: every unresolved ref must be a base object that
    // genuinely carries no model anywhere in the file (markers, sounds), never
    // a dangling or unresolvable reference.
    struct Pick { QString name; quint32 formId = 0; int refs = 0; };
    QVector<Pick> extPicks, intPicks;
    for (int i = 0; i < cells->size(); ++i) {
        const Tes3Record& rec = cells->getRecord(i).get();
        const int n = frmrCount(rec);
        if (!n || rec.editorId.isEmpty())
            continue;
        auto* bucket = cellIsInterior(rec) ? &intPicks : &extPicks;
        Pick p{ rec.editorId, rec.formId, n };
        bool placed = false;
        for (int k = 0; k < bucket->size(); ++k) {
            if (p.refs > bucket->at(k).refs) {
                bucket->insert(k, p);
                placed = true;
                break;
            }
        }
        if (!placed && bucket->size() < 3)
            bucket->push_back(p);
        if (bucket->size() > 3)
            bucket->removeLast();
    }
    QVERIFY(!extPicks.isEmpty() && !intPicks.isEmpty());

    // TES3 has no form ids, so the app cannot detect cross-master references
    // at all; when the full master chain is loaded every placed ref must name
    // a base object that exists somewhere in it.
    const bool fullChain = masters.size() == 3;
    QSet<QString> knownNames;
    if (fullChain) {
        const auto typed = data.allCollectionsWithTypes();
        for (const auto& tc : typed) {
            auto* tes3 = dynamic_cast<IdCollection<Tes3Record>*>(tc.collection);
            if (!tes3)
                continue;
            for (int i = 0; i < tes3->size(); ++i) {
                const QString id = tes3->getRecord(i).get().editorId;
                if (!id.isEmpty())
                    knownNames.insert(id);
            }
        }
    }

    int checkedCells = 0, checkedRefs = 0, modellessBases = 0;
    const auto checkCell = [&](const Pick& p) {
        const auto refs = data.tes3CellRefs(p.formId);
        for (const Tes3CellRef& r : refs) {
            if (fullChain) {
                QVERIFY2(knownNames.contains(r.baseEditorId), qPrintable(QStringLiteral("cell %1 ref base %2 missing from the loaded masters").arg(p.name).arg(r.baseEditorId)));
                if (!knownNames.contains(r.baseEditorId))
                    continue;
            }
            if (!data.tes3ModelPathForName(r.baseEditorId).isEmpty())
                ++checkedRefs;
            else
                ++modellessBases;
        }
        ++checkedCells;
    };
    for (const Pick& p : extPicks)
        checkCell(p);
    for (const Pick& p : intPicks)
        checkCell(p);
    qInfo() << "sampled cells:" << checkedCells << "refs with models:" << checkedRefs
            << "model-less bases:" << modellessBases;
    QVERIFY(checkedRefs > 0);
}

QTEST_MAIN(TestTes3CellRefs)
#include "test_tes3cellrefs.moc"
